#include "Planner/PlanTimeline.h"
#include "AwlUI/Components.h"
#include "AwlUI/Fields.h"
#include "AwlUI/Format.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Timeline.h"
#include "AwlUI/Widgets.h"
#include "Core/LocalizationManager.h"
#include "Planner/PlanMarks.h"
#include "Playback/PlaybackController.h"
#include "UI/SpellIconLoader.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

using awlui::TextRole;
using fight_plan::SheetCast;
using fight_plan::SheetFrame;
using fight_plan::SheetRow;

namespace planner {

namespace {

namespace T = awlui::theme;

constexpr float kClockField = 112.0f, kLengthField = 92.0f;
constexpr double kRoomAfter = 10;         // seconds left after a time past the end
constexpr int32_t kLongestMs = static_cast<int32_t>(fight_plan::kLongestFight * 1000);
constexpr float kLineHeight = 48.0f;     // play, the time and so on
constexpr float kLabels = 166.0f;
constexpr float kGroupRow = 25.0f;
constexpr float kCastRow = 29.0f, kTightCastRow = 21.0f;
constexpr float kUnderIcon = 6.0f;       // the cast's bar and air
constexpr int kFewRows = 5;
constexpr float kStages = 24.0f;
constexpr int kMostCastRows = 4;
constexpr float kBelow = 48.0f;          // the rail and the time under it
constexpr int32_t kSkipMs = 5000;
constexpr float kSpeeds[] = {0.25f, 0.5f, 1.0f, 2.0f, 4.0f};
constexpr const char* kSpeedNames[] = {"0.25\xC3\x97", "0.5\xC3\x97", "1\xC3\x97", "2\xC3\x97", "4\xC3\x97"};
constexpr ImVec4 kWaiting(0.19f, 0.205f, 0.235f, 1.0f);   // while a cast hasn't landed
constexpr ImVec4 kFrame(0.79f, 0.81f, 0.85f, 1.0f);
constexpr float kNotTheirs = 0.3f;
constexpr float kMarkDragFrom = 4.0f;        // pixels
constexpr float kSnapNear = 7.0f;
constexpr int32_t kShortestStretch = 1000;   // ms
constexpr double kShortestSpan = 15;         // seconds
constexpr double kZoomStep = 0.8;
constexpr float kCastsThatFit = 0.4f;        // of all the places for icons there are

bool contains(const std::vector<size_t>& players, size_t player) { return std::ranges::find(players, player) != players.end(); }

}  // namespace

double nowOf(const PlaybackController& playback) { return (playback.getCurrentTime() - playback.getMinTime()) / 1000.0; }

void goTo(PlaybackController& playback, double seconds) {
    playback.pause();
    playback.setCurrentTime((std::min)(playback.getMinTime() + static_cast<int32_t>(std::lround(seconds * 1000)), playback.getMaxTime()));
}

float PlanTimeline::xAt(double seconds) const {
    return x0_ + static_cast<float>((seconds - from_) / span_) * (x1_ - x0_);
}

void PlanTimeline::follow(double now) {
    const bool went = std::abs(now - followed_) > 1e-3;
    if (went && (now < from_ || now > from_ + span_)) from_ = now - span_ * 0.1;
    followed_ = now;
}

// Over the casts and the time it shows less or more of the fight around the mouse. With Shift it goes along it.
void PlanTimeline::useWheel(const PlaybackController& playback, ImVec2 min, ImVec2 max) {
    const double wheel = awlui::MouseWheel();
    if (wheel == 0 || dragging() || awlui::AnyMenuOpen() || !awlui::MouseIn(min, max)) return;
    if (awlui::ShiftHeld()) {
        from_ -= wheel * span_ * 0.15;
    } else {
        const double part = std::clamp((awlui::MousePos().x - x0_) / (std::max)(1.0f, x1_ - x0_), 0.0f, 1.0f), under = from_ + part * span_;
        wanted_ = std::clamp(span_ * std::pow(kZoomStep, wheel), (std::min)(kShortestSpan, seconds_), seconds_);
        from_ = under - part * wanted_;
    }
    followed_ = nowOf(playback);         // it needn't be in what is shown
}

void PlanTimeline::drawWhole(double now, float y) {
    if (span_ >= seconds_ - 0.01) {
        wholeHeld_ = false;
        return;
    }
    const float s = awlui::Scale(), wide = x1_ - x0_, high = 5.0f * s;
    const auto at = [&](double seconds) { return x0_ + static_cast<float>(seconds / seconds_) * wide; };
    awlui::MoveTo(ImVec2(x0_, y - 4.0f * s));
    awlui::HitArea("##whole", ImVec2(wide, high + 8.0f * s));
    const bool on = awlui::LastItemHovered();
    if (on && awlui::MouseClicked()) wholeHeld_ = true;
    if (!awlui::MouseDown()) wholeHeld_ = false;
    if (wholeHeld_) from_ = std::clamp((awlui::MousePos().x - x0_) / wide * seconds_ - span_ / 2, 0.0, seconds_ - span_);
    if (on || wholeHeld_) awlui::SetMouseShape(awlui::MouseShape::Hand);
    awlui::FillRect(ImVec2(x0_, y), ImVec2(x1_, y + high), T::Surface3, 2.0f * s);
    awlui::FillRect(ImVec2(at(from_), y), ImVec2(at(from_ + span_), y + high), on || wholeHeld_ ? T::TextSecondary : T::TextMuted, 2.0f * s);
    awlui::FillRect(ImVec2(at(now) - 1.0f * s, y - 1.0f * s), ImVec2(at(now) + 1.0f * s, y + high + 1.0f * s), T::TextPrimary);
}

void PlanTimeline::layOut(const Inputs& in) {
    const float s = awlui::Scale();
    const ImVec2 display = awlui::DisplaySize();
    // The axis holds still while something is dragged along it, though the fight may get longer
    seconds_ = (std::max)(0.1, dragging() ? in.desk.before().plan.seconds : in.plan.seconds);
    // The band's own margins, see BeginBottomBand
    x0_ = (32.0f + kLabels) * s;
    x1_ = display.x - 42.0f * s;
    // A long fight's casts would lie over each other
    const double places = kMostCastRows * (x1_ - x0_) / (kTightCastRow * s) * kCastsThatFit;
    const double fits = seconds_ * (std::min)(1.0, places / (std::max)(1.0, static_cast<double>(in.sheet.casts().size())));
    span_ = std::clamp(wanted_ > 0 ? wanted_ : (std::max)(fits, 2 * kShortestSpan), (std::min)(0.1, seconds_), seconds_);
    if (!dragging()) follow(nowOf(in.playback));
    from_ = std::clamp(from_, 0.0, seconds_ - span_);

    const int rows = static_cast<int>(in.sheet.rows().size());
    // As many rows as leave the map most of a window's height
    const auto lay = [&](float castRow, float share) {
        castRow_ = castRow;
        std::vector<std::pair<float, float>> spans;
        for (const SheetCast& cast : in.sheet.casts()) {
            const float x = xAt(cast.begins);
            spans.push_back({x, (std::max)(x + (castRow - 3.0f) * s, xAt(cast.ends))});
        }
        castRows_ = fight_plan::stacked(spans, 4.0f * s, kMostCastRows);
        castLanes_ = castRows_.empty() ? 1 : *std::ranges::max_element(castRows_) + 1;
        const float rest = kLineHeight + (in.plan.stages.size() > 1 ? kStages : 0.0f) + castRow * static_cast<float>(castLanes_) + 8.0f + kBelow;
        shownRows_ = !rowsOpen_ ? 0 : (std::min)(rows, std::clamp(static_cast<int>((display.y / s * share - rest) / kGroupRow), 3, 12));
        height_ = (rest + kGroupRow * static_cast<float>(shownRows_)) * s;
    };
    lay(kCastRow, 0.46f);
    if (rowsOpen_ && shownRows_ < (std::min)(rows, kFewRows)) lay(kTightCastRow, 0.5f);
    firstRow_ = std::clamp(firstRow_, 0, rows - shownRows_);
}

void PlanTimeline::render(const Inputs& in) {
    const float s = awlui::Scale();
    const awlui::BandFrame band = awlui::BeginBottomBand("##PlanBand", height_);
    const float left = band.min.x, right = band.max.x;
    drawControls(in, left, right, band.min.y + kLineHeight * 0.5f * s + 1.0f * s);

    hit_.reset();
    const float top = band.min.y + kLineHeight * s;
    const float castsTop = top + (in.plan.stages.size() > 1 ? kStages * s : 0.0f);
    const float rowsTop = castsTop + (castRow_ * static_cast<float>(castLanes_) + 8.0f) * s;
    const float rowsBottom = rowsTop + kGroupRow * static_cast<float>(shownRows_) * s;
    const float railY = rowsBottom + 16.0f * s;

    const auto caption = [&](float y, float h, const char* text) {
        awlui::TextAt(ImVec2(left, y + (h * s - awlui::LineHeight(TextRole::Caption)) * 0.5f), TextRole::Caption, text, (kLabels - 12.0f) * s, T::TextMuted);
    };
    if (in.plan.stages.size() > 1) caption(top, kStages, L("planner.stages"));
    caption(castsTop, castRow_, L("band.boss_casts"));

    ImDrawList* draw = awlui::DrawList();
    draw->PushClipRect(ImVec2(x0_ - 8.0f * s, top), ImVec2(x1_ + 15.0f * s, band.max.y), true);
    if (in.plan.stages.size() > 1) drawStages(in, top, railY - 6.0f * s);
    useWheel(in.playback, ImVec2(left, top), ImVec2(right, rowsTop));
    useWheel(in.playback, ImVec2(left, rowsBottom), ImVec2(right, band.max.y));
    drawCasts(in, castsTop);
    draw->PopClipRect();
    drawRows(in, left, right, rowsTop);
    for (const fight_plan::Death& death : in.plan.deaths) {
        const double at = fight_plan::secondsOf(in.plan, death.at);
        if (!isShown(at, at)) continue;
        const ImVec2 tip(xAt(at), railY - 7.0f * s);
        draw->AddTriangleFilled(ImVec2(tip.x - 7.0f * s, tip.y - 9.0f * s), ImVec2(tip.x + 7.0f * s, tip.y - 9.0f * s), tip, awlui::ToU32(T::DeltaWorse));
        if (in.picked == fight_plan::Picked::death(death.who)) {
            draw->AddTriangle(ImVec2(tip.x - 10.0f * s, tip.y - 11.0f * s), ImVec2(tip.x + 10.0f * s, tip.y - 11.0f * s), ImVec2(tip.x, tip.y + 3.0f * s), awlui::ToU32(T::Accent), 2.0f * s);
        }
        hit(Hit::On::Death, static_cast<size_t>(&death - in.plan.deaths.data()), ImVec2(tip.x - 8.0f * s, tip.y - 10.0f * s), ImVec2(tip.x + 8.0f * s, tip.y + 1.0f * s),
            LF("playback.died_at", in.sheet.titleOf({death.who}).c_str(), clockOf(at).c_str()), at);
    }

    awlui::PullAxis axis;
    axis.x0 = x0_;
    axis.x1 = x1_;
    axis.lengthMs = (std::max)(1, static_cast<int32_t>(std::lround(span_ * 1000)));
    axis.startMs = static_cast<int32_t>(std::lround(from_ * 1000));
    const int32_t now = in.playback.getCurrentTime() - in.playback.getMinTime();
    const float pill = band.min.y - 8.0f * s;
    if (in.repeat) {
        // The stretch is drawn with the mouse, or its ends are moved
        int32_t from = static_cast<int32_t>(std::lround(in.repeat->from * 1000)), to = static_cast<int32_t>(std::lround(in.repeat->to * 1000));
        awlui::TrackDimOutside(axis, from, to, top, railY + 4.0f * s);
        std::vector<int32_t> snaps;
        for (const SheetCast& cast : in.sheet.casts()) snaps.push_back(static_cast<int32_t>(std::lround(cast.begins * 1000)));
        for (const double stop : in.sheet.stops()) snaps.push_back(static_cast<int32_t>(std::lround(stop * 1000)));
        const awlui::RangeEditResult edit = awlui::RangeEdit("##repeat", axis, top, railY, &from, &to, kShortestStretch, snaps.data(), static_cast<int>(snaps.size()), now, pill);
        if (edit.changed) {
            const bool fits = std::abs(in.repeat->every - (in.repeat->to - in.repeat->from)) < 0.05;
            in.repeat->from = std::round(from / 100.0) / 10;
            in.repeat->to = std::round(to / 100.0) / 10;
            if (fits) in.repeat->every = in.repeat->to - in.repeat->from;
        }
        if (edit.clicked) goTo(in.playback, edit.clickMs / 1000.0);
        if (edit.scrubbing) goTo(in.playback, edit.scrubMs / 1000.0);
        awlui::ScrubTrack("##scrub", axis, top, railY, now, pill, false);
    } else {
        useMarks(in, railY, band.min.y);
        awlui::BeginDisabled(grab_.has_value());     // or it would show its own time beside the one of what is dragged
        const awlui::ScrubResult scrub = awlui::ScrubTrack("##scrub", axis, top, railY, now, pill, false);
        awlui::EndDisabled();
        if (scrub.started) {
            wasPlaying_ = in.playback.isPlaying();
            in.playback.pause();
        }
        if (scrub.dragging) {            // past the end of what is shown it goes on
            const float mouse = awlui::MousePos().x;
            if (mouse > x1_) from_ += span_ * 0.02;
            if (mouse < x0_) from_ -= span_ * 0.02;
        }
        if (scrub.seek) in.playback.setCurrentTime((std::min)(in.playback.getMinTime() + scrub.ms, in.playback.getMaxTime()));
        if (scrub.ended && wasPlaying_) in.playback.play();
        if (hit_ && !grab_ && !scrub.dragging && !awlui::AnyMenuOpen()) {
            const auto cast = hit_->on != Hit::On::Cast ? in.sheet.casts().end() : std::ranges::find(in.sheet.casts(), &in.plan.casts[hit_->index], &SheetCast::cast);
            if (cast != in.sheet.casts().end()) in.castTip(*cast);
            else awlui::ShowTooltip(hit_->says.c_str());
        }
    }
    drawStageMenu(in);
    awlui::TimeAxis(axis, railY + 8.0f * s, band.max.y - railY - 14.0f * s, -1);
    drawWhole(now / 1000.0, band.max.y - 7.0f * s);

    // More rows than there is room for
    const int rows = static_cast<int>(in.sheet.rows().size());
    if (rowsOpen_ && rows > shownRows_) {
        const float room = rowsBottom - rowsTop, each = room / static_cast<float>(rows), x = x0_ - 14.0f * s;
        awlui::FillRect(ImVec2(x, rowsTop), ImVec2(x + 4.0f * s, rowsBottom), T::Surface3);
        const float from = rowsTop + each * static_cast<float>(firstRow_);
        awlui::FillRect(ImVec2(x, from), ImVec2(x + 4.0f * s, from + each * static_cast<float>(shownRows_)), T::TextMuted);
        if (awlui::MouseIn(ImVec2(left, rowsTop), ImVec2(right, rowsBottom)) && !awlui::AnyMenuOpen()) {
            firstRow_ = std::clamp(firstRow_ - static_cast<int>(std::lround(awlui::MouseWheel())), 0, rows - shownRows_);
        }
    }
    awlui::EndBottomBand();
}

void PlanTimeline::drawControls(const Inputs& in, float left, float right, float midY) {
    const float s = awlui::Scale();
    PlaybackController& playback = in.playback;
    const int32_t start = playback.getMinTime(), end = playback.getMaxTime(), now = playback.getCurrentTime();
    const bool playing = playback.isPlaying(), atEnd = now >= end;
    awlui::MoveTo(ImVec2(left, midY - T::ControlHeight * 0.5f * s));
    if (awlui::TransportButton("##back", awlui::Transport::Back, false, now > start, L("playback.back_tip"))) playback.setCurrentTime((std::max)(start, now - kSkipMs));
    awlui::SameLineGap(4.0f * s);
    if (awlui::TransportButton("##play", playing ? awlui::Transport::Pause : awlui::Transport::Play, !playing, end > start,
                               L(playing ? "playback.pause_tip" : atEnd ? "playback.replay_tip" : "playback.play_tip"))) {
        if (!playing && atEnd) playback.setCurrentTime(start);
        playback.togglePlayPause();
    }
    awlui::SameLineGap(4.0f * s);
    if (awlui::TransportButton("##forward", awlui::Transport::Forward, false, !atEnd, L("playback.forward_tip"))) playback.setCurrentTime((std::min)(end, now + kSkipMs));

    float x = left + 120.0f * s;
    // Where it is, and how long the fight is: both can be typed
    awlui::NumberSpec clock;
    clock.clock = clock.tenths = true;
    clock.hi = in.only ? end - start : kLongestMs;
    int32_t to = now - start;
    awlui::MoveTo(ImVec2(x, midY - T::ControlHeight * 0.5f * s));
    if (awlui::NumberField("##goto", &to, clock, kClockField * s)) {
        const double seconds = to / 1000.0;
        if (to > end - start) in.desk.change(fight_plan::Did::Length, nowOf(playback), [&](fight_plan::FightPlan& plan) { fight_plan::setLength(plan, seconds + kRoomAfter); });
        in.goTo(seconds);
    }
    awlui::ItemTooltip(L("planner.go_to_tip"));
    x += (kClockField + 6.0f) * s;
    awlui::TextAt(ImVec2(x, midY - awlui::LineHeight(TextRole::Number) * 0.5f), TextRole::Number, "/", 0.0f, T::TextMuted);
    x += awlui::TextWidth(TextRole::Number, "/") + 6.0f * s;
    if (in.only) {
        const std::string total = awlui::format::formatDuration(end - start);
        awlui::TextAt(ImVec2(x, midY - awlui::LineHeight(TextRole::Number) * 0.5f), TextRole::Number, total.c_str(), 0.0f, T::TextMuted);
        x += awlui::TextWidth(TextRole::Number, total.c_str()) + 18.0f * s;
    } else {
        clock.tenths = false;
        int32_t length = end - start;
        awlui::MoveTo(ImVec2(x, midY - T::ControlHeight * 0.5f * s));
        if (awlui::NumberField("##length", &length, clock, kLengthField * s)) {
            in.desk.change(fight_plan::Did::Length, nowOf(playback), [&](fight_plan::FightPlan& plan) { fight_plan::setLength(plan, length / 1000.0); }, lengthTyped_ == in.desk.revision());
            lengthTyped_ = in.desk.revision();
        }
        awlui::ItemTooltip(L("planner.length_tip"));
        x += (kLengthField + 18.0f) * s;
    }

    // One player's own are in the line over the map. It is there without any too, so what is after it stays in place
    if (const std::vector<double>& stops = in.sheet.stops(); !in.only) {
        awlui::LineV(ImVec2(x, midY - 10.0f * s), 20.0f * s, T::BorderStrong);
        x += 10.0f * s;
        const double t = nowOf(playback);
        const auto hop = [&](const char* id, awlui::IconFn icon, const char* tip, int way) {
            awlui::MoveTo(ImVec2(x, midY - T::ControlHeight * 0.5f * s));
            awlui::BeginDisabled(stops.empty());
            const bool pressed = awlui::IconButton(id, icon, tip, false);
            awlui::EndDisabled();
            if (const std::optional<double> stop = pressed ? fight_plan::hopTo(stops, t, way) : std::nullopt) goTo(playback, *stop);
            x += T::ControlHeight * s;
        };
        hop("##before", awlui::icons::ChevronLeft, L("planner.prev_frame_tip"), -1);
        const auto at = std::ranges::find_if(stops, [&](double stop) { return std::abs(stop - t) < 0.05; });
        const int count = static_cast<int>(stops.size()), widest = (std::max)(count, 99);
        const std::string says = at != stops.end() ? LF("planner.key_frame_of_fmt", static_cast<int>(at - stops.begin()) + 1, count)
                                                   : LF("planner.key_frames_fmt", count);
        // As wide as it gets, so the arrow after it stays under the mouse
        const auto buttonFor = [](const std::string& text) { return awlui::ButtonWidth(text.c_str(), awlui::ButtonSize::Md, false, true, awlui::ButtonVariant::Ghost); };
        const float width = (std::max)(buttonFor(LF("planner.key_frame_of_fmt", widest, widest)), buttonFor(LF("planner.key_frames_fmt", widest)));
        awlui::MoveTo(ImVec2(x + 4.0f * s, midY - T::ControlHeight * 0.5f * s));
        awlui::PushId("frames");
        if (awlui::Button(says.c_str(), rowsOpen_ ? awlui::ButtonVariant::Secondary : awlui::ButtonVariant::Ghost, awlui::ButtonSize::Md, ImVec2(width, 0), nullptr, true)) rowsOpen_ = !rowsOpen_;
        awlui::ItemTooltip(L(rowsOpen_ ? "planner.rows_hide_tip" : "planner.rows_show_tip"));
        awlui::PopId();
        x += width + 8.0f * s;
        hop("##after", awlui::icons::ChevronRight, L("planner.next_frame_tip"), 1);
    }

    // What can be added. Less of it with words where there is little room
    float free = right;
    {
        const float speedW = awlui::ButtonWidth(kSpeedNames[2], awlui::ButtonSize::Md, false, true, awlui::ButtonVariant::Ghost);
        free -= speedW + 44.0f * s + awlui::TextWidth(TextRole::Caption, L("common.speed")) + awlui::ChipToggleWidth(L("playback.topdown"), "T");
    }
    awlui::LineV(ImVec2(x + 6.0f * s, midY - 10.0f * s), 20.0f * s, T::BorderStrong);
    x += 18.0f * s;
    const char* addCast = L("planner.add_cast");
    const char* groups = L("planner.groups");
    const char* repeat = L("planner.repeat");
    const float castW = !in.addCast ? 0.0f : awlui::ButtonWidth(addCast, awlui::ButtonSize::Md, true, false, awlui::ButtonVariant::Secondary);
    const float groupsW = awlui::ButtonWidth(groups, awlui::ButtonSize::Md, false, true, awlui::ButtonVariant::Ghost);
    const float repeatW = awlui::ButtonWidth(repeat, awlui::ButtonSize::Md, false, false, awlui::ButtonVariant::Ghost);
    const float bare = T::ControlHeight * s, room = free - x - 16.0f * s;
    const bool wordy = castW + groupsW + repeatW <= room, castWords = castW + 2 * bare <= room;
    const float buttonY = midY - T::ControlHeight * 0.5f * s;
    if (in.addCast) {
        awlui::MoveTo(ImVec2(x, buttonY));
        const bool wantsCast = castWords ? awlui::Button(addCast, awlui::ButtonVariant::Secondary, awlui::ButtonSize::Md, ImVec2(0, 0), awlui::icons::Plus)
                                         : awlui::IconButton("##addcast", awlui::icons::Plus, addCast, false);
        in.addCast(wantsCast, awlui::LastItemMin(), awlui::LastItemMax());
        x += (castWords ? castW : bare) + 6.0f * s;
    }
    awlui::MoveTo(ImVec2(x, buttonY));
    const bool wantsGroups = wordy ? awlui::Button(groups, awlui::ButtonVariant::Ghost, awlui::ButtonSize::Md, ImVec2(0, 0), nullptr, true)
                                   : awlui::IconButton("##groups", peopleSign, groups, false);
    in.groups(wantsGroups, awlui::LastItemMin(), awlui::LastItemMax());
    x += (wordy ? groupsW : bare) + 2.0f * s;
    awlui::MoveTo(ImVec2(x, buttonY));
    if (wordy ? awlui::Button(repeat, in.repeat ? awlui::ButtonVariant::Secondary : awlui::ButtonVariant::Ghost)
              : awlui::IconButton("##repeat", awlui::icons::Copy, repeat, in.repeat.has_value())) {
        in.startRepeat();
    }

    x = right;
    int speed = 2;
    for (int i = 0; i < static_cast<int>(std::size(kSpeeds)); ++i) {
        if (std::abs(kSpeeds[i] - playback.getSpeed()) < std::abs(kSpeeds[speed] - playback.getSpeed())) speed = i;
    }
    x -= awlui::ButtonWidth(kSpeedNames[speed], awlui::ButtonSize::Md, false, true, awlui::ButtonVariant::Ghost);
    awlui::MoveTo(ImVec2(x, midY - T::ControlHeight * 0.5f * s));
    if (awlui::TextMenu("##speed", kSpeedNames[speed], nullptr, &speed, kSpeedNames, static_cast<int>(std::size(kSpeedNames)))) playback.setSpeed(kSpeeds[speed]);
    const char* speedLabel = L("common.speed");
    x -= 8.0f * s + awlui::TextWidth(TextRole::Caption, speedLabel);
    awlui::TextAt(ImVec2(x, midY - awlui::LineHeight(TextRole::Caption) * 0.5f), TextRole::Caption, speedLabel, 0.0f, T::TextMuted);
    x -= 12.0f * s;
    awlui::LineV(ImVec2(x, midY - 10.0f * s), 20.0f * s, T::BorderStrong);
    const char* topDown = L("playback.topdown");
    x -= 12.0f * s + awlui::ChipToggleWidth(topDown, "T");
    awlui::MoveTo(ImVec2(x, midY - 13.0f * s));
    awlui::ChipToggle(topDown, "T", &in.topDown, L("playback.topdown_tip"));
}

void PlanTimeline::drawStages(const Inputs& in, float top, float bottom) {
    const float s = awlui::Scale();
    const auto& stages = in.plan.stages;
    const size_t now = in.sheet.stageAt(nowOf(in.playback));
    for (size_t i = 0; i < stages.size(); ++i) {
        const float x = xAt(fight_plan::secondsOf(in.plan, stages[i].at));
        const float end = i + 1 < stages.size() ? xAt(fight_plan::secondsOf(in.plan, stages[i + 1].at)) : x1_;
        if (i > 0) {
            awlui::LineV(ImVec2(x, top), bottom - top, ImVec4(1.0f, 1.0f, 1.0f, 0.17f));
            awlui::DrawList()->AddTriangleFilled(ImVec2(x, top + 6.0f * s), ImVec2(x + 6.0f * s, top + 10.0f * s), ImVec2(x, top + 14.0f * s), awlui::ToU32(T::TextSecondary));
        }
        if (end < x0_ || x > x1_) continue;
        const float from = (std::max)(x, x0_ - 8.0f * s) + 10.0f * s;
        if (end - from > 24.0f * s) {
            awlui::TextAt(ImVec2(from, top + (kStages * s - awlui::LineHeight(TextRole::Caption)) * 0.5f - 1.0f * s), TextRole::Caption, stages[i].name.c_str(),
                          end - from - 6.0f * s, i == now ? T::TextPrimary : T::TextMuted);
        }
        const float wide = (std::min)(end - from, awlui::TextWidth(TextRole::Caption, stages[i].name.c_str()) + 8.0f * s);
        hit(Hit::On::Stage, i, ImVec2(x - 4.0f * s, top), ImVec2((std::max)(from + wide, x + 8.0f * s), top + kStages * s), stages[i].name + "\n" + L("planner.stage_tip"),
            fight_plan::secondsOf(in.plan, stages[i].at), i > 0);
        if (asked_ && std::abs(*asked_ - fight_plan::secondsOf(in.plan, stages[i].at)) < 0.05) openStage(in, i, ImVec2(x - 4.0f * s, top), ImVec2((std::max)(from + wide, x + 8.0f * s), top + kStages * s));
    }
}

void PlanTimeline::drawCasts(const Inputs& in, float top) {
    const float s = awlui::Scale();
    const double t = nowOf(in.playback);
    const float icon = (castRow_ - kUnderIcon) * s;
    for (size_t i = 0; i < in.sheet.casts().size(); ++i) {
        const SheetCast& cast = in.sheet.casts()[i];
        if (!isShown(cast.begins - span_ * 0.02, cast.ends)) continue;
        const float x = xAt(cast.begins), y = top + (castRow_ * static_cast<float>(castRows_[i]) + 2.0f) * s;
        const float lands = xAt(cast.lands), ends = xAt(cast.ends), bar = y + icon;
        const bool theirs = !in.only || contains(cast.people, *in.only);
        const float alpha = !theirs ? 0.25f : t > cast.ends && !in.only ? 0.55f : 1.0f;
        const auto line = [&](float from, float to, ImVec4 colour) {
            colour.w *= alpha;
            awlui::FillRect(ImVec2(from, bar), ImVec2(to, bar + 3.0f * s), colour);
        };
        line(x, lands, kWaiting);
        line(lands, ends, T::Info);
        const ImVec2 max(x + icon, bar);
        if (in.icons) awlui::DrawImage(in.icons->getSpellIcon(cast.cast->spell), ImVec2(x, y), max, ImVec4(1.0f, 1.0f, 1.0f, alpha));
        const size_t index = static_cast<size_t>(cast.cast - in.plan.casts.data());
        if (in.picked == fight_plan::Picked::cast(cast.cast->id)) {
            awlui::StrokeRect(ImVec2(x - 2.0f * s, y - 2.0f * s), ImVec2(max.x + 2.0f * s, max.y + 2.0f * s), T::Accent, 3.0f * s, 2.0f * s);
        }
        hit(Hit::On::Cast, index, ImVec2(x - 1.0f * s, y), ImVec2(max.x + 2.0f * s, bar + 4.0f * s), cast.title + ", " + clockOf(cast.begins), cast.begins);
    }
}

void PlanTimeline::drawRows(const Inputs& in, float left, float right, float top) {
    const float s = awlui::Scale();
    ImDrawList* draw = awlui::DrawList();
    for (int i = 0; i < shownRows_; ++i) {
        const SheetRow& row = in.sheet.rows()[static_cast<size_t>(firstRow_ + i)];
        const float y = top + kGroupRow * static_cast<float>(i) * s;
        const bool dim = in.only && std::ranges::none_of(row.frames, [&](const SheetFrame& f) { return contains(f.people, *in.only); });
        const float indent = (row.under ? 24.0f : 10.0f) * s;
        const bool picked = in.picked.kind == fight_plan::Picked::Kind::People &&
                            std::ranges::any_of(row.frames, [&](const SheetFrame& f) { return fight_plan::sameNames(in.plan.moves[f.move].who, in.picked.who); });
        ImVec4 colour = picked ? T::Accent : T::TextSecondary;
        if (dim) colour.w *= kNotTheirs;
        // Its name picks whoever it is about
        awlui::PushId(firstRow_ + i);
        awlui::MoveTo(ImVec2(left, y));
        if (!row.frames.empty() && awlui::HitArea("##row", ImVec2((kLabels - 16.0f) * s, kGroupRow * s))) {
            const double t = nowOf(in.playback);
            const auto nearest = std::ranges::min_element(row.frames, {}, [&](const SheetFrame& f) { return std::abs(f.at - t); });
            in.desk.picked = fight_plan::Picked::people(in.plan.moves[nearest->move].who);
        }
        if (!row.frames.empty() && awlui::LastItemHovered()) {
            awlui::FillRect(ImVec2(left, y), ImVec2(left + (kLabels - 16.0f) * s, y + kGroupRow * s - 1.0f), T::Surface2, 4.0f * s);
        }
        awlui::PopId();
        awlui::TextAt(ImVec2(left + indent, y + (kGroupRow * s - awlui::LineHeight(TextRole::Secondary)) * 0.5f), TextRole::Secondary, row.name.c_str(),
                      (kLabels - 20.0f) * s - indent, colour);
        awlui::LineH(ImVec2(left, y + kGroupRow * s - 1.0f), right - left, ImVec4(1.0f, 1.0f, 1.0f, 0.03f));
        draw->PushClipRect(ImVec2(x0_ - 9.0f * s, y), ImVec2(x1_ + 15.0f * s, y + kGroupRow * s), true);
        for (const SheetFrame& frame : row.frames) drawFrame(in, frame, row.name, y, in.only && !contains(frame.people, *in.only));
        draw->PopClipRect();
    }
}

void PlanTimeline::drawFrame(const Inputs& in, const SheetFrame& frame, const std::string& who, float rowTop, bool dim) {
    const float s = awlui::Scale();
    ImDrawList* draw = awlui::DrawList();
    const float alpha = dim ? kNotTheirs : 1.0f, y = rowTop + kGroupRow * 0.5f * s;
    const ImVec4 colour = frame.walk.late ? T::Danger : kFrame;
    const double there = (std::max)(frame.walk.there, frame.at);

    // The walk: from the first who leaves to the last who is there, wider as more of them arrive
    if (frame.walk.there - frame.walk.leaves > 0.15) {
        ImVec4 walk = frame.walk.late ? T::Danger : ImVec4(0.49f, 0.52f, 0.565f, 1.0f);
        walk.w = frame.walk.late ? 0.75f : 0.6f;
        const float from = xAt(frame.walk.leaves), to = xAt(there);
        draw->AddTriangleFilled(ImVec2(from, y), ImVec2(to, y - 6.0f * s), ImVec2(to, y + 6.0f * s), faded(walk, alpha));
    }
    // How long it holds them, and when they go back
    if (frame.until) {
        const float end = xAt(*frame.until);
        draw->AddRectFilled(ImVec2(xAt(there), y - 1.5f * s), ImVec2(end, y + 1.5f * s), faded(kFrame, 0.35f * alpha));
        if (in.plan.moves[frame.move].back) {
            draw->AddLine(ImVec2(end, y - 6.0f * s), ImVec2(end, y + 6.0f * s), faded(kFrame, alpha), 2.0f * s);
            hit(Hit::On::End, frame.move, ImVec2(end - 6.0f * s, rowTop), ImVec2(end + 6.0f * s, rowTop + kGroupRow * s),
                LF("planner.tip_back_fmt", clockOf(*frame.until).c_str()), *frame.until);
        }
    }
    // The moment that was chosen
    const float x = xAt(frame.at);
    const auto diamond = [&](float r, ImU32 fill) { draw->AddQuadFilled(ImVec2(x, y - r), ImVec2(x + r, y), ImVec2(x, y + r), ImVec2(x - r, y), fill); };
    const fight_plan::Move& move = in.plan.moves[frame.move];
    const bool picked = in.picked.kind == fight_plan::Picked::Kind::People && fight_plan::sameNames(move.who, in.picked.who);
    const double t = nowOf(in.playback);
    const bool now = picked && fight_plan::frameAt(in.plan, in.sheet, in.picked.who, t) == frame.move;
    diamond((now ? 10.0f : 9.0f) * s, awlui::ToU32(now ? T::Accent : T::Surface0));
    if (const ImVec4 fill = picked && !frame.walk.late ? T::Accent : colour; !move.rough) diamond(7.0f * s, faded(fill, alpha));
    else drawRoughSign(draw, ImVec2(x, y), 6.0f * s, ImVec4(fill.x, fill.y, fill.z, fill.w * alpha));
    std::string says = LF(move.thrown > 0 ? "planner.tip_thrown_fmt" : move.thereBy ? "planner.tip_there_fmt" : frame.at < 0.05 ? "planner.tip_from_fmt" : "planner.tip_off_fmt", who.c_str(), clockOf(frame.at).c_str());
    if (!move.at.cast.empty()) {
        const auto cast = std::ranges::find_if(in.sheet.casts(), [&](const SheetCast& c) { return c.cast->id == move.at.cast; });
        if (cast != in.sheet.casts().end()) {
            says += "\n" + LF(move.at.seconds < 0 ? "planner.tip_before_fmt" : "planner.tip_after_fmt",
                              awlui::format::formatOneDecimal(std::abs(move.at.seconds)).c_str(), cast->title.c_str());
        }
    }
    if (move.rough) says += "\n" + std::string(L("planner.rough"));
    if (frame.walk.late) says += "\n" + LF("planner.tip_late_fmt", clockOf(frame.walk.there).c_str());
    hit(Hit::On::Frame, frame.move, ImVec2(x - 9.0f * s, rowTop), ImVec2(x + 9.0f * s, rowTop + kGroupRow * s), std::move(says), there, frame.at > 0.05);
}

// ---- What the mouse does there --------------------------------------------------------------------------------------

void PlanTimeline::hit(Hit::On on, size_t index, ImVec2 min, ImVec2 max, std::string says, double at, bool moves) {
    const float s = awlui::Scale();
    if (awlui::MouseIn(ImVec2((std::max)(min.x, x0_ - 9.0f * s), min.y), ImVec2((std::min)(max.x, x1_ + 15.0f * s), max.y))) hit_ = Hit{on, index, std::move(says), at, moves, min, max};
}

void PlanTimeline::pick(const Inputs& in, const Hit& one) const {
    using fight_plan::Picked;
    const fight_plan::FightPlan& plan = in.desk.plan();
    if (one.on == Hit::On::Cast) in.desk.picked = Picked::cast(plan.casts[one.index].id);
    if (one.on == Hit::On::Death) in.desk.picked = Picked::death(plan.deaths[one.index].who);
    if (one.on == Hit::On::Frame || one.on == Hit::On::End) in.desk.picked = Picked::people(plan.moves[one.index].who);
}

// Where something that is dragged comes to lie: on the beginning or the end of a cast close by, else on half seconds
double PlanTimeline::snapped(const Inputs& in, const Hit& one, double seconds) const {
    const double perPixel = span_ / (std::max)(1.0f, x1_ - x0_);
    if (awlui::AltHeld()) return fight_plan::tenth(seconds);
    double best = std::round(seconds * 2) / 2, nearest = kSnapNear * awlui::Scale() * perPixel;
    const fight_plan::FightPlan& plan = in.desk.before().plan;
    const std::string self = one.on == Hit::On::Cast ? plan.casts[one.index].id : std::string();
    for (const SheetCast& cast : in.desk.before().sheet->casts()) {
        if (cast.cast->id == self || (!self.empty() && fight_plan::waitsFor(plan, cast.cast->at, self))) continue;
        for (const double at : {cast.begins, cast.lands}) {
            if (std::abs(at - seconds) >= nearest) continue;
            nearest = std::abs(at - seconds);
            best = at;
        }
    }
    return fight_plan::tenth(best);
}

// A click picks what is under the mouse, dragging moves it
void PlanTimeline::useMarks(const Inputs& in, float railY, float bandTop) {
    const float s = awlui::Scale();
    if (!grab_ && !hit_) return;
    const Hit& on = grab_ ? grab_->hit : *hit_;
    awlui::MoveTo(on.min);
    awlui::HitArea("##mark", ImVec2((std::max)(1.0f, on.max.x - on.min.x), (std::max)(1.0f, on.max.y - on.min.y)));
    if (awlui::LastItemHovered() || grab_) awlui::SetMouseShape(grab_ && grab_->moved ? awlui::MouseShape::ResizeH : awlui::MouseShape::Hand);
    const float mouse = awlui::MousePos().x;
    if (!grab_) {
        if (awlui::LastItemHovered() && awlui::MouseClicked()) grab_ = Grab{*hit_, hit_->at, mouse, false, hit_->at};
        if (grab_ && grab_->hit.on == Hit::On::Frame) grab_->from = grab_->to = in.sheet.frame(grab_->hit.index).at;
        return;
    }
    Grab& grab = *grab_;
    if (awlui::KeyPressed(ImGuiKey_Escape)) {
        in.desk.cancel();
        grab_.reset();
        return;
    }
    if (!grab.moved && grab.hit.moves && std::abs(mouse - grab.pressedAt) > kMarkDragFrom * s) {
        using fight_plan::Did;
        in.playback.pause();
        pick(in, grab.hit);
        const Did did = grab.hit.on == Hit::On::Cast ? Did::MoveCast : grab.hit.on == Hit::On::End ? Did::Back : grab.hit.on == Hit::On::Death ? Did::Death
                        : grab.hit.on == Hit::On::Stage ? Did::Stage : Did::Time;
        in.desk.begin(did, nowOf(in.playback));
        grab.moved = true;
    }
    if (grab.moved) {
        const double wanted = grab.from + (mouse - grab.pressedAt) * span_ / (std::max)(1.0f, x1_ - x0_);
        const double to = (std::max)(grab.hit.on == Hit::On::Cast ? 0.0 : 0.1, snapped(in, grab.hit, wanted));
        if (to != grab.to || !awlui::MouseDown()) {
            grab.to = to;
            in.desk.attempt([&](fight_plan::FightPlan& plan) {
                const size_t i = grab.hit.index;
                switch (grab.hit.on) {
                    case Hit::On::Cast: {
                        const std::string id = plan.casts[i].id;
                        fight_plan::moveCast(plan, id, fight_plan::atSeconds(plan, plan.casts[i].at, to));
                        break;
                    }
                    case Hit::On::Frame: fight_plan::setMoveTime(plan, i, fight_plan::atSeconds(plan, plan.moves[i].at, to)); break;
                    case Hit::On::End: {
                        const double at = fight_plan::secondsOf(plan, plan.moves[i].at);
                        fight_plan::setBack(plan, i, (std::max)(0.1, to - at));
                        break;
                    }
                    case Hit::On::Death: plan.deaths[i].at = fight_plan::atSeconds(plan, plan.deaths[i].at, to); break;
                    case Hit::On::Stage:
                        if (awlui::ShiftHeld()) plan.stages[i].at = fight_plan::atSeconds(plan, plan.stages[i].at, to);
                        else fight_plan::moveStage(plan, i, to);
                        break;
                }
            });
        }
        std::string time = clockOf(grab.to);
        if (const size_t before = in.desk.before().plan.casts.size(), now = in.desk.plan().casts.size(); grab.hit.on == Hit::On::Stage && now < before) {
            time += ". " + LF("planner.no_longer_fmt", static_cast<int>(before - now));
        }
        drawPlate(awlui::DrawList(), ImVec2(xAt(grab.to), bandTop + (kLineHeight - 6.0f) * s), time.c_str(), T::TextPrimary);
        awlui::LineV(ImVec2(xAt(grab.to), bandTop + kLineHeight * s), railY - bandTop - kLineHeight * s, ImVec4(T::Accent.x, T::Accent.y, T::Accent.z, 0.6f));
    }
    if (awlui::MouseDown()) return;
    if (grab.moved) {
        if (in.desk.finish()) in.goTo(grab.to);
    } else {
        pick(in, grab.hit);
        if (grab.hit.on == Hit::On::Stage) {
            openStage(in, grab.hit.index, grab.hit.min, grab.hit.max);
        } else {
            goTo(in.playback, grab.hit.at);
        }
    }
    grab_.reset();
}

void PlanTimeline::openStage(const Inputs& in, size_t index, ImVec2 min, ImVec2 max) {
    stage_ = index;
    std::snprintf(stageName_, sizeof(stageName_), "%s", in.plan.stages[index].name.c_str());
    stageMin_ = min;
    stageMax_ = max;
    naming_ = false;
    fresh_ = true;
    asked_.reset();
    awlui::OpenMenu("##stage");
}

void PlanTimeline::drawStageMenu(const Inputs& in) {
    using fight_plan::Did;
    const float s = awlui::Scale(), width = 280.0f * s, padding = 12.0f * s, room = width - 2 * padding;
    if (!awlui::MenuOpen("##stage")) return;
    if (!awlui::BeginPanelPopup("##stage", stageMin_, stageMax_, width, padding, awlui::DisplaySize().y * 0.4f, awlui::MenuAlign::Left)) return;
    if (stage_ >= in.plan.stages.size()) {
        awlui::CloseMenu();
        awlui::EndPanelPopup();
        return;
    }
    const double t = nowOf(in.playback), at = fight_plan::secondsOf(in.plan, in.plan.stages[stage_].at);
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    if (std::exchange(fresh_, false)) awlui::FocusNext();
    const bool entered = awlui::InlineField("##stagename", stageName_, sizeof(stageName_), L("planner.name_hint"), room);
    if (const std::string name = stageName_; !name.empty() && name != in.plan.stages[stage_].name) {
        in.desk.change(Did::Rename, t, [&](fight_plan::FightPlan& plan) { plan.stages[stage_].name = name; }, naming_);
        naming_ = true;
    }
    if (entered) awlui::CloseMenu();
    awlui::Gap(8.0f * s);
    if (awlui::MenuItem(LF("planner.go_there_fmt", clockOf(at).c_str()).c_str())) {
        goTo(in.playback, at);
        awlui::CloseMenu();
    }
    if (in.rooms.size() > 1) {
        awlui::MenuSeparator();
        for (const uint16_t one : in.rooms) {
            const bool now = in.plan.stages[stage_].room == one;
            if (!awlui::MenuRadio(LF("planner.room_fmt", one).c_str(), now) || now) continue;
            in.desk.change(Did::Stage, t, [&](fight_plan::FightPlan& plan) { plan.stages[stage_].room = one; });
            goTo(in.playback, at);
        }
        awlui::MenuSeparator();
    }
    // A stage that comes again
    bool any = false;
    for (size_t i = 0; i < in.plan.stages.size(); ++i) {
        const size_t casts = i == stage_ ? 0 : fight_plan::inBoth(in.plan, stage_, i).size();
        if (casts == 0) continue;
        if (!std::exchange(any, true)) awlui::MenuCaption(L("planner.same_as"));
        const std::string when = clockOf(fight_plan::secondsOf(in.plan, in.plan.stages[i].at));
        const std::string tip = LF("planner.same_as_tip_fmt", static_cast<int>(casts));
        if (!awlui::MenuItem({.label = in.plan.stages[i].name.c_str(), .figure = when.c_str(), .tooltip = tip.c_str()})) continue;
        in.desk.change(Did::Jobs, t, [&](fight_plan::FightPlan& plan) { fight_plan::sameAs(plan, stage_, i); });
        awlui::CloseMenu();
    }
    if (any) awlui::MenuSeparator();
    if (stage_ > 0 && awlui::MenuItem(L("planner.remove_stage"), nullptr, true, L("planner.remove_stage_tip"), awlui::MenuItemStyle::Danger)) {
        in.desk.change(Did::Stage, t, [&](fight_plan::FightPlan& plan) { fight_plan::removeStage(plan, stage_); });
        awlui::CloseMenu();
    }
    awlui::PopSpacing();
    awlui::EndPanelPopup();
}

}  // namespace planner
