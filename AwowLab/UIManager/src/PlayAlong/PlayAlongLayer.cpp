#include "PlayAlong/PlayAlongLayer.h"
#include "Playback/PlaybackController.h"
#include "Camera/Camera3D.h"
#include "Color/ActorColorGenerator.h"
#include "Database/SpellCastDatabase.h"
#include "Core/LocalizationManager.h"
#include "Core/SpellNameDatabase.h"
#include "UI/SpellIconLoader.h"
#include "Parser/SpecializationColors.h"
#include "AwlUI/Components.h"
#include "AwlUI/Format.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Text.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Timeline.h"
#include "AwlUI/Widgets.h"
#include <imgui.h>
#include <algorithm>
#include <cstdio>
#include <unordered_set>
#include <windows.h>  // Beep()
#include <cmath>
#include <thread>

namespace PlayAlong {

namespace {

// The clone has no GUID of its own in the log
const std::string kCloneGuid = "PlayAlongClone-User";

}  // namespace

PlayAlongLayer::PlayAlongLayer(std::string playerGuid, std::string playerName,
                               const PlayAlongKeybindSettings& keybinds, const SpellCastDatabase* casts,
                               ActorColorGenerator& colours)
    : playerGuid_(std::move(playerGuid)), playerName_(std::move(playerName)), keybinds_(keybinds), casts_(casts), colours_(colours) {
    if (casts_) {
        feedback_.initialize(keybinds_, casts_, playerGuid_);
    }

    // The clone is a friendly player of the user's own, in green
    colours.cacheColor(kCloneGuid, ActorColor{0.2f, 1.0f, 0.4f});
    UnitFlags flags;
    flags.affiliation = UnitAffiliation::Mine;
    flags.reaction = UnitReaction::Friendly;
    flags.controller = UnitController::Player;
    flags.unitType = UnitType::Player;
    colours.cacheActorInfo(kCloneGuid, ActorType::Player, flags);
    colours.cacheActorName(kCloneGuid, L("common.you"));
}

void PlayAlongLayer::update(PlaybackController& playback, Camera3D& camera, float deltaTime) {
    // A start from the play button or anywhere else waits for the countdown
    if (playback.isPlaying() && !wasPlaying_ && !countdownActive_) {
        startCountdown(playback);
    }
    if (countdownActive_) {
        countdownRemaining_ -= deltaTime;
        if (countdownRemaining_ <= 0.0f) {
            countdownActive_ = false;
            playback.play();
        }
    }
    wasPlaying_ = playback.isPlaying();

    // How far the clone has wandered from the player being practised
    if (ghost_) {
        distance_ = std::hypot(clone_.getX() - ghost_->x, clone_.getY() - ghost_->y);
        farSeconds_ = distance_ > kFarYards ? farSeconds_ + deltaTime : 0.0f;
    }

    const int32_t now = playback.getCurrentTime();

    // Camera and clone. Mouse-look steers: the camera's yaw is the clone's
    // facing and W/S/A/D move relative to it. Behind the clone, forward is
    // the yaw; orbiting, the camera sits on the yaw side, so forward is
    // the other way.
    const CloneInputState move = input_.processInput();
    if (!awlui::Typing() && awlui::SceneKeyPressed(ImGuiKey_V, false)) {
        camera.setChaseMode(!camera.isChaseMode());
    }
    const auto look = input_.getCameraInput();
    if (look.isRotating) camera.rotate(look.yawDelta, look.pitchDelta);
    if (look.zoomDelta != 0.0f) camera.zoom(look.zoomDelta);
    constexpr float kPi = 3.14159265358979323846f;
    clone_.setFacing(camera.isChaseMode() ? camera.getYaw() : camera.getYaw() + kPi);
    clone_.update(deltaTime, move);

    if (input_.isSpacePressed()) {
        if (countdownActive_) {
            countdownActive_ = false;
        } else if (playback.isPlaying()) {
            playback.pause();
        } else {
            startCountdown(playback);
        }
        wasPlaying_ = playback.isPlaying();
    }

    // Esc asks before going back to the replay
    if (input_.isEscapePressed() && !stopConfirmOpen_) {
        stopConfirmOpen_ = true;
        stopConfirmFrame_ = awlui::FrameNumber();
        wasPlayingBeforeConfirm_ = playback.isPlaying() || countdownActive_;
        playback.pause();
        countdownActive_ = false;
        wasPlaying_ = false;
    }

    // Right Shift jumps to the next cast with a key, puts the clone on the
    // player and pauses
    if (input_.isSnapToPlayerPressed()) {
        if (const auto next = findNextBoundCastTime(now)) {
            playback.setCurrentTime(*next);
        }
        if (ghost_) clone_.setPosition(ghost_->x, ghost_->y);
        playback.pause();
        countdownActive_ = false;
        wasPlaying_ = false;
    }

    checkKeybindPresses(playback);

    // A move along the timeline, rather than playing through it: back starts
    // the scoring again from there, forward skips the casts passed over
    const int32_t time = playback.getCurrentTime();
    if (time < previousTimeMs_) {
        feedback_.resetToTime(time);
        lastFeedbackCount_ = feedback_.getFeedbackCount();
    } else if (time - previousTimeMs_ > kSeekMs) {
        feedback_.skipTo(time);
    }

    feedback_.update(time);
    // Beep once for the newest result. Counted over every result: the
    // recent list stops growing at its cap.
    const size_t count = feedback_.getFeedbackCount();
    const auto& recent = feedback_.getRecentFeedback();
    if (count > lastFeedbackCount_ && !recent.empty()) {
        playFeedbackSound(recent.back().result);
    }
    lastFeedbackCount_ = count;
    previousTimeMs_ = time;

    if (camera.isChaseMode()) {
        camera.chaseFollow(clone_.getX(), clone_.getY());
    } else {
        camera.setTarget(clone_.getX(), clone_.getY(), 0.0f);
    }
}

void PlayAlongLayer::adjustPositions(std::unordered_map<std::string_view, InterpolatedPosition>& positions) {
    ghost_.reset();
    for (auto& [guid, position] : positions) {
        if (guid == playerGuid_) {
            // The player being practised: a larger cone pointing their way
            position.scaleOverride = 1.3f;
            position.orientedShape = true;
            ghost_ = position;
            continue;
        }
        // The rest of the raid stays in view, faded
        const ActorType* type = colours_.getActorType(guid);
        const UnitFlags* flags = colours_.getActorFlags(guid);
        if (type && *type == ActorType::Player && flags && flags->reaction == UnitReaction::Friendly) {
            position.opacity = 0.3f;
        }
    }
    if (ghost_ && !clonePlaced_) {
        clone_.setPosition(ghost_->x, ghost_->y);
        clonePlaced_ = true;
    }

    InterpolatedPosition clone{};
    clone.x = clone_.getX();
    clone.y = clone_.getY();
    clone.facing = clone_.getFacing();
    clone.hasPosition = clonePlaced_;
    clone.hasFacing = true;
    clone.lastEventTimestamp = ghost_ ? ghost_->lastEventTimestamp : 0;
    clone.scaleOverride = 1.3f;
    clone.orientedShape = true;
    positions[kCloneGuid] = clone;
}

void PlayAlongLayer::startCountdown(PlaybackController& playback) {
    playback.pause();
    countdownActive_ = true;
    countdownRemaining_ = kCountdownSeconds;
    wasPlaying_ = false;
}

void PlayAlongLayer::checkKeybindPresses(const PlaybackController& playback) {
    if (!playback.isPlaying() || !feedback_.isInitialized()) return;

    if (awlui::Typing()) return;

    for (const auto& [spellId, keybind] : keybinds_.getAllKeybinds()) {
        if (keybind.isUnbound() || !keybinds_.isKeybindActive(spellId)) continue;

        const bool pressed = awlui::SceneKeyPressed(static_cast<ImGuiKey>(keybind.imguiKey));
        const bool modifiers = awlui::CtrlHeld() == keybind.ctrl && awlui::ShiftHeld() == keybind.shift &&
                               awlui::AltHeld() == keybind.alt;
        if (pressed && modifiers) {
            // The key is recorded, not the spell, so spells sharing a key all match
            feedback_.recordPlayerInput(keybind, playback.getCurrentTime());
            break;
        }
    }
}

void PlayAlongLayer::playFeedbackSound(FeedbackResult result) const {
    if (!audioFeedback_) return;
#if AWOWLAB_UI_CAPTURE
    if (silentForCapture_) return;
#endif

    const int frequency = result == FeedbackResult::Good ? kBeepGoodHz
                          : result == FeedbackResult::Bad ? kBeepBadHz
                                                          : 0;
    if (frequency == 0) return;

    // Beep() blocks for its length, so keep it off the render thread
    std::thread([frequency]() { Beep(frequency, kBeepMs); }).detach();
}

std::optional<int32_t> PlayAlongLayer::findNextBoundCastTime(int32_t afterTimeMs) const {
    if (!casts_) return std::nullopt;

    const auto& allCasts = casts_->getAllActorCasts();
    const auto it = allCasts.find(playerGuid_);
    if (it == allCasts.end()) return std::nullopt;

    for (const auto& cast : it->second) {
        if (cast.end_timestamp_ms <= afterTimeMs) continue;
        if (keybinds_.hasKeybind(cast.spell_id) && !keybinds_.isSpellIgnored(cast.spell_id)) {
            return cast.end_timestamp_ms;
        }
    }
    return std::nullopt;
}

float PlayAlongLayer::bandHeight() {
    const float s = awlui::Scale();
    return (awlui::PageSize().y / s < 800.0f ? 152.0f : 160.0f) * s;
}

void PlayAlongLayer::render(PlaybackController& playback, SpellIconLoader* icons) {
    const float s = awlui::Scale();
    const int32_t now = playback.getCurrentTime();
    if (icons && !iconsLoaded_) {
        std::unordered_set<uint32_t> ids;
        for (const auto& [id, key] : keybinds_.getAllKeybinds()) ids.insert(id);
        icons->loadMappingsForIds(ids);
        iconsLoaded_ = true;
    }

    const float height = bandHeight();
    const awlui::BandFrame band = awlui::BeginBottomBand("##PlayAlongBand", height);
    const float whoH = (height < 160.0f * s ? 32.0f : 36.0f) * s;
    const float pullH = 24.0f * s;
    const float left = band.min.x;
    const float right = band.max.x;
    renderWhoLine(playback, left, right, band.min.y, whoH);
    awlui::LineH(ImVec2(left, band.min.y + whoH), right - left);

    // The result, the timeline and the score, side by side
    const float rowTop = band.min.y + whoH + 8.0f * s;
    const float rowBottom = band.max.y - pullH - 4.0f * s;
    const float resultW = 256.0f * s;
    const float scoreW = 232.0f * s;
    renderResult(playback, ImVec2(left, rowTop), resultW, icons);
    renderLane(now, ImVec2(left + resultW + 24.0f * s, rowTop), ImVec2(right - scoreW - 24.0f * s, rowBottom), icons);
    renderScore(now, ImVec2(right - scoreW, rowTop), scoreW);
    renderPullRow(playback, left, right, band.max.y - pullH, pullH);
    awlui::EndBottomBand();

    // The countdown over the scene, above the player rather than on them
    if (countdownActive_) {
        const ImVec2 origin = awlui::PageOrigin();
        const ImVec2 page = awlui::PageSize();
        const int number = std::clamp(static_cast<int>(std::ceil(countdownRemaining_)), 1, 3);
        char digit[4];
        std::snprintf(digit, sizeof(digit), "%d", number);
        awlui::CountdownDigit(ImVec2(origin.x + page.x * 0.5f, origin.y + (page.y - height) * 0.28f),
                              digit, L("playalong.space_cancels"));
    }
}

void PlayAlongLayer::renderWhoLine(PlaybackController& playback, float left, float right, float top, float height) {
    const float s = awlui::Scale();
    const float midY = top + height * 0.5f;

    // Esc: the question in place of the line
    if (stopConfirmOpen_) {
        if (awlui::FrameNumber() == stopConfirmFrame_) return;
        awlui::MoveTo(ImVec2(left, top));
        const std::string question =
            LF("playalong.return_q", awlui::format::formatDuration(playback.getCurrentTime()).c_str());
        const awlui::ConfirmResult answer = awlui::InlineConfirm("##return", question.c_str(),
                                                                 L("playalong.return_yes"), L("playalong.keep_playing"),
                                                                 right - left, height);
        if (answer == awlui::ConfirmResult::Confirmed) {
            stopRequested_ = true;
            stopConfirmOpen_ = false;
        } else if (answer == awlui::ConfirmResult::Cancelled) {
            stopConfirmOpen_ = false;
            if (wasPlayingBeforeConfirm_) startCountdown(playback);
        }
        return;
    }

    // Who, and how far away
    const float y = midY - awlui::LineHeight(awlui::TextRole::Body) * 0.5f;
    float x = left;
    awlui::TextAt(ImVec2(x, midY - awlui::LineHeight(awlui::TextRole::Caption) * 0.5f), awlui::TextRole::Caption,
                  L("playalong.playing"), 0.0f, awlui::theme::TextMuted);
    x += awlui::TextWidth(awlui::TextRole::Caption, L("playalong.playing")) + 8.0f * s;
    awlui::TextAt(ImVec2(x, midY - awlui::LineHeight(awlui::TextRole::Subheading) * 0.5f), awlui::TextRole::Subheading,
                  playerName_.c_str());
    x += awlui::TextWidth(awlui::TextRole::Subheading, playerName_.c_str()) + 12.0f * s;
    awlui::LineV(ImVec2(x, midY - 7.0f * s), 14.0f * s);
    x += 12.0f * s;
    std::string where;
    ImVec4 whereColour = awlui::theme::TextMuted;
    if (distance_ < 5.0f) {
        where = L("playalong.on_player");
    } else if (farSeconds_ >= kFarWarnSeconds) {
        where = LF("playalong.too_far", static_cast<int>(distance_));
        whereColour = awlui::theme::Warn;
    } else {
        where = LF("playalong.yd_away", static_cast<int>(distance_));
        whereColour = awlui::theme::TextSecondary;
    }
    awlui::TextAt(ImVec2(x, y), awlui::TextRole::Body, where.c_str(), 0.0f, whereColour);

    // At the right: sound, then the keys
    const char* soundLabel = L("playalong.sound");
    const float toggleW = awlui::ToggleWidth(soundLabel);
    const ImVec2 back = awlui::Cursor();
    awlui::MoveTo(ImVec2(right - toggleW, midY - awlui::LineHeight(awlui::TextRole::Body) * 0.5f));
    awlui::Toggle(soundLabel, &audioFeedback_);
    awlui::MoveTo(back);
    const awlui::KeyHint keys[] = {{"WASD", L("playalong.key_move")},
                                   {L("key.right_mouse"), L("playalong.key_turn")},
                                   {"V", L("common.camera")},
                                   {L("key.right_shift"), L("common.next_cast")},
                                   {L("common.space"), L(playback.isPlaying() ? "common.pause" : "common.start")},
                                   {"Esc", L("playalong.key_stop")}};
    awlui::KeyHintsRight(right - toggleW - 24.0f * s, midY, keys, static_cast<int>(std::size(keys)));
}

void PlayAlongLayer::renderResult(const PlaybackController& playback, ImVec2 at, float width, SpellIconLoader*) {
    using awlui::theme::DeltaBetter;
    using awlui::theme::DeltaWorse;
    const auto keyOf = [](const Keybind& key) { return key.isUnbound() ? std::string("?") : key.toString(); };
    const auto spellOf = [&](uint32_t id) {
        const char* name = SPELL_NAME(id);
        return std::string(name && name[0] ? name : "?") + " (" + keyOf(keybinds_.getKeybind(id)) + ")";
    };

    if (countdownActive_) {
        std::string first;
        for (const ExpectedCast& cast : feedback_.getExpectedCasts()) {
            if (cast.timestampMs >= playback.getCurrentTime() && !cast.matched) {
                first = LF("playalong.first_up", spellOf(cast.spellId).c_str());
                break;
            }
        }
        awlui::ResultReadout(at, width, L("playalong.starting"), awlui::theme::TextSecondary, first.c_str(), nullptr);
        return;
    }
    const auto& all = feedback_.getAllFeedback();
    if (all.empty() || !playback.isPlaying()) {
        if (!playback.isPlaying()) {
            awlui::ResultReadout(at, width, L("playalong.paused"), awlui::theme::TextSecondary,
                                 L("playalong.space_starts"), nullptr);
            return;
        }
        awlui::ResultReadout(at, width, nullptr, awlui::theme::TextMuted, nullptr, nullptr);
        return;
    }

    const FeedbackEvent& last = all.back();
    const int32_t when = last.playerPressMs > 0 ? last.playerPressMs : last.expectedCastMs;
    const std::string whenText = LF("playalong.at", awlui::format::formatDuration(when).c_str());
    std::string detail;
    const char* title = nullptr;
    ImVec4 colour = DeltaWorse;
    if (last.result == FeedbackResult::Good) {
        title = L("playalong.res_on_time");
        colour = DeltaBetter;
        const int delta = std::abs(last.deltaMs);
        detail = last.deltaMs < 0   ? LF("playalong.ms_early", spellOf(last.spellId).c_str(), delta)
                 : last.deltaMs > 0 ? LF("playalong.ms_late", spellOf(last.spellId).c_str(), delta)
                                    : spellOf(last.spellId);
    } else if (last.playerPressMs == 0) {
        title = L("playalong.res_missed");
        detail = spellOf(last.spellId);
    } else {
        title = L("playalong.res_not_needed");
        detail = LF("playalong.not_needed_detail", keyOf(last.pressed).c_str());
    }
    awlui::ResultReadout(at, width, title, colour, detail.c_str(), whenText.c_str());
}

void PlayAlongLayer::renderLane(int32_t now, ImVec2 min, ImVec2 max, SpellIconLoader* icons) {
    constexpr int32_t kBackMs = 3000;
    constexpr int32_t kAheadMs = 5000;
    const int32_t late = PlayAlongFeedbackSystem::LATE_WINDOW_MS;

    // The casts in view, and which is next
    std::vector<awlui::PracticeCast> casts;
    std::vector<std::string> keyTexts;
    const auto& expected = feedback_.getExpectedCasts();
    keyTexts.reserve(expected.size());
    bool nextFound = false;
    for (const ExpectedCast& cast : expected) {
        if (cast.timestampMs < now - kBackMs - 1000) continue;
        if (cast.timestampMs > now + kAheadMs + 1000) break;
        awlui::PracticeCast drawn;
        drawn.ms = cast.timestampMs;
        drawn.icon = icons ? icons->getSpellIcon(cast.spellId) : ImTextureID{};
        keyTexts.push_back(keybinds_.getKeybind(cast.spellId).toString());
        drawn.key = keyTexts.back().c_str();
        if (cast.matched) {
            drawn.state = awlui::PracticeCastState::Matched;
        } else if (cast.timestampMs + late < now) {
            drawn.state = awlui::PracticeCastState::Missed;
        } else if (!nextFound) {
            drawn.state = awlui::PracticeCastState::Next;
            nextFound = true;
        }
        casts.push_back(drawn);
    }

    // The presses in view
    std::vector<awlui::PracticePress> presses;
    std::vector<std::string> pressTexts;
    const auto& all = feedback_.getAllFeedback();
    pressTexts.reserve(all.size());
    for (auto it = all.rbegin(); it != all.rend(); ++it) {
        if (it->playerPressMs <= 0) continue;
        if (it->playerPressMs < now - kBackMs - 1000) break;
        awlui::PracticePress press;
        press.ms = it->playerPressMs;
        pressTexts.push_back(it->pressed.toString());
        press.key = pressTexts.back().c_str();
        press.colour = it->result == FeedbackResult::Good      ? awlui::theme::DeltaBetter
                       : it->result == FeedbackResult::Neutral ? awlui::theme::TextMuted
                                                               : awlui::theme::DeltaWorse;
        press.castMs = it->result == FeedbackResult::Good ? it->expectedCastMs : -1;
        presses.push_back(press);
    }

    awlui::PracticeLane(min, max, now, kBackMs, kAheadMs, casts.data(), static_cast<int>(casts.size()),
                        presses.data(), static_cast<int>(presses.size()), feedback_.getSpellQueueWindowMs(), late,
                        L("common.casts"), L("common.you"));
}

void PlayAlongLayer::renderScore(int32_t now, ImVec2 at, float width) {
    const auto& all = feedback_.getAllFeedback();
    uint32_t good = 0, wrong = 0, missed = 0, recentGood = 0, recentAll = 0;
    int streak = 0, best = 0;
    for (const FeedbackEvent& event : all) {
        const int32_t when = event.playerPressMs > 0 ? event.playerPressMs : event.expectedCastMs;
        const bool isGood = event.result == FeedbackResult::Good;
        if (event.result == FeedbackResult::Neutral) continue;
        if (isGood) ++good;
        else if (event.playerPressMs == 0) ++missed;
        else ++wrong;
        if (when >= now - 15000) {
            ++recentAll;
            if (isGood) ++recentGood;
        }
        streak = isGood ? streak + 1 : 0;
        best = std::max(best, streak);
    }
    const uint32_t total = good + wrong + missed;
    char figure[16];
    if (total == 0) std::snprintf(figure, sizeof(figure), "\xE2\x80\x93");
    else std::snprintf(figure, sizeof(figure), "%d%%", static_cast<int>(100.0f * good / total + 0.5f));
    char recent[16];
    if (recentAll == 0) std::snprintf(recent, sizeof(recent), "\xE2\x80\x93");
    else std::snprintf(recent, sizeof(recent), "%d%%", static_cast<int>(100.0f * recentGood / recentAll + 0.5f));
    const std::string streakText = std::to_string(streak);
    const std::string bestText = LF("playalong.best", best);
    const awlui::ScoreRow rows[] = {{L("playalong.last_15_s"), recent, nullptr},
                                    {L("playalong.streak"), streakText.c_str(), bestText.c_str()}};
    const std::string counts = LF("playalong.counts", static_cast<int>(good), static_cast<int>(wrong),
                                  static_cast<int>(missed));
    awlui::ScoreBlock(at, width, figure, L("playalong.on_time"), rows, 2, counts.c_str());
}

void PlayAlongLayer::renderPullRow(PlaybackController& playback, float left, float right, float top, float height) {
    const float s = awlui::Scale();
    const float midY = top + height * 0.5f;
    const std::string time = awlui::format::formatDuration(playback.getCurrentTime()) + " / " +
                             awlui::format::formatDuration(playback.getMaxTime());
    // Start while paused (a 3-2-1, then on from here), Pause while playing
    const bool running = playback.isPlaying() || countdownActive_;
    const char* label = L(running ? "common.pause" : "common.start");
    const awlui::ButtonVariant variant = running ? awlui::ButtonVariant::Ghost : awlui::ButtonVariant::Primary;
    awlui::MoveTo(ImVec2(left, midY - awlui::theme::ControlHeight * s * 0.5f));
    if (!stopConfirmOpen_ && awlui::Button(label, variant, awlui::ButtonSize::Sm)) {
        if (countdownActive_) {
            countdownActive_ = false;
        } else if (playback.isPlaying()) {
            playback.pause();
        } else {
            startCountdown(playback);
        }
        wasPlaying_ = playback.isPlaying();
    }
    const float x = left + awlui::ButtonWidth(label, awlui::ButtonSize::Sm, false, false, variant) + 16.0f * s;
    awlui::TextAt(ImVec2(x, midY - awlui::LineHeight(awlui::TextRole::Number) * 0.5f), awlui::TextRole::Number,
                  time.c_str(), right - x, awlui::theme::TextSecondary);
}

} // namespace PlayAlong
