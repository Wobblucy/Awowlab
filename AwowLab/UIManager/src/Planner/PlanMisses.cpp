// A pull held against the plan on the planner's page: one miss after the other, and on the map where they were instead
#include "Planner/PlanView.h"
#include "AwlUI/Format.h"
#include "AwlUI/Icons.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Theme.h"
#include "Core/LocalizationManager.h"
#include "Core/Plan/PlanEdit.h"
#include "Parser/SpecializationColors.h"
#include "Planner/PlanMarks.h"

#include <algorithm>
#include <cmath>
#include <ranges>
#include <utility>

namespace planner {

namespace T = awlui::theme;
using awlui::TextRole;
using fight_plan::Verdict;

void PlanView::holdAgainst(fight_plan::PullSketch pull, std::optional<size_t> miss) {
    pull_ = std::move(pull);
    checked_.reset();
    miss_.reset();
    checkPull();
    if (miss && *miss < misses_.size()) tell(*miss);
}

void PlanView::tell(size_t miss) {
    miss_ = miss;
    habit_.reset();
    const Verdict& one = check_.verdicts[misses_[miss]];
    goToSoon(plannedAt(one));
    desk_->picked = Picked::people({shown_->plan.jobs[one.job].id});
}

// Again for each version of the plan: what is changed in it counts for the pull that is held against it
void PlanView::checkPull() {
    if (!pull_ || checked_ == shown_) return;
    checked_ = shown_;
    // By the names people really have, whatever the page shows
    check_ = fight_plan::checkPull(shown_->plan, *shown_->sheet, *pull_);
    misses_.clear();
    for (size_t i = 0; i < check_.verdicts.size(); ++i) {
        if (check_.verdicts[i].missed()) misses_.push_back(i);
    }
    if (miss_ && *miss_ >= misses_.size()) miss_.reset();
}

// When the plan has it, whose fight goes by its own clock
double PlanView::plannedAt(const Verdict& verdict) const {
    const fight_plan::Cast* cast = fight_plan::castCalled(shown_->plan, shown_->plan.jobs[verdict.job].cast);
    return fight_plan::secondsOf(shown_->plan, cast->at) + verdict.at - pull_->casts[verdict.cast].at;
}

std::string PlanView::nameOf(const std::string& person, uint16_t spec) const {
    const auto player = std::ranges::find_if(shown_->plan.players, [&](const fight_plan::Player& one) { return fight_plan::isCalled(person, one.name); });
    if (player != shown_->plan.players.end()) return plan_->players[static_cast<size_t>(player - shown_->plan.players.begin())].name;
    // The book of names only knows who is in a plan
    return shows() == NamesShown::Real && !person.empty() ? person : std::string(parser::getClassName(spec));
}

// The one that is picked, or all there are
std::string PlanView::gameText() const {
    std::vector<fight_plan::GameMiss> list;
    if (night_) {
        for (size_t i = 0; i < nightCheck_.habits.size(); ++i) {
            const fight_plan::Habit& habit = nightCheck_.habits[i];
            if (habit_ && *habit_ != i) continue;
            fight_plan::GameMiss& miss = list.emplace_back(habit.person, habit.spec);
            miss.missedIn = habit.missedIn;
            miss.judgedIn = habit.judgedIn;
            // The latest is what they remember
            for (const fight_plan::Habit::Miss& one : std::views::reverse(habit.misses)) {
                if (one.verdict.job == habit.job) miss.times.push_back({one.verdict, night_->size() - one.pull});
            }
        }
    } else {
        for (size_t i = 0; i < misses_.size(); ++i) {
            if (miss_ && *miss_ != i) continue;
            const Verdict& one = check_.verdicts[misses_[i]];
            const fight_plan::PullSketch::Person& person = pull_->people[one.person];
            list.push_back({person.name, person.spec, {{one}}});
        }
    }
    return fight_plan::missesForGame(shown_->plan, *shown_->sheet, list, gameLook);
}

std::string PlanView::forGameSays() const {
    switch (gameCopy_) {
        case GameCopy::Done: return L("planner.game_copied");
        case GameCopy::TooLong: return L("planner.game_too_long");
        case GameCopy::NoSpot: return L("planner.game_no_spot");
        default: return L("planner.game_miss_hint");
    }
}

float PlanView::drawMisses(const Inputs& in, float top) {
    if (!pull_) return 0;
    checkPull();
    const float s = awlui::Scale(), height = 40.0f * s, control = T::ControlHeight * s;
    const awlui::BandFrame strip = awlui::BeginBand("##PlanMisses", top, height);
    const ImVec2 min(0.0f, top), max(awlui::DisplaySize().x, top + height);
    awlui::BarStrip(min, max, misses_.empty() ? &T::Success : &T::Danger);
    const float y = top + (height - control) * 0.5f;
    float x = strip.min.x;
    const auto text = [&](const std::string& says, ImVec4 colour) {
        awlui::TextAt(ImVec2(x, top + (height - awlui::LineHeight(TextRole::Body)) * 0.5f), TextRole::Body, says.c_str(), 0.0f, colour);
        x += awlui::TextWidth(TextRole::Body, says.c_str()) + 10.0f * s;
    };
    std::optional<int> hop;
    if (misses_.empty()) {
        const bool told = std::ranges::any_of(check_.verdicts, [](const Verdict& one) { return one.is == Verdict::Is::There; });
        text(L(told ? "planner.no_misses" : "planner.nothing_to_check"), T::TextPrimary);
    } else {
        const int count = static_cast<int>(misses_.size());
        awlui::MoveTo(ImVec2(x, y));
        if (awlui::IconButton("##miss_before", awlui::icons::ChevronLeft, L("planner.miss_before"), false)) hop = miss_ ? (static_cast<int>(*miss_) + count - 1) % count : count - 1;
        x += control + 4.0f * s;
        text(miss_ ? LF("planner.miss_fmt", static_cast<int>(*miss_) + 1, count) : LF("planner.misses_fmt", count), T::TextSecondary);
        awlui::MoveTo(ImVec2(x, y));
        if (awlui::IconButton("##miss_next", awlui::icons::ChevronRight, L("planner.miss_next"), false)) hop = miss_ ? (static_cast<int>(*miss_) + 1) % count : 0;
        x += control + 12.0f * s;
        if (miss_) {
            const Verdict& one = check_.verdicts[misses_[*miss_]];
            const fight_plan::PullSketch::Person& person = pull_->people[one.person];
            const std::string who = nameOf(person.name, person.spec), what = sheet_->titleOf({plan_->jobs[one.job].id});
            text(one.is == Verdict::Is::Late ? LF("planner.was_late_fmt", who.c_str(), one.late, what.c_str())
                                             : LF("planner.was_away_fmt", who.c_str(), static_cast<int>(std::lround(one.away)), what.c_str()), T::TextPrimary);
            text(LF("planner.in_pull_at_fmt", clockOf(one.at).c_str()), T::TextMuted);
        }
    }
    if (const auto unknown = std::ranges::count(check_.verdicts, Verdict::Is::Unknown, &Verdict::is); unknown > 0) text(LF("planner.cant_tell_fmt", static_cast<int>(unknown)), T::TextMuted);
    if (!check_.skipped.empty()) text(LF("planner.skipped_fmt", static_cast<int>(check_.skipped.size())), T::Warn);
    // Whoever has a job of their own is only found by name
    const auto known = std::ranges::count_if(shown_->plan.players, [&](const fight_plan::Player& one) {
        return std::ranges::any_of(pull_->people, [&](const fight_plan::PullSketch::Person& person) { return fight_plan::isCalled(person.name, one.name); });
    });
    bool raid = false;
    if (static_cast<size_t>(known) * 2 < shown_->plan.players.size()) {
        const char* use = L("planner.use_pulls_raid");
        text(L("planner.other_raid"), T::Warn);
        awlui::MoveTo(ImVec2(x, y));
        raid = awlui::Button(use, awlui::ButtonVariant::Primary);
        awlui::ItemTooltip(L("planner.use_pulls_raid_tip"));
        x += awlui::ButtonWidth(use, awlui::ButtonSize::Md, false, false, awlui::ButtonVariant::Primary) + 10.0f * s;
    }
    awlui::MoveTo(ImVec2(strip.max.x - control, y));
    const bool closed = awlui::IconButton("##miss_close", awlui::icons::Close, L("btn.close"), false);
    const char* watch = L("planner.watch_pull");
    awlui::MoveTo(ImVec2(strip.max.x - control - 8.0f * s - awlui::ButtonWidth(watch, awlui::ButtonSize::Md, false, false, awlui::ButtonVariant::Secondary), y));
    if (awlui::Button(watch, awlui::ButtonVariant::Secondary)) pullFrom_ = miss_ ? check_.verdicts[misses_[*miss_]].at : t_;
    awlui::ItemTooltip(L("planner.watch_pull_tip"));
    if (nightPulls_ > 1 && !night_) {
        const std::string all = LF("planner.all_pulls_fmt", static_cast<int>(nightPulls_));
        awlui::MoveTo(ImVec2(awlui::LastItemMin().x - 8.0f * s - awlui::ButtonWidth(all.c_str(), awlui::ButtonSize::Md, false, false, awlui::ButtonVariant::Secondary), y));
        if (awlui::Button(all.c_str(), awlui::ButtonVariant::Secondary)) wantsNight_ = true;
        awlui::ItemTooltip(L("planner.all_pulls_tip"));
    }
    awlui::EndBand();
    if (raid) {
        RaidMenu::Players people;
        for (const fight_plan::PullSketch::Person& one : pull_->people) people.push_back({{}, one.name, one.spec});
        askRaid(std::move(people));
    }
    if (hop) {
        in.playback.pause();
        tell(static_cast<size_t>(*hop));
    }
    if (closed) {
        pull_.reset();
        miss_.reset();
        night_.reset();
    }
    return height;
}

std::vector<PlanView::Found> PlanView::found() const {
    std::vector<Found> list;
    // What it is, without the number of one cast
    const auto what = [&](size_t job) { return sheet_->kindTitle(job) + " \xC2\xB7 " + fight_plan::castCalled(*plan_, plan_->jobs[job].cast)->name; };
    if (night_) {
        for (const fight_plan::Habit& one : nightCheck_.habits) {
            list.push_back({one.spec, nameOf(one.person, one.spec), LF("planner.night_count_fmt", static_cast<int>(one.missedIn), static_cast<int>(one.judgedIn)), what(one.job)});
        }
        return list;
    }
    for (const size_t miss : misses_) {
        const Verdict& one = check_.verdicts[miss];
        const fight_plan::PullSketch::Person& person = pull_->people[one.person];
        list.push_back({person.spec, nameOf(person.name, person.spec), one.is == Verdict::Is::Late ? LF("planner.miss_late_fmt", one.late) : LF("planner.miss_away_fmt", static_cast<int>(std::lround(one.away))),
                        awlui::format::formatDuration(static_cast<int32_t>(one.at * 1000)) + " \xC2\xB7 " + what(one.job)});
    }
    return list;
}

void PlanView::pickFound(const Inputs& in, size_t index) {
    in.playback.pause();
    if (!night_) {
        if (miss_ == index) miss_.reset();
        else tell(index);
        return;
    }
    habit_ = habit_ == index ? std::nullopt : std::optional(index);
    miss_.reset();
    if (!habit_) return;
    const fight_plan::Habit& one = nightCheck_.habits[index];
    const fight_plan::Job& job = plan_->jobs[one.job];
    const auto miss = std::ranges::find_if(one.misses, [&](const fight_plan::Habit::Miss& m) { return m.verdict.job == one.job; });
    goToSoon(fight_plan::secondsOf(shown_->plan, fight_plan::castCalled(shown_->plan, job.cast)->at) + miss->verdict.at - (*night_)[miss->pull].casts[miss->verdict.cast].at);
    desk_->picked = Picked::people({job.id});
}

float PlanView::forGameHeight(float room) {
    const float s = awlui::Scale();
    return (12.0f + T::ControlHeight + 8.0f + 6.0f + T::ControlHeight + 12.0f) * s + awlui::WrappedHeight(TextRole::Secondary, forGameSays().c_str(), room, awlui::LineHeight(TextRole::Secondary) + 3.0f * s);
}

void PlanView::drawForGame(float room) {
    const float s = awlui::Scale();
    const ImVec2 at = awlui::Cursor();
    const auto now = night_ ? habit_ : miss_;
    const size_t count = night_ ? nightCheck_.habits.size() : misses_.size();
    const std::string says = now || count == 1 ? std::string(L("planner.game_copy_one")) : LF("planner.game_copy_all_fmt", static_cast<int>(count));
    if (awlui::Button(says.c_str(), awlui::ButtonVariant::Primary, awlui::ButtonSize::Md, ImVec2(room, 0))) {
        // With the plan in front of it: where they should have been is of this version, which the game may not have yet
        const auto plan = fight_plan::planForGame(shown_->plan, *shown_->sheet, gameLook);
        const std::string game = plan ? gameText() : std::string();
        if (!game.empty()) awlui::SetClipboard((*plan + "+" + game).c_str());
        gameCopy_ = !plan ? GameCopy::TooLong : game.empty() ? GameCopy::NoSpot : GameCopy::Done;
        copiedOne_ = now;
    }
    awlui::MoveTo(ImVec2(at.x, at.y + (T::ControlHeight + 8.0f) * s));
    awlui::Paragraph(TextRole::Secondary, forGameSays().c_str(), room, awlui::LineHeight(TextRole::Secondary) + 3.0f * s,
                     gameCopy_ == GameCopy::No ? T::TextMuted : gameCopy_ == GameCopy::Done ? T::Success : T::Danger);
    awlui::MoveTo(ImVec2(at.x, awlui::Cursor().y));
    awlui::Gap(6.0f * s);
    addonButton();
}

float PlanView::drawFound(const Inputs& in, float top) {
    if (!pull_) return 0;
    if (night_ && nightChecked_ != shown_) {
        nightChecked_ = shown_;
        nightCheck_ = fight_plan::checkNight(shown_->plan, *shown_->sheet, *night_);
        if (habit_ && *habit_ >= nightCheck_.habits.size()) habit_.reset();
    }
    if (!night_ && misses_.empty()) return 0;
    if (copiedOne_ != (night_ ? habit_ : miss_)) gameCopy_ = GameCopy::No;       // that was another one
    const std::vector<Found> list = found();
    const float s = awlui::Scale(), margin = 18.0f * s, row = 54.0f * s;
    const ImVec2 display = awlui::DisplaySize();
    const float width = (std::min)(372.0f * s, display.x * 0.4f), room = width - 2 * margin;
    std::string says = night_ ? LF("planner.night_fmt", static_cast<int>(night_->size())) : std::string(L("planner.found_hint"));
    if (night_ && nightCheck_.elsewhere > 0) says += "\n" + (nightCheck_.elsewhere == 1 ? std::string(L("planner.night_elsewhere_one")) : LF("planner.night_elsewhere_fmt", static_cast<int>(nightCheck_.elsewhere)));
    const float line = awlui::LineHeight(TextRole::Secondary) + 3.0f * s, head = 58.0f * s + awlui::WrappedHeight(TextRole::Secondary, says.c_str(), room, line);
    const float foot = list.empty() ? 0.0f : forGameHeight(room);
    const float most = display.y - timeline_.height() - top - 90.0f * s;      // over the line for whoever is picked
    const ImVec2 min(0.0f, top), max(width, top + (std::max)(head + row + foot, (std::min)(most, head + foundHeight_ + foot)));
    awlui::BeginSceneBox("##PlanFound", min, max, 0.0f);
    awlui::TextAt(ImVec2(min.x + margin, min.y + 14.0f * s), TextRole::Subheading, L(night_ ? "planner.night_title" : "planner.found_title"));
    awlui::MoveTo(ImVec2(min.x + margin, min.y + 42.0f * s));
    awlui::Paragraph(TextRole::Secondary, says.c_str(), room, line, T::TextSecondary);
    bool closed = false;
    if (night_) {
        awlui::MoveTo(ImVec2(max.x - 40.0f * s, min.y + 10.0f * s));
        closed = awlui::IconButton("##night_close", awlui::icons::Close, L("btn.close"), false);
    }
    awlui::LineH(ImVec2(min.x, min.y + head - 8.0f * s), width);
    awlui::MoveTo(ImVec2(min.x, min.y + head));
    awlui::BeginArea("##found", ImVec2(width, max.y - min.y - head - foot), ImVec2(margin, 0.0f), true);
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    const float from = awlui::Cursor().y;
    if (list.empty()) awlui::Paragraph(TextRole::Body, L("planner.night_clean"), room, awlui::LineHeight(TextRole::Body) + 4.0f * s, T::TextSecondary);
    const auto now = night_ ? habit_ : miss_;
    std::optional<size_t> clicked;
    for (size_t i = 0; i < list.size(); ++i) {
        const Found& one = list[i];
        const ImVec2 at = awlui::Cursor(), end(at.x + room, at.y + row);
        awlui::PushId(static_cast<int>(i));
        if (awlui::HitArea("##one", ImVec2(room, row))) clicked = i;
        const bool over = awlui::LastItemHovered();
        awlui::PopId();
        if (now == i || over) awlui::FillRect(ImVec2(at.x - 8.0f * s, at.y), ImVec2(end.x + 8.0f * s, end.y), now == i ? T::Surface3 : T::Surface2, T::RadiusControl * s);
        drawPlayer(awlui::DrawList(), ImVec2(at.x + 11.0f * s, at.y + row * 0.5f), 10.0f * s, one.spec);
        const float countW = awlui::TextWidth(TextRole::Body, one.count.c_str()), left = at.x + 32.0f * s;
        awlui::TextAt(ImVec2(end.x - countW, at.y + 8.0f * s), TextRole::Body, one.count.c_str(), 0.0f, T::Danger);
        awlui::TextAt(ImVec2(left, at.y + 8.0f * s), TextRole::Body, one.who.c_str(), end.x - countW - 10.0f * s - left, T::TextPrimary);
        awlui::TextAt(ImVec2(left, at.y + 29.0f * s), TextRole::Secondary, one.what.c_str(), end.x - left, T::TextSecondary);
    }
    awlui::Reserve(ImVec2(room, 10.0f * s));
    foundHeight_ = awlui::Cursor().y - from;
    awlui::PopSpacing();
    awlui::EndArea();
    if (!list.empty()) {
        awlui::LineH(ImVec2(min.x, max.y - foot), width);
        awlui::MoveTo(ImVec2(min.x + margin, max.y - foot + 12.0f * s));
        awlui::PushSpacing(ImVec2(0.0f, 0.0f));
        drawForGame(room);
        awlui::PopSpacing();
    }
    awlui::EndSceneBox();
    if (clicked) pickFound(in, *clicked);
    if (closed) {
        night_.reset();
        habit_.reset();
    }
    return width;
}

void PlanView::drawMiss(const Inputs& in, ImDrawList* draw, const Verdict& one, uint16_t spec, const std::string& name, float alpha) {
    const float s = awlui::Scale();
    const Seen was = see(in.camera, *one.was), planned = see(in.camera, one.planned);
    if (!was.visible) return;
    ImVec4 colour = T::Danger;
    colour.w = alpha;
    if (planned.visible) {
        drawDashedLine(draw, was.at, planned.at, colour, 2.0f * s);
        drawDashedRing(draw, planned.at, 14.0f * s, colour, 2.0f * s);
    }
    drawPlayer(draw, was.at, 11.0f * s, spec, alpha);
    draw->AddCircle(was.at, 14.0f * s, faded(T::Danger, alpha), 0, 2.5f * s);
    if (!name.empty()) drawMapText(draw, ImVec2(was.at.x, was.at.y + 24.0f * s), name.c_str(), T::TextPrimary);
}

// Where they were in the pull, around the moment they had to be somewhere
void PlanView::drawWhereTheyWere(const Inputs& in, ImDrawList* draw) {
    constexpr double kMissShows = 1.5;      // seconds
    if (!pull_ || checked_ != shown_) return;
    if (night_ && habit_ && nightChecked_ == shown_) {
        // One person's, each time they missed this one
        const fight_plan::Habit& habit = nightCheck_.habits[*habit_];
        const double begins = fight_plan::secondsOf(shown_->plan, fight_plan::castCalled(shown_->plan, shown_->plan.jobs[habit.job].cast)->at);
        std::vector<ImVec2> named;
        for (const fight_plan::Habit::Miss& miss : habit.misses) {
            const Verdict& one = miss.verdict;
            if (one.job != habit.job || !one.was || std::abs(begins + one.at - (*night_)[miss.pull].casts[one.cast].at - t_) > kMissShows + 1) continue;
            // Which pull, where there is room to say so
            const ImVec2 at = see(in.camera, *one.was).at;
            const bool room = std::ranges::none_of(named, [&](ImVec2 other) { return std::abs(other.x - at.x) < 52.0f * awlui::Scale() && std::abs(other.y - at.y) < 34.0f * awlui::Scale(); });
            if (room) named.push_back(at);
            drawMiss(in, draw, one, habit.spec, room ? LF("planner.night_pull_fmt", static_cast<int>(miss.pull) + 1) : std::string(), 1.0f);
        }
        return;
    }
    for (size_t i = 0; i < misses_.size(); ++i) {
        const Verdict& one = check_.verdicts[misses_[i]];
        if (!one.was || std::abs(plannedAt(one) - t_) > kMissShows) continue;
        const bool now = miss_ == i;
        const fight_plan::PullSketch::Person& person = pull_->people[one.person];
        drawMiss(in, draw, one, person.spec, now ? nameOf(person.name, person.spec) : std::string(), now || !miss_ ? 1.0f : 0.45f);
    }
}

}  // namespace planner
