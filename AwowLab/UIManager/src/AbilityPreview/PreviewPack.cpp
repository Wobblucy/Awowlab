#include "AbilityPreview/PreviewPack.h"
#include "Geometry/PackFile.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace ability_preview {

namespace {

constexpr uint32_t kVersion = 7;
constexpr uint32_t kMaxBones = 1024;     // the first 256 can hold vertices

// Reads fields until one doesn't fit, then reads nothing more.
struct Reader {
    pack_file::Cursor c;
    bool ok = true;

    template <typename T>
    T get() {
        T v{};
        ok = ok && c.readT(v);
        return ok ? v : T{};
    }
    // A float that would poison the maths later makes the whole record bad
    float number() {
        const float v = get<float>();
        ok = ok && std::isfinite(v);
        return ok ? v : 0.0f;
    }
    template <size_t N>
    void numbers(std::array<float, N>& out) { for (float& v : out) v = number(); }

    std::string text() {
        std::string s;
        const uint16_t n = get<uint16_t>();
        ok = ok && c.readString(s, n);
        return s;
    }
    std::vector<float> floats(size_t count) {
        std::vector<float> v;
        ok = ok && c.readVector(v, count) && std::all_of(v.begin(), v.end(), [](float f) { return std::isfinite(f); });
        return v;
    }
    // `each` is called count times, stopping at the first failure
    template <typename T, typename Each>
    void list(std::vector<T>& out, size_t count, Each each) {
        for (size_t i = 0; i < count && ok; ++i) {
            T v{};
            each(v);
            if (ok) out.push_back(std::move(v));
        }
    }
};

Track readTrack(Reader& r, size_t width, size_t loops) {
    Track t;
    const uint8_t kind = r.get<uint8_t>();   // 0 no keys, 1 stepped, 2 interpolated
    if (kind == 0) return t;
    t.interpolate = kind == 2;
    t.globalLoop = r.get<int16_t>();
    r.ok = r.ok && kind <= 2 && t.globalLoop >= -1 && t.globalLoop < static_cast<int>(loops);
    r.list(t.keys, r.get<uint16_t>(), [&](Track::Keys& k) {
        k.sequence = r.get<uint16_t>();
        const uint32_t n = r.get<uint32_t>();
        r.ok = r.ok && n > 0 && r.c.readVector(k.times, n) && std::is_sorted(k.times.begin(), k.times.end());
        if (r.ok) k.values = r.floats(size_t(n) * width);
    });
    return t;
}

Curve readCurve(Reader& r, size_t width) {
    Curve c;
    const uint16_t n = r.get<uint16_t>();
    c.times = r.floats(n);
    c.values = r.floats(size_t(n) * width);
    return c;
}

PlaySegment readSegment(Reader& r) {
    PlaySegment s;
    s.at = r.get<int32_t>();
    s.sequence = r.get<uint16_t>();
    s.from = r.get<int32_t>();
    s.speed = r.number();
    s.duration = r.get<uint32_t>();
    s.loop = r.get<uint8_t>() != 0;
    return s;
}

TimelineItem readItem(Reader& r) {
    TimelineItem i;
    i.model = r.get<uint32_t>();
    i.spell = r.get<uint32_t>();
    const uint8_t on = r.get<uint8_t>();
    r.ok = r.ok && on <= 2;
    i.on = static_cast<TimelineItem::On>(on);
    i.attachment = r.get<int32_t>();
    i.fromAttachment = r.get<int32_t>();
    r.numbers(i.offset);
    r.numbers(i.castOffset);
    i.yaw = r.number();
    i.pitch = r.number();
    i.roll = r.number();
    i.scale = r.number();
    i.start = r.get<int32_t>();
    i.end = r.get<int32_t>();
    r.list(i.play, r.get<uint16_t>(), [&](PlaySegment& s) { s = readSegment(r); });
    r.list(i.release, r.get<uint16_t>(), [&](PlaySegment& s) { s = readSegment(r); });
    r.list(i.path, r.get<uint16_t>(), [&](std::array<float, 7>& k) { r.numbers(k); });
    r.ok = r.ok && !i.play.empty() && i.end >= i.start && i.path.size() != 1;
    return i;
}

Ability readAbility(Reader& r) {
    Ability a;
    a.spell = r.get<uint32_t>();
    const uint8_t confidence = r.get<uint8_t>();
    r.ok = r.ok && confidence <= static_cast<uint8_t>(Confidence::NothingToShow);
    a.confidence = static_cast<Confidence>(confidence);
    a.lengthMs = r.get<int32_t>();
    a.castMs = r.get<int32_t>();
    a.estimated = r.get<uint8_t>() != 0;
    a.facts = r.get<uint16_t>();
    a.moves = r.get<uint32_t>();
    a.name = r.text();
    a.description = r.text();
    a.adds = r.text();
    r.list(a.items, r.get<uint16_t>(), [&](TimelineItem& i) { i = readItem(r); });
    r.ok = r.ok && a.lengthMs >= 0 && a.castMs >= 0;
    return a;
}

Caster readCaster(Reader& r) {
    Caster c;
    c.name = r.text();
    c.model = r.get<uint32_t>();
    c.scale = r.number();
    c.standsIn = r.get<uint8_t>() != 0;
    r.list(c.acts, r.get<uint16_t>(), [&](Act& a) {
        a.spell = r.get<uint32_t>();
        const uint8_t when = r.get<uint8_t>();
        a.when = static_cast<Act::When>(when);
        a.lasts = r.get<int32_t>();
        r.list(a.play, r.get<uint16_t>(), [&](PlaySegment& s) { s = readSegment(r); });
        r.list(a.release, r.get<uint16_t>(), [&](PlaySegment& s) { s = readSegment(r); });
        r.ok = r.ok && when <= static_cast<uint8_t>(Act::When::Lasting) && a.lasts >= 0 && !a.play.empty();
    });
    r.ok = r.ok && c.scale > 0.0f;
    return c;
}

Phase readPhase(Reader& r, size_t abilities, size_t casters) {
    Phase p;
    p.name = r.text();
    r.list(p.entries, r.get<uint16_t>(), [&](PhaseEntry& e) {
        e.ability = r.get<uint16_t>();
        e.caster = r.get<uint8_t>();
        e.depth = r.get<uint8_t>();
        e.difficulties = r.get<uint8_t>();
        e.flags = r.get<uint32_t>();
        e.group = r.text();
        r.ok = r.ok && e.ability < abilities && e.caster < casters;
    });
    return p;
}

Emitter readEmitter(Reader& r, size_t loops) {
    Emitter e;
    const auto scalar = [&] { return readTrack(r, 1, loops); };
    e.flags = r.get<uint32_t>();
    r.numbers(e.position);
    e.bone = r.get<uint16_t>();
    r.list(e.textures, r.get<uint8_t>(), [&](uint16_t& t) { t = r.get<uint16_t>(); });
    e.blend = r.get<uint8_t>();
    e.type = r.get<uint8_t>();
    e.rows = r.get<uint16_t>();
    e.columns = r.get<uint16_t>();
    r.numbers(e.uvScale);
    e.speed = scalar();
    e.speedVariation = scalar();
    e.verticalRange = scalar();
    e.horizontalRange = scalar();
    e.gravityIsVector = r.get<uint8_t>() != 0;
    e.gravity = readTrack(r, e.gravityIsVector ? 3 : 1, loops);
    e.life = scalar();
    e.lifeVariation = r.number();
    e.rate = scalar();
    e.rateVariation = r.number();
    e.length = scalar();
    e.width = scalar();
    e.zSource = scalar();
    e.enabled = scalar();
    e.colour = readCurve(r, 3);
    e.alpha = readCurve(r, 1);
    e.scale = readCurve(r, 2);
    e.cell = readCurve(r, 1);
    r.numbers(e.scaleVariation);
    r.numbers(e.sizeRange);
    e.drag = r.number();
    e.baseSpin = r.number();
    e.baseSpinVariation = r.number();
    e.spin = r.number();
    e.spinVariation = r.number();
    r.numbers(e.scroll);
    r.ok = r.ok && e.rows > 0 && e.columns > 0 && e.blend <= 7 && (e.textures.size() == 1 || e.textures.size() == 3);
    return e;
}

Batch readBatch(Reader& r) {
    Batch b;
    b.firstIndex = r.get<uint32_t>();
    b.indexCount = r.get<uint32_t>();
    b.priority = r.get<int8_t>();
    b.layer = r.get<uint16_t>();
    b.flags = r.get<uint16_t>();
    b.blend = r.get<uint8_t>();
    const uint8_t combiner = r.get<uint8_t>();
    b.edgeFade = r.get<uint8_t>();
    b.colour = r.get<uint16_t>();
    b.weight = r.get<uint16_t>();
    for (size_t k = 0; k < 3; ++k) {
        b.uvSet[k] = r.get<uint8_t>();
        b.texture[k] = r.get<uint16_t>();
        b.uvTrack[k] = r.get<uint16_t>();
        r.ok = r.ok && b.uvSet[k] <= 2;
    }
    r.ok = r.ok && b.blend <= 7 && combiner < static_cast<uint8_t>(Combiner::Count);
    b.combiner = static_cast<Combiner>(combiner);
    return b;
}

// Models name colours, textures and so on by index. One past the end means
// "none" in the game's own files too, so it is cleared rather than refused.
void clearPastEnd(uint16_t& index, size_t count) {
    if (index >= count) index = kNone;
}

// A layer whose picture grows until its middle covers the whole surface reveals
// the first one. Added to it, it would paint the surface solid.
bool revealsTheFirst(const Batch& b, const Model& m) {
    if (b.combiner != Combiner::ModAdd || b.blend != 2 || b.uvTrack[1] == kNone) return false;
    for (const Track::Keys& k : m.uvTracks[b.uvTrack[1]].scale.keys) {
        if (k.values.size() >= 3 && std::abs(k.values[k.values.size() - 3]) < 0.1f) return true;
    }
    return false;
}

bool readModel(Reader& r, Model& m) {
    const uint16_t loops = r.get<uint16_t>();
    r.ok = r.ok && r.c.readVector(m.loops, loops);
    r.list(m.animations, r.get<uint16_t>(), [&](Animation& a) {
        a.id = r.get<uint16_t>();
        a.sequence = r.get<uint16_t>();
        a.duration = r.get<uint32_t>();
        a.loops = r.get<uint8_t>() != 0;
        a.speed = r.number();
    });
    for (uint16_t n = r.get<uint16_t>(); n > 0 && r.ok; --n) {
        const int32_t id = r.get<int32_t>();
        r.numbers(m.attachments[id]);
    }
    r.list(m.bones, r.get<uint16_t>(), [&](Bone& b) {
        b.flags = r.get<uint32_t>();
        b.parent = r.get<int16_t>();
        r.numbers(b.pivot);
        b.translation = readTrack(r, 3, loops);
        b.rotation = readTrack(r, 4, loops);
        b.scale = readTrack(r, 3, loops);
        // A child is posed from its parent's finished matrix
        r.ok = r.ok && b.parent >= -1 && b.parent < static_cast<int>(m.bones.size());
    });
    r.list(m.colours, r.get<uint16_t>(), [&](ColourTrack& c) {
        c.rgb = readTrack(r, 3, loops);
        c.alpha = readTrack(r, 1, loops);
    });
    r.list(m.weights, r.get<uint16_t>(), [&](Track& t) { t = readTrack(r, 1, loops); });
    r.list(m.uvTracks, r.get<uint16_t>(), [&](UvTrack& t) {
        t.translation = readTrack(r, 3, loops);
        t.rotation = readTrack(r, 4, loops);
        t.scale = readTrack(r, 3, loops);
    });
    r.list(m.textures, r.get<uint16_t>(), [&](ModelTexture& t) {
        t.id = r.get<uint32_t>();
        const uint8_t wrap = r.get<uint8_t>();
        t.repeatU = (wrap & 1) != 0;
        t.repeatV = (wrap & 2) != 0;
    });
    r.list(m.batches, r.get<uint16_t>(), [&](Batch& b) { b = readBatch(r); });
    r.list(m.emitters, r.get<uint16_t>(), [&](Emitter& e) { e = readEmitter(r, loops); });
    if (!r.ok || m.bones.empty() || m.bones.size() > kMaxBones) return false;

    for (Batch& b : m.batches) {
        if (b.firstIndex > m.indexCount || b.indexCount > m.indexCount - b.firstIndex) return false;
        clearPastEnd(b.colour, m.colours.size());
        clearPastEnd(b.weight, m.weights.size());
        for (uint16_t& t : b.texture) clearPastEnd(t, m.textures.size());
        for (uint16_t& t : b.uvTrack) clearPastEnd(t, m.uvTracks.size());
        if (revealsTheFirst(b, m)) b.combiner = Combiner::ModMod2x;
    }
    for (Emitter& e : m.emitters) {
        if (e.bone >= m.bones.size()) return false;
        for (uint16_t& t : e.textures) clearPastEnd(t, m.textures.size());
    }
    // The GPU follows these without checking
    for (uint32_t i = 0; i < m.indexCount; ++i) {
        if (m.indices[i] >= m.vertexCount) return false;
    }
    for (uint32_t i = 0; i < m.vertexCount; ++i) {
        for (uint8_t b : m.vertices[i].bones) {
            if (b >= m.bones.size()) return false;
        }
    }
    return true;
}

// count items of `each` bytes at offset, inside the file and 4-byte aligned
bool inside(uint64_t offset, uint64_t count, uint64_t each, size_t size) {
    return offset % 4 == 0 && offset <= size && count <= (size - offset) / each;
}

}  // namespace

size_t mipBytes(TextureFormat format, uint32_t width, uint32_t height, uint32_t mip) {
    const size_t w = std::max(1u, width >> mip), h = std::max(1u, height >> mip);
    if (format == TextureFormat::Rgba8) return w * h * 4;
    const size_t block = format == TextureFormat::Bc1 || format == TextureFormat::Bc1Alpha ? 8 : 16;
    return ((w + 3) / 4) * ((h + 3) / 4) * block;
}

void PreviewPack::takeWords(const PreviewPack& newer) {
    if (newer.encounterId_ != encounterId_) return;
    for (Ability& mine : abilities_) {
        const auto a = std::ranges::find(newer.abilities_, mine.spell, &Ability::spell);
        if (a == newer.abilities_.end()) continue;
        mine.name = a->name;
        mine.description = a->description;
        mine.estimated = a->estimated;
        mine.facts = a->facts;
    }
}

bool PreviewPack::load(const std::string& path) {
    size_t size = 0;
    std::shared_ptr<const uint8_t> bytes = pack_file::open(path, size);
    return load(std::move(bytes), size);
}

bool PreviewPack::load(std::shared_ptr<const uint8_t> bytes, size_t size) {
    madeByOlder_ = false;
    if (!bytes) return false;

    Reader r{{bytes.get(), size}};
    PreviewPack next;
    char magic[4] = {};
    if (!r.c.read(magic, 4) || std::memcmp(magic, "AWAP", 4) != 0) return false;
    const uint32_t version = r.get<uint32_t>();
    madeByOlder_ = r.ok && version < kVersion;
    if (version != kVersion) return false;
    next.encounterId_ = r.get<uint32_t>();
    const uint32_t abilityCount = r.get<uint32_t>();
    const uint32_t modelCount = r.get<uint32_t>();
    const uint32_t textureCount = r.get<uint32_t>();
    next.build_ = r.text();
    next.encounterName_ = r.text();
    r.list(next.abilities_, abilityCount, [&](Ability& a) { a = readAbility(r); });
    r.list(next.casters_, r.get<uint16_t>(), [&](Caster& c) { c = readCaster(r); });
    r.list(next.phases_, r.get<uint16_t>(), [&](Phase& p) {
        p = readPhase(r, next.abilities_.size(), next.casters_.size());
    });

    for (uint32_t i = 0; i < modelCount && r.ok; ++i) {
        const uint32_t id = r.get<uint32_t>();
        ModelEntry e;
        e.offset = r.get<uint64_t>();
        e.size = r.get<uint32_t>();
        e.vertices = r.get<uint64_t>();
        e.vertexCount = r.get<uint32_t>();
        e.indices = r.get<uint64_t>();
        e.indexCount = r.get<uint32_t>();
        // One bad entry is left out; the rest still play
        if (r.ok && inside(e.offset, e.size, 1, size) && inside(e.vertices, e.vertexCount, sizeof(EffectVertex), size) &&
            inside(e.indices, e.indexCount, sizeof(uint32_t), size)) {
            next.modelEntries_[id] = e;
        }
    }
    for (uint32_t i = 0; i < textureCount && r.ok; ++i) {
        const uint32_t id = r.get<uint32_t>();
        TextureView t;
        t.width = r.get<uint16_t>();
        t.height = r.get<uint16_t>();
        t.mips = r.get<uint8_t>();
        const uint8_t format = r.get<uint8_t>();
        const uint64_t offset = r.get<uint64_t>();
        t.size = r.get<uint32_t>();
        if (!r.ok || format >= static_cast<uint8_t>(TextureFormat::Count) || t.width == 0 || t.height == 0 ||
            t.width > 4096 || t.height > 4096 || t.mips == 0 || (std::max(t.width, t.height) >> (t.mips - 1)) == 0 ||
            !inside(offset, t.size, 1, size)) {
            continue;
        }
        t.format = static_cast<TextureFormat>(format);
        size_t needed = 0;
        for (uint32_t mip = 0; mip < t.mips; ++mip) needed += mipBytes(t.format, t.width, t.height, mip);
        if (needed != t.size) continue;
        t.data = bytes.get() + offset;
        next.textures_[id] = t;
    }
    if (!r.ok) return false;

    next.bytes_ = std::move(bytes);
    *this = std::move(next);
    return true;
}

void PreviewPack::enlarge(const std::function<float(uint32_t display)>& times) {
    for (Caster& c : casters_) {
        if (isCreature(c.model)) c.scale *= times(c.model - kCreature);
    }
    for (Ability& a : abilities_) {
        for (TimelineItem& i : a.items) {
            if (isCreature(i.model)) i.scale *= times(i.model - kCreature);
        }
    }
}

const Model* PreviewPack::model(uint32_t id) const {
    if (const auto known = models_.find(id); known != models_.end()) return known->second.get();
    std::unique_ptr<Model>& slot = models_[id];
    const auto entry = modelEntries_.find(id);
    if (entry == modelEntries_.end()) return nullptr;

    const ModelEntry& e = entry->second;
    auto m = std::make_unique<Model>();
    m->id = id;
    m->vertices = reinterpret_cast<const EffectVertex*>(bytes_.get() + e.vertices);
    m->vertexCount = e.vertexCount;
    m->indices = reinterpret_cast<const uint32_t*>(bytes_.get() + e.indices);
    m->indexCount = e.indexCount;
    Reader r{{bytes_.get() + e.offset, e.size}};
    if (readModel(r, *m)) slot = std::move(m);
    return slot.get();
}

const TextureView* PreviewPack::texture(uint32_t id) const {
    const auto it = textures_.find(id);
    return it == textures_.end() ? nullptr : &it->second;
}

}  // namespace ability_preview
