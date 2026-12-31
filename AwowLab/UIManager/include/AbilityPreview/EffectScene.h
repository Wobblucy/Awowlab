#pragma once
#include "AbilityPreview/PreviewPack.h"
#include <array>
#include <cstdint>
#include <optional>
#include <vector>

// What an ability looks like at a moment in time: which models are out, how
// they are posed and tinted, and where their particles are. Plain data with no
// Vulkan in it; AbilityPreviewRenderer draws it. Ported from
// tools/ability-preview/prototype/viewer.js, which stays the reference.
//
// Yards, Z up. On its own stage the boss and the spot it aims at have fixed places;
// openOnMap puts an ability where a replay says it happened.
namespace ability_preview {

using Vec3 = std::array<float, 3>;
using Vec4 = std::array<float, 4>;
using Mat4 = std::array<float, 16>;   // column-major

Mat4 multiply(const Mat4& a, const Mat4& b);
Vec3 transformPoint(const Mat4& m, const Vec3& p);

struct Camera {
    Vec3 eye{}, back{}, right{}, up{};
    Mat4 view{}, projection{};        // Vulkan clip space: Y down, depth 0 to 1

    static Camera look(const Vec3& eye, const Vec3& at, float verticalFov, float aspect);
};

// How far to move `camera` straight back so every point is just in the picture;
// negative when it could be closer
float pullBack(const Camera& camera, const std::vector<Vec3>& points, float margin);

// Where an item is in its animations
struct Clock {
    uint16_t sequence = 0;
    double time = 0.0;                // ms into the sequence
    double loopTime = 0.0;            // ms for the model's free-running loops
};

// A creature on its way from one animation into another
struct BodyPose {
    Clock now, before;
    float share = 1;                  // of `now`; the rest is still `before`
};

// Value of a track at a moment, `width` floats into out
void sample(const Track& track, const Clock& clock, const std::vector<uint32_t>& loops, int width,
            const float* fallback, float* out);

// False when the item isn't on stage at `time` (ms from the ability's start)
bool clockAt(const TimelineItem& item, double time, Clock& out);

// How far a creature reaches as it stands, in its model's own yards
struct Reach { Vec3 low{}, high{}; };
Reach reachOf(const Model& model);

// Where the units are from `ms` on, on the ground; in between, they walk
struct Place {
    double ms = 0;
    Vec3 caster{}, target{};
    float casterYaw = 0, targetYaw = 0;

    bool operator==(const Place&) const = default;
};

// Who the replay knows the whereabouts of. What belongs to anyone else isn't shown.
struct MapStage {
    std::vector<Place> places;        // by time, never empty
    bool hasCaster = false, hasTarget = false;
    bool facesFarEnd = false;         // one unit is known; the other's place is where it faces, for beams
    bool turnsWithCaster = false;     // one drawn from the caster, whichever way it looks by now
    const Model* body = nullptr;      // the caster's, where the replay draws it: what belongs in its hand goes there
    float bodyScale = 1;

    bool operator==(const MapStage&) const = default;
};

struct ParticleVertex {
    float position[3];
    float uv[4];                      // first and second texture
    float uvThird[2];
    float colour[4];
};

struct ParticleDraw {
    const Model* model = nullptr;
    const Emitter* emitter = nullptr;
    uint32_t firstVertex = 0, vertexCount = 0;
};

class EffectScene {
public:
    struct Particle {
        Vec3 position{}, velocity{};
        float age = 0, life = 0, size = 1;
        std::array<float, 2> stretch{1, 1};
        float angle = 0, spin = 0;
        int cell = 0;
        Vec4 uv{}, scroll{};
    };
    struct EmitterState {
        std::vector<Particle> live;
        float owed = 0;               // particles due but not yet out
        Mat4 matrix{};
        float size = 1;
    };
    struct Instance {
        const Model* model = nullptr;
        std::optional<TimelineItem> source;     // as the ability has it, which may be gone by now; none for the caster's body
        TimelineItem item;            // turned and sized for where it is
        float aside = 0;              // yards to the left of where the item has it
        float lift = 0;
        Vec3 from{}, to{};            // a missile's flight; `to` alone for the rest
        uint32_t random = 0;
        // As of the last seek
        bool visible = false;
        Clock clock;
        BodyPose body;                // of the caster, which has no timeline
        bool still = false;           // its bones are as `body` has them, whatever the camera does
        float fade = 1;
        Mat4 root{};
        std::vector<Mat4> bones;
        std::vector<EmitterState> emitters;
    };
    struct Draw {
        const Instance* instance = nullptr;
        const Batch* batch = nullptr;
    };

    // Puts the caster on stage and gets the ability ready to play from 0. The
    // pack must outlive the scene. False when the caster's model can't be used.
    bool open(const PreviewPack& pack, const Ability& ability, const Caster& caster);
    // The same out on a replay's map: without the body, and the units may move. `ability`
    // must outlive the scene. False when there is nothing to show.
    bool openOnMap(const PreviewPack& pack, const Ability& ability, MapStage stage);
    // A creature on its own, for moveBody to put where the replay has it
    bool openBody(const PreviewPack& pack, const Caster& who);
    void moveBody(const Vec3& at, float yaw, float scale);
    // The caster of what openOnMap opened now looks this way
    void turnCaster(float yaw);
    // Without this, the caster stands still
    void poseBody(const BodyPose& pose);
    void standStill();
    const Model* body() const { return !instances_.empty() && !instances_.front().source ? instances_.front().model : nullptr; }
    // Whether creatures an ability brings in move as they stand; from the next open on
    void setCreaturesMove(bool move) { creaturesMove_ = move; }
    void close();

    // Moves to `ms`. Particles are simulated in fixed steps, so a moment looks
    // the same however it was reached; going back replays from the start.
    void seek(double ms, const Camera& camera);

    // Points on everything the ability shows from start to end, seen from
    // `camera`, for framing it. Leaves the scene at 0.
    std::vector<Vec3> extent(const Camera& camera);

    int32_t lengthMs() const { return lengthMs_; }
    float casterHeight() const { return casterHeight_; }
    double time() const { return time_; }
    const std::vector<Instance>& instances() const { return instances_; }

    // Mesh draws in order: solid ones, then see-through ones from far to near
    void draws(const Camera& camera, std::vector<Draw>& out) const;
    void particles(const Camera& camera, std::vector<ParticleVertex>& vertices,
                   std::vector<ParticleDraw>& out) const;

    static Vec4 colour(const Instance& instance, const Batch& batch);
    // The 2x3 texture coordinate transform, columns first
    static std::array<float, 6> uvTransform(const Instance& instance, uint16_t uvTrack);

private:
    void add(const Model& model, const TimelineItem* source, float lift);
    void addBody(const Model& model);
    void addItems(const PreviewPack& pack, const Ability& ability, float lift);
    void lineUp();
    void aim(Instance& instance, const Place& at) const;
    Place placeAt(double time) const;
    void pose(Instance& instance, double time, const Camera& camera) const;
    void step(Instance& instance, double time, float seconds) const;
    void restart();

    std::vector<Instance> instances_;
    MapStage stage_;
    const Model* body_ = nullptr;     // the caster's, where its attachments are
    float bodyScale_ = 1, hover_ = 0;
    int32_t lengthMs_ = 0;
    float casterHeight_ = 0;          // yards
    int64_t ticks_ = -1;              // simulated so far
    double time_ = 0;
    bool creaturesMove_ = false;
};

}  // namespace ability_preview
