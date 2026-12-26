#pragma once
#include "AbilityPreview/EffectScene.h"
#include <cstdint>
#include <optional>
#include <vector>

namespace ability_preview {

// A cast of a creature's, in ms. An instant one starts when it ends.
struct Cast {
    uint32_t spell = 0;
    int32_t start = 0, end = 0;
    bool finished = true;
};

// Which of its animations a creature is in as time goes on: casting, falling, getting
// about or standing. Casts and falling depend on the time alone, so jumping about in a
// replay always shows the same; steps carry on from the frame before.
class CreatureMotion {
public:
    CreatureMotion() = default;
    // `model` must outlive this
    CreatureMotion(const Model& model, const std::vector<Act>& acts, std::vector<Cast> casts);

    // From when it is dead, or not
    void setDeath(std::optional<int32_t> ms) { death_ = ms; }
    // How long falling takes; 0 when it has no animation for it
    int32_t fallMs() const;

    // `speed` is over the ground, in yards a second for a creature at its own size
    BodyPose at(double ms, float speed);

private:
    struct Move {                        // what an act does for one cast
        TimelineItem item;
        int32_t until = 0;               // with what follows it
        uint8_t rank = 0;                // among those that start together
    };
    struct Doing {
        const void* what = nullptr;      // tells one thing from another
        size_t part = 0;
        Clock clock;
    };

    const Move* moveAt(double ms) const;
    Doing doingAt(double ms, float speed);

    const Model* model_ = nullptr;
    std::vector<Move> moves_;            // by when they start
    std::vector<int32_t> swings_;        // when it hits with its weapon or claws
    std::optional<int32_t> death_;

    // From the frame before
    bool started_ = false;
    double lastMs_ = 0, stride_ = 0, changedMs_ = 0;
    Doing doing_;
    Clock before_;
};

// The caster using an ability once, from 0 on
CreatureMotion motionFor(const PreviewPack& pack, const Ability& ability, const Caster& who);

}  // namespace ability_preview
