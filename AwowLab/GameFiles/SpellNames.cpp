#include "SpellNames.h"
#include "ArtSetup.h"
#include <zlib.h>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <system_error>
#include <unordered_map>

namespace game_files {

namespace {

constexpr uint32_t kSpellTable = 1140089;          // dbfilesclient/spell.db2; until 12.2 names had a table of their own
// The one layout this reads: name, subtext and two descriptions. Checked
// against the shipped English names (tests/game_files_tests.cpp); a patch that
// changes it needs the same check before its hash goes here.
constexpr uint32_t kLayout = 0xAF96561F;
constexpr uint32_t kFields = 4, kRowBytes = kFields * 4;   // each the place of its text
constexpr uint16_t kIdList = 4;                    // flags: ids beside the rows, and nothing else
constexpr size_t kMostRows = 4'000'000;

struct Reader {
    std::span<const uint8_t> data;
    size_t at = 0;
    bool ok = true;

    template <typename T>
    T get() {
        T v{};
        if (!ok || sizeof(T) > data.size() - at) { ok = false; return v; }
        std::memcpy(&v, data.data() + at, sizeof(T));
        at += sizeof(T);
        return v;
    }
};

struct Section {
    uint64_t key = 0;
    uint32_t offset = 0, rows = 0, strings = 0, sparseEnd = 0, idBytes = 0, relationBytes = 0, sparseIds = 0, copies = 0;
};

std::string quoted(const std::string& name) {
    if (name.find_first_of(",\"") == std::string::npos) return name;
    std::string out = "\"";
    for (char c : name) {
        if (c == '"') out += '"';
        out += c;
    }
    return out + '"';
}

}  // namespace

bool parseSpellNames(std::span<const uint8_t> table, std::vector<SpellName>& out, std::string& why) {
    out.clear();
    const auto no = [&](const char* reason) { why = reason; out.clear(); return false; };

    // The header's own size; what follows is checked as it is read
    if (table.size() < 204) return no("cut short");
    Reader r{table};
    if (r.get<uint32_t>() != 0x35434457) return no("not a WDC5 table");
    r.at += 4 + 128;                               // version and schema, in words
    const auto rows = r.get<uint32_t>(), fields = r.get<uint32_t>(), rowBytes = r.get<uint32_t>();
    r.at += 4 + 4;                                 // strings in all, table hash
    const auto layout = r.get<uint32_t>();
    r.at += 4 * 3;                                 // lowest and highest id, language
    const auto flags = r.get<uint16_t>();
    r.at += 2;                                     // which field is the id
    r.at += 4 * 3;                                 // field counts and packing
    const auto storageBytes = r.get<uint32_t>(), commonBytes = r.get<uint32_t>(), palletBytes = r.get<uint32_t>();
    const auto sectionCount = r.get<uint32_t>();
    if (!r.ok) return no("cut short");
    if (layout != kLayout) return no("a layout this version of AwowLab doesn't know");
    if (fields != kFields || rowBytes != kRowBytes || flags != kIdList || commonBytes || palletBytes ||
        storageBytes != kFields * 24 || rows > kMostRows || sectionCount > 4096) {
        return no("not the expected columns");
    }

    std::vector<Section> sections(sectionCount);
    uint64_t rowsSeen = 0;
    for (Section& s : sections) {
        s.key = r.get<uint64_t>();
        for (uint32_t* v : {&s.offset, &s.rows, &s.strings, &s.sparseEnd, &s.idBytes, &s.relationBytes, &s.sparseIds, &s.copies}) {
            *v = r.get<uint32_t>();
        }
        rowsSeen += s.rows;
        const uint64_t end = uint64_t(s.offset) + uint64_t(s.rows) * kRowBytes + s.strings + s.idBytes + uint64_t(s.copies) * 8;
        if (!r.ok || end > table.size() || s.idBytes != uint64_t(s.rows) * 4) return no("sections don't add up");
    }
    if (rowsSeen != rows) return no("rows don't add up");
    r.at += kFields * 4;                           // where each column starts, told again below
    for (uint32_t i = 0; i < kFields; ++i) {
        const auto bit = r.get<uint16_t>(), bits = r.get<uint16_t>();
        r.at += 4;
        const auto packing = r.get<uint32_t>();
        r.at += 12;
        if (!r.ok || bit != i * 32 || bits != 32 || packing != 0) return no("not the expected columns");
    }

    // A row's name is that far on from the row, counting every section's rows
    // first and then every section's strings
    std::unordered_map<uint32_t, size_t> place;
    std::vector<std::pair<uint32_t, uint32_t>> copies;
    uint64_t firstRow = 0, firstString = 0;
    for (const Section& s : sections) {
        const uint8_t* row = table.data() + s.offset;
        const uint8_t* strings = row + size_t(s.rows) * kRowBytes;
        const uint8_t* ids = strings + s.strings;
        // Not released yet, and blank here
        const bool hidden = s.key != 0 && std::all_of(ids, ids + s.idBytes, [](uint8_t b) { return b == 0; });
        for (uint32_t i = 0; !hidden && i < s.rows; ++i) {
            uint32_t id, step;
            std::memcpy(&id, ids + size_t(i) * 4, 4);
            std::memcpy(&step, row + size_t(i) * kRowBytes, 4);
            if (id == 0 || step == 0) continue;
            const uint64_t at = (firstRow + i) * kRowBytes + step;
            const uint64_t first = uint64_t(rows) * kRowBytes + firstString;
            if (at < first || at >= first + s.strings) return no("a name outside its section");
            const char* text = reinterpret_cast<const char*>(strings + (at - first));
            const size_t room = s.strings - static_cast<size_t>(at - first);
            const size_t length = strnlen(text, room);
            if (length == room) return no("a name without an end");
            if (length == 0) continue;
            place[id] = out.size();
            out.push_back({id, std::string(text, length)});
        }
        for (uint32_t i = 0; !hidden && i < s.copies; ++i) {
            uint32_t pair[2];                      // the new id, and the row it repeats
            std::memcpy(pair, ids + s.idBytes + size_t(i) * 8, 8);
            copies.emplace_back(pair[0], pair[1]);
        }
        firstRow += s.rows;
        firstString += s.strings;
    }
    for (const auto& [id, of] : copies) {
        const auto it = place.find(of);
        if (it != place.end() && !place.contains(id)) out.push_back({id, out[it->second].name});
    }
    std::ranges::sort(out, {}, &SpellName::id);
    return out.empty() ? no("no names in it") : true;
}

std::string gameLanguageFor(const Product& product, std::string_view locale) {
    if (locale.size() != 5) return {};
    const std::string own = std::string(locale.substr(0, 2)) + std::string(locale.substr(3));
    const std::string other = locale == "es_MX" ? "esES" : locale == "pt_BR" ? "ptPT" : "";
    for (const std::string& language : {own, other}) {
        if (!language.empty() && std::ranges::find(product.languages, language) != product.languages.end()) return language;
    }
    return {};
}

int productWithLanguage(const std::vector<Product>& products, std::string_view locale) {
    std::vector<Product> having;
    std::vector<int> index;
    for (int i = 0; i < static_cast<int>(products.size()); ++i) {
        if (gameLanguageFor(products[i], locale).empty()) continue;
        if (products[i].name == "wow") return i;
        having.push_back(products[i]);
        index.push_back(i);
    }
    const int best = bestProduct(having, {});
    return best < 0 ? -1 : index[static_cast<size_t>(best)];
}

bool saveSpellNames(const std::filesystem::path& install, const Product& product, std::string_view locale,
                    const std::filesystem::path& file, std::string& why) {
    const std::string language = gameLanguageFor(product, locale);
    if (language.empty()) { why = "the game doesn't have the language"; return false; }

    CascStorage storage;
    const uint32_t wanted[] = {kSpellTable};
    if (!storage.open(install, product, wanted, language)) { why = storage.error(); return false; }
    // Listed only in other languages, its names would be saved as this one's
    if (!storage.inLanguage(kSpellTable)) { why = "the table isn't listed in " + language; return false; }
    std::vector<uint8_t> table;
    if (const ReadResult r = storage.readPartly(kSpellTable, table); r != ReadResult::Ok) {
        why = "the table can't be read, result " + std::to_string(static_cast<int>(r));
        return false;
    }
    std::vector<SpellName> names;
    if (!parseSpellNames(table, names, why)) return false;

    std::error_code error;
    std::filesystem::create_directories(file.parent_path(), error);
    std::filesystem::path half = file;             // whole, or not at all
    half += ".new";
    std::string text = "spell_id," + product.version + "\n";
    for (const SpellName& n : names) text += std::to_string(n.id) + ',' + quoted(n.name) + '\n';
    gzFile out = gzopen_w(half.c_str(), "wb6");
    const bool written = out && gzwrite(out, text.data(), static_cast<unsigned>(text.size())) == static_cast<int>(text.size());
    const bool closed = out && gzclose(out) == Z_OK;
    if (written && closed) std::filesystem::rename(half, file, error);
    if (written && closed && !error) return true;
    why = "could not write " + file.string();
    std::filesystem::remove(half, error);
    return false;
}

std::string spellNamesVersion(const std::filesystem::path& file) {
    gzFile in = gzopen_w(file.c_str(), "rb");
    if (!in) return {};
    char line[64] = {};
    const char* got = gzgets(in, line, sizeof(line));
    gzclose(in);
    std::string_view head = got ? got : "";
    if (!head.starts_with("spell_id,")) return {};
    head.remove_prefix(9);
    while (!head.empty() && (head.back() == '\n' || head.back() == '\r')) head.remove_suffix(1);
    return head.find('.') == std::string_view::npos ? std::string() : std::string(head);
}

void SpellNameSetup::look(const std::filesystem::path& install, std::string locale, std::filesystem::path file) {
    install_ = install;
    locale_ = std::move(locale);
    file_ = std::move(file);
    const std::vector<Product> products = install.empty() ? std::vector<Product>{} : installedProducts(install);
    const int product = productWithLanguage(products, locale_);
    found_ = product >= 0;
    missing_ = found_ || locale_.empty() ? Missing::Nothing : products.empty() ? Missing::Game : Missing::Language;
    if (found_) product_ = products[static_cast<size_t>(product)];
    refreshOld();
}

void SpellNameSetup::refreshOld() {
    if (!found_ || running()) return;
    const std::string version = spellNamesVersion(file_);
    if (!version.empty() && version != product_.version) start();
}

void SpellNameSetup::start() {
    if (!found_ || running()) return;
    jobLocale_ = locale_;
    job_ = std::async(std::launch::async, [install = install_, product = product_, locale = locale_, file = file_] {
        std::string why;
        return saveSpellNames(install, product, locale, file, why) ? std::string() : why;
    });
}

SpellNameSetup::Outcome SpellNameSetup::poll(std::string& locale) {
    if (!job_.valid() || job_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return Outcome::None;
    error_ = job_.get();
    locale = jobLocale_;
    // The language may have changed meanwhile, to one that is out of date too
    if (jobLocale_ != locale_) refreshOld();
    return error_.empty() ? Outcome::Saved : Outcome::Failed;
}

}  // namespace game_files
