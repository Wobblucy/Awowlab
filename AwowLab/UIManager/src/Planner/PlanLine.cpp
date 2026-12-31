// The line over an open plan's timeline: what whoever is picked does, or what a cast needs, with everything in it that can
// be changed
#include "Planner/PlanView.h"
#include "Planner/Sentence.h"
#include "AwlUI/Components.h"
#include "AwlUI/Fields.h"
#include "AwlUI/Format.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Widgets.h"
#include "Core/Plan/PlanAreas.h"
#include "Core/Plan/PlanCharacters.h"
#include "Core/Plan/PlanCrowds.h"
#include "Core/LocalizationManager.h"
#include "Planner/PlanMarks.h"
#include "Playback/PlaybackController.h"
#include "UI/SpellIconLoader.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <utility>

using awlui::TextRole;
using fight_plan::Does;
using fight_plan::FightPlan;
using fight_plan::Moment;
using fight_plan::Shape;
using fight_plan::SheetCast;
using fight_plan::SheetFrame;
using fight_plan::SheetJob;

namespace planner {

namespace {

namespace T = awlui::theme;

constexpr float kBetween = 8.0f;         // the parts of the line
constexpr float kLineGap = 6.0f;         // its rows
constexpr float kPad = 14.0f;
constexpr float kAboveBand = 10.0f;
constexpr size_t kNearCasts = 6;
constexpr double kJustNow = 15;          // seconds

int32_t tenthsOf(double value) { return static_cast<int32_t>(std::lround(value * 10)); }
int32_t msOf(double seconds) { return static_cast<int32_t>(std::lround(seconds * 1000)); }

// Signs for the four formations, on a grid of 20
void dots(ImDrawList* draw, ImVec2 at, float size, ImU32 colour, std::initializer_list<ImVec2> places, float r) {
    for (const ImVec2 p : places) draw->AddCircleFilled(ImVec2(at.x + p.x * size / 20.0f, at.y + p.y * size / 20.0f), r * size / 20.0f, colour);
}
void spreadSign(ImDrawList* draw, ImVec2 at, float size, ImU32 colour) {
    dots(draw, at, size, colour, {{10, 10}, {3.5f, 5}, {16.5f, 5}, {3.5f, 15}, {16.5f, 15}}, 1.9f);
}
void lineSign(ImDrawList* draw, ImVec2 at, float size, ImU32 colour) { dots(draw, at, size, colour, {{2.5f, 10}, {7.5f, 10}, {12.5f, 10}, {17.5f, 10}}, 1.9f); }
void ringSign(ImDrawList* draw, ImVec2 at, float size, ImU32 colour) {
    dots(draw, at, size, colour, {{10, 3}, {16.1f, 6.5f}, {16.1f, 13.5f}, {10, 17}, {3.9f, 13.5f}, {3.9f, 6.5f}}, 1.9f);
}

}  // namespace

// ---- Sentence -------------------------------------------------------------------------------------------------------

void Sentence::add(float width, Draw draw) {
    parts_.push_back({.width = width, .before = parts_.empty() ? 0.0f : kBetween * awlui::Scale() + rest_, .draw = std::move(draw)});
    rest_ = 0;
}

void Sentence::lead() {
    if (!parts_.empty() && parts_.back().words) parts_.back().leads = true;
}

void Sentence::rest(float width) { rest_ += width; }

void Sentence::words(std::string text, ImVec4 colour, TextRole role) {
    const float width = awlui::TextWidth(role, text.c_str());
    add(width, [text = std::move(text), colour, role](ImVec2 at) {
        awlui::TextAt(ImVec2(at.x, at.y + (T::ControlHeight * awlui::Scale() - awlui::LineHeight(role)) * 0.5f), role, text.c_str(), 0.0f, colour);
    });
    parts_.back().words = true;
}

void Sentence::menu(std::string id, std::string label, std::function<void()> rows) {
    const float width = awlui::ButtonWidth(label.c_str(), awlui::ButtonSize::Md, false, true, awlui::ButtonVariant::Secondary);
    lead();
    add(width, [id = std::move(id), label = std::move(label), rows = std::move(rows)](ImVec2 at) {
        awlui::PushId(id.c_str());
        awlui::MoveTo(at);
        if (awlui::Button(label.c_str(), awlui::ButtonVariant::Secondary, awlui::ButtonSize::Md, ImVec2(0, 0), nullptr, true)) awlui::OpenMenu("##menu");
        awlui::NameLastItem(id.c_str());
        if (awlui::BeginMenuPopupAbove("##menu", awlui::LastItemMin(), awlui::LastItemMax(), awlui::MenuAlign::Left)) {
            rows();
            awlui::EndMenuPopup();
        }
        awlui::PopId();
    });
}

void Sentence::button(std::string label, std::function<void()> clicked) {
    const float width = awlui::ButtonWidth(label.c_str(), awlui::ButtonSize::Md, false, false, awlui::ButtonVariant::Ghost);
    add(width, [label = std::move(label), clicked = std::move(clicked)](ImVec2 at) {
        awlui::MoveTo(at);
        if (awlui::Button(label.c_str(), awlui::ButtonVariant::Ghost)) clicked();
    });
}

void Sentence::icon(std::string id, awlui::IconFn icon, std::string tip, bool active, std::function<void()> clicked) {
    add(T::ControlHeight * awlui::Scale(), [id = std::move(id), icon, tip = std::move(tip), active, clicked = std::move(clicked)](ImVec2 at) {
        awlui::MoveTo(at);
        if (awlui::IconButton(id.c_str(), icon, tip.c_str(), active)) clicked();
    });
}

void Sentence::number(std::string id, int32_t value, const awlui::NumberSpec& spec, float width, std::function<void(int32_t)> set) {
    lead();
    add(width, [id = std::move(id), value, spec, width, set = std::move(set)](ImVec2 at) {
        awlui::MoveTo(at);
        int32_t now = value;
        if (awlui::NumberField(id.c_str(), &now, spec, width)) set(now);
    });
}

ImVec2 Sentence::layOut(float room) {
    const float s = awlui::Scale(), row = T::ControlHeight * s;
    float x = 0, y = 0, widest = 0;
    for (size_t i = 0; i < parts_.size(); ++i) {
        Part& part = parts_[i];
        const float with = part.leads && i + 1 < parts_.size() ? parts_[i + 1].before + parts_[i + 1].width : 0.0f;
        if (x > 0 && x + part.before + part.width + with > room) x = 0, y += row + kLineGap * s;
        else x += part.before;
        part.at = ImVec2(x, y);
        x += part.width;
        widest = (std::max)(widest, x);
    }
    return ImVec2(widest, y + row);
}

void Sentence::draw(ImVec2 at) const {
    for (const Part& part : parts_) part.draw(ImVec2(at.x + part.at.x, at.y + part.at.y));
}

// ---- The line -------------------------------------------------------------------------------------------------------

void PlanView::drawLine(const Inputs& in) {
    Sentence line;
    if (repeat_) lineRepeat(in, line);
    else if (picked_.kind == Picked::Kind::People) {
        const Names jobs = fight_plan::assignment(*plan_, picked_.who);
        if (jobs.size() < 2) linePeople(in, line);
        if (!jobs.empty()) lineAssignment(line, jobs, jobs.size() > 1);
    }
    else if (picked_.kind == Picked::Kind::Cast) lineCast(in, line);
    else if (picked_.kind == Picked::Kind::Death) lineDeath(line);
    else if (picked_.kind == Picked::Kind::Marker) lineMarker(line);
    if (line.empty()) return;

    const float s = awlui::Scale();
    const ImVec2 display = awlui::DisplaySize();
    // Beside the panel, when that comes down this far
    const bool beside = whoOpen_ && whoBottom_ > display.y - timeline_.height() - 130.0f * s;
    const float left = 32.0f * s, right = display.x - (beside ? (std::min)(414.0f * s, display.x * 0.6f + 10.0f * s) : 32.0f * s);
    const ImVec2 size = line.layOut((std::max)(240.0f * s, right - left - 2 * kPad * s));
    const float bottom = display.y - timeline_.height() - kAboveBand * s;
    const ImVec2 min(left, bottom - size.y - 16.0f * s), max(left + size.x + 2 * kPad * s, bottom);
    awlui::BeginSceneBox("##PlanLine", min, max);
    line.draw(ImVec2(min.x + kPad * s, min.y + 8.0f * s));
    drawJobMenu(in);
    drawNaming(min, max);
    awlui::EndSceneBox();
}

void PlanView::lineWhen(Sentence& line, When when) {
    const float s = awlui::Scale();
    const double at = fight_plan::secondsOf(*plan_, when.moment);
    const bool tied = !when.moment.cast.empty();
    const SheetCast* cast = nullptr;
    for (const SheetCast& c : sheet_->casts()) {
        if (tied && c.cast->id == when.moment.cast) cast = &c;
    }
    // Everything here ends in another moment
    const auto set = [this, set = when.set, did = when.did, follow = when.follow](const Moment& moment, const char* field) {
        if (change(did, [&](FightPlan& plan) { set(plan, moment); }, field) && follow) goToSoon((std::max)(0.0, fight_plan::secondsOf(desk_->plan(), moment)));
    };
    line.menu(when.id, when.word, [this, when, set, at, tied] {
        for (size_t i = 0; i < when.choices.size(); ++i) {
            if (awlui::MenuRadio(when.choices[i].c_str(), i == when.chosen) && i != when.chosen) when.choose(i);
        }
        if (!when.choices.empty()) awlui::MenuSeparator();
        if (awlui::MenuRadio(L("planner.at_fixed_time"), !tied) && tied) set(fight_plan::freeMoment(*plan_, when.moment), nullptr);
        // The casts around it
        std::vector<const SheetCast*> around;
        for (const SheetCast& c : sheet_->casts()) {
            if (when.cast.empty() || (c.cast->id != when.cast && !fight_plan::waitsFor(*plan_, c.cast->at, when.cast))) around.push_back(&c);
        }
        if (around.empty()) return;
        std::ranges::stable_sort(around, {}, [&](const SheetCast* c) { return c->cast->id == when.moment.cast ? -1.0 : std::abs(c->lands - at); });
        if (around.size() > kNearCasts) around.resize(kNearCasts);
        std::ranges::stable_sort(around, {}, [](const SheetCast* c) { return c->begins; });
        awlui::MenuSeparator();
        awlui::MenuCaption(L("planner.tie_to_cast"));
        for (const SheetCast* c : around) {
            const bool now = c->cast->id == when.moment.cast;
            awlui::PushId(c->cast->id.c_str());
            if (awlui::MenuRadio(c->title.c_str(), now, clockOf(c->begins).c_str()) && !now) set(fight_plan::tiedTo(*plan_, when.moment, c->cast->id), nullptr);
            awlui::PopId();
        }
    });
    if (!cast) {
        awlui::NumberSpec spec;
        spec.hi = msOf(3600);
        spec.clock = spec.tenths = true;
        line.number("##at" + std::string(when.id), msOf(at), spec, 112.0f * s, [set](int32_t ms) { set(Moment{{}, ms / 1000.0}, "at"); });
        return;
    }
    awlui::NumberSpec spec;
    spec.hi = tenthsOf(3600);
    spec.step = 5;
    spec.tenths = true;
    spec.suffix = "s";
    const bool before = when.moment.seconds < 0;
    const std::string id = when.moment.cast;
    line.number("##from" + std::string(when.id), tenthsOf(std::abs(when.moment.seconds)), spec, 96.0f * s, [set, before, id](int32_t tenths) { set(Moment{id, (before ? -tenths : tenths) / 10.0}, "at"); });
    line.menu("##side" + std::string(when.id), L(before ? "planner.before" : "planner.after"), [set, before, moment = when.moment] {
        if (awlui::MenuRadio(L("planner.before"), before) && !before) set(Moment{moment.cast, moment.seconds == 0 ? -0.5 : -moment.seconds}, nullptr);
        if (awlui::MenuRadio(L("planner.after"), !before) && before) set(Moment{moment.cast, -moment.seconds}, nullptr);
    });
    line.words(cast->title, T::TextPrimary);
}

void PlanView::linePeople(const Inputs& in, Sentence& line) {
    const float s = awlui::Scale();
    const Names who = picked_.who;
    const Names ids = pickedIds();
    const fight_plan::Job* job = fight_plan::onlyJob(*plan_, who);
    const fight_plan::Player* player = fight_plan::isAlone(*plan_, who) ? fight_plan::playerCalled(*plan_, who.front()) : nullptr;
    const bool group = who.size() == 1 && std::ranges::contains(fight_plan::groupsOf(*plan_), who.front());
    const bool enemy = who.size() == 1 && fight_plan::enemyCalled(*plan_, who.front());
    if (!job && !player && !enemy && ids.empty()) return;            // a group that isn't there yet

    // Who. Some names are the planner's to give
    const std::string title = sheet_->titleOf(who), count = LF("planner.players_fmt", static_cast<int>(ids.size()));
    line.words(title, T::TextPrimary, TextRole::Subheading);
    if (player || group) {
        line.rest(-kBetween * s);
        line.icon("##rename", awlui::icons::Edit, L("planner.rename_tip"), false, [this, who, name = player ? player->name : sheet_->groupSays(who.front())] { askName(who, name); });
    }
    if (ids.size() > 1 && !job && title != count) line.words(count, T::TextMuted);
    if (player) {
        line.menu("##swapwith", L("planner.swap_with"), [this, player] {
            std::vector<const fight_plan::Player*> others;
            for (const fight_plan::Player& one : plan_->players) {
                if (&one != player) others.push_back(&one);
            }
            // Who can do the same comes first
            const auto same = std::ranges::stable_partition(others, [&](const fight_plan::Player* one) { return fight_plan::roleOf(one->spec) == fight_plan::roleOf(player->spec); });
            for (const fight_plan::Player* one : others) {
                if (!others.empty() && !same.empty() && one == same.front() && one != others.front()) awlui::MenuSeparator();
                awlui::PushId(one->id.c_str());
                if (awlui::MenuItem(one->name.c_str())) change(Did::Rename, [&](FightPlan& plan) { fight_plan::swapPeople(plan, player->id, one->id); });
                awlui::PopId();
            }
        });
        if (const Names around = fight_plan::groupAround(*plan_, *sheet_, player->id, t_); around != who) {
            line.button(LF("planner.all_of_fmt", sheet_->titleOf(around).c_str()), [this, around] { pick(Picked::people(around)); });
        }
    }
    const size_t jobIndex = job ? static_cast<size_t>(job - plan_->jobs.data()) : 0;
    if (job) line.add(drawJob(in, jobIndex, false, {}, true), [this, &in, jobIndex](ImVec2 at) { drawJob(in, jobIndex, false, at, false); });

    if (job && job->does == Does::Debuff) lineCrowd(line, job->cast, jobIndex);
    if (job && job->does == Does::Soak) lineRest(line, jobIndex);
    if (job && job->does == Does::Debuff) lineLasts(line, jobIndex);

    if (enemy) lineCharacter(in, line, who.front());
    lineEffects(line, who);
    const auto frame = pickedFrame();
    if (!frame) {
        if (enemy && standsStill(who.front())) {
            line.words(L("planner.stands_here"));
            return;
        }
        line.words(LF(ids.size() > 1 ? "planner.no_frame_fmt" : "planner.no_frame_one_fmt", clockOf(t_).c_str()));
    }
    const fight_plan::Move* move = frame ? &plan_->moves[*frame] : nullptr;
    const SheetFrame* walked = frame ? &sheet_->frame(*frame) : nullptr;

    if (move && move->thrown > 0) {
        lineKnock(line, *frame);
        return;
    }
    if (ids.size() > 1) {
        line.rest(6.0f * s);
        const struct {
            Shape shape;
            awlui::IconFn sign;
            const char* tip;
        } shapes[] = {{Shape::Stack, peopleSign, L("planner.stack")}, {Shape::Spread, spreadSign, L("planner.spread")},
                      {Shape::Line, lineSign, L("planner.line")}, {Shape::Ring, ringSign, L("planner.ring")}};
        for (const auto& one : shapes) {
            const bool now = move && move->places.empty() && move->shape == one.shape;
            line.icon(one.tip, one.sign, one.tip, now, [this, who, now, shape = one.shape, count = ids.size()] {
                if (!now) change(Did::Shape, [&](FightPlan& plan) { fight_plan::setShape(plan.moves[fight_plan::frameFor(plan, *sheet_, who, t_)], shape, count); });
            });
            line.rest(-kBetween * s);
        }
        line.rest(kBetween * s);
        if (move && move->places.empty()) {
            awlui::NumberSpec spec;
            spec.lo = 0;
            spec.hi = 600;
            spec.step = 5;
            spec.tenths = true;
            spec.suffix = L("planner.yards");
            line.number("##size", tenthsOf(move->size), spec, 108.0f * s, [this, index = *frame](int32_t size) {
                change(Did::Shape, [&](FightPlan& plan) { plan.moves[index].size = size / 10.0; }, "size");
            });
        }
    }

    if (move && walked->at < 0.05) line.words(L("planner.from_start"));
    if (move && walked->at >= 0.05) {
        const bool several = ids.size() > 1;
        When when;
        when.id = "##when";
        when.choices = {L(several ? "planner.all_there_by" : "planner.there_by"), L(several ? "planner.set_off_at" : "planner.sets_off_at")};
        when.chosen = move->thereBy ? 0 : 1;
        when.word = when.choices[when.chosen];
        when.moment = move->at;
        when.did = Did::Time;
        when.choose = [this, index = *frame](size_t one) {
            if (change(Did::Arrival, [&](FightPlan& plan) { fight_plan::setThereBy(*sheet_, plan, index, one == 0); })) {
                goToSoon(fight_plan::secondsOf(desk_->plan(), desk_->plan().moves[index].at));
            }
        };
        when.set = [index = *frame](FightPlan& plan, Moment moment) { fight_plan::setMoveTime(plan, index, std::move(moment)); };
        lineWhen(line, std::move(when));
        awlui::NumberSpec seconds;
        seconds.hi = 600;
        seconds.step = 5;
        seconds.tenths = true;
        seconds.suffix = "s";
        if (several) {
            line.words(L("planner.over"));
            line.number("##over", tenthsOf(move->spread), seconds, 92.0f * s, [this, index = *frame](int32_t spread) {
                change(Did::Arrival, [&](FightPlan& plan) { plan.moves[index].spread = spread / 10.0; }, "over");
            });
        }
        lineSpeed(line, *frame);
        const bool goBack = walked->until && move->back;
        // Whoever goes with the boss between steps does that again after this one
        const bool follow = std::ranges::any_of(ids, [&](const std::string& id) {
            const fight_plan::Player* player = fight_plan::playerCalled(*plan_, id);
            return player && plan_->between.contains(fight_plan::roleGroup(*plan_, id));
        });
        // The loose ones only walk when they have to
        const bool loose = follow && std::ranges::none_of(ids, [&](const std::string& id) {
            const auto its = plan_->between.find(fight_plan::playerCalled(*plan_, id) ? fight_plan::roleGroup(*plan_, id) : std::string());
            return its != plan_->between.end() && its->second.is != fight_plan::Between::Is::Loose;
        });
        const char* after = loose ? "planner.then_loose" : follow ? "planner.then_follow" : "planner.then_stay";
        line.menu("##back", L(goBack ? "planner.back_after" : after), [this, index = *frame, back = goBack, after] {
            if (awlui::MenuRadio(L(after), !back) && back) change(Did::Back, [&](FightPlan& plan) { fight_plan::setBack(plan, index, std::nullopt); });
            if (awlui::MenuRadio(L("planner.back_after"), back) && !back) change(Did::Back, [&](FightPlan& plan) { fight_plan::setBack(plan, index, 5.0); });
        });
        if (goBack) {
            seconds.lo = 5;
            seconds.hi = tenthsOf(3600);
            line.number("##after", tenthsOf(*walked->until - walked->at), seconds, 92.0f * s, [this, index = *frame](int32_t after) {
                change(Did::Back, [&](FightPlan& plan) { fight_plan::setBack(plan, index, after / 10.0); }, "back");
            });
        }
    }

    // What doesn't work out
    if (walked && walked->walk.late) {
        const int late = walked->walk.latecomers, all = static_cast<int>(ids.size());
        const std::string there = clockOf(walked->walk.there);
        line.words(all > 1 && late < all ? LF("planner.some_late_fmt", late, all, there.c_str()) : LF("planner.too_far_fmt", there.c_str()), T::Danger);
    }
    if (move) {
        const auto held = fight_plan::heldElsewhere(*plan_, *sheet_, *frame);
        if (held.size() == 1) {
            const Names& other = plan_->moves[held[0].second].who;
            const std::string name = sheet_->titleOf({held[0].first});
            line.words(other == Names{held[0].first} ? LF("planner.away_alone_fmt", name.c_str()) : LF("planner.away_with_fmt", name.c_str(), sheet_->titleOf(other).c_str()), T::Warn);
        } else if (!held.empty()) {
            line.words(LF("planner.away_fmt", static_cast<int>(held.size()), static_cast<int>(ids.size())), T::Warn);
        }
    }
    if (job && sheet_->jobs()[jobIndex].twoPlaces) {
        const SheetJob& one = sheet_->jobs()[jobIndex];
        line.words(LF("planner.also_has_fmt", plan_->players[one.clashPlayer].name.c_str(), sheet_->titleOf({plan_->jobs[one.clashJob].id}).c_str()), T::Warn);
    }

    if (move && move->rough) {
        line.add(16.0f * s, [](ImVec2 at) {
            const float size = awlui::Scale();
            drawRoughSign(awlui::DrawList(), ImVec2(at.x + 8.0f * size, at.y + T::ControlHeight * 0.5f * size), 5.5f * size, T::TextSecondary);
        });
        line.rest(-kBetween * 0.5f * s);
        line.words(L("planner.rough"));
        line.button(L("planner.keep"), [this, index = *frame] { change(Did::Keep, [&](FightPlan& plan) { plan.moves[index].rough = false; }); });
    }
    if (fight_plan::isLoose(who) && ids.size() > 1) line.button(L("planner.name_group"), [this, ids] { askName(ids, {}); });
    if (move && walked->at >= 0.05) line.icon("##remove", awlui::icons::Trash, L("planner.remove_frame"), false, [this] { removePicked(); });
}

// "throws everyone 20 yards away from Boss, landing 1.5 s later"
void PlanView::lineKnock(Sentence& line, size_t frame) {
    const float s = awlui::Scale();
    const fight_plan::Move& move = plan_->moves[frame];
    awlui::NumberSpec yards;
    yards.lo = 10;
    yards.hi = 1000;
    yards.step = 10;
    yards.tenths = true;
    yards.suffix = L("planner.yards");
    line.words(L("planner.throws"));
    line.number("##thrown", tenthsOf(move.thrown), yards, 108.0f * s, [this, frame](int32_t tenths) {
        change(Did::Shape, [&](FightPlan& plan) { plan.moves[frame].thrown = tenths / 10.0; }, "thrown");
    });
    line.words(L("planner.away_from"));
    const fight_plan::Enemy* unit = fight_plan::enemyCalled(*plan_, move.to.unit);
    line.menu("##from_whom", unit ? unit->name : std::string(L("planner.room_middle")), [this, frame, now = move.to.unit] {
        const auto from = [&](const std::string& id) {
            change(Did::Shape, [&](FightPlan& plan) { plan.moves[frame].to = {id, {}}; });
        };
        if (awlui::MenuRadio(L("planner.room_middle"), now.empty()) && !now.empty()) from({});
        for (const fight_plan::Enemy& enemy : plan_->enemies) {
            if (!enemy.boss) continue;
            awlui::PushId(enemy.id.c_str());
            if (awlui::MenuRadio(enemy.name.c_str(), enemy.id == now) && enemy.id != now) from(enemy.id);
            awlui::PopId();
        }
    });
    When when;
    when.id = "##when";
    when.word = L("planner.at");
    when.moment = move.at;
    when.did = Did::Time;
    when.set = [frame](FightPlan& plan, Moment moment) { fight_plan::setMoveTime(plan, frame, std::move(moment)); };
    lineWhen(line, std::move(when));
    const double at = fight_plan::secondsOf(*plan_, move.at), lands = move.until ? fight_plan::secondsOf(*plan_, *move.until) : at + fight_plan::kFlies;
    awlui::NumberSpec seconds;
    seconds.lo = 2;
    seconds.hi = 100;
    seconds.step = 1;
    seconds.tenths = true;
    seconds.suffix = "s";
    line.words(L("planner.in_the_air"));
    line.number("##flies", tenthsOf(lands - at), seconds, 92.0f * s, [this, frame](int32_t tenths) {
        change(Did::Time, [&](FightPlan& plan) {
            fight_plan::Move& knock = plan.moves[frame];
            knock.until = Moment{knock.at.cast, fight_plan::tenth(knock.at.seconds + tenths / 10.0)};
        }, "flies");
    });
    line.icon("##remove", awlui::icons::Trash, L("planner.remove_frame"), false, [this] { removePicked(); });
}

// "in a line from the caster, 6 yards wide, hits whoever is in it except the tanks, hits 3"
void PlanView::lineShape(Sentence& line, const fight_plan::Cast& cast) {
    using Hits = fight_plan::Cast::Hits;
    const float s = awlui::Scale();
    const std::string id = cast.id;
    // Whenever the spell looks like this, it looks like that from now on
    const auto set = [this, was = cast](const auto& edit, const char* more) {
        change(Did::Aim, [&](FightPlan& plan) {
            for (fight_plan::Cast& one : plan.casts) {
                if (one.id == was.id || (one.spell == was.spell && one.targets.size() == was.targets.size() && fight_plan::sameArea(one, was))) edit(one);
            }
        }, more);
    };
    using Goes = fight_plan::Cast::Goes;
    enum { kNone, kFromCaster, kAcross, kCircle, kRays, kCone, kChain, kMiddle };
    const bool circle = cast.radius > 0 && cast.hits != Hits::NotSaid;
    const int now = cast.arc > 0 ? kCone : cast.width > 0 ? (cast.rays > 0 ? kRays : cast.goes == Goes::Chain ? kChain : cast.turns.empty() ? kFromCaster : kAcross) : !circle ? kNone : cast.goes == Goes::Middle ? kMiddle : kCircle;
    const char* choices[] = {L("planner.no_area"), L("planner.line_from_caster"), L("planner.line_across"), L("planner.in_circle"), L("planner.rays"), L("planner.cone"), L("planner.line_chain"), L("planner.circle_between")};
    line.menu("##area", choices[now], [set, now, several = cast.targets.size() > 1, nobody = cast.targets.empty(), choices = std::to_array(choices)] {
        for (int i = 0; i < (several ? 8 : 6); ++i) {
            if (nobody && i != kNone && i != kRays && i != kCone) continue;
            if (!awlui::MenuRadio(choices[i], i == now) || i == now) continue;
            set([i, nobody](fight_plan::Cast& one) {
                const bool round = i == kCircle || i == kMiddle;
                one.goes = i == kChain ? Goes::Chain : i == kMiddle ? Goes::Middle : Goes::Each;
                one.width = i == kNone || i == kCone || round ? 0 : one.width > 0 ? one.width : 6;
                one.turns = i == kAcross ? std::vector<double>{0} : std::vector<double>{};
                one.rays = i == kRays ? 8 : i == kCone && nobody ? 1 : 0;
                one.arc = i == kCone ? 60 : 0;
                if (i == kNone || round) one.spins = 0;
                if (round && one.radius <= 0) one.radius = 8;
                if (i == kNone) {
                    one.spares.clear();
                    one.drifts.reset();
                }
                one.hits = i == kNone ? Hits::NotSaid : one.hits == Hits::NotSaid ? Hits::Inside : one.hits;
            }, nullptr);
        }
    });
    if (now == kNone) return;
    const auto yards = [&](const char* label, double value, int32_t most, double fight_plan::Cast::* field, const char* says) {
        awlui::NumberSpec spec;
        spec.lo = 5;
        spec.hi = most;
        spec.step = 5;
        spec.tenths = true;
        spec.suffix = L("planner.yards");
        line.number(label, tenthsOf(value), spec, 108.0f * s, [set, field, label](int32_t tenths) { set([&](fight_plan::Cast& one) { one.*field = tenths / 10.0; }, label); });
        line.words(says);
    };
    if (now == kCircle || now == kMiddle) {
        yards("##radius", cast.radius, 1000, &fight_plan::Cast::radius, L("planner.around"));
    } else if (now == kCone) {
        awlui::NumberSpec wide;
        wide.lo = 5;
        wide.hi = 360;
        wide.step = 5;
        wide.suffix = "\xC2\xB0";
        line.number("##arc", static_cast<int32_t>(std::lround(cast.arc)), wide, 92.0f * s, [set](int32_t arc) { set([&](fight_plan::Cast& one) { one.arc = arc; }, "arc"); });
        line.words(L("planner.wide"));
        yards("##length", cast.length > 0 ? cast.length : fight_plan::kWholeRoom, 2000, &fight_plan::Cast::length, L("planner.long"));
    } else {
        yards("##width", cast.width, 2000, &fight_plan::Cast::width, L("planner.wide"));
        if (now != kChain) yards("##length", cast.length > 0 ? cast.length : fight_plan::kWholeRoom, 2000, &fight_plan::Cast::length, L("planner.long"));
    }
    if (now == kRays || (now == kCone && cast.rays > 0)) {
        awlui::NumberSpec count;
        count.lo = 1;
        count.hi = 24;
        line.number("##rays", static_cast<int32_t>(cast.rays), count, 76.0f * s, [set](int32_t rays) { set([&](fight_plan::Cast& one) { one.rays = static_cast<uint32_t>(rays); }, "rays"); });
        line.words(L("planner.rays_first"));
        awlui::NumberSpec degrees;
        degrees.lo = 0;
        degrees.hi = 359;
        degrees.step = 5;
        degrees.suffix = "\xC2\xB0";
        // Each cast its own way: a new pattern every time
        line.number("##first", static_cast<int32_t>(std::lround(cast.turns.empty() ? 0 : cast.turns[0])), degrees, 92.0f * s, [this, id](int32_t turn) {
            change(Did::Aim, [&](FightPlan& plan) { std::ranges::find(plan.casts, id, &fight_plan::Cast::id)->turns = turn == 0 ? std::vector<double>{} : std::vector<double>{static_cast<double>(turn)}; }, "turn");
        });
    }
    // Each target its own way
    if (now == kAcross) line.words(L("planner.turned"));
    for (size_t i = 0; now == kAcross && i < cast.targets.size() && i < 6; ++i) {
        awlui::NumberSpec degrees;
        degrees.lo = 0;
        degrees.hi = 180;
        degrees.step = 5;
        degrees.suffix = "\xC2\xB0";
        line.number(("##turn" + std::to_string(i)).c_str(), static_cast<int32_t>(std::lround(cast.turns[i % cast.turns.size()])), degrees, 92.0f * s, [this, id, i, count = cast.targets.size()](int32_t turn) {
            change(Did::Aim, [&](FightPlan& plan) {
                fight_plan::Cast& one = *std::ranges::find(plan.casts, id, &fight_plan::Cast::id);
                const std::vector<double> before = one.turns;
                for (size_t k = before.size(); k < count; ++k) one.turns.push_back(before[k % before.size()]);
                one.turns[i] = turn;
            }, "turn");
        });
    }
    if (now != kCircle && now != kMiddle && now != kChain && cast.shows > 0) {
        awlui::NumberSpec degrees;
        degrees.lo = -720;
        degrees.hi = 720;
        degrees.step = 15;
        degrees.suffix = "\xC2\xB0";
        line.words(L("planner.spins"));
        line.number("##spins", static_cast<int32_t>(std::lround(cast.spins)), degrees, 100.0f * s, [set](int32_t turn) { set([&](fight_plan::Cast& one) { one.spins = turn; }, "spins"); });
    }
    const bool outside = cast.hits == Hits::Outside;
    line.menu("##hits", L(outside ? "planner.hits_outside" : "planner.hits_inside"), [set, outside] {
        if (awlui::MenuRadio(L("planner.hits_inside"), !outside) && outside) set([](fight_plan::Cast& one) { one.hits = Hits::Inside; }, nullptr);
        if (awlui::MenuRadio(L("planner.hits_outside"), outside) && !outside) set([](fight_plan::Cast& one) { one.hits = Hits::Outside; }, nullptr);
    });
    line.words(L("planner.except"));
    line.menu("##spares", cast.spares.empty() ? L("planner.nobody") : sheet_->titleOf(cast.spares).c_str(), [this, set, id, spares = cast.spares, begins = fight_plan::secondsOf(*plan_, cast.at)] {
        Names groups{"tanks", "healers", "melee", "ranged"};
        for (const std::string& group : fight_plan::groupsOf(*plan_)) {
            if (!std::ranges::contains(groups, group)) groups.push_back(group);
        }
        for (const std::string& group : groups) {
            const bool on = std::ranges::contains(spares, group);
            if (!awlui::MenuItem({.label = sheet_->groupName(group).c_str(), .checked = on, .keepOpen = true})) continue;
            set([&](fight_plan::Cast& one) {
                if (on) std::erase(one.spares, group);
                else one.spares.push_back(group);
            }, nullptr);
        }
        // Somebody in particular is only left out of this one
        const auto just = [&](const std::string& name, const char* label) {
            const bool on = std::ranges::contains(spares, name);
            awlui::PushId(name.c_str());
            if (awlui::MenuItem({.label = label, .checked = on, .keepOpen = true})) {
                change(Did::Aim, [&](FightPlan& plan) {
                    auto& now = std::ranges::find(plan.casts, id, &fight_plan::Cast::id)->spares;
                    if (on) std::erase(now, name);
                    else now.push_back(name);
                });
            }
            awlui::PopId();
        };
        // Whoever has just been given something, which this may be about
        bool any = false;
        for (const fight_plan::Job& job : plan_->jobs) {
            const fight_plan::Cast* its = fight_plan::castCalled(*plan_, job.cast);
            if (!its || !fight_plan::atPeople(job.does) || std::abs(fight_plan::secondsOf(*plan_, its->at) - begins) > kJustNow) continue;
            if (!std::exchange(any, true)) awlui::MenuSeparator();
            just(job.id, sheet_->titleOf({job.id}).c_str());
        }
        awlui::MenuSeparator();
        if (awlui::BeginSubMenu(L("planner.somebody_in_particular"))) {
            for (const fight_plan::Player& player : plan_->players) just(player.id, player.name.c_str());
            awlui::EndSubMenu();
        }
    });
    if (!cast.targets.empty() && cast.targets.front().unit.empty() && cast.shows > 0) {
        line.menu("##drifts", L(cast.drifts ? "planner.drifts" : "planner.stays_put"), [this, id, drifts = cast.drifts.has_value()] {
            if (awlui::MenuRadio(L("planner.stays_put"), !drifts) && drifts) change(Did::Aim, [&](FightPlan& plan) { std::ranges::find(plan.casts, id, &fight_plan::Cast::id)->drifts.reset(); });
            if (awlui::MenuRadio(L("planner.drifts"), drifts)) {
                aim_ = Aim::Drift;
                aimAt_ = id;
            }
        });
    }
}

// "can't soak again for 30 s, Aldric had soak 1 too short before"
void PlanView::lineRest(Sentence& line, size_t index) {
    const SheetJob& job = sheet_->jobs()[index];
    const double rest = job.job->rest;
    Names ids;
    for (const size_t one : sheet_->alike(index)) ids.push_back(plan_->jobs[one].id);
    const auto set = [this, ids](double seconds, const char* more) {
        change(Did::Jobs, [&](FightPlan& plan) {
            for (const std::string& id : ids) std::ranges::find(plan.jobs, id, &fight_plan::Job::id)->rest = seconds;
        }, more);
    };
    line.menu("##rest", L(rest > 0 ? "planner.rest_for" : "planner.rest_none"), [set, rest] {
        if (awlui::MenuRadio(L("planner.rest_none"), rest <= 0) && rest > 0) set(0, nullptr);
        if (awlui::MenuRadio(L("planner.rest_for"), rest > 0) && rest <= 0) set(30, nullptr);
    });
    if (rest <= 0) return;
    awlui::NumberSpec spec;
    spec.lo = 1;
    spec.hi = 600;
    spec.step = 5;
    spec.suffix = "s";
    line.number("##seconds", static_cast<int32_t>(std::lround(rest)), spec, 92.0f * awlui::Scale(), [set](int32_t seconds) { set(seconds, "rest"); });
    if (job.tooSoon) line.words(LF("planner.too_soon_fmt", plan_->players[job.tiredPlayer].name.c_str(), sheet_->titleOf({plan_->jobs[*job.tooSoon].id}).c_str()), T::Warn);
}

// How long a debuff has been on them when it goes off
void PlanView::lineLasts(Sentence& line, size_t index) {
    Names ids;
    for (const size_t one : sheet_->alike(index)) ids.push_back(plan_->jobs[one].id);
    awlui::NumberSpec seconds;
    seconds.hi = 6000;
    seconds.step = 5;
    seconds.tenths = true;
    seconds.suffix = "s";
    line.words(L("planner.debuff_lasts"));
    line.number("##debufflasts", tenthsOf(plan_->jobs[index].lasts), seconds, 92.0f * awlui::Scale(), [this, ids](int32_t tenths) {
        change(Did::Jobs, [&](FightPlan& plan) {
            for (const std::string& id : ids) std::ranges::find(plan.jobs, id, &fight_plan::Job::id)->lasts = tenths / 10.0;
        }, "lasts");
    });
}

// "alone, or at least 8 together, within 6 yards, 2 wrong groups"
void PlanView::lineCrowd(Sentence& line, const std::string& cast, std::optional<size_t> job) {
    using fight_plan::Crowd;
    const float s = awlui::Scale();
    const Crowd now = job ? plan_->jobs[*job].crowd : std::ranges::find(plan_->casts, cast, &fight_plan::Cast::id)->crowd;
    // The same whenever the spell is cast
    Names ids;
    if (job) {
        for (const size_t one : sheet_->alike(*job)) ids.push_back(plan_->jobs[one].id);
    } else {
        const uint32_t spell = std::ranges::find(plan_->casts, cast, &fight_plan::Cast::id)->spell;
        for (const fight_plan::Cast& one : plan_->casts) {
            if (one.id == cast || (spell != 0 && one.spell == spell && one.crowd == now)) ids.push_back(one.id);
        }
    }
    const auto set = [this, ids, of = job.has_value()](const Crowd& crowd, const char* more) {
        change(Did::Crowd, [&](FightPlan& plan) {
            for (const std::string& id : ids) {
                if (of) std::ranges::find(plan.jobs, id, &fight_plan::Job::id)->crowd = crowd;
                else std::ranges::find(plan.casts, id, &fight_plan::Cast::id)->crowd = crowd;
            }
        }, more);
    };
    enum { kAny, kAlone, kBig, kEither, kFromTo };
    static constexpr Crowd::Size kOne{1, 1};
    const std::vector<Crowd::Size>& sizes = now.sizes;
    const int is = sizes.empty() ? kAny : sizes.size() == 2 && sizes[0] == kOne && sizes[1].most == 0 ? kEither : sizes.size() > 1 ? -1 : sizes[0] == kOne ? kAlone : sizes[0].most == 0 ? kBig : kFromTo;
    const char* choices[] = {L("planner.crowd_any"), L("planner.crowd_alone"), L("planner.crowd_big"), L("planner.crowd_either"), L("planner.crowd_between")};
    line.menu("##crowd", is < 0 ? L("planner.crowd_other") : choices[is], [set, is, now, choices = std::to_array(choices)] {
        for (int i = 0; i < 5; ++i) {
            if (!awlui::MenuRadio(choices[i], i == is) || i == is) continue;
            Crowd crowd{.within = now.within};
            if (i == kAlone || i == kEither) crowd.sizes.push_back(kOne);
            if (i == kBig || i == kEither) crowd.sizes.push_back({8, 0});
            if (i == kFromTo) crowd.sizes.push_back({2, 3});
            set(crowd, nullptr);
        }
    });
    if (is == kAny) return;
    const auto people = [&](const char* label, uint32_t value, uint32_t least, uint32_t most, auto put) {
        awlui::NumberSpec spec;
        spec.lo = static_cast<int32_t>(least);
        spec.hi = static_cast<int32_t>(most);
        line.number(label, static_cast<int32_t>(value), spec, 76.0f * s, [set, now, put, label](int32_t count) {
            Crowd crowd = now;
            put(crowd.sizes.back(), static_cast<uint32_t>(count));
            set(crowd, label);
        });
    };
    if (is == kBig || is == kEither) people("##least", sizes.back().fewest, 2, 40, [](Crowd::Size& size, uint32_t count) { size.fewest = count; });
    if (is == kFromTo) {
        people("##fewest", sizes[0].fewest, 1, sizes[0].most, [](Crowd::Size& size, uint32_t count) { size.fewest = count; });
        line.words(L("planner.crowd_to"));
        people("##most", sizes[0].most, (std::max)(2u, sizes[0].fewest), 40, [](Crowd::Size& size, uint32_t count) { size.most = count; });
    }
    line.words(L("planner.crowd_within"));
    awlui::NumberSpec yards;
    yards.lo = 5;
    yards.hi = 1000;
    yards.step = 5;
    yards.tenths = true;
    yards.suffix = L("planner.yards");
    line.number("##within", tenthsOf(now.within), yards, 108.0f * s, [set, now](int32_t tenths) {
        Crowd crowd = now;
        crowd.within = tenths / 10.0;
        set(crowd, "within");
    });
    int wrong = 0;
    for (const fight_plan::CrowdCheck& check : fight_plan::crowdChecks(*plan_, *sheet_)) {
        const bool mine = job ? std::ranges::contains(check.jobs, *job) : check.jobs.empty() && sheet_->casts()[check.cast].cast->id == cast;
        if (mine) wrong += static_cast<int>(std::ranges::count(fight_plan::huddlesOf(*plan_, *sheet_, check, check.due), false, &fight_plan::Huddle::right));
    }
    if (wrong > 0) line.words(LF(wrong == 1 ? "planner.crowd_wrong_one" : "planner.crowd_wrong_fmt", wrong), T::Danger);
}

void PlanView::lineCast(const Inputs& in, Sentence& line) {
    const float s = awlui::Scale();
    const auto it = std::ranges::find_if(sheet_->casts(), [&](const SheetCast& c) { return c.cast->id == picked_.who.front(); });
    if (it == sheet_->casts().end()) return;
    const fight_plan::Cast& cast = *it->cast;
    const std::string id = cast.id;
    line.add(24.0f * s, [&in, spell = cast.spell](ImVec2 at) {
        const float side = 24.0f * awlui::Scale(), top = at.y + (T::ControlHeight * awlui::Scale() - side) * 0.5f;
        if (in.icons) awlui::DrawImage(in.icons->getSpellIcon(spell), ImVec2(at.x, top), ImVec2(at.x + side, top + side));
    });
    line.words(it->title, T::TextPrimary, TextRole::Subheading);
    if (moreOfCast_) {
        line.rest(-kBetween * s);
        line.icon("##rename", awlui::icons::Edit, L("planner.rename_tip"), false, [this, id, name = it->name] { askName({id}, name); });
    }
    When when;
    when.id = "##begins";
    when.word = L("planner.begins_at");
    when.moment = cast.at;
    when.cast = id;
    when.did = Did::MoveCast;
    when.set = [id](FightPlan& plan, Moment moment) { fight_plan::moveCast(plan, id, std::move(moment)); };
    lineWhen(line, std::move(when));
    if (const auto hits = fight_plan::hitBy(*plan_, *sheet_, static_cast<size_t>(it - sheet_->casts().begin())); !hits.empty()) {
        Names who;
        for (const size_t p : hits) who.push_back(plan_->players[p].id);
        line.menu("##hit", LF("planner.hits_fmt", static_cast<int>(hits.size())), [this, id, who] {
            if (awlui::MenuItem(L("planner.hit_clear"), nullptr, true, L("planner.hit_clear_tip"))) {
                change(Did::Move, [&](FightPlan& plan) { fight_plan::moveClear(plan, id); });
            }
            if (awlui::MenuItem(L("planner.hit_pick"), nullptr, true, L("planner.hit_pick_tip"))) pick(Picked::people(who));
        });
    }
    // Most casts need nothing of the rest
    const auto end = [&] {
        line.button(L(moreOfCast_ ? "planner.less" : "planner.more"), [this] { moreOfCast_ = !moreOfCast_; });
        line.icon("##remove", awlui::icons::Trash, L("planner.remove_cast"), false, [this] { removePicked(); });
    };
    if (!moreOfCast_ && whoOpen_) {
        end();
        return;
    }

    // Who casts it
    const fight_plan::Enemy* by = fight_plan::enemyCalled(*plan_, cast.by);
    line.words(L("planner.from"));
    line.menu("##by", by && !by->boss && by->from.cast == id && fight_plan::isForItsCast(*plan_, *by) ? std::string(L("planner.a_copy")) : by ? by->name : std::string("?"), [this, &in, id, now = cast.by, begins = fight_plan::secondsOf(*plan_, cast.at), seconds = cast.seconds] {
        for (const fight_plan::Enemy& enemy : plan_->enemies) {
            const bool copy = !enemy.boss && fight_plan::isForItsCast(*plan_, enemy);
            if (enemy.id != now && (copy || !fight_plan::isThereAt(*plan_, enemy, begins))) continue;       // the copy of another cast, or gone
            awlui::PushId(enemy.id.c_str());
            if (awlui::MenuRadio(copy ? L("planner.a_copy") : enemy.name.c_str(), enemy.id == now) && enemy.id != now) {
                change(Did::Caster, [&](FightPlan& plan) { fight_plan::castBy(plan, id, enemy.id); });
            }
            awlui::PopId();
        }
        awlui::MenuSeparator();
        if (awlui::MenuItem(L("planner.new_copy"), nullptr, true, L("planner.new_copy_tip"))) {
            aim_ = Aim::Copy;
            aimAt_ = id;
        }
        if (awlui::BeginSubMenu(L("planner.bring_in"))) {
            characterRows(in, [&](const fight_plan::Character& one) {
                change(Did::Caster, [&](FightPlan& plan) { fight_plan::castBy(plan, id, fight_plan::whoDoes(plan, one, begins, seconds)); });
            });
            awlui::EndSubMenu();
        }
    });

    // Which piece of it: the cone it warns with, or what it leaves on the floor
    if (const BossBook::Words* words = book_ ? book_->wordsFor(cast.spell, it->name) : nullptr; words && !words->looks.empty()) {
        const auto piece = std::ranges::find(words->looks, cast.spell, &BossBook::Words::Look::spell);
        const auto called = [words](size_t i) {
            const BossBook::Words::Look& look = words->looks[i];
            return look.name == words->name ? LF("planner.piece_fmt", static_cast<int>(i) + 1) : look.name;
        };
        line.menu("##looks", piece == words->looks.end() ? std::string(L("planner.whole_spell")) : called(static_cast<size_t>(piece - words->looks.begin())), [this, id, words, called, now = cast.spell, whole = piece == words->looks.end()] {
            const auto look = [&](const char* label, bool on, uint32_t spell) {
                if (awlui::MenuRadio(label, on) && !on) change(Did::Aim, [&](FightPlan& plan) { std::ranges::find(plan.casts, id, &fight_plan::Cast::id)->spell = spell; });
            };
            look(L("planner.whole_spell"), whole, words->spell);
            awlui::MenuSeparator();
            for (size_t i = 0; i < words->looks.size(); ++i) look(called(i).c_str(), words->looks[i].spell == now, words->looks[i].spell);
        });
    }

    // At whom: somebody, a spot, or nobody
    const bool floor = std::ranges::any_of(cast.targets, [](const fight_plan::Place& target) { return target.unit.empty(); });
    const fight_plan::Enemy* at = cast.targets.empty() ? nullptr : fight_plan::enemyCalled(*plan_, cast.targets.front().unit);
    const bool people = !cast.targets.empty() && !floor && !at;
    line.words(L("planner.at"));
    line.menu("##aim", at ? at->name : std::string(L(floor ? "planner.the_floor" : people ? "planner.somebody" : "planner.everybody_small")), [this, id, floor, people, none = cast.targets.empty(), targets = cast.targets, begins = fight_plan::secondsOf(*plan_, cast.at)] {
        if (awlui::MenuRadio(L("planner.somebody"), people) && !people) {
            change(Did::Aim, [&](FightPlan& plan) {
                fight_plan::aimAtNobody(plan, id);
                fight_plan::addSlot(plan, id, Does::Debuff);
            });
        }
        if (awlui::MenuRadio(L("planner.the_floor"), floor)) {
            aim_ = Aim::Target;
            aimAt_ = id;
        }
        if (floor && awlui::MenuItem(L("planner.one_more_spot"))) {
            aim_ = Aim::OneMore;
            aimAt_ = id;
        }
        if (awlui::MenuRadio(L("planner.everybody_small"), none) && !none) change(Did::Aim, [&](FightPlan& plan) { fight_plan::aimAtNobody(plan, id); });
        awlui::MenuSeparator();
        for (const fight_plan::Enemy& enemy : plan_->enemies) {
            const bool on = std::ranges::contains(targets, enemy.id, &fight_plan::Place::unit);
            if (!on && !fight_plan::isThereAt(*plan_, enemy, begins)) continue;
            awlui::PushId(enemy.id.c_str());
            if (awlui::MenuItem({.label = enemy.name.c_str(), .checked = on, .keepOpen = true})) change(Did::Aim, [&](FightPlan& plan) { fight_plan::aimAtEnemy(plan, id, enemy.id); });
            awlui::PopId();
        }
    });
    // What it brings, one kind after the other
    std::vector<size_t> jobs;
    for (const fight_plan::SheetAbility& ability : sheet_->abilities()) {
        for (const fight_plan::SheetTurn& turn : ability.turns) {
            std::ranges::copy_if(turn.jobs, std::back_inserter(jobs), [&](size_t job) { return sheet_->jobs()[job].job->cast == id; });
        }
    }
    std::string kind;
    // The panel says it when that is open
    for (const size_t job : whoOpen_ ? std::vector<size_t>() : jobs) {
        if (const std::string title = sheet_->jobs()[job].job->does == Does::Other ? std::string() : sheet_->kindTitle(job); title != kind) {
            kind = title;
            if (!kind.empty()) {
                line.words(kind);
                line.lead();
            }
        }
        line.add(drawJob(in, job, true, {}, true), [this, &in, job](ImVec2 at) {
            awlui::PushId(static_cast<int>(job));
            drawJob(in, job, true, at, false);
            awlui::PopId();
        });
    }
    if (people && jobs.empty()) {
        Names units;
        for (const fight_plan::Place& target : cast.targets) units.push_back(target.unit);
        line.words(sheet_->titleOf(units), T::TextPrimary);
    }
    lineShape(line, cast);
    // Unless its debuffs say with how many they have to be
    if (!cast.crowd.sizes.empty() || std::ranges::none_of(jobs, [&](size_t job) { return !sheet_->jobs()[job].job->crowd.sizes.empty(); })) lineCrowd(line, id, std::nullopt);
    if (!whoOpen_) line.menu("##bring", L("planner.add_place"), [this, id] { bringRows(id);});

    awlui::NumberSpec seconds;
    seconds.step = 5;
    seconds.tenths = true;
    seconds.suffix = "s";
    line.words(L("planner.casts_for"));
    seconds.hi = 1200;
    line.number("##lasts", tenthsOf(cast.seconds), seconds, 92.0f * s, [this, id](int32_t tenths) {
        change(Did::CastLength, [&](FightPlan& plan) { fight_plan::setCastSeconds(plan, id, tenths / 10.0); }, "lasts");
    });
    line.words(L("planner.stays_for"));
    seconds.hi = tenthsOf(3600);
    line.number("##shows", tenthsOf(cast.shows), seconds, 92.0f * s, [this, id](int32_t tenths) {
        change(Did::CastLength, [&](FightPlan& plan) { std::ranges::find(plan.casts, id, &fight_plan::Cast::id)->shows = tenths / 10.0; }, "shows");
    });
    end();
}

void PlanView::lineDeath(Sentence& line) {
    const float s = awlui::Scale();
    const std::string who = picked_.who.front();
    const auto death = std::ranges::find(plan_->deaths, who, &fight_plan::Death::who);
    if (death == plan_->deaths.end()) return;
    const auto one = [who](FightPlan& plan) -> fight_plan::Death& { return *std::ranges::find(plan.deaths, who, &fight_plan::Death::who); };
    line.words(sheet_->titleOf({who}), T::TextPrimary, TextRole::Subheading);
    When when;
    when.id = "##dies";
    when.word = L("planner.dies_at");
    when.moment = death->at;
    when.did = Did::Death;
    when.set = [one](FightPlan& plan, Moment moment) { one(plan).at = std::move(moment); };
    lineWhen(line, std::move(when));
    const double at = fight_plan::secondsOf(*plan_, death->at);
    line.menu("##up", L(death->back ? "planner.up_after" : "planner.stays_dead"), [this, one, up = death->back.has_value()] {
        if (awlui::MenuRadio(L("planner.stays_dead"), !up) && up) change(Did::Death, [&](FightPlan& plan) { one(plan).back.reset(); });
        if (awlui::MenuRadio(L("planner.up_after"), up) && !up) {
            change(Did::Death, [&](FightPlan& plan) { one(plan).back = Moment{one(plan).at.cast, fight_plan::tenth(one(plan).at.seconds + 5)}; });
        }
    });
    if (death->back) {
        awlui::NumberSpec seconds;
        seconds.lo = 5;
        seconds.hi = tenthsOf(3600);
        seconds.step = 5;
        seconds.tenths = true;
        seconds.suffix = "s";
        line.number("##after", tenthsOf(fight_plan::secondsOf(*plan_, *death->back) - at), seconds, 92.0f * s, [this, one](int32_t after) {
            change(Did::Death, [&](FightPlan& plan) { one(plan).back = Moment{one(plan).at.cast, fight_plan::tenth(one(plan).at.seconds + after / 10.0)}; }, "up");
        });
    }
    line.icon("##remove", awlui::icons::Trash, L("planner.does_not_die"), false, [this] { removePicked(); });
}

void PlanView::lineMarker(Sentence& line) {
    const size_t index = picked_.markerIndex();
    if (index >= plan_->markers.size()) return;
    const fight_plan::WorldMarker& marker = plan_->markers[index];
    line.words(markerName(marker.is), T::TextPrimary, TextRole::Subheading);
    When from;
    from.id = "##from_when";
    from.word = L("planner.marker_from");
    from.moment = marker.at;
    from.did = Did::Marker;
    from.follow = false;
    from.set = [index](FightPlan& plan, Moment moment) { plan.markers[index].at = std::move(moment); };
    lineWhen(line, std::move(from));
    if (!marker.until) {
        line.button(L("planner.marker_stays"), [this, index] {
            const double later = (std::max)(t_, fight_plan::secondsOf(*plan_, plan_->markers[index].at) + 5);
            change(Did::Marker, [&](FightPlan& plan) { plan.markers[index].until = Moment{{}, fight_plan::tenth(later)}; });
        });
    } else {
        When until;
        until.id = "##until_when";
        until.word = L("planner.marker_until");
        until.moment = *marker.until;
        until.did = Did::Marker;
        until.follow = false;
        until.choices = {L("planner.marker_until"), L("planner.marker_stays")};
        until.choose = [this, index](size_t) { change(Did::Marker, [&](FightPlan& plan) { plan.markers[index].until.reset(); }); };
        until.set = [index](FightPlan& plan, Moment moment) { plan.markers[index].until = std::move(moment); };
        lineWhen(line, std::move(until));
    }
    line.icon("##remove", awlui::icons::Trash, L("planner.remove_marker"), false, [this] { removePicked(); });
}

// What can be done with an assignment as a whole
void PlanView::lineAssignment(Sentence& line, const Names& jobs, bool alone) {
    const fight_plan::Job& first = *fight_plan::jobCalled(*plan_, jobs.front());
    const fight_plan::Cast* cast = fight_plan::castCalled(*plan_, first.cast);
    if (alone) {
        const auto same = std::ranges::find_if(sheet_->casts(), [&](const SheetCast& c) { return c.cast->id == first.cast; });
        line.words(same != sheet_->casts().end() ? same->title : sheet_->titleOf(jobs), T::TextPrimary, TextRole::Subheading);
        line.words(LF("planner.spots_fmt", static_cast<int>(jobs.size()), static_cast<int>(pickedIds().size())), T::TextMuted);
    }
    if (std::ranges::any_of(jobs, [&](const std::string& id) { return fight_plan::jobCalled(*plan_, id)->does == fight_plan::Does::Soak || fight_plan::jobCalled(*plan_, id)->does == fight_plan::Does::Bait; })) {
        line.button(L("planner.give_free"), [this, jobs] { change(Did::Jobs, [&](FightPlan& plan) { fight_plan::giveToFree(plan, *sheet_, jobs); }); });
    }
    if (cast && jobs.size() == 1) line.button(L("planner.its_cast"), [this, id = cast->id] {
        pick(Picked::cast(id));
        moreOfCast_ = true;
    });
    line.button(L("planner.copy"), [this] { copyPicked(); });
    if (clip_ && cast && clip_->cast && fight_plan::castFor(*plan_, *clip_, picked_, t_) == cast->id) line.button(L("planner.paste_here"), [this] { pasteThere(); });
}

void PlanView::lineRepeat(const Inputs&, Sentence& line) {
    const float s = awlui::Scale();
    fight_plan::Stretch& stretch = *repeat_;
    const fight_plan::InStretch part = fight_plan::inStretch(*plan_, *sheet_, stretch.from, stretch.to);
    line.words(L("planner.repeat_from"), T::TextPrimary, TextRole::Subheading);
    awlui::NumberSpec clock;
    clock.hi = msOf(plan_->seconds);
    clock.clock = clock.tenths = true;
    // The next one begins when this one ends, until somebody says otherwise
    const auto resize = [this](double from, double to) {
        const bool fits = std::abs(repeat_->every - (repeat_->to - repeat_->from)) < 0.05;
        repeat_->from = from;
        repeat_->to = to;
        if (fits || repeat_->every < 0.5) repeat_->every = to - from;
    };
    line.number("##from", msOf(stretch.from), clock, 112.0f * s, [this, resize](int32_t ms) { resize((std::min)(ms / 1000.0, repeat_->to - 1), repeat_->to); });
    line.words(L("planner.repeat_to"));
    line.number("##to", msOf(stretch.to), clock, 112.0f * s, [this, resize](int32_t ms) { resize(repeat_->from, (std::max)(ms / 1000.0, repeat_->from + 1)); });
    const int casts = static_cast<int>(part.casts.size()), frames = static_cast<int>(part.moves.size());
    line.words(LF("planner.repeat_with_fmt", casts == 1 ? L("planner.one_cast") : LF("planner.casts_fmt", casts).c_str(),
                  frames == 1 ? L("planner.one_frame") : LF("planner.frames_fmt", frames).c_str()));
    std::string home;
    for (const fight_plan::Move& move : part.home) home += (home.empty() ? "" : ", ") + sheet_->titleOf(move.who);
    line.words(L("planner.repeat_every"));
    awlui::NumberSpec seconds;
    seconds.lo = 5;
    seconds.hi = tenthsOf(3600);
    seconds.step = 5;
    seconds.tenths = true;
    seconds.suffix = "s";
    line.number("##every", tenthsOf(stretch.every), seconds, 104.0f * s, [this](int32_t tenths) { repeat_->every = tenths / 10.0; });
    awlui::NumberSpec times;
    times.lo = 1;
    times.hi = 20;
    line.number("##times", stretch.times, times, 80.0f * s, [this](int32_t count) { repeat_->times = count; });
    line.words(L(stretch.times == 1 ? "planner.repeat_time" : "planner.repeat_times"));
    if (!home.empty()) line.words(LF("planner.repeat_home_fmt", home.c_str()), T::TextMuted);
    const bool anything = !part.casts.empty() || !part.moves.empty();
    const char* go = L("planner.repeat");
    line.add(awlui::ButtonWidth(go, awlui::ButtonSize::Md, false, false, awlui::ButtonVariant::Primary), [this, go, anything](ImVec2 at) {
        awlui::MoveTo(at);
        awlui::BeginDisabled(!anything);
        const bool pressed = awlui::Button(go, awlui::ButtonVariant::Primary);
        awlui::EndDisabled();
        if (!pressed) return;
        const fight_plan::Stretch wanted = *repeat_;
        change(Did::Repeat, [&](FightPlan& plan) { fight_plan::repeat(plan, *sheet_, wanted); });
        repeat_.reset();
    });
    line.button(L("common.cancel"), [this] { repeat_.reset(); });
}

}  // namespace planner
