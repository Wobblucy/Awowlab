// The part of an open plan that shows it to others: the map and what a video of the plan has written over it, one step
// after the other, with a pen for the floor. Nothing of the plan can be changed here.
#include "Planner/PlanView.h"
#include "AwlUI/Components.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Widgets.h"
#include "Camera/Camera3D.h"
#include "Core/LocalizationManager.h"
#include "Playback/PlaybackController.h"

#include <algorithm>
#include <cmath>

using awlui::MouseButton;
using awlui::TextRole;
using fight_plan::Step;

namespace planner {

namespace {

namespace T = awlui::theme;

constexpr double kSameMoment = 0.5;      // seconds: steps closer than this are one to talk about
constexpr float kBarHeight = 48, kBarUp = 18;

void penSign(ImDrawList* draw, ImVec2 at, float size, ImU32 colour) { awlui::icons::Edit(draw, at, size, colour); }

void arrowSign(ImDrawList* draw, ImVec2 at, float size, ImU32 colour) {
    const float in = size * 0.18f, head = size * 0.42f;
    const ImVec2 tip(at.x + size - in, at.y + in);
    draw->AddLine(ImVec2(at.x + in, at.y + size - in), tip, colour, 1.6f);
    draw->AddLine(tip, ImVec2(tip.x - head, tip.y), colour, 1.6f);
    draw->AddLine(tip, ImVec2(tip.x, tip.y + head), colour, 1.6f);
}

}  // namespace

// The moments there is something to say about: every cast that isn't ignored, and moves with words of their own
std::vector<size_t> PlanView::toShow() const {
    std::vector<size_t> all;
    const std::vector<Step>& steps = sheet_->steps();
    for (size_t i = 0; i < steps.size(); ++i) {
        const Step& step = steps[i];
        if (step.state == Step::State::Ignored) continue;
        if (step.casts.empty() && fight_plan::noteOf(*plan_, *sheet_, step).empty()) continue;
        if (!all.empty() && step.at - steps[all.back()].at < kSameMoment) {
            if (steps[all.back()].casts.empty()) all.back() = i;
            continue;
        }
        all.push_back(i);
    }
    return all;
}

void PlanView::startShow(const Inputs& in) {
    pick({});
    stopAiming();
    press_ = {};
    menuOn_.clear();
    in.playback.pause();
    readBook(in);
    show_ = std::make_unique<Show>();
    show_->before = in.camera;
    show_->above = camera_.orthographicMode;
    show_->room = fitted_;
}

void PlanView::hopShow(PlaybackController& playback, int way) {
    const std::vector<size_t> steps = toShow();
    std::optional<double> to;
    for (const size_t i : steps) {
        const double at = sheet_->steps()[i].at;
        if (way > 0 && at > t_ + 0.05) {
            to = at;
            break;
        }
        // Back is first to where this one begins
        if (way < 0 && at < t_ - (playback.isPlaying() ? 1.0 : 0.05)) to = at;
    }
    if (!to) return;
    playback.pause();
    goToSoon(*to);
    show_->pen.clear();
}

void PlanView::showKeys(const Inputs& in) {
    for (const ImGuiKey key : {ImGuiKey_LeftArrow, ImGuiKey_RightArrow, ImGuiKey_PageUp, ImGuiKey_PageDown}) awlui::KeepForScene(key);
    if (!awlui::KeysFree()) return;
    const auto pressed = [](ImGuiKey key) { return awlui::SceneKeyPressed(key, false); };
    PlaybackController& playback = in.playback;
    if (awlui::CtrlHeld()) {
        if (awlui::SceneKeyPressed(ImGuiKey_Z)) show_->pen.takeBack();
        return;
    }
    playKeys(playback);
    // The second pair is what a clicker for slides sends
    if (awlui::SceneKeyPressed(ImGuiKey_RightArrow) || awlui::SceneKeyPressed(ImGuiKey_PageDown)) hopShow(playback, 1);
    if (awlui::SceneKeyPressed(ImGuiKey_LeftArrow) || awlui::SceneKeyPressed(ImGuiKey_PageUp)) hopShow(playback, -1);
    const auto take = [&](Show::Tool tool) { show_->tool = show_->tool == tool ? Show::Tool::Hand : tool; };
    if (pressed(ImGuiKey_P)) take(Show::Tool::Pen);
    if (pressed(ImGuiKey_R)) take(Show::Tool::Arrow);
    if (pressed(ImGuiKey_C) || pressed(ImGuiKey_Backspace)) show_->pen.clear();
}

void PlanView::usePen(const Inputs& in) {
    FloorPen& pen = show_->pen;
    if (pen.drawing()) {
        if (const auto floor = floorUnder(in.camera, awlui::MousePos())) pen.go(*floor);
        if (!awlui::MouseDown(MouseButton::Left)) pen.finish();
        return;
    }
    if (press_.on == Press::On::Floor) {
        if (awlui::MouseDown(MouseButton::Left)) dragMap(in.camera);
        else press_ = {};
        return;
    }
    if (awlui::MouseOnUi() || press_.on != Press::On::Nothing || !awlui::MouseClicked(MouseButton::Left)) return;
    if (show_->tool == Show::Tool::Hand) {
        press_ = {};
        press_.on = Press::On::Floor;
    } else if (const auto floor = floorUnder(in.camera, awlui::MousePos())) {
        pen.begin(*floor, show_->colour, show_->tool == Show::Tool::Arrow);
    }
}

void PlanView::renderShow(const Inputs& in) {
    if (const uint16_t room = sheet_->roomAt(t_); fitted_ != room) {
        fitRoom(in.camera, 0, (kBarHeight + kBarUp) * awlui::Scale());
        fitted_ = room;
        show_->pen.clear();              // that was drawn on another floor
    }
    awlui::SetPopupBounds(ImVec2(0.0f, 0.0f), awlui::DisplaySize());
    moveCamera(in);
    if (only()) lookAt(in.camera, sheet_->whereIs(only_, t_), 0, 0);
    usePen(in);
    showKeys(in);

    {
        // As large as in a video, for those who watch a stream of it
        const awlui::ScaleFor scale((std::max)(awlui::Scale(), filmScale(awlui::DisplaySize().y)));
        ImDrawList* draw = awlui::SceneDrawList();
        drawTold(in, draw, awlui::DisplaySize(), {firstTimes(0), true, true});
        show_->pen.draw(draw, awlui::Scale(), [&](Spot spot) -> std::optional<ImVec2> {
            const Seen seen = see(in.camera, spot);
            return seen.visible ? std::optional(seen.at) : std::nullopt;
        });
    }
    if (!drawShowBar(in) && !awlui::KeyPressed(ImGuiKey_Escape)) return;
    in.camera = show_->before;
    camera_.orthographicMode = show_->above;
    fitted_ = show_->room;               // in another one by now, the camera has to look for it
    show_.reset();
}

bool PlanView::drawShowBar(const Inputs& in) {
    const float s = awlui::Scale(), button = T::ControlHeight * s, gap = 6.0f * s, apart = 14.0f * s, padding = 10.0f * s;
    const std::vector<size_t> steps = toShow();
    size_t now = SIZE_MAX;
    for (size_t k = 0; k < steps.size() && sheet_->steps()[steps[k]].at <= t_ + 0.05; ++k) now = k;
    std::string title = L("planner.show_before");
    if (now != SIZE_MAX) {
        const Step& step = sheet_->steps()[steps[now]];
        title = step.casts.empty() ? L("planner.movement_only") : sheet_->casts()[step.casts.front()].title;
    }
    const std::string count = LF("planner.show_count_fmt", static_cast<int>(now == SIZE_MAX ? 0 : now + 1), static_cast<int>(steps.size()));
    const float countWidth = awlui::TextWidth(TextRole::NumberSmall, count.c_str()), titleRoom = 200.0f * s, playWidth = 40.0f * s;
    const char *clear = L("planner.show_clear"), *done = L("planner.show_done");
    const float clearWidth = awlui::ButtonWidth(clear, awlui::ButtonSize::Md, false, false, awlui::ButtonVariant::Ghost), doneWidth = awlui::ButtonWidth(done);
    const float width = 2 * padding + 2 * button + 2 * gap + titleRoom + countWidth + apart + playWidth + apart +
                        (2 + FloorPen::kColours) * button + clearWidth + apart + doneWidth;
    const ImVec2 display = awlui::DisplaySize();
    const ImVec2 min((display.x - width) * 0.5f, display.y - (kBarHeight + kBarUp) * s), max(min.x + width, min.y + kBarHeight * s);
    awlui::BeginSceneBox("##PlanShow", min, max);
    const float middle = (min.y + max.y) * 0.5f, y = middle - button * 0.5f;
    float x = min.x + padding;
    const auto sign = [&](const char* id, awlui::IconFn icon, const char* tip, bool active) {
        awlui::MoveTo(ImVec2(x, y));
        x += button;
        return awlui::IconButton(id, icon, tip, active);
    };
    if (sign("##back", awlui::icons::ChevronLeft, L("planner.show_back_tip"), false)) hopShow(in.playback, -1);
    x += gap;
    awlui::TextAt(ImVec2(x, middle - awlui::LineHeight(TextRole::Body) * 0.5f), TextRole::Body, title.c_str(), titleRoom - 8.0f * s, T::TextPrimary);
    x += titleRoom;
    awlui::TextAt(ImVec2(x, middle - awlui::LineHeight(TextRole::NumberSmall) * 0.5f), TextRole::NumberSmall, count.c_str(), 0, T::TextMuted);
    x += countWidth + gap;
    if (sign("##next", awlui::icons::ChevronRight, L("planner.show_next_tip"), false)) hopShow(in.playback, 1);
    x += apart;
    const bool plays = in.playback.isPlaying();
    awlui::MoveTo(ImVec2(x, y));
    if (awlui::TransportButton("##play", plays ? awlui::Transport::Pause : awlui::Transport::Play, !plays, true, L("planner.show_play_tip"))) playOrPause(in.playback);
    x += playWidth + apart;

    Show& mine = *show_;
    const auto tool = [&](const char* id, awlui::IconFn icon, const char* tip, Show::Tool one) {
        if (sign(id, icon, tip, mine.tool == one)) mine.tool = mine.tool == one ? Show::Tool::Hand : one;
    };
    tool("##pen", penSign, L("planner.show_pen_tip"), Show::Tool::Pen);
    tool("##arrow", arrowSign, L("planner.show_arrow_tip"), Show::Tool::Arrow);
    for (int c = 0; c < FloorPen::kColours; ++c) {
        awlui::PushId(c);
        awlui::MoveTo(ImVec2(x, y));
        const bool clicked = awlui::HitArea("##colour", ImVec2(button, button)), over = awlui::LastItemHovered();
        awlui::ItemTooltip(L("planner.show_colour_tip"));
        awlui::PopId();
        const ImVec2 centre(x + button * 0.5f, middle);
        awlui::DrawList()->AddCircleFilled(centre, 6.0f * s, awlui::ToU32(FloorPen::colour(c)));
        if (over || (mine.colour == c && mine.tool != Show::Tool::Hand)) awlui::DrawList()->AddCircle(centre, 9.0f * s, awlui::ToU32(T::TextPrimary), 0, 1.5f * s);
        if (clicked) {
            mine.colour = c;
            if (mine.tool == Show::Tool::Hand) mine.tool = Show::Tool::Pen;
        }
        x += button;
    }
    awlui::MoveTo(ImVec2(x, y));
    awlui::BeginDisabled(mine.pen.empty());
    if (awlui::Button(clear, awlui::ButtonVariant::Ghost)) mine.pen.clear();
    awlui::ItemTooltip(L("planner.show_clear_tip"));
    awlui::EndDisabled();
    x += clearWidth + apart;
    awlui::MoveTo(ImVec2(x, y));
    const bool leaves = awlui::Button(done);
    awlui::ItemTooltip(L("planner.show_done_tip"));
    awlui::EndSceneBox();
    return leaves;
}

}  // namespace planner
