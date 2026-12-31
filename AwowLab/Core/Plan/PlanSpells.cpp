#include "Core/Plan/PlanSpells.h"
#include "Core/Plan/PlanEdit.h"
#include "Core/Plan/PlanMoments.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <optional>
#include <utility>

namespace fight_plan {

BossAbility abilityFrom(uint32_t spell, std::string name, const spell_facts::Spell* facts, const boss_roles::JournalHint* guide, int difficulty) {
    using boss_roles::BossRole;
    BossAbility ability;
    ability.spell = spell;
    ability.name = std::move(name);
    const BossRole role = guide ? guide->role : BossRole::None;
    const spell_facts::Aims aims = facts ? facts->aims : spell_facts::Aims{};
    const bool area = aims.within > 0 || aims.cone > 0 || aims.line > 0;
    if (role == BossRole::Soak) ability.needs = Needs::Soak;
    else if (aims.players > 0) ability.needs = Needs::Players;
    else if (aims.tank || role == BossRole::Tank) ability.needs = Needs::Tank;
    else if (aims.everyone || role == BossRole::RaidWide) ability.needs = Needs::Nobody;
    else if (area || role == BossRole::Pool || role == BossRole::Frontal) ability.needs = Needs::Floor;
    ability.players = std::clamp(aims.players, 1, 10);

    int32_t lasts = guide ? guide->durationMs : 0;
    if (facts) {
        const spell_facts::Facts& does = facts->on(difficulty);
        ability.seconds = tenth((std::max)(0, does.castMs) / 1000.0);
        lasts = (std::max)(lasts, does.durationMs);
        ability.fromCaster = does.cone > 0 || does.width > 0;
        ability.onTheSpot = does.castMs > 0 && does.has(spell_facts::Flag::CasterLocked) && (does.has(spell_facts::Flag::Area) || aims.within > 0);
        ability.forEveryone = ability.needs == Needs::Nobody && (facts->marked(spell_facts::Mark::Important) || facts->marked(spell_facts::Mark::Deadly));
    }
    ability.fromCaster = ability.fromCaster || aims.cone > 0 || aims.line > 0 || role == BossRole::Frontal;
    ability.shows = lasts > 0 ? std::clamp(tenth(lasts / 1000.0), 1.0, 10.0) : 2;
    ability.width = tenth(aims.line);
    if (ability.width <= 0) ability.arc = std::clamp(tenth(aims.cone), 0.0, 360.0);
    if (aims.within > 0) ability.radius = tenth(aims.within);
    else if (guide && !ability.fromCaster) ability.radius = tenth(guide->yards);
    return ability;
}

void addNeeds(FightPlan& plan, const std::string& id, const BossAbility& ability) {
    switch (ability.needs) {
        case Needs::Soak:
            for (int i = 0; i < ability.players; ++i) addSlot(plan, id, Does::Soak);
            break;
        case Needs::Tank: {
            const auto tank = std::ranges::find(plan.players, Role::Tank, [](const Player& p) { return roleOf(p.spec); });
            addJob(plan, id, {}, tank == plan.players.end() ? Names{} : Names{tank->id});
            break;
        }
        case Needs::Players:
        case Needs::Unknown:
            for (int i = 0; i < ability.players; ++i) addSlot(plan, id, Does::Debuff);
            break;
        case Needs::Nobody:
        case Needs::Floor: break;
    }
    if (ability.forEveryone) addSlot(plan, id, Does::Everyone);
    if (ability.onTheSpot) addSlot(plan, id, Does::Boss);
}

bool needsSomebody(const BossAbility& ability) {
    return ability.needs == Needs::Soak || ability.needs == Needs::Tank || ability.needs == Needs::Players || ability.forEveryone || ability.onTheSpot;
}

const Cast* lastLike(const FightPlan& plan, const std::string& name) {
    const auto last = std::ranges::find_last(plan.casts, name, &Cast::name);
    return last.empty() ? nullptr : &*last.begin();
}

bool landsOnFloor(const Cast& cast) {
    return std::ranges::any_of(cast.targets, [](const Place& target) { return target.unit.empty(); });
}

namespace {

// As somebody set it up the last time, but for who has it and where it goes
void takeAfter(FightPlan& plan, const std::string& id, const Cast& last) {
    const auto its = [&](const std::string& called) -> Cast& { return *std::ranges::find(plan.casts, called, &Cast::id); };
    Names units;
    for (const Place& target : last.targets) {
        if (const Enemy* enemy = enemyCalled(plan, target.unit); enemy && isThereAt(plan, *enemy, its(id).at.seconds)) units.push_back(target.unit);
    }
    for (const std::string& unit : units) aimAtEnemy(plan, id, unit);
    std::vector<Job> jobs;
    std::ranges::copy_if(plan.jobs, std::back_inserter(jobs), [&](const Job& job) { return job.cast == last.id && job.does != Does::Add && job.does != Does::Knock; });
    for (const Job& job : jobs) {
        if (job.does == Does::Other) {
            addNeeds(plan, id, {.needs = Needs::Tank});
            continue;
        }
        Job made{.does = job.does, .name = job.name, .debuff = job.debuff, .lasts = job.lasts, .rest = job.rest, .crowd = job.crowd};
        const std::string called = addJob(plan, id, std::move(made), alwaysFor(its(id), job.does));
        if (!job.whoever.empty()) giveToWhoever(plan, called, job.whoever);
    }
}

}  // namespace

std::string addCast(FightPlan& plan, const BossAbility& ability, double t) {
    const Enemy* boss = bossAt(plan, t);
    if (!boss) return {};
    std::optional<Cast> last;
    if (const Cast* one = lastLike(plan, ability.name)) last = *one;
    Cast cast;
    cast.id = newId(plan, "cast");
    cast.by = ability.by ? whoDoes(plan, *ability.by, t, ability.seconds) : boss->id;
    cast.spell = ability.spell;
    cast.name = ability.name;
    cast.at.seconds = tenth(t);
    cast.seconds = ability.seconds;
    cast.shows = ability.shows;
    cast.fromCaster = ability.fromCaster;
    cast.radius = ability.radius;
    cast.width = ability.width;
    cast.arc = ability.arc;
    if (last) {
        const std::string by = cast.by, called = cast.id;
        const Enemy* did = enemyCalled(plan, last->by);
        const bool again = did && isThereAt(plan, *did, t) && !(ability.by && isOf(*did, *ability.by));
        cast = *last;
        cast.id = called;
        cast.by = again ? last->by : by;
        cast.at = {{}, tenth(t)};
        cast.targets.clear();
        cast.drifts.reset();
        cast.nth = 0;
        cast.note.clear();
        const Names groups = groupsOf(plan);
        std::erase_if(cast.spares, [&](const std::string& name) { return !std::ranges::contains(Names{"tanks", "healers", "melee", "ranged"}, name) && !std::ranges::contains(groups, name); });
    }
    // Whoever is still to come casts it once they are there
    if (const Enemy* caster = enemyCalled(plan, cast.by); caster && secondsOf(plan, caster->from) > t) {
        t = secondsOf(plan, caster->from);
        cast.at = {{}, tenth(t)};
    }
    const std::string id = cast.id;
    const double ends = t + cast.seconds + cast.shows;
    plan.casts.push_back(std::move(cast));
    if (ends > plan.seconds) plan.seconds = std::ceil(ends + 3);

    for (Character one : ability.brings) {
        // Those who are there already don't come again
        one.count -= static_cast<int>(std::ranges::count_if(plan.enemies, [&](const Enemy& enemy) { return isOf(enemy, one) && isThereAt(plan, enemy, t + ability.seconds); }));
        if (one.count > 0) bringIn(plan, one, {id, ability.seconds});
    }
    if (last) {
        takeAfter(plan, id, *last);
        return id;
    }
    // One that brings somebody in is about them, unless the data says who has to do something
    if (ability.brings.empty() || (ability.needs != Needs::Players && ability.needs != Needs::Unknown)) addNeeds(plan, id, ability);
    return id;
}

}  // namespace fight_plan
