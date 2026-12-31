// Plans somebody plotted: reading them, and acting them out as a pull.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include "Core/Plan/PlanFight.h"

#include <rapidjson/document.h>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <random>
#include <set>
#include <sstream>

using namespace fight_plan;
using Catch::Matchers::WithinAbs;

namespace {

// Four players, a boss at the north edge, one cast; `more` goes on as further members. Nobody follows the boss, so that
// everybody is only where a key frame has them.
std::string planWith(const std::string& more, const std::string& casts = R"([{"id": "soak", "by": "boss", "spell": 100,
        "name": "Soak", "at": 20, "seconds": 3, "target": "tank", "shows": 2, "radius": 10}])") {
    return R"({"format": 1, "encounter": 3541, "encounterName": "Test Boss", "seconds": 60, "map": 2711, "middle": [-5897, 1214], "between": {},
        "players": [{"id": "tank", "name": "Aldric", "spec": 73}, {"id": "priest", "spec": 256},
                    {"id": "rogue", "spec": 259}, {"id": "evoker", "spec": 1467}],
        "enemies": [{"id": "boss", "name": "Test Boss", "npc": 266276, "boss": true, "at": [0, 20]}],
        "casts": )" + casts + (more.empty() ? "" : ", " + more) + "}";
}

FightPlan read(const std::string& json) {
    auto plan = readPlan(json);
    INFO((plan ? std::string() : plan.error()));
    REQUIRE(plan);
    return *plan;
}

std::string errorOf(const std::string& json) {
    const auto plan = readPlan(json);
    return plan ? "" : plan.error();
}

// Where somebody is by the last thing written about them up to then, in yards east and north of the middle
Spot whereIs(const PlannedFight& fight, std::string_view name, double seconds) {
    const ActorEvent* last = nullptr;
    for (const ActorEvent& e : fight.data->actorEvents) {
        if (e.source_actor == name && e.timestamp_ms <= seconds * 1000 + 1) last = &e;
    }
    REQUIRE(last);
    return {1214.0 - last->y_loc, last->x_loc + 5897.0};
}

std::string textOf(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    REQUIRE(file);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

// The guid the replay knows somebody by: enemies and players are counted in the plan's order
std::string guidOf(const FightPlan& plan, const std::string& id) {
    char guid[64] = "";
    for (size_t i = 0; i < plan.enemies.size(); ++i) {
        const Enemy& e = plan.enemies[i];
        if (e.id == id) std::snprintf(guid, sizeof(guid), "Creature-0-1-1-1-%u-%010zX", e.npc, i + 1);
    }
    for (size_t i = 0; i < plan.players.size(); ++i) {
        if (plan.players[i].id == id) std::snprintf(guid, sizeof(guid), "Player-1-%08zX", i + 1);
    }
    return guid;
}

struct Difference {
    int moments = 0;                 // how many places were looked at
    double yards = 0;                // the most anybody is off by
    std::string where;
};

// Holds a plan against the .csv beside it, which fight_plan_positions.py worked out on its own. Somebody who isn't there
// at the time is left out.
Difference differenceTo(const std::filesystem::path& csv, const FightPlan& plan) {
    const PlannedFight fight = playPlan(plan);
    std::map<std::string, std::vector<const ActorEvent*>> written;
    for (const ActorEvent& e : fight.data->actorEvents) written[std::string(e.source_guid)].push_back(&e);
    Difference difference;
    std::istringstream lines(textOf(csv));
    for (std::string line; std::getline(lines, line);) {
        std::istringstream parts(line);
        std::string seconds, id, east, north;
        std::getline(parts, seconds, ',');
        std::getline(parts, id, ',');
        std::getline(parts, east, ',');
        std::getline(parts, north, ',');
        const int32_t ms = static_cast<int32_t>(std::lround(std::stod(seconds) * 1000));
        const auto& theirs = written[guidOf(plan, id)];
        const auto next = std::ranges::upper_bound(theirs, ms, {}, &ActorEvent::timestamp_ms);
        // Somebody who stands still is written down once a second
        if (next == theirs.begin() || (*std::prev(next))->timestamp_ms < ms - 1000) continue;
        const ActorEvent& last = **std::prev(next);
        const double off = std::hypot(plan.middleY - last.y_loc - std::stod(east), last.x_loc - plan.middleX - std::stod(north));
        ++difference.moments;
        if (off > difference.yards) difference.yards = off, difference.where = line;
    }
    return difference;
}

void checkAt(Spot spot, double east, double north, double within = 0.1) {
    CHECK_THAT(spot.east, WithinAbs(east, within));
    CHECK_THAT(spot.north, WithinAbs(north, within));
}

}  // namespace

TEST_CASE("every key frame has a number of its own, whatever the file says", "[fight-plan]") {
    const auto plan = readPlan(R"({"format": 1, "encounter": 1, "encounterName": "Test", "seconds": 90, "players": [{"id": "a", "name": "A", "spec": 62}],
        "moves": [{"who": "a", "at": 1, "to": [0, 0]}, {"who": "a", "at": 9, "to": [1, 0], "number": 0}, {"who": "a", "at": 20, "to": [2, 0]},
                  {"who": "a", "at": 30, "to": [3, 0], "number": 7}, {"who": "a", "at": 40, "to": [4, 0], "number": 7}]})");
    REQUIRE(plan);
    std::vector<uint32_t> numbers;
    for (const Move& move : plan->moves) numbers.push_back(move.number);
    CHECK(numbers == std::vector<uint32_t>{6, 0, 2, 7, 5});
}

TEST_CASE("a plan's own groups come from the specs", "[fight-plan]") {
    const FightPlan plan = read(planWith(R"("groups": {"pair": ["tank", "ranged"], "both": ["pair", "tank"]})"));
    CHECK(membersOf(plan, {"everyone"}).size() == 4);
    CHECK(membersOf(plan, {"tanks"}) == std::vector<std::string>{"tank"});
    CHECK(membersOf(plan, {"healers"}) == std::vector<std::string>{"priest"});
    CHECK(membersOf(plan, {"melee"}) == std::vector<std::string>{"rogue"});
    CHECK(membersOf(plan, {"ranged"}) == std::vector<std::string>{"evoker"});
    CHECK(membersOf(plan, {"both", "rogue"}) == std::vector<std::string>{"tank", "evoker", "rogue"});
}

TEST_CASE("a moment tied to a cast moves with it", "[fight-plan]") {
    const auto with = [](int first) {
        return read(planWith("", R"([{"id": "one", "by": "boss", "spell": 1, "at": )" + std::to_string(first) +
                                     R"(}, {"id": "two", "by": "boss", "spell": 2, "at": {"cast": "one", "plus": 10}}])"));
    };
    CHECK(secondsOf(with(5), {"two", -3}) == 12);
    CHECK(secondsOf(with(9), {"two", -3}) == 16);
}

TEST_CASE("a plan that can't be played says what is wrong and where", "[fight-plan]") {
    CHECK(errorOf("{\n\"format\": 1,\n oops}").starts_with("line 3: "));
    CHECK(errorOf("[]") == "the plan: should be an object");
    CHECK(errorOf(R"({"format": 2})") == "the plan: was made by a newer AwowLab");
    CHECK(errorOf(R"({"weather": "rain", "format": 2})") == "the plan: was made by a newer AwowLab");
    CHECK(errorOf(R"({"weather": "rain", "format": 1})") == "the plan: doesn't know 'weather'");
    CHECK(errorOf("{}") == "the plan: has no format");
    CHECK(errorOf(planWith(R"("moves": [{"who": "rdsp", "at": 1, "to": [0, 0]}])")) == "moves[0].who: nobody is called 'rdsp'");
    CHECK(errorOf(planWith(R"("moves": [{"who": "tank", "at": 1, "to": "melee"}])")) ==
          "moves[0].to: 'melee' is a group, not somebody");
    CHECK(errorOf(planWith(R"("moves": [{"who": "tank", "at": {"cast": "nope"}, "to": [0, 0]}])")) ==
          "moves[0].at: no cast is called 'nope'");
    CHECK(errorOf(planWith(R"("moves": [{"who": "tank", "at": 61, "to": [0, 0]}])")) == "moves[0].at: is outside the fight");
    CHECK(errorOf(planWith(R"("moves": [{"who": "tank", "at": 9, "until": 9, "to": [0, 0]}])")) ==
          "moves[0].until: should be later than when it begins");
    CHECK(errorOf(planWith(R"("moves": [{"who": "tank", "at": 9, "too": [0, 0]}])")) == "moves[0]: doesn't know 'too'");
    CHECK(errorOf(planWith(R"("groups": {"a": ["b"], "b": ["a"]})")).ends_with("is part of itself"));
    CHECK(errorOf(planWith(R"("groups": {"tank": ["rogue"]})")) == "groups: 'tank' is taken");
    CHECK(errorOf(planWith("", R"([{"id": "a", "by": "boss", "spell": 1, "at": {"cast": "a"}}])")) ==
          "casts[0].at: 'a' waits for itself");
    CHECK(errorOf(planWith("", R"([{"by": "boss", "spell": 1, "at": 1e999}])")) != "");
}

TEST_CASE("key frames walk people there, at a walk, and keep them there", "[fight-plan]") {
    const PlannedFight fight = playPlan(read(planWith(
        R"("moves": [{"who": "tank", "at": 0, "to": [0, 0]}, {"who": "tank", "at": 10, "to": [35, 0]}])")));
    checkAt(whereIs(fight, "Aldric", 0), 0, 0);
    checkAt(whereIs(fight, "Aldric", 10), 0, 0, 0.8);
    checkAt(whereIs(fight, "Aldric", 12), 14, 0, 0.8);
    checkAt(whereIs(fight, "Aldric", 15.2), 35, 0);
    checkAt(whereIs(fight, "Aldric", 60), 35, 0);

    // Whoever stood still for a while is written down once more as they set off, or the replay would slide them there
    std::vector<int32_t> times;
    for (const ActorEvent& e : fight.data->actorEvents) {
        if (e.source_actor == "Aldric") times.push_back(e.timestamp_ms);
    }
    CHECK(std::ranges::is_sorted(times));
    CHECK(std::ranges::any_of(times, [](int32_t t) { return t >= 9800 && t < 10000; }));
    for (size_t i = 1; i < times.size(); ++i) CHECK(times[i] - times[i - 1] <= 1100);
}

TEST_CASE("whoever a job sent off stays there until something else moves them", "[fight-plan]") {
    const auto played = [](const std::string& back) {
        return playPlan(read(planWith(
            R"("moves": [{"who": "everyone", "at": 0, "to": [0, 0], "shape": "stack", "size": 0},
                         {"who": "rogue", "by": 10, "until": 12, )" + back + R"("to": [20, 0]},
                         {"who": "priest", "by": 15, "until": 17, "to": [0, 20]},
                         {"who": "everyone", "by": 30, "to": [0, -10], "shape": "stack", "size": 0},
                         {"who": "rogue", "by": 40, "until": 42, "to": [5, 5]}])")));
    };
    const PlannedFight stays = played("");
    checkAt(whereIs(stays, "rogue", 11), 20, 0);
    checkAt(whereIs(stays, "rogue", 25), 20, 0);          // its job is over, and nobody has asked them to walk
    checkAt(whereIs(stays, "priest", 25), 0, 20);
    checkAt(whereIs(stays, "evoker", 25), 0, 0);
    checkAt(whereIs(stays, "rogue", 31), 0, -10);         // the next key frame that names them does
    checkAt(whereIs(stays, "rogue", 50), 5, 5);
    const PlannedFight goes = played(R"("back": true, )");
    checkAt(whereIs(goes, "rogue", 11), 20, 0);
    checkAt(whereIs(goes, "rogue", 25), 0, 0);
}

TEST_CASE("an exception ends and its player goes back to the group", "[fight-plan]") {
    const PlannedFight fight = playPlan(read(planWith(
        R"("moves": [{"who": "everyone", "at": 0, "to": [0, 0], "shape": "stack", "size": 0},
                     {"who": "rogue", "at": 10, "until": 20, "to": [20, 0]},
                     {"who": "everyone", "at": 15, "to": [0, -10], "shape": "stack", "size": 0}])")));
    checkAt(whereIs(fight, "rogue", 14), 20, 0);
    checkAt(whereIs(fight, "priest", 18), 0, -10);
    checkAt(whereIs(fight, "rogue", 19.9), 20, 0);        // the group moving on doesn't call them back early
    checkAt(whereIs(fight, "rogue", 40), 0, -10);
}

TEST_CASE("a stage can be in another room", "[fight-plan]") {
    const FightPlan plan = read(planWith(R"("stages": [{"name": "One", "at": 0}, {"name": "Two", "at": {"cast": "soak", "plus": 5}, "room": 2},
        {"name": "Three", "at": 40, "room": 3, "map": 2713}])"));
    CHECK(read(writePlan(plan)) == plan);
    const auto changes = playPlan(plan).data->mapChangeEvents;
    REQUIRE(changes.size() == 3);
    CHECK(changes[0].room == 1);
    CHECK(changes[1].room == 2);
    CHECK(changes[1].timestamp_ms == 25000);
    CHECK(changes[1].map_id == 2711);
    CHECK(changes[2].map_id == 2713);
    // One room says nothing about rooms, as a log does
    CHECK(playPlan(read(planWith(""))).data->mapChangeEvents.front().room == 0);
    CHECK_FALSE(readPlan(planWith(R"("stages": [{"name": "One", "at": 0, "room": 0}])")));
}

TEST_CASE("a knock throws everyone straight away from where they stood", "[fight-plan]") {
    const std::string knock = R"({"who": "everyone", "at": 20, "until": 22, "to": [0, 0], "thrown": 30})";
    const auto fly = [&](const std::string& rogue, const std::string& more = {}) {
        return playPlan(read(planWith(R"("moves": [{"who": "everyone", "at": 0, "to": [0, -10], "size": 0},
            {"who": "rogue", "at": 0, "to": )" + rogue + "}, " + knock + more + "]")));
    };
    const PlannedFight fight = fly("[10, 0]");
    CHECK_THAT(whereIs(fight, "rogue", 19.9).east, WithinAbs(10, 0.2));
    const Spot half = whereIs(fight, "rogue", 21), landed = whereIs(fight, "rogue", 23), other = whereIs(fight, "priest", 23);
    CHECK_THAT(half.east, WithinAbs(25, 2));
    CHECK_THAT(landed.east, WithinAbs(40, 0.3));
    CHECK_THAT(landed.north, WithinAbs(0, 0.3));
    CHECK_THAT(other.north, WithinAbs(-40, 0.3));
    // Who stands somewhere else lands somewhere else, and stays there
    const PlannedFight moved = fly("[0, 10]");
    CHECK_THAT(whereIs(moved, "rogue", 50).north, WithinAbs(40, 0.3));
    // What comes next starts from the landing, and not before it
    const PlannedFight next = fly("[10, 0]", R"(, {"who": "rogue", "by": 22.5, "to": [0, 0]})");
    CHECK_THAT(whereIs(next, "rogue", 21.9).east, WithinAbs(38.5, 2));
    CHECK(whereIs(next, "rogue", 23.5).east < 35);
    CHECK_THAT(whereIs(next, "rogue", 40).east, WithinAbs(0, 0.5));
    const FightPlan plan = read(planWith("\"moves\": [" + knock + "]"));
    CHECK(plan.moves.front().thrown == 30);
    CHECK(read(writePlan(plan)) == plan);
}

TEST_CASE("groups take their shape", "[fight-plan]") {
    const auto at = [](const std::string& shape) {
        return playPlan(read(planWith(R"("moves": [{"who": "everyone", "at": 0, "to": [5, 5], )" + shape + "}]")));
    };
    const PlannedFight ring = at(R"("shape": "ring", "size": 10)");
    checkAt(whereIs(ring, "Aldric", 1), 5, 15);
    checkAt(whereIs(ring, "priest", 1), 15, 5);
    const PlannedFight line = at(R"("shape": "line", "size": 30, "turn": 90)");
    checkAt(whereIs(line, "Aldric", 1), -10, 5);
    checkAt(whereIs(line, "evoker", 1), 20, 5);
    const PlannedFight spread = at(R"("shape": "spread", "size": 12)");
    for (const char* a : {"Aldric", "priest", "rogue", "evoker"}) {
        for (const char* b : {"Aldric", "priest", "rogue", "evoker"}) {
            const Spot p = whereIs(spread, a, 1), q = whereIs(spread, b, 1);
            if (a != b) CHECK(std::hypot(p.east - q.east, p.north - q.north) > 6);
        }
    }
}

TEST_CASE("staying with a unit follows it, and the unit itself stays", "[fight-plan]") {
    const PlannedFight fight = playPlan(read(planWith(
        R"("moves": [{"who": "boss", "at": 0, "to": [0, 20]}, {"who": "boss", "at": 5, "to": [0, -20], "speed": 5},
                     {"who": "tank", "at": 0, "to": {"unit": "boss", "plus": [0, -5]}},
                     {"who": "everyone", "at": 40, "to": "tank", "shape": "stack", "size": 0}])")));
    checkAt(whereIs(fight, "Aldric", 1), 0, 15);
    checkAt(whereIs(fight, "Aldric", 30), 0, -25, 0.5);
    checkAt(whereIs(fight, "Aldric", 60), 0, -25, 0.5);
    checkAt(whereIs(fight, "rogue", 60), 0, -25, 0.5);
}

TEST_CASE("casts, debuffs, deaths and health reach the pull", "[fight-plan]") {
    const PlannedFight fight = playPlan(read(planWith(
        R"("marks": [{"on": ["healers", "melee"], "spell": 200, "name": "Mark", "at": {"cast": "soak", "plus": 1}, "seconds": 6, "shows": true}],
           "deaths": [{"who": "rogue", "at": 30, "back": 40}])")));
    const ExtractedData& data = *fight.data;

    REQUIRE(data.spellCastEvents.size() == 1);
    CHECK(data.spellCastEvents[0].start_timestamp_ms == 20000);
    CHECK(data.spellCastEvents[0].end_timestamp_ms == 23000);
    CHECK(data.guidToNameMap.at(data.spellCastEvents[0].target_guid) == "Aldric");
    CHECK(data.hostileGuids.contains(data.spellCastEvents[0].actor_guid));
    CHECK(data.npcIdOf(data.spellCastEvents[0].actor_guid) == 266276);
    CHECK(data.bossNpcIds.contains(266276));

    REQUIRE(data.auraEvents.size() == 4);
    CHECK(data.auraEvents.front().timestamp_ms == 21000);
    CHECK(data.auraEvents.front().event_type == AuraEventType::Applied);
    CHECK(data.auraEvents.back().timestamp_ms == 27000);
    CHECK(data.auraEvents.back().event_type == AuraEventType::Removed);

    REQUIRE(data.deathEvents.size() == 1);
    REQUIRE(data.resurrectEvents.size() == 1);
    CHECK(std::ranges::none_of(data.actorEvents, [](const ActorEvent& e) {
        return e.source_actor == "rogue" && e.timestamp_ms >= 30000 && e.timestamp_ms < 40000;
    }));
    CHECK(std::ranges::any_of(data.actorEvents, [](const ActorEvent& e) { return e.source_actor == "rogue" && e.timestamp_ms >= 40000; }));
    CHECK(data.combatantInfoEvents.size() == 4);
}

TEST_CASE("the boss faces whoever it casts at, else the tank", "[fight-plan]") {
    const PlannedFight fight = playPlan(read(planWith(
        R"("moves": [{"who": "tank", "at": 0, "to": [0, 0]}, {"who": "rogue", "at": 0, "to": [20, 20]}])",
        R"([{"by": "boss", "spell": 1, "at": 20, "seconds": 3, "target": "rogue"}])")));
    const auto facing = [&](double seconds) {
        const ActorEvent* last = nullptr;
        for (const ActorEvent& e : fight.data->actorEvents) {
            if (e.source_actor == "Test Boss" && e.timestamp_ms <= seconds * 1000 + 1) last = &e;
        }
        REQUIRE(last);
        return last->facing_radians / 10000.0;
    };
    constexpr double kPi = 3.14159265;
    CHECK_THAT(facing(10), WithinAbs(kPi, 0.05));            // south
    CHECK_THAT(facing(21), WithinAbs(1.5 * kPi, 0.05));      // east
    CHECK_THAT(facing(30), WithinAbs(kPi, 0.05));
}

TEST_CASE("a cast at the floor lands on somebody nobody sees", "[fight-plan]") {
    const PlannedFight fight = playPlan(read(planWith("", R"([{"by": "boss", "spell": 1, "at": 20, "target": [7, -9], "shows": 5}])")));
    checkAt(whereIs(fight, "Floor", 20), 7, -9);
    const std::string& guid = fight.data->spellCastEvents.at(0).target_guid;
    CHECK(fight.data->guidToNameMap.at(guid) == "Floor");
    CHECK_FALSE(fight.data->hostileGuids.contains(guid));
}

TEST_CASE("health goes in a straight line between the points given", "[fight-plan]") {
    std::string json = planWith("");
    json.replace(json.find("\"at\": [0, 20]"), 13, "\"at\": [0, 20], \"health\": [[0, 100], [40, 20]]");
    const PlannedFight fight = playPlan(read(json));
    const auto percentAt = [&](int32_t ms) {
        for (const ResourceEvent& e : fight.data->resourceEvents) {
            if (e.actor_guid.starts_with("Creature") && e.timestamp_ms == ms) return 100.0 * e.current_health / e.max_health;
        }
        return -1.0;
    };
    CHECK_THAT(percentAt(0), WithinAbs(100, 0.01));
    CHECK_THAT(percentAt(20000), WithinAbs(60, 0.01));
    CHECK_THAT(percentAt(55000), WithinAbs(20, 0.01));
}

TEST_CASE("a beam is drawn from its caster, the way they face", "[fight-plan]") {
    const std::string beam = R"([{"by": "boss", "spell": 7, "at": 20, "seconds": 4, "target": "tank", "drawn": "caster", "shows": 2}])";
    const PlannedFight fight = playPlan(read(planWith("", beam)));
    rapidjson::Document notes;
    notes.Parse(fight.notes.c_str());
    REQUIRE_FALSE(notes.HasParseError());
    const auto& rule = notes["triggers"][0];
    CHECK(std::string(rule["timing"].GetString()) == "OnCastStart");
    CHECK(std::string(rule["anchor"].GetString()) == "CasterFacing");
    CHECK(rule["durationMs"].GetInt() == 6000);
    CHECK(errorOf(planWith("", R"([{"by": "boss", "spell": 7, "at": 20, "drawn": "target", "shows": 2}])")) ==
          "casts[0].drawn: there is no target");
}

TEST_CASE("a beam aims at where its target will be when it lands", "[fight-plan]") {
    // The rogue walks from east of the boss to south of it while the boss casts
    const PlannedFight fight = playPlan(read(planWith(
        R"("moves": [{"who": "rogue", "at": 0, "to": [20, 20]}, {"who": "rogue", "at": 21, "to": [0, 0], "speed": 14}])",
        R"([{"by": "boss", "spell": 7, "at": 20, "seconds": 5, "target": "rogue", "drawn": "caster", "shows": 2}])")));
    for (const ActorEvent& e : fight.data->actorEvents) {
        if (e.source_actor != "Test Boss" || e.timestamp_ms < 20000 || e.timestamp_ms >= 27000) continue;
        CHECK_THAT(e.facing_radians / 10000.0, WithinAbs(3.14159, 0.05));
    }
    checkAt(whereIs(fight, "rogue", 20.5), 20, 20);       // the rehearsal moved nobody
}

TEST_CASE("one rule draws every use of a spell", "[fight-plan]") {
    const PlannedFight fight = playPlan(read(planWith("", R"([
        {"by": "boss", "spell": 5, "at": 5, "seconds": 2, "target": "tank", "shows": 2, "radius": 6},
        {"by": "boss", "spell": 5, "at": 25, "seconds": 3, "target": "rogue", "shows": 4, "radius": 9},
        {"by": "boss", "spell": 6, "at": 30}])")));
    rapidjson::Document notes;
    notes.Parse(fight.notes.c_str());
    REQUIRE_FALSE(notes.HasParseError());
    const auto& rules = notes["triggers"];
    // The boss's half of it, and where it lands
    REQUIRE(rules.Size() == 2);
    CHECK(rules[0]["spell_id"].GetInt() == 5);
    CHECK(std::string(rules[0]["effectHalf"].GetString()) == "boss");
    CHECK(std::string(rules[0]["timing"].GetString()) == "OnCastStart");
    CHECK(std::string(rules[1]["effectHalf"].GetString()) == "landing");
    CHECK(rules[1]["spell_id"].GetInt() == 5);
    CHECK(rules[1]["leadTimeMs"].GetInt() == 3000);
    CHECK(rules[1]["durationMs"].GetInt() == 7000);
    CHECK(rules[1]["dimensions"][0].GetFloat() == 9.0f);
    CHECK(std::string(rules[1]["drawAs"].GetString()) == "effect");
    // It lasts as long as the longest of them, and each is still gone at its own time
    const auto& casts = fight.data->spellCastEvents;
    REQUIRE(casts.size() == 3);
    CHECK(casts[0].gone_ms == 9000);
    CHECK(casts[1].gone_ms == 32000);
    CHECK(casts[2].gone_ms == 30000);
}

TEST_CASE("a debuff is on whoever has it until it goes off", "[fight-plan]") {
    const auto carried = [](const std::string& lasts, int due) {
        const PlannedFight fight = playPlan(read(planWith(
            R"("jobs": [{"id": "mark", "does": "debuff", "cast": "one", "whoever": "rogue", "debuff": 101)" + lasts + R"(}],
               "assigned": {"mark": "rogue"}, "moves": [{"who": "mark", "by": {"cast": "one", "plus": )" + std::to_string(due) + R"(}, "to": [20, 20]}])",
            R"([{"id": "one", "by": "boss", "spell": 100, "name": "Mark", "at": 20, "seconds": 3, "target": "mark", "shows": 2}])")));
        std::vector<int32_t> times;
        for (const AuraEvent& aura : fight.data->auraEvents) {
            if (aura.spell_id == 101) times.push_back(aura.timestamp_ms);
        }
        return times;
    };
    CHECK(carried(R"(, "lasts": 6)", 9) == std::vector<int32_t>{23000, 29000});
    CHECK(carried("", 9) == std::vector<int32_t>{23000, 29000});         // not said: from when the cast ends
    CHECK(carried(R"(, "lasts": 2)", 3) == std::vector<int32_t>{21000, 23000});   // it goes off as the cast ends
    CHECK(carried("", 3) == std::vector<int32_t>{20000, 23000});         // never before the cast
}

TEST_CASE("everybody is there by the time a key frame says", "[fight-plan]") {
    const PlannedFight fight = playPlan(read(planWith(
        R"("moves": [{"who": "tank", "at": 0, "to": [0, 0]}, {"who": "rogue", "at": 0, "to": [0, 0]},
                     {"who": "rogue", "by": 20, "to": [14, 0]}, {"who": "tank", "by": 20, "to": [70, 0]}])")));
    // 7 yards a second: 2 s before for the one, 10 s before for the other
    checkAt(whereIs(fight, "rogue", 17.9), 0, 0, 0.8);
    checkAt(whereIs(fight, "rogue", 19), 7, 0, 0.8);
    checkAt(whereIs(fight, "rogue", 20), 14, 0, 0.36);
    checkAt(whereIs(fight, "Aldric", 9.9), 0, 0, 0.8);
    checkAt(whereIs(fight, "Aldric", 15), 35, 0, 0.8);
    checkAt(whereIs(fight, "Aldric", 20), 70, 0, 0.36);
}

TEST_CASE("whoever can't make it from the start still begins there", "[fight-plan]") {
    const PlannedFight fight = playPlan(read(planWith(
        R"("moves": [{"who": "everyone", "at": 0, "to": [0, 0], "size": 0}, {"who": "everyone", "by": 4, "to": [35, 0], "size": 0, "spread": 3}])")));
    for (const char* name : {"Aldric", "priest", "rogue", "evoker"}) {
        checkAt(whereIs(fight, name, 0), 0, 0, 0.1);
        checkAt(whereIs(fight, name, 2.6), 17.5, 0, 0.8);
        checkAt(whereIs(fight, name, 5.2), 35, 0, 0.36);
    }
    CHECK(fight.walks[1].late);
    CHECK(fight.walks[1].latecomers == 4);
}

TEST_CASE("nobody leaves before they are done with what came before", "[fight-plan]") {
    const PlannedFight fight = playPlan(read(planWith(
        R"("moves": [{"who": "everyone", "at": 0, "to": [0, 0], "size": 0}, {"who": "rogue", "by": 10, "to": [0, 35]},
                     {"who": "rogue", "by": 12, "to": [70, 35]},
                     {"who": "tank", "at": 10, "until": 18, "to": [7, 0]}, {"who": "tank", "by": 19, "to": [0, 70]}])")));
    checkAt(whereIs(fight, "rogue", 9.9), 0, 35, 0.8);    // there first, then on, though that makes them late
    checkAt(whereIs(fight, "rogue", 15), 35, 35, 1);
    checkAt(whereIs(fight, "rogue", 20.2), 70, 35, 0.36);
    checkAt(whereIs(fight, "Aldric", 17.9), 7, 0);
    CHECK(whereIs(fight, "Aldric", 19).north > 5);
}

TEST_CASE("a new key frame takes over from one people haven't followed yet", "[fight-plan]") {
    const PlannedFight fight = playPlan(read(planWith(
        R"("moves": [{"who": "everyone", "at": 0, "to": [0, 0], "size": 0}, {"who": "everyone", "at": 10, "to": [200, 0], "size": 0, "spread": 9},
                     {"who": "everyone", "at": 12, "to": [0, 7], "size": 0}, {"who": "everyone", "by": 25, "to": [0, 28], "size": 0}])")));
    for (const char* name : {"Aldric", "priest", "rogue", "evoker"}) {
        checkAt(whereIs(fight, name, 20), 0, 7);          // nobody is still to go to the one before
        checkAt(whereIs(fight, name, 25), 0, 28, 0.36);   // nor counts as on the way there
    }
}

TEST_CASE("people trickle in one after the other, the same way every time", "[fight-plan]") {
    const auto arrivals = [](const std::string& more, const std::string& before = "") {
        const PlannedFight fight = playPlan(read(planWith(
            R"("moves": [{"who": "everyone", "at": 0, "to": [0, 0], "size": 0}, )" + before +
            R"({"who": "everyone", "to": [21, 0], "size": 0, )" + more + "}]")));
        std::vector<double> times;
        for (const char* name : {"Aldric", "priest", "rogue", "evoker"}) {
            const auto there = std::ranges::find_if(fight.data->actorEvents, [&](const ActorEvent& e) {
                return e.source_actor == name && 1214.0 - e.y_loc > 20.9;
            });
            REQUIRE(there != fight.data->actorEvents.end());
            times.push_back(there->timestamp_ms / 1000.0);
        }
        return times;
    };
    const std::vector<double> by = arrivals(R"("by": 20, "spread": 4)");
    const auto [first, last] = std::ranges::minmax(by);
    CHECK_THAT(first, WithinAbs(16, 0.11));
    CHECK_THAT(last, WithinAbs(20, 0.11));
    CHECK(std::ranges::count_if(by, [&](double t) { return t > first + 0.05 && t < last - 0.05; }) == 2);
    CHECK(arrivals(R"("by": 20, "spread": 4)") == by);

    const std::vector<double> at = arrivals(R"("at": 20, "spread": 4)");
    CHECK_THAT(std::ranges::min(at), WithinAbs(23, 0.11));
    CHECK_THAT(std::ranges::max(at), WithinAbs(27, 0.11));

    // The order belongs to the key frame's number, which is its place in the list if the file gives none
    CHECK(arrivals(R"("by": 20, "spread": 4, "number": 1)") == by);
    CHECK(arrivals(R"("by": 20, "spread": 4, "number": 1)", R"({"who": "tank", "at": 5, "to": [0, 0]}, )") == by);
    CHECK(arrivals(R"("by": 20, "spread": 4, "number": 2)") != by);

    // At the very start they are in place, as without a spread
    const PlannedFight start = playPlan(read(planWith(R"("moves": [{"who": "everyone", "by": 0, "spread": 9, "to": [5, 5], "size": 0}])")));
    for (const char* name : {"Aldric", "priest", "rogue", "evoker"}) checkAt(whereIs(start, name, 0), 5, 5);
}

TEST_CASE("places somebody arranged are kept", "[fight-plan]") {
    const PlannedFight fight = playPlan(read(planWith(
        R"("moves": [{"who": ["rogue", "priest", "tank"], "at": 0, "to": [10, 10], "places": [[1, 2], [-3, 4]], "shape": "ring", "size": 6}])")));
    checkAt(whereIs(fight, "rogue", 1), 11, 12);
    checkAt(whereIs(fight, "priest", 1), 7, 14);
    checkAt(whereIs(fight, "Aldric", 1), 10 + 6 * std::sin(4.18879), 10 + 6 * std::cos(4.18879));   // the shape's third place
}

TEST_CASE("a group can be other people from a stage on", "[fight-plan]") {
    const FightPlan plan = read(planWith(R"("groups": {"soakers": ["rogue"]}, "stages": [
        {"name": "One", "phase": 1, "at": 0}, {"name": "Two", "phase": 2, "at": 20, "groups": {"soakers": ["priest", "tanks"]}},
        {"at": 40, "groups": {"late": ["evoker"]}}],
        "moves": [{"who": "everyone", "at": 0, "to": [0, 0], "size": 0}, {"who": "soakers", "at": 5, "to": [10, 0], "size": 0},
                  {"who": "soakers", "at": 20, "to": [20, 0], "size": 0}])"));
    CHECK(membersOf(plan, {"soakers"}) == std::vector<std::string>{"rogue"});
    CHECK(membersOf(plan, {"soakers"}, 19.9) == std::vector<std::string>{"rogue"});
    CHECK(membersOf(plan, {"soakers"}, 20) == std::vector<std::string>{"priest", "tank"});
    CHECK(membersOf(plan, {"soakers"}, 50) == std::vector<std::string>{"priest", "tank"});
    CHECK(membersOf(plan, {"late"}, 3) == std::vector<std::string>{"evoker"});
    const PlannedFight fight = playPlan(plan);
    checkAt(whereIs(fight, "rogue", 30), 10, 0);
    checkAt(whereIs(fight, "priest", 30), 20, 0);
    checkAt(whereIs(fight, "Aldric", 30), 20, 0);
}

namespace {

// Everything a plan is acted out as, to hold two against each other
std::string everythingIn(const PlannedFight& fight) {
    std::ostringstream all;
    all << std::hexfloat;
    for (const auto& e : fight.data->actorEvents) {
        all << e.source_guid << ' ' << e.timestamp_ms << ' ' << e.x_loc << ' ' << e.y_loc << ' ' << e.facing_radians << '\n';
    }
    for (const auto& e : fight.data->spellCastEvents) {
        all << e.actor_guid << ' ' << e.target_guid << ' ' << e.spell_id << ' ' << e.start_timestamp_ms << ' ' << e.end_timestamp_ms << '\n';
    }
    for (const auto& e : fight.data->auraEvents) {
        all << e.target_guid << ' ' << e.source_guid << ' ' << e.spell_id << ' ' << static_cast<int>(e.event_type) << ' ' << e.timestamp_ms << '\n';
    }
    for (const auto& e : fight.data->resourceEvents) all << e.actor_guid << ' ' << e.timestamp_ms << ' ' << e.current_health << '\n';
    for (const auto& e : fight.data->deathEvents) all << e.actor_guid << ' ' << e.timestamp_ms << '\n';
    all << fight.notes;
    return all.str();
}

FightPlan shippedPlan(const std::string& name) { return read(textOf(std::filesystem::path(PLANS_DIR) / name)); }

}  // namespace

TEST_CASE("a plan with jobs plays exactly like the one that names its people", "[fight-plan]") {
    const FightPlan named = shippedPlan("today.awplan");
    FightPlan jobs = shippedPlan("jobs.awplan");
    CHECK(jobs.jobs.size() == 9);
    CHECK(everythingIn(playPlan(jobs)) == everythingIn(playPlan(named)));

    // Other people for the same jobs: only `assigned` changes
    jobs.assigned["beam1.who"] = {"mage"};
    const PlannedFight fight = playPlan(jobs);
    const auto beam = std::ranges::find_if(fight.data->spellCastEvents, [](const SpellCastEvent& e) { return e.spell_id == 1308484; });
    REQUIRE(beam != fight.data->spellCastEvents.end());
    CHECK(beam->target_guid == guidOf(jobs, "mage"));
    const Spot mage = whereIs(fight, "Mage", 13), before = whereIs(playPlan(named), "Priest", 13);
    checkAt(mage, before.east, before.north);
}

TEST_CASE("a job nobody has moves nobody, and its cast goes to its spot", "[fight-plan]") {
    const std::string casts = R"([{"id": "soak", "by": "boss", "spell": 100, "at": 20, "seconds": 3, "target": "first", "shows": 2}])";
    const auto with = [&](const std::string& more) {
        return playPlan(read(planWith(R"("jobs": [{"id": "other", "cast": "soak"}, {"id": "first", "name": "soak", "cast": "soak"}], )" + more, casts)));
    };
    const auto target = [](const PlannedFight& fight) {
        REQUIRE(fight.data->spellCastEvents.size() == 1);
        const std::string guid = fight.data->spellCastEvents[0].target_guid;
        const auto it = std::ranges::find(fight.data->actorEvents, guid, &ActorEvent::source_guid);
        REQUIRE(it != fight.data->actorEvents.end());
        return Spot{1214.0 - it->y_loc, it->x_loc + 5897.0};
    };
    const std::string everyone = R"({"who": "everyone", "at": 0, "to": [0, 0], "size": 0})";
    const PlannedFight fight = with(R"("moves": [)" + everyone + R"(, {"who": "first", "by": 5, "to": [1, 1]},
        {"who": ["rogue", "first"], "by": 22, "to": [15, 5]}, {"who": "first", "by": 40, "to": [2, 2]}])");
    checkAt(target(fight), 15, 5);
    checkAt(whereIs(fight, "rogue", 30), 15, 5);
    checkAt(whereIs(fight, "priest", 30), 0, 0);
    // Through a group, and with somebody who walks
    checkAt(target(with(R"("groups": {"pair": ["first", "rogue"]}, "moves": [{"who": "tank", "at": 0, "to": [0, 0]},
        {"who": "tank", "at": 21, "to": [30, 0]}, {"who": "pair", "at": 9, "to": {"unit": "tank", "plus": [0, 3]}}])")), 14, 3, 0.8);
    // Only planned for later, and not at all
    checkAt(target(with(R"("moves": [{"who": "first", "by": 40, "to": [2, 2]}])")), 2, 2);
    checkAt(target(with(R"("moves": [)" + everyone + "]")), 15, 10);
    // An empty list is nobody too
    checkAt(target(with(R"("assigned": {"first": []}, "moves": [{"who": "first", "by": 9, "to": [2, 2]}])")), 2, 2);
}

TEST_CASE("a cast can be at several people", "[fight-plan]") {
    const FightPlan plan = read(planWith(R"("jobs": [{"id": "a", "cast": "soak"}, {"id": "b", "cast": "soak"}],
        "assigned": {"a": ["priest", "rogue"]}, "moves": [{"who": "b", "by": 9, "to": [4, 4]}])",
        R"([{"id": "soak", "by": "boss", "spell": 100, "at": 20, "seconds": 3, "target": ["tank", "a", [7, 8], "b"], "shows": 2, "nth": 2}])"));
    const PlannedFight fight = playPlan(plan);
    REQUIRE(fight.data->spellCastEvents.size() == 5);
    const auto& casts = fight.data->spellCastEvents;
    CHECK(casts[0].target_guid == guidOf(plan, "tank"));
    CHECK(casts[1].target_guid == guidOf(plan, "priest"));
    CHECK(casts[2].target_guid == guidOf(plan, "rogue"));
    CHECK(casts[3].target_guid != casts[4].target_guid);
    for (const SpellCastEvent& cast : casts) {
        CHECK(cast.actor_guid == guidOf(plan, "boss"));
        CHECK(cast.start_timestamp_ms == 20000);
        CHECK(cast.end_timestamp_ms == 23000);
        CHECK(std::ranges::find(fight.data->actorEvents, cast.target_guid, &ActorEvent::source_guid) != fight.data->actorEvents.end());
    }
    CHECK(plan.casts[0].nth == 2);
}

TEST_CASE("the new parts of a plan say what is wrong with them too", "[fight-plan]") {
    const auto move = [](const std::string& more) { return errorOf(planWith(R"("moves": [{"who": "tank", "to": [0, 0], )" + more + "}]")); };
    CHECK(move(R"("at": 5, "by": 9)") == "moves[0]: has both at and by");
    CHECK(move(R"("by": 61)") == "moves[0].by: is outside the fight");
    CHECK(move(R"("by": 9, "until": 8)") == "moves[0].until: should be later than when it begins");
    CHECK(move(R"("at": 9, "spread": 61)") == "moves[0].spread: should be from 0 to 60");
    CHECK(move(R"("at": 9, "places": [[1, 2], [3]])") == "moves[0].places[1]: should be [yards east, yards north]");
    CHECK(move(R"("at": 9, "number": -1)") == "moves[0].number: should be a whole number");
    const auto stages = [](const std::string& list) { return errorOf(planWith(R"("stages": [)" + list + "]")); };
    CHECK(stages(R"({"at": 5}, {"at": 5})") == "stages[1].at: should be later than the stage before");
    CHECK(stages(R"({"name": "One"})") == "stages[0]: has no at");
    CHECK(stages(R"({"at": 0, "groups": {"a": ["nope"]}})") == "stages[0].groups.a: nobody is called 'nope'");
    CHECK(stages(R"({"at": 0, "groups": {"tank": ["rogue"]}})") == "stages[0].groups: 'tank' is taken");
    CHECK(stages(R"({"at": 0, "groups": {"a": ["b"], "b": ["rogue"]}}, {"at": 9, "groups": {"b": ["a"]}})").ends_with("is part of itself"));
    const auto jobs = [](const std::string& list) { return errorOf(planWith(R"("jobs": )" + list)); };
    CHECK(jobs(R"([{"id": "a", "cast": "nope"}])") == "jobs[0].cast: no cast is called 'nope'");
    CHECK(jobs(R"([{"id": "a"}])") == "jobs[0]: has no cast");
    CHECK(jobs(R"([{"id": "rogue", "cast": "soak"}])") == "jobs: 'rogue' is taken");
    CHECK(jobs(R"([{"id": "a", "cast": "soak", "whoever": "nope"}])") == "jobs[0].whoever: nobody is called 'nope'");
    CHECK(jobs(R"([{"id": "a", "cast": "soak"}], "assigned": {"b": "rogue"})") == "assigned: no job is called 'b'");
    CHECK(jobs(R"([{"id": "a", "cast": "soak"}], "assigned": {"a": "nope"})") == "assigned.a: nobody is called 'nope'");
    CHECK(jobs(R"([{"id": "a", "cast": "soak"}, {"id": "b", "cast": "soak"}], "assigned": {"a": "b"})") ==
          "assigned.a: 'b' is a job, not somebody");
    CHECK(jobs(R"([{"id": "a", "cast": "soak"}], "groups": {"g": ["a"]}, "assigned": {"a": "g"})").ends_with("is part of itself"));
    CHECK(jobs(R"([{"id": "a", "cast": "soak"}], "moves": [{"who": "a", "at": 1, "to": "a"}])") == "moves[0].to: 'a' is a job, not somebody");
    CHECK(move(R"("at": 9, "close": 201)") == "moves[0].close: should be from 0 to 200");
    const auto target = [](const std::string& at) { return errorOf(planWith("", R"([{"by": "boss", "spell": 1, "at": 1, "target": )" + at + "}]")); };
    CHECK(target("[]") == "casts[0].target: is empty");
    CHECK(target("[1]") == "casts[0].target: should be [yards east, yards north]");
    CHECK(target(R"(["tank", "melee"])") == "casts[0].target: 'melee' is a group, not somebody");
    CHECK(target(R"([[1, 2], [3, 4]])") == "");
}

TEST_CASE("everybody stands where a second program has them", "[fight-plan]") {
    int plans = 0;
    for (const auto& entry : std::filesystem::directory_iterator(PLANS_DIR)) {
        if (entry.path().extension() != ".awplan") continue;
        INFO(entry.path().filename().string());
        const Difference difference = differenceTo(std::filesystem::path(entry.path()).replace_extension(".csv"), read(textOf(entry.path())));
        INFO(difference.where);
        CHECK(difference.moments > 200);
        CHECK(difference.yards < 0.05);
        ++plans;
    }
    CHECK(plans >= 3);
}

TEST_CASE("today's plan plays as it did", "[fight-plan]") {
    const PlannedFight fight = playPlan(shippedPlan("today.awplan"));
    CHECK(fight.data->actorEvents.size() == 1114);
    CHECK(fight.data->spellCastEvents.size() == 9);
    CHECK(fight.data->auraEvents.size() == 8);
    CHECK(fight.data->resourceEvents.size() == 70);
}

namespace {

// Every part a plan can have, none of them as it would be without saying so
const char* const kEveryPart = R"({"format": 1, "name": "All \"of\" it\n\u00e4", "encounter": 3541, "encounterName": "Test Boss",
    "difficulty": 15, "seconds": 60.5, "map": 2711, "middle": [-5897, 1214.25],
    "players": [{"id": "tank", "name": "Aldric", "spec": 73}, {"id": "priest", "spec": 256}, {"id": "rogue", "spec": 259}],
    "enemies": [{"id": "boss", "name": "Test Boss", "npc": 266276, "boss": true, "at": [0.1, 20], "health": [[0, 100], [{"cast": "one"}, 50.5]]},
                {"id": "add", "npc": 7, "at": [3, 4], "from": {"cast": "one", "plus": -1}, "until": 50}],
    "groups": {"pair": ["tank", "ranged", "soak"], "alone": "priest"},
    "stages": [{"name": "One", "phase": 1, "at": 0}, {"name": "Two", "phase": 2.5, "at": {"cast": "one", "plus": 9}, "groups": {"pair": ["rogue", "tank"]}}],
    "casts": [{"id": "one", "by": "boss", "spell": 100, "name": "Soak", "at": 20, "seconds": 3.5, "target": ["soak", [1, 2], {"unit": "add", "plus": [0, 1]}],
               "shows": 2, "drawn": "caster", "radius": 10, "nth": 3, "ignored": true, "note": "Left \u00e4 first"}, {"by": "add", "spell": 4294967295, "at": {"cast": "one"}, "target": [5, -6.75]}],
    "jobs": [{"id": "soak", "name": "soak", "cast": "one", "whoever": ["melee", "healers"], "debuff": 101}, {"id": "next", "cast": "one", "whoever": "tanks"}],
    "assigned": {"soak": ["rogue"], "next": []},
    "marks": [{"on": ["pair", "add"], "spell": 100, "name": "Mark", "by": "add", "at": 21, "seconds": 4, "buff": true, "shows": true, "radius": 3}],
    "moves": [{"who": "everyone", "at": 0, "to": [0, 0], "shape": "spread", "size": 6},
              {"who": ["pair", "priest"], "by": {"cast": "one", "plus": 3.5}, "until": 40, "to": {"unit": "boss", "plus": [0, -5]}, "shape": "line",
               "size": 12.5, "turn": 150, "places": [[1, 2], [3, 4.125]], "speed": 9.1, "spread": 3, "number": 12, "close": 4, "note": "Slowly"},
              {"who": "soak", "at": 45, "to": "add", "spread": 1.5}],
    "between": {"melee": {"is": "behind", "yards": 6}, "ranged": {"is": "loose"}, "tanks": {"is": "front"}},
    "deaths": [{"who": "priest", "at": 30, "back": 33.3}, {"who": "rogue", "at": 58}],
    "markers": [{"marker": "star", "to": [4, 5.5]}, {"marker": "skull", "to": [-3, 0], "room": 2, "at": {"cast": "one"}, "until": 50}]})";

rapidjson::Document jsonOf(const std::string& text) {
    rapidjson::Document document;
    document.Parse<rapidjson::kParseFullPrecisionFlag>(text.c_str(), text.size());
    REQUIRE_FALSE(document.HasParseError());
    return document;
}

std::string textOf(const rapidjson::Value& json) {
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer, rapidjson::UTF8<>, rapidjson::UTF8<>, rapidjson::CrtAllocator, rapidjson::kWriteNanAndInfFlag> writer(buffer);
    json.Accept(writer);
    return buffer.GetString();
}

// The same every time and with every compiler, unlike the library's distributions
class Dice {
public:
    explicit Dice(uint32_t seed) : roll_(seed) {}
    size_t below(size_t n) { return roll_() % n; }
    bool once(size_t in) { return below(in) == 0; }
    double number(double least, double most) {
        const double value = least + (most - least) * roll_() / 4294967296.0;
        return once(3) ? std::round(value) : once(2) ? std::round(value * 10) / 10 : value;
    }
    template <typename List>
    auto& of(List& list) { return list[below(list.size())]; }

private:
    std::mt19937 roll_;
};

// What somebody at the planner may do next. Not all of it is allowed.
void edit(FightPlan& plan, Dice& dice, int round) {
    const auto spot = [&] { return Spot{dice.number(-40, 40), dice.number(-40, 40)}; };
    const auto moment = [&] {
        const Cast& cast = dice.of(plan.casts);
        return dice.once(3) && !cast.id.empty() ? Moment{cast.id, dice.number(-3, 9)} : Moment{{}, dice.number(0, plan.seconds)};
    };
    const auto unit = [&] { return dice.once(5) ? dice.of(plan.enemies).id : dice.of(plan.players).id; };
    const auto names = [&] {
        std::vector<std::string> all{"everyone", "tanks", "healers", "melee", "ranged", "nobody at all"};
        for (const auto& [group, people] : plan.groups) all.insert(all.end(), 3, group);
        for (const Job& job : plan.jobs) all.push_back(job.id);
        std::vector<std::string> some;
        for (size_t i = 0; i <= dice.below(3); ++i) some.push_back(dice.once(2) ? unit() : dice.of(all));
        return some;
    };
    const auto place = [&] { return dice.once(3) ? Place{unit(), dice.once(2) ? spot() : Spot{}} : Place{{}, spot()}; };
    const std::string fresh = "new " + std::to_string(round) + (dice.once(4) ? " \"\\\t\xC3\xA4" : "");
    Move& move = dice.of(plan.moves);
    Cast& cast = dice.of(plan.casts);
    switch (dice.below(22)) {
        case 0: move.to = place(); break;
        case 1: move.at = moment(); move.thereBy = dice.once(2); break;
        case 2: move.until = dice.once(3) ? std::nullopt : std::optional(moment()); move.back = dice.once(2); break;
        case 3: move.spread = dice.once(3) ? 0 : dice.number(0, 6); break;
        case 4: move.number = 1000 + static_cast<uint32_t>(round); break;     // each its own
        case 5: move.places.assign(dice.below(5), spot()); break;
        case 6: move.shape = static_cast<Shape>(dice.below(4)); move.size = dice.once(2) ? usualSize(move.shape) : dice.number(0, 30); break;
        case 7: move.turn = dice.number(-360, 360); move.speed = dice.number(3, 12); move.close = dice.number(0, 9); break;
        case 8: move.who = names(); break;
        case 9:
        case 10: plan.moves.insert(plan.moves.begin() + dice.below(plan.moves.size() + 1),
                                   Move{.who = names(), .at = moment(), .thereBy = dice.once(2), .to = place(), .size = 2.5}); break;
        case 11: if (plan.moves.size() > 3) plan.moves.erase(plan.moves.begin() + dice.below(plan.moves.size())); break;
        case 12: cast.at = moment(); cast.seconds = dice.number(0, 6); break;
        case 13: cast.targets.assign(1 + dice.below(3), place()); cast.fromCaster = dice.once(2); break;
        case 14: cast.nth = static_cast<uint32_t>(dice.below(9)); cast.radius = dice.number(0, 12); cast.shows = dice.number(0, 5); break;
        case 15:
            plan.casts.push_back({.id = fresh, .by = dice.of(plan.enemies).id, .spell = 7, .name = "New", .at = moment(), .width = dice.number(0, 9) / 10.0, .turns = {static_cast<double>(dice.number(0, 180))}});
            plan.jobs.push_back({.id = fresh + " job", .cast = fresh, .debuff = static_cast<uint32_t>(dice.below(2))});
            plan.casts.back().targets.push_back({fresh + " job", {}});
            break;
        case 16: if (!plan.jobs.empty()) plan.assigned[dice.of(plan.jobs).id] = dice.once(3) ? std::vector<std::string>() : names(); break;
        case 17: plan.groups[dice.once(2) ? fresh : "first pair"] = names(); break;
        case 18: plan.stages.push_back({.name = fresh, .phase = dice.number(0, 4), .at = moment(), .groups = {{"first pair", names()}}, .room = static_cast<uint16_t>(dice.number(1, 5))}); break;
        case 19: dice.of(plan.players).name = fresh; plan.name = fresh; break;
        case 20: plan.marks.push_back({.on = names(), .spell = 9, .at = moment(), .seconds = dice.number(1, 9), .buff = dice.once(2)}); break;
        case 21: plan.deaths.assign(1, {dice.of(plan.players).id, moment(), moment()}); dice.of(plan.enemies).at = spot(); break;
    }
}

}  // namespace

TEST_CASE("today's plan is written back as it was", "[fight-plan]") {
    for (const char* name : {"today.awplan", "jobs.awplan", "stages.awplan"}) {
        INFO(name);
        const std::string file = textOf(std::filesystem::path(PLANS_DIR) / name);
        const std::string text = writePlan(read(file));
        CHECK(jsonOf(text) == jsonOf(file));
        CHECK(writePlan(read(text)) == text);
        CHECK(read(text) == read(file));
    }
}

TEST_CASE("every part of a plan is written", "[fight-plan]") {
    const FightPlan plan = read(kEveryPart);
    const std::string text = writePlan(plan);
    CHECK(read(text) == plan);
    CHECK(writePlan(read(text)) == text);
    // Lists of one are written without the list, otherwise it is the same file
    std::string same = kEveryPart;
    same.replace(same.find(R"(["rogue"])"), 9, R"("rogue")");
    CHECK(jsonOf(text) == jsonOf(same));
    CHECK(text.find(R"(    {"who": "soak", "at": 45, "to": "add", "spread": 1.5})") != std::string::npos);

    // Nothing in it but what it needs
    const FightPlan empty = read(R"({"format": 1, "encounter": 1, "encounterName": "A", "seconds": 9})");
    CHECK(writePlan(empty) == "{\n  \"format\": 1,\n  \"encounter\": 1,\n  \"encounterName\": \"A\",\n  \"difficulty\": 16,\n  \"seconds\": 9\n}\n");
}

TEST_CASE("a plan is still the same after hundreds of edits, written and read", "[fight-plan]") {
    constexpr int rounds = 300;
    for (const uint32_t seed : {1u, 2u, 3u}) {
        Dice dice(seed);
        FightPlan plan = shippedPlan(seed == 1 ? "today.awplan" : seed == 2 ? "jobs.awplan" : "stages.awplan");
        int kept = 0;
        for (int round = 0; round < rounds; ++round) {
            FightPlan next = plan;
            edit(next, dice, round);
            // Whatever makes a key frame gives it a number of its own
            std::set<uint32_t> taken;
            for (Move& move : next.moves) {
                if (!taken.insert(move.number).second) move.number = 5000 + static_cast<uint32_t>(round);
            }
            const std::string text = writePlan(next);
            const auto again = readPlan(text);
            if (!again) continue;                // it wasn't allowed
            INFO("seed " << seed << ", edit " << round);
            REQUIRE(*again == next);
            REQUIRE(writePlan(*again) == text);
            if (++kept % 100 == 0) REQUIRE(everythingIn(playPlan(*again)) == everythingIn(playPlan(next)));
            plan = std::move(next);
        }
        CHECK(kept > rounds / 2);
    }
}

namespace {

// Reads a file that may be anything, and plays it if it is a plan. How it ends is all that is asked: with a plain
// message or a fight.
bool survives(const std::string& text) {
    const auto plan = readPlan(text);
    if (plan) return playPlan(*plan).data != nullptr;
    return plan.error().find(": ") != std::string::npos && plan.error().size() < 400;
}

void allOf(rapidjson::Value& json, std::vector<rapidjson::Value*>& values) {
    values.push_back(&json);
    if (json.IsArray()) {
        for (rapidjson::SizeType i = 0; i < json.Size(); ++i) allOf(json[i], values);
    } else if (json.IsObject()) {
        for (auto entry = json.MemberBegin(); entry != json.MemberEnd(); ++entry) allOf(entry->value, values);
    }
}

}  // namespace

TEST_CASE("a broken file gives a plain message", "[fight-plan]") {
    const std::string whole = kEveryPart;
    SECTION("cut off anywhere") {
        for (size_t length = 0; length < whole.size(); length += 7) {
            const auto plan = readPlan(whole.substr(0, length));
            REQUIRE_FALSE(plan);
            REQUIRE(plan.error().starts_with("line "));
        }
    }
    SECTION("something else in any place") {
        rapidjson::Document document = jsonOf(whole);
        std::vector<rapidjson::Value*> values;
        allOf(document, values);
        CHECK(values.size() > 150);
        for (const char* other : {"null", "true", "-1", "0.5", "1e300", "4294967296", "\"\"", "\"tank\"", "\"pair\"", "[]", "{}", "[[]]", "[1, 2]",
                                  "[\"soak\", \"soak\"]", "{\"cast\": \"one\"}", "{\"unit\": \"soak\"}"}) {
            for (rapidjson::Value* value : values) {
                rapidjson::Document replacement(&document.GetAllocator());
                replacement.Parse(other);
                value->Swap(replacement);
                const std::string text = textOf(document);
                value->Swap(replacement);
                INFO(text);
                REQUIRE(survives(text));
            }
        }
    }
    SECTION("bytes changed at random") {
        Dice dice(20261226);
        for (int round = 0; round < 3000; ++round) {
            std::string text = whole;
            for (size_t i = 0; i <= dice.below(4); ++i) {
                const size_t at = dice.below(text.size());
                switch (dice.below(4)) {
                    case 0: text[at] = static_cast<char>(dice.below(256)); break;
                    case 1: text.erase(at, 1 + dice.below(20)); break;
                    case 2: text.insert(at, text.substr(dice.below(text.size()), dice.below(40))); break;
                    case 3: text[at] = "0123456789-.,:[]{}\""[dice.below(19)]; break;
                }
            }
            INFO(text);
            REQUIRE(survives(text));
        }
    }
    SECTION("not text at all") {
        CHECK(survives(""));
        CHECK(survives(std::string(5000, '\0')));
        CHECK(survives(std::string("\xFF\xFE{\0}\0", 6)));
        CHECK(survives("PK\x03\x04 not a plan"));
        CHECK(survives(std::string(1'000'000, '[')));
        const std::string deep = std::string(1'000'000, '[') + std::string(1'000'000, ']');
        CHECK(errorOf(planWith("\"name\": " + deep)) == "the plan.name: should be text");
        CHECK(readPlan("\xEF\xBB\xBF" + whole));     // as some editors save it
    }
}

TEST_CASE("a file made to be slow is turned away", "[fight-plan]") {
    const auto listOf = [](int n, const auto& one) {
        std::string list;
        for (int i = 0; i < n; ++i) list += (i ? ", " : "") + one(std::to_string(i), std::to_string(i + 1));
        return list;
    };
    const auto casts = [&](const std::string& first, int n, const auto& one) { return planWith("", "[" + first + listOf(n, one) + "]"); };

    // Groups that double each other: 2 to the power of 15 people, but each is there once
    const std::string doubled = listOf(15, [](const std::string& i, const std::string& next) {
        return "\"g" + next + "\": [\"g" + i + "\", \"g" + i + "\", \"rogue\"]";
    });
    CHECK(membersOf(read(planWith(R"("groups": {"g0": ["tank"], )" + doubled + "}")), {"g15"}) == std::vector<std::string>{"tank", "rogue"});
    const std::string deep = listOf(3000, [](const std::string& i, const std::string& next) { return "\"g" + next + "\": [\"g" + i + "\"]"; });
    const std::string tooDeep = errorOf(planWith(R"("groups": {"g0": ["tank"], )" + deep + "}"));
    CHECK(tooDeep.ends_with("has too many groups inside one another"));
    // Whichever of its groups is looked at first
    const auto chain = [&](int groups, bool backwards) {
        const auto called = [&](int i) { return "\"g" + std::to_string(backwards ? groups - i : i) + "\": "; };
        const auto inside = [&](int i) { return "[\"g" + std::to_string(backwards ? groups - i : i) + "\"]"; };
        std::string list = called(0) + "[\"tank\"]";
        for (int i = 1; i < groups; ++i) list += ", " + called(i) + inside(i - 1);
        return planWith("\"groups\": {" + list + "}");
    };
    for (const bool backwards : {false, true}) {
        CHECK(readPlan(chain(20, backwards)).has_value());
        for (const int groups : {21, 22, 25, 30, 40}) {
            INFO(groups << " groups" << (backwards ? ", backwards" : ""));
            CHECK_FALSE(readPlan(chain(groups, backwards)).has_value());
        }
    }

    const auto plain = [](const auto&, const auto&) { return std::string(R"({"by": "boss", "spell": 1, "at": 1})"); };
    CHECK(errorOf(casts("", 5001, plain)) == "casts: is too long");
    const auto tied = [](const std::string& i, const std::string& next) {
        return R"({"id": "c)" + next + R"(", "by": "boss", "spell": 1, "at": {"cast": "c)" + i + "\"}}";
    };
    const std::string first = R"({"id": "c0", "by": "boss", "spell": 1, "at": 1}, )";
    CHECK(errorOf(casts(first, 4900, tied)) == "the plan: has too much in it");
    CHECK(errorOf(casts(first, 300, tied)) == "");
    const auto endless = [](const auto&, const auto&) {
        return std::string(R"({"by": "boss", "spell": 1, "at": 1, "shows": 3600, "target": [1, 1]})");
    };
    CHECK(errorOf(casts("", 4900, endless)) == "the plan: is too long for so many people and casts");
    const auto crawl = [](const std::string& i, const auto&) {
        return R"({"who": "everyone", "spread": 60, "by": )" + std::to_string(std::stoi(i) % 60) + R"(, "to": [2000, 2000], "speed": 0.1})";
    };
    const std::string crowd = R"({"format": 1, "encounter": 1, "encounterName": "A", "seconds": 3600, "players": [)";
    const auto player = [](const std::string& i, const auto&) { return "{\"id\": \"p" + i + "\", \"spec\": 73}"; };
    CHECK(errorOf(crowd + listOf(301, player) + "]}") == "the plan: has more than 300 players and enemies");
    CHECK(errorOf(crowd + listOf(300, player) + "]}") == "the plan: is too long for so many people and casts");
    const std::string crawling = "], \"moves\": [" + listOf(5000, crawl) + "]}";
    CHECK(errorOf(crowd + listOf(40, player) + crawling) == "the plan: has too many key frames and casts for so long a fight");
}
