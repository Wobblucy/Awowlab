#include "CascStorage.h"
#include <openssl/evp.h>
#include <zlib.h>
#include <algorithm>
#include <cstring>
#include <fstream>
#include <optional>
#include <sstream>
#include <unordered_set>

namespace game_files {

namespace {

constexpr size_t kShortKey = 9;            // index files keep this much of a key
constexpr size_t kIndexEntry = 18;
constexpr size_t kArchiveHeader = 30;      // before most files in an archive
constexpr size_t kLargestFile = size_t(1) << 30;
constexpr uint32_t kLowViolence = 0x80, kNoNames = 0x10000000;   // content flags

// Reads past the end give zeros and clear ok
struct Bytes {
    std::span<const uint8_t> data;
    size_t at = 0;
    bool ok = true;

    size_t left() const { return data.size() - at; }
    const uint8_t* take(size_t n) {
        if (!ok || n > left()) { ok = false; return nullptr; }
        at += n;
        return data.data() + at - n;
    }
    uint64_t big(size_t n) {
        const uint8_t* p = take(n);
        uint64_t v = 0;
        for (size_t i = 0; p && i < n; ++i) v = v << 8 | p[i];
        return v;
    }
    uint32_t little() {
        uint32_t v = 0;
        if (const uint8_t* p = take(4)) std::memcpy(&v, p, 4);
        return v;
    }
};

Hash hashAt(const uint8_t* p) {
    Hash h;
    std::memcpy(h.data(), p, h.size());
    return h;
}

std::optional<Hash> fromHex(const std::string& s) {
    Hash h{};
    if (s.size() != 32 || s.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) return std::nullopt;
    for (size_t i = 0; i < 16; ++i) h[i] = static_cast<uint8_t>(std::stoi(s.substr(i * 2, 2), nullptr, 16));
    return h;
}

bool readRange(const std::filesystem::path& path, uint64_t offset, size_t size, std::vector<uint8_t>& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    out.resize(size);
    f.seekg(static_cast<std::streamoff>(offset));
    f.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(size));
    return static_cast<size_t>(f.gcount()) == size;
}

bool readWhole(const std::filesystem::path& path, std::vector<uint8_t>& out) {
    std::error_code error;
    const auto size = std::filesystem::file_size(path, error);
    return !error && size < kLargestFile && readRange(path, 0, static_cast<size_t>(size), out);
}

std::vector<std::string> split(const std::string& line, char by) {
    std::vector<std::string> out;
    std::stringstream s(line);
    for (std::string part; std::getline(s, part, by);) out.push_back(part);
    return out;
}

// One block of a BLTE file, appended to out
ReadResult unpackBlock(std::span<const uint8_t> block, size_t unpacked, std::vector<uint8_t>& out) {
    if (block.empty()) return ReadResult::Damaged;
    const auto body = block.subspan(1);
    switch (block[0]) {
        case 'N':
            out.insert(out.end(), body.begin(), body.end());
            return ReadResult::Ok;
        case 'Z': {
            z_stream z{};
            if (inflateInit(&z) != Z_OK) return ReadResult::Damaged;
            z.next_in = const_cast<Bytef*>(body.data());
            z.avail_in = static_cast<uInt>(body.size());
            const size_t start = out.size();
            size_t done = 0;
            int state = Z_OK;
            // A lone block doesn't say how big it gets
            size_t room = unpacked ? unpacked : std::max<size_t>(body.size() * 4, 4096);
            while (state == Z_OK && start + done + room < kLargestFile) {
                out.resize(start + done + room);
                z.next_out = out.data() + start + done;
                z.avail_out = static_cast<uInt>(room);
                state = inflate(&z, Z_NO_FLUSH);
                done += room - z.avail_out;
                if (z.avail_out != 0) break;
            }
            inflateEnd(&z);
            out.resize(start + done);
            return state == Z_STREAM_END || (unpacked != 0 && done == unpacked) ? ReadResult::Ok : ReadResult::Damaged;
        }
        case 'E': return ReadResult::Encrypted;
        default: return ReadResult::Damaged;
    }
}

// With `blanked`, encrypted blocks come out as zeros and are reported there
ReadResult unpack(std::span<const uint8_t> packed, std::vector<uint8_t>& out, bool* blanked) {
    out.clear();
    Bytes b{packed};
    const uint8_t* magic = b.take(4);
    if (!magic || std::memcmp(magic, "BLTE", 4) != 0) return ReadResult::Damaged;
    const size_t header = static_cast<size_t>(b.big(4));
    if (header == 0) return unpackBlock(packed.subspan(b.at), 0, out);

    b.take(1);
    const size_t count = static_cast<size_t>(b.big(3));
    if (!b.ok || header > packed.size() || count * 24 > b.left()) return ReadResult::Damaged;
    size_t at = header;
    for (size_t i = 0; i < count; ++i) {
        const size_t size = static_cast<size_t>(b.big(4)), unpacked = static_cast<size_t>(b.big(4));
        b.take(16);
        if (!b.ok || size > packed.size() - at || unpacked > kLargestFile - out.size()) return ReadResult::Damaged;
        const ReadResult r = unpackBlock(packed.subspan(at, size), unpacked, out);
        if (r == ReadResult::Encrypted && blanked) {
            out.resize(out.size() + unpacked);
            *blanked = true;
        } else if (r != ReadResult::Ok) {
            return r;
        }
        at += size;
    }
    return ReadResult::Ok;
}

// The game's table from content to stored file, searched where it lies
struct EncodingTable {
    std::span<const uint8_t> firsts, pages;
    size_t pageSize = 0, count = 0;

    bool parse(std::span<const uint8_t> data) {
        Bytes b{data};
        const uint8_t* head = b.take(5);     // "EN", version, two key sizes
        if (!head || head[0] != 'E' || head[1] != 'N' || head[3] != 16 || head[4] != 16) return false;
        pageSize = static_cast<size_t>(b.big(2)) * 1024;
        b.take(2);
        count = static_cast<size_t>(b.big(4));
        b.take(5);
        b.take(static_cast<size_t>(b.big(4)));
        if (!b.ok || pageSize == 0 || count == 0 || count > b.left() / (32 + pageSize)) return false;
        firsts = data.subspan(b.at, count * 32);
        pages = data.subspan(b.at + count * 32, count * pageSize);
        return true;
    }

    std::optional<Hash> find(const Hash& content) const {
        size_t low = 0, high = count;        // the last page that starts at or before it
        while (high - low > 1) {
            const size_t mid = (low + high) / 2;
            (std::memcmp(firsts.data() + mid * 32, content.data(), 16) <= 0 ? low : high) = mid;
        }
        Bytes page{pages.subspan(low * pageSize, pageSize)};
        while (page.left() > 38) {
            const size_t keys = static_cast<size_t>(page.big(1));
            if (keys == 0) break;
            page.take(5);
            const uint8_t* key = page.take(16);
            const uint8_t* stored = page.take(16 * keys);
            if (!stored) break;
            if (std::memcmp(key, content.data(), 16) == 0) return hashAt(stored);
        }
        return std::nullopt;
    }
};

}  // namespace

Hash md5(std::span<const uint8_t> bytes) {
    Hash h{};
    unsigned int size = 0;
    EVP_Digest(bytes.data(), bytes.size(), h.data(), &size, EVP_md5(), nullptr);
    return h;
}

std::string toHex(const Hash& hash) {
    constexpr char kDigits[] = "0123456789abcdef";
    std::string s;
    for (uint8_t b : hash) { s += kDigits[b >> 4]; s += kDigits[b & 15]; }
    return s;
}

uint32_t languageFlag(std::string_view code) {
    constexpr std::pair<std::string_view, uint32_t> kFlags[] = {
        {"enUS", 0x2},   {"koKR", 0x4},    {"frFR", 0x10},   {"deDE", 0x20},   {"zhCN", 0x40},
        {"esES", 0x80},  {"zhTW", 0x100},  {"enGB", 0x200},  {"esMX", 0x1000}, {"ruRU", 0x2000},
        {"ptBR", 0x4000}, {"itIT", 0x8000}, {"ptPT", 0x10000}};
    for (const auto& [name, flag] : kFlags) {
        if (name == code) return flag;
    }
    return 0;
}

namespace {

// "Windows x86_64 US? enUS speech?:Windows x86_64 US? enUS text?" has enUS texts
std::vector<std::string> textLanguages(const std::string& tags) {
    std::vector<std::string> out;
    for (const std::string& group : split(tags, ':')) {
        if (group.find("text?") == std::string::npos) continue;
        for (std::string tag : split(group, ' ')) {
            if (!tag.empty() && tag.back() == '?') tag.pop_back();
            if (languageFlag(tag) != 0 && std::ranges::find(out, tag) == out.end()) out.push_back(tag);
        }
    }
    return out;
}

}  // namespace

std::vector<Product> installedProducts(const std::filesystem::path& install) {
    std::vector<Product> out;
    std::ifstream f(install / ".build.info");
    std::string line;
    if (!std::getline(f, line)) return out;
    const auto trimmed = [](std::string s) { if (!s.empty() && s.back() == '\r') s.pop_back(); return s; };
    std::unordered_map<std::string, size_t> column;      // "Build Key!HEX:16" is Build Key
    const auto names = split(trimmed(line), '|');
    for (size_t i = 0; i < names.size(); ++i) column[names[i].substr(0, names[i].find('!'))] = i;
    while (std::getline(f, line)) {
        const auto cells = split(trimmed(line), '|');
        const auto cell = [&](const char* name) {
            const auto it = column.find(name);
            return it == column.end() || it->second >= cells.size() ? std::string{} : cells[it->second];
        };
        Product p{cell("Product"), cell("Version"), cell("Build Key"), textLanguages(cell("Tags"))};
        const bool repeated = std::ranges::any_of(out, [&](const Product& o) { return o.name == p.name; });
        if (!p.name.empty() && !repeated && fromHex(p.buildKey)) out.push_back(std::move(p));
    }
    return out;
}

bool CascStorage::fail(std::string why) {
    error_ = std::move(why);
    files_.clear();
    return false;
}

bool CascStorage::loadIndexes() {
    std::vector<std::filesystem::path> paths;
    std::error_code error;
    for (const auto& e : std::filesystem::directory_iterator(data_ / "data", error)) {
        // Two digits of bucket, then the version, both hex: 0a0000014f.idx
        if (e.path().extension() == ".idx" && e.path().stem().string().size() == 10) paths.push_back(e.path());
    }
    std::ranges::sort(paths, [](const auto& a, const auto& b) {
        return a.stem().string().substr(2) > b.stem().string().substr(2);
    });
    for (const auto& path : paths) {
        std::vector<uint8_t> raw;
        if (!readWhole(path, raw)) continue;
        Bytes b{raw};
        const size_t header = b.little();
        if (header > 0x100) continue;
        b.at = std::min((8 + header + 0x0F) & ~size_t(0x0F), raw.size());
        const size_t size = b.little();
        b.little();
        if (!b.ok || size > b.left()) continue;
        Index index;
        index.bucket = static_cast<uint8_t>(std::strtoul(path.stem().string().substr(0, 2).c_str(), nullptr, 16));
        index.entries.assign(raw.begin() + static_cast<std::ptrdiff_t>(b.at),
                             raw.begin() + static_cast<std::ptrdiff_t>(b.at + size / kIndexEntry * kIndexEntry));
        indexes_.push_back(std::move(index));
    }
    return !indexes_.empty();
}

bool CascStorage::locate(const Hash& encoded, Place& out) const {
    uint8_t bucket = 0;
    for (size_t i = 0; i < kShortKey; ++i) bucket ^= encoded[i];
    bucket = (bucket & 15) ^ (bucket >> 4);
    for (const Index& index : indexes_) {
        if (index.bucket != bucket) continue;
        size_t low = 0, high = index.entries.size() / kIndexEntry;
        while (low < high) {
            const size_t mid = (low + high) / 2;
            const uint8_t* e = index.entries.data() + mid * kIndexEntry;
            const int order = std::memcmp(e, encoded.data(), kShortKey);
            if (order == 0) {
                Bytes b{{e + kShortKey, kIndexEntry - kShortKey}};
                const uint64_t where = b.big(5);     // ten bits of archive, thirty of offset
                out.archive = static_cast<uint32_t>(where >> 30);
                out.offset = static_cast<uint32_t>(where & 0x3FFFFFFF);
                out.size = b.little();
                return true;
            }
            if (order < 0) low = mid + 1; else high = mid;
        }
    }
    return false;
}

ReadResult CascStorage::readEncoded(const Hash& encoded, std::vector<uint8_t>& out, bool* blanked) const {
    Place place;
    if (!locate(encoded, place)) return ReadResult::NotInstalled;
    if (place.size < 8 || place.size > kLargestFile) return ReadResult::Damaged;
    char name[16];
    std::snprintf(name, sizeof(name), "data.%03u", place.archive);
    std::vector<uint8_t> packed;
    if (!readRange(data_ / "data" / name, place.offset, place.size, packed)) return ReadResult::Damaged;
    // Files added more recently can start straight away
    const std::span<const uint8_t> whole{packed};
    const bool bare = std::memcmp(packed.data(), "BLTE", 4) == 0 || packed.size() <= kArchiveHeader;
    return unpack(bare ? whole : whole.subspan(kArchiveHeader), out, blanked);
}

bool CascStorage::findContent(const std::vector<uint8_t>& root, std::span<const uint32_t> wanted, uint32_t language) {
    const std::unordered_set<uint32_t> want(wanted.begin(), wanted.end());
    Bytes b{root};
    if (b.little() != 0x4D465354) return false;      // "TSFM"
    size_t header = b.little();
    uint32_t version = b.little(), total = 0, named = 0;
    if (header == 0x18) {
        total = b.little();
        named = b.little();
    } else {                                         // the older header is just the two counts
        total = static_cast<uint32_t>(header);
        named = version;
        header = 12;
        version = 0;
    }
    if (version > 2) return false;
    b.at = header;

    std::unordered_set<uint32_t> right;
    while (b.ok && b.left() > 0) {
        const size_t count = b.little();
        uint32_t content = b.little(), locale = b.little();
        if (version == 2) {
            std::swap(content, locale);
            content |= b.little();
            content |= static_cast<uint32_t>(b.big(1)) << 17;
        }
        if (count > b.left() / 20) return false;
        const uint8_t* steps = b.take(count * 4);
        const uint8_t* hashes = b.take(count * 16);
        if (total == named || !(content & kNoNames)) b.take(count * 8);
        if (!b.ok) return false;
        if (content & kLowViolence) continue;
        uint32_t id = 0;
        for (size_t i = 0; i < count; ++i) {
            uint32_t step;
            std::memcpy(&step, steps + i * 4, 4);
            id += step;
            if (want.contains(id) && !right.contains(id)) {
                // Most art is the same in every language; take the one asked for where it isn't
                const bool isRight = (locale & language) != 0;
                if (isRight) right.insert(id);
                if (isRight || !files_.contains(id)) files_[id].content = hashAt(hashes + i * 16);
                files_[id].inLanguage = isRight;
            }
            ++id;
        }
    }
    return b.ok;
}

bool CascStorage::open(const std::filesystem::path& install, const Product& product, std::span<const uint32_t> wanted,
                       std::string_view language) {
    *this = CascStorage{};
    const uint32_t flag = languageFlag(language);
    if (flag == 0) return fail("no such language: " + std::string(language));
    data_ = install / "Data";
    const std::string& key = product.buildKey;
    if (!fromHex(key)) return fail("bad build key");

    std::ifstream config(data_ / "config" / key.substr(0, 2) / key.substr(2, 2) / key);
    std::optional<Hash> root, encoding;
    for (std::string line; std::getline(config, line);) {
        std::stringstream words(line);
        std::string name, equals, first, second;
        words >> name >> equals >> first >> second;
        if (name == "root") root = fromHex(first);
        if (name == "encoding") encoding = fromHex(second);
    }
    if (!root || !encoding) return fail("no usable build config " + key);
    if (!loadIndexes()) return fail("no index files in " + data_.string());

    std::vector<uint8_t> table, list;
    if (readEncoded(*encoding, table) != ReadResult::Ok) return fail("the encoding table can't be read");
    EncodingTable encodings;
    if (!encodings.parse(table)) return fail("the encoding table has an unknown layout");
    const auto rootKey = encodings.find(*root);
    if (!rootKey || readEncoded(*rootKey, list) != ReadResult::Ok) return fail("the file list can't be read");
    if (!findContent(list, wanted, flag)) return fail("the file list has an unknown layout");
    for (auto& [id, file] : files_) {
        if (const auto stored = encodings.find(file.content)) {
            file.encoded = *stored;
            file.hasEncoded = true;
        }
    }
    return true;
}

const Hash* CascStorage::contentHash(uint32_t file) const {
    const auto it = files_.find(file);
    return it == files_.end() ? nullptr : &it->second.content;
}

bool CascStorage::inLanguage(uint32_t file) const {
    const auto it = files_.find(file);
    return it != files_.end() && it->second.inLanguage;
}

ReadResult CascStorage::read(uint32_t file, std::vector<uint8_t>& out) const { return read(file, out, false); }

ReadResult CascStorage::readPartly(uint32_t file, std::vector<uint8_t>& out) const { return read(file, out, true); }

ReadResult CascStorage::read(uint32_t file, std::vector<uint8_t>& out, bool partly) const {
    out.clear();
    const auto it = files_.find(file);
    if (it == files_.end()) return ReadResult::NotInGame;
    if (!it->second.hasEncoded) return ReadResult::NotInstalled;
    bool blanked = false;
    const ReadResult r = readEncoded(it->second.encoded, out, partly ? &blanked : nullptr);
    if (r != ReadResult::Ok || blanked) return r;
    return md5(out) == it->second.content ? ReadResult::Ok : ReadResult::Damaged;
}

}  // namespace game_files
