// The steps of an open plan: when the boss does this, they do that. Each is a cast, or people who only move, and is
// planned by itself: who it needs, then a click on the map for where each of them goes
#include "Planner/PlanView.h"
#include "Core/Plan/PlanAreas.h"
#include "Core/Plan/PlanCharacters.h"
#include "AwlUI/Components.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Widgets.h"
#include "Core/LocalizationManager.h"
#include "Planner/PlanMarks.h"
#include "Playback/PlaybackController.h"
#include "UI/SpellIconLoader.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

using awlui::TextRole;
using fight_plan::Does;
using fight_plan::SheetCast;
using fight_plan::SheetJob;
using fight_plan::Step;

namespace planner {

namespace {

namespace T = awlui::theme;

constexpr float kStepRow = 46.0f;
constexpr float kJobLine = 32.0f;
constexpr float kSpotChip = 28.0f;
constexpr float kTimeRoom = 46.0f;
constexpr float kStepIcon = 26.0f;
constexpr float kStepPad = 10.0f;

// A cast has several of these at once, and the game or the planner says who they are
bool comeInNumbers(Does does) { return fight_plan::atPeople(does); }

void drawCheck(ImDrawList* draw, ImVec2 centre, float s) { awlui::icons::Check(draw, ImVec2(centre.x - 7.0f * s, centre.y - 7.0f * s), 14.0f * s, awlui::ToU32(T::Success)); }

}  // namespace

std::string poolTitle(const fight_plan::PlanSheet& sheet, const std::vector<std::string>& pool) {
    if (fight_plan::sameNames(pool, {"healers", "melee", "ranged"})) return L("planner.not_tanks");
    if (fight_plan::sameNames(pool, {"healers", "ranged"})) return L("planner.healers_ranged");
    if (pool == std::vector<std::string>{"everyone"}) return L("planner.everybody");
    return pool.empty() ? std::string() : sheet.titleOf(pool);
}

void PlanView::poolRows(const Names* now, const std::function<void(const Names&)>& chosen) {
    std::vector<Names> pools{{"healers", "melee", "ranged"}, {"everyone"}, {"melee"}, {"ranged"}, {"healers", "ranged"}, {"healers"}, {"tanks"}};
    for (const std::string& name : fight_plan::groupsOf(*plan_)) pools.push_back({name});
    for (const Names& pool : pools) {
        const std::string title = poolTitle(*sheet_, pool);
        awlui::PushId(title.c_str());
        if (awlui::MenuRadio(title.c_str(), now && fight_plan::sameNames(*now, pool))) chosen(pool);
        awlui::PopId();
    }
}

void PlanView::bringRows(const std::string& cast) {
    for (const Does does : {Does::Debuff, Does::Bait, Does::Soak, Does::Linked, Does::Boss, Does::Add, Does::Everyone, Does::Knock, Does::Kick}) {
        const auto count = std::ranges::count_if(plan_->jobs, [&](const fight_plan::Job& job) { return job.cast == cast && job.does == does; });
        const bool once = fight_plan::isOnce(does);
        const std::string figure = count > 0 && !once ? std::to_string(count) : std::string();
        if (awlui::MenuItem({.label = kindLabel(does), .figure = figure.empty() ? nullptr : figure.c_str(), .tooltip = kindTip(does), .enabled = !once || count == 0,
                             .checked = once && count > 0, .keepOpen = true})) {
            // Fewer than four lines have nothing to cross
            const int many = does == Does::Linked && count == 0 ? 4 : 1;
            change(Did::Jobs, [&](fight_plan::FightPlan& plan) {
                for (int i = 0; i < many; ++i) fight_plan::addSlot(plan, cast, does);
            });
        }
    }
}

void PlanView::moverRows(const fight_plan::Moment& at) {
    const auto row = [&](const std::string& title, Names who) {
        awlui::PushId(who.front().c_str());
        if (awlui::MenuItem(title.c_str())) startPlacing(std::move(who), at);
        awlui::PopId();
    };
    const double t = fight_plan::secondsOf(*plan_, at);
    for (const fight_plan::Enemy& enemy : plan_->enemies) {
        if ((enemy.boss || !fight_plan::isForItsCast(*plan_, enemy)) && sheet_->isThere(enemy.id, t)) row(enemy.name, {enemy.id});
    }
    awlui::MenuSeparator();
    for (const char* name : {"everyone", "tanks", "healers", "melee", "ranged"}) row(sheet_->groupName(name), {name});
    for (const std::string& name : fight_plan::groupsOf(*plan_)) {
        if (!fight_plan::membersOf(*plan_, {name}, t).empty()) row(sheet_->groupName(name), {name});
    }
    // Both sides, one click after the other
    const bool sides = awlui::MenuItem({.label = L("planner.split_sides"), .tooltip = L("planner.split_sides_tip")});
    const bool tanks = fight_plan::membersOf(*plan_, {"tanks"}, t).size() > 1 && awlui::MenuItem({.label = L("planner.split_tanks"), .tooltip = L("planner.split_tanks_tip")});
    if (sides || tanks) {
        change(Did::Group, [&](fight_plan::FightPlan& plan) { tanks ? fight_plan::splitWithTanks(plan, t) : fight_plan::splitSides(plan, t); });
        if (!fight_plan::membersOf(desk_->plan(), {fight_plan::kSides[0]}, t).empty()) {
            startPlacing({fight_plan::kSides[0]}, at);
            placing_.then = {fight_plan::kSides[1]};
        }
    }
    const Names some = pickedIds();
    if (picked_.kind == Picked::Kind::People && fight_plan::assignment(*plan_, picked_.who).empty() &&
        std::ranges::all_of(some, [&](const std::string& id) { return fight_plan::playerCalled(*plan_, id) != nullptr; }) && !some.empty()) {
        awlui::MenuSeparator();
        row(pickedTitle(), picked_.who);
    }
}

// ---- Where they go, one click after the other -----------------------------------------------------------------------

void PlanView::startPlacing(Names who, fight_plan::Moment at) {
    // Of several jobs together the first says when
    const Names first{who.front()};
    if (const fight_plan::Job* job = fight_plan::onlyJob(desk_->plan(), first)) {
        const auto frame = std::ranges::find(desk_->plan().moves, first, &fight_plan::Move::who);
        at = frame != desk_->plan().moves.end() ? frame->at : fight_plan::dueFor(desk_->plan(), *job);
    }
    goToSoon((std::max)(0.0, fight_plan::secondsOf(desk_->plan(), at)));
    pick(Picked::people(who));
    aim_ = Aim::Place;
    placing_ = {std::move(who), std::move(at), {}};
}

bool PlanView::placeNext(const std::string& cast) {
    const fight_plan::PlanSheet& sheet = desk_->sheet();
    for (const Step& step : sheet.steps()) {
        if (std::ranges::none_of(step.casts, [&](size_t c) { return sheet.casts()[c].cast->id == cast; })) continue;
        // Its own before those of the others that are cast with it
        for (const bool own : {true, false}) {
            for (const std::vector<size_t>& kind : step.jobs) {
                for (const size_t job : kind) {
                    const SheetJob& one = sheet.jobs()[job];
                    if (one.placed || !fight_plan::hasSpot(one.job->does) || (one.job->cast == cast) != own) continue;
                    startPlacing({one.job->id}, {});
                    return true;
                }
            }
        }
    }
    return false;
}

void PlanView::placeAt(Spot spot) {
    const auto [who, at, then] = placing_;
    const fight_plan::Job* job = fight_plan::jobCalled(*plan_, who.front());
    const std::string cast = job ? job->cast : std::string();
    aim_ = Aim::None;
    if (!change(Did::Move, [&](fight_plan::FightPlan& plan) {
            if (job && who.size() > 1) fight_plan::sendTogether(plan, *sheet_, who, spot);
            else fight_plan::sendTo(plan, *sheet_, who, at, spot);
        })) return;
    // The next one that has no spot yet, until all of them do
    if (job) placeNext(cast);
    else if (!then.empty()) startPlacing(then, at);
}

// Where everybody goes for the open step, whatever moment it is, unless they stand there
void PlanView::placeSpots(const Inputs& in) {
    if (canvas_) {
        // For those who only watch: from the cast on, until somebody has to be there
        for (const Step& step : sheet_->steps()) {
            if (!step.casts.empty() && step.state != Step::State::Ignored && step.at <= t_ + 0.05) placeSpotsOf(in, step);
        }
        return;
    }
    if (!whoOpen_ || openStep_.empty() || only() || in.playback.isPlaying()) return;
    const auto step = std::ranges::find(sheet_->steps(), openStep_, &Step::id);
    if (step != sheet_->steps().end()) placeSpotsOf(in, *step);
}

void PlanView::placeSpotsOf(const Inputs& in, const Step& step) {
    if (sheet_->roomAt(step.at) != sheet_->roomAt(t_)) return;
    const std::optional<size_t> me = only();
    for (const std::vector<size_t>& kind : step.jobs) {
        for (const size_t job : kind) {
            const SheetJob& one = sheet_->jobs()[job];
            const auto move = std::ranges::find(plan_->moves, Names{one.job->id}, &fight_plan::Move::who);
            if (move == plan_->moves.end() || !fight_plan::hasSpot(one.job->does)) continue;
            const double due = sheet_->frame(static_cast<size_t>(move - plan_->moves.begin())).at;
            if (canvas_ && (t_ >= due || (me && !std::ranges::contains(one.people, *me)))) continue;
            const Spot spot = sheet_->where(move->to, due);
            const Names who = fight_plan::membersOf(*plan_, {one.job->id}, t_);
            if (who.empty() ? sheet_->jobOn(job, t_) : who.size() == 1 && std::hypot(sheet_->whereIs(who.front(), t_).east - spot.east, sheet_->whereIs(who.front(), t_).north - spot.north) < 1.0) continue;
            const Seen seen = see(in.camera, spot);
            if (seen.visible) marks_.push_back({Mark::Is::Spot, job, one.job->id, seen.at, 12.0f * awlui::Scale(), step.jobs.size() > 1 || one.number == 0});
        }
    }
}

// ---- The list -------------------------------------------------------------------------------------------------------

void PlanView::openStep(const Inputs& in, size_t index) {
    const Step& step = desk_->sheet().steps()[index];
    openStep_ = step.id;
    scrollToStep_ = true;
    in.playback.pause();
    goToSoon(step.at);
    if (!step.casts.empty()) pick(Picked::cast(desk_->sheet().casts()[step.casts.front()].cast->id));
    else pick(Picked::people(desk_->plan().moves[step.moves.front()].who));
    seenPicked_ = desk_->picked;
}

void PlanView::openNextStep(const Inputs& in) {
    const std::vector<Step>& steps = desk_->sheet().steps();
    const auto open = std::ranges::find(steps, openStep_, &Step::id);
    size_t from = open != steps.end() ? static_cast<size_t>(open - steps.begin()) + 1 : 0;
    if (open == steps.end()) {
        while (from < steps.size() && steps[from].at < t_ - 0.05) ++from;
    }
    for (size_t k = 0; k < steps.size(); ++k) {
        const size_t i = (from + k) % steps.size();
        if (steps[i].state != Step::State::Open && steps[i].state != Step::State::Rough) continue;
        openStep(in, i);
        return;
    }
    openStep_.clear();
}

void PlanView::drawSteps(const Inputs& in, float room) {
    const float s = awlui::Scale();
    // Whatever is picked elsewhere opens its step
    // and so does a cast that is no longer one with the others of its step, when it has a name of its own now
    const auto its = std::ranges::find(sheet_->steps(), openStep_, &Step::id);
    const std::string cast = picked_.kind == Picked::Kind::Cast ? picked_.who.front() : std::string();
    const bool left = !cast.empty() && !openStep_.empty() && (its == sheet_->steps().end() || std::ranges::none_of(its->casts, [&](size_t i) { return sheet_->casts()[i].cast->id == cast; }));
    if (picked_ != seenPicked_ || left) {
        seenPicked_ = picked_;
        if (const auto step = sheet_->stepOf(picked_, t_); step && sheet_->steps()[*step].id != openStep_) {
            openStep_ = sheet_->steps()[*step].id;
            scrollToStep_ = true;
        }
    }
    // One opened further down this list is only in its place when the list is drawn again
    scrollNow_ = std::exchange(scrollToStep_, false);
    size_t stage = SIZE_MAX;
    for (size_t i = 0; i < sheet_->steps().size(); ++i) {
        const Step& step = sheet_->steps()[i];
        if (const size_t now = sheet_->stageAt(step.at); !plan_->stages.empty() && now != stage) {
            stage = now;
            awlui::Gap((i > 0 ? 14.0f : 2.0f) * s);
            awlui::SectionCaption(plan_->stages[stage].name.c_str(), nullptr, T::TextMuted, room);
            awlui::Gap(6.0f * s);
        }
        awlui::PushId(step.id.c_str());
        drawStep(in, i, room);
        awlui::PopId();
    }
}

// How many players its casts hit who shouldn't be there; worked out once for every version of the plan
size_t PlanView::hitsOf(const Step& step) {
    if (hitsFor_ != shown_) {
        hitsFor_ = shown_;
        hits_.assign(sheet_->casts().size(), {});
        for (size_t i = 0; i < hits_.size(); ++i) hits_[i] = fight_plan::hitBy(*plan_, *sheet_, i);
    }
    std::set<size_t> all;
    for (const size_t cast : step.casts) all.insert(hits_[cast].begin(), hits_[cast].end());
    return all.size();
}

void PlanView::drawStep(const Inputs& in, size_t index, float room) {
    const float s = awlui::Scale(), pad = kStepPad * s;
    const Step& step = sheet_->steps()[index];
    const ImVec2 at = awlui::Cursor();
    const bool open = step.id == openStep_, moves = step.casts.empty();
    const SheetCast* cast = moves ? nullptr : &sheet_->casts()[step.casts.front()];
    if (open && scrollNow_) awlui::ScrollToCursor(0.15f);
    if (open) awlui::FillRect(ImVec2(at.x - pad, at.y), ImVec2(at.x + room + pad, at.y + openHeight_), T::Surface2, T::RadiusControl * s);
    const char* title = cast ? cast->title.c_str() : L(step.at < 0.05 ? "planner.at_pull" : "planner.movement_only");
    const bool clicked = awlui::HitArea("##step", ImVec2(room, kStepRow * s), title), over = awlui::LastItemHovered();
    if (over) {
        awlui::SetMouseShape(awlui::MouseShape::Hand);
        if (!open) awlui::FillRect(ImVec2(at.x - pad, at.y), ImVec2(at.x + room + pad, at.y + kStepRow * s), T::Surface2, T::RadiusControl * s);
    }
    // While it happens
    if (cast && t_ >= cast->begins - 0.01 && t_ < (std::max)(cast->ends, cast->begins + 1)) awlui::FillRect(ImVec2(at.x - pad, at.y + 6.0f * s), ImVec2(at.x - pad + 3.0f * s, at.y + (kStepRow - 6.0f) * s), T::Accent, 1.5f * s);

    const bool ignored = step.state == Step::State::Ignored;
    const size_t hits = step.late ? 0 : hitsOf(step);
    const bool wrong = step.late || hits > 0;
    std::string when = clockOf(std::round(step.at));
    if (const size_t dot = when.find('.'); dot != std::string::npos) when.resize(dot);
    textIn(at, kStepRow * s, TextRole::NumberSmall, when.c_str(), over || open ? T::TextPrimary : T::TextMuted);
    const float icon = kStepIcon * s, x = at.x + kTimeRoom * s, y = at.y + (kStepRow * s - icon) * 0.5f;
    if (cast && in.icons) awlui::DrawImage(in.icons->getSpellIcon(cast->cast->spell), ImVec2(x, y), ImVec2(x + icon, y + icon));
    if (!cast) peopleSign(awlui::DrawList(), ImVec2(x + 4.0f * s, y + 4.0f * s), icon - 8.0f * s, awlui::ToU32(T::TextSecondary));
    const float left = x + icon + 10.0f * s, end = at.x + room - 22.0f * s;
    awlui::TextAt(ImVec2(left, at.y + 5.0f * s), TextRole::Body, title, end - left, ignored ? T::TextMuted : T::TextPrimary);
    // How far it is, in words, when there is something left to do
    float says = left;
    if (const std::string left_to_do = step.late ? L("planner.word_late") : hits > 0 ? LF("planner.word_hits_fmt", static_cast<int>(hits)) : step.state == Step::State::Rough ? L("planner.word_rough") : ""; !left_to_do.empty()) {
        awlui::TextAt(ImVec2(says, at.y + 25.0f * s), TextRole::Caption, left_to_do.c_str(), end - says, wrong ? T::Danger : T::TextSecondary);
        says += awlui::TextWidth(TextRole::Caption, left_to_do.c_str()) + 8.0f * s;
    }
    // Their own words say more than how many it needs
    const std::string& note = fight_plan::noteOf(*plan_, *sheet_, step);
    awlui::TextAt(ImVec2(says, at.y + 25.0f * s), TextRole::Caption, note.empty() ? fight_plan::saysOf(*plan_, *sheet_, step).c_str() : note.c_str(), (std::max)(end - says, 1.0f),
                  !note.empty() || step.state == Step::State::Open ? T::TextSecondary : T::TextMuted);
    const ImVec2 sign(at.x + room - 9.0f * s, at.y + kStepRow * 0.5f * s);
    if (wrong) drawTooFar(awlui::DrawList(), sign, s);
    else if (step.state == Step::State::Done) drawCheck(awlui::DrawList(), sign, s);
    else if (step.state == Step::State::Rough) drawRoughSign(awlui::DrawList(), sign, 5.5f * s, T::TextSecondary);
    else if (step.state == Step::State::Open) awlui::DrawList()->AddCircle(sign, 5.0f * s, awlui::ToU32(T::Accent), 0, 1.6f * s);
    if (over && !open && !note.empty() && awlui::MousePos().x <= sign.x - 14.0f * s && awlui::TextWidth(TextRole::Caption, note.c_str()) > end - says) awlui::ShowTooltip(note.c_str());
    if (over && awlui::MousePos().x > sign.x - 14.0f * s) {
        awlui::ShowTooltip(L(step.late ? "planner.step_late" : wrong ? "planner.step_hits" : step.state == Step::State::Done ? "planner.step_done" : step.state == Step::State::Rough ? "planner.rough" : ignored ? "planner.ignored" : "planner.step_open"));
    }
    if (clicked) {
        if (open) {
            openStep_.clear();
            pick({});
            seenPicked_ = {};
        } else {
            openStep(in, index);
            scrollToStep_ = false;           // it is under the mouse
            showStep_ = true;
        }
    }
    if (!open) return;
    drawOpenStep(in, step, room);
    awlui::Gap(8.0f * s);
    openHeight_ = awlui::Cursor().y - at.y;
    if (std::exchange(showStep_, false)) awlui::ScrollIntoView(at.y, 8.0f * s);
}

// Chips and buttons one after the other, on as many lines as they take
struct PlanView::Flow {
    float left, right, x, y, row;
    ImVec2 next(float width) {
        if (x > left && x + width > right) x = left, y += row;
        const ImVec2 at(x, y);
        x += width + 6.0f * awlui::Scale();
        return at;
    }
    void end() {
        awlui::MoveTo(ImVec2(left, y));
        awlui::Reserve(ImVec2(right - left, row));
    }
};

// What they have to say about it goes with the plan: into its list, its video and its copies
void PlanView::drawWords(const Step& step, float room) {
    // As it is, also while other names are shown, for that is what is changed
    const std::string& now = fight_plan::noteOf(desk_->plan(), desk_->sheet(), step);
    if (words_.step != step.id || words_.was != now) {
        words_.step = step.id;
        words_.was = now;
        std::snprintf(words_.text, sizeof(words_.text), "%s", now.c_str());
    }
    awlui::InlineField("##note", words_.text, sizeof(words_.text), L("planner.note_hint"), room);
    if (now != words_.text) {
        words_.was = words_.text;
        change(Did::Note, [&](fight_plan::FightPlan& plan) { fight_plan::setNote(plan, desk_->sheet(), step, words_.text); }, "note");
    }
    awlui::Gap(6.0f * awlui::Scale());
}

void PlanView::drawOpenStep(const Inputs& in, const Step& step, float room) {
    const float s = awlui::Scale();
    drawWords(step, room);
    const auto flowHere = [&] {
        const ImVec2 at = awlui::Cursor();
        return Flow{at.x, at.x + room, at.x, at.y, kJobLine * s};
    };
    for (const std::vector<size_t>& kind : step.jobs) {
        awlui::PushId(sheet_->jobs()[kind.front()].job->id.c_str());
        drawKind(in, kind, room);
        awlui::PopId();
    }
    // People who have no job, but have to be somewhere for it
    if (!step.moves.empty()) {
        for (const size_t move : step.moves) {
            const fight_plan::Move& one = plan_->moves[move];
            const ImVec2 at = awlui::Cursor();
            const std::string who = sheet_->titleOf(one.who);
            const double due = sheet_->frame(move).at;
            const bool now = picked_.kind == Picked::Kind::People && picked_.who == one.who;
            const float w = (std::min)(awlui::TextWidth(TextRole::Body, who.c_str()), room * 0.55f) + 22.0f * s;
            awlui::PushId(static_cast<int>(move));
            awlui::MoveTo(ImVec2(at.x, at.y + (kJobLine - kSpotChip) * 0.5f * s));
            const ImVec2 min = awlui::Cursor(), max(min.x + w, min.y + kSpotChip * s);
            if (awlui::HitArea("##mover", ImVec2(w, kSpotChip * s), who.c_str())) {
                goTo(in.playback, due);
                pick(Picked::people(one.who));
                seenPicked_ = desk_->picked;
            }
            const bool over = awlui::LastItemHovered();
            awlui::FillRect(min, max, T::Surface3, kSpotChip * 0.5f * s);
            if (now || over) awlui::StrokeRect(min, max, now ? T::Accent : T::BorderStrong, kSpotChip * 0.5f * s);
            textIn(ImVec2(min.x + 11.0f * s, min.y), kSpotChip * s, TextRole::Body, who.c_str(), T::TextPrimary, w - 21.0f * s);
            const fight_plan::Walk& walk = sheet_->frame(move).walk;
            const std::string says = walk.late ? LF("planner.too_far_fmt", clockOf(walk.there).c_str()) : due < 0.05 ? std::string(L("planner.from_start")) : LF(one.thereBy ? "planner.there_by_fmt" : "planner.sets_off_fmt", clockOf(due).c_str());
            textIn(ImVec2(max.x + 10.0f * s, at.y), kJobLine * s, TextRole::Caption, says.c_str(), walk.late ? T::Danger : T::TextMuted, room - w - 30.0f * s);
            if (one.rough) drawRoughSign(awlui::DrawList(), ImVec2(at.x + room - 9.0f * s, at.y + kJobLine * 0.5f * s), 5.0f * s, T::TextSecondary);
            awlui::PopId();
            awlui::MoveTo(at);
            awlui::Reserve(ImVec2(room, kJobLine * s));
        }
    }
    if (step.casts.empty()) {
        awlui::Gap(4.0f * s);
        Flow flow = flowHere();
        const char* add = L("planner.somebody_moves");
        awlui::MoveTo(flow.next(awlui::ButtonWidth(add, awlui::ButtonSize::Md, true, true)));
        if (awlui::Button(add, awlui::ButtonVariant::Secondary, awlui::ButtonSize::Md, ImVec2(0, 0), awlui::icons::Plus, true)) awlui::OpenMenu("##movers");
        if (awlui::BeginMenuPopup("##movers")) {
            moverRows({{}, step.at});
            awlui::EndMenuPopup();
        }
        stepEnd(in, step, flow);
        flow.end();
        return;
    }

    const SheetCast& cast = sheet_->casts()[step.casts.front()];
    const std::string id = cast.cast->id;
    readBook(in);
    const BossBook::Entry* known = book_->entryFor(cast.cast->spell, cast.name);
    const bool nothing = step.jobs.empty() && step.moves.empty(), ignored = step.state == Step::State::Ignored;
    // It lands somewhere, and only the planner knows where
    const bool lands = std::ranges::any_of(cast.cast->targets, [](const fight_plan::Place& target) { return target.unit.empty(); });
    if (lands || (known && known->ability.needs == fight_plan::Needs::Floor && cast.cast->targets.empty() && !ignored)) {
        const ImVec2 at = awlui::Cursor();
        const char *label = L("planner.lands_on_floor"), *button = L(lands ? "planner.move_spot" : "planner.place");
        textIn(at, kJobLine * s, TextRole::Body, label, T::TextSecondary);
        awlui::MoveTo(ImVec2(at.x + awlui::TextWidth(TextRole::Body, label) + 10.0f * s, at.y + 2.0f * s));
        if (awlui::Button(button, awlui::ButtonVariant::Ghost)) {
            pick(Picked::cast(id));
            aim_ = Aim::Target;
            aimAt_ = id;
        }
        awlui::MoveTo(at);
        awlui::Reserve(ImVec2(room, kJobLine * s));
    }
    if (nothing) {
        awlui::Gap(2.0f * s);
        awlui::Paragraph(TextRole::Body, L(ignored ? "planner.ignored_say" : "planner.nothing_say"), room, awlui::LineHeight(TextRole::Body) + 3.0f * s, T::TextSecondary);
    }
    awlui::Gap(4.0f * s);

    Flow flow = flowHere();
    const auto button = [&](const char* text, bool chevron = false, awlui::IconFn sign = nullptr, awlui::ButtonVariant variant = awlui::ButtonVariant::Secondary) {
        awlui::MoveTo(flow.next(awlui::ButtonWidth(text, awlui::ButtonSize::Md, sign != nullptr, chevron, variant)));
        return awlui::Button(text, variant, awlui::ButtonSize::Md, ImVec2(0, 0), sign, chevron);
    };
    // Everybody is there who has to be, and only where they go isn't said
    const auto onlySpots = [&](const Step& one) {
        return one.state == Step::State::Open && !one.jobs.empty() && !one.casts.empty() && std::ranges::all_of(one.jobs, [&](const std::vector<size_t>& kind) {
            return std::ranges::all_of(kind, [&](size_t job) { return !sheet_->jobs()[job].people.empty() || !sheet_->jobs()[job].enemy.empty(); });
        });
    };
    const auto ignore = [&](bool all) {
        if (change(Did::Ignore, [&](fight_plan::FightPlan& plan) {
                for (const size_t c : step.casts) fight_plan::ignoreCast(plan, sheet_->casts()[c].cast->id, true, all);
            })) openNextStep(in);
    };
    if (onlySpots(step)) {
        const auto others = std::ranges::count_if(sheet_->steps(), [&](const Step& one) { return onlySpots(one) && sheet_->casts()[one.casts.front()].cast->spell == cast.cast->spell; });
        if (button(L("planner.needs_no_spot"))) ignore(false);
        awlui::ItemTooltip(L("planner.needs_no_spot_tip"));
        if (others > 1 && button(L("planner.no_spot_all"))) ignore(true);
    }
    if (nothing) {
        if (ignored) {
            if (button(L("planner.do_not_ignore"))) change(Did::Ignore, [&](fight_plan::FightPlan& plan) { fight_plan::ignoreCast(plan, id, false, false); });
            flow.end();
            return;
        }
        const size_t others = static_cast<size_t>(std::ranges::count_if(sheet_->steps(), [&](const Step& one) {
            return one.state == Step::State::Open && one.jobs.empty() && one.moves.empty() && !one.casts.empty() && sheet_->casts()[one.casts.front()].cast->spell == cast.cast->spell;
        }));
        if (button(L("planner.ignore"))) ignore(false);
        awlui::ItemTooltip(L("planner.ignore_tip"));
        if (others > 1 && button(L("planner.ignore_all"))) ignore(true);
        if (known && fight_plan::needsSomebody(known->ability)) {
            if (button(L("planner.what_it_needs")) && change(Did::Jobs, [&](fight_plan::FightPlan& plan) { fight_plan::addNeeds(plan, id, known->ability); })) placeNext(id);
            awlui::ItemTooltip(L("planner.what_it_needs_tip"));
        }
    }
    if (const fight_plan::Cast* before = fight_plan::lastTime(*plan_, id); before && step.state != Step::State::Done) {
        const bool planned = std::ranges::any_of(plan_->jobs, [&](const fight_plan::Job& job) { return job.cast == before->id; }) ||
                             std::ranges::any_of(plan_->moves, [&](const fight_plan::Move& move) { return move.at.cast == before->id; });
        if (planned && button(L("planner.as_last_time"))) change(Did::Jobs, [&](fight_plan::FightPlan& plan) {
                for (const size_t c : step.casts) fight_plan::asLastTime(plan, sheet_->casts()[c].cast->id);
            });
        if (planned) awlui::ItemTooltip(L("planner.as_last_time_tip"));
    }
    if (button(L("planner.add_somebody"), true, awlui::icons::Plus)) awlui::OpenMenu("##bring");
    if (awlui::BeginMenuPopup("##bring")) {
        bringRows(id);
        awlui::MenuSeparator();
        if (awlui::BeginSubMenu(L("planner.somebody_moves"))) {
            moverRows({id, cast.cast->seconds});
            awlui::EndSubMenu();
        }
        awlui::EndMenuPopup();
    }
    const auto ability = std::ranges::find(sheet_->abilities(), cast.cast->spell, &fight_plan::SheetAbility::spell);
    std::string like;       // of several at once, one that needs somebody
    std::optional<size_t> turn;
    for (size_t i = 0; ability != sheet_->abilities().end() && !turn && i < step.casts.size(); ++i) {
        like = sheet_->casts()[step.casts[i]].cast->id;
        turn = sheet_->turnOf(*ability, like);
    }
    if (turn && ability->turns.size() > 1) {
        const std::string label = fillLabel();
        awlui::MoveTo(flow.next(awlui::ButtonWidth(label.c_str(), awlui::ButtonSize::Md, false, true, awlui::ButtonVariant::Ghost)));
        drawFill(*ability, like, *turn);
    }
    stepEnd(in, step, flow);
    flow.end();
}

// What finishes a step
void PlanView::stepEnd(const Inputs& in, const Step& step, Flow& flow) {
    if (step.state != Step::State::Rough && step.state != Step::State::Done) return;
    const bool rough = step.state == Step::State::Rough;
    const char* label = L(rough ? "planner.looks_right" : "planner.next_step");
    awlui::MoveTo(flow.next(awlui::ButtonWidth(label, awlui::ButtonSize::Md, false, false, awlui::ButtonVariant::Primary)));
    const bool pressed = awlui::Button(label, awlui::ButtonVariant::Primary);
    if (rough) awlui::ItemTooltip(L("planner.looks_right_tip"));
    if (rough && !step.casts.empty()) {
        const uint32_t spell = sheet_->casts()[step.casts.front()].cast->spell;
        const auto alike = std::ranges::count_if(sheet_->steps(), [&](const Step& one) {
            return one.state == Step::State::Rough && !one.casts.empty() && sheet_->casts()[one.casts.front()].cast->spell == spell;
        });
        if (alike > 1) {
            const std::string all = LF("planner.all_right_fmt", static_cast<int>(alike));
            awlui::MoveTo(flow.next(awlui::ButtonWidth(all.c_str())));
            if (awlui::Button(all.c_str())) {
                change(Did::Keep, [&](fight_plan::FightPlan& plan) { fight_plan::lookedAtAll(plan, *sheet_, spell); });
                openNextStep(in);
                return;
            }
            awlui::ItemTooltip(L("planner.all_right_tip"));
        }
    }
    if (!pressed) return;
    if (rough) change(Did::Keep, [&](fight_plan::FightPlan& plan) { fight_plan::lookedAt(plan, *sheet_, step); });
    openNextStep(in);
}

// A plan from a log is all there from the beginning: it can be kept as it is
// The first thing to do with somebody else's plan
void PlanView::drawNameless(float room) {
    if (!nameless_ || !isNameless(shown_->plan)) return;
    const float s = awlui::Scale(), pad = 12.0f * s;
    const ImVec2 at = awlui::Cursor();
    const char* label = L("planner.nameless_button");
    const float line = awlui::LineHeight(TextRole::Secondary) + 3.0f * s, wide = room - 2 * pad;
    const float height = 36.0f * s + awlui::WrappedHeight(TextRole::Secondary, L("planner.nameless_hint"), wide, line) + 10.0f * s + T::ControlHeight * s + pad;
    awlui::FillRect(at, ImVec2(at.x + room, at.y + height), T::Surface2, T::RadiusControl * s);
    awlui::TextAt(ImVec2(at.x + pad, at.y + 11.0f * s), TextRole::Subheading, L("planner.nameless_title"), wide - 30.0f * s);
    awlui::MoveTo(ImVec2(at.x + pad, at.y + 36.0f * s));
    awlui::Paragraph(TextRole::Secondary, L("planner.nameless_hint"), wide, line, T::TextSecondary);
    awlui::MoveTo(ImVec2(at.x + pad, at.y + height - pad - T::ControlHeight * s));
    if (awlui::Button(label, awlui::ButtonVariant::Primary)) askRaid();
    awlui::SameLineGap(8.0f * s);
    if (awlui::Button(L("planner.nameless_later"), awlui::ButtonVariant::Ghost)) nameless_ = false;
    awlui::MoveTo(at);
    awlui::Reserve(ImVec2(room, height + 10.0f * s));
}

void PlanView::drawKeepAll(float room) {
    const auto rough = std::ranges::count(sheet_->steps(), Step::State::Rough, &Step::state);
    if (rough < 2) return;
    const float s = awlui::Scale();
    const ImVec2 at = awlui::Cursor();
    const char* label = L("planner.keep_all");
    const float button = awlui::ButtonWidth(label);
    awlui::TextAt(ImVec2(at.x, at.y + 5.0f * s), TextRole::Body, LF("planner.from_log_steps_fmt", static_cast<int>(rough)).c_str(), room - button - 12.0f * s, T::TextPrimary);
    awlui::TextAt(ImVec2(at.x, at.y + 25.0f * s), TextRole::Caption, L("planner.from_log_steps_hint"), room - button - 12.0f * s, T::TextMuted);
    awlui::MoveTo(ImVec2(at.x + room - button, at.y + 8.0f * s));
    if (awlui::Button(label)) change(Did::Keep, [&](fight_plan::FightPlan& plan) { fight_plan::lookedAtAll(plan, *sheet_); });
    awlui::ItemTooltip(L("planner.keep_all_tip"));
    awlui::MoveTo(at);
    awlui::Reserve(ImVec2(room, 50.0f * s));
    awlui::LineH(awlui::Cursor(), room);
    awlui::Gap(6.0f * s);
}

// "Debuff   4 random · Anybody but tanks" and their places under it
void PlanView::drawKind(const Inputs& in, const std::vector<size_t>& jobs, float room) {
    const float s = awlui::Scale();
    const ImVec2 at = awlui::Cursor();
    const SheetJob& first = sheet_->jobs()[jobs.front()];
    const Does does = first.job->does;
    Names ids;
    for (const size_t job : jobs) ids.push_back(sheet_->jobs()[job].job->id);
    const std::string title = does == Does::Other ? std::string(L("planner.targeted_on")) : sheet_->kindTitle(jobs.front());

    // The title picks all of it, to be moved, turned or copied
    const float titleW = (std::min)(awlui::TextWidth(TextRole::Body, title.c_str()), room * 0.5f);
    const bool now = picked_.kind == Picked::Kind::People && fight_plan::sameNames(picked_.who, ids);
    if (awlui::HitArea("##title", ImVec2(titleW, kJobLine * s), title.c_str())) {
        const auto frame = std::ranges::find(plan_->moves, Names{ids.front()}, &fight_plan::Move::who);
        goTo(in.playback, fight_plan::secondsOf(*plan_, frame != plan_->moves.end() ? frame->at : fight_plan::dueFor(*plan_, *first.job)));
        pick(Picked::people(ids));
    }
    const bool over = awlui::LastItemHovered();
    if (over) {
        awlui::SetMouseShape(awlui::MouseShape::Hand);
        if (!now) awlui::ShowTooltip(L("planner.assignment_tip"));
    }
    textIn(at, kJobLine * s, TextRole::Body, title.c_str(), now ? T::Accent : over ? T::TextPrimary : T::TextSecondary, titleW + 1.0f);
    Flow flow{at.x, at.x + room, at.x + titleW + 10.0f * s, at.y, kJobLine * s};
    const float lift = (kJobLine - kSpotChip) * 0.5f * s;

    const auto whoever = std::ranges::count_if(jobs, [&](size_t job) { return !sheet_->jobs()[job].job->whoever.empty(); });
    const bool random = whoever == static_cast<std::ptrdiff_t>(jobs.size());
    const bool alike = std::ranges::all_of(jobs, [&](size_t job) { return fight_plan::sameNames(sheet_->jobs()[job].job->whoever, first.job->whoever); });
    if (comeInNumbers(does)) {
        // How many, and from whom
        const std::string count = std::to_string(jobs.size());
        size_t people = 0;       // a group is as many as are in it
        for (const size_t job : jobs) people += (std::max)(sheet_->jobs()[job].people.size(), size_t{1});
        const std::string label = !random ? people == 1 ? std::string(L("planner.one_player")) : LF("planner.players_fmt", static_cast<int>(people))
                                  : alike ? LF("planner.random_of_fmt", static_cast<int>(jobs.size()), poolTitle(*sheet_, first.job->whoever).c_str())
                                          : LF("planner.random_fmt", static_cast<int>(jobs.size()));
        const float w = (std::min)(awlui::ButtonWidth(label.c_str(), awlui::ButtonSize::Md, false, true, awlui::ButtonVariant::Ghost), room);
        const ImVec2 spot = flow.next(w);
        awlui::MoveTo(ImVec2(spot.x, spot.y + lift));
        if (awlui::Button(label.c_str(), awlui::ButtonVariant::Ghost, awlui::ButtonSize::Md, ImVec2(w, 0), nullptr, true)) awlui::OpenMenu("##many");
        if (awlui::BeginMenuPopup("##many")) {
            if (awlui::MenuItem({.label = L("planner.one_more"), .figure = count.c_str(), .keepOpen = true})) {
                change(Did::Jobs, [&](fight_plan::FightPlan& plan) { fight_plan::oneMore(plan, ids.back()); });
            }
            if (awlui::MenuItem({.label = L("planner.one_fewer"), .enabled = ids.size() > 1, .keepOpen = true})) {
                change(Did::Jobs, [&](fight_plan::FightPlan& plan) { fight_plan::removeJob(plan, ids.back()); });
            }
            awlui::MenuSeparator();
            awlui::MenuCaption(L("planner.whoever_gets_it"));
            poolRows(random && alike ? &first.job->whoever : nullptr, [&](const Names& pool) {
                change(Did::Jobs, [&](fight_plan::FightPlan& plan) {
                    for (const std::string& job : ids) fight_plan::giveToWhoever(plan, job, pool);
                });
            });
            if (awlui::MenuItem(L("planner.one_of_each"))) {
                change(Did::Jobs, [&](fight_plan::FightPlan& plan) {
                    const char* roles[] = {"ranged", "healers", "melee"};
                    Names all = ids;
                    while (all.size() < std::size(roles)) all.push_back(fight_plan::oneMore(plan, all.back()));
                    for (size_t i = 0; i < all.size(); ++i) {
                        if (i < std::size(roles)) fight_plan::giveToWhoever(plan, all[i], {roles[i]});
                        else fight_plan::removeJob(plan, all[i]);
                    }
                });
            }
            awlui::MenuSeparator();
            if (awlui::MenuRadio(L("planner.same_people"), whoever == 0) && whoever > 0) {
                change(Did::Jobs, [&](fight_plan::FightPlan& plan) {
                    for (const std::string& job : ids) fight_plan::giveJob(plan, job, {});
                });
            }
            bool settled = false;
            if (awlui::BeginSubMenu(L("planner.something_else"))) {
                for (const Does other : {Does::Debuff, Does::Bait, Does::Soak, Does::Linked, Does::Everyone}) {
                    if (other == Does::Everyone && ids.size() > 1) continue;         // it is needed only once
                    if (awlui::MenuRadio(kindLabel(other), other == does) && other != does) {
                        change(Did::Jobs, [&](fight_plan::FightPlan& plan) {
                            for (const std::string& job : ids) {
                                fight_plan::setDoes(plan, *sheet_, job, other);
                                // The planner says who soaks
                                if (other == Does::Soak) fight_plan::giveJob(plan, job, {});
                            }
                        });
                        settled = true;
                    }
                }
                if (settled) awlui::CloseMenu();
                awlui::EndSubMenu();
            }
            if (settled) awlui::CloseMenu();
            if (awlui::MenuItem(L("planner.give_free"))) change(Did::Jobs, [&](fight_plan::FightPlan& plan) { fight_plan::giveToFree(plan, *sheet_, ids); });
            awlui::EndMenuPopup();
        }
        flow.x = flow.left;
        flow.y += flow.row;
    }

    size_t unplaced = 0;
    for (size_t i = 0; i < jobs.size(); ++i) {
        const SheetJob& job = sheet_->jobs()[jobs[i]];
        unplaced += !job.placed && fight_plan::hasSpot(does) ? 1 : 0;
        awlui::PushId(static_cast<int>(i));
        if (!job.job->whoever.empty() && comeInNumbers(does)) {
            // The game picks them, so it is the spot that counts, not who
            const std::string text = std::to_string(i + 1) + (alike ? std::string() : " " + poolTitle(*sheet_, job.job->whoever));
            const float w = (std::max)(awlui::TextWidth(TextRole::Body, text.c_str()) + 22.0f * s, 34.0f * s);
            const ImVec2 min = flow.next(w), top(min.x, min.y + lift), max(top.x + w, top.y + kSpotChip * s);
            awlui::MoveTo(top);
            if (awlui::HitArea("##spot", ImVec2(w, kSpotChip * s))) startPlacingOrPick(in, jobs[i]);
            const bool hovered = awlui::LastItemHovered(), chosen = picked_.kind == Picked::Kind::People && picked_.who == Names{job.job->id};
            if (job.placed) awlui::FillRect(top, max, T::Surface3, kSpotChip * 0.5f * s);
            else drawDashedPill(awlui::DrawList(), ImVec2(top.x + 0.5f, top.y + 0.5f), ImVec2(max.x - 0.5f, max.y - 0.5f), T::Accent, 1.0f * s);
            const auto walked = std::ranges::find(plan_->moves, Names{job.job->id}, &fight_plan::Move::who);
            const fight_plan::Walk* walk = walked == plan_->moves.end() ? nullptr : &sheet_->frame(static_cast<size_t>(walked - plan_->moves.begin())).walk;
            const bool late = walk && walk->late;
            if (chosen || hovered || late) awlui::StrokeRect(top, max, chosen ? T::Accent : late ? T::Danger : T::BorderStrong, kSpotChip * 0.5f * s);
            textIn(ImVec2(top.x + (w - awlui::TextWidth(TextRole::Body, text.c_str())) * 0.5f, top.y), kSpotChip * s, TextRole::Body, text.c_str(), job.placed ? T::TextPrimary : T::Accent);
            if (hovered) {
                awlui::SetMouseShape(awlui::MouseShape::Hand);
                std::string says = LF("planner.whoever_tip_fmt", poolTitle(*sheet_, job.job->whoever).c_str());
                says += "\n" + std::string(L(job.placed ? "planner.spot_tip" : "planner.click_to_place"));
                if (late) says += "\n" + LF("planner.tip_late_fmt", clockOf(walk->there).c_str());
                awlui::ShowTooltip(says.c_str());
            }
        } else {
            const ImVec2 min = flow.next(drawJob(in, jobs[i], jobs.size() > 1, {}, true));
            drawJob(in, jobs[i], jobs.size() > 1, ImVec2(min.x, min.y + lift), false);
        }
        awlui::PopId();
    }
    if (unplaced > 0) {
        const std::string label = unplaced == 1 || unplaced == jobs.size() ? std::string(L("planner.place")) : LF("planner.place_other_fmt", static_cast<int>(unplaced));
        const ImVec2 min = flow.next(awlui::ButtonWidth(label.c_str(), awlui::ButtonSize::Md));
        awlui::MoveTo(ImVec2(min.x, min.y + lift));
        if (awlui::Button(label.c_str())) {
            for (const size_t job : jobs) {
                if (sheet_->jobs()[job].placed) continue;
                startPlacing({sheet_->jobs()[job].job->id}, {});
                break;
            }
        }
        if (unplaced > 1) {
            const char* together = L("planner.place_together");
            const ImVec2 next = flow.next(awlui::ButtonWidth(together, awlui::ButtonSize::Md));
            awlui::MoveTo(ImVec2(next.x, next.y + lift));
            if (awlui::Button(together)) {
                Names all;
                for (const size_t job : jobs) {
                    if (!sheet_->jobs()[job].placed) all.push_back(sheet_->jobs()[job].job->id);
                }
                startPlacing(std::move(all), {});
            }
        }
    } else if (std::ranges::all_of(jobs, [&](size_t job) { return sheet_->jobs()[job].placed; })) {
        const float w = 16.0f * s;
        const ImVec2 min = flow.next(w);
        drawCheck(awlui::DrawList(), ImVec2(min.x + w * 0.5f, min.y + kJobLine * 0.5f * s), s);
    }
    flow.end();
    awlui::Gap(2.0f * s);
}

void PlanView::startPlacingOrPick(const Inputs& in, size_t index) {
    const SheetJob& job = sheet_->jobs()[index];
    const Names who{job.job->id};
    if (!job.placed) {
        startPlacing(who, {});
        return;
    }
    const auto frame = std::ranges::find(plan_->moves, who, &fight_plan::Move::who);
    goTo(in.playback, fight_plan::secondsOf(*plan_, frame != plan_->moves.end() ? frame->at : fight_plan::dueFor(*plan_, *job.job)));
    pick(Picked::people(who));
}

}  // namespace planner
