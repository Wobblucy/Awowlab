#include "Planner/PlanView.h"
#include "AwlUI/Components.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Widgets.h"
#include "Camera/Camera3D.h"
#include "Core/LocalizationManager.h"
#include "Core/Plan/PlanDuties.h"
#include "Planner/PlanMarks.h"
#include "Playback/PlaybackController.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <vector>

using awlui::TextRole;
using fight_plan::Part;
using fight_plan::SheetJob;

namespace planner {

namespace {

namespace T = awlui::theme;

constexpr float kNearest = 92.0f;        // the camera's distance when it goes to one player
constexpr float kKeysPerSecond = 0.5f;   // of the window's height, for W A S D
constexpr float kTurnPerPixel = 0.005f;
constexpr double kStartsWithin = 0.5;

constexpr double kSameField = 1.2;       // seconds between two steps of a number that are one change

// For the words on the undo button
const char* wordsFor(fight_plan::Did what) {
    using fight_plan::Did;
    switch (what) {
        case Did::Move: return L("planner.did_move");
        case Did::Shape: return L("planner.did_shape");
        case Did::Crowd: return L("planner.did_crowd");
        case Did::Time: return L("planner.did_time");
        case Did::Arrival: return L("planner.did_arrival");
        case Did::Back: return L("planner.did_back");
        case Did::RemoveMove: return L("planner.did_remove_move");
        case Did::AddCast: return L("planner.did_add_cast");
        case Did::MoveCast: return L("planner.did_move_cast");
        case Did::Aim: return L("planner.did_aim");
        case Did::Caster: return L("planner.did_caster");
        case Did::CastLength: return L("planner.did_cast_length");
        case Did::RemoveCast: return L("planner.did_remove_cast");
        case Did::Jobs: return L("planner.did_jobs");
        case Did::Group: return L("planner.did_group");
        case Did::Stage: return L("planner.did_stage");
        case Did::Repeat: return L("planner.did_repeat");
        case Did::Paste: return L("planner.did_paste");
        case Did::Rename: return L("planner.did_rename");
        case Did::Death: return L("planner.did_death");
        case Did::Keep: return L("planner.did_keep");
        case Did::Body: return L("planner.did_body");
        case Did::Marker: return L("planner.did_marker");
        case Did::Ignore: return L("planner.did_ignore");
        case Did::Between: return L("planner.did_between");
        case Did::Note: return L("planner.did_note");
        case Did::Take: return L("planner.did_take");
        case Did::Character: return L("planner.did_character");
        case Did::Health: return L("planner.did_health");
        case Did::Effect: return L("planner.did_effect");
        case Did::Length: return L("planner.did_length");
        case Did::File:
        case Did::Count: break;
    }
    return L("planner.did_file");
}

}  // namespace

void PlanView::show(fight_plan::PlanDesk& desk, const fight_plan::NameBook& names, bool elsewhere) {
    desk_ = &desk;
    names_ = &names;
    take();
    camera_.enableFollow = false;
    if (elsewhere) {
        fitted_.reset();
        camera_.orthographicMode = true;
    }
    // They get marks that can be picked, and step back while one player's part is shown
    units_.renderFriendlyPlayers = false;
    nameplates_.showNameplates = false;
}

void PlanView::take() {
    shown_ = desk_->now();
    plan_ = &shown_->plan;
    sheet_ = shown_->sheet.get();
    picked_ = desk_->picked;
    hideNames();
}

void PlanView::hideNames() {
    if (shows() == NamesShown::Real) {
        masked_.reset();
        return;
    }
    if (!masked_ || masked_->of != shown_) {
        fight_plan::NameBook::Masked masked = names_->masked(shown_->plan);
        auto next = std::make_unique<Masked>(shown_, std::move(masked.plan), nullptr);
        next->sheet = std::make_unique<fight_plan::PlanSheet>(next->plan, shown_->fight, std::move(masked.groups));
        masked_ = std::move(next);
    }
    plan_ = &masked_->plan;
    sheet_ = masked_->sheet.get();
}

bool PlanView::change(Did what, const Edit& edit, const char* field) {
    const double now = awlui::Now();
    const bool more = field && field_ == field && now - fieldAt_ < kSameField;
    field_ = field ? field : "";
    fieldAt_ = now;
    const bool made = desk_->change(what, t_, edit, more);
    if (const std::string why = desk_->takeRefusal(); !why.empty()) say(LF("planner.refused_fmt", why.c_str()));
    return made;
}

void PlanView::takeBack(bool again) {
    field_.clear();
    if (const auto t = again ? desk_->redo() : desk_->undo()) goToSoon(*t);
}

void PlanView::takeCamera(Camera3D& camera) {
    replays_ = {camera.getYaw(), camera.getPitch(), camera.getDistance(), camera.getHeightOffset(), 0, 0, 0, camera.isOrthographicMode()};
    camera.getTarget(replays_.x, replays_.y, replays_.z);
}

void PlanView::giveCameraBack(Camera3D& camera) {
    camera.setOrthographicMode(false);
    camera.rotate(replays_.yaw - camera.getYaw(), replays_.pitch - camera.getPitch());
    camera.zoom(replays_.distance - camera.getDistance());
    camera.setHeightOffset(replays_.height);
    camera.setTarget(replays_.x, replays_.y, replays_.z);
    camera.setOrthographicMode(replays_.above);
}

PlanView::Seen PlanView::see(Camera3D& camera, Spot spot, float height) const {
    const ImVec2 display = canvas();
    const auto x = static_cast<float>(plan_->middleX + spot.north), y = static_cast<float>(plan_->middleY - spot.east);
    const auto at = camera.worldToScreen(x, y, height, display.x, display.y);
    // A yard to either side of the way it looks, so one of the two is always in the picture
    const float side = at.x > display.x * 0.5f ? -1.0f : 1.0f, yaw = camera.getYaw();
    const auto beside = camera.worldToScreen(x - std::sin(yaw) * side, y + std::cos(yaw) * side, height, display.x, display.y);
    if (!at.visible || !beside.visible) return {ImVec2(at.x, at.y), 0, false};
    return {ImVec2(at.x, at.y), std::hypot(beside.x - at.x, beside.y - at.y), true};
}

void PlanView::lookAt(Camera3D& camera, Spot spot, float top, float below, float right) const {
    const auto x = static_cast<float>(plan_->middleX + spot.north), y = static_cast<float>(plan_->middleY - spot.east);
    camera.setTarget(x, y, 0);
    const float perYard = see(camera, spot).perYard;
    if (perYard <= 0) return;
    const float up = (below - top) * 0.5f / perYard;
    camera.moveRelative(right * 0.5f / perYard, up);
}

void PlanView::fitRoom(Camera3D& camera, float top, float below, float right) const {
    auto [low, high] = sheet_->ground(t_);
    for (const size_t i : fight_plan::markersAt(*plan_, t_)) {
        const Spot spot = plan_->markers[i].spot;
        low = {(std::min)(low.east, spot.east), (std::min)(low.north, spot.north)};
        high = {(std::max)(high.east, spot.east), (std::max)(high.north, spot.north)};
    }
    const Spot middle{(low.east + high.east) / 2, (low.north + high.north) / 2};
    const ImVec2 display = canvas();
    camera.setOrthographicMode(true);
    camera.rotate(std::numbers::pi_v<float> - camera.getYaw(), 0.0f);   // north is up
    camera.setHeightOffset(0.0f);
    camera.setTarget(static_cast<float>(plan_->middleX + middle.north), static_cast<float>(plan_->middleY - middle.east), 0);
    const float perYard = see(camera, middle).perYard;
    if (perYard <= 0) return;
    const float wide = (std::max)(30.0f, static_cast<float>(high.east - low.east)) + 2 * kAround;
    const float tall = (std::max)(30.0f, static_cast<float>(high.north - low.north)) + 2 * kAround;
    const float want = (std::min)((display.x - right) / wide, (display.y - top - below) / tall);
    if (want > 0) camera.zoom(camera.getDistance() * (perYard / want - 1.0f));
    lookAt(camera, middle, top, below, right);
}

std::optional<size_t> PlanView::only() const {
    if (only_.empty()) return std::nullopt;
    const auto it = std::ranges::find(plan_->players, only_, &fight_plan::Player::id);
    return it == plan_->players.end() ? std::nullopt : std::optional(static_cast<size_t>(it - plan_->players.begin()));
}

void PlanView::showOnly(Camera3D& camera, std::optional<size_t> player) {
    const bool was = !only_.empty();
    only_ = player ? plan_->players[*player].id : std::string();
    float z = 0;
    if (player && !was) {
        camera.getTarget(beforeOnly_.x, beforeOnly_.y, z);
        beforeOnly_.distance = camera.getDistance();
        if (camera.getDistance() > kNearest) camera.zoom(kNearest - camera.getDistance());
    } else if (!player && was) {
        camera.setTarget(beforeOnly_.x, beforeOnly_.y, z);
        camera.zoom(beforeOnly_.distance - camera.getDistance());
    }
}

// Plans are written in tenths of a second. The line stands on one when it stands, so what is done there is done there
// and not just after, unless it stands at something that isn't. A click right beside the start means the start, where
// dragging changes where people begin.
void PlanView::rest(PlaybackController& playback) {
    const double tenth = t_ < kStartsWithin ? 0 : fight_plan::tenth(t_);
    if (playback.isPlaying() || go_ || awlui::MouseDown() || std::abs(tenth - t_) < 1e-4 || tenth > plan_->seconds) return;
    const auto here = [&](double at) { return std::abs(at - t_) < 2e-3; };
    if (std::ranges::any_of(sheet_->stops(), here) || std::ranges::any_of(sheet_->casts(), here, &fight_plan::SheetCast::begins)) return;
    goTo(playback, tenth);
    t_ = nowOf(playback);
}

PlanView::Goes PlanView::render(const Inputs& in) {
    if (!desk_) return Goes::Nowhere;
    take();
    if (film_) {
        renderFilm(in);
        return Goes::Nowhere;
    }
    if (!only_.empty() && !only()) showOnly(in.camera, std::nullopt);   // not in this version of the plan
    if (go_) {
        // A change may have made the fight longer, and the replay hears of it a little later
        const bool room = (in.playback.getMaxTime() - in.playback.getMinTime()) / 1000.0 >= *go_ - 0.05;
        goTo(in.playback, *go_);
        if (room || ++goTries_ > 30) go_.reset();
    }
    t_ = nowOf(in.playback);
    rest(in.playback);
    if (show_) {
        renderShow(in);
        return Goes::Nowhere;
    }
    const auto band = [&] {
        return PlanTimeline::Inputs{*desk_, *plan_, *sheet_, picked_, in.playback, in.icons, camera_.orthographicMode, only(), repeat_,
                                    [this](double seconds) { goToSoon(seconds); },
                                    whoOpen_ ? PlanTimeline::Menu() : [&](bool pressed, ImVec2 min, ImVec2 max) { drawAddCast(in, pressed, min, max); },
                                    [this](bool pressed, ImVec2 min, ImVec2 max) { drawGroups(pressed, min, max); },
                                    [this] { startRepeat(); },
                                    [&](const fight_plan::SheetCast& cast) { castTip(in, cast); }, rooms_};
    };
    timeline_.layOut(band());
    seenTop_ = awlui::SceneBarHeight();
    if (const uint16_t room = sheet_->roomAt(t_); fitted_ != room) {
        fitRoom(in.camera, seenTop_, timeline_.height(), besideWho());
        fitted_ = room;
    }
    const ImVec2 display = awlui::DisplaySize();
    awlui::SetPopupBounds(ImVec2(0.0f, seenTop_), display);
    moveCamera(in);
    if (only()) lookAt(in.camera, sheet_->whereIs(only_, t_), seenTop_, timeline_.height(), besideWho());
    placeMarks(in);
    usePointer(in);
    takeKeys(in);
    // What was just done shows at once
    if (const auto before = shown_; take(), before != shown_) timeline_.layOut(band());
    placeMarks(in);

    toldCast_ = false;
    const Goes goes = drawBar(in);
    float top = seenTop_ + drawProblem(seenTop_);
    top += drawMisses(in, top);
    drawPicked(in);
    drawPeople(in);
    drawUnderMouse(in);
    drawSceneMenu(in);
    timeline_.render(band());
    if (only()) {
        if (!whoOpen_) drawPart(in, top);     // the panel says the same and more
    }
    else drawAim(top);
    const float found = drawFound(in, top);
    drawMapTools(in, top, found);
    drawLine(in);
    if (whoOpen_) drawWho(in, top);
    return goes;
}

PlanView::Goes PlanView::drawBar(const Inputs& in) {
    const float s = awlui::Scale();
    const std::string name = !plan_->name.empty() ? plan_->name : plan_->encounterName;
    const awlui::Crumb crumbs[] = {{L("common.home")}, {L("planner.title")}, {name.c_str()}};
    const awlui::SceneBarFrame bar = awlui::BeginSceneBar("##PlanBar", L("landing.title"), crumbs, 3, 2);
    const float y = (bar.min.y + bar.max.y - T::ControlHeight * s) * 0.5f;
    float trail = bar.trailEnd + 2.0f * s;
    awlui::MoveTo(ImVec2(trail, y));
    if (awlui::IconButton("##planname", awlui::icons::Edit, L("planner.rename_plan_tip"), false)) {
        std::snprintf(planName_, sizeof(planName_), "%s", plan_->name.c_str());
        awlui::OpenMenu("##plan_name");
    }
    drawPlanName(awlui::LastItemMin(), awlui::LastItemMax());
    trail += T::ControlHeight * s;
    float x = bar.max.x;
    const auto place = [&](float width) {
        x -= width;
        awlui::MoveTo(ImVec2(x, y));
        x -= 8.0f * s;
    };
    place(awlui::ButtonWidth("?", awlui::ButtonSize::Md, false, false, awlui::ButtonVariant::Ghost));
    if (awlui::Button("?", awlui::ButtonVariant::Ghost)) awlui::OpenMenu("##plan_keys");
    const ImVec2 buttonMin = awlui::LastItemMin(), buttonMax = awlui::LastItemMax();
    awlui::ItemTooltip(L("replay.keys_tip"));
    drawKeys(buttonMin, buttonMax);

    const auto button = [&](const char* text, bool on) {
        place(awlui::ButtonWidth(text, awlui::ButtonSize::Md, false, false, awlui::ButtonVariant::Ghost));
        return awlui::Button(text, on ? awlui::ButtonVariant::Secondary : awlui::ButtonVariant::Ghost);
    };
    if (button(L("common.share"), false)) share_.open();
    // With the names it has, whatever is shown
    const ImVec2 shareMin = awlui::LastItemMin(), shareMax = awlui::LastItemMax();
    if (share_.draw(shown_->plan, *names_, in.icons, shareMin, shareMax)) take_.ask();
    if (const auto came = take_.draw(*desk_, *names_, t_, in.icons, shareMin, shareMax)) say(*came == 1 ? L("planner.took_one") : LF("planner.took_fmt", static_cast<int>(*came)));
    else if (const std::string why = desk_->takeRefusal(); !why.empty()) say(LF("planner.refused_fmt", why.c_str()));
    if (button(L("planner.show_button"), false)) startShow(in);
    awlui::ItemTooltip(L("planner.show_tip"));
    if (button(L("planner.replay_button"), false)) wantsReplay_ = true;
    awlui::ItemTooltip(L("planner.replay_tip"));
    if (button(L("planner.check_button"), pull_.has_value())) wantsPull_ = true;
    awlui::ItemTooltip(L("planner.check_tip"));
    if (button(L("planner.film_button"), false)) filmMenu_.open();
    if (filmMenu_.isOpen()) {
        FilmMenu::About about{plan_->seconds, t_, 0, 0, fight_plan::clipsOf(*plan_, *sheet_, FilmMenu::kLongestClip), {}};
        if (plan_->stages.size() > 1) {
            const size_t stage = sheet_->stageAt(t_);
            about.stageFrom = stage == 0 ? 0 : fight_plan::secondsOf(*plan_, plan_->stages[stage].at);
            about.stageTo = stage + 1 < plan_->stages.size() ? fight_plan::secondsOf(*plan_, plan_->stages[stage + 1].at) : plan_->seconds;
        }
        if (const auto one = only()) about.follows = plan_->players[*one].name;
        const std::string title = shown_->plan.name.empty() ? shown_->plan.encounterName : shown_->plan.name;
        if (auto wish = filmMenu_.draw(about, title, names_->clean(title), awlui::LastItemMin(), awlui::LastItemMax())) startFilm(in, std::move(*wish));
    }
    const NamesShown shows = namesShown();
    if (button(L("common.names"), shows != NamesShown::Real)) awlui::OpenMenu("##plan_names");
    awlui::ItemTooltip(L("planner.names_tip"));
    if (awlui::BeginMenuPopup("##plan_names", awlui::MenuAlign::Right)) {
        if (awlui::MenuRadio(L("planner.names_real"), shows == NamesShown::Real)) showNamesAs(NamesShown::Real);
        if (awlui::MenuRadio(L("planner.names_stand_ins"), shows == NamesShown::StandIns)) showNamesAs(NamesShown::StandIns);
        if (awlui::MenuRadio(L("planner.names_none"), shows == NamesShown::None)) showNamesAs(NamesShown::None);
        awlui::MenuSeparator();
        if (awlui::MenuItem(L("planner.roster"))) askRaid();
        awlui::EndMenuPopup();
    }
    drawRaid(awlui::LastItemMin(), awlui::LastItemMax());

    const char* who = L("planner.who_does_what");
    const float width = awlui::ButtonWidth(who, awlui::ButtonSize::Md, false, false, awlui::ButtonVariant::Secondary);
    place(width);
    if (awlui::Button(who, whoOpen_ ? awlui::ButtonVariant::Secondary : awlui::ButtonVariant::Ghost, awlui::ButtonSize::Md, ImVec2(width, 0))) whoOpen_ = !whoOpen_;
    const bool clash = std::ranges::any_of(sheet_->jobs(), &SheetJob::twoPlaces);
    if (clash || std::ranges::any_of(sheet_->jobs(), [](const SheetJob& job) { return job.tooSoon.has_value(); })) {
        const ImVec2 max = awlui::LastItemMax();
        awlui::DrawList()->AddCircleFilled(ImVec2(max.x - 6.0f * s, y + T::ControlHeight * 0.5f * s), 3.5f * s, awlui::ToU32(T::Accent));
        awlui::ItemTooltip(L(clash ? "planner.part_clash" : "planner.part_too_soon"));
    }
    // Undo and redo, with what they would do
    for (const bool again : {true, false}) {
        place(T::ControlHeight * s);
        const auto next = again ? desk_->nextRedo() : desk_->nextUndo();
        const std::string tip = next ? LF(again ? "planner.redo_fmt" : "planner.undo_fmt", wordsFor(*next)) : std::string(L(again ? "planner.redo_none" : "planner.undo_none"));
        awlui::BeginDisabled(!next);
        if (awlui::IconButton(again ? "##redo" : "##undo", again ? awlui::icons::Redo : awlui::icons::Undo, tip.c_str(), false)) takeBack(again);
        awlui::EndDisabled();
    }
    const char* saved = L(saving_ == Saving::Done ? "planner.saved" : saving_ == Saving::Soon ? "planner.saving" : "planner.not_saved");
    x -= awlui::TextWidth(TextRole::Caption, saved) + 4.0f * s;
    if (x > trail + 12.0f * s) {
        awlui::TextAt(ImVec2(x, (bar.min.y + bar.max.y - awlui::LineHeight(TextRole::Caption)) * 0.5f), TextRole::Caption, saved, 0.0f,
                      saving_ == Saving::Failed ? T::Danger : T::TextMuted);
    }
    awlui::EndSceneBar();
    return bar.crumbClicked == 0 ? Goes::Home : bar.crumbClicked == 1 || wantsReplay_ || wantsPull_ || wantsNight_ || pullFrom_ ? Goes::Planner : Goes::Nowhere;
}

void PlanView::drawKeys(ImVec2 buttonMin, ImVec2 buttonMax) {
    const float s = awlui::Scale(), width = 360.0f * s, padding = 14.0f * s;
    if (!awlui::BeginPanelPopup("##plan_keys", buttonMin, buttonMax, width, padding, awlui::DisplaySize().y * 0.8f)) return;
    const awlui::KeyHint keys[] = {{L("help.key_lmb"), L("planner.keys_drag")},
                                   {L("help.key_shift_drag"), L("planner.keys_box")},
                                   {"Shift", L("planner.keys_shift")},
                                   {L("planner.keys_middle"), L("planner.keys_pan")},
                                   {L("help.key_rmb"), L("planner.keys_right")},
                                   {L("help.key_scroll"), L("help.scroll")},
                                   {L("help.key_scroll"), L("planner.keys_zoom_time")},
                                   {L("common.space"), L("help.space")},
                                   {"Q / E", L("planner.keys_skip")},
                                   {"Shift+Q / E", L("planner.keys_frames")},
                                   {"C", L("planner.keys_cast")},
                                   {"J", L("planner.who_does_what")},
                                   {"Ctrl+Z / Y", L("planner.keys_undo")},
                                   {"Ctrl+C / V", L("planner.keys_copy")},
                                   {"Ctrl+A", L("planner.keys_all")},
                                   {"Del", L("planner.keys_delete")},
                                   {"T", L("help.t")},
                                   {"1 - 5", L("common.speed")},
                                   {"Esc", L("planner.keys_escape")}};
    float column = 0;
    for (const awlui::KeyHint& key : keys) column = (std::max)(column, awlui::KeycapWidth(key.key));
    column += 12.0f * s;
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    drawFirstSteps(width - 2 * padding);
    awlui::SectionCaption(L("help.title"), nullptr, T::TextMuted, width - 2 * padding);
    awlui::Gap(4.0f * s);
    const float row = 26.0f * s, line = awlui::LineHeight(TextRole::Body);
    for (const awlui::KeyHint& key : keys) {
        const ImVec2 at = awlui::Cursor();
        awlui::MoveTo(ImVec2(at.x, at.y + (row - awlui::LineHeight(TextRole::Label) - 4.0f) * 0.5f));
        awlui::Keycap(key.key);
        const float room = width - 2 * padding - column;
        awlui::MoveTo(ImVec2(at.x + column, at.y + (row - line) * 0.5f));
        const float tall = awlui::Paragraph(TextRole::Body, key.label, room, line);
        awlui::MoveTo(at);
        awlui::Reserve(ImVec2(width - 2 * padding, tall + row - line));
    }
    awlui::PopSpacing();
    awlui::EndPanelPopup();
}

void PlanView::drawFirstSteps(float room) {
    const float s = awlui::Scale(), line = awlui::LineHeight(TextRole::Body) + 4.0f * s, number = 22.0f * s;
    awlui::SectionCaption(L("planner.begin"), nullptr, T::TextMuted, room);
    awlui::Gap(6.0f * s);
    int i = 0;
    for (const char* key : {"planner.begin_1", "planner.begin_2", "planner.begin_3", "planner.begin_4", "planner.begin_5"}) {
        const ImVec2 at = awlui::Cursor();
        awlui::TextAt(at, TextRole::Body, std::to_string(++i).c_str(), 0.0f, T::Accent);
        awlui::MoveTo(ImVec2(at.x + number, at.y));
        const float tall = awlui::Paragraph(TextRole::Body, L(key), room - number, line);
        awlui::MoveTo(at);
        awlui::Reserve(ImVec2(room, tall + 4.0f * s));
    }
    awlui::Gap(12.0f * s);
}

void PlanView::askRaid(RaidMenu::Players people) {
    duties_.clear();
    constexpr size_t kMost = 6;
    for (size_t p = 0; p < plan_->players.size(); ++p) {
        std::string& says = duties_.emplace_back();
        size_t lines = 0;
        for (const fight_plan::Duty& duty : fight_plan::dutiesOf(*plan_, *sheet_, p)) {
            if (duty.jobs.empty()) continue;             // what everybody does tells nobody apart
            const std::vector<std::string> words = fight_plan::wordsFor(*plan_, *sheet_, duty, p);
            if (words.empty()) continue;
            if (++lines > kMost) {
                says += "\n\xE2\x80\xA6";
                break;
            }
            std::string when = clockOf(std::round(duty.at));
            if (const size_t dot = when.find('.'); dot != std::string::npos) when.resize(dot);
            says += (says.empty() ? "" : "\n") + when + "  " + words.front();
        }
    }
    raid_.ask(std::move(people));
}

void PlanView::drawRaid(ImVec2 min, ImVec2 max) {
    const auto chosen = raid_.draw(shown_->plan.players, duties_, min, max);      // with the names they have
    if (!chosen) return;
    change(Did::Rename, [&](fight_plan::FightPlan& plan) {
        for (const fight_plan::Player& one : *chosen) {
            const auto player = std::ranges::find(plan.players, one.id, &fight_plan::Player::id);
            if (player != plan.players.end()) *player = one;
        }
    });
    // Names nobody can see would look as if nothing had happened
    showNamesAs(NamesShown::Real);
}

void PlanView::drawPlanName(ImVec2 buttonMin, ImVec2 buttonMax) {
    if (!awlui::MenuOpen("##plan_name")) return;
    const float s = awlui::Scale(), width = 360.0f * s, padding = 12.0f * s;
    if (!awlui::BeginPanelPopup("##plan_name", buttonMin, buttonMax, width, padding, awlui::DisplaySize().y * 0.5f, awlui::MenuAlign::Left)) return;
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    const float room = width - 2 * padding;
    awlui::Paragraph(TextRole::Subheading, L("planner.rename_plan"), room, awlui::LineHeight(TextRole::Subheading) + 4.0f * s);
    awlui::Gap(8.0f * s);
    if (awlui::JustOpened()) awlui::FocusNext();
    const char* save = L("planner.set_name");
    const float button = awlui::ButtonWidth(save, awlui::ButtonSize::Md, false, false, awlui::ButtonVariant::Primary);
    bool done = awlui::InlineField("##planname", planName_, sizeof(planName_), plan_->encounterName.c_str(), room - button - 8.0f * s);
    awlui::SameLineGap(8.0f * s);
    done = awlui::Button(save, awlui::ButtonVariant::Primary) || done;
    if (done) {
        const std::string name = planName_;
        if (name != plan_->name) change(Did::Rename, [&](fight_plan::FightPlan& plan) { plan.name = name; });
        awlui::CloseMenu();
    }
    awlui::PopSpacing();
    awlui::EndPanelPopup();
}

float PlanView::drawProblem(float top) {
    if (problem_.empty() && note_.empty()) return 0;
    const bool file = !problem_.empty();
    const float s = awlui::Scale(), height = 36.0f * s;
    const awlui::BandFrame strip = awlui::BeginBand("##PlanProblem", top, height);
    const ImVec2 min(0.0f, top), max(awlui::DisplaySize().x, top + height);
    awlui::BarStrip(min, max, &T::Warn);
    const std::string status = file ? LF("plan.still_last", problem_.c_str()) : note_;
    awlui::StripContent content;
    content.caption = L(file ? "plan.not_updated" : "planner.title");
    content.captionIcon = awlui::icons::Warning;
    content.captionIconColour = T::Warn;
    content.contentX = strip.min.x + (std::max)(140.0f * s, awlui::TextWidth(TextRole::Caption, content.caption) + 44.0f * s);
    content.status = status.c_str();
    content.statusColour = T::TextPrimary;
    content.closeTooltip = L("btn.close");
    const awlui::StripResult answer = awlui::StripLine("##plan_problem_strip", min, max, strip.margin, content);
    awlui::EndBand();
    if (answer.closed) (file ? problem_ : note_).clear();
    return height;
}

void PlanView::hopPart(PlaybackController& playback, int way) const {
    std::vector<double> stops;
    for (const Part& part : sheet_->partsOf(*only())) stops.push_back(part.at);
    if (const auto stop = fight_plan::hopTo(stops, nowOf(playback), way)) goTo(playback, *stop);
}

void PlanView::drawPart(const Inputs& in, float top) {
    const double t = t_;
    const float s = awlui::Scale();
    const size_t player = *only();
    const std::vector<Part> parts = sheet_->partsOf(player);
    const auto now = std::ranges::find_if(parts, [&](const Part& p) { return t >= p.from - 0.05 && t < p.until; });
    const auto next = std::ranges::find_if(parts, [&](const Part& p) { return p.at > t; });
    const std::string& name = plan_->players[player].name;
    std::string says = L("planner.part_none");
    if (const auto part = now != parts.end() ? now : next; part != parts.end()) {
        says = LF(part == now ? "planner.part_now_fmt" : "planner.part_next_fmt", clockOf(part->at).c_str());
        if (part->what != name) says += ", " + part->what;
    }
    const float height = 44.0f * s, button = T::ControlHeight * s;
    const float nameW = awlui::TextWidth(TextRole::Subheading, name.c_str());
    // Left of the panel when both are there
    const float most = awlui::DisplaySize().x - (whoOpen_ ? 460.0f : 64.0f) * s;
    const float saysW = (std::min)(awlui::TextWidth(TextRole::Body, says.c_str()) + 1.0f, (std::max)(60.0f * s, most - nameW - 3 * button - 52.0f * s));
    const ImVec2 min(32.0f * s, top + 14.0f * s);
    const ImVec2 max(min.x + 14.0f * s + nameW + 10.0f * s + saysW + 12.0f * s + 3 * button + 16.0f * s, min.y + height);
    awlui::BeginSceneBox("##PlanPart", min, max);
    const float midY = (min.y + max.y) * 0.5f;
    float x = min.x + 14.0f * s;
    awlui::TextAt(ImVec2(x, midY - awlui::LineHeight(TextRole::Subheading) * 0.5f), TextRole::Subheading, name.c_str());
    x += nameW + 10.0f * s;
    awlui::TextAt(ImVec2(x, midY - awlui::LineHeight(TextRole::Body) * 0.5f), TextRole::Body, says.c_str(), saysW, T::TextSecondary);
    x += saysW + 12.0f * s;
    const auto place = [&] {
        awlui::MoveTo(ImVec2(x, midY - button * 0.5f));
        x += button + 4.0f * s;
    };
    place();
    if (awlui::IconButton("##before", awlui::icons::ChevronLeft, L("planner.part_prev_tip"), false)) hopPart(in.playback, -1);
    place();
    if (awlui::IconButton("##after", awlui::icons::ChevronRight, L("planner.part_next_tip"), false)) hopPart(in.playback, 1);
    place();
    const bool close = awlui::IconButton("##close", awlui::icons::Close, L("planner.part_close_tip"), false);
    awlui::EndSceneBox();
    if (close) showOnly(in.camera, std::nullopt);
}

float PlanView::yardOnScreen(Camera3D& camera) const {
    float x = 0, y = 0, z = 0;
    camera.getTarget(x, y, z);
    return (std::max)(0.5f, see(camera, {plan_->middleY - y, x - plan_->middleX}).perYard);
}

// The floor stays under the mouse. While one player's part is shown, the map stays with them
void PlanView::dragMap(Camera3D& camera) const {
    if (!only_.empty()) return;
    const ImVec2 moved = awlui::MouseMoved();
    const float scale = yardOnScreen(camera);
    camera.moveRelative(-moved.x / scale, -moved.y / scale);
}

void PlanView::moveCamera(const Inputs& in) {
    using awlui::MouseButton;
    Camera3D& camera = in.camera;
    const ImVec2 display = awlui::DisplaySize(), mouse = awlui::MousePos(), moved = awlui::MouseMoved();
    const bool onMap = !awlui::MouseOnUi();
    if (press_.on == Press::On::Nothing && onMap) {
        const bool pans = awlui::MouseClicked(MouseButton::Middle), turns = awlui::MouseClicked(MouseButton::Right);
        if (pans || turns) {
            press_ = {};
            press_.on = pans ? Press::On::Pan : Press::On::Turn;
            press_.from = mouse;
        }
    }
    if (press_.on == Press::On::Pan || press_.on == Press::On::Turn) {
        const bool pans = press_.on == Press::On::Pan;
        press_.moved = press_.moved || std::hypot(mouse.x - press_.from.x, mouse.y - press_.from.y) > 4.0f * awlui::Scale();
        if (!awlui::MouseDown(pans ? MouseButton::Middle : MouseButton::Right)) {
            if (!pans && !press_.moved && onMap && !show_) {
                const Mark* under = markAt(mouse);
                menuOn_ = under ? under->id : std::string();
                menuSpot_ = floorUnder(camera, mouse).value_or(Spot{});
                awlui::OpenContextMenu("##plan_map", mouse);
            }
            press_ = {};
        } else if (pans) {
            dragMap(camera);
        } else if (!pans && press_.moved) {
            camera.rotate(-moved.x * kTurnPerPixel, -moved.y * kTurnPerPixel);
        }
    }
    if (const float wheel = awlui::MouseWheel(); wheel != 0.0f && onMap) {
        const float before = yardOnScreen(camera);
        camera.zoom(camera.getDistance() * (std::pow(0.88f, wheel) - 1.0f));
        const float after = yardOnScreen(camera);
        // What is under the mouse stays there, unless the mouse is out of the window
        if (only_.empty() && awlui::MouseIn(ImVec2(0.0f, 0.0f), display)) {
            const float keep = 1.0f / before - 1.0f / after;
            camera.moveRelative((mouse.x - display.x * 0.5f) * keep, (mouse.y - display.y * 0.5f) * keep);
        }
    }
    if (only_.empty() && awlui::KeysFree() && !awlui::CtrlHeld()) {
        const float step = kKeysPerSecond * display.y / yardOnScreen(camera) * (std::min)(awlui::FrameSeconds(), 0.1f);
        const auto held = [](ImGuiKey key) { return awlui::SceneKeyHeld(key) ? 1.0f : 0.0f; };
        const float aside = held(ImGuiKey_D) - held(ImGuiKey_A), back = held(ImGuiKey_S) - held(ImGuiKey_W);
        if (aside != 0 || back != 0) camera.moveRelative(aside * step, back * step);
    }
}

void PlanView::playOrPause(PlaybackController& playback) {
    if (!playback.isPlaying() && playback.getCurrentTime() >= playback.getMaxTime()) playback.setCurrentTime(playback.getMinTime());
    playback.togglePlayPause();
}

void PlanView::playKeys(PlaybackController& playback) {
    if (awlui::SceneKeyPressed(ImGuiKey_Space, false) && !awlui::FocusRingShown()) playOrPause(playback);
    for (const auto& [key, way] : {std::pair(ImGuiKey_Q, -1), std::pair(ImGuiKey_E, 1)}) {
        if (awlui::ShiftHeld() || !awlui::SceneKeyPressed(key)) continue;
        playback.setCurrentTime(std::clamp(playback.getCurrentTime() + way * 5000, playback.getMinTime(), playback.getMaxTime()));
    }
    const float speeds[] = {0.25f, 0.5f, 1.0f, 2.0f, 4.0f};
    for (int i = 0; i < 5; ++i) {
        if (awlui::SceneKeyPressed(static_cast<ImGuiKey>(ImGuiKey_1 + i), false)) playback.setSpeed(speeds[i]);
    }
    if (awlui::SceneKeyPressed(ImGuiKey_T, false)) camera_.orthographicMode = !camera_.orthographicMode;
}

void PlanView::takeKeys(const Inputs& in) {
    if (!awlui::KeysFree() || press_.on != Press::On::Nothing || timeline_.dragging()) return;
    PlaybackController& playback = in.playback;
    if (awlui::CtrlHeld()) {
        const auto pressed = [](ImGuiKey key) { return awlui::SceneKeyPressed(key, false); };
        if (awlui::SceneKeyPressed(ImGuiKey_Z)) takeBack(awlui::ShiftHeld());
        else if (awlui::SceneKeyPressed(ImGuiKey_Y)) takeBack(true);
        else if (pressed(ImGuiKey_A)) pick(Picked::people({"everyone"}));
        else if (pressed(ImGuiKey_C) && picked_) {
            copyPicked();
        } else if (pressed(ImGuiKey_V)) {
            pasteThere();
        }
        return;
    }
    playKeys(playback);
    for (const auto& [key, way] : {std::pair(ImGuiKey_Q, -1), std::pair(ImGuiKey_E, 1)}) {
        if (!awlui::ShiftHeld() || !awlui::SceneKeyPressed(key)) continue;
        if (only()) {
            hopPart(playback, way);
        } else if (const auto stop = fight_plan::hopTo(sheet_->stops(), nowOf(playback), way)) {
            goTo(playback, *stop);
        }
    }
    if (awlui::SceneKeyPressed(ImGuiKey_C, false)) addCast_ = true;
    if (awlui::SceneKeyPressed(ImGuiKey_J, false)) whoOpen_ = !whoOpen_;
    if (awlui::SceneKeyPressed(ImGuiKey_Delete, false) || awlui::SceneKeyPressed(ImGuiKey_Backspace, false)) removePicked();
    if (awlui::KeyPressed(ImGuiKey_Escape)) {
        // One step back at a time
        if (aim_ != Aim::None) stopAiming();
        else if (repeat_) repeat_.reset();
        else if (!only_.empty()) showOnly(in.camera, std::nullopt);
        else if (picked_) pick({});
        else whoOpen_ = false;
    }
}

}  // namespace planner
