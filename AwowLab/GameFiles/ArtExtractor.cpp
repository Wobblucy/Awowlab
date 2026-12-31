#include "ArtExtractor.h"
#include <cstring>
#include <fstream>
#include <iterator>
#include <set>
#include <unordered_map>

namespace game_files {

namespace {

constexpr uint32_t kVersion = 3;
constexpr size_t kModelEntry = 40, kTextureEntry = 22;

struct Reader {
    std::span<const uint8_t> data;
    size_t at = 0;
    bool ok = true;

    std::span<const uint8_t> take(size_t n) {
        if (!ok || n > data.size() - at) { ok = false; return {}; }
        at += n;
        return data.subspan(at - n, n);
    }
    template <typename T>
    T get() {
        T v{};
        if (const auto b = take(sizeof(T)); ok) std::memcpy(&v, b.data(), sizeof(T));
        return v;
    }
    Hash hash() {
        Hash h{};
        if (const auto b = take(h.size()); ok) std::memcpy(h.data(), b.data(), h.size());
        return h;
    }
    std::string text() {
        const auto b = take(get<uint16_t>());
        return {b.begin(), b.end()};
    }
    std::vector<uint8_t> blob() {
        const auto b = take(get<uint32_t>());
        return {b.begin(), b.end()};
    }
};

template <typename T>
void put(std::vector<uint8_t>& out, T v) {
    const auto* p = reinterpret_cast<const uint8_t*>(&v);
    out.insert(out.end(), p, p + sizeof(T));
}

}  // namespace

bool Recipe::load(std::span<const uint8_t> bytes) {
    Recipe next;
    Reader r{bytes};
    const auto magic = r.take(4);
    if (!r.ok || std::memcmp(magic.data(), "AWRC", 4) != 0 || r.get<uint32_t>() != kVersion) return false;
    next.packVersion_ = r.get<uint32_t>();
    next.encounter_ = r.get<uint32_t>();
    next.abilities_ = r.get<uint32_t>();
    next.build_ = r.text();
    next.name_ = r.text();
    next.middle_ = r.blob();
    for (uint32_t n = r.get<uint32_t>(); n > 0 && r.ok; --n) {
        Model m;
        m.id = r.get<uint32_t>();
        const uint8_t kind = r.get<uint8_t>();
        if (kind == 2) {
            m.ready = true;
            m.made.data = r.blob();
            m.made.vertices = r.blob();
            m.made.indices = r.blob();
            for (uint16_t t = r.get<uint16_t>(); t > 0 && r.ok; --t) m.made.textures.push_back(r.get<uint32_t>());
        } else {
            m.request.file = r.get<uint32_t>();
            m.request.creature = kind == 1;
            if (kind != 0) for (uint32_t& s : m.request.skins) s = r.get<uint32_t>();
            for (uint16_t s = r.get<uint16_t>(); s > 0 && r.ok; --s) m.request.sequences.push_back(r.get<uint16_t>());
        }
        r.ok = r.ok && kind <= 3;
        next.models_.push_back(std::move(m));
    }
    for (uint32_t n = r.get<uint32_t>(); n > 0 && r.ok; --n) {
        const uint32_t id = r.get<uint32_t>();
        next.files_[id] = r.hash();
    }
    for (uint8_t n = r.get<uint8_t>(); n > 0 && r.ok; --n) {
        Quality q;
        q.largestTexture = r.get<uint32_t>();
        q.packBytes = r.get<uint32_t>();
        q.finished = r.hash();
        next.qualities_.push_back(q);
    }
    if (!r.ok || next.qualities_.empty()) return false;
    *this = std::move(next);
    return true;
}

bool Recipe::load(const std::filesystem::path& file) {
    std::ifstream f(file, std::ios::binary);
    const std::vector<char> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return load({reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()});
}

std::vector<uint8_t> Recipe::wordsOnly() const {
    std::vector<uint8_t> out = {'A', 'W', 'A', 'P'};
    for (const uint32_t n : {packVersion_, encounter_, abilities_, 0u, 0u}) put(out, n);
    out.insert(out.end(), middle_.begin(), middle_.end());
    return out;
}

std::vector<uint32_t> Recipe::files() const {
    std::vector<uint32_t> out;
    for (const auto& [id, hash] : files_) out.push_back(id);
    return out;
}

std::vector<std::pair<uint32_t, uint32_t>> Recipe::creatures() const {
    std::vector<std::pair<uint32_t, uint32_t>> out;
    for (const Model& m : models_) {
        if (m.request.creature) out.emplace_back(m.id, m.request.file);
    }
    return out;
}

Extraction Extraction::run(const Recipe& recipe, const Recipe::Quality& quality, const CascStorage& game,
                           const std::atomic<bool>& stop,
                           const std::function<void(size_t, size_t)>& progress) {
    Extraction result;
    std::set<uint32_t> seen;
    const FileReader read = [&](uint32_t id, std::vector<uint8_t>& out) {
        const ReadResult r = game.read(id, out);
        if (seen.insert(id).second) {
            ++result.files[static_cast<size_t>(r)];
            const auto expected = recipe.files_.find(id);
            const Hash* actual = game.contentHash(id);
            if (r == ReadResult::Ok && expected != recipe.files_.end() && *actual != expected->second) ++result.changed;
            if (progress) progress(seen.size(), std::max(seen.size(), recipe.files_.size()));
        }
        return r == ReadResult::Ok;
    };

    std::vector<std::pair<uint32_t, ConvertedModel>> models;
    std::set<uint32_t> wanted;
    for (const Recipe::Model& m : recipe.models_) {
        if (stop) return {};
        ConvertedModel made;
        if (m.ready) {
            made = m.made;
        } else {
            const uint32_t before = result.files[0];
            if (!convertModel(m.request, read, made)) {
                if (result.files[0] != before) ++result.failed;
                continue;
            }
        }
        wanted.insert(made.textures.begin(), made.textures.end());
        models.emplace_back(m.id, std::move(made));
    }
    std::vector<std::pair<uint32_t, ConvertedTexture>> textures;
    std::vector<uint8_t> file;
    for (uint32_t id : wanted) {
        if (stop) return {};
        ConvertedTexture made;
        if (!read(id, file)) continue;         // whatever uses it draws white there
        if (convertTexture(file, quality.largestTexture, made)) textures.emplace_back(id, std::move(made));
        else ++result.failed;
    }
    if (models.empty()) return result;

    std::vector<uint8_t>& out = result.pack;
    out = {'A', 'W', 'A', 'P'};
    for (size_t n : {size_t(recipe.packVersion_), size_t(recipe.encounter_), size_t(recipe.abilities_), models.size(), textures.size()}) {
        put(out, static_cast<uint32_t>(n));
    }
    out.insert(out.end(), recipe.middle_.begin(), recipe.middle_.end());

    // The directory says where everything after it is, so it is written last
    std::vector<uint8_t> directory;
    const size_t start = out.size();
    out.resize(start + models.size() * kModelEntry + textures.size() * kTextureEntry);
    const auto place = [&](const std::vector<uint8_t>& bytes) {
        out.resize((out.size() + 3) & ~size_t(3));
        const uint64_t at = out.size();
        out.insert(out.end(), bytes.begin(), bytes.end());
        return at;
    };
    for (const auto& [id, m] : models) {
        put(directory, id);
        put(directory, place(m.data));
        put(directory, static_cast<uint32_t>(m.data.size()));
        put(directory, place(m.vertices));
        put(directory, static_cast<uint32_t>(m.vertices.size() / 48));
        put(directory, place(m.indices));
        put(directory, static_cast<uint32_t>(m.indices.size() / 4));
    }
    for (const auto& [id, t] : textures) {
        put(directory, id);
        put(directory, t.width);
        put(directory, t.height);
        put(directory, t.mips);
        put(directory, t.format);
        put(directory, place(t.data));
        put(directory, static_cast<uint32_t>(t.data.size()));
    }
    std::memcpy(out.data() + start, directory.data(), directory.size());
    result.exact = md5(out) == quality.finished;
    return result;
}

}  // namespace game_files
