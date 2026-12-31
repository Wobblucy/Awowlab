// Who else is in the fight, on an open plan: bringing somebody in, and what the line over the timeline says of one who is
// there, with everything in it that can be changed
#include "Planner/PlanView.h"
#include "Planner/Sentence.h"
#include "AwlUI/Components.h"
#include "AwlUI/Fields.h"
#include "AwlUI/Format.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Widgets.h"
#include "Core/LocalizationManager.h"
#include "Core/Plan/PlanCharacters.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

using fight_plan::Character;
using fight_plan::Enemy;
using fight_plan::FightPlan;
using fight_plan::Moment;

namespace planner {

namespace {

namespace T = awlui::theme;

constexpr double kEffectLasts = 10;      // seconds, until somebody says how long
constexpr double kGoesAfter = 30;        // the same, for when they are gone

std::string yardsText(double yards) {
    char text[16];
    std::snprintf(text, sizeof(text), "%g", yards);
    return text;
}

const char* kindWord(Character::Is is) {
    return L(is == Character::Is::Boss ? "planner.is_boss" : is == Character::Is::Friend ? "planner.is_friend" : "planner.is_enemy");
}

}  // namespace

// Everybody the boss's data knows, and one it doesn't
void PlanView::characterRows(const Inputs& in, const std::function<void(const Character&)>& chosen) {
    readBook(in);
    int number = 0;
    for (const Character& one : book_->characters) {
        if (one.theBoss && one.body != 0) continue;      // another look of the boss, which it can be given
        awlui::PushId(++number);
        if (awlui::MenuItem({.label = one.name.c_str(), .figure = one.theBoss ? nullptr : kindWord(one.is)})) chosen(one);
        awlui::PopId();
    }
    if (number > 0) awlui::MenuSeparator();
    if (awlui::MenuItem(L("planner.somebody_else"))) chosen(Character{.name = L("planner.somebody_new")});
}

void PlanView::bringRows(const Inputs& in, Spot spot) {
    characterRows(in, [&](const Character& one) {
        Names made;
        const Moment from{{}, fight_plan::tenth(t_)};
        if (!change(Did::Character, [&](FightPlan& plan) { made = fight_plan::bringIn(plan, one, from, spot); }) || made.empty()) return;
        pick(Picked::people(made));
        if (one.name == L("planner.somebody_new")) askName(made, one.name);
    });
}

const char* PlanView::lookOf(uint32_t body) const {
    if (const auto known = std::ranges::find(bodies_, body, &BodyChoice::body); known != bodies_.end()) return known->name.c_str();
    if (book_) {
        const auto known = std::ranges::find(book_->characters, body, &Character::body);
        if (body != 0 && known != book_->characters.end()) return known->name.c_str();
    }
    return nullptr;
}

void PlanView::lookRows(const std::string& id) {
    const auto look = [&](uint32_t body) { change(Did::Body, [&](FightPlan& plan) { fight_plan::looksLike(plan, id, body, t_); }); };
    if (!bodies_.empty()) {
        for (const BodyChoice& one : bodies_) {
            const std::string yards = LF("planner.body_tall_fmt", static_cast<int>(std::lround(one.height)));
            awlui::PushId(static_cast<int>(one.body));
            if (awlui::MenuItem({.label = one.name.c_str(), .figure = yards.c_str()})) look(one.body);
            awlui::PopId();
        }
        return;
    }
    if (!book_) return;
    for (const Character& one : book_->characters) {
        if (one.body == 0) continue;
        awlui::PushId(static_cast<int>(one.body));
        if (awlui::MenuItem(one.name.c_str())) look(one.body);
        awlui::PopId();
    }
}

// "Queen Ansurek, a boss, looks like Queen Ansurek, comes at 1:47, leaves at 2:24, health at 2:10 40%"
void PlanView::lineCharacter(const Inputs& in, Sentence& line, const std::string& id) {
    readBook(in);
    const float s = awlui::Scale();
    const Enemy& enemy = *fight_plan::enemyCalled(*plan_, id);
    line.rest(-8.0f * s);
    line.icon("##rename", awlui::icons::Edit, L("planner.rename_tip"), false, [this, id, name = enemy.name] { askName({id}, name); });
    const Character::Is is = fight_plan::kindOf(enemy);
    line.menu("##kind", kindWord(is), [this, id, is] {
        for (const Character::Is one : {Character::Is::Boss, Character::Is::Enemy, Character::Is::Friend}) {
            const bool can = one == Character::Is::Boss || fight_plan::canRemove(*plan_, id);
            if (can && awlui::MenuRadio(kindWord(one), one == is) && one != is) change(Did::Character, [&](FightPlan& plan) { fight_plan::setKind(plan, id, one); });
        }
    });
    uint32_t body = 0;
    for (const fight_plan::EnemyBody& one : enemy.bodies) {
        if (fight_plan::secondsOf(*plan_, one.from) <= t_ + 0.05) body = one.body;
    }
    const char* look = body != 0 ? lookOf(body) : nullptr;
    line.words(L("planner.looks_like"));
    line.menu("##look", look ? look : body == 0 && enemy.npc != 0 ? enemy.name.c_str() : L("planner.look_dot"), [this, id] { lookRows(id); });

    When comes;
    comes.id = "##comes";
    comes.word = L("planner.spawns_at");
    comes.moment = enemy.from;
    comes.did = Did::Character;
    comes.set = [id](FightPlan& plan, Moment moment) { fight_plan::setComes(plan, id, std::move(moment)); };
    lineWhen(line, std::move(comes));
    // How it ends for them
    enum { kDies, kLeaves, kStays };
    const int ends = !enemy.until ? kStays : fight_plan::diesInIt(*plan_, enemy) ? kDies : kLeaves;
    const auto end = [this, id](int how, const Moment& until) {
        change(Did::Character, [&](FightPlan& plan) {
            if (how == kDies) fight_plan::setDeadBy(plan, id, until);
            else fight_plan::setLeaves(plan, id, how == kStays ? std::nullopt : std::optional(until));
        });
    };
    const std::vector<std::string> choices{L("planner.dead_by"), L("planner.leaves_at"), L("planner.stays_on")};
    if (ends == kStays) {
        line.menu("##ends", choices[kStays], [this, id, end, choices] {
            const double from = fight_plan::secondsOf(*plan_, fight_plan::enemyCalled(*plan_, id)->from);
            const Moment until{{}, fight_plan::tenth(t_ > from + 1 ? t_ : (std::min)(from + kGoesAfter, plan_->seconds))};
            for (int how = kDies; how <= kStays; ++how) {
                if (awlui::MenuRadio(choices[static_cast<size_t>(how)].c_str(), how == kStays) && how != kStays) end(how, until);
            }
        });
    } else {
        When when;
        when.id = "##ends";
        when.choices = choices;
        when.chosen = static_cast<size_t>(ends);
        when.word = choices[when.chosen];
        when.moment = *enemy.until;
        when.did = Did::Character;
        when.follow = false;             // they aren't there then
        when.choose = [end, until = *enemy.until](size_t how) { end(static_cast<int>(how), until); };
        when.set = [id, ends](FightPlan& plan, Moment moment) {
            if (ends == kDies) fight_plan::setDeadBy(plan, id, std::move(moment));
            else fight_plan::setLeaves(plan, id, std::move(moment));
        };
        lineWhen(line, std::move(when));
    }
    if (fight_plan::canRemove(*plan_, id)) {
        line.icon("##removeenemy", awlui::icons::Trash, L("planner.remove_character"), false, [this, id] {
            if (change(Did::Character, [&](FightPlan& plan) { fight_plan::removeEnemy(plan, id); })) pick({});
        });
    }
    // The fight's own boss is pushed from stage to stage
    if (!enemy.boss || enemy.npc == 0) return;
    awlui::NumberSpec percent;
    percent.hi = 100;
    percent.step = 5;
    percent.suffix = "%";
    line.words(LF("planner.health_at_fmt", clockOf(t_).c_str()));
    line.number("##health", static_cast<int32_t>(std::lround(fight_plan::healthAt(*plan_, enemy, t_))), percent, 92.0f * s, [this, id, at = t_](int32_t now) {
        change(Did::Health, [&](FightPlan& plan) { fight_plan::setHealth(plan, id, at, now); }, "health");
    });
    if (const auto point = fight_plan::healthPointAt(*plan_, enemy, t_)) {
        line.rest(-8.0f * s);
        line.icon("##nohealth", awlui::icons::Close, L("planner.health_forget"), false, [this, id, index = *point] {
            change(Did::Health, [&](FightPlan& plan) {
                auto& health = std::ranges::find(plan.enemies, id, &Enemy::id)->health;
                health.erase(health.begin() + static_cast<std::ptrdiff_t>(index));
            });
        });
    }
}

// The effects on whoever is picked, and one more
void PlanView::lineEffects(Sentence& line, const Names& who) {
    const float s = awlui::Scale();
    for (const size_t index : fight_plan::effectsOn(*plan_, who, t_)) {
        const fight_plan::Mark& mark = plan_->marks[index];
        line.words(mark.name.empty() ? std::to_string(mark.spell) : mark.name, T::TextPrimary);
        awlui::NumberSpec seconds;
        seconds.lo = 1;
        seconds.hi = 12000;
        seconds.step = 5;
        seconds.tenths = true;
        seconds.suffix = "s";
        line.number("##effect" + std::to_string(index), static_cast<int32_t>(std::lround(mark.seconds * 10)), seconds, 104.0f * s, [this, index](int32_t tenths) {
            change(Did::Effect, [&](FightPlan& plan) { plan.marks[index].seconds = tenths / 10.0; }, "effect");
        });
        line.rest(-8.0f * s);
        line.icon("##noeffect" + std::to_string(index), awlui::icons::Close, L("planner.remove_effect"), false, [this, index] {
            change(Did::Effect, [&](FightPlan& plan) { plan.marks.erase(plan.marks.begin() + static_cast<std::ptrdiff_t>(index)); });
        });
    }
}

void PlanView::askEffect(Names who) {
    wearOn_ = std::move(who);
    addCast_ = true;
}

void PlanView::putEffect(const BossBook::Entry& entry) {
    const Names who = std::exchange(wearOn_, {});
    if (change(Did::Effect, [&](FightPlan& plan) { fight_plan::putEffect(plan, who, entry.ability.spell, entry.ability.name, t_, kEffectLasts); })) pick(Picked::people(who));
}

// How fast they go: what the game lets people do, by name
void PlanView::lineSpeed(Sentence& line, size_t frame) {
    static constexpr struct {
        double speed;
        const char* word;
    } kPaces[] = {{4, "planner.speed_slow"}, {7, "planner.speed_walk"}, {10, "planner.speed_run"}, {14, "planner.speed_dash"}, {22, "planner.speed_leap"}, {500, "planner.speed_at_once"}};
    const double now = plan_->moves[frame].speed;
    const auto known = std::ranges::find_if(kPaces, [&](const auto& one) { return std::abs(one.speed - now) < 0.05; });
    line.menu("##speed", known != std::end(kPaces) ? std::string(L(known->word)) : LF("planner.speed_fmt", yardsText(now).c_str()), [this, frame, now] {
        for (const auto& one : kPaces) {
            const std::string yards = LF("planner.speed_fmt", yardsText(one.speed).c_str());
            if (awlui::MenuRadio(L(one.word), std::abs(one.speed - now) < 0.05, one.speed < 100 ? yards.c_str() : nullptr)) {
                change(Did::Arrival, [&](FightPlan& plan) { plan.moves[frame].speed = one.speed; });
            }
        }
    });
}

}  // namespace planner
