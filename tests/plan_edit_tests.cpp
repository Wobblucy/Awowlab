// Changing a plan the way somebody does on the planner's page: whatever they do, the file is one the app can read, and
// every step can be taken back.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include "Core/Plan/NewPlan.h"
#include "Core/Plan/PlanAreas.h"
#include "Core/Plan/PlanDesk.h"
#include "Core/Plan/PlanSpells.h"
#include "Core/Plan/PlanMoments.h"
#include "Core/Plan/PlanNames.h"
#include "Core/Plan/PlanTake.h"

#include <rapidjson/document.h>

#include <algorithm>
#include <cstdlib>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <set>
#include <string>
#include <vector>

using namespace fight_plan;
using Catch::Matchers::WithinAbs;

namespace {

FightPlan planFrom(const std::string& json) {
    auto plan = readPlan(json);
    INFO((plan ? std::string() : plan.error()));
    REQUIRE(plan);
    return std::move(*plan);
}

FightPlan fixture(const std::string& name) {
    std::ifstream file(std::string(PLANS_DIR) + "/" + name, std::ios::binary);
    REQUIRE(file);
    return planFrom(std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>()));
}

FightPlan freshPlan() {
    NewPlan wanted;
    wanted.boss = raidBosses()[1];
    wanted.bossName = "Test Boss";
    wanted.stage = "Stage One";
    wanted.phase = 1;
    return startEmpty(wanted);
}

const Move& moveOf(const PlanDesk& desk, const Names& who, double t) {
    const auto frame = frameAt(desk.plan(), desk.sheet(), who, t);
    REQUIRE(frame);
    return desk.plan().moves[*frame];
}

double at(const PlanDesk& desk, const Moment& moment) { return secondsOf(desk.plan(), moment); }

// A beam at a random player and a pair of soaks, on a plan made from nothing
struct Table {
    PlanDesk desk{freshPlan()};
    std::string beam, soak;

    Table() {
        BossAbility beamAbility{.spell = 100, .name = "Beam", .needs = Needs::Players, .seconds = 3, .shows = 1, .fromCaster = true};
        BossAbility soakAbility{.spell = 200, .name = "Orbs", .needs = Needs::Soak, .players = 2, .seconds = 4, .shows = 2, .radius = 6};
        REQUIRE(desk.change(Did::AddCast, 10, [&](FightPlan& plan) { beam = addCast(plan, beamAbility, 10); }));
        REQUIRE(desk.change(Did::AddCast, 20, [&](FightPlan& plan) { soak = addCast(plan, soakAbility, 20); }));
    }
    std::vector<Job> jobsOf(const std::string& cast) const {
        std::vector<Job> jobs;
        for (const Job& job : desk.plan().jobs) {
            if (job.cast == cast) jobs.push_back(job);
        }
        return jobs;
    }
    void drag(const Names& who, double t, Spot by) {
        INFO(who.front() << " at " << t);
        REQUIRE(desk.change(Did::Move, t, [&](FightPlan& plan) { moveBy(plan.moves[frameFor(plan, desk.sheet(), who, t)], by); }));
    }
};

}  // namespace

TEST_CASE("with the raid in two places a boss picks those who are with it", "[fight-plan][plan-edit]") {
    PlanDesk desk(freshPlan());
    REQUIRE(desk.change(Did::Group, 60, [](FightPlan& plan) {
        plan.seconds = 200;
        splitSides(plan, 60);
        splitWithTanks(plan, 60);
        plan.moves.push_back({.who = {"left"}, .at = {{}, 60}, .to = {{}, {-80, 0}}, .number = nextNumber(plan)});
        plan.moves.push_back({.who = {"right"}, .at = {{}, 60}, .to = {{}, {80, 0}}, .number = nextNumber(plan)});
        plan.enemies.push_back({.id = "queen", .name = "Queen", .boss = true, .at = {-80, 5}});
        plan.enemies.push_back({.id = "king", .name = "King", .boss = true, .at = {80, 5}});
    }));
    const auto isOn = [&](const std::string& cast, const char* side) {
        const Names people = membersOf(desk.plan(), {side}, 90);
        for (const Job& job : desk.plan().jobs) {
            if (job.cast != cast) continue;
            const Names has = membersOf(desk.plan(), {job.id}, 90);
            INFO(job.id);
            CHECK(has.size() == 1);
            CHECK(std::ranges::all_of(has, [&](const std::string& who) { return std::ranges::contains(people, who); }));
        }
    };
    for (const auto& [by, side] : {std::pair{"queen", "left"}, std::pair{"king", "right"}}) {
        std::string beam, hit, soak;
        const auto add = [&](std::string& id, BossAbility ability) {
            REQUIRE(desk.change(Did::AddCast, 90, [&](FightPlan& plan) {
                id = addCast(plan, ability, 90);
                castBy(plan, id, by);
            }));
        };
        add(beam, {.spell = 100, .name = std::string("Beam of the ") + by, .needs = Needs::Players, .players = 3, .seconds = 1, .shows = 1});
        isOn(beam, side);
        add(hit, {.spell = 101, .name = std::string("Hit of the ") + by, .needs = Needs::Tank, .seconds = 1, .shows = 1});
        isOn(hit, side);
        add(soak, {.spell = 102, .name = std::string("Orbs of the ") + by, .needs = Needs::Soak, .players = 2, .seconds = 1, .shows = 1});
        Names jobs;
        for (const Job& job : desk.plan().jobs) {
            if (job.cast == soak) jobs.push_back(job.id);
        }
        REQUIRE(desk.change(Did::Jobs, 90, [&](FightPlan& plan) { giveToFree(plan, desk.sheet(), jobs); }));
        isOn(soak, side);
        // All of them in one spot, but not in each other
        const Spot spot{by == std::string("queen") ? -70.0 : 70.0, 3};
        REQUIRE(desk.change(Did::Move, 90, [&](FightPlan& plan) { sendTogether(plan, desk.sheet(), jobs, spot); }));
        for (const std::string& job : jobs) {
            const Spot own = moveOf(desk, {job}, 91).to.spot;
            CHECK(std::hypot(own.east - spot.east, own.north - spot.north) < 4);
        }
        CHECK(moveOf(desk, {jobs[0]}, 91).to.spot != moveOf(desk, {jobs[1]}, 91).to.spot);
        // Whoever the planner picks stays, wherever they are
        const std::string other = membersOf(desk.plan(), {side == std::string("left") ? "right" : "left"}, 90).back();
        REQUIRE(desk.change(Did::Jobs, 90, [&](FightPlan& plan) { giveJob(plan, jobs.front(), {other}); }));
        CHECK(membersOf(desk.plan(), {jobs.front()}, 90) == Names{other});
    }
}

// ---- Moving people --------------------------------------------------------------------------------------------------

TEST_CASE("dragging a group makes a key frame at that moment, with their formation", "[fight-plan][plan-edit]") {
    PlanDesk desk(freshPlan());
    const size_t before = desk.plan().moves.size();
    REQUIRE(desk.change(Did::Move, 30, [&](FightPlan& plan) { moveBy(plan.moves[frameFor(plan, desk.sheet(), {"ranged"}, 30)], {10, 5}); }));
    REQUIRE(desk.plan().moves.size() == before + 1);
    const Move& move = moveOf(desk, {"ranged"}, 30);
    CHECK(move.at.seconds == 30);
    CHECK(move.thereBy);
    CHECK(move.to.spot == Spot{10, -12});
    CHECK(move.shape == Shape::Spread);
    CHECK(move.size == 9);
    CHECK(move.spread == 3);
    CHECK_FALSE(move.until);
    // Everybody is there on time, and they were where they were before they left
    CHECK(desk.sheet().frame(*frameAt(desk.plan(), desk.sheet(), {"ranged"}, 30)).walk.there <= 30.05);

    // The same moment again changes that one
    REQUIRE(desk.change(Did::Move, 30, [&](FightPlan& plan) { moveBy(plan.moves[frameFor(plan, desk.sheet(), {"ranged"}, 30)], {1, 0}); }));
    CHECK(desk.plan().moves.size() == before + 1);
    CHECK(moveOf(desk, {"ranged"}, 30).to.spot == Spot{11, -12});
}

TEST_CASE("the first key frames change at the start, not a second one beside them", "[fight-plan][plan-edit]") {
    PlanDesk desk(freshPlan());
    const size_t before = desk.plan().moves.size();
    REQUIRE(desk.change(Did::Move, 0, [&](FightPlan& plan) { moveBy(plan.moves[frameFor(plan, desk.sheet(), {"melee"}, 0)], {3, 0}); }));
    CHECK(desk.plan().moves.size() == before);
    CHECK_FALSE(moveOf(desk, {"melee"}, 0).thereBy);
}

TEST_CASE("one player sent off stays there, or comes back to the group when told to", "[fight-plan][plan-edit]") {
    PlanDesk desk(freshPlan());
    const std::string mage = desk.plan().players.back().id;
    REQUIRE(desk.change(Did::Move, 20, [&](FightPlan& plan) { moveBy(plan.moves[frameFor(plan, desk.sheet(), {mage}, 20)], {15, 0}); }));
    CHECK(whoMovesWith(desk.plan(), desk.sheet(), mage, 40) == Names{mage});
    const Spot away = desk.sheet().whereIs(mage, 20.5);
    CHECK_THAT(desk.sheet().whereIs(mage, 40).east, WithinAbs(away.east, 0.1));
    // Their group moving at the same time goes without them, and at another one takes them along
    REQUIRE(desk.change(Did::Move, 20, [&](FightPlan& plan) { moveBy(plan.moves[frameFor(plan, desk.sheet(), {"ranged"}, 20)], {0, 9}); }));
    CHECK_THAT(desk.sheet().whereIs(mage, 40).east, WithinAbs(away.east, 0.1));
    REQUIRE(desk.undo());
    REQUIRE(desk.change(Did::Move, 30, [&](FightPlan& plan) { moveBy(plan.moves[frameFor(plan, desk.sheet(), {"ranged"}, 30)], {0, 9}); }));
    CHECK(std::abs(desk.sheet().whereIs(mage, 40).east - away.east) > 5);
    REQUIRE(desk.undo());
    REQUIRE(desk.change(Did::Back, 20, [&](FightPlan& plan) { setBack(plan, *frameAt(plan, desk.sheet(), {mage}, 20), 5); }));
    CHECK(at(desk, *moveOf(desk, {mage}, 20).until) == 25);
    CHECK_THAT(desk.sheet().whereIs(mage, 40).east, WithinAbs(away.east - 15, 0.1));
    CHECK(whoMovesWith(desk.plan(), desk.sheet(), mage, 21) == Names{mage});
    CHECK(whoMovesWith(desk.plan(), desk.sheet(), mage, 40) == Names{"ranged"});
    CHECK(whoMovesWith(desk.plan(), desk.sheet(), desk.plan().players.front().id, 21) == Names{"tanks"});
}

TEST_CASE("a click takes who is clicked, and another one whoever is around them", "[fight-plan][plan-edit]") {
    PlanDesk desk(freshPlan());
    const std::string mage = desk.plan().players.back().id;
    CHECK(justThis(desk.plan(), desk.sheet(), mage, 20) == Names{mage});
    CHECK(groupAround(desk.plan(), desk.sheet(), mage, 20) == Names{"ranged"});
    CHECK(groupAround(desk.plan(), desk.sheet(), "boss", 20) == Names{"boss"});
    // Also once they went somewhere by themselves
    REQUIRE(desk.change(Did::Move, 20, [&](FightPlan& plan) { moveBy(plan.moves[frameFor(plan, desk.sheet(), {mage}, 20)], {15, 0}); }));
    CHECK(whoMovesWith(desk.plan(), desk.sheet(), mage, 21) == Names{mage});
    CHECK(groupAround(desk.plan(), desk.sheet(), mage, 21) == Names{"ranged"});
}

TEST_CASE("some people picked together keep how they stand", "[fight-plan][plan-edit]") {
    PlanDesk desk(freshPlan());
    const Names some{desk.plan().players[13].id, desk.plan().players[14].id, desk.plan().players[15].id};
    std::vector<Spot> stood;
    for (const std::string& id : some) stood.push_back(desk.sheet().whereIs(id, 25));
    REQUIRE(desk.change(Did::Move, 25, [&](FightPlan& plan) { moveBy(plan.moves[frameFor(plan, desk.sheet(), some, 25)], {0, 12}); }));
    for (size_t i = 0; i < some.size(); ++i) {
        const Spot now = desk.sheet().whereIs(some[i], 26);
        CHECK_THAT(now.east, WithinAbs(stood[i].east, 0.2));
        CHECK_THAT(now.north, WithinAbs(stood[i].north + 12, 0.2));
    }
}

TEST_CASE("the people of a group are that group", "[fight-plan][plan-edit]") {
    PlanDesk desk(freshPlan());
    Names healers;
    for (const Player& player : desk.plan().players) {
        if (roleOf(player.spec) == Role::Healer) healers.insert(healers.begin(), player.id);
    }
    CHECK(asGroup(desk.plan(), healers, 0) == Names{"healers"});
    healers.pop_back();
    CHECK(asGroup(desk.plan(), healers, 0) == healers);
    REQUIRE(desk.change(Did::Group, 0, [&](FightPlan& plan) { setGroup(plan, "three healers", healers, 0); }));
    CHECK(asGroup(desk.plan(), healers, 0) == Names{"three healers"});
}

TEST_CASE("a new key frame leaves the order of all the others alone", "[fight-plan][plan-edit]") {
    PlanDesk desk(fixture("stages.awplan"));
    const PlannedFight before = playPlan(desk.plan());
    std::vector<uint32_t> numbers;
    for (const Move& move : desk.plan().moves) numbers.push_back(move.number);
    REQUIRE(desk.change(Did::Move, 3, [&](FightPlan& plan) { moveBy(plan.moves[frameFor(plan, desk.sheet(), {"boss"}, 3)], {1, 1}); }));
    for (size_t i = 0; i < numbers.size(); ++i) CHECK(desk.plan().moves[i].number == numbers[i]);
    CHECK_FALSE(std::ranges::contains(numbers, desk.plan().moves.back().number));
}

TEST_CASE("another moment for a key frame takes its way back along", "[fight-plan][plan-edit]") {
    Table table;
    const std::string mage = table.desk.plan().players.back().id;
    table.drag({mage}, 20, {5, 0});
    const size_t frame = *frameAt(table.desk.plan(), table.desk.sheet(), {mage}, 20);
    REQUIRE(table.desk.change(Did::Time, 20, [&](FightPlan& plan) { setMoveTime(plan, frame, {{}, 32}); }));
    CHECK(at(table.desk, table.desk.plan().moves[frame].at) == 32);
    CHECK(at(table.desk, *table.desk.plan().moves[frame].until) == 37);

    // Tied to a cast it stays at the same time, and goes where that goes
    REQUIRE(table.desk.change(Did::Time, 32, [&](FightPlan& plan) { setMoveTime(plan, frame, tiedTo(plan, plan.moves[frame].at, table.beam)); }));
    CHECK(table.desk.plan().moves[frame].at.cast == table.beam);
    CHECK(at(table.desk, table.desk.plan().moves[frame].at) == 32);
    CHECK(at(table.desk, *table.desk.plan().moves[frame].until) == 37);
    REQUIRE(table.desk.change(Did::MoveCast, 10, [&](FightPlan& plan) { moveCast(plan, table.beam, {{}, 14}); }));
    CHECK(at(table.desk, table.desk.plan().moves[frame].at) == 36);
    CHECK(at(table.desk, *table.desk.plan().moves[frame].until) == 41);
    // And at a time of its own again
    REQUIRE(table.desk.change(Did::Time, 32, [&](FightPlan& plan) { setMoveTime(plan, frame, freeMoment(plan, plan.moves[frame].at)); }));
    CHECK(table.desk.plan().moves[frame].at == Moment{{}, 36});
}

TEST_CASE("there by and sets off at are two ways to say the same walk", "[fight-plan][plan-edit]") {
    Table table;
    table.drag({"ranged"}, 40, {12, 12});
    const size_t frame = *frameAt(table.desk.plan(), table.desk.sheet(), {"ranged"}, 40);
    const Walk walk = table.desk.sheet().frame(frame).walk;
    REQUIRE(table.desk.change(Did::Arrival, 40, [&](FightPlan& plan) { setThereBy(table.desk.sheet(), plan, frame, false); }));
    CHECK_FALSE(table.desk.plan().moves[frame].thereBy);
    CHECK_THAT(at(table.desk, table.desk.plan().moves[frame].at), WithinAbs(walk.leaves, 0.11));
    REQUIRE(table.desk.change(Did::Arrival, 40, [&](FightPlan& plan) { setThereBy(table.desk.sheet(), plan, frame, true); }));
    CHECK_THAT(at(table.desk, table.desk.plan().moves[frame].at), WithinAbs(walk.there, 0.4));
}

TEST_CASE("whoever has something else to do is said to be away", "[fight-plan][plan-edit]") {
    Table table;
    const std::string mage = table.desk.plan().players.back().id;
    table.drag({mage}, 20, {15, 0});
    table.drag({"ranged"}, 22, {0, -4});
    const size_t frame = *frameAt(table.desk.plan(), table.desk.sheet(), {"ranged"}, 22);
    const auto held = heldElsewhere(table.desk.plan(), table.desk.sheet(), frame);
    REQUIRE(held.size() == 1);
    CHECK(held[0].first == mage);
    CHECK_FALSE(table.desk.sheet().frame(frame).walk.late);   // and the others are there in time
    CHECK(table.desk.plan().moves[held[0].second].who == Names{mage});
}

// ---- Casts and jobs -------------------------------------------------------------------------------------------------

TEST_CASE("a cast comes with the jobs its spell needs", "[fight-plan][plan-edit]") {
    const auto jobsWith = [](Needs needs, int players) {
        PlanDesk desk(freshPlan());
        REQUIRE(desk.change(Did::AddCast, 58, [&](FightPlan& plan) { addCast(plan, {.spell = 9, .name = "Spell", .needs = needs, .players = players, .seconds = 4}, 58); }));
        CHECK(desk.plan().seconds == 67);       // it has room for the cast and a little more
        return desk.plan();
    };
    const FightPlan four = jobsWith(Needs::Players, 4);
    REQUIRE(four.jobs.size() == 4);
    CHECK(four.casts[0].targets.size() == 4);
    std::set<std::string> shown;
    for (const Job& job : four.jobs) {
        CHECK(job.whoever == Names{"healers", "melee", "ranged"});
        CHECK(job.debuff == 9);
        shown.insert(four.assigned.at(job.id).front());
    }
    CHECK(shown.size() == 4);                    // four people, not one of them twice
    const FightPlan tank = jobsWith(Needs::Tank, 1);
    REQUIRE(tank.jobs.size() == 1);
    CHECK(tank.assigned.at(tank.jobs[0].id) == Names{tank.players[0].id});
    const FightPlan soak = jobsWith(Needs::Soak, 2);
    REQUIRE(soak.jobs.size() == 2);
    CHECK(soak.jobs[0].does == Does::Soak);      // what it is, not a name somebody gave it
    CHECK(soak.jobs[1].does == Does::Soak);
    CHECK(soak.jobs[0].name.empty());
    CHECK(soak.assigned.empty());
    CHECK(jobsWith(Needs::Unknown, 1).jobs.size() == 1);
    CHECK(jobsWith(Needs::Nobody, 1).jobs.empty());
    CHECK(jobsWith(Needs::Floor, 1).jobs.empty());
}

TEST_CASE("moving a cast moves what its jobs do", "[fight-plan][plan-edit]") {
    Table table;
    const std::string soaker = table.jobsOf(table.soak)[0].id;
    table.drag({soaker}, 23, {-14, 0});
    // The first spot of a soak is for when it lands, and goes with the cast
    const size_t first = *frameAt(table.desk.plan(), table.desk.sheet(), {soaker}, 24);
    CHECK(table.desk.plan().moves[first].at == Moment{table.soak, 4});
    CHECK(table.desk.plan().moves[first].until == Moment{table.soak, 6});   // when its cast is over
    // One at a time of its own, from here on
    REQUIRE(table.desk.change(Did::Time, 24, [&](FightPlan& plan) {
        setMoveTime(plan, first, {{}, 23});
        setBack(plan, first, 3);
    }));
    table.drag({"melee"}, 23, {4, 0});
    const double back = at(table.desk, *moveOf(table.desk, {soaker}, 23).until);
    CHECK(back == 26);                           // when its cast is over
    const FightPlan before = table.desk.plan();
    REQUIRE(table.desk.change(Did::MoveCast, 20, [&](FightPlan& plan) { moveCast(plan, table.soak, {{}, 28}); }));
    CHECK(table.desk.undo());                    // the cast and all that went along are back at once
    CHECK(table.desk.plan() == before);
    CHECK(table.desk.redo());
    CHECK(at(table.desk, moveOf(table.desk, {soaker}, 31).at) == 31);
    CHECK(at(table.desk, *moveOf(table.desk, {soaker}, 31).until) == 34);
    CHECK(frameAt(table.desk.plan(), table.desk.sheet(), {"melee"}, 23));   // theirs isn't about the cast
    // One that is tied to the cast doesn't move twice
    const size_t frame = *frameAt(table.desk.plan(), table.desk.sheet(), {soaker}, 31);
    REQUIRE(table.desk.change(Did::Time, 31, [&](FightPlan& plan) { setMoveTime(plan, frame, tiedTo(plan, plan.moves[frame].at, table.soak)); }));
    REQUIRE(table.desk.change(Did::MoveCast, 28, [&](FightPlan& plan) { moveCast(plan, table.soak, {{}, 20}); }));
    CHECK(at(table.desk, table.desk.plan().moves[frame].at) == 23);
}

TEST_CASE("a cast can't be tied to itself", "[fight-plan][plan-edit]") {
    Table table;
    REQUIRE(table.desk.change(Did::MoveCast, 20, [&](FightPlan& plan) { moveCast(plan, table.soak, {table.beam, 10}); }));
    CHECK(waitsFor(table.desk.plan(), {table.soak, 1}, table.beam));
    CHECK_FALSE(table.desk.change(Did::MoveCast, 10, [&](FightPlan& plan) { moveCast(plan, table.beam, {table.soak, -10}); }));
    CHECK_FALSE(table.desk.change(Did::MoveCast, 10, [&](FightPlan& plan) { moveCast(plan, table.beam, {table.beam, 3}); }));
}

TEST_CASE("a cast that goes takes only its own things along", "[fight-plan][plan-edit]") {
    Table table;
    const std::string soaker = table.jobsOf(table.soak)[0].id;
    table.drag({soaker}, 23, {-14, 0});
    table.drag({"melee"}, 30, {4, 0});
    const size_t melee = *frameAt(table.desk.plan(), table.desk.sheet(), {"melee"}, 30);
    REQUIRE(table.desk.change(Did::Time, 30, [&](FightPlan& plan) { setMoveTime(plan, melee, tiedTo(plan, plan.moves[melee].at, table.soak)); }));
    REQUIRE(table.desk.change(Did::Caster, 20, [&](FightPlan& plan) { castByCopy(plan, table.soak, {20, 20}); }));
    REQUIRE(table.desk.plan().enemies.size() == 2);
    table.desk.picked = Picked::cast(table.soak);
    REQUIRE(table.desk.change(Did::RemoveCast, 20, [&](FightPlan& plan) { removeCast(plan, table.soak); }));
    const FightPlan& plan = table.desk.plan();
    CHECK(plan.casts.size() == 1);
    CHECK(plan.jobs.size() == 1);
    CHECK(plan.enemies.size() == 1);
    CHECK_FALSE(table.desk.picked);
    CHECK(std::ranges::none_of(plan.moves, [&](const Move& m) { return m.who == Names{soaker}; }));
    CHECK(moveOf(table.desk, {"melee"}, 30).at == Moment{{}, 30});
}

TEST_CASE("a cast is by the boss, or by a copy that is there for it", "[fight-plan][plan-edit]") {
    Table table;
    const auto by = [&] { return castCalled(table.desk.plan(), table.beam)->by; };
    REQUIRE(table.desk.change(Did::Caster, 10, [&](FightPlan& plan) { castByCopy(plan, table.beam, {-20, 0}); }));
    const std::string copy = by();
    REQUIRE(copy != "boss");
    CHECK(enemyCalled(table.desk.plan(), copy)->npc == enemyCalled(table.desk.plan(), "boss")->npc);
    CHECK(table.desk.sheet().isThere(copy, 10));
    CHECK_FALSE(table.desk.sheet().isThere(copy, 5));
    CHECK_FALSE(table.desk.sheet().isThere(copy, 20));
    // Clicking another spot moves that copy
    REQUIRE(table.desk.change(Did::Caster, 10, [&](FightPlan& plan) { castByCopy(plan, table.beam, {-10, 0}); }));
    CHECK(by() == copy);
    CHECK(enemyCalled(table.desk.plan(), copy)->at == Spot{-10, 0});
    CHECK(table.desk.plan().enemies.size() == 2);
    // A cast that takes longer keeps it there for longer
    REQUIRE(table.desk.change(Did::CastLength, 10, [&](FightPlan& plan) { setCastSeconds(plan, table.beam, 12); }));
    CHECK(table.desk.sheet().isThere(copy, 20));
    // The boss again: nobody needs the copy
    REQUIRE(table.desk.change(Did::Caster, 10, [&](FightPlan& plan) { castBy(plan, table.beam, "boss"); }));
    CHECK(table.desk.plan().enemies.size() == 1);
}

TEST_CASE("a cast is aimed at people, at the floor or at nobody", "[fight-plan][plan-edit]") {
    Table table;
    const std::string mage = table.desk.plan().players.back().id;
    const auto targets = [&] { return castCalled(table.desk.plan(), table.beam)->targets; };
    REQUIRE(table.desk.change(Did::Aim, 10, [&](FightPlan& plan) { aimAtPlayer(plan, table.beam, mage); }));
    const std::string job = targets().front().unit;
    CHECK(jobCalled(table.desk.plan(), job)->whoever.empty());
    CHECK(table.desk.plan().assigned.at(job) == Names{mage});
    table.drag({job}, 12, {9, 0});
    REQUIRE(table.desk.change(Did::Aim, 10, [&](FightPlan& plan) { aimAtFloor(plan, table.beam, {7, 7}); }));
    CHECK(table.jobsOf(table.beam).empty());
    CHECK(targets() == std::vector<Place>{{{}, {7, 7}}});
    CHECK(std::ranges::none_of(table.desk.plan().moves, [&](const Move& m) { return m.who == Names{job}; }));
    REQUIRE(table.desk.change(Did::Aim, 10, [&](FightPlan& plan) { aimAtPlayer(plan, table.beam, mage); }));
    REQUIRE(targets().size() == 1);
    CHECK(table.desk.plan().assigned.at(targets().front().unit) == Names{mage});
    REQUIRE(table.desk.change(Did::Aim, 10, [&](FightPlan& plan) { aimAtNobody(plan, table.beam); }));
    CHECK(targets().empty());
    CHECK(table.jobsOf(table.beam).empty());
}

TEST_CASE("another example is always somebody who is free, and comes round to all of them", "[fight-plan][plan-edit]") {
    Table table;
    const std::string job = table.jobsOf(table.beam)[0].id;
    const std::string orb = table.jobsOf(table.soak)[0].id;
    // A soak at the same time has one of them busy
    const std::string mage = table.desk.plan().players.back().id;
    REQUIRE(table.desk.change(Did::MoveCast, 20, [&](FightPlan& plan) { moveCast(plan, table.soak, {{}, 10}); }));
    REQUIRE(table.desk.change(Did::Jobs, 10, [&](FightPlan& plan) { giveJob(plan, orb, {mage}); }));
    std::set<std::string> shown;
    for (int i = 0; i < 17; ++i) {
        table.desk.change(Did::Jobs, 10, [&](FightPlan& plan) { showWithAnother(plan, job); });
        shown.insert(table.desk.plan().assigned.at(job).front());
    }
    CHECK(shown.size() == 17);                   // the eighteen who aren't tanks, without the mage
    CHECK_FALSE(shown.contains(mage));
}

TEST_CASE("the first turns say who does the others", "[fight-plan][plan-edit]") {
    Table table;
    for (const double t : {30.0, 40.0, 50.0}) {
        REQUIRE(table.desk.change(Did::Paste, t, [&](FightPlan& plan) { paste(plan, table.desk.sheet(), *copyOf(plan, table.desk.sheet(), Picked::cast(table.soak), 20), t); }));
    }
    const FightPlan& now = table.desk.plan();
    const auto ability = std::ranges::find(table.desk.sheet().abilities(), 200u, &SheetAbility::spell);
    REQUIRE(ability != table.desk.sheet().abilities().end());
    REQUIRE(ability->turns.size() == 4);
    const auto who = [&](size_t turn, size_t job) {
        const auto it = table.desk.plan().assigned.find(table.desk.plan().jobs[ability->turns[turn].jobs[job]].id);
        return it == table.desk.plan().assigned.end() ? Names{} : it->second;
    };
    std::vector<std::string> ids;
    for (const SheetTurn& turn : ability->turns) {
        for (const size_t job : turn.jobs) ids.push_back(now.jobs[job].id);
    }
    const auto keep = table.desk.now();          // `ability` points into it
    REQUIRE(table.desk.change(Did::Jobs, 20, [&](FightPlan& plan) {
        giveJob(plan, ids[0], {"p10"});
        giveJob(plan, ids[1], {"p11"});
        giveJob(plan, ids[2], {"p12"});
    }));
    REQUIRE(table.desk.change(Did::Jobs, 20, [&](FightPlan& plan) { fillIn(plan, table.desk.sheet(), 200, 2, false); }));
    CHECK(who(2, 0) == Names{"p10"});
    CHECK(who(2, 1) == Names{"p11"});
    CHECK(who(3, 0) == Names{"p12"});
    CHECK(who(3, 1).empty());
    REQUIRE(table.desk.change(Did::Jobs, 20, [&](FightPlan& plan) { fillIn(plan, table.desk.sheet(), 200, 1, false); }));
    CHECK(who(3, 0) == Names{"p10"});
    CHECK(who(1, 0) == Names{"p10"});
}

TEST_CASE("the page says which of a spell's casts it is, and who is needed twice", "[fight-plan][plan-edit]") {
    Table table;
    const std::string mage = table.desk.plan().players.back().id;
    REQUIRE(table.desk.change(Did::Paste, 40, [&](FightPlan& plan) { paste(plan, table.desk.sheet(), *copyOf(plan, table.desk.sheet(), Picked::cast(table.soak), 20), 40); }));
    CHECK(table.desk.sheet().casts()[0].title == "Beam");
    CHECK(table.desk.sheet().casts()[1].title == "Orbs 1");
    CHECK(table.desk.sheet().casts()[2].title == "Orbs 2");
    const std::vector<Job> orbs = table.jobsOf(table.soak);
    REQUIRE(table.desk.change(Did::Jobs, 20, [&](FightPlan& plan) {
        giveJob(plan, orbs[0].id, {mage});
        giveJob(plan, orbs[1].id, {mage});
    }));
    table.drag({orbs[0].id}, 23, {-14, 0});
    table.drag({orbs[1].id}, 23, {14, 0});
    const auto& jobs = table.desk.sheet().jobs();
    const size_t one = std::ranges::find(table.desk.plan().jobs, orbs[0].id, &Job::id) - table.desk.plan().jobs.begin();
    REQUIRE(jobs[one].twoPlaces);
    CHECK(table.desk.plan().players[jobs[one].clashPlayer].id == mage);
    CHECK(table.desk.plan().jobs[jobs[one].clashJob].id == orbs[1].id);
    CHECK(table.desk.sheet().alsoHas(jobs[one].clashPlayer, one) == std::vector<size_t>{jobs[one].clashJob});
}

// ---- Groups, stages, repeating --------------------------------------------------------------------------------------

TEST_CASE("a group can be other people from a new stage on", "[fight-plan][plan-edit]") {
    PlanDesk desk(freshPlan());
    const Names first{"p3", "p4"}, second{"p5", "p6"};
    REQUIRE(desk.change(Did::Group, 0, [&](FightPlan& plan) { setGroup(plan, "pair", first, 0); }));
    REQUIRE(desk.change(Did::Stage, 30, [&](FightPlan& plan) { addStage(plan, "Stage Two", "Stage One", 30); }));
    REQUIRE(desk.change(Did::Move, 40, [&](FightPlan& plan) { moveBy(plan.moves[frameFor(plan, desk.sheet(), second, 40)], {5, 0}); }));
    REQUIRE(desk.change(Did::Group, 40, [&](FightPlan& plan) { setGroup(plan, "pair", second, 40); }));
    CHECK(membersOf(desk.plan(), {"pair"}, 10) == first);
    CHECK(membersOf(desk.plan(), {"pair"}, 40) == second);
    CHECK(desk.plan().moves.back().who == Names{"pair"});   // their key frame is the group's
    REQUIRE(desk.change(Did::Rename, 40, [&](FightPlan& plan) { renameGroup(plan, "pair", "soakers"); }));
    CHECK(membersOf(desk.plan(), {"soakers"}, 40) == second);
    CHECK(desk.plan().moves.back().who == Names{"soakers"});
    CHECK(groupsOf(desk.plan()) == Names{"soakers"});
    REQUIRE(desk.undo());
    // Without the stage it is the first people all along
    REQUIRE(desk.change(Did::Stage, 40, [&](FightPlan& plan) { removeStage(plan, 1); }));
    CHECK(membersOf(desk.plan(), {"pair"}, 40) == first);
    CHECK_FALSE(nameIsFree(desk.plan(), "tanks"));
    CHECK_FALSE(nameIsFree(desk.plan(), "p3"));
    CHECK(nameIsFree(desk.plan(), "pair"));
}

TEST_CASE("a stretch of the fight again brings everything of it", "[fight-plan][plan-edit]") {
    Table table;
    const std::string orb = table.jobsOf(table.soak)[0].id;
    table.drag({orb}, 23, {-14, 0});
    table.drag({"ranged"}, 25, {0, -5});
    const size_t ranged = *frameAt(table.desk.plan(), table.desk.sheet(), {"ranged"}, 25);
    REQUIRE(table.desk.change(Did::Time, 25, [&](FightPlan& plan) { setMoveTime(plan, ranged, tiedTo(plan, plan.moves[ranged].at, table.soak)); }));
    REQUIRE(table.desk.change(Did::Caster, 10, [&](FightPlan& plan) { castByCopy(plan, table.beam, {-20, 0}); }));
    const InStretch part = inStretch(table.desk.plan(), table.desk.sheet(), 5, 30);
    CHECK(part.casts.size() == 2);
    CHECK(part.moves.size() == 2);
    REQUIRE(part.home.size() == 1);              // the ranged went somewhere for good
    CHECK(part.home[0].to.spot == Spot{0, -17});

    const size_t moves = table.desk.plan().moves.size();
    REQUIRE(table.desk.change(Did::Repeat, 5, [&](FightPlan& plan) { repeat(plan, table.desk.sheet(), {5, 30, 25, 2}); }));
    const FightPlan& plan = table.desk.plan();
    CHECK(plan.casts.size() == 6);
    CHECK(plan.jobs.size() == 9);
    CHECK(plan.moves.size() == moves + 2 * 3);
    CHECK(plan.enemies.size() == 4);
    std::vector<double> begins;
    for (const SheetCast& cast : table.desk.sheet().casts()) begins.push_back(cast.begins);
    CHECK(begins == std::vector<double>{10, 20, 35, 45, 60, 70});
    CHECK(plan.seconds >= 76);
    // The third time the ranged go with the third cast of the orbs, from where they were at the start of the stretch
    const Move& last = moveOf(table.desk, {"ranged"}, 75);
    CHECK(last.at.cast == table.desk.sheet().casts()[5].cast->id);
    CHECK(moveOf(table.desk, {"ranged"}, 55).to.spot == Spot{0, -17});
    CHECK_FALSE(table.desk.sheet().rows().empty());
}

TEST_CASE("who a cast spares, and an add's other look, come along in a copy", "[fight-plan][plan-edit]") {
    Table table;
    const std::string orb = table.jobsOf(table.soak)[0].id;
    REQUIRE(table.desk.change(Did::Jobs, 20, [&](FightPlan& plan) {
        Cast& soak = *std::ranges::find(plan.casts, table.soak, &Cast::id);
        soak.spares = {orb, "p10"};
        soak.by = "add";
        Enemy add = plan.enemies[0];
        add.id = "add";
        add.boss = false;
        add.from = {table.soak, 0};
        add.bodies = {{{table.soak, 2}, 146141, 1}};
        plan.enemies.push_back(std::move(add));
    }));
    const auto right = [&](const FightPlan& plan, const Cast& copy) {
        REQUIRE(copy.spares.size() == 2);
        CHECK(copy.spares[0] != orb);
        CHECK(std::ranges::find(plan.jobs, copy.spares[0], &Job::id)->cast == copy.id);
        CHECK(copy.spares[1] == "p10");
        CHECK(plan.enemies.back().bodies.at(0).from == Moment{copy.id, 2});
    };
    REQUIRE(table.desk.change(Did::Paste, 40, [&](FightPlan& plan) { paste(plan, table.desk.sheet(), *copyOf(plan, table.desk.sheet(), Picked::cast(table.soak), 20), 40); }));
    right(table.desk.plan(), table.desk.plan().casts.back());
    REQUIRE(table.desk.change(Did::Repeat, 15, [&](FightPlan& plan) { repeat(plan, table.desk.sheet(), {15, 30, 50, 1}); }));
    right(table.desk.plan(), table.desk.plan().casts.back());
}

TEST_CASE("odd and even soaks: the first two say who and where", "[fight-plan][plan-edit]") {
    Table table;
    for (const double t : {30.0, 40.0, 50.0}) {
        REQUIRE(table.desk.change(Did::Paste, t, [&](FightPlan& plan) { paste(plan, table.desk.sheet(), *copyOf(plan, table.desk.sheet(), Picked::cast(table.soak), 20), t); }));
    }
    const auto soaks = [&](size_t turn) {
        const auto casts = table.desk.sheet().abilities();
        const auto ability = std::ranges::find(casts, 200u, &SheetAbility::spell);
        std::vector<std::string> ids;
        for (const size_t job : ability->turns[turn].jobs) ids.push_back(table.desk.plan().jobs[job].id);
        return ids;
    };
    const auto odd = soaks(0), even = soaks(1);
    REQUIRE(table.desk.change(Did::Jobs, 20, [&](FightPlan& plan) {
        giveJob(plan, odd[0], {"p10"});
        giveJob(plan, even[0], {"p12"});
    }));
    table.drag({odd[0]}, 24, {-14, 0});
    table.drag({even[0]}, 34, {0, 18});
    const auto spotOf = [&](const std::string& job) { return std::ranges::find(table.desk.plan().moves, Names{job}, &Move::who)->to.spot; };
    const Spot first = spotOf(odd[0]), second = spotOf(even[0]);
    REQUIRE_FALSE(first == second);
    const size_t moves = table.desk.plan().moves.size();
    REQUIRE(table.desk.change(Did::Jobs, 20, [&](FightPlan& plan) { fillIn(plan, table.desk.sheet(), 200, 2, true); }));
    CHECK(table.desk.plan().assigned.at(soaks(2)[0]) == Names{"p10"});
    CHECK(table.desk.plan().assigned.at(soaks(3)[0]) == Names{"p12"});
    CHECK(spotOf(soaks(2)[0]) == first);
    CHECK(spotOf(soaks(3)[0]) == second);
    CHECK(table.desk.plan().moves.size() == moves + 2);
    // In place of those they have
    table.drag({soaks(2)[0]}, 44, {5, 5});
    REQUIRE(table.desk.change(Did::Jobs, 20, [&](FightPlan& plan) { fillIn(plan, table.desk.sheet(), 200, 2, true); }));
    CHECK(table.desk.plan().moves.size() == moves + 2);
    CHECK(spotOf(soaks(2)[0]) == first);
    // Like the one that is open, for those after it or for all
    const auto castOf = [&](size_t turn) { return std::ranges::find(table.desk.plan().jobs, soaks(turn)[0], &Job::id)->cast; };
    table.drag({soaks(2)[0]}, 44, {5, 5});
    const Spot moved = spotOf(soaks(2)[0]);
    REQUIRE(table.desk.change(Did::Jobs, 20, [&](FightPlan& plan) { fillLike(plan, table.desk.sheet(), castOf(2), true, true); }));
    CHECK(spotOf(soaks(3)[0]) == moved);
    CHECK(spotOf(soaks(2)[0]) == moved);
    CHECK(spotOf(soaks(0)[0]) == first);
    CHECK(spotOf(soaks(1)[0]) == second);
    REQUIRE(table.desk.change(Did::Jobs, 20, [&](FightPlan& plan) { fillLike(plan, table.desk.sheet(), castOf(2), false, true); }));
    for (size_t turn = 0; turn < 4; ++turn) CHECK(spotOf(soaks(turn)[0]) == moved);
    CHECK(table.desk.plan().moves.size() == moves + 2);
    // Each time as long after its own cast
    const Move& third = *std::ranges::find(table.desk.plan().moves, Names{soaks(2)[0]}, &Move::who);
    const Move& one = *std::ranges::find(table.desk.plan().moves, Names{odd[0]}, &Move::who);
    CHECK_THAT(at(table.desk, third.at) - at(table.desk, one.at), Catch::Matchers::WithinAbs(20, 1e-6));
}

TEST_CASE("copy and paste soaks through a fight with an intermission", "[fight-plan][plan-edit]") {
    // Three soaks in each phase one, each with two spots, and an intermission between
    Table table;
    BossAbility ability{.spell = 200, .name = "Orbs", .needs = Needs::Soak, .players = 2, .seconds = 4, .shows = 2, .radius = 6};
    std::vector<std::string> soaks{table.soak};
    for (const double t : {40.0, 60.0, 120.0, 140.0, 160.0}) {
        REQUIRE(table.desk.change(Did::AddCast, t, [&](FightPlan& plan) { soaks.push_back(addCast(plan, ability, t)); }));
    }
    REQUIRE(table.desk.change(Did::Stage, 80, [&](FightPlan& plan) { addStage(plan, "Intermission", "One", 80); }));
    REQUIRE(table.desk.change(Did::Stage, 110, [&](FightPlan& plan) { addStage(plan, "One", "", 110); }));
    const auto jobs = [&](size_t soak) {
        Names ids;
        for (const Job& job : table.jobsOf(soaks[soak])) ids.push_back(job.id);
        return ids;
    };
    const auto people = [&](size_t soak) {
        Names all = membersOf(table.desk.plan(), jobs(soak), 0);
        std::ranges::sort(all);
        return all;
    };
    const auto spots = [&](size_t soak) {
        std::vector<Spot> all;
        for (const std::string& id : jobs(soak)) all.push_back(std::ranges::find(table.desk.plan().moves, Names{id}, &Move::who)->to.spot);
        return all;
    };
    const auto rested = [&](size_t turn) {
        return std::ranges::all_of(jobs(turn), [&](const std::string& id) { return std::ranges::find(table.desk.plan().jobs, id, &Job::id)->rest == 45; });
    };
    const auto copyPaste = [&](size_t from, size_t to) {
        // What it leaves on people comes with it
        table.desk.change(Did::Jobs, 0, [&](FightPlan& plan) { for (Job& job : plan.jobs) if (std::ranges::contains(jobs(from), job.id)) job.rest = 45; });
        const auto clip = copyOf(table.desk.plan(), table.desk.sheet(), Picked::people(jobs(from)), 0);
        REQUIRE(clip);
        const size_t casts = table.desk.plan().casts.size();
        REQUIRE(table.desk.change(Did::Paste, 0, [&](FightPlan& plan) { CHECK(paste(plan, table.desk.sheet(), *clip, 0, Picked::people(jobs(to))) == Picked::people(jobs(to))); }));
        CHECK(rested(to));
        CHECK(table.desk.plan().casts.size() == casts);
    };

    // Soak 1 by hand: three on each spot
    const Names first = jobs(0);
    REQUIRE(table.desk.change(Did::Jobs, 20, [&](FightPlan& plan) {
        giveJob(plan, first[0], {"p5", "p6", "p12"});
        giveJob(plan, first[1], {"p7", "p13", "p14"});
    }));
    table.drag({first[0]}, 24, {-14, 0});
    table.drag({first[1]}, 24, {14, 0});
    // Soak 2: whoever hasn't been in one, as many, and where soak 1 was
    REQUIRE(table.desk.change(Did::Jobs, 40, [&](FightPlan& plan) { giveToFree(plan, table.desk.sheet(), jobs(1)); }));
    CHECK(people(1).size() == 6);
    for (const std::string& one : people(1)) {
        CHECK_FALSE(std::ranges::contains(people(0), one));
        CHECK_FALSE(std::ranges::contains(membersOf(table.desk.plan(), {"tanks"}, 0), one));
    }
    CHECK(spots(1) == spots(0));
    // Soak 3 is soak 1 again, and after the intermission it is 2, 1, 2
    copyPaste(0, 2);
    copyPaste(1, 3);
    copyPaste(0, 4);
    copyPaste(1, 5);
    for (const auto& [soak, like] : {std::pair(2, 0), std::pair(3, 1), std::pair(4, 0), std::pair(5, 1)}) {
        INFO("soak " << soak + 1);
        CHECK(people(soak) == people(like));
        CHECK(spots(soak) == spots(like));
        const Move& frame = *std::ranges::find(table.desk.plan().moves, Names{jobs(soak)[0]}, &Move::who);
        CHECK(frame.at.cast == soaks[soak]);
    }

    // Soak 4 is somewhere else: all of it moved, and turned by a quarter around its middle
    const std::vector<Spot> before = spots(3), others = spots(5);
    const Spot middle = middleOf(table.desk.plan(), table.desk.sheet(), jobs(3));
    REQUIRE(table.desk.change(Did::Move, 120, [&](FightPlan& plan) { moveAssignment(plan, table.desk.sheet(), jobs(3), {5, 10}, 90); }));
    const std::vector<Spot> after = spots(3);
    for (size_t i = 0; i < before.size(); ++i) {
        // What was east is south now
        CHECK_THAT(after[i].east - middle.east - 5, Catch::Matchers::WithinAbs(before[i].north - middle.north, 0.11));
        CHECK_THAT(after[i].north - middle.north - 10, Catch::Matchers::WithinAbs(-(before[i].east - middle.east), 0.11));
    }
    CHECK(spots(5) == others);
    CHECK(planFrom(writePlan(table.desk.plan())) == table.desk.plan());
}

TEST_CASE("only one of a cast's assignments is pasted", "[fight-plan][plan-edit]") {
    Table table;
    const auto jobsOfCast = [](const FightPlan& plan, const std::string& cast) {
        Names ids;
        for (const Job& job : plan.jobs) {
            if (job.cast == cast) ids.push_back(job.id);
        }
        return ids;
    };
    BossAbility ability{.spell = 200, .name = "Orbs", .needs = Needs::Soak, .players = 4, .seconds = 4, .shows = 2, .radius = 6};
    std::string second;
    REQUIRE(table.desk.change(Did::AddCast, 40, [&](FightPlan& plan) { second = addCast(plan, ability, 40); }));
    // The first cast has two of each here as well
    REQUIRE(table.desk.change(Did::Jobs, 20, [&](FightPlan& plan) {
        for (const std::string& cast : {table.soak, second}) {
            while (jobsOfCast(plan, cast).size() < 4) addJob(plan, cast, Job{.does = Does::Soak}, {});
            const Names ids = jobsOfCast(plan, cast);
            for (size_t i = 0; i < ids.size(); ++i) std::ranges::find(plan.jobs, ids[i], &Job::id)->name = i < 2 ? "Gold" : "Blue";
        }
        const Names ids = jobsOfCast(plan, table.soak);
        giveJob(plan, ids[2], {"p12"});
        giveJob(plan, ids[3], {"p13"});
    }));
    const Names from = jobsOfCast(table.desk.plan(), table.soak), to = jobsOfCast(table.desk.plan(), second);
    const auto clip = copyOf(table.desk.plan(), table.desk.sheet(), Picked::people({from[2], from[3]}), 0);
    REQUIRE(clip);
    // On the cast: with those of its name. On the others, when they are the ones that are picked
    for (const bool gold : {false, true}) {
        const Picked onto = gold ? Picked::people({to[0], to[1]}) : Picked::cast(second);
        REQUIRE(table.desk.change(Did::Paste, 0, [&](FightPlan& plan) { paste(plan, table.desk.sheet(), *clip, 0, onto); }));
        CHECK(jobsOfCast(table.desk.plan(), second) == to);
        CHECK(membersOf(table.desk.plan(), {to[gold ? 0 : 2]}, 0) == Names{"p12"});
        CHECK(membersOf(table.desk.plan(), {to[gold ? 1 : 3]}, 0) == Names{"p13"});
        if (!gold) CHECK(membersOf(table.desk.plan(), {to[0]}, 0).empty());
    }
}

TEST_CASE("a stage that comes again has the same assignments, or takes its stages along", "[fight-plan][plan-edit]") {
    Table table;
    const std::string orb = table.jobsOf(table.soak)[0].id;
    REQUIRE(table.desk.change(Did::Stage, 30, [&](FightPlan& plan) { addStage(plan, "Intermission", "One", 30); }));
    REQUIRE(table.desk.change(Did::Group, 30, [&](FightPlan& plan) { setGroup(plan, "soakers", {"p10", "p11"}, 0); setGroup(plan, "soakers", {"p14"}, 30); }));

    SECTION("repeated, it is a cycle") {
        REQUIRE(table.desk.change(Did::Repeat, 0, [&](FightPlan& plan) { repeat(plan, table.desk.sheet(), {0, 50, 50, 2}); }));
        const FightPlan& plan = table.desk.plan();
        std::vector<std::string> names;
        for (const FightStage& stage : plan.stages) names.push_back(stage.name);
        CHECK(names == std::vector<std::string>{"Stage One", "Intermission", "Stage One", "Intermission", "Stage One", "Intermission"});
        CHECK_THAT(at(table.desk, plan.stages[3].at), Catch::Matchers::WithinAbs(80, 1e-6));
        CHECK(membersOf(plan, {"soakers"}, 60) == Names{"p10", "p11"});
        CHECK(membersOf(plan, {"soakers"}, 90) == Names{"p14"});
    }
    SECTION("its casts were there already") {
        REQUIRE(table.desk.change(Did::Stage, 50, [&](FightPlan& plan) { addStage(plan, "One", "", 50); }));
        BossAbility soak{.spell = 200, .name = "Orbs", .needs = Needs::Soak, .players = 1, .seconds = 4, .shows = 2, .radius = 6};
        std::string again;
        REQUIRE(table.desk.change(Did::AddCast, 63, [&](FightPlan& plan) { again = addCast(plan, soak, 63); }));
        REQUIRE(table.desk.change(Did::Jobs, 20, [&](FightPlan& plan) { giveJob(plan, orb, {"soakers"}); }));
        table.drag({orb}, 24, {-14, 0});
        CHECK(inBoth(table.desk.plan(), 2, 0).size() == 1);
        CHECK(inBoth(table.desk.plan(), 1, 0).empty());
        REQUIRE(table.desk.change(Did::Jobs, 63, [&](FightPlan& plan) { sameAs(plan, 2, 0); }));
        const std::vector<Job> jobs = table.jobsOf(again);
        REQUIRE(jobs.size() == 2);                       // it had one soak, the first time has two
        const FightPlan& plan = table.desk.plan();
        CHECK(plan.assigned.at(jobs[0].id) == Names{"soakers"});
        CHECK(std::ranges::find(plan.moves, Names{jobs[0].id}, &Move::who)->to.spot == std::ranges::find(plan.moves, Names{orb}, &Move::who)->to.spot);
        CHECK(membersOf(plan, {"soakers"}, 65) == Names{"p10", "p11"});
        CHECK(castCalled(plan, again)->targets.size() == 2);
        // Once more changes nothing
        CHECK_FALSE(table.desk.change(Did::Jobs, 63, [&](FightPlan& p) { sameAs(p, 2, 0); for (size_t i = 0; i < p.moves.size() && i < plan.moves.size(); ++i) p.moves[i].number = plan.moves[i].number; }));
    }
}

TEST_CASE("copied and put somewhere else", "[fight-plan][plan-edit]") {
    Table table;
    table.drag({"ranged"}, 25, {0, -5});
    const auto clip = copyOf(table.desk.plan(), table.desk.sheet(), Picked::people({"ranged"}), 25);
    REQUIRE(clip);
    CHECK_FALSE(copyOf(table.desk.plan(), table.desk.sheet(), Picked::people({"ranged"}), 50));
    Picked pasted;
    REQUIRE(table.desk.change(Did::Paste, 45, [&](FightPlan& plan) { pasted = paste(plan, table.desk.sheet(), *clip, 45); }));
    CHECK(pasted == Picked::people({"ranged"}));
    CHECK(moveOf(table.desk, {"ranged"}, 45).to.spot == Spot{0, -22});
    // Onto the same moment it takes that one's place
    const size_t moves = table.desk.plan().moves.size();
    CHECK(table.desk.change(Did::Paste, 45, [&](FightPlan& plan) { paste(plan, table.desk.sheet(), *clip, 45); }));
    CHECK(table.desk.plan().moves.size() == moves);

    const auto cast = copyOf(table.desk.plan(), table.desk.sheet(), Picked::cast(table.beam), 0);
    REQUIRE(cast);
    REQUIRE(table.desk.change(Did::Paste, 50, [&](FightPlan& plan) { pasted = paste(plan, table.desk.sheet(), *cast, 50); }));
    CHECK(pasted.kind == Picked::Kind::Cast);
    CHECK(pasted.who.front() != table.beam);
    CHECK(table.jobsOf(pasted.who.front()).size() == 1);
}

// ---- The desk -------------------------------------------------------------------------------------------------------

TEST_CASE("a drag is one step however many places it goes through", "[fight-plan][plan-edit]") {
    PlanDesk desk(freshPlan());
    const FightPlan start = desk.plan();
    desk.picked = Picked::people({"ranged"});
    desk.begin(Did::Move, 30);
    for (int i = 1; i <= 20; ++i) {
        CHECK(desk.attempt([&](FightPlan& plan) { moveBy(plan.moves[frameFor(plan, *desk.before().sheet, {"ranged"}, 30)], {i * 0.5, 0}); }));
        CHECK(desk.plan().moves.size() == start.moves.size() + 1);
        CHECK(desk.revision() == 0);             // nothing to save while the mouse is held
    }
    CHECK(desk.finish());
    CHECK(desk.revision() == 1);
    CHECK(moveOf(desk, {"ranged"}, 30).to.spot == Spot{10, -17});
    CHECK(desk.undo() == 30.0);
    CHECK(desk.plan() == start);
    CHECK_FALSE(desk.nextUndo());
    CHECK(desk.nextRedo() == Did::Move);

    // A number counted up is one change, of another kind it is another
    const size_t frame = 1;
    for (int i = 1; i <= 4; ++i) CHECK(desk.change(Did::Time, 0, [&](FightPlan& plan) { plan.moves[frame].size += 1; }, i > 1));
    CHECK(desk.undo());
    CHECK(desk.plan() == start);

    // Let go where it began, or given up: nothing happened, and what could be made again still can
    desk.begin(Did::Move, 0);
    CHECK(desk.attempt([&](FightPlan& plan) { moveBy(plan.moves[frameFor(plan, *desk.before().sheet, {"ranged"}, 0)], {4, 0}); }));
    CHECK(desk.attempt([&](FightPlan&) {}));
    CHECK_FALSE(desk.finish());
    desk.begin(Did::Move, 0);
    CHECK(desk.attempt([&](FightPlan& plan) { moveBy(plan.moves[frameFor(plan, *desk.before().sheet, {"ranged"}, 0)], {4, 0}); }));
    desk.cancel();
    CHECK(desk.plan() == start);
    CHECK(desk.redo().has_value());
    CHECK(desk.plan().moves[frame].size == start.moves[frame].size + 4);
}

TEST_CASE("a change that would break the plan isn't made", "[fight-plan][plan-edit]") {
    PlanDesk desk(freshPlan());
    const FightPlan start = desk.plan();
    CHECK_FALSE(desk.change(Did::Jobs, 0, [](FightPlan& plan) { plan.moves[0].who = {"nobody at all"}; }));
    CHECK(desk.takeRefusal().contains("nobody at all"));
    CHECK(desk.takeRefusal().empty());
    CHECK(desk.plan() == start);
    CHECK_FALSE(desk.nextUndo());
}

TEST_CASE("another version of the file can be taken back as well", "[fight-plan][plan-edit]") {
    PlanDesk desk(freshPlan());
    const FightPlan start = desk.plan();
    FightPlan other = start;
    other.players[0].name = "Aldric";
    desk.replace(other, 12);
    CHECK(desk.plan() == other);
    desk.replace(other, 12);
    CHECK(desk.undo() == 12.0);
    CHECK(desk.plan() == start);
}

TEST_CASE("whatever somebody does, the plan can be read, played and taken back", "[fight-plan][plan-edit]") {
    constexpr int rounds = 60;
    // More of them by hand: AWL_PLAN_SEEDS=first-last
    std::vector<uint32_t> seeds{1, 2, 3, 4};
    if (const char* text = std::getenv("AWL_PLAN_SEEDS")) {
        const std::string more = text;
        seeds.clear();
        for (uint32_t one = std::stoul(more), last = std::stoul(more.substr(more.find('-') + 1)); one <= last; ++one) seeds.push_back(one);
    }
    for (const uint32_t seed : seeds) {
        std::mt19937 dice(seed);
        const auto roll = [&](size_t sides) { return static_cast<size_t>(dice() % (std::max)(size_t(1), sides)); };
        const auto seconds = [&](double most) { return tenth(dice() / 4294967296.0 * most); };
        const auto spot = [&] { return Spot{seconds(80) - 40, seconds(80) - 40}; };
        PlanDesk desk(seed % 4 == 1 ? fixture("today.awplan") : seed % 4 == 2 ? fixture("jobs.awplan") : seed % 4 == 3 ? fixture("stages.awplan") : freshPlan());
        const FightPlan start = desk.plan();
        std::optional<Clip> clip;
        int made = 0;
        for (int round = 0; round < rounds; ++round) {
            const double t = roll(6) == 0 ? 0 : seconds(desk.plan().seconds);
            const PlanSheet& sheet = desk.sheet();
            const FightPlan& now = desk.plan();
            const std::string player = now.players[roll(now.players.size())].id;
            const std::string cast = now.casts.empty() ? std::string() : now.casts[roll(now.casts.size())].id;
            const std::string job = now.jobs.empty() ? std::string() : now.jobs[roll(now.jobs.size())].id;
            const size_t frame = roll(now.moves.size());
            Names who = roll(3) == 0 ? Names{player} : whoMovesWith(now, sheet, player, t);
            if (roll(5) == 0 && !job.empty()) who = {job};
            if (roll(8) == 0) who = {now.enemies[roll(now.enemies.size())].id};
            if (roll(8) == 0) who = asGroup(now, {player, now.players[(roll(now.players.size() - 1) + 1)].id == player ? now.players[0].id : now.players[1].id}, t);
            if (who.size() == 2 && who[0] == who[1]) who.pop_back();
            desk.picked = Picked::people(who);
            const size_t what = roll(37);
            const auto edit = [&](FightPlan& plan) {
                if (what < 6) moveBy(plan.moves[frameFor(plan, sheet, who, t)], spot());
                else if (what == 6) setShape(plan.moves[frameFor(plan, sheet, who, t)], static_cast<Shape>(roll(4)), who.size());
                else if (what == 7 && !plan.moves.empty()) setMoveTime(plan, frame, {{}, t});
                else if (what == 8 && !plan.moves.empty() && !cast.empty()) setMoveTime(plan, frame, tiedTo(plan, plan.moves[frame].at, cast));
                else if (what == 9 && !plan.moves.empty()) setThereBy(sheet, plan, frame, !plan.moves[frame].thereBy);
                else if (what == 10 && !plan.moves.empty()) setBack(plan, frame, roll(3) == 0 ? std::nullopt : std::optional(seconds(12)));
                else if (what == 11 && plan.moves.size() > 3) removeMove(plan, frame);
                else if (what == 12) setDeath(plan, player, t);
                else if (what == 13) removeDeath(plan, player);
                else if (what == 14) setGroup(plan, "group " + std::to_string(roll(3)), {player}, t);
                else if (what == 15 && plan.stages.size() < 6) addStage(plan, "Stage", "First", t);
                else if (what == 16) removeStage(plan, roll(plan.stages.size()));
                else if (what == 17 || what == 18) {
                    addCast(plan, {.spell = static_cast<uint32_t>(100 + roll(5)), .name = "Spell", .needs = static_cast<Needs>(roll(6)),
                                   .players = static_cast<int>(roll(4)) + 1, .seconds = seconds(6), .shows = seconds(4)}, t);
                }
                else if (what == 19 && !cast.empty()) moveCast(plan, cast, {{}, t});
                else if (what == 20 && !cast.empty()) moveCast(plan, cast, tiedTo(plan, castCalled(plan, cast)->at, plan.casts[roll(plan.casts.size())].id));
                else if (what == 21 && !cast.empty()) removeCast(plan, cast);
                else if (what == 22 && !cast.empty()) castByCopy(plan, cast, spot());
                else if (what == 23 && !cast.empty()) castBy(plan, cast, plan.enemies[roll(plan.enemies.size())].id);
                else if (what == 24 && !cast.empty()) roll(2) == 0 ? aimAtFloor(plan, cast, spot()) : aimAtPlayer(plan, cast, player);
                else if (what == 25 && !job.empty()) roll(2) == 0 ? giveJob(plan, job, {player}) : giveToWhoever(plan, job, {"ranged", "healers"});
                else if (what == 26 && !job.empty()) roll(2) == 0 ? removeJob(plan, job) : showWithAnother(plan, job);
                else if (what == 27 && !cast.empty()) fillIn(plan, sheet, plan.casts[roll(plan.casts.size())].spell, roll(3) + 1, roll(2) == 0);
                else if (what == 28 && clip) paste(plan, sheet, *clip, t);
                else if (what == 29 && plan.casts.size() < 40) {
                    const double from = seconds(plan.seconds * 0.7), length = 5 + seconds(20);
                    repeat(plan, sheet, {from, from + length, length + seconds(5), static_cast<int>(roll(2)) + 1});
                }
                else if (what == 30 && plan.stages.size() > 1) sameAs(plan, roll(plan.stages.size()), roll(plan.stages.size()));
                else if (what == 31 && !job.empty()) moveAssignment(plan, sheet, {job}, spot(), seconds(360));
                else if (what == 32 && !job.empty()) giveToFree(plan, sheet, {job});
                else if (what == 34 && !job.empty() && !plan.players.empty()) standIn(plan, job, plan.players[static_cast<size_t>(roll(static_cast<int>(plan.players.size())))].id);
                else if (what == 33 && clip) paste(plan, sheet, *clip, t, job.empty() ? Picked{} : Picked::people({job}));
                else if (what == 36) {
                    const size_t made = putMarker(plan, static_cast<WorldMarker::Is>(roll(8)), spot(), t);
                    if (roll(3) == 0) moveMarkerFrom(plan, made, spot(), seconds(plan.seconds));
                    if (roll(3) == 0) plan.markers[made].until = Moment{cast, seconds(9)};
                }
                else if (what == 35) {
                    const Crowd crowd{.sizes = {{1, 1}, {static_cast<uint32_t>(2 + roll(8)), 0}}, .within = 0.5 + seconds(9)};
                    if (roll(3) == 0) looksLike(plan, plan.enemies[roll(plan.enemies.size())].id, static_cast<uint32_t>(1 + roll(9)), seconds(plan.seconds));
                    if (const size_t which = roll(4); which == 0 && !cast.empty()) {
                        Cast& one = *std::ranges::find(plan.casts, cast, &Cast::id);
                        one.rays = static_cast<uint32_t>(1 + roll(8));
                        one.width = 3;
                        one.spins = seconds(90) - 45;
                    }
                    else if (which == 1 && !job.empty()) std::ranges::find(plan.jobs, job, &Job::id)->rest = seconds(60);
                    else if (!job.empty() && roll(2) == 0) std::ranges::find(plan.jobs, job, &Job::id)->crowd = crowd;
                    else if (!cast.empty()) std::ranges::find(plan.casts, cast, &Cast::id)->crowd = crowd;
                }
                if (what == 22 && !cast.empty()) setCastSeconds(plan, cast, seconds(9));
            };
            const auto before = desk.now();
            const bool changed = desk.change(Did::Move, t, edit);
            INFO("seed " << seed << ", round " << round << ", what " << what << ", at " << t << ", who " << who.front());
            const std::string refusal = desk.takeRefusal();
            INFO(refusal);
            REQUIRE(refusal.empty());
            if (!changed) continue;
            ++made;
            REQUIRE(desk.plan() == planFrom(writePlan(desk.plan())));
            for (const Cast& c : desk.plan().casts) REQUIRE_FALSE(c.id.empty());
            for (const Job& j : desk.plan().jobs) REQUIRE(castCalled(desk.plan(), j.cast));
            if (roll(4) == 0) {
                const FightPlan after = desk.plan();
                REQUIRE(desk.undo() == t);
                REQUIRE(desk.plan() == before->plan);
                REQUIRE(desk.redo());
                REQUIRE(desk.plan() == after);
            }
            if (roll(3) == 0) {
                const Picked picked = roll(2) == 0 || desk.plan().casts.empty() ? Picked::people(who) : Picked::cast(desk.plan().casts[roll(desk.plan().casts.size())].id);
                if (auto copy = copyOf(desk.plan(), desk.sheet(), picked, t)) clip = std::move(copy);
            }
        }
        INFO("seed " << seed);
        CHECK(made > rounds / 3);        // many rolls have nothing to change
        const FightPlan end = desk.plan();
        while (desk.undo()) {}
        CHECK(desk.plan() == start);
        while (desk.redo()) {}
        CHECK(desk.plan() == end);
    }
}

TEST_CASE("markers belong to a room, and there is one of each", "[fight-plan][plan-edit]") {
    using Is = WorldMarker::Is;
    FightPlan plan = freshPlan();
    plan.seconds = 100;
    plan.stages = {{.name = "One"}, {.name = "Two", .at = {{}, 40}, .room = 2}, {.name = "Three", .at = {{}, 70}}};
    const auto spotAt = [&](Is is, double t) {
        const auto i = markerAt(plan, is, t);
        return i ? plan.markers[*i].spot.east : -1.0;
    };
    const size_t star = putMarker(plan, Is::Star, {5, 0}, 20);
    CHECK(spotAt(Is::Star, 0) == 5);
    CHECK(spotAt(Is::Star, 50) == -1);       // another room
    CHECK(spotAt(Is::Star, 80) == 5);        // back again
    CHECK(putMarker(plan, Is::Star, {6, 0}, 80) == star);
    CHECK(spotAt(Is::Star, 0) == 6);
    putMarker(plan, Is::Star, {9, 0}, 50);
    plan.stages[1].at.seconds = 45;          // it comes along with the stage
    CHECK(spotAt(Is::Star, 44) == 6);
    CHECK(spotAt(Is::Star, 45) == 9);
    moveMarkerFrom(plan, star, {7, 0}, 80);
    CHECK(spotAt(Is::Star, 75) == 6);
    CHECK(spotAt(Is::Star, 80) == 7);
    CHECK(markersAt(plan, 80).size() == 1);
    plan.markers[star].until = Moment{{}, 10};
    CHECK(spotAt(Is::Star, 10) == -1);
    putMarker(plan, Is::Star, {8, 0}, 20);   // that one is gone by then
    CHECK(spotAt(Is::Star, 5) == 6);
    CHECK(spotAt(Is::Star, 15) == -1);
    CHECK(spotAt(Is::Star, 20) == 8);
    CHECK(planFrom(writePlan(plan)) == plan);
}

TEST_CASE("steps come over from somebody else's copy", "[fight-plan][plan-edit]") {
    const auto plan = planFrom(R"({"format": 1, "encounter": 1, "encounterName": "Test", "seconds": 90,
        "enemies": [{"id": "boss", "name": "Bossy", "npc": 7, "boss": true, "at": [0, 0]}],
        "casts": [{"id": "a", "by": "boss", "spell": 5, "name": "Pools", "at": 20, "seconds": 4}, {"id": "b", "by": "boss", "spell": 6, "name": "Slam", "at": 50, "seconds": 4},
                  {"id": "c", "by": "boss", "spell": 7, "name": "Shout", "at": 70}],
        "jobs": [{"id": "s1", "does": "soak", "cast": "a"}],
        "assigned": {"s1": ["rogue"]},
        "players": [{"id": "mage", "name": "Quill", "spec": 62}, {"id": "tank", "name": "Aldric", "spec": 73}, {"id": "rogue", "name": "Wren", "spec": 259}],
        "moves": [{"who": "everyone", "at": 0, "to": [0, -9]}, {"who": "s1", "by": {"cast": "a", "plus": 4}, "to": [9, 0]}]})");
    const auto sheetOf = [](const FightPlan& of) { return PlanSheet(of, playPlan(of)); };
    const auto differ = [&](const FightPlan& mine, const FightPlan& other) { return theirSteps(mine, sheetOf(mine), other, sheetOf(other)); };
    CHECK(differ(plan, plan).empty());

    // They plan the slam, with a group of their own, and say something about the shout; here the soak changes meanwhile
    FightPlan other = plan;
    other.groups["front"] = {"mage", "rogue"};
    Job soak;
    soak.does = Does::Soak;
    const std::string job = addJob(other, "b", soak, {"front"});
    Move there;
    there.who = {job};
    there.at = {"b", 4};
    there.thereBy = true;
    there.to.spot = {-12, 3};
    other.moves.push_back(there);
    other.casts[2].note = "Stop casting";
    FightPlan mine = plan;
    mine.moves[1].to.spot = {15, 0};

    const auto steps = differ(mine, other);
    REQUIRE(steps.size() == 3);
    CHECK_FALSE(steps[0].wanted);                // the soak, which is planned here
    CHECK(steps[1].wanted);
    CHECK(steps[2].wanted);
    FightPlan taken = mine;
    takeSteps(taken, sheetOf(mine), other, sheetOf(other), {steps[1], steps[2]});
    CHECK(planFrom(writePlan(taken)) == taken);
    CHECK(taken.groups.at("front") == Names{"mage", "rogue"});
    CHECK(taken.casts[2].note == "Stop casting");
    CHECK(taken.moves[1].to.spot == Spot{15, 0});
    const auto left = differ(taken, other);
    REQUIRE(left.size() == 1);                   // the soak is still ours
    takeSteps(taken, sheetOf(FightPlan(taken)), other, sheetOf(other), left);
    CHECK(differ(taken, other).empty());

    // A cast and a move that only they have
    Cast extra = other.casts[1];
    extra.id = "new";
    extra.spell = 9;
    extra.at = {{}, 30};
    other.casts.push_back(extra);
    Move walk = other.moves[0];
    walk.at = {{}, 60};
    walk.who = {"mage"};
    other.moves.push_back(walk);
    const auto more = differ(taken, other);
    REQUIRE(more.size() == 1);                   // nothing is planned for that cast
    CHECK_FALSE(more[0].mine);
    const FightPlan before = taken;
    takeSteps(taken, sheetOf(before), other, sheetOf(other), more);
    CHECK(differ(taken, other).empty());

    // A copy without names calls people something else, and the same people are meant
    FightPlan nameless = other;
    renameIds(nameless, {{"mage", "p2"}, {"tank", "p1"}, {"rogue", "p3"}, {"boss", "bossy"}});
    CHECK_FALSE(differ(taken, nameless).empty());
    // A role that goes with one of the enemies goes on doing so
    nameless.between["melee"].with = "bossy";
    sameIds(nameless, plan);
    CHECK(nameless.between["melee"].with == "boss");
    playPlan(nameless);
    nameless.between = other.between;
    CHECK(nameless.players[0].id == "mage");
    CHECK(differ(taken, nameless).empty());
    // Two change places, and nothing but who they are
    FightPlan swapped = plan;
    swapPeople(swapped, "mage", "rogue");
    CHECK(swapped.players[0].name == "Wren");
    CHECK(swapped.players[2].spec == 62);
    CHECK(swapped.assigned == plan.assigned);
    // Whoever isn't here is left out, also when they are called what somebody here is
    FightPlan apart = plan;
    apart.players = {{"rogue", "Somebody", 577}, {"mage", "Quill", 62}, {"tank", "Aldric", 73}, {"knight", "Wren", 259}};
    sameIds(apart, plan);
    CHECK(apart.players[3].id == "rogue");
    CHECK_FALSE(isTaken(plan, apart.players[0].id));
}

// ---- A plan from nothing --------------------------------------------------------------------------------------------

TEST_CASE("every raid boss of the season has a plan to start from", "[fight-plan][plan-edit]") {
    std::ifstream file(std::string(HASTE_BUFFS_DIR) + "/season_encounters.json", std::ios::binary);
    REQUIRE(file);
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    rapidjson::Document season;
    season.Parse(text.c_str());
    REQUIRE_FALSE(season.HasParseError());
    std::vector<uint32_t> ids;
    for (const auto& boss : season["raidBosses"].GetArray()) ids.push_back(boss["id"].GetUint());
    std::vector<uint32_t> ours;
    for (const RaidBoss& boss : raidBosses()) ours.push_back(boss.encounter);
    CHECK(ids == ours);   // in the same order

    for (const RaidBoss& boss : raidBosses()) {
        NewPlan wanted;
        wanted.boss = boss;
        wanted.bossName = "Boss";
        wanted.nameOf = [](Role role, uint16_t, int number) { return role == Role::Tank ? "Tank " + std::to_string(number) : std::string("Class"); };
        for (const auto& [tanks, healers, melee, ranged] : {std::array{2, 4, 6, 8}, std::array{0, 0, 0, 1}, std::array{4, 12, 20, 24}, std::array{1, 0, 0, 0}}) {
            wanted.tanks = tanks;
            wanted.healers = healers;
            wanted.melee = melee;
            wanted.ranged = ranged;
            const FightPlan plan = startEmpty(wanted);
            CHECK(planFrom(writePlan(plan)) == plan);
            CHECK(plan.players.size() == static_cast<size_t>(tanks + healers + melee + ranged));
            std::set<std::string> names;
            for (const Player& player : plan.players) names.insert(player.name);
            CHECK(names.size() == plan.players.size());
            const PlannedFight fight = playPlan(plan);
            const PlanSheet sheet(plan, fight);
            for (const Player& player : plan.players) {
                const Spot stands = sheet.whereIs(player.id, 1);
                CHECK(std::hypot(stands.east, stands.north) < 45);
            }
        }
    }
}

TEST_CASE("the example plans that come with the app open and play", "[fight-plan][plan-edit]") {
    size_t found = 0;
    for (const auto& entry : std::filesystem::directory_iterator(std::filesystem::path(HASTE_BUFFS_DIR) / "example_plans")) {
        INFO(entry.path().filename().string());
        std::ifstream file(entry.path(), std::ios::binary);
        const FightPlan plan = planFrom(std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>()));
        ++found;
        CHECK(std::ranges::contains(raidBosses(), plan.encounter, &RaidBoss::encounter));
        CHECK_FALSE(plan.players.empty());
        CHECK_FALSE(plan.casts.empty());
        const PlannedFight fight = playPlan(plan);
        CHECK_FALSE(fight.walks.empty());
        const PlanSheet sheet(plan, fight);
        std::set<std::string> ids;
        for (const Step& step : sheet.steps()) {
            INFO(step.at << " " << (step.casts.empty() ? std::string() : sheet.casts()[step.casts.front()].title));
            CHECK(ids.insert(step.id).second);
            // It is there to look at: nothing left to do, nobody late, nobody hit
            CHECK((step.state == Step::State::Done || step.state == Step::State::Ignored));
            CHECK_FALSE(step.late);
            for (const size_t cast : step.casts) CHECK(hitBy(plan, sheet, cast).empty());
        }
    }
    CHECK(found > 0);
}

TEST_CASE("a new plan has what the boss casts in it", "[fight-plan][plan-edit]") {
    size_t found = 0;
    for (const auto& entry : std::filesystem::directory_iterator(std::filesystem::path(HASTE_BUFFS_DIR) / "boss_timelines")) {
        INFO(entry.path().filename().string());
        std::ifstream file(entry.path(), std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        const FightPlan timeline = planFrom(text);
        ++found;
        CHECK(entry.path().stem().string() == std::to_string(timeline.encounter) + "-" + std::to_string(timeline.difficulty));
        // Nothing of the raid it was seen with
        CHECK((timeline.players.empty() && timeline.moves.empty() && timeline.groups.empty() && timeline.markers.empty() && timeline.deaths.empty()));
        CHECK(timeline.casts.size() > 5);
        CHECK(std::ranges::none_of(timeline.casts, [](const Cast& cast) { return cast.name.empty() || cast.spell == 0; }));

        const auto boss = std::ranges::find(raidBosses(), timeline.encounter, &RaidBoss::encounter);
        REQUIRE(boss != raidBosses().end());
        NewPlan wanted;
        wanted.boss = *boss;
        wanted.bossName = boss->name;
        wanted.difficulty = timeline.difficulty;
        FightPlan whole = startEmpty(wanted);
        addTimeline(whole, timeline, [](uint32_t spell) { return spell == 1310265 ? std::string("Stampfer") : std::string(); });
        tidy(whole);
        CHECK(planFrom(writePlan(whole)) == whole);
        CHECK(whole.casts.size() == timeline.casts.size());
        CHECK(whole.jobs.size() == timeline.jobs.size());
        CHECK(whole.seconds == timeline.seconds);
        CHECK(std::ranges::count(whole.casts, "Stampfer", &Cast::name) == std::ranges::count(timeline.casts, 1310265u, &Cast::spell));
        const PlanSheet sheet(whole, playPlan(whole));
        CHECK(std::ranges::none_of(sheet.steps(), [](const Step& step) { return step.state == Step::State::Rough; }));
        for (size_t j = 0; j < sheet.jobs().size(); ++j) {
            if (!whole.jobs[j].whoever.empty()) CHECK(sheet.jobs()[j].people.size() == 1);
        }

        // From a later stage on
        const auto later = std::ranges::find_if(timeline.stages, [&](const FightStage& stage) { return stage.phase > timeline.stages.front().phase; });
        if (later == timeline.stages.end()) continue;
        wanted.stage = later->name;
        wanted.phase = later->phase;
        FightPlan part = startEmpty(wanted);
        addTimeline(part, timeline, {});
        CHECK(planFrom(writePlan(part)) == part);
        CHECK(part.stages.front().name == later->name);
        CHECK(part.stages.front().at.seconds == 0);
        CHECK(part.casts.size() < whole.casts.size());
        CHECK_THAT(part.seconds, WithinAbs(timeline.seconds - secondsOf(timeline, later->at), 0.06));
    }
    CHECK(found >= 6);
}

TEST_CASE("a step has a note", "[fight-plan][plan-edit]") {
    const FightPlan plan = planFrom(R"({"format": 1, "encounter": 1, "encounterName": "Test", "seconds": 90,
        "enemies": [{"id": "boss", "npc": 7, "boss": true, "at": [0, 0]}],
        "casts": [{"id": "a", "by": "boss", "spell": 5, "name": "A", "at": 20, "seconds": 4}, {"id": "a2", "by": "boss", "spell": 5, "name": "A", "at": 20.2, "seconds": 4},
                  {"id": "b", "by": "boss", "spell": 5, "name": "A", "at": 60, "seconds": 4}],
        "players": [{"id": "p1", "spec": 62}, {"id": "p2", "spec": 73}],
        "moves": [{"who": "everyone", "at": 0, "to": [0, -9]}, {"who": "p1", "at": 40, "to": [5, 5]}, {"who": "p2", "at": 40, "to": [9, 5]}]})");
    PlanDesk desk(plan);
    const auto step = [&](size_t i) -> const Step& { return desk.sheet().steps()[i]; };
    const auto say = [&](size_t i, const std::string& note) { return desk.change(Did::Note, 0, [&](FightPlan& p) { setNote(p, desk.sheet(), step(i), note); }); };
    REQUIRE(desk.sheet().steps().size() == 4);
    REQUIRE(say(1, "Pools behind the boss"));          // two casts are one step
    CHECK(noteOf(desk.plan(), desk.sheet(), step(1)) == "Pools behind the boss");
    CHECK(castCalled(desk.plan(), "a2")->note.empty());
    REQUIRE(say(2, "Spread out"));
    CHECK(noteOf(desk.plan(), desk.sheet(), step(2)) == "Spread out");
    CHECK(noteOf(desk.plan(), desk.sheet(), step(3)).empty());
    CHECK(planFrom(writePlan(desk.plan())) == desk.plan());

    // It comes along when the next cast is done the same way, but not over one that is there
    REQUIRE(desk.change(Did::Jobs, 0, [](FightPlan& p) { asLastTime(p, "b"); }));
    CHECK(noteOf(desk.plan(), desk.sheet(), step(3)) == "Pools behind the boss");
    REQUIRE(say(3, ""));
    CHECK(noteOf(desk.plan(), desk.sheet(), step(3)).empty());

    // Too long a one is cut between two letters
    std::string much;
    for (int i = 0; i < 100; ++i) much += "a\xC3\xA4";
    REQUIRE(say(3, "x" + much));
    const std::string& kept = noteOf(desk.plan(), desk.sheet(), step(3));
    CHECK((kept.size() <= kLongestNote && kept.size() > kLongestNote - 3));
    CHECK(planFrom(writePlan(desk.plan())) == desk.plan());
}

TEST_CASE("a fight is as long as somebody says, and never shorter than what happens in it", "[fight-plan][plan-edit]") {
    FightPlan plan = planFrom(R"({"format": 1, "encounter": 1, "encounterName": "Test", "seconds": 60, "enemies": [{"id": "boss", "npc": 7, "boss": true, "at": [0, 0]}],
        "casts": [{"id": "a", "by": "boss", "spell": 5, "name": "A", "at": 40, "seconds": 4}]})");
    fight_plan::setLength(plan, 590);
    CHECK(plan.seconds == 590);
    fight_plan::setLength(plan, 10);
    CHECK(plan.seconds == 44);
    fight_plan::setLength(plan, 99999);
    CHECK(plan.seconds == fight_plan::kLongestFight);
}

TEST_CASE("a stage that begins sooner or later takes all that follows along", "[fight-plan][plan-edit]") {
    const FightPlan plan = planFrom(R"({"format": 1, "encounter": 1, "encounterName": "Test", "seconds": 200,
        "stages": [{"name": "One", "phase": 1, "at": 0}, {"name": "Two", "phase": 2, "at": 100}],
        "enemies": [{"id": "boss", "npc": 7, "boss": true, "at": [0, 0]}, {"id": "add", "npc": 8, "at": [9, 0], "from": 110}],
        "casts": [{"id": "a", "by": "boss", "spell": 5, "name": "A", "at": 60, "seconds": 4}, {"id": "b", "by": "boss", "spell": 5, "name": "A", "at": 90, "seconds": 4},
                  {"id": "c", "by": "boss", "spell": 6, "name": "C", "at": 100, "seconds": 4}],
        "jobs": [{"id": "b1", "does": "soak", "cast": "b"}],
        "players": [{"id": "p1", "spec": 62}, {"id": "p2", "spec": 73}],
        "moves": [{"who": "everyone", "at": 0, "to": [0, -9]}, {"who": "p2", "at": 92, "to": [3, 0]}, {"who": "p1", "at": {"cast": "c", "plus": 2}, "to": [5, 5]}, {"who": "p1", "at": 150, "to": [0, 5]}]})");
    PlanDesk desk(plan);
    REQUIRE(desk.change(Did::Stage, 0, [](FightPlan& p) { moveStage(p, 1, 120); }));
    CHECK(desk.plan().seconds == 220);
    CHECK(at(desk, desk.plan().stages[1].at) == 120);
    CHECK(at(desk, castCalled(desk.plan(), "b")->at) == 90);
    CHECK(at(desk, castCalled(desk.plan(), "c")->at) == 120);
    CHECK(at(desk, enemyCalled(desk.plan(), "add")->from) == 130);
    CHECK(at(desk, desk.plan().moves[2].at) == 122);
    CHECK(at(desk, desk.plan().moves[3].at) == 170);
    // Sooner: the first stage doesn't get to its second cast any more
    REQUIRE(desk.undo());
    REQUIRE(desk.change(Did::Stage, 0, [](FightPlan& p) { moveStage(p, 1, 80); }));
    CHECK(desk.plan().seconds == 180);
    CHECK_FALSE(castCalled(desk.plan(), "b"));
    CHECK(desk.plan().jobs.empty());
    CHECK(at(desk, castCalled(desk.plan(), "a")->at) == 60);
    CHECK(at(desk, castCalled(desk.plan(), "c")->at) == 80);
    REQUIRE(desk.plan().moves.size() == 3);
    CHECK(at(desk, desk.plan().moves[2].at) == 130);
}

TEST_CASE("a new plan begins in the middle of the boss's floor picture", "[fight-plan][plan-edit]") {
    const std::filesystem::path framing = std::filesystem::path(HASTE_BUFFS_DIR) / ".." / ".." / "tools" / "arena-maps" / "framing";
    size_t found = 0;
    for (const auto& entry : std::filesystem::directory_iterator(framing)) {
        if (entry.path().extension() != ".json") continue;
        std::ifstream file(entry.path(), std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        rapidjson::Document rooms;
        rooms.Parse(text.c_str());
        INFO(entry.path().filename().string());
        REQUIRE_FALSE(rooms.HasParseError());
        const rapidjson::Value& encounters = rooms["arenas"];
        for (const RaidBoss& boss : raidBosses()) {
            const auto room = encounters.FindMember(std::to_string(boss.encounter).c_str());
            if (room == encounters.MemberEnd()) continue;
            INFO(boss.name);
            CHECK(boss.middleX == -room->value["y"].GetDouble());
            CHECK(boss.middleY == room->value["x"].GetDouble());
            ++found;
        }
    }
    CHECK(found == raidBosses().size());
}

TEST_CASE("what the game's data says of a spell makes its cast", "[fight-plan][plan-edit]") {
    using boss_roles::BossRole;
    using boss_roles::JournalHint;
    spell_facts::Spell facts;
    facts.base.castMs = 2500;
    facts.base.durationMs = 60000;
    facts.aims.players = 4;
    facts.aims.within = 8;
    BossAbility ability = abilityFrom(1, "Spell", &facts, nullptr, 16);
    CHECK(ability.needs == Needs::Players);
    CHECK(ability.players == 4);
    CHECK(ability.seconds == 2.5);
    CHECK(ability.shows == 10);                  // not the whole minute
    CHECK(ability.radius == 8);
    CHECK_FALSE(ability.fromCaster);

    facts.aims = {.line = 4};
    ability = abilityFrom(1, "Spell", &facts, nullptr, 16);
    CHECK(ability.needs == Needs::Floor);
    CHECK(ability.fromCaster);

    const JournalHint soak{BossRole::Soak, 10, 0, 5012};
    CHECK(abilityFrom(1, "Spell", &facts, &soak, 16).needs == Needs::Soak);
    const JournalHint raid{BossRole::RaidWide};
    CHECK(abilityFrom(1, "Spell", nullptr, &raid, 16).needs == Needs::Nobody);
    const JournalHint tank{BossRole::Tank};
    CHECK(abilityFrom(1, "Spell", nullptr, &tank, 16).needs == Needs::Tank);
    const BossAbility unknown = abilityFrom(1, "Spell", nullptr, nullptr, 16);
    CHECK(unknown.needs == Needs::Unknown);
    CHECK(unknown.players == 1);
    CHECK(unknown.shows == 2);

    // The shipped data has every one of them
    spell_facts::Store shipped;
    REQUIRE(shipped.load(std::string(HASTE_BUFFS_DIR) + "/enemy_spell_facts.json"));
    const auto hints = boss_roles::loadJournalHints(std::string(HASTE_BUFFS_DIR) + "/boss_spell_hints_12.2.json");
    std::set<Needs> seen;
    for (const auto& [spell, hint] : hints) seen.insert(abilityFrom(spell, "Spell", shipped.find(spell), &hint, 16).needs);
    CHECK(seen.size() == 6);
}

// ---- One step after the other ---------------------------------------------------------------------------------------

namespace {

const Step& stepFor(const PlanDesk& desk, const std::string& cast) {
    const auto step = desk.sheet().stepOf(Picked::cast(cast), 0);
    REQUIRE(step);
    return desk.sheet().steps()[*step];
}

}  // namespace

TEST_CASE("a plan is a list of steps, planned once each has people with a spot", "[fight-plan][plan-edit]") {
    Table table;
    PlanDesk& desk = table.desk;
    const std::vector<Step>& steps = desk.sheet().steps();
    // Where everybody starts, the beam and the soak
    REQUIRE(steps.size() == 3);
    CHECK(steps[0].casts.empty());
    CHECK(steps[0].moves.size() == desk.plan().moves.size());
    CHECK(steps[0].state == Step::State::Done);
    CHECK(steps[1].state == Step::State::Open);
    REQUIRE(steps[2].jobs.size() == 1);
    CHECK(steps[2].jobs[0].size() == 2);

    // A click says where somebody goes, and it is tied to the cast
    const Names beam{table.jobsOf(table.beam).front().id};
    REQUIRE(desk.change(Did::Move, 10, [&](FightPlan& plan) { sendTo(plan, desk.sheet(), beam, {}, {12.34, -5}); }));
    CHECK(stepFor(desk, table.beam).state == Step::State::Done);
    CHECK(moveOf(desk, beam, 14).to.spot == Spot{12.3, -5});
    CHECK(moveOf(desk, beam, 14).at.cast == table.beam);
    CHECK(desk.sheet().stepOf(Picked::people(beam), 14) == 1u);

    // A group that moves for a cast belongs to it, and one that moves for nothing is a step of its own
    REQUIRE(desk.change(Did::Move, 20, [&](FightPlan& plan) { sendTo(plan, desk.sheet(), {"melee"}, {table.soak, 4}, {3, 3}); }));
    CHECK(stepFor(desk, table.soak).moves.size() == 1);
    CHECK(at(desk, moveOf(desk, {"melee"}, 24).at) == 24);
    REQUIRE(desk.change(Did::Move, 5, [&](FightPlan& plan) { sendTo(plan, desk.sheet(), {"boss"}, {{}, 5}, {0, 9}); }));
    REQUIRE(desk.sheet().steps().size() == 4);
    CHECK(desk.sheet().steps()[1].at == 5);
    CHECK(desk.sheet().steps()[1].casts.empty());
    CHECK_THAT(desk.sheet().whereIs("boss", 5.5).north, WithinAbs(9, 0.1));

    // One that wants somebody further away than they can run says so
    CHECK(!stepFor(desk, table.beam).late);
    REQUIRE(desk.change(Did::Move, 10, [&](FightPlan& plan) { sendTo(plan, desk.sheet(), beam, {}, {900, 3}); }));
    CHECK(stepFor(desk, table.beam).late);
    CHECK(!stepFor(desk, table.soak).late);
}

TEST_CASE("a cast nobody has to do anything for can be ignored", "[fight-plan][plan-edit]") {
    PlanDesk desk(freshPlan());
    const BossAbility roar{.spell = 300, .name = "Roar", .needs = Needs::Nobody, .seconds = 2};
    std::string first, second;
    REQUIRE(desk.change(Did::AddCast, 10, [&](FightPlan& plan) {
        first = addCast(plan, roar, 10);
        second = addCast(plan, roar, 40);
    }));
    CHECK(stepFor(desk, first).state == Step::State::Open);
    REQUIRE(desk.change(Did::Ignore, 10, [&](FightPlan& plan) { ignoreCast(plan, first, true, false); }));
    CHECK(stepFor(desk, first).state == Step::State::Ignored);
    CHECK(stepFor(desk, second).state == Step::State::Open);
    REQUIRE(desk.change(Did::Ignore, 10, [&](FightPlan& plan) { ignoreCast(plan, first, true, true); }));
    CHECK(stepFor(desk, second).state == Step::State::Ignored);
    CHECK(*readPlan(writePlan(desk.plan())) == desk.plan());
    // Until somebody is needed after all
    REQUIRE(desk.change(Did::Jobs, 40, [&](FightPlan& plan) { addSlot(plan, second, Does::Soak); }));
    CHECK(stepFor(desk, second).state == Step::State::Open);
    CHECK_FALSE(castCalled(desk.plan(), second)->ignored);
}

TEST_CASE("a cast can be planned as the last time", "[fight-plan][plan-edit]") {
    Table table;
    PlanDesk& desk = table.desk;
    CHECK(lastTime(desk.plan(), table.soak) == nullptr);
    std::string again;
    REQUIRE(desk.change(Did::AddCast, 50, [&](FightPlan& plan) {
        again = addCast(plan, {.spell = 200, .name = "Orbs", .needs = Needs::Nobody, .seconds = 4, .shows = 2}, 50);
        Names jobs;
        for (const Job& job : plan.jobs) {
            if (job.cast == table.soak) jobs.push_back(job.id);
        }
        giveJob(plan, jobs.at(0), {plan.players[5].id});
        giveJob(plan, jobs[1], {plan.players[9].id});
        sendTo(plan, desk.sheet(), {jobs[0]}, {}, {-10, 0});
        sendTo(plan, desk.sheet(), {jobs[1]}, {}, {10, 0});
    }));
    CHECK(stepFor(desk, table.soak).state == Step::State::Done);
    REQUIRE(lastTime(desk.plan(), again));
    CHECK(lastTime(desk.plan(), again)->id == table.soak);
    REQUIRE(desk.change(Did::Jobs, 50, [&](FightPlan& plan) { asLastTime(plan, again); }));
    CHECK(stepFor(desk, again).state == Step::State::Done);
    const std::vector<Job> jobs = table.jobsOf(again);
    REQUIRE(jobs.size() == 2);
    CHECK(desk.plan().assigned.at(jobs[1].id) == Names{desk.plan().players[9].id});
    CHECK(moveOf(desk, {jobs[1].id}, 54).to.spot == Spot{10, 0});

    // Two at once: the second is like the second
    {
        FightPlan plan = desk.plan();
        const BossAbility star{.spell = 201, .name = "Star", .needs = Needs::Soak, .players = 1, .seconds = 1};
        Names stars;
        for (const double t : {110, 110, 120, 120, 130}) stars.push_back(addCast(plan, star, t));
        CHECK(lastTime(plan, stars[0]) == nullptr);
        CHECK(lastTime(plan, stars[1]) == nullptr);
        CHECK(lastTime(plan, stars[2])->id == stars[0]);
        CHECK(lastTime(plan, stars[3])->id == stars[1]);
        CHECK(lastTime(plan, stars[4])->id == stars[2]);
    }

    // One more of them is like the others, and what comes from a log is looked at once
    REQUIRE(desk.change(Did::Jobs, 50, [&](FightPlan& plan) {
        const std::string more = oneMore(plan, jobs[1].id);
        sendTo(plan, desk.sheet(), {jobs[0].id}, {}, {-11, 0});
        for (Move& move : plan.moves) move.rough = true;
        giveJob(plan, more, {plan.players[7].id});
        removeJob(plan, more);
    }));
    CHECK(stepFor(desk, again).state == Step::State::Rough);
    REQUIRE(desk.change(Did::Keep, 50, [&](FightPlan& plan) { lookedAt(plan, desk.sheet(), stepFor(desk, again)); }));
    CHECK(stepFor(desk, again).state == Step::State::Done);
    CHECK(stepFor(desk, table.soak).state == Step::State::Rough);
    REQUIRE(desk.change(Did::Keep, 50, [&](FightPlan& plan) { lookedAtAll(plan, desk.sheet()); }));
    CHECK(std::ranges::none_of(desk.plan().moves, &Move::rough));
}

// ---- Between steps --------------------------------------------------------------------------------------------------

namespace {

// Two tanks, two healers, four melee and four ranged; the boss is dragged from the middle to the east, then to the north
FightPlan dragged(const std::string& moves = {}, const std::string& more = {}) {
    std::string players;
    const auto add = [&](const char* id, int spec) { players += (players.empty() ? "" : ", ") + std::string("{\"id\": \"") + id + "\", \"spec\": " + std::to_string(spec) + "}"; };
    add("t1", 73), add("t2", 250), add("h1", 256), add("h2", 65);
    add("m1", 72), add("m2", 259), add("m3", 577), add("m4", 70);
    add("r1", 62), add("r2", 254), add("r3", 258), add("r4", 262);
    return planFrom(R"({"format": 1, "encounter": 1, "encounterName": "Test", "seconds": 90,
        "between": {"tanks": {"is": "front"}, "melee": {"is": "behind"}, "healers": {"is": "loose"}, "ranged": {"is": "loose"}},
        "enemies": [{"id": "boss", "npc": 7, "boss": true, "at": [0, 0]}],
        "casts": [{"id": "soak", "by": "boss", "spell": 5, "name": "Soak", "at": 60, "seconds": 4}],)" + more + R"(
        "players": [)" + players + R"(],
        "moves": [{"who": "healers", "at": 0, "to": [0, -18]}, {"who": "ranged", "at": 0, "to": [0, -20], "shape": "spread", "size": 8},
                  {"who": "boss", "by": 20, "to": [40, 0]}, {"who": "boss", "by": 40, "to": [40, 40]})" + moves + "]}");
}

double yards(Spot a, Spot b) { return std::hypot(a.east - b.east, a.north - b.north); }

struct Seen {
    explicit Seen(FightPlan plan) : desk(std::move(plan)) {}
    PlanDesk desk;
    Spot at(const std::string& id, double t) const { return desk.sheet().whereIs(id, t); }
    // Where the boss's tank is to somebody else's side of it: 1 on the same side, -1 right across
    double side(const std::string& id, double t) const {
        const Spot boss = at("boss", t), tank = at("t1", t), one = at(id, t);
        const Spot a{tank.east - boss.east, tank.north - boss.north}, b{one.east - boss.east, one.north - boss.north};
        return (a.east * b.east + a.north * b.north) / (std::hypot(a.east, a.north) * std::hypot(b.east, b.north));
    }
};

const char* const kMelee[] = {"m1", "m2", "m3", "m4"};
const char* const kFar[] = {"h1", "h2", "r1", "r2", "r3", "r4"};

}  // namespace

TEST_CASE("the raid goes along with the boss without a key frame for it", "[plan-edit]") {
    const Seen seen(dragged());
    for (const double t : {0.0, 10.0, 30.0, 59.0}) {
        INFO(t);
        const Spot boss = seen.at("boss", t);
        CHECK(yards(seen.at("t1", t), boss) < 13);
        for (const char* one : kMelee) {
            INFO(one);
            CHECK(yards(seen.at(one, t), boss) < 13);
            CHECK(seen.side(one, t) < -0.5);         // behind it
            CHECK(seen.desk.sheet().rests(one, t));
            CHECK_FALSE(seen.desk.sheet().doing(one, t));
        }
        for (const char* one : kFar) {
            INFO(one);
            CHECK(yards(seen.at(one, t), boss) < 31);
            CHECK(yards(seen.at(one, t), boss) > 9);
        }
        // The ranged are never in front
        CHECK(seen.side("r1", t) < 0);
    }
    // They keep apart, though they went a long way after it
    double apart = 1e9;
    for (const char* a : {"r1", "r2", "r3", "r4"}) {
        for (const char* b : {"r1", "r2", "r3", "r4"}) {
            if (a != b) apart = (std::min)(apart, yards(seen.at(a, 59), seen.at(b, 59)));
        }
    }
    CHECK(apart > 3);
}

TEST_CASE("somebody who runs out with something doesn't turn the boss", "[plan-edit]") {
    const Seen all(dragged());
    const Seen one(dragged(R"(, {"who": "r1", "by": 55, "to": [90, 50], "until": 57}, {"who": "h1", "by": 55, "to": [90, 60], "until": 57})"));
    CHECK(yards(all.at("r1", 55), one.at("r1", 55)) > 15);
    for (const double t : {45.0, 52.0, 55.0, 57.0, 80.0}) {
        INFO(t);
        CHECK(yards(all.at("t1", t), one.at("t1", t)) < 4);       // a third of the ranged are away
    }
}

TEST_CASE("the ranged don't walk for a boss that stays in reach", "[plan-edit]") {
    FightPlan plan = dragged();
    plan.moves[2].to.spot = {6, 3};
    plan.moves[3].to.spot = {-5, 0};
    const Seen seen(std::move(plan));
    for (const char* one : kFar) CHECK(yards(seen.at(one, 0), seen.at(one, 80)) < 0.1);
    for (const char* one : kMelee) CHECK(yards(seen.at(one, 80), seen.at("boss", 80)) < 13);
}

TEST_CASE("a role without anything between steps stays where it was left", "[plan-edit]") {
    FightPlan plan = dragged();
    plan.between.clear();
    const Seen seen(std::move(plan));
    CHECK(yards(seen.at("r1", 0), seen.at("r1", 80)) < 0.1);
    CHECK(yards(seen.at("m1", 0), seen.at("m1", 80)) < 0.1);
    CHECK_FALSE(seen.desk.sheet().rests("m1", 80));
}

TEST_CASE("everybody follows the boss unless the plan says otherwise", "[plan-edit]") {
    const FightPlan said = dragged();
    const std::string text = writePlan(said);
    CHECK(text.find("between") == std::string::npos);
    CHECK(planFrom(text) == said);
    FightPlan none = said;
    none.between.clear();
    CHECK(planFrom(writePlan(none)) == none);
}

TEST_CASE("a role can follow an add while it is there", "[plan-edit]") {
    FightPlan plan = dragged();
    plan.enemies.push_back({.id = "add", .name = "Shade", .npc = 8, .at = {-40, -30}, .from = {{}, 30}, .until = Moment{{}, 55}});
    plan.between["melee"].with = "add";
    REQUIRE(planFrom(writePlan(plan)) == plan);
    const Seen seen(plan);
    CHECK(yards(seen.at("m1", 25), seen.at("boss", 25)) < 13);
    CHECK(yards(seen.at("m1", 50), {-40, -30}) < 13);
    CHECK(yards(seen.at("r1", 50), seen.at("boss", 50)) < 31);
    CHECK(yards(seen.at("m1", 80), seen.at("boss", 80)) < 13);
    // Without the add they are with the boss
    plan.jobs.push_back({.id = "hold", .does = Does::Add, .cast = "soak"});
    plan.assigned["hold"] = {"add"};
    removeJob(plan, "hold");
    CHECK(plan.between.at("melee").with.empty());
    plan.between["melee"].with = "nobody";
    CHECK_FALSE(readPlan(writePlan(plan)));
}

TEST_CASE("a step comes first, and they go back to the boss when it is over", "[plan-edit]") {
    // One melee and one ranged have a spot for the cast, then the melee another one shortly after
    const Seen seen(dragged(R"(, {"who": "m1", "by": 64, "until": 65, "to": [40, 5]}, {"who": "r1", "by": 64, "until": 65, "to": [22, 30]},
                                  {"who": "m2", "by": 64, "until": 65, "to": [40, 5]}, {"who": "m2", "by": 68, "until": 69, "to": [35, 5]})"));
    CHECK(yards(seen.at("m1", 64), {40, 5}) < 0.3);
    CHECK_FALSE(seen.desk.sheet().rests("m1", 64.5));
    CHECK(yards(seen.at("m1", 75), seen.at("boss", 75)) < 13);
    CHECK(seen.desk.sheet().rests("m1", 75));
    // Still in range there, so no way back
    CHECK(yards(seen.at("r1", 80), {22, 30}) < 0.3);
    // Not to the boss and back in between
    CHECK(yards(seen.at("m2", 66), {40, 5}) < 0.3);
    CHECK(yards(seen.at("m2", 68), {35, 5}) < 0.3);
    CHECK(yards(seen.at("m2", 78), seen.at("boss", 78)) < 13);
}

TEST_CASE("whoever is put somewhere stays until the boss moves on", "[plan-edit]") {
    const Seen seen(dragged(R"(, {"who": "melee", "by": 30, "to": [40, -20]}, {"who": "t1", "by": 45, "to": [30, 40]})"));
    CHECK(yards(seen.at("m1", 33), {40, -20}) < 3);
    CHECK(yards(seen.at("m1", 45), seen.at("boss", 45)) < 14);
    CHECK_FALSE(seen.desk.sheet().frame(4).walk.late);
    // The tank has the boss turned to the west from there on, and the melee go round it
    CHECK(yards(seen.at("t1", 80), {30, 40}) < 0.3);
    CHECK(seen.at("m1", 80).east > 42);
}

TEST_CASE("somebody who went along with the boss is moved from where they are", "[plan-edit]") {
    PlanDesk desk{dragged()};
    CHECK(whoMovesWith(desk.plan(), desk.sheet(), "m1", 50) == Names{"melee"});
    const Spot was = desk.sheet().whereIs("m1", 50), other = desk.sheet().whereIs("m3", 50);
    REQUIRE(desk.change(Did::Move, 50, [&](FightPlan& plan) { moveBy(plan.moves[frameFor(plan, desk.sheet(), {"melee"}, 50)], {10, 0}); }));
    CHECK_THAT(desk.sheet().whereIs("m1", 50.1).east, WithinAbs(was.east + 10, 0.3));
    CHECK_THAT(desk.sheet().whereIs("m3", 50.1).north, WithinAbs(other.north, 0.3));
}

TEST_CASE("people change sides, and come into groups and leave them", "[plan-edit]") {
    PlanDesk desk{dragged()};
    REQUIRE(desk.change(Did::Group, 60, [](FightPlan& plan) { splitSides(plan, 60); }));
    const auto left = [&] { return membersOf(desk.plan(), {"left"}, 60); };
    const auto right = [&] { return membersOf(desk.plan(), {"right"}, 60); };
    const std::string one = left().front(), two = right().front();
    REQUIRE(desk.change(Did::Group, 60, [&](FightPlan& plan) { putInGroup(plan, "left", one, false, 60); }));
    CHECK(left().size() == 4);
    CHECK(std::ranges::contains(right(), one));
    REQUIRE(desk.change(Did::Group, 60, [&](FightPlan& plan) { putInGroup(plan, "left", two, true, 60); }));
    CHECK(left().size() == 5);
    CHECK(right().size() == 5);
    CHECK_FALSE(std::ranges::contains(right(), two));
    // The last one on a side can't go
    for (int i = 0; i < 9; ++i) desk.change(Did::Group, 60, [&](FightPlan& plan) { putInGroup(plan, "right", left().front(), true, 60); });
    CHECK(left().size() == 1);
    CHECK(right().size() == 9);

    REQUIRE(desk.change(Did::Group, 60, [&](FightPlan& plan) { setGroup(plan, "Kickers", {one}, 60); }));
    REQUIRE(desk.change(Did::Group, 60, [&](FightPlan& plan) { putInGroup(plan, "Kickers", two, true, 60); }));
    CHECK(membersOf(desk.plan(), {"Kickers"}, 60).size() == 2);
    REQUIRE(desk.change(Did::Group, 60, [&](FightPlan& plan) { putInGroup(plan, "Kickers", one, false, 60); }));
    CHECK(membersOf(desk.plan(), {"Kickers"}, 60) == Names{two});
    CHECK(right().size() == 9);              // which has nothing to do with it
    CHECK(readPlan(writePlan(desk.plan())).value() == desk.plan());
}

TEST_CASE("a raid splits into a left and a right side for a cast", "[plan-edit]") {
    PlanDesk desk{dragged()};
    REQUIRE(desk.change(Did::Group, 60, [](FightPlan& plan) { splitSides(plan, 60); }));
    const Names left = membersOf(desk.plan(), {"left"}, 60), right = membersOf(desk.plan(), {"right"}, 60);
    CHECK(left.size() == 5);
    CHECK(right.size() == 5);
    for (const char* role : {"healers", "melee", "ranged"}) {
        const Names all = membersOf(desk.plan(), {role}, 60);
        CHECK(std::ranges::count_if(all, [&](const std::string& id) { return std::ranges::contains(left, id); }) == static_cast<std::ptrdiff_t>(all.size() / 2));
    }
    // With a tank each only in the stage where it is asked for
    {
        FightPlan two = desk.plan();
        addStage(two, "Two rooms", "", 70);
        splitWithTanks(two, 75);
        const Names tanks = membersOf(two, {"tanks"}, 75);
        REQUIRE(tanks.size() == 2);
        CHECK(membersOf(two, {"left"}, 60) == left);
        CHECK(membersOf(two, {"right"}, 60) == right);
        for (const auto& [side, before, tank] : {std::tuple{"left", left, tanks[0]}, std::tuple{"right", right, tanks[1]}}) {
            Names now = membersOf(two, {side}, 75);
            CHECK(now.size() == 6);
            CHECK(std::erase(now, tank) == 1);
            CHECK(now == before);
        }
        const FightPlan once = two;
        splitWithTanks(two, 75);
        CHECK(two == once);
    }
    // A second split has the same people
    CHECK_FALSE(desk.change(Did::Group, 60, [](FightPlan& plan) { splitSides(plan, 60); }));

    REQUIRE(desk.change(Did::Move, 64, [&](FightPlan& plan) { sendTo(plan, desk.sheet(), {"left"}, {"soak", 4}, {28, 34}); }));
    REQUIRE(desk.change(Did::Move, 64, [&](FightPlan& plan) { sendTo(plan, desk.sheet(), {"right"}, {"soak", 4}, {52, 34}); }));
    for (const std::string& id : left) CHECK(yards(desk.sheet().whereIs(id, 64), {28, 34}) < 6);
    for (const std::string& id : right) CHECK(yards(desk.sheet().whereIs(id, 64), {52, 34}) < 6);
    for (const char* one : kMelee) {
        CHECK(yards(desk.sheet().whereIs(one, 80), desk.sheet().whereIs("boss", 80)) < 13);
        CHECK(desk.sheet().rests(one, 80));
    }
    CHECK(readPlan(writePlan(desk.plan())).value() == desk.plan());
}
