#pragma once

#include "PlayAlong/UserCloneActor.h"
#include "PlayAlong/PlayAlongInputHandler.h"
#include "PlayAlong/PlayAlongKeybindSettings.h"
#include "PlayAlong/PlayAlongFeedbackSystem.h"
#include "InterpolatedPosition.h"
#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <cstdint>
#include <imgui.h>

class ActorColorGenerator;
class Camera3D;
class PlaybackController;
class SpellCastDatabase;
class SpellIconLoader;

namespace PlayAlong {

// Play Along over the replay. The replay keeps drawing the pull and hides
// its own windows; this adds the clone the user walks with WASD, scores
// their key presses against the casts in the log, drives the camera behind
// the clone, and draws the practice band along the bottom.
class PlayAlongLayer {
public:
    PlayAlongLayer(std::string playerGuid, std::string playerName, const PlayAlongKeybindSettings& keybinds,
                   const SpellCastDatabase* casts, ActorColorGenerator& colours);

    // Once a frame, after the clock has moved: keys, mouse, the countdown,
    // scoring, the clone and the camera
    void update(PlaybackController& playback, Camera3D& camera, float deltaTime);

    // Run over the replay's positions each time they are worked out: adds the
    // clone, marks the player being practised and dims the rest of the raid
    void adjustPositions(std::unordered_map<std::string_view, InterpolatedPosition>& positions);

    // The practice band, and the countdown over the scene
    void render(PlaybackController& playback, SpellIconLoader* icons);

    // Esc and a yes: back to the plain replay
    bool wantsToStop() const { return stopRequested_; }

    // The band's height, which the scene loses at the bottom
    static float bandHeight();

    const std::string& playerGuid() const { return playerGuid_; }

#if AWOWLAB_UI_CAPTURE
    // Filming: no sounds, and the clone walks after the player being practised.
    // Returns where the clone stands.
    std::pair<float, float> followForCapture() {
        audioFeedback_ = false;
        constexpr float kStep = 0.08f;
        if (ghost_) {
            clone_.setPosition(clone_.getX() + (ghost_->x - clone_.getX()) * kStep,
                               clone_.getY() + (ghost_->y - clone_.getY()) * kStep);
        }
        return {clone_.getX(), clone_.getY()};
    }
    // For a film played by hand: the clone's x and y, which way W goes, then the
    // player's x and y. No sounds either.
    std::optional<std::array<float, 5>> spotForCapture() {
        silentForCapture_ = true;
        if (!ghost_) return std::nullopt;
        return std::array{clone_.getX(), clone_.getY(), clone_.getFacing(), ghost_->x, ghost_->y};
    }
    // The casts it waits for: when, and on which ImGuiKey
    std::vector<std::pair<int32_t, int>> castsForCapture() const {
        std::vector<std::pair<int32_t, int>> casts;
        for (const ExpectedCast& cast : feedback_.getExpectedCasts()) {
            casts.emplace_back(cast.timestampMs, keybinds_.getKeybind(cast.spellId).imguiKey);
        }
        return casts;
    }
#endif

private:
#if AWOWLAB_UI_CAPTURE
    bool silentForCapture_ = false;
#endif
    void startCountdown(PlaybackController& playback);
    void checkKeybindPresses(const PlaybackController& playback);
    void playFeedbackSound(FeedbackResult result) const;
    std::optional<int32_t> findNextBoundCastTime(int32_t afterTimeMs) const;

    void renderWhoLine(PlaybackController& playback, float left, float right, float top, float height);
    void renderResult(const PlaybackController& playback, ImVec2 at, float width, SpellIconLoader* icons);
    void renderLane(int32_t now, ImVec2 min, ImVec2 max, SpellIconLoader* icons);
    void renderScore(int32_t now, ImVec2 at, float width);
    void renderPullRow(PlaybackController& playback, float left, float right, float top, float height);

    std::string playerGuid_;
    std::string playerName_;
    PlayAlongKeybindSettings keybinds_;
    const SpellCastDatabase* casts_ = nullptr;
    const ActorColorGenerator& colours_;

    UserCloneActor clone_;
    bool clonePlaced_ = false;   // put on the player the first time they're seen
    PlayAlongInputHandler input_;

    // Where the player being practised is, from the last adjustPositions
    std::optional<InterpolatedPosition> ghost_;

    PlayAlongFeedbackSystem feedback_;
    bool iconsLoaded_ = false;   // the icon loader has been told this player's spells
    size_t lastFeedbackCount_ = 0;   // feedback events already beeped for
    int32_t previousTimeMs_ = 0;     // for seeing a move along the timeline
    static constexpr int32_t kSeekMs = 1000;   // more than a frame plays, even at 4x
    bool audioFeedback_ = true;

    // Every start goes through a 3-2-1, whichever control started it
    bool wasPlaying_ = false;
    bool countdownActive_ = false;
    float countdownRemaining_ = 0.0f;
    static constexpr float kCountdownSeconds = 3.0f;

    // How far the clone is from the player, and since when it has been far
    float distance_ = 0.0f;
    float farSeconds_ = 0.0f;
    static constexpr float kFarYards = 20.0f;
    static constexpr float kFarWarnSeconds = 2.0f;

    // Esc asks in place of the who line; the Esc that opened it isn't its answer
    bool stopConfirmOpen_ = false;
    int stopConfirmFrame_ = 0;
    bool wasPlayingBeforeConfirm_ = false;
    bool stopRequested_ = false;

    static constexpr int kBeepGoodHz = 800;
    static constexpr int kBeepBadHz = 300;
    static constexpr int kBeepMs = 100;
};

} // namespace PlayAlong
