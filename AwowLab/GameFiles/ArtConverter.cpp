#include "ArtConverter.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>

namespace game_files {

namespace {

constexpr uint16_t kNone = 0xFFFF;
constexpr size_t kVertex = 48;

// Anything unexpected in a file ends its conversion
struct BadFile : std::runtime_error { using std::runtime_error::runtime_error; };

struct View {
    std::span<const uint8_t> data;

    template <typename T>
    T at(size_t offset) const {
        if (offset > data.size() || sizeof(T) > data.size() - offset) throw BadFile("read past the end");
        T v;
        std::memcpy(&v, data.data() + offset, sizeof(T));
        return v;
    }
    struct Array { uint32_t count = 0, offset = 0; };
    Array array(size_t offset) const { return {at<uint32_t>(offset), at<uint32_t>(offset + 4)}; }
    // Checks a whole array at once, so the loops over it can't run off
    Array array(size_t offset, size_t each) const { return inside(array(offset), each); }
    Array inside(const Array& a, size_t each) const {
        if (a.count != 0 && (a.offset > data.size() || a.count > (data.size() - a.offset) / each)) throw BadFile("array past the end");
        return a;
    }
};

struct Writer {
    std::vector<uint8_t>& out;

    template <typename T>
    Writer& put(T v) {
        const auto* p = reinterpret_cast<const uint8_t*>(&v);
        out.insert(out.end(), p, p + sizeof(T));
        return *this;
    }
    Writer& count(size_t n) {
        if (n > 0xFFFF) throw BadFile("too many of something");
        return put(static_cast<uint16_t>(n));
    }
};

// Five decimals, as the pack has always kept
float rounded(float v) { return std::nearbyint(v * 1e5f) / 1e5f; }
double rounded(double v) { return std::nearbyint(v * 1e5) / 1e5; }

double threeDecimals(double v) {
    char text[64];
    std::snprintf(text, sizeof(text), "%.3f", v);
    return std::strtod(text, nullptr);
}

struct Track {
    struct Keys { uint16_t sequence = 0; std::vector<uint32_t> times; std::vector<float> values; };
    bool interpolate = false;
    int16_t loop = -1;
    std::vector<Keys> keys;
};

enum class Kind : uint8_t { Float, Fixed, Rotation, Byte, Gravity };

// One of the game's animations: `index` is where its keys are
struct Sequence {
    uint16_t id = 0, index = 0;
    uint32_t duration = 0;
    bool loops = false;
    float speed = 0;
};

struct Batch {
    uint32_t start = 0, count = 0;
    int8_t priority = 0;
    uint8_t blend = 0, combiner = 0, edge = 0;
    uint16_t layer = 0, flags = 0, colour = kNone, weight = kNone;
    size_t stages = 0;
    std::array<uint8_t, 3> uv{};
    std::array<uint16_t, 3> texture{kNone, kNone, kNone}, transform{kNone, kNone, kNone};
};

// Order of ability_preview::Combiner
constexpr std::string_view kCombiners[] = {
    "opaque", "mod", "mod_mod", "mod_mod2x", "mod_mod2xna", "mod_add", "mod_addna", "opaque_mod", "opaque_mod2x",
    "opaque_mod2xna", "opaque_add", "opaque_addna", "opaque_mod2xna_alpha", "opaque_addalpha", "opaque_addalpha_alpha"};

uint8_t combiner(std::string_view name) {
    const auto it = std::ranges::find(kCombiners, name);
    if (it == std::end(kCombiners)) throw BadFile("unknown blend of textures");
    return static_cast<uint8_t>(it - std::begin(kCombiners));
}

using Matrix = std::array<std::array<double, 4>, 3>;    // the last row is always 0 0 0 1

Matrix multiply(const Matrix& a, const Matrix& b) {
    Matrix m{};
    for (size_t r = 0; r < 3; ++r) {
        for (size_t c = 0; c < 4; ++c) {
            m[r][c] = a[r][0] * b[0][c] + a[r][1] * b[1][c] + a[r][2] * b[2][c] + (c == 3 ? a[r][3] : 0.0);
        }
    }
    return m;
}

std::array<double, 3> transform(const Matrix& m, const std::array<double, 3>& v, double w) {
    std::array<double, 3> out{};
    for (size_t r = 0; r < 3; ++r) out[r] = m[r][0] * v[0] + m[r][1] * v[1] + m[r][2] * v[2] + m[r][3] * w;
    return out;
}

class ModelFile {
public:
    ModelFile(const ModelRequest& request, const FileReader& read) : request_(request), read_(read) {
        if (!read(request.file, file_)) throw BadFile("missing");
        for (size_t at = 0; at + 8 <= file_.size();) {
            const View all{file_};
            const std::string name(reinterpret_cast<const char*>(file_.data() + at), 4);
            const size_t size = std::min<size_t>(all.at<uint32_t>(at + 4), file_.size() - at - 8);
            chunks_[name] = View{std::span<const uint8_t>(file_).subspan(at + 8, size)};
            at += 8 + size;
        }
        if (!chunks_.contains("MD21") || !chunks_.contains("SFID")) throw BadFile("not a model");
        md_ = chunks_["MD21"];
        readSequences();
    }

    void convert(ConvertedModel& out) {
        const View::Array all = md_.array(60, kVertex);
        std::vector<uint32_t> indices;
        std::vector<Batch> batches;
        readBatches(all.count, indices, batches);

        // Only the vertices this level of detail uses
        std::vector<uint32_t> kept = indices;
        std::ranges::sort(kept);
        kept.erase(std::unique(kept.begin(), kept.end()), kept.end());
        if (!kept.empty() && kept.back() >= all.count) throw BadFile("vertex past the end");
        out.vertices.resize(kept.size() * kVertex);
        for (size_t i = 0; i < kept.size(); ++i) {
            std::memcpy(out.vertices.data() + i * kVertex, md_.data.data() + all.offset + kept[i] * kVertex, kVertex);
        }
        Writer index{out.indices};
        for (uint32_t i : indices) index.put(static_cast<uint32_t>(std::ranges::lower_bound(kept, i) - kept.begin()));
        for (Batch& b : batches) fillSecondSet(all, indices, b);

        std::vector<Matrix> pose;
        if (request_.creature) {
            pose = standing();
            if (pose.empty()) throw BadFile("no bones to pose");
        }

        Writer w{out.data};
        const View::Array loops = md_.array(20, 4);
        w.count(loops.count);
        for (uint32_t i = 0; i < loops.count; ++i) w.put(md_.at<uint32_t>(loops.offset + i * 4));
        w.count(sequences_.size());
        for (const Sequence& s : sequences_) w.put(s.id).put(s.index).put(s.duration).put(uint8_t(s.loops)).put(s.speed);
        writeAttachments(w, pose);
        writeBones(w);
        each(72, 40, w, [&](size_t p) { put(w, track(p, Kind::Float, 3)); put(w, track(p + 20, Kind::Fixed, 1)); });
        each(88, 20, w, [&](size_t p) { put(w, track(p, Kind::Fixed, 1)); });
        each(96, 60, w, [&](size_t p) {
            put(w, track(p, Kind::Float, 3));
            put(w, track(p + 20, Kind::Float, 4));
            put(w, track(p + 40, Kind::Float, 3));
        });
        writeTextures(w, out.textures);
        w.count(batches.size());
        for (const Batch& b : batches) put(w, b);
        if (request_.creature) w.count(0);
        else each(296, 492, w, [&](size_t p) { writeEmitter(w, p); });
    }

private:
    void readSequences() {
        const View::Array list = md_.array(28, 64);
        const auto row = [&](uint32_t i) { return list.offset + size_t(i) * 64; };
        const auto flagsOf = [&](uint32_t i) { return md_.at<uint32_t>(row(i) + 12); };
        std::map<uint32_t, uint32_t> files;                       // by id and variation
        if (const auto f = chunks_.find("AFID"); f != chunks_.end()) {
            for (size_t p = 0; p + 8 <= f->second.data.size(); p += 8) files[f->second.at<uint32_t>(p)] = f->second.at<uint32_t>(p + 4);
        }
        for (uint32_t i = 0; i < list.count; ++i) {
            Sequence s;
            s.id = md_.at<uint16_t>(row(i));
            s.duration = md_.at<uint32_t>(row(i) + 4);
            s.speed = md_.at<float>(row(i) + 8);
            s.loops = !(flagsOf(i) & 1);                          // others play once and hold
            if (md_.at<uint16_t>(row(i) + 2) != 0) continue;      // a variation
            uint32_t k = i;                                       // one can be another by a second name
            for (int step = 0; step < 8 && k < list.count && flagsOf(k) & 0x40; ++step) k = md_.at<uint16_t>(row(k) + 62);
            if (k >= list.count) continue;
            s.index = static_cast<uint16_t>(k);
            if (std::ranges::find(request_.sequences, request_.creature ? s.id : s.index) == request_.sequences.end()) continue;
            if (!(flagsOf(k) & 0x20)) {                           // its keys are in a file of their own
                const auto file = files.find(md_.at<uint32_t>(row(k)));
                if (file == files.end() || file->second == 0) continue;
                outside_[s.index] = file->second;
            }
            sequences_.push_back(s);
        }
    }

    // What holds an animation's keys: the model itself or a file of their own
    const View& keysOf(uint16_t sequence) const {
        const auto file = outside_.find(sequence);
        if (file == outside_.end()) return md_;
        Opened& o = opened_[sequence];
        if (o.bytes.empty()) {
            if (!read_(file->second, o.bytes) || o.bytes.empty()) throw BadFile("missing animation");
            o.keys = View{o.bytes};
            for (size_t at = 0; o.bytes.size() >= 4 && std::memcmp(o.bytes.data(), "AFM2", 4) == 0 && at + 8 <= o.bytes.size();) {
                const size_t size = std::min<size_t>(View{o.bytes}.at<uint32_t>(at + 4), o.bytes.size() - at - 8);
                if (std::memcmp(o.bytes.data() + at, "AFM2", 4) == 0) o.keys = View{std::span<const uint8_t>(o.bytes).subspan(at + 8, size)};
                at += 8 + size;
            }
        }
        return o.keys;
    }

    template <typename Each>
    void each(size_t header, size_t size, Writer& w, Each write) {
        const View::Array a = md_.array(header, size);
        w.count(a.count);
        for (uint32_t i = 0; i < a.count; ++i) write(a.offset + i * size);
    }

    Track track(size_t p, Kind kind, size_t width) const {
        Track t;
        const uint16_t interpolation = md_.at<uint16_t>(p);
        t.interpolate = interpolation != 0;
        t.loop = md_.at<int16_t>(p + 2);
        const View::Array times = md_.array(p + 4, 8), values = md_.array(p + 12, 8);
        const uint32_t lists = std::min(times.count, values.count);
        if (lists == 0) return t;
        const size_t parts = interpolation >= 2 ? 3 : 1;      // spline keys: value, in and out tangent
        const size_t size = kind == Kind::Byte ? 1 : kind == Kind::Fixed || kind == Kind::Rotation ? 2 : 4;
        const auto add = [&](uint16_t sequence) {
            for (const Track::Keys& k : t.keys) if (k.sequence == sequence) return;
            // A shorter list is shared by every animation; an empty entry means the default
            const size_t k = sequence < lists ? sequence : 0;
            const View& held = t.loop >= 0 ? md_ : keysOf(static_cast<uint16_t>(k));
            const View::Array at = held.inside(md_.array(times.offset + 8 * k), 4), from = held.inside(md_.array(values.offset + 8 * k), 1);
            const uint32_t n = std::min(at.count, from.count);
            if (n == 0) return;
            Track::Keys keys{sequence, {}, {}};
            for (uint32_t i = 0; i < n; ++i) {
                keys.times.push_back(held.at<uint32_t>(at.offset + size_t(i) * 4));
                const size_t v = from.offset + i * width * parts * size;
                if (kind == Kind::Gravity) { gravity(held, v, keys.values); continue; }
                for (size_t c = 0; c < width; ++c) keys.values.push_back(value(held, v + c * size, kind));
            }
            t.keys.push_back(std::move(keys));
        };
        if (t.loop >= 0) add(0);
        else for (const Sequence& s : sequences_) add(s.index);
        return t;
    }

    static float value(const View& from, size_t p, Kind kind) {
        switch (kind) {
            case Kind::Fixed: return static_cast<float>(rounded(from.at<int16_t>(p) / 32767.0));
            case Kind::Rotation: {
                const float v = from.at<int16_t>(p);
                return rounded((v < 0 ? v + 32768.0f : v - 32767.0f) / 32767.0f);
            }
            case Kind::Byte: return from.at<uint8_t>(p);
            default: return rounded(from.at<float>(p));
        }
    }

    // A direction in two bytes and a strength in two more
    static void gravity(const View& from, size_t p, std::vector<float>& out) {
        const double x = from.at<int8_t>(p) / 128.0, y = from.at<int8_t>(p + 1) / 128.0;
        const double z = from.at<int16_t>(p + 2) * 0.04238648;
        const double up = std::sqrt(std::max(0.0, 1.0 - (x * x + y * y))) * (z < 0 ? -1.0 : 1.0);
        for (double v : {x, y, up}) out.push_back(static_cast<float>(rounded(v * std::abs(z))));
    }

    static void put(Writer& w, const Track& t) {
        if (t.keys.empty()) { w.put(uint8_t(0)); return; }
        w.put(uint8_t(t.interpolate ? 2 : 1)).put(t.loop).count(t.keys.size());
        for (const Track::Keys& k : t.keys) {
            w.put(k.sequence).put(static_cast<uint32_t>(k.times.size()));
            for (uint32_t v : k.times) w.put(v);
            for (float v : k.values) w.put(v);
        }
    }

    static void put(Writer& w, const Batch& b) {
        w.put(b.start).put(b.count).put(b.priority).put(b.layer).put(b.flags).put(b.blend).put(b.combiner).put(b.edge)
            .put(b.colour).put(b.weight);
        for (size_t k = 0; k < 3; ++k) w.put(b.uv[k]).put(b.texture[k]).put(b.transform[k]);
    }

    void readBatches(uint32_t vertices, std::vector<uint32_t>& indices, std::vector<Batch>& out) {
        // Full detail first. Each level has its own run of vertices, one after another,
        // and counts from the start of its own.
        const View list = chunks_["SFID"];
        std::vector<uint8_t> skinFile, after;
        uint32_t base = 0;
        for (size_t at = 0; at + 4 <= list.data.size(); at += 4) {
            const uint32_t id = list.at<uint32_t>(at);
            if (id == 0) continue;
            if (skinFile.empty()) {
                if (!read_(id, skinFile)) throw BadFile("missing skin");
                continue;
            }
            const uint32_t step = View{skinFile}.at<uint32_t>(4);
            if (!read_(id, after)) throw BadFile("missing skin");
            if (uint64_t(base) + step + View{after}.at<uint32_t>(4) > vertices) break;   // its levels share one run
            skinFile.swap(after);
            base += step;
        }
        const View skin{skinFile};
        const View::Array lookup = skin.array(4, 2), corners = skin.array(12, 2), parts = skin.array(28, 48), draws = skin.array(36, 24);
        indices.reserve(corners.count);
        for (uint32_t i = 0; i < corners.count; ++i) {
            const uint16_t corner = skin.at<uint16_t>(corners.offset + size_t(i) * 2);
            if (corner >= lookup.count) throw BadFile("corner past the end");
            indices.push_back(skin.at<uint16_t>(lookup.offset + size_t(corner) * 2) + base);
        }
        const auto combo = [&](size_t header, size_t i) {
            const View::Array a = md_.array(header, 2);
            return i < a.count ? md_.at<uint16_t>(a.offset + i * 2) : kNone;
        };
        const View::Array materials = md_.array(112, 4);
        for (uint32_t i = 0; i < draws.count; ++i) {
            const size_t p = draws.offset + size_t(i) * 24;
            const auto field = [&](size_t at) { return skin.at<uint16_t>(p + at); };
            const uint16_t shader = field(2), part = field(4), material = field(10), stages = field(14);
            if (part >= parts.count || material >= materials.count) throw BadFile("part past the end");
            Batch b;
            b.priority = skin.at<int8_t>(p + 1);
            b.colour = field(8);
            b.layer = field(12);
            b.flags = md_.at<uint16_t>(materials.offset + size_t(material) * 4);
            b.blend = static_cast<uint8_t>(md_.at<uint16_t>(materials.offset + size_t(material) * 4 + 2));
            const size_t s = parts.offset + size_t(part) * 48;
            b.start = skin.at<uint16_t>(s + 8) + (uint32_t(skin.at<uint16_t>(s + 2)) << 16);
            b.count = skin.at<uint16_t>(s + 10);
            shade(shader, stages, combo(136, size_t(field(18)) + 2), b);
            for (size_t k = 0; k < b.stages; ++k) {
                b.texture[k] = combo(128, size_t(field(16)) + k);
                b.transform[k] = combo(152, size_t(field(22)) + k);
            }
            b.weight = combo(144, field(20));
            out.push_back(b);
        }
    }

    // Some layers ask for the second set of coordinates in a model that left it
    // empty. Read as it is, most would never be seen; they are laid out for the first.
    void fillSecondSet(const View::Array& vertices, const std::vector<uint32_t>& indices, Batch& b) const {
        constexpr size_t kSecondSet = 40;
        constexpr uint8_t first = 0, second = 1;
        const size_t end = std::min(indices.size(), size_t(b.start) + b.count);
        for (size_t i = b.start; i < end; ++i) {
            const size_t at = vertices.offset + size_t(indices[i]) * kVertex + kSecondSet;
            if (md_.at<float>(at) != 0.0f || md_.at<float>(at + 4) != 0.0f) return;
        }
        std::ranges::replace(b.uv, second, first);
    }

    static void shade(uint16_t shader, uint16_t stages, uint16_t thirdSet, Batch& b) {
        constexpr uint8_t first = 0, second = 1, environment = 2;
        if (shader & 0x8000) {
            const uint16_t id = shader & 0x7FFF;
            b.combiner = combiner(id == 0 ? "opaque_mod2xna_alpha" : id == 1 ? "opaque_addalpha" : id == 2 ? "opaque_addalpha_alpha"
                                  : id == 33 ? "mod_mod2x" : id == 34 ? "mod" : "mod_mod");
            b.edge = id == 21 || id == 33 || id == 34;
            b.stages = id == 34 ? 1 : 2;
            b.uv = {first, b.stages == 1 ? first : id <= 2 ? environment : second, first};
            return;
        }
        std::string name = shader >> 4 & 7 ? "mod" : "opaque";
        b.uv[0] = shader & 0x80 ? environment : first;
        b.stages = 1;
        if (stages > 1) {
            const int op = shader & 7;
            name += op == 3 ? "_add" : op == 4 ? "_mod2x" : op == 6 ? "_mod2xna" : op == 7 ? "_addna" : "_mod";
            b.uv[b.stages++] = shader & 8 ? environment : shader & 0x4000 ? second : first;
        }
        if (stages > 2) b.uv[b.stages++] = thirdSet == 1 ? second : first;   // multiplies, usually as a mask
        b.combiner = combiner(name);
    }

    // Each bone where Stand starts, or the first animation of a creature without it
    std::vector<Matrix> standing() const {
        const auto stand = std::ranges::find(sequences_, 0, &Sequence::id);
        const uint16_t sequence = stand != sequences_.end() ? stand->index : sequences_.empty() ? uint16_t(0) : sequences_.front().index;
        const View::Array bones = md_.array(44, 88);
        std::vector<Matrix> out;
        for (uint32_t i = 0; i < bones.count; ++i) {
            const size_t p = bones.offset + size_t(i) * 88;
            const auto start = [&](const Track& t, std::array<double, 4> v) {
                const auto keys = std::ranges::find(t.keys, t.loop >= 0 ? uint16_t(0) : sequence, &Track::Keys::sequence);
                if (keys != t.keys.end()) for (size_t c = 0; c < std::min<size_t>(4, keys->values.size()); ++c) v[c] = keys->values[c];
                return v;
            };
            const auto move = start(track(p + 16, Kind::Float, 3), {0, 0, 0, 0});
            const auto [x, y, z, w] = start(track(p + 36, Kind::Rotation, 4), {0, 0, 0, 1});
            const auto size = start(track(p + 56, Kind::Float, 3), {1, 1, 1, 0});
            const double turn[3][3] = {{1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)},
                                       {2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)},
                                       {2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)}};
            Matrix m{};
            for (size_t r = 0; r < 3; ++r) {
                double turned = 0;
                for (size_t c = 0; c < 3; ++c) {
                    m[r][c] = turn[r][c] * size[c];
                    turned += m[r][c] * md_.at<float>(p + 76 + c * 4);
                }
                m[r][3] = md_.at<float>(p + 76 + r * 4) + move[r] - turned;
            }
            const int16_t parent = md_.at<int16_t>(p + 8);
            if (parent >= static_cast<int>(i)) throw BadFile("bone before its parent");
            out.push_back(parent >= 0 ? multiply(out[static_cast<size_t>(parent)], m) : m);
        }
        return out;
    }

    void writeAttachments(Writer& w, const std::vector<Matrix>& pose) const {
        const View::Array list = md_.array(240, 40);
        std::vector<std::pair<uint32_t, std::array<double, 3>>> out;
        for (uint32_t i = 0; i < list.count; ++i) {
            const size_t p = list.offset + size_t(i) * 40;
            const uint32_t id = md_.at<uint32_t>(p);
            const uint16_t bone = md_.at<uint16_t>(p + 4);
            std::array<double, 3> at{md_.at<float>(p + 8), md_.at<float>(p + 12), md_.at<float>(p + 16)};
            if (request_.creature) {
                if (bone >= pose.size()) continue;
                at = transform(pose[bone], at, 1.0);
            }
            const auto known = std::ranges::find(out, id, &std::pair<uint32_t, std::array<double, 3>>::first);
            if (known != out.end()) known->second = at; else out.emplace_back(id, at);
        }
        w.count(out.size());
        for (const auto& [id, at] : out) {
            w.put(id);
            for (double v : at) w.put(static_cast<float>(threeDecimals(v)));
        }
    }

    void writeBones(Writer& w) {
        each(44, 88, w, [&](size_t p) {
            w.put(md_.at<uint32_t>(p + 4)).put(md_.at<int16_t>(p + 8));
            for (size_t c = 0; c < 3; ++c) w.put(md_.at<float>(p + 76 + c * 4));
            put(w, track(p + 16, Kind::Float, 3));
            put(w, track(p + 36, Kind::Rotation, 4));
            put(w, track(p + 56, Kind::Float, 3));
        });
    }

    void writeTextures(Writer& w, std::vector<uint32_t>& used) {
        const View ids = chunks_.contains("TXID") ? chunks_["TXID"] : View{};
        const View::Array slots = md_.array(80, 16);
        const uint32_t count = std::min<uint32_t>(slots.count, static_cast<uint32_t>(ids.data.size() / 4));
        w.count(count);
        for (uint32_t i = 0; i < count; ++i) {
            uint32_t file = ids.at<uint32_t>(size_t(i) * 4);
            const uint32_t kind = md_.at<uint32_t>(slots.offset + size_t(i) * 16);
            // Slots the creature's display fills in
            const size_t skin = kind >= 11 && kind <= 13 ? kind - 11 : kind == 5 ? 3 : 4;
            if (skin < 4 && request_.skins[skin] != 0) file = request_.skins[skin];
            w.put(file).put(static_cast<uint8_t>(md_.at<uint32_t>(slots.offset + size_t(i) * 16 + 4) & 3));
            if (file != 0) used.push_back(file);
        }
    }

    void writeCurve(Writer& w, size_t p, size_t width, Kind kind, double divide) const {
        const size_t size = kind == Kind::Float ? 4 : 2;
        const View::Array times = md_.array(p, 2), values = md_.array(p + 8, size);
        const uint32_t n = std::min(times.count, values.count);
        w.count(n);
        for (uint32_t i = 0; i < n; ++i) w.put(static_cast<float>(rounded(md_.at<uint16_t>(times.offset + size_t(i) * 2) / 32767.0)));
        for (size_t i = 0; i < n * width; ++i) {
            const size_t at = values.offset + i * size;
            const double v = kind == Kind::Float ? double(md_.at<float>(at) / static_cast<float>(divide))
                           : kind == Kind::Fixed ? md_.at<int16_t>(at) / divide : md_.at<uint16_t>(at) / divide;
            w.put(static_cast<float>(rounded(v)));
        }
    }

    void writeEmitter(Writer& w, size_t p) {
        const uint32_t flags = md_.at<uint32_t>(p + 4);
        const uint16_t texture = md_.at<uint16_t>(p + 22);
        const auto copy = [&](size_t at, int n = 1) { for (int i = 0; i < n; ++i) w.put(md_.at<float>(p + at + size_t(i) * 4)); };
        const auto number = [&](size_t at) { put(w, track(p + at, Kind::Float, 1)); };
        w.put(flags);
        copy(8, 3);
        w.put(md_.at<uint16_t>(p + 20));
        if (flags & 0x10000000) {      // three textures, multiplied
            w.put(uint8_t(3));
            for (int shift : {0, 5, 10}) w.put(static_cast<uint16_t>(texture >> shift & 31));
        } else {
            w.put(uint8_t(1)).put(texture);
        }
        w.put(md_.at<uint8_t>(p + 40)).put(md_.at<uint8_t>(p + 41));
        for (size_t at : {48, 50}) w.put(std::max<uint16_t>(md_.at<uint16_t>(p + at), 1));
        for (size_t at : {44, 45}) w.put(md_.at<int8_t>(p + at) / 32.0f);
        for (size_t at : {52, 72, 92, 112}) number(at);
        const bool vector = (flags & 0x800000) != 0;
        w.put(uint8_t(vector));
        put(w, track(p + 132, vector ? Kind::Gravity : Kind::Float, 1));
        number(152);
        copy(172);
        number(176);
        copy(196);
        for (size_t at : {200, 220, 240}) number(at);
        put(w, track(p + 456, Kind::Byte, 1));
        writeCurve(w, p + 260, 3, Kind::Float, 255);
        writeCurve(w, p + 276, 1, Kind::Fixed, 32767);
        writeCurve(w, p + 292, 2, Kind::Float, 1);
        writeCurve(w, p + 316, 1, Kind::Rotation, 1);     // plain 16-bit numbers
        copy(308, 2);
        copy(360, 2);                                     // modern effects keep the real size here
        copy(372, 5);
        for (size_t i = 0; i < 8; ++i) w.put(md_.at<int16_t>(p + 476 + i * 2) / 512.0f);
    }

    const ModelRequest& request_;
    const FileReader& read_;
    std::vector<uint8_t> file_;
    std::map<std::string, View> chunks_;
    View md_;
    std::vector<Sequence> sequences_;
    struct Opened { std::vector<uint8_t> bytes; View keys; };
    std::map<uint16_t, uint32_t> outside_;               // the files some animations are in
    mutable std::map<uint16_t, Opened> opened_;
};

}  // namespace

bool convertModel(const ModelRequest& request, const FileReader& read, ConvertedModel& out) {
    out = {};
    try {
        ModelFile(request, read).convert(out);
        return true;
    } catch (const BadFile&) {
        out = {};
        return false;
    }
}

bool convertTexture(std::span<const uint8_t> blp, uint32_t largest, ConvertedTexture& out) {
    out = {};
    if (blp.size() < 148 || std::memcmp(blp.data(), "BLP2", 4) != 0) return false;
    const View file{blp};
    const uint8_t encoding = blp[8], alpha = blp[9], kind = blp[10];
    out.format = kind == 0 ? (alpha ? 2 : 1) : kind == 1 ? 3 : kind == 7 ? 4 : 0;
    if (encoding != 2 || out.format == 0) return false;
    const uint32_t width = file.at<uint32_t>(12), height = file.at<uint32_t>(16);
    if (width == 0 || height == 0 || width > 16384 || height > 16384) return false;
    const auto offset = [&](size_t mip) { return file.at<uint32_t>(20 + mip * 4); };
    size_t first = 0;
    while (std::max(width, height) >> first > largest && first < 15 && offset(first + 1) != 0 && file.at<uint32_t>(84 + (first + 1) * 4) != 0) ++first;
    const size_t block = out.format < 3 ? 8 : 16;
    for (size_t mip = first; mip < 16 && offset(mip) != 0 && std::max(width, height) >> mip != 0; ++mip) {
        const size_t w = std::max(1u, width >> mip), h = std::max(1u, height >> mip);
        const size_t size = (w + 3) / 4 * ((h + 3) / 4) * block, at = offset(mip);
        if (at > blp.size() || size > blp.size() - at) break;
        out.data.insert(out.data.end(), blp.begin() + static_cast<std::ptrdiff_t>(at), blp.begin() + static_cast<std::ptrdiff_t>(at + size));
        ++out.mips;
    }
    out.width = static_cast<uint16_t>(std::max(1u, width >> first));
    out.height = static_cast<uint16_t>(std::max(1u, height >> first));
    return out.mips != 0;
}

}  // namespace game_files
