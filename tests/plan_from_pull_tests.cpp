// A plan made from a pull, and the kinds of jobs a cast brings.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include "Core/Plan/NewPlan.h"
#include "Core/Plan/PlanDesk.h"
#include "Core/Plan/PlanCheck.h"
#include "Core/Plan/PlanFromPull.h"
#include "Core/Plan/PlanFile.h"
#include "Core/Plan/PlanAreas.h"
#include "Core/Plan/PlanCrowds.h"
#include "Core/Plan/PlanLinks.h"
#include "Core/Plan/PlanSheet.h"
#include "Core/StringInterner.h"
#include "Database/EventTypes.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <deque>
#include <iostream>
#include <map>
#include <random>
#include <set>
#include <string>
#include <vector>

using namespace fight_plan;
using Catch::Matchers::WithinAbs;

namespace {

constexpr uint32_t kThrow = 900, kStars = 901, kMark = 902;
constexpr double kEnd = 100, kKnock = 50, kChange = 52;

// Ten people around a boss that marks two of them every 20 seconds, 5 to 8 of whom run out with it. At 50 s everybody is
// thrown 40 yards outwards in two seconds, and a mark runs out in that moment.
struct MadeUpPull {
    std::deque<std::string> guids;
    ExtractedData data;
    PullInfo info;

    Spot home(size_t i) const {
        const double turn = static_cast<double>(i) * 0.628;
        return {10 * std::sin(turn), 10 * std::cos(turn)};
    }
    Spot out(size_t i) const { return {home(i).east * 3, home(i).north * 3}; }
    static bool marked(size_t i, int wave) { return static_cast<int>(i) == 4 + wave || static_cast<int>(i) == 5 + wave; }

    Spot at(size_t i, double t) const {
        if (t >= kKnock) {
            const double part = (std::min)(1.0, (t - kKnock) / 2);
            return {home(i).east * (1 + 4 * part), home(i).north * (1 + 4 * part)};
        }
        for (int wave = 0; wave < 2; ++wave) {
            const double begins = 10 + 20 * wave + 2;
            if (!marked(i, wave) || t < begins || t > begins + 8) continue;
            const double part = t < begins + 4 ? (t - begins) / 4 : t < begins + 6 ? 1.0 : (begins + 8 - t) / 2;
            return {home(i).east * (1 + 2 * part), home(i).north * (1 + 2 * part)};
        }
        return home(i);
    }

    void cast(uint32_t spell, double begins, double ends) {
        SpellCastEvent one{};
        one.actor_guid = guids[10];
        one.spell_id = spell;
        one.start_timestamp_ms = static_cast<int32_t>(begins * 1000);
        one.end_timestamp_ms = static_cast<int32_t>(ends * 1000);
        data.spellCastEvents.push_back(one);
    }
    void aura(size_t who, double t, AuraEventType type) {
        AuraEvent one{};
        one.source_guid = guids[10];
        one.target_guid = guids[who];
        one.spell_id = kMark;
        one.aura_type = AuraType::DEBUFF;
        one.event_type = type;
        one.timestamp_ms = static_cast<int32_t>(t * 1000);
        data.auraEvents.push_back(one);
    }

    MadeUpPull() {
        const uint16_t specs[] = {73, 66, 65, 257, 71, 72, 62, 63, 64, 253};
        for (int i = 0; i < 10; ++i) {
            guids.push_back("Player-1-0000000" + std::to_string(i));
            data.combatantInfoEvents.push_back({.player_guid = guids.back(), .spec_id = specs[i]});
            data.guidToNameMap[guids.back()] = "Tester" + std::to_string(i) + "-Realm";
        }
        guids.push_back("Creature-0-1-1-1-4242-0000000001");
        data.guidToNameMap[guids.back()] = "Test Boss";
        data.bossNpcIds.insert(4242);
        for (double t = 0; t <= kEnd; t += 0.25) {
            for (size_t i = 0; i < guids.size(); ++i) {
                const Spot spot = i == 10 ? Spot{} : at(i, t);
                ActorEvent one{};
                one.source_guid = guids[i];
                one.actor_type = i == 10 ? ActorType::Creature : ActorType::Player;
                one.timestamp_ms = static_cast<int32_t>(t * 1000);
                // The app's own: x to the north, y to the west
                one.x_loc = static_cast<float>(1000 + spot.north);
                one.y_loc = static_cast<float>(500 - spot.east);
                one.map_id = 7;
                data.actorEvents.push_back(one);
            }
        }
        for (int wave = 0; wave < 2; ++wave) {
            const double t = 10 + 20 * wave;
            cast(kStars, t, t + 2);
            for (const size_t i : {size_t(4 + wave), size_t(5 + wave)}) {
                aura(i, t + 2, AuraEventType::Applied);
                aura(i, t + 7, AuraEventType::Removed);
            }
        }
        // The one that runs out as they are thrown
        cast(kStars, 43.5, 45.5);
        for (const size_t i : {size_t(6), size_t(7)}) {
            aura(i, 45.5, AuraEventType::Applied);
            aura(i, 50.5, AuraEventType::Removed);
        }
        cast(kThrow, 46, 50);
        cast(kThrow, 80, 82);
        info.encounter = 3541;
        info.boss = "Test Boss";
        info.npc = 4242;
        info.seconds = kEnd;
        info.middle = Spot{1000, 500};
        info.ability = [](uint32_t spell) {
            BossAbility known;
            known.spell = spell;
            known.name = spell == kThrow ? "Big Throw" : spell == kStars ? "Stars" : spell == kMark ? "Star Mark" : "";
            known.needs = spell == kStars ? Needs::Players : Needs::Nobody;
            return known;
        };
        info.soak = [](uint32_t) { return PullInfo::Soak::Unknown; };
        info.set = {{0, "Stage One", 1}, {kChange, "Stage Two", 2}};
    }
};

double yards(Spot a, Spot b) { return std::hypot(a.east - b.east, a.north - b.north); }

const Move* moveFor(const FightPlan& plan, const std::string& job) {
    const auto it = std::ranges::find(plan.moves, std::vector<std::string>{job}, &Move::who);
    return it == plan.moves.end() ? nullptr : &*it;
}

}  // namespace

TEST_CASE("a pull's marks become spots where people were when they ran out", "[fight-plan][plan-from-pull]") {
    const MadeUpPull pull;
    const PullSketch sketch = sketchOf(pull.data, pull.info);
    CHECK(sketch.people.size() == 10);
    CHECK(sketch.casts.size() == 5);
    const FightPlan plan = planFrom(sketch, 0, 45, "Start");
    const auto again = readPlan(writePlan(plan));
    REQUIRE(again);
    const auto stars = std::ranges::count_if(plan.jobs, [](const Job& job) { return job.does == Does::Debuff; });
    CHECK(stars == 6);
    int spots = 0;
    for (const Job& job : plan.jobs) {
        const Move* move = moveFor(plan, job.id);
        if (!move) continue;                          // it runs out after this part
        ++spots;
        CHECK(move->rough);
        CHECK(move->thereBy);
        CHECK(move->at == Moment{job.cast, 7});
        CHECK_THAT(yards(move->to.spot, {}), WithinAbs(30, 0.5));
    }
    CHECK(spots == 4);
}

TEST_CASE("a knock is seen, and a spot is where somebody stood before it", "[fight-plan][plan-from-pull]") {
    const MadeUpPull pull;
    const PullSketch sketch = sketchOf(pull.data, pull.info);
    // Everybody flew straight out from the middle, 40 yards
    int knocks = 0;
    for (const PullSketch::Cast& cast : sketch.casts) {
        for (const PullSketch::Task& task : cast.tasks) {
            if (task.does != Does::Knock) continue;
            ++knocks;
            CHECK_THAT(task.thrown, WithinAbs(40, 6));
            CHECK_THAT(cast.at + task.by, WithinAbs(kKnock, 0.6));
        }
    }
    CHECK(knocks == 1);
    REQUIRE(sketch.thrown.size() == 1);
    CHECK_THAT(sketch.thrown[0].from, WithinAbs(kKnock, 0.6));
    CHECK_THAT(sketch.thrown[0].until, WithinAbs(kKnock + 2, 0.6));
    int seen = 0;
    for (const PullSketch::Task& task : sketch.casts[2].tasks) {
        if (task.does != Does::Debuff || !task.spot) continue;
        ++seen;
        CHECK_THAT(yards(*task.spot, {}), WithinAbs(10, 1));
    }
    CHECK(seen == 2);
}

TEST_CASE("a hit everybody comes together for is everyone's job, one they take where they are isn't", "[fight-plan][plan-from-pull]") {
    constexpr uint32_t kCrush = 903, kPulse = 904;
    const auto jobsWhen = [&](bool gather) {
        MadeUpPull pull;
        const auto hitAll = [&](double t) {
            for (size_t i = 0; i < 10; ++i) {
                CombatEvent hit{};
                hit.event_type = CombatEventType::DamageDealt;
                hit.source_guid_id = guidInterner().intern(pull.guids[10]);
                hit.target_guid_id = guidInterner().intern(pull.guids[i]);
                hit.spell_id = kPulse;
                hit.timestamp_ms = static_cast<int32_t>(t * 1000);
                pull.data.combatEvents.push_back(hit);
            }
        };
        for (const double t : {60.0, 85.0}) {
            pull.cast(kCrush, t, t + 1);
            hitAll(t + 8);
            if (!gather) continue;
            for (ActorEvent& one : pull.data.actorEvents) {
                const double when = one.timestamp_ms / 1000.0;
                if (one.actor_type != ActorType::Player || when < t + 5 || when > t + 9) continue;
                const size_t i = std::ranges::find(pull.guids, one.source_guid) - pull.guids.begin();
                one.x_loc = static_cast<float>(1000 + 20 + pull.home(i).north * 0.3);
                one.y_loc = static_cast<float>(500 - pull.home(i).east * 0.3);
            }
        }
        const auto known = pull.info.ability;
        pull.info.ability = [known](uint32_t spell) {
            BossAbility a = known(spell);
            if (spell == kCrush) a.name = "Crush";
            if (spell == kPulse) a.name = "Shatter";
            return a;
        };
        std::vector<std::pair<double, Spot>> found;
        for (const PullSketch::Cast& cast : sketchOf(pull.data, pull.info).casts) {
            for (const PullSketch::Task& task : cast.tasks) {
                if (task.does != Does::Everyone) continue;
                found.emplace_back(cast.at + task.by, task.spot.value_or(Spot{}));
                CHECK(task.size == 4);     // rounded up, from 3 and a bit
            }
        }
        return found;
    };
    CHECK(jobsWhen(false).empty());
    const auto found = jobsWhen(true);
    REQUIRE(found.size() == 2);
    CHECK_THAT(found[0].first, WithinAbs(68, 0.1));
    CHECK_THAT(found[1].first, WithinAbs(93, 0.1));
    CHECK_THAT(yards(found[0].second, {0, 20}), WithinAbs(0, 1));
}

TEST_CASE("a plan can go from one stage into the next", "[fight-plan][plan-from-pull]") {
    const MadeUpPull pull;
    const PullSketch sketch = sketchOf(pull.data, pull.info);
    const FightPlan plan = planFrom(sketch, kChange - 20, kChange + 30, "Change");
    REQUIRE(readPlan(writePlan(plan)));
    CHECK(plan.seconds == 50);
    REQUIRE(plan.stages.size() == 2);
    CHECK(plan.stages[0].name == "Stage One");
    CHECK(plan.stages[0].at.seconds == 0);
    CHECK(plan.stages[1].name == "Stage Two");
    CHECK(plan.stages[1].at.seconds == 20);
    // The casts keep the number they have in their own stage
    REQUIRE(plan.casts.size() == 3);
    CHECK(plan.casts[0].name == "Stars");
    CHECK(plan.casts[0].nth == 3);
    CHECK(plan.casts[1].nth == 1);
    CHECK(plan.casts[2].name == "Big Throw");
    CHECK(plan.casts[2].nth == 1);
    CHECK_THAT(plan.casts[2].at.seconds, WithinAbs(48, 0.05));
    // Nothing is left of what came before
    for (const Job& job : plan.jobs) CHECK(castCalled(plan, job.cast));
    // A stage that begins as the plan ends isn't in it
    CHECK(planFrom(sketch, 0, kChange + 0.1, "Before").stages.size() == 1);
}

TEST_CASE("marks from a creature of the boss's count when they always take as many people, who run with it", "[fight-plan][plan-from-pull]") {
    constexpr uint32_t kWeapon = 903;
    for (const auto& [even, run] : {std::pair(true, true), std::pair(false, true), std::pair(true, false)}) {
        MadeUpPull pull;
        const std::string weapon = "Creature-0-1-1-1-4343-0000000002";
        const auto known = pull.info.ability;
        pull.info.ability = [known](uint32_t spell) {
            BossAbility one = known(spell);
            if (spell == kWeapon) one.name = "Weapon Mark";
            return one;
        };
        for (int wave = 0; wave < 3; ++wave) {
            for (int i = 0; i < (even || wave == 0 ? 3 : 4); ++i) {
                for (const bool on : {true, false}) {
                    pull.aura(6 + i, 13.5 + 9 * wave + (on ? 0 : 4), on ? AuraEventType::Applied : AuraEventType::Removed);
                    pull.data.auraEvents.back().source_guid = weapon;
                    pull.data.auraEvents.back().spell_id = kWeapon;
                }
            }
        }
        for (ActorEvent& one : pull.data.actorEvents) {
            const double t = one.timestamp_ms / 1000.0;
            const auto who = std::ranges::find(pull.guids, one.source_guid) - pull.guids.begin();
            if (!run || who < 6 || who > 9) continue;
            for (int wave = 0; wave < 3; ++wave) {
                const double since = t - 13.5 - 9 * wave;
                if (since < 0 || since > 6) continue;
                const double more = 2 * (since < 4 ? since / 4 : (6 - since) / 2);
                const Spot home = pull.home(who);
                one.x_loc = static_cast<float>(1000 + home.north * (1 + more));
                one.y_loc = static_cast<float>(500 - home.east * (1 + more));
            }
        }
        const PullSketch sketch = sketchOf(pull.data, pull.info);
        CHECK(std::ranges::is_sorted(sketch.casts, {}, &PullSketch::Cast::at));
        const auto marks = [](const PullSketch::Cast& cast) { return cast.ability.name == "Weapon Mark"; };
        CHECK(std::ranges::count_if(sketch.casts, marks) == (even && run ? 3 : 0));
        for (const PullSketch::Cast& cast : sketch.casts) {
            if (marks(cast)) CHECK(cast.tasks.size() == 3);
        }
        CHECK(readPlan(writePlan(planFrom(sketch, 0, kEnd, "All"))));
    }
}

TEST_CASE("each kind of job is due at its own moment", "[fight-plan][plan-edit]") {
    NewPlan wanted;
    wanted.boss = raidBosses()[2];
    wanted.bossName = "Test Boss";
    PlanDesk desk(startEmpty(wanted));
    std::string cast;
    REQUIRE(desk.change(Did::AddCast, 20, [&](FightPlan& plan) {
        cast = addCast(plan, BossAbility{.spell = 300, .name = "Test", .needs = Needs::Nobody, .seconds = 4, .shows = 3}, 20);
    }));
    const auto add = [&](Does does) {
        std::string id;
        // False when it was there already
        desk.change(Did::AddCast, 20, [&](FightPlan& plan) { id = addSlot(plan, cast, does); });
        REQUIRE_FALSE(id.empty());
        CHECK(readPlan(writePlan(desk.plan())));
        return id;
    };
    const auto due = [&](const std::string& id) { return dueFor(desk.plan(), *std::ranges::find(desk.plan().jobs, id, &Job::id)).seconds; };
    CHECK(due(add(Does::Debuff)) == 7);          // when it runs out
    CHECK(due(add(Does::Bait)) == 0);            // before the cast
    CHECK(due(add(Does::Soak)) == 4);            // when it lands
    CHECK(due(add(Does::Linked)) == 4 + kLinksLast);     // when nothing should cross any more
    const std::string boss = add(Does::Boss), everyone = add(Does::Everyone);
    CHECK(due(boss) == 0);
    CHECK(due(everyone) == 4);
    const std::string knock = add(Does::Knock);
    CHECK(add(Does::Knock) == knock);
    REQUIRE(moveFor(desk.plan(), knock));
    CHECK(moveFor(desk.plan(), knock)->thrown > 0);
    // Those are needed once, the others as often as somebody likes
    CHECK(add(Does::Boss) == boss);
    CHECK(add(Does::Everyone) == everyone);
    const std::string first = add(Does::Add), second = add(Does::Add);
    CHECK(first != second);
    CHECK(desk.plan().assigned.at(first) != desk.plan().assigned.at(second));
}

TEST_CASE("another map in the log is another room in the plan", "[fight-plan][plan-from-pull]") {
    MadeUpPull pull;
    for (ActorEvent& one : pull.data.actorEvents) one.map_id = one.timestamp_ms >= 80000 ? 9 : one.timestamp_ms >= 54000 ? 8 : 7;
    const FightPlan plan = planFrom(sketchOf(pull.data, pull.info), 0, kEnd, "Rooms");
    CHECK(plan.map == 7);
    // The first goes with the stage that has just begun, the second is a stretch of its own
    REQUIRE(plan.stages.size() == 3);
    CHECK(plan.stages[0].map == 0);
    CHECK(plan.stages[1].map == 8);
    CHECK(plan.stages[1].name == "Stage Two");
    CHECK(plan.stages[2].map == 9);
    CHECK_THAT(plan.stages[2].at.seconds, WithinAbs(80, 0.3));
    CHECK(readPlan(writePlan(plan)));
    CHECK(roomAt(plan, 60).second == 8);
}

TEST_CASE("changing a kind changes all like it, and never the boss or an add", "[fight-plan][plan-edit]") {
    for (const Does people : {Does::Debuff, Does::Bait, Does::Soak, Does::Everyone}) {
        CHECK_FALSE(canBecome(people, Does::Boss));
        CHECK_FALSE(canBecome(Does::Add, people));
        for (const Does now : {Does::Debuff, Does::Bait, Does::Soak, Does::Everyone}) CHECK(canBecome(people, now));
    }
    const MadeUpPull pull;
    PlanDesk desk(planFrom(sketchOf(pull.data, pull.info), 0, 45, "Start"));
    const std::string one = desk.plan().jobs.front().id;
    const FightPlan before = desk.plan();
    for (const Does now : {Does::Soak, Does::Bait, Does::Debuff, Does::Everyone}) {
        REQUIRE(desk.change(Did::AddCast, 10, [&](FightPlan& plan) { setDoes(plan, desk.sheet(), one, now); }));
        CHECK(readPlan(writePlan(desk.plan())));
        for (const Job& job : desk.plan().jobs) {
            CHECK(job.does == now);
            if (const Move* move = moveFor(desk.plan(), job.id)) CHECK(move->at == dueFor(desk.plan(), job));
        }
    }
    // One for everyone is enough for each cast
    CHECK(desk.plan().jobs.size() == 3);
    while (desk.undo()) {}
    CHECK(desk.plan() == before);
}

TEST_CASE("a spot with a name of its own goes by that, with its cast behind", "[fight-plan][plan-edit]") {
    const MadeUpPull pull;
    FightPlan plan = planFrom(sketchOf(pull.data, pull.info), 0, 45, "Start");
    const std::string one = plan.jobs.front().id;
    // The debuff isn't called what the cast is
    CHECK(PlanDesk(plan).sheet().titleOf({one}) == "Star Mark 1 (Stars 1)");
    for (Job& job : plan.jobs) job.name.clear();
    CHECK(PlanDesk(plan).sheet().titleOf({one}) == "Stars 1, 1");
}

TEST_CASE("lines cross when they do, and not where they meet at somebody", "[fight-plan][plan-links]") {
    const std::vector<Spot> square{{0, 0}, {0, 10}, {10, 10}, {10, 0}};
    CHECK(crossingsOf(square).empty());
    const std::vector<Spot> bow{{0, 0}, {10, 10}, {0, 10}, {10, 0}};
    const std::vector<Crossing> found = crossingsOf(bow);
    REQUIRE(found.size() == 1);
    CHECK(found[0].a == 0);
    CHECK(found[0].b == 2);
    CHECK(found[0].at == Spot{5, 5});
    // A star with five points: every line crosses two others
    std::vector<Spot> star;
    for (int i = 0; i < 5; ++i) star.push_back({std::sin(i * 2 * 1.2566), std::cos(i * 2 * 1.2566)});
    CHECK(crossingsOf(star).size() == 5);
    CHECK(crossingsOf({}).empty());
    CHECK(crossingsOf(std::vector<Spot>{{0, 0}, {1, 1}}).empty());
    CHECK(linesOf(1) == 0);
    CHECK(linesOf(2) == 1);
    CHECK(linesOf(9) == 9);
}

namespace {

constexpr uint32_t kNet = 903;

// Seven of the ten are linked across from each other, untangle, and all their lines go at once. The log has them in the
// order they are linked in.
MadeUpPull linkedPull(bool untangled) {
    MadeUpPull pull;
    std::erase_if(pull.data.auraEvents, [](const AuraEvent&) { return true; });
    pull.data.spellCastEvents.clear();
    pull.cast(kStars, 10, 11);
    pull.info.ability = [](uint32_t spell) {
        BossAbility known;
        known.spell = spell;
        known.name = spell == kStars ? "Lockdown" : spell == kNet ? "Net" : "";
        return known;
    };
    const size_t order[] = {0, 3, 6, 2, 5, 1, 4};
    for (const bool on : {true, false}) {
        for (const size_t who : order) {
            pull.aura(who, on ? 16 : 22, on ? AuraEventType::Applied : AuraEventType::Removed);
            pull.data.auraEvents.back().spell_id = kNet;
        }
    }
    for (ActorEvent& one : pull.data.actorEvents) {
        const auto who = std::ranges::find(pull.guids, one.source_guid) - pull.guids.begin();
        if (who >= 10) continue;
        const auto place = std::ranges::find(order, static_cast<size_t>(who)) - std::begin(order);
        const double t = one.timestamp_ms / 1000.0, part = untangled ? std::clamp((t - 17) / 4, 0.0, 1.0) : 0.0;
        const auto on = [](double turns) { return Spot{10 * std::sin(turns * 6.2832), 10 * std::cos(turns * 6.2832)}; };
        const Spot was = on(static_cast<double>(who) / 7), is = on(static_cast<double>(place) / 7);
        if (who >= 7) continue;
        one.x_loc = static_cast<float>(1000 + was.north + (is.north - was.north) * part);
        one.y_loc = static_cast<float>(500 - was.east - (is.east - was.east) * part);
    }
    return pull;
}

}  // namespace

TEST_CASE("a line goes from its caster through whoever it is aimed at and hits who stands on the way", "[fight-plan][plan-areas]") {
    FightPlan plan;
    plan.encounter = 1;
    plan.encounterName = "Boss";
    plan.seconds = 30;
    plan.players = {{"aimed", "Aimed", 63}, {"behind", "Behind", 64}, {"beside", "Beside", 62}, {"other", "Other", 65}};
    plan.enemies = {{.id = "boss", .name = "Boss", .npc = 1, .boss = true}};
    plan.casts = {{.id = "beam", .by = "boss", .spell = 5, .name = "Beam", .at = {{}, 5}, .seconds = 4, .targets = {{"aimed", {}}}, .shows = 1, .fromCaster = true, .width = 6}};
    const auto stand = [&](const char* who, double at, Spot spot) { plan.moves.push_back({.who = {who}, .at = {{}, at}, .to = {{}, spot}, .size = 2.5}); };
    stand("aimed", 0, {0, 10});
    stand("behind", 0, {2, 30});
    stand("beside", 0, {4, 20});
    stand("other", 0, {0, -10});
    stand("aimed", 12, {10, 0});
    const auto again = readPlan(writePlan(plan));
    INFO((again ? std::string() : again.error()));
    REQUIRE(again);
    CHECK(again->casts == plan.casts);
    const auto areasOf = [&](double t) { return areasAt(plan, PlanSheet(plan, playPlan(plan)), t); };
    CHECK(areasOf(4).empty());
    auto areas = areasOf(6);
    REQUIRE(areas.size() == 1);
    CHECK(areas[0].hits == std::vector<size_t>{1});
    CHECK_FALSE(areas[0].landed());
    CHECK(areasOf(9.5).front().landed());
    // Both ways across the target, whatever the caster is doing
    plan.casts[0].turns = {0};
    areas = areasOf(6);
    CHECK(areas[0].hits == std::vector<size_t>{1, 3});
    plan.casts[0].turns = {90};
    CHECK(areasOf(6).front().hits.empty());
    // One that is over is gone
    CHECK(areasOf(12).empty());
}

TEST_CASE("what a line looks like goes the way the line does", "[fight-plan][plan-areas]") {
    FightPlan plan;
    plan.encounter = 1;
    plan.encounterName = "Boss";
    plan.seconds = 30;
    plan.players = {{"tank", "Tank", 73}};
    plan.enemies = {{.id = "boss", .name = "Boss", .npc = 1, .boss = true}};
    plan.casts = {{.id = "cut", .by = "boss", .spell = 5, .name = "Cut", .at = {{}, 5}, .seconds = 2, .targets = {{"", {10, 0}}, {"tank", {}}}, .shows = 1, .hits = Cast::Hits::Inside, .width = 4, .turns = {90, -45}},
                  {.id = "beam", .by = "boss", .spell = 6, .name = "Beam", .at = {{}, 12}, .seconds = 2, .shows = 4, .fromCaster = true, .hits = Cast::Hits::Inside, .width = 4, .turns = {90}, .rays = 1, .spins = 90}};
    plan.moves = {{.who = {"tank"}, .at = {{}, 0}, .to = {{}, {0, -10}}, .size = 2.5}};
    const PlannedFight fight = playPlan(plan);
    const auto facing = [&](std::string_view guid, double t) {
        double last = -1;
        for (const ActorEvent& e : fight.data->actorEvents) {
            if (e.source_guid == guid && e.timestamp_ms <= t * 1000 + 1) last = e.facing_radians / 10000.0;
        }
        return last;
    };
    // Counted from north towards west
    constexpr double kPi = 3.14159265;
    std::vector<double> ways;
    for (const SpellCastEvent& e : fight.data->spellCastEvents) {
        if (e.spell_id != 5) continue;
        CHECK(fight.data->guidToNameMap.at(e.target_guid) == "Floor");
        ways.push_back(facing(e.target_guid, 7));
    }
    REQUIRE(ways.size() == 2);
    CHECK(std::abs(ways[0] - 1.5 * kPi) < 0.01);
    CHECK(std::abs(ways[1] - 0.25 * kPi) < 0.01);
    // The boss turns with its beam, and to the tank again after
    const std::string_view boss = fight.guids.at("boss");
    CHECK(std::abs(facing(boss, 13) - 1.5 * kPi) < 0.05);
    CHECK(std::abs(facing(boss, 16) - 1.25 * kPi) < 0.06);
    CHECK(std::abs(facing(boss, 17.9) - kPi) < 0.1);
    CHECK(std::abs(facing(boss, 25) - kPi) < 0.05);
}

TEST_CASE("a cone hits who is in front of its caster and near enough", "[fight-plan][plan-areas]") {
    FightPlan plan;
    plan.encounter = 1;
    plan.encounterName = "Boss";
    plan.seconds = 30;
    plan.enemies = {{.id = "boss", .name = "Boss", .npc = 1, .boss = true}};
    const auto stand = [&](const std::string& who, Spot spot) {
        plan.players.push_back({who, who, 63});
        plan.moves.push_back({.who = {who}, .at = {{}, 0}, .to = {{}, spot}});
    };
    stand("north", {0, 20});
    stand("inside", {9, 20});                        // 24 degrees off
    stand("outside", {15, 20});                      // 37 degrees off
    stand("far", {0, 45});
    stand("behind", {0, -10});
    plan.casts = {{.id = "breath", .by = "boss", .spell = 5, .name = "Breath", .at = {{}, 5}, .seconds = 2, .targets = {{"", {0, 10}}}, .shows = 1, .fromCaster = true, .hits = Cast::Hits::Inside, .arc = 60, .length = 40}};
    const auto again = readPlan(writePlan(plan));
    INFO((again ? std::string() : again.error()));
    REQUIRE(again);
    CHECK(again->casts == plan.casts);
    const auto hit = [&] { return hitBy(plan, PlanSheet(plan, playPlan(plan)), 0); };
    CHECK(hit() == std::vector<size_t>{0, 1});
    // From the caster whichever way it says, aimed at nobody
    plan.casts[0].targets.clear();
    plan.casts[0].rays = 1;
    plan.casts[0].turns = {180};
    CHECK(hit() == std::vector<size_t>{4});
    // The only place that is safe
    plan.casts[0].hits = Cast::Hits::Outside;
    CHECK(hit() == std::vector<size_t>{0, 1, 2, 3});
    plan.casts[0].width = 4;
    CHECK_FALSE(readPlan(writePlan(plan)));
}

TEST_CASE("beams all around the boss leave gaps, and may turn", "[fight-plan][plan-areas]") {
    FightPlan plan;
    plan.encounter = 1;
    plan.encounterName = "Boss";
    plan.seconds = 60;
    plan.enemies = {{.id = "boss", .name = "Boss", .npc = 1, .boss = true, .at = {10, 0}}};
    const auto stand = [&](const std::string& who, Spot spot) {
        plan.players.push_back({who, who, 63});
        plan.moves.push_back({.who = {who}, .at = {{}, 0}, .to = {{}, spot}});
    };
    stand("north", {10, 20});
    stand("east", {30, 0});
    stand("gap", {24, 14});                          // north-east of him
    plan.casts = {{.id = "beams", .by = "boss", .spell = 5, .name = "Beams", .at = {{}, 5}, .seconds = 5, .shows = 10, .fromCaster = true, .hits = Cast::Hits::Inside, .width = 4, .length = 40, .rays = 4}};
    const auto again = readPlan(writePlan(plan));
    INFO((again ? std::string() : again.error()));
    REQUIRE(again);
    CHECK(again->casts == plan.casts);
    const auto hit = [&] {
        const PlannedFight fight = playPlan(plan);
        return hitBy(plan, PlanSheet(plan, fight), 0);
    };
    CHECK(hit() == std::vector<size_t>{0, 1});
    plan.casts[0].turns = {45};
    CHECK(hit() == std::vector<size_t>{2});
    // An eighth of the way round sweeps over everybody
    plan.casts[0].turns = {};
    plan.casts[0].spins = 50;
    CHECK(readPlan(writePlan(plan))->casts == plan.casts);
    CHECK(hit() == std::vector<size_t>{0, 1, 2});
    // The other way it doesn't reach the one in the gap until 45 degrees
    plan.casts[0].spins = -30;
    CHECK(hit() == std::vector<size_t>{0, 1});
    // A line at somebody turns around whoever casts it
    plan.casts[0] = {.id = "beam", .by = "boss", .spell = 5, .name = "Beam", .at = {{}, 5}, .seconds = 5, .targets = {{"", {10, 20}}}, .shows = 10, .fromCaster = true, .hits = Cast::Hits::Inside, .width = 4, .length = 40, .spins = 90};
    CHECK(hit() == std::vector<size_t>{0, 1, 2});
}

// What the planner would say about a plan somebody wrote: AWL_PLAN_FILE names it
TEST_CASE("everything wrong with a plan", "[.look-plan]") {
    const char* file = std::getenv("AWL_PLAN_FILE");
    REQUIRE(file);
    const auto text = readPlanFile(file);
    REQUIRE(text);
    const auto plan = readPlan(*text);
    INFO((plan ? std::string() : plan.error()));
    REQUIRE(plan);
    const PlannedFight fight = playPlan(*plan);
    const PlanSheet sheet(*plan, fight);
    const auto names = [&](const std::vector<size_t>& players) {
        std::string all;
        for (const size_t p : players) all += " " + plan->players[p].name;
        return all;
    };
    for (size_t i = 0; i < plan->moves.size(); ++i) {
        const SheetFrame& frame = sheet.frame(i);
        if (frame.walk.late) std::cout << "late " << frame.at << ": " << sheet.titleOf(plan->moves[i].who) << " there at " << frame.walk.there << "\n";
    }
    for (const SheetJob& job : sheet.jobs()) {
        if (job.twoPlaces) std::cout << "two places: " << job.job->id << " and " << sheet.jobs()[job.clashJob].job->id << " " << plan->players[job.clashPlayer].name << "\n";
        if (job.tooSoon) std::cout << "too soon: " << job.job->id << " after " << sheet.jobs()[*job.tooSoon].job->id << "\n";
        if (!job.placed && job.job->does != Does::Kick) std::cout << "no place: " << job.job->id << "\n";
    }
    for (size_t c = 0; c < sheet.casts().size(); ++c) {
        if (const auto hit = hitBy(*plan, sheet, c); !hit.empty()) std::cout << "hit " << sheet.casts()[c].begins << " " << sheet.casts()[c].cast->id << ":" << names(hit) << "\n";
    }
    for (const CrowdCheck& check : crowdChecks(*plan, sheet)) {
        for (const Huddle& huddle : huddlesOf(*plan, sheet, check, check.due)) {
            if (!huddle.right) std::cout << "wrong size " << check.due << " " << sheet.casts()[check.cast].cast->id << ":" << names(huddle.people) << "\n";
        }
    }
}

TEST_CASE("an enemy looks like something else from a moment on, and some are friends", "[fight-plan]") {
    FightPlan plan;
    plan.encounter = 1;
    plan.encounterName = "Boss";
    plan.seconds = 60;
    plan.enemies = {{.id = "boss", .name = "Boss", .npc = 1, .boss = true}, {.id = "friend", .name = "Friend", .npc = 2, .friendly = true, .at = {5, 0}, .until = Moment{{}, 20}}};
    looksLike(plan, "boss", 300, 40);
    looksLike(plan, "boss", 200, 10);
    looksLike(plan, "boss", 250, 10);              // another choice for the same moment
    plan.enemies[0].bodies[1].size = 2.5;
    REQUIRE(plan.enemies[0].bodies.size() == 2);
    const auto again = readPlan(writePlan(plan));
    INFO((again ? std::string() : again.error()));
    REQUIRE(again);
    CHECK(*again == plan);
    const PlannedFight fight = playPlan(plan);
    const auto& bodies = fight.bodies.at(std::string(fight.guids.at("boss")));
    REQUIRE(bodies.size() == 2);
    CHECK((bodies[0].fromMs == 10000 && bodies[0].body == 250 && bodies[0].size == 1));
    CHECK((bodies[1].fromMs == 40000 && bodies[1].body == 300 && bodies[1].size == 2.5f));
    // Whoever is on our side leaves without dying
    CHECK(fight.data->hostileGuids.size() == 1);
    CHECK(fight.data->deathEvents.empty());
    std::swap(plan.enemies[0].bodies[0], plan.enemies[0].bodies[1]);
    CHECK_FALSE(readPlan(writePlan(plan)));
}

TEST_CASE("nobody soaks twice in a row when the first one leaves something", "[fight-plan][plan-edit]") {
    FightPlan plan;
    plan.encounter = 1;
    plan.encounterName = "Boss";
    plan.seconds = 100;
    plan.enemies = {{.id = "boss", .name = "Boss", .npc = 1, .boss = true}};
    for (int i = 0; i < 4; ++i) plan.players.push_back({"p" + std::to_string(i), "P" + std::to_string(i), 63});
    for (int i = 0; i < 4; ++i) {
        const std::string n = std::to_string(i + 1);
        plan.casts.push_back({.id = "orb" + n, .by = "boss", .spell = 5, .name = "Orb", .at = {{}, 10 + i * 10.0}, .seconds = 3, .targets = {{"soak" + n, {}}}, .shows = 1});
        plan.jobs.push_back({.id = "soak" + n, .does = Does::Soak, .cast = "orb" + n, .rest = 25});
    }
    plan.assigned = {{"soak1", {"p0"}}, {"soak2", {"p1"}}, {"soak3", {"p0"}}, {"soak4", {"p1"}}};
    CHECK(readPlan(writePlan(plan))->jobs == plan.jobs);
    const auto soon = [&] {
        const PlannedFight fight = playPlan(plan);
        const PlanSheet sheet(plan, fight);
        std::vector<std::optional<size_t>> all;
        for (const SheetJob& job : sheet.jobs()) all.push_back(job.tooSoon);
        return all;
    };
    CHECK(soon() == std::vector<std::optional<size_t>>{std::nullopt, std::nullopt, 0, 1});
    for (Job& job : plan.jobs) job.rest = 20;
    CHECK(soon() == std::vector<std::optional<size_t>>(4));
    // Filling in leaves out whoever is still marked from before, or would be for the next
    for (Job& job : plan.jobs) job.rest = 25;
    const PlannedFight fight = playPlan(plan);
    const PlanSheet sheet(plan, fight);
    FightPlan filled = plan;
    giveToFree(filled, sheet, {"soak3"});
    CHECK((filled.assigned["soak3"] == std::vector<std::string>{"p2"} || filled.assigned["soak3"] == std::vector<std::string>{"p3"}));
}

TEST_CASE("a boss that counts who stands together", "[fight-plan][plan-crowds]") {
    FightPlan plan;
    plan.encounter = 1;
    plan.encounterName = "Boss";
    plan.seconds = 60;
    plan.enemies = {{.id = "boss", .name = "Boss", .npc = 1, .boss = true}};
    const auto stand = [&](const std::string& who, Spot spot) {
        plan.players.push_back({who, who, 63});
        plan.moves.push_back({.who = {who}, .at = {{}, 0}, .to = {{}, spot}});
    };
    // Four in a row, each only close to the next, two by themselves and one alone
    for (int i = 0; i < 4; ++i) stand("row" + std::to_string(i), {i * 5.0, 0});
    stand("two", {0, 30});
    stand("three", {4, 30});
    stand("alone", {-30, 0});
    plan.casts = {{.id = "stars", .by = "boss", .spell = 5, .name = "Stars", .at = {{}, 10}, .seconds = 8, .fromCaster = true, .crowd = {.sizes = {{1, 1}, {4, 0}}}}};
    const auto wrongOnes = [&] {
        const PlannedFight fight = playPlan(plan);
        const PlanSheet sheet(plan, fight);
        std::vector<std::vector<size_t>> wrong;
        for (const CrowdCheck& check : crowdChecks(plan, sheet)) {
            for (const Huddle& huddle : huddlesOf(plan, sheet, check, check.due)) {
                if (!huddle.right) wrong.push_back(huddle.people);
            }
        }
        return wrong;
    };
    const auto again = readPlan(writePlan(plan));
    INFO((again ? std::string() : again.error()));
    REQUIRE(again);
    CHECK(again->casts == plan.casts);
    CHECK(wrongOnes() == std::vector<std::vector<size_t>>{{4, 5}});
    plan.casts[0].crowd.within = 3;                  // now everybody is alone
    CHECK(wrongOnes().empty());
    plan.casts[0].crowd = {.sizes = {{5, 0}}};
    CHECK(wrongOnes().size() == 3);

    // Whoever has the debuff has to be with one or two others when it goes off; the rest don't matter
    plan.casts[0].crowd = {};
    plan.casts[0].shows = 4;
    plan.casts[0].targets = {{"mark1", {}}, {"mark2", {}}};
    for (const char* id : {"mark1", "mark2"}) plan.jobs.push_back({.id = id, .does = Does::Debuff, .cast = "stars", .crowd = {.sizes = {{2, 3}}}});
    plan.assigned = {{"mark1", {"two"}}, {"mark2", {"alone"}}};
    CHECK(readPlan(writePlan(plan))->jobs == plan.jobs);
    CHECK(wrongOnes() == std::vector<std::vector<size_t>>{{6}});
    plan.assigned["mark1"] = {"row2"};
    CHECK(wrongOnes() == std::vector<std::vector<size_t>>{{0, 1, 2, 3}, {6}});

    // Sizes nobody can make sense of
    for (const char* size : {"0", "3-2", "8++", "x", "2-", "-3"}) {
        std::string text = writePlan(plan);
        const size_t at = text.find("2-3");
        CHECK_FALSE(readPlan(text.replace(at, 3, size)));
    }
}

TEST_CASE("a part of the floor hits those who shouldn't be there for as long as it lasts", "[fight-plan][plan-areas]") {
    FightPlan plan;
    plan.encounter = 1;
    plan.encounterName = "Boss";
    plan.seconds = 60;
    plan.players = {{"tank", "Tank", 73}, {"left", "Left", 63}, {"right", "Right", 64}};
    plan.enemies = {{.id = "boss", .name = "Boss", .npc = 1, .boss = true}};
    // The whole east side, which reaches the middle of the west side in the end
    plan.casts = {{.id = "side", .by = "boss", .spell = 5, .name = "Eclipse", .at = {{}, 5}, .seconds = 5, .targets = {{"", {50, 0}}}, .shows = 20,
                   .hits = Cast::Hits::Inside, .drifts = Spot{30, 0}, .width = 100, .length = 200, .turns = {0}}};
    const auto stand = [&](const char* who, Spot spot) { plan.moves.push_back({.who = {who}, .at = {{}, 0}, .to = {{}, spot}, .size = 2.5}); };
    stand("tank", {20, 0});
    stand("left", {-10, 0});
    stand("right", {5, 0});
    const auto again = readPlan(writePlan(plan));
    REQUIRE(again);
    const auto hits = [&](double t) { return areasAt(plan, PlanSheet(plan, playPlan(plan)), t).front().hits; };
    CHECK(hits(11) == std::vector<size_t>{0, 2});
    CHECK(hits(29) == std::vector<size_t>{0, 1, 2});
    // Its art goes with it
    const PlannedFight played = playPlan(plan);
    const auto worn = std::ranges::find(played.data->auraEvents, 5u, &AuraEvent::spell_id);
    REQUIRE(worn != played.data->auraEvents.end());
    float first = 0, last = 0;
    for (const ActorEvent& e : played.data->actorEvents) {
        if (e.source_guid != worn->target_guid) continue;
        if (first == 0) first = e.y_loc;
        last = e.y_loc;
    }
    CHECK(std::abs(first + 50) < 0.1);
    CHECK(std::abs(last + 30) < 0.5);
    plan.casts[0].spares = {"tanks"};
    CHECK(readPlan(writePlan(plan))->casts == plan.casts);
    CHECK(hits(11) == std::vector<size_t>{2});
    CHECK(hitBy(plan, PlanSheet(plan, playPlan(plan)), 0) == std::vector<size_t>{1, 2});
    // Safe behind something: everybody else is hit
    plan.casts[0] = {.id = "side", .by = "boss", .spell = 5, .name = "Crash", .at = {{}, 5}, .seconds = 5, .targets = {{"", {0, 0}}}, .shows = 2, .radius = 12, .hits = Cast::Hits::Outside};
    CHECK(hits(11) == std::vector<size_t>{0});
    plan.casts[0].hits = Cast::Hits::NotSaid;
    CHECK(areasAt(plan, PlanSheet(plan, playPlan(plan)), 11).empty());
}

TEST_CASE("one goes through its targets in order, or in the middle between them", "[fight-plan][plan-areas]") {
    FightPlan plan;
    plan.encounter = 1;
    plan.encounterName = "Boss";
    plan.seconds = 60;
    plan.players = {{"one", "One", 63}, {"two", "Two", 64}, {"three", "Three", 62}, {"between", "Between", 65}, {"beyond", "Beyond", 65}};
    plan.enemies = {{.id = "boss", .name = "Boss", .npc = 1, .boss = true}};
    plan.casts = {{.id = "arrow", .by = "boss", .spell = 5, .name = "Arrow", .at = {{}, 5}, .seconds = 5, .targets = {{"one", {}}, {"two", {}}, {"three", {}}}, .shows = 2,
                   .goes = Cast::Goes::Chain, .width = 2}};
    const auto stand = [&](const char* who, Spot spot) { plan.moves.push_back({.who = {who}, .at = {{}, 0}, .to = {{}, spot}, .size = 2.5}); };
    stand("one", {0, 10});
    stand("two", {30, 10});
    stand("three", {30, 40});
    stand("between", {15, 10});
    stand("beyond", {40, 10});
    const auto sheetOf = [&] { return PlanSheet(plan, playPlan(plan)); };
    CHECK(readPlan(writePlan(plan))->casts == plan.casts);
    auto areas = areasAt(plan, sheetOf(), 11);
    REQUIRE(areas.size() == 3);
    CHECK(areas[0].hits.empty());
    CHECK(areas[1].hits == std::vector<size_t>{3});
    CHECK(areas[2].hits.empty());
    // The middle of the three is at 20, 20
    plan.casts[0].goes = Cast::Goes::Middle;
    plan.casts[0].width = 0;
    plan.casts[0].radius = 12;
    plan.casts[0].hits = Cast::Hits::Inside;
    CHECK(readPlan(writePlan(plan))->casts == plan.casts);
    areas = areasAt(plan, sheetOf(), 11);
    REQUIRE(areas.size() == 1);
    CHECK(std::abs(areas[0].from.east - 20) < 0.1);
    CHECK(std::abs(areas[0].from.north - 20) < 0.1);
    CHECK(areas[0].hits == std::vector<size_t>{3});
}

TEST_CASE("a cast that somebody kicks never lands", "[fight-plan][plan-kick]") {
    FightPlan plan;
    plan.encounter = 1;
    plan.encounterName = "Boss";
    plan.seconds = 60;
    plan.players = {{"one", "One", 63}, {"two", "Two", 64}};
    plan.enemies = {{.id = "boss", .name = "Boss", .npc = 1, .boss = true}};
    plan.casts = {{.id = "bolt", .by = "boss", .spell = 5, .name = "Bolt", .at = {{}, 5}, .seconds = 3, .targets = {{"", {0, 0}}}, .shows = 4,
                   .hits = Cast::Hits::Inside, .width = 200, .turns = {0}}};
    const std::string first = addSlot(plan, "bolt", Does::Kick), second = addSlot(plan, "bolt", Does::Kick);
    REQUIRE(first != second);
    CHECK(readPlan(writePlan(plan))->jobs == plan.jobs);
    CHECK(plan.casts[0].targets.size() == 1);     // it isn't aimed at them
    CHECK(areasAt(plan, PlanSheet(plan, playPlan(plan)), 9).size() == 1);
    CHECK(playPlan(plan).data->dispelInterruptEvents.empty());
    plan.assigned[second] = {"two"};
    plan.assigned[first] = {"one"};
    CHECK(areasAt(plan, PlanSheet(plan, playPlan(plan)), 9).empty());
    const PlannedFight fight = playPlan(plan);
    REQUIRE(fight.data->dispelInterruptEvents.size() == 1);
    CHECK(fight.data->dispelInterruptEvents[0].source_name == "One");
    CHECK(fight.data->dispelInterruptEvents[0].timestamp_ms == 8000);
}

TEST_CASE("a pull is held against a plan", "[fight-plan][plan-check]") {
    using Is = Verdict::Is;
    PullSketch pull;
    pull.encounter = 1;
    pull.boss = "Boss";
    pull.seconds = 100;
    const auto person = [&](const char* name, std::vector<std::pair<double, Spot>> track) {
        PullSketch::Person one{.guid = name, .name = name, .spec = 63};
        for (const auto& [t, at] : track) one.track.push_back({t, at});
        pull.people.push_back(std::move(one));
    };
    const auto still = [](Spot spot) {
        std::vector<std::pair<double, Spot>> track;
        for (int t = 0; t <= 100; ++t) track.emplace_back(t, spot);
        return track;
    };
    person("Good", still({20, 0}));
    person("Far", still({0, 0}));
    // On the way: there 2 seconds after it lands
    std::vector<std::pair<double, Spot>> walk;
    for (int t = 0; t <= 100; ++t) walk.emplace_back(t, Spot{t < 20 ? 0.0 : (std::min)(30.0, (t - 20) * 3.0), 0});
    person("Late", walk);
    person("Dead", still({20, 0}));
    pull.people.back().dead = {{5, 200}};
    pull.units = {{.name = "Boss", .npc = 7, .boss = true}};
    const BossAbility slam{.spell = 9, .name = "Slam"};
    pull.casts = {{.by = 0, .at = 10, .seconds = 3, .ability = slam, .nth = 1}, {.by = 0, .at = 25, .seconds = 3, .ability = slam, .nth = 2}};

    FightPlan plan;
    plan.encounter = 1;
    plan.encounterName = "Boss";
    plan.seconds = 60;
    plan.players = {{"a", "Good", 63}, {"b", "Far", 63}, {"c", "Late", 63}, {"d", "Dead", 63}, {"e", "Elsewhere", 63}};
    plan.enemies = {{.id = "boss", .name = "Boss", .npc = 7, .boss = true}};
    // The plan has them at other times: it is the same spell, as often
    plan.casts = {{.id = "one", .by = "boss", .spell = 9, .name = "Slam", .at = {{}, 12}, .seconds = 3, .fromCaster = true},
                  {.id = "two", .by = "boss", .spell = 9, .name = "Slam", .at = {{}, 30}, .seconds = 3, .fromCaster = true},
                  {.id = "three", .by = "boss", .spell = 9, .name = "Slam", .at = {{}, 50}, .seconds = 3, .fromCaster = true}};
    const auto soak = [&](const char* cast, const char* who, Spot spot) {
        const std::string job = addJob(plan, cast, {.does = Does::Soak}, {who});
        plan.moves.push_back({.who = {job}, .at = {cast, 3}, .thereBy = true, .to = {{}, spot}, .size = 2.5});
        return job;
    };
    soak("one", "a", {20, 3});
    soak("one", "b", {20, 0});
    soak("one", "d", {20, 0});
    soak("one", "e", {20, 0});
    soak("two", "c", {30, 0});
    soak("three", "a", {0, 0});
    const PlanSheet sheet(plan, playPlan(plan));
    CHECK(matchCasts(plan, pull) == std::vector<std::optional<size_t>>{0, 1, std::nullopt});
    const PlanCheck check = checkPull(plan, sheet, pull);
    CHECK(check.skipped.empty());                // the pull was over by then
    REQUIRE(check.verdicts.size() == 4);         // Elsewhere wasn't there that night
    CHECK(check.verdicts[0].is == Is::There);
    CHECK(check.verdicts[1].is == Is::Away);
    CHECK(check.verdicts[1].away == 20);
    CHECK(check.verdicts[2].is == Is::Dead);
    CHECK_FALSE(check.verdicts[2].missed());
    CHECK(check.verdicts[3].is == Is::There);    // 24 yards by 28, 6 away
    plan.moves[4].close = 2;
    const PlanCheck strict = checkPull(plan, PlanSheet(plan, playPlan(plan)), pull);
    CHECK(strict.verdicts[3].is == Is::Late);
    CHECK(strict.verdicts[3].late == 1.5);
    // Half a second is on time
    plan.moves[4].at.seconds += 1;
    CHECK(checkPull(plan, PlanSheet(plan, playPlan(plan)), pull).verdicts[3].is == Is::There);
    plan.moves[4].at.seconds -= 1;
    // Stage one again after the intermission: the second slam is the first of that one
    pull.stages = {{0, "One", 1}, {15, "Between", 1.5}, {22, "One", 1}};
    plan.stages = {{"One", 1, {{}, 0}, {}}, {"Between", 1.5, {{}, 20}, {}}, {"One", 1, {{}, 28}, {}}};
    for (size_t i = 0; i < 3; ++i) plan.casts[i].nth = i == 2 ? 2 : 1;
    CHECK(matchCasts(plan, pull) == std::vector<std::optional<size_t>>{0, 1, std::nullopt});
    // It is judged at the pull's time, not the plan's
    CHECK(strict.verdicts[3].at == 28);
}

namespace {

// A raid night made up from a plan: the same plan played with other people picked, other timings, and mistakes that are
// written down as they are made. Played, it is a pull like one from a log.
struct MadeUpNight {
    using Is = Verdict::Is;
    std::mt19937 dice;
    FightPlan plan, pulled;
    std::map<std::pair<std::string, std::string>, Is> made;      // by job and person; who isn't in it was there
    std::set<std::string> skipped;                               // casts
    std::map<std::string, double> dead;                          // by player

    int number(int from, int to) { return std::uniform_int_distribution(from, to)(dice); }
    bool chance(int percent) { return number(1, 100) <= percent; }
    static Spot corner(int i, double out) { return {i % 2 ? out : -out, i / 2 ? out : -out}; }

    explicit MadeUpNight(unsigned seed) : dice(seed) {
        plan.encounter = 1;
        plan.encounterName = "Boss";
        plan.name = "Night";
        const uint16_t specs[] = {73, 66, 65, 257, 71, 72, 62, 63, 64, 253};
        for (int i = 0; i < 20; ++i) plan.players.push_back({"p" + std::to_string(i), "Raider" + std::to_string(i), specs[i % 10]});
        plan.enemies = {{.id = "boss", .name = "Boss", .npc = 77, .boss = true}};
        plan.moves.push_back({.who = {"everyone"}, .shape = Shape::Ring, .size = 5});
        // Two stages of the same: marks to run out with, spots to soak, one to bait at, and a place for everyone
        double t = 0;
        for (int stage = 0; stage < 2; ++stage) {
            plan.stages.push_back({stage ? "Two" : "One", stage + 1.0, {{}, t}, {}});
            for (int round = 0; round < 2; ++round) {
                for (int kind = 0; kind < 4; ++kind) {
                    t += 20;
                    addTurn("c" + std::to_string(plan.casts.size()), kind, t);
                }
            }
            t += 20;
        }
        plan.seconds = t + 20;
        std::map<std::pair<uint32_t, int>, uint32_t> nth;
        for (Cast& cast : plan.casts) cast.nth = ++nth[{cast.spell, cast.at.seconds > plan.stages[1].at.seconds}];
        pull();
    }

    void addTurn(const std::string& id, int kind, double t) {
        const char* names[] = {"Mark", "Meteor", "Charge", "Gather"};
        const Does does[] = {Does::Debuff, Does::Soak, Does::Bait, Does::Everyone};
        const int people[] = {4, 3, 1, 1};
        plan.casts.push_back({.id = id, .by = "boss", .spell = 100u + kind, .name = names[kind], .at = {{}, t}, .seconds = 3, .shows = 5, .fromCaster = true});
        for (int i = 0; i < people[kind]; ++i) {
            Job job{.does = does[kind]};
            if (kind == 0) job.whoever = {"healers", "melee", "ranged"}, job.debuff = 200, job.lasts = 6;
            const std::string slot = addJob(plan, id, job, {kind == 3 ? std::string("everyone") : "p" + std::to_string(2 + (plan.casts.size() * 3 + i) % 18)});
            const double due = kind == 0 ? 8 : kind == 2 ? 0 : 3;
            const Spot spot = kind == 3 ? Spot{0, 0} : corner(i + (kind == 2), kind == 0 ? 35 : 25);
            plan.moves.push_back({.who = {slot}, .at = {id, due}, .thereBy = true, .to = {{}, spot}, .size = 3, .speed = 12});
        }
    }

    void pull() {
        pulled = plan;
        // Somebody dies and isn't brought back
        if (chance(50)) {
            const std::string who = "p" + std::to_string(number(2, 19));
            dead[who] = number(30, static_cast<int>(plan.seconds) - 20);
            pulled.deaths.push_back({who, {{}, dead[who]}, std::nullopt});
        }
        // Everything comes a little earlier or later than planned, and so do the stages
        for (Cast& cast : pulled.casts) cast.at.seconds += number(-30, 30) / 10.0;
        pulled.stages[1].at.seconds += number(-30, 30) / 10.0;
        for (size_t c = 0; c < plan.casts.size(); ++c) {
            const Cast& cast = plan.casts[c];
            // The last of its kind in the first stage didn't come: a phase pushed early
            if (c >= 4 && c < 8 && chance(15)) {
                skipped.insert(cast.id);
                continue;
            }
            mistakes(cast);
        }
        for (const std::string& id : skipped) removeCast(pulled, id);
    }

    void mistakes(const Cast& cast) {
        std::vector<std::string> marked;
        for (const Job& job : plan.jobs) {
            if (job.cast != cast.id) continue;
            Move& move = *std::ranges::find(pulled.moves, std::vector<std::string>{job.id}, &Move::who);
            const double at = secondsOf(pulled, move.at);
            if (job.does == Does::Everyone) {
                // One of them doesn't come
                std::string away;
                if (chance(50)) {
                    away = "p" + std::to_string(number(0, 19));
                    pulled.moves.push_back({.who = {away}, .at = move.at, .thereBy = true, .until = Moment{cast.id, move.at.seconds + 6}, .to = {{}, corner(number(0, 3), 20)}, .size = 3, .speed = 20});
                }
                for (const Player& player : plan.players) note(job, player.id, player.id == away ? Is::Away : Is::There, at);
                continue;
            }
            std::string who = plan.assigned[job.id].front();
            if (job.does == Does::Debuff) {
                // The game picks somebody else than the plan's example, of those who live
                do who = "p" + std::to_string(number(2, 19));
                while (std::ranges::contains(marked, who) || (dead.contains(who) && dead[who] < at + 1));
                marked.push_back(who);
                pulled.assigned[job.id] = {who};
            }
            Is is = Is::There;
            if (chance(20)) {
                is = Is::Away;
                const double turn = number(0, 359) * 0.0174533, out = number(100, 140) / 10.0;     // past what is let go: 6 yards, and a quarter of a second of running
                move.to.spot = {move.to.spot.east + std::sin(turn) * out, move.to.spot.north + std::cos(turn) * out};
            } else if (job.does != Does::Debuff && chance(20)) {
                is = Is::Late;
                move.at.seconds += number(20, 35) / 10.0;
            } else if (chance(20)) {
                // Not quite on it is no mistake
                move.to.spot = {move.to.spot.east + number(-30, 30) / 10.0, move.to.spot.north + number(-30, 30) / 10.0};
            }
            note(job, who, is, at);
        }
    }

    void note(const Job& job, const std::string& who, Is is, double at) {
        if (dead.contains(who) && dead[who] <= at) is = Is::Dead;
        // Died on the way there
        else if (is == Is::Late && dead.contains(who) && dead[who] < at + 4) is = Is::Away;
        made[{job.id, playerCalled(plan, who)->name}] = is;
    }
};

}  // namespace

namespace {

struct Judged {
    std::map<Verdict::Is, int> seen;
    int skipped = 0, right = 0, wrong = 0, invented = 0, missed = 0, lost = 0;
};

// `every`: seconds between two positions of somebody, as in a log; 0 for all there are
PullSketch sketchOf(MadeUpNight& one, double every) {
    const auto readable = readPlan(writePlan(one.pulled));
    REQUIRE(readable);
    const PlannedFight played = playPlan(one.pulled);
    if (every > 0) {
        std::map<std::string, int32_t> next;
        std::erase_if(played.data->actorEvents, [&](const ActorEvent& e) {
            int32_t& due = next[std::string(e.source_guid)];
            if (e.timestamp_ms < due) return true;
            due = e.timestamp_ms + static_cast<int32_t>(every * one.number(500, 1500));
            return false;
        });
    }
    PullInfo info;
    info.encounter = 1;
    info.boss = "Boss";
    info.npc = 77;
    info.seconds = one.pulled.seconds;
    info.middle = Spot{one.pulled.middleX, one.pulled.middleY};
    info.ability = [](uint32_t spell) {
        const char* names[] = {"Mark", "Meteor", "Charge", "Gather"};
        return BossAbility{.spell = spell, .name = spell == 200 ? names[0] : spell >= 100 && spell < 104 ? names[spell - 100] : ""};
    };
    info.soak = [](uint32_t) { return PullInfo::Soak::Unknown; };
    for (const FightStage& stage : one.pulled.stages) info.set.push_back({stage.at.seconds, stage.name, stage.phase});
    return fight_plan::sketchOf(*played.data, info);
}

Judged judgeNights(unsigned nights, double every) {
    Judged all;
    for (unsigned night = 0; night < nights; ++night) {
        MadeUpNight one(night);
        INFO("night " << night);
        const PullSketch sketch = sketchOf(one, every);
        const PlanSheet sheet(one.plan, playPlan(one.plan));
        const PlanCheck check = checkPull(one.plan, sheet, sketch);

        std::set<std::string> missing;
        for (const size_t c : check.skipped) missing.insert(one.plan.casts[c].id);
        CHECK(missing == one.skipped);
        all.skipped += static_cast<int>(missing.size());
        std::set<std::pair<std::string, std::string>> found;
        for (const Verdict& verdict : check.verdicts) {
            const std::pair key(one.plan.jobs[verdict.job].id, sketch.people[verdict.person].name);
            CHECK(found.insert(key).second);
            ++all.seen[verdict.is];
            const auto truth = one.made.find(key);
            INFO(key.first << " " << key.second << " at " << verdict.at << ", away " << verdict.away << ", late " << verdict.late);
            REQUIRE(truth != one.made.end());
            const bool same = verdict.is == truth->second, mistake = truth->second == Verdict::Is::Late || truth->second == Verdict::Is::Away;
            if (every <= 0) CHECK(static_cast<int>(verdict.is) == static_cast<int>(truth->second));
            ++(same ? all.right : all.wrong);
            all.invented += verdict.missed() && !mistake;
            all.missed += !verdict.missed() && mistake;
        }
        for (const auto& [key, is] : one.made) all.lost += !found.contains(key);
    }
    std::cout << "made-up nights, a position every " << every << " s: right " << all.right << ", wrong " << all.wrong << " (invented " << all.invented << ", missed " << all.missed
              << "), not judged " << all.lost << ", late " << all.seen[Verdict::Is::Late] << ", away " << all.seen[Verdict::Is::Away] << ", dead " << all.seen[Verdict::Is::Dead]
              << ", casts skipped " << all.skipped << "\n";
    return all;
}

}  // namespace

TEST_CASE("a melee and somebody else every time is no luck", "[fight-plan][plan-from-pull]") {
    const auto poolsAfter = [](int casts) {
        MadeUpPull pull;
        pull.data.spellCastEvents.clear();
        pull.data.auraEvents.clear();
        for (int wave = 0; wave < casts; ++wave) {
            const double t = 2 + 7 * wave;
            pull.cast(kStars, t, t + 1);
            for (const size_t i : {size_t(4 + wave % 2), size_t(6 + wave % 4)}) {
                pull.aura(i, t + 1, AuraEventType::Applied);
                pull.aura(i, t + 6, AuraEventType::Removed);
            }
        }
        const FightPlan plan = planFrom(sketchOf(pull.data, pull.info), 0, 45, "Start");
        std::set<std::vector<std::string>> pools;
        for (const Job& job : plan.jobs) {
            if (job.debuff == kMark) pools.insert(job.whoever);
        }
        return pools;
    };
    CHECK(poolsAfter(6) == std::set<std::vector<std::string>>{{"melee"}, {"ranged"}});
    CHECK(poolsAfter(3) == std::set<std::vector<std::string>>{{"melee", "ranged"}});
}

TEST_CASE("somebody steps in for a soaker who got the debuff", "[fight-plan][plan-check]") {
    using Is = Verdict::Is;
    PullSketch pull;
    pull.encounter = 1;
    pull.boss = "Boss";
    pull.seconds = 40;
    const auto person = [&](const char* name, Spot spot) {
        PullSketch::Person one{.guid = name, .name = name, .spec = 63};
        for (int t = 0; t <= 40; ++t) one.track.push_back({static_cast<double>(t), spot});
        pull.people.push_back(std::move(one));
    };
    person("Soaker", {-20, 0});                  // out with the debuff
    person("Busy", {0, 0});                      // the first to step in, but has it too
    person("Next", {20, 0});                     // is there for it
    pull.units = {{.name = "Boss", .npc = 7, .boss = true}};
    PullSketch::Cast curse{.by = 0, .at = 8, .seconds = 1, .ability = {.spell = 5, .name = "Curse"}, .nth = 1};
    for (const size_t who : {size_t(0), size_t(1)}) curse.tasks.push_back({.does = Does::Debuff, .person = who, .debuff = 55, .lasts = 8, .by = 9, .until = 9});
    pull.casts = {curse, {.by = 0, .at = 10, .seconds = 3, .ability = {.spell = 9, .name = "Slam"}, .nth = 1}};

    FightPlan plan;
    plan.encounter = 1;
    plan.encounterName = "Boss";
    plan.seconds = 40;
    plan.players = {{"a", "Soaker", 63}, {"b", "Busy", 63}, {"c", "Next", 63}};
    plan.enemies = {{.id = "boss", .name = "Boss", .npc = 7, .boss = true}};
    plan.casts = {{.id = "curse", .by = "boss", .spell = 5, .name = "Curse", .at = {{}, 8}, .seconds = 1},
                  {.id = "slam", .by = "boss", .spell = 9, .name = "Slam", .at = {{}, 10}, .seconds = 3, .fromCaster = true}};
    addJob(plan, "curse", {.does = Does::Debuff, .whoever = {"everyone"}, .debuff = 55}, {"c"});
    const std::string soak = addJob(plan, "slam", {.does = Does::Soak}, {"a"});
    plan.moves.push_back({.who = {soak}, .at = {"slam", 3}, .thereBy = true, .to = {{}, {20, 0}}, .size = 2.5});
    const auto verdicts = [&] { return checkPull(plan, PlanSheet(plan, playPlan(plan)), pull).verdicts; };
    CHECK(verdicts().empty());                   // nobody to blame
    standIn(plan, soak, "b");
    standIn(plan, soak, "c");
    CHECK(readPlan(writePlan(plan))->jobs == plan.jobs);
    REQUIRE(verdicts().size() == 1);
    CHECK(verdicts()[0].person == 2);
    CHECK(verdicts()[0].is == Is::There);
    CHECK(verdicts()[0].steppedIn);
    // Didn't come
    for (auto& point : pull.people[2].track) point.at = {-10, 0};
    REQUIRE(verdicts().size() == 1);
    CHECK(verdicts()[0].is == Is::Away);
    // Without the debuff it is the soaker's own
    pull.casts[0].tasks.clear();
    REQUIRE(verdicts().size() == 1);
    CHECK(verdicts()[0].person == 0);
    CHECK(verdicts()[0].is == Is::Away);
    // Dead: the first who is free
    pull.people[0].dead = {{5, 40}};
    REQUIRE(verdicts().size() == 2);
    CHECK(verdicts()[0].is == Is::Dead);
    CHECK(verdicts()[1].person == 1);
    // Somebody who gets the job doesn't step in for it
    giveJob(plan, soak, {"b"});
    CHECK(jobCalled(plan, soak)->instead == std::vector<std::string>{"c"});
}

TEST_CASE("who keeps missing the same thing is found over many pulls", "[fight-plan][plan-check][made-up]") {
    // The same plan each time, other mistakes
    std::vector<PullSketch> pulls;
    using Key = std::tuple<std::string, uint32_t>;
    std::map<Key, std::set<size_t>> missed, judged;
    std::map<Key, size_t> misses;
    std::optional<FightPlan> plan;
    for (size_t pull = 0; pull < 12; ++pull) {
        MadeUpNight one(static_cast<unsigned>(500 + pull));
        if (!plan) plan = one.plan;
        REQUIRE(*plan == one.plan);
        pulls.push_back(sketchOf(one, 0));
        for (const auto& [key, is] : one.made) {
            if (is == Verdict::Is::Dead || is == Verdict::Is::Unknown) continue;
            const Key who{key.second, castCalled(*plan, jobCalled(*plan, key.first)->cast)->spell};
            judged[who].insert(pull);
            if (is == Verdict::Is::There) continue;
            missed[who].insert(pull);
            ++misses[who];
        }
    }
    std::erase_if(missed, [](const auto& one) { return one.second.size() < 2; });
    const PlanSheet sheet(*plan, playPlan(*plan));
    const NightCheck night = checkNight(*plan, sheet, pulls);
    const std::vector<Habit>& habits = night.habits;
    CHECK(night.elsewhere == 0);
    // All of them 30 yards from where the plan has them: that is the plan's, not theirs. Casts for a few people still count.
    std::vector<PullSketch> moved(pulls.begin(), pulls.begin() + 2);
    for (PullSketch& pull : moved) {
        for (auto& person : pull.people) {
            for (auto& point : person.track) point.at.east += 30;
        }
    }
    const NightCheck other = checkNight(*plan, sheet, moved);
    size_t gathered = 0;
    for (const PullSketch& pull : moved) gathered += static_cast<size_t>(std::ranges::count_if(pull.casts, [](const auto& cast) { return cast.ability.spell == 103; }));
    CHECK(other.elsewhere == gathered);
    CHECK(std::ranges::none_of(other.habits, [&](const Habit& habit) { return castCalled(*plan, plan->jobs[habit.job].cast)->spell == 103; }));
    CHECK(habits.size() == missed.size());
    CHECK(habits.size() > 5);
    size_t before = 99;
    for (const Habit& habit : habits) {
        const Key who{habit.person, castCalled(*plan, plan->jobs[habit.job].cast)->spell};
        INFO(habit.person << " " << std::get<1>(who));
        REQUIRE(missed.contains(who));
        CHECK(habit.missedIn == missed[who].size());
        CHECK(habit.judgedIn == judged[who].size());
        CHECK(habit.misses.size() == misses[who]);
        CHECK(habit.missedIn <= before);
        CHECK(std::ranges::any_of(habit.misses, [&](const Habit::Miss& miss) { return miss.verdict.job == habit.job; }));
        before = habit.missedIn;
    }
}

TEST_CASE("the mistakes of a made-up night are all found, and no others", "[fight-plan][plan-check][made-up]") {
    Judged all = judgeNights(30, 0);
    CHECK(all.wrong == 0);
    CHECK(all.lost == 0);
    // There was something of everything
    CHECK(all.seen[Verdict::Is::Late] > 20);
    CHECK(all.seen[Verdict::Is::Away] > 20);
    CHECK(all.seen[Verdict::Is::Dead] > 5);
    CHECK(all.seen[Verdict::Is::Unknown] == 0);
    CHECK(all.skipped > 5);
}

// By hand, it takes minutes
TEST_CASE("a thousand made-up nights, and some with as few positions as a log", "[.made-up-many]") {
    judgeNights(300, 0);
    for (const double every : {0.5, 1.0, 2.0}) judgeNights(100, every);
}

TEST_CASE("a pull says who was linked to whom", "[fight-plan][plan-from-pull][plan-links]") {
    const MadeUpPull pull = linkedPull(true);
    const FightPlan plan = planFrom(sketchOf(pull.data, pull.info), 0, 45, "Net");
    const auto again = readPlan(writePlan(plan));
    INFO((again ? std::string() : again.error()));
    REQUIRE(again);
    CHECK(*again == plan);
    REQUIRE(plan.jobs.size() == 7);
    CHECK(std::ranges::all_of(plan.jobs, [](const Job& job) { return job.does == Does::Linked && job.name == "Net" && job.lasts == 6; }));
    const PlannedFight fight = playPlan(plan);
    const PlanSheet sheet(plan, fight);
    const std::vector<Ring> rings = ringsOf(plan, sheet);
    REQUIRE(rings.size() == 1);
    CHECK(rings[0].jobs == std::vector<size_t>{0, 1, 2, 3, 4, 5, 6});
    CHECK_THAT(rings[0].from, WithinAbs(16, 0.06));
    CHECK_THAT(rings[0].due, WithinAbs(22, 0.06));
    // All knots as it comes, none by the time they should be done
    CHECK(crossingsOf(spotsOf(plan, sheet, rings[0], rings[0].from)).size() == 14);
    CHECK(crossingsOf(spotsOf(plan, sheet, rings[0], rings[0].due)).empty());
}

TEST_CASE("who gets something for being in the wrong place has no job", "[fight-plan][plan-from-pull]") {
    // Five times it comes: twice on four of them, else on one. It ends when they do something about it, or after 5 seconds.
    for (const bool ownDoing : {true, false}) {
        MadeUpPull pull;
        pull.data.auraEvents.clear();
        pull.data.spellCastEvents.clear();
        size_t nth = 0;
        for (const double begins : {6.0, 13.0, 20.0, 27.0, 34.0}) {
            pull.cast(kStars, begins, begins + 1);
            const size_t many = begins == 6 || begins == 27 ? 4 : 1;
            for (size_t who = 4; who < 4 + many; ++who, ++nth) {
                pull.aura(who, begins + 1, AuraEventType::Applied);
                pull.aura(who, begins + 1 + (ownDoing ? 2.2 + 0.9 * static_cast<double>(nth * 4 % 5) : 5), AuraEventType::Removed);
            }
        }
        std::ranges::stable_sort(pull.data.auraEvents, {}, &AuraEvent::timestamp_ms);
        const FightPlan plan = planFrom(sketchOf(pull.data, pull.info), 0, 45, "Strays");
        CHECK(plan.jobs.size() == (ownDoing ? 8 : 11));
    }
}

// Every 24 seconds two of them stand in a beam each, and two others take over after 6 seconds. The debuff stays on them.
static FightPlan beamPlan(bool sameSpots) {
    MadeUpPull pull;
    pull.data.auraEvents.clear();
    pull.data.spellCastEvents.clear();
    constexpr uint32_t kBeam = 904;
    const auto known = pull.info.ability;
    pull.info.ability = [known](uint32_t spell) {
        BossAbility one = known(spell);
        if (spell == kBeam) one.name = "Beam";
        return one;
    };
    const auto spotOf = [&](size_t who, int round) {
        const double east = who % 2 == 0 ? 20 : -20;
        return sameSpots ? Spot{east, 15} : Spot{east, 15.0 - 12 * round};
    };
    for (int round = 0; round < 2; ++round) {
        const double begins = 10 + 24 * round;
        pull.cast(kStars, begins, begins);
        for (size_t who = 4; who < 8; ++who) {
            const double from = begins + (who < 6 ? 3 : 9);
            for (int tick = 0; tick < 6; ++tick) {
                pull.aura(who, from + tick, round == 0 && tick == 0 ? AuraEventType::Applied : AuraEventType::AppliedDose);
                pull.data.auraEvents.back().spell_id = kBeam;
            }
            for (ActorEvent& at : pull.data.actorEvents) {
                const double t = at.timestamp_ms / 1000.0;
                if (at.source_guid != pull.guids[who] || t < from - 0.3 || t > from + 5.3) continue;
                at.x_loc = static_cast<float>(1000 + spotOf(who, round).north);
                at.y_loc = static_cast<float>(500 - spotOf(who, round).east);
            }
        }
    }
    return planFrom(sketchOf(pull.data, pull.info), 0, 49, "Beams");
}

TEST_CASE("people who take turns in something that keeps stacking each have a turn", "[fight-plan][plan-from-pull]") {
    const FightPlan plan = beamPlan(true);
    std::vector<const Job*> turns;
    for (const Job& job : plan.jobs) {
        if (job.does == Does::Soak) turns.push_back(&job);
    }
    REQUIRE(turns.size() == 8);
    int first = 0;
    for (const Job* job : turns) {
        CHECK(job->name == "Beam");
        const Move* move = moveFor(plan, job->id);
        REQUIRE(move);
        CHECK_THAT(yards(move->to.spot, {0, 15}), WithinAbs(20, 0.2));
        CHECK((move->at == Moment{job->cast, 3} || move->at == Moment{job->cast, 9}));
        first += move->at == Moment{job->cast, 3};
    }
    CHECK(first == 4);
    // Somewhere else each time is nothing to plan for
    CHECK(std::ranges::none_of(beamPlan(false).jobs, [](const Job& job) { return job.does == Does::Soak; }));
}

TEST_CASE("a debuff that leaves everybody tangled links nobody", "[fight-plan][plan-from-pull][plan-links]") {
    const MadeUpPull pull = linkedPull(false);
    const FightPlan plan = planFrom(sketchOf(pull.data, pull.info), 0, 45, "Net");
    CHECK(std::ranges::none_of(plan.jobs, [](const Job& job) { return job.does == Does::Linked; }));
}
