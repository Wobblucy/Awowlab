#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

// One boss's abilities as the preview plays them (.awap): what each does, when
// its models appear, and the models and textures themselves. Written by
// tools/ability-preview/pack_preview.py, whose layout this must match.
//
// Little-endian, offsets absolute, vertex, index and texture data 4-byte aligned:
//   'AWAP' u32 version  u32 encounterId
//   u32 abilityCount  u32 modelCount  u32 textureCount  str build  str encounter
//   abilities, casters, phases, one after another (the read functions in the .cpp)
//   models:   [u32 id, u64 offset, u32 size, u64 vertices, u32 vertexCount,
//              u64 indices, u32 indexCount] * modelCount
//   textures: [u32 id, u16 width, u16 height, u8 mips, u8 format, u64 offset,
//              u32 size] * textureCount
// A str is u16 length and UTF-8 bytes.
namespace ability_preview {

// An animated value: keyframes per sequence, or one global loop shared by all.
struct Track {
    struct Keys {
        uint16_t sequence = 0;
        std::vector<uint32_t> times;   // ms, ascending
        std::vector<float> values;     // width floats per time
    };
    bool interpolate = false;
    int16_t globalLoop = -1;           // index into Model::loops, or -1
    std::vector<Keys> keys;            // empty: always the default
};

// A value over a particle's life, 0 to 1.
struct Curve {
    std::vector<float> times;
    std::vector<float> values;
};

constexpr uint16_t kNone = 0xFFFF;

// Beams are made by effect_meshes.py: ids from BEAM up. One hangs on the caster
// and reaches for the target.
// A creature: the rest of its id is its display in the game
constexpr uint32_t kCreature = 0x40000000;
constexpr bool isCreature(uint32_t model) { return model >= kCreature; }
constexpr bool isBeam(uint32_t model) { return model >= 0x30000000 && model < 0x40000000; }

struct Bone {
    uint32_t flags = 0;
    int16_t parent = -1;               // always an earlier bone
    std::array<float, 3> pivot{};
    Track translation, rotation, scale;
};

struct ColourTrack { Track rgb, alpha; };
struct UvTrack { Track translation, rotation, scale; };

enum class Combiner : uint8_t {
    Opaque, Mod, ModMod, ModMod2x, ModMod2xNa, ModAdd, ModAddNa, OpaqueMod, OpaqueMod2x, OpaqueMod2xNa,
    OpaqueAdd, OpaqueAddNa, OpaqueMod2xNaAlpha, OpaqueAddAlpha, OpaqueAddAlphaAlpha, Count
};

// One draw of a model: a run of indices with its material.
struct Batch {
    uint32_t firstIndex = 0, indexCount = 0;
    int8_t priority = 0;
    uint8_t blend = 0;                 // M2 blend mode, 0 to 7
    uint8_t edgeFade = 0;
    Combiner combiner = Combiner::Opaque;
    uint16_t layer = 0;
    uint16_t flags = 0;                // 1 unlit, 4 two-sided, 8 no depth test, 0x10 no depth write
    uint16_t colour = kNone, weight = kNone;
    std::array<uint8_t, 3> uvSet{};    // 0 first, 1 second, 2 environment
    std::array<uint16_t, 3> texture{kNone, kNone, kNone};   // into Model::textures
    std::array<uint16_t, 3> uvTrack{kNone, kNone, kNone};
};

struct Emitter {
    uint32_t flags = 0;
    std::array<float, 3> position{};
    uint16_t bone = 0;
    std::vector<uint16_t> textures;    // one, or three when they are multiplied
    uint8_t blend = 0, type = 0;
    uint16_t rows = 1, columns = 1;
    std::array<float, 2> uvScale{};
    bool gravityIsVector = false;
    Track speed, speedVariation, verticalRange, horizontalRange, gravity, life, rate, length, width, zSource, enabled;
    float lifeVariation = 0, rateVariation = 0;
    Curve colour, alpha, scale, cell;
    std::array<float, 2> scaleVariation{}, sizeRange{};
    float drag = 0, baseSpin = 0, baseSpinVariation = 0, spin = 0, spinVariation = 0;
    std::array<float, 8> scroll{};
};

// The model file's own vertex layout, straight from the pack to the GPU.
struct EffectVertex {
    float position[3];
    uint8_t weights[4];
    uint8_t bones[4];
    float normal[3];
    float uv[4];
};
static_assert(sizeof(EffectVertex) == 48);

struct ModelTexture {
    uint32_t id = 0;                   // 0: none, drawn white
    bool repeatU = false, repeatV = false;
};

// One of a model's animations, by its id in the game: 0 is standing
struct Animation {
    uint16_t id = 0;
    uint16_t sequence = 0;             // of its keys
    uint32_t duration = 0;             // ms
    bool loops = false;                // others play once and hold
    float speed = 0;                   // yards a second it is made for, at the model's own size
};

struct Model {
    uint32_t id = 0;
    std::vector<Animation> animations;
    std::vector<uint32_t> loops;
    std::unordered_map<int32_t, std::array<float, 3>> attachments;
    std::vector<Bone> bones;           // never empty
    std::vector<ColourTrack> colours;
    std::vector<Track> weights;
    std::vector<UvTrack> uvTracks;
    std::vector<ModelTexture> textures;
    std::vector<Batch> batches;
    std::vector<Emitter> emitters;

    const Animation* animation(uint16_t wanted) const {
        for (const Animation& a : animations) if (a.id == wanted) return &a;
        return nullptr;
    }

    // Into the mapped pack
    const EffectVertex* vertices = nullptr;
    uint32_t vertexCount = 0;
    const uint32_t* indices = nullptr;
    uint32_t indexCount = 0;
};

// A stretch of one animation within an item's life. Negative speed runs it, and
// the model's free-running loops, backwards.
struct PlaySegment {
    int32_t at = 0;                    // ms from the item's start
    uint16_t sequence = 0;
    int32_t from = 0;
    float speed = 1.0f;
    uint32_t duration = 0;
    bool loop = false;

    bool operator==(const PlaySegment&) const = default;
};

struct TimelineItem {
    enum class On : uint8_t { Caster, Target, Missile };
    uint32_t model = 0;
    uint32_t spell = 0;
    On on = On::Target;
    int32_t attachment = -1, fromAttachment = -1;
    std::array<float, 3> offset{}, castOffset{};
    float yaw = 0, pitch = 0, roll = 0, scale = 1;
    int32_t start = 0, end = 0;
    std::vector<PlaySegment> play;     // never empty
    std::vector<PlaySegment> release;  // plays once the item ends
    // Missile flight, evenly spaced: front, right, up, yaw, pitch, roll, scale
    std::vector<std::array<float, 7>> path;

    bool operator==(const TimelineItem&) const = default;
};

// How the effect was tied to the ability, most certain first.
enum class Confidence : uint8_t { Direct, Tooltip, Encounter, NameMatch, NothingToShow };

// Bit order of PhaseEntry::difficulties
enum class Difficulty : uint8_t { RaidFinder, Normal, Heroic, Mythic, Count };

// What an ability does to players, where its spell data says so outright. Bit order
// of Ability::facts, and of FACTS in tools/ability-preview/spell_facts.py
enum class Fact : uint8_t {
    MindControl, AbsorbsHealing, CutsHealing, Stuns, Silences, Roots, Fears, Slows, KnocksBack, PullsIn, Kills,
    Magic, Curse, Disease, Poison, ShieldsCaster, Count
};

struct Ability {
    uint32_t spell = 0;
    Confidence confidence = Confidence::NothingToShow;
    int32_t lengthMs = 0;
    int32_t castMs = 0;                // its cast time; 0 when instant
    bool estimated = false;            // the description holds worked-out damage, one per Difficulty
    uint16_t facts = 0;                // bit per Fact
    uint32_t moves = 0;                // the spell of the same name its caster moves for, when not this one
    std::string name, description;
    std::string adds;                  // names of the creatures it brings in, or empty
    std::vector<TimelineItem> items;

    bool has(Fact f) const { return (facts >> static_cast<int>(f) & 1) != 0; }
};

// How a creature moves for one of its spells. Warcraft Logs' id for a swing is kMelee.
struct Act {
    enum class When : uint8_t { WindUp, Release, Lasting };
    uint32_t spell = 0;
    When when = When::WindUp;
    int32_t lasts = 0;                 // ms; 0 when its data doesn't say
    std::vector<PlaySegment> play;     // never empty
    std::vector<PlaySegment> release;  // plays after that
};
constexpr uint32_t kMelee = 1;

// A creature that uses abilities, in the boss's place
struct Caster {
    std::string name;
    uint32_t model = 0;
    float scale = 1.0f;
    bool standsIn = false;             // the boss's model, for a creature whose own can't be used
    std::vector<Act> acts;
};

// The boss guide's marks on an ability, and ours on one the guide leaves out
enum GuideFlag : uint32_t {
    kForTanks = 0x1, kForDamage = 0x2, kForHealers = 0x4, kDeadly = 0x10, kImportant = 0x20, kInterruptible = 0x40,
    kOurBody = 0x20000000,             // done by a body the guide doesn't have, drawn smaller than in the game
    kNotInGuide = 0x40000000, kSeenInPull = 0x80000000
};

// One line of the ability list. An ability used in two phases has one in each.
struct PhaseEntry {
    uint16_t ability = 0;              // into abilities()
    uint8_t caster = 0;                // into casters()
    uint8_t depth = 0;                 // how far below another ability it belongs
    uint8_t difficulties = 0;          // bit per Difficulty
    uint32_t flags = 0;                // GuideFlag
    std::string group;                 // heading within the phase, or empty

    // On this difficulty and none below it
    bool startsAt(Difficulty d) const {
        const unsigned bit = 1u << static_cast<int>(d);
        return (difficulties & bit) != 0 && (difficulties & (bit - 1)) == 0;
    }
};

struct Phase {
    std::string name;                  // empty for a boss without phases
    std::vector<PhaseEntry> entries;
};

enum class TextureFormat : uint8_t { Rgba8, Bc1, Bc1Alpha, Bc2, Bc3, Count };

struct TextureView {
    uint16_t width = 0, height = 0;
    uint8_t mips = 0;
    TextureFormat format = TextureFormat::Rgba8;
    const uint8_t* data = nullptr;     // every mip, largest first
    uint32_t size = 0;
};

// Bytes one mip level takes.
size_t mipBytes(TextureFormat format, uint32_t width, uint32_t height, uint32_t mip);

class PreviewPack {
public:
    // Reads the abilities and the directory. Models are read when asked for.
    // False on any structural error, and then keeps what was loaded before.
    bool load(const std::string& path);
    // The same from memory, 4-byte aligned; keeps the bytes for as long as it needs them
    bool load(std::shared_ptr<const uint8_t> bytes, size_t size);
    // The words alone, from the recipe the packs of a boss are made with
    bool loadWords(const std::filesystem::path& recipeFile);
    // The last load failed because an earlier AwowLab made the file
    bool madeByOlder() const { return madeByOlder_; }

    // The words of another pack of the same boss, for the abilities both have: art a player made with an earlier
    // AwowLab then says what this one knows
    void takeWords(const PreviewPack& newer);

    // Makes each creature as many times bigger as `times` says for its display
    void enlarge(const std::function<float(uint32_t display)>& times);

    // Null when it isn't in the pack or its data is bad. Kept until releaseModels.
    const Model* model(uint32_t id) const;
    const TextureView* texture(uint32_t id) const;
    void releaseModels() { models_.clear(); }

    uint32_t encounterId() const { return encounterId_; }
    const std::string& build() const { return build_; }
    const std::string& encounterName() const { return encounterName_; }
    const std::vector<Ability>& abilities() const { return abilities_; }
    const std::vector<Caster>& casters() const { return casters_; }
    const std::vector<Phase>& phases() const { return phases_; }

private:
    struct ModelEntry {
        uint64_t offset = 0, vertices = 0, indices = 0;
        uint32_t size = 0, vertexCount = 0, indexCount = 0;
    };
    std::shared_ptr<const uint8_t> bytes_;
    bool madeByOlder_ = false;
    uint32_t encounterId_ = 0;
    std::string build_, encounterName_;
    std::vector<Ability> abilities_;
    std::vector<Caster> casters_;
    std::vector<Phase> phases_;
    std::unordered_map<uint32_t, ModelEntry> modelEntries_;
    std::unordered_map<uint32_t, TextureView> textures_;
    // Null for one that failed, so it is only tried once
    mutable std::unordered_map<uint32_t, std::unique_ptr<Model>> models_;
};

}  // namespace ability_preview
