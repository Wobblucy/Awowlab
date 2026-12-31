// What the planner's page shows of a plan besides the map: its rows, who does what, and one player's part.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include "Core/LocalizationManager.h"
#include "Core/Plan/PlanDuties.h"
#include "Core/Plan/PlanReminders.h"
#include "Core/Plan/PlanSheet.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

using namespace fight_plan;
using Catch::Matchers::WithinAbs;

namespace {

struct Sheet {
    FightPlan plan;
    PlannedFight fight;
    std::unique_ptr<PlanSheet> sheet;

    explicit Sheet(const std::string& json) {
        auto read = readPlan(json);
        INFO((read ? std::string() : read.error()));
        REQUIRE(read);
        plan = std::move(*read);
        fight = playPlan(plan);
        sheet = std::make_unique<PlanSheet>(plan, fight);
    }
    const PlanSheet* operator->() const { return sheet.get(); }

    std::vector<std::string> rowNames() const {
        std::vector<std::string> names;
        for (const SheetRow& row : sheet->rows()) names.push_back((row.under ? "- " : "") + row.name);
        return names;
    }
    std::vector<std::string> namesOf(const std::vector<size_t>& players) const {
        std::vector<std::string> names;
        for (const size_t p : players) names.push_back(plan.players[p].name);
        return names;
    }
};

// Six players, a boss and an add. A pair of soaks twice, a beam at whoever, and a cast that needs nobody.
std::string raid(const std::string& moves, const std::string& assigned = R"("a1": "rogue", "a2": "mage", "b1": "mage", "beam": "priest")") {
    return R"({"format": 1, "encounter": 3541, "encounterName": "Test Boss", "seconds": 90, "map": 2711, "middle": [-5897, 1214], "between": {},
        "players": [{"id": "tank", "name": "Aldric", "spec": 73}, {"id": "priest", "name": "Ione", "spec": 256},
                    {"id": "rogue", "name": "Quill", "spec": 259}, {"id": "mage", "name": "Wren", "spec": 62},
                    {"id": "evoker", "name": "Sable", "spec": 1467}, {"id": "monk", "name": "Tam", "spec": 269}],
        "enemies": [{"id": "boss", "name": "Test Boss", "npc": 266276, "boss": true, "at": [0, 20]},
                    {"id": "add", "name": "Shade", "npc": 266277, "at": [20, 0]}],
        "groups": {"pair": ["a1", "a2"], "back row": ["evoker"]},
        "casts": [
            {"id": "one", "by": "boss", "spell": 100, "name": "Soak", "at": 20, "seconds": 3, "target": ["a1", "a2"], "shows": 2},
            {"by": "boss", "spell": 300, "name": "Roar", "at": 30, "seconds": 2},
            {"id": "shot", "by": "add", "spell": 200, "name": "Beam", "at": 40, "seconds": 4, "target": "beam", "shows": 1},
            {"id": "two", "by": "boss", "spell": 100, "at": 60, "seconds": 3, "target": "b1", "shows": 2}],
        "jobs": [{"id": "a1", "cast": "one"}, {"id": "a2", "cast": "one"}, {"id": "b1", "cast": "two"}, {"id": "b2", "cast": "two"},
                 {"id": "beam", "name": "beam", "cast": "shot", "whoever": ["ranged", "healers"]}],
        "assigned": {)" + assigned + R"(},
        "moves": [)" + moves + "]}";
}

const char* const kMoves = R"(
    {"who": "monk", "at": 50, "to": [3, 3]},
    {"who": "back row", "at": 0, "to": [0, -20]},
    {"who": "everyone", "at": 0, "to": [0, 0], "size": 0},
    {"who": "a1", "by": {"cast": "one", "plus": 2}, "until": {"cast": "one", "plus": 5}, "to": [-14, 0]},
    {"who": "a2", "by": {"cast": "one", "plus": 2}, "until": {"cast": "one", "plus": 5}, "to": [14, 0]},
    {"who": "b1", "by": {"cast": "two", "plus": 2}, "until": {"cast": "two", "plus": 5}, "to": [-14, 0]},
    {"who": "add", "at": 35, "to": [20, 10]},
    {"who": "ranged", "at": 10, "to": [0, -7]},
    {"who": "rogue", "at": 12, "to": [7, 0]},
    {"who": "melee", "at": 10, "to": [0, 7], "size": 0},
    {"who": ["tank", "priest"], "at": 5, "to": [0, 14]},
    {"who": "beam", "by": {"cast": "shot", "plus": 3}, "until": 46, "to": [0, -35]})";

}  // namespace

TEST_CASE("the rows go from the enemies over the roles to the jobs", "[fight-plan][plan-sheet]") {
    const Sheet s(raid(kMoves));
    CHECK(s.rowNames() == std::vector<std::string>{"Shade", L("progress.everyone"), L("common.melee"), "- Quill", "- Tam",
                                                   L("common.ranged"), "Back row", "Soak, 1", "Soak, 2", "Aldric, Ione", "Beam, beam"});
    // The first soak of both casts is one row
    const SheetRow& first = s->rows()[7];
    REQUIRE(first.frames.size() == 2);
    CHECK(first.frames[0].at == 22);
    CHECK(first.frames[1].at == 62);
    CHECK(s.namesOf(first.frames[0].people) == std::vector<std::string>{"Quill"});
    CHECK(s.namesOf(first.frames[1].people) == std::vector<std::string>{"Wren"});
}

TEST_CASE("a key frame knows when its people leave and arrive", "[fight-plan][plan-sheet]") {
    const Sheet s(raid(kMoves));
    // 7 yards at 7 yards a second
    const SheetFrame& melee = s->rows()[2].frames.front();
    CHECK(melee.walk.leaves == 10);
    CHECK_THAT(melee.walk.there, WithinAbs(11, 0.11));
    CHECK_FALSE(melee.walk.late);
    // There by 22, so off before that
    const SheetFrame& soak = s->rows()[7].frames.front();
    CHECK(soak.walk.leaves < 20);
    CHECK_THAT(soak.walk.there, WithinAbs(22, 0.11));
    CHECK(soak.until == 25);
    // What is there from the start is no place to stop at
    CHECK(std::ranges::none_of(s->stops(), [](double t) { return t < 0.1; }));
    CHECK(s->stops().size() == 10);
    CHECK(std::ranges::is_sorted(s->stops()));
}

TEST_CASE("somebody who can't make it in time makes the key frame late", "[fight-plan][plan-sheet]") {
    const Sheet s(raid(R"({"who": "everyone", "at": 0, "to": [0, 0]}, {"who": "mage", "at": 20, "to": [0, 30]},
                          {"who": "mage", "by": 26, "to": [0, -30]})"));
    const std::vector<SheetFrame>& frames = s->rows()[1].frames;
    REQUIRE(frames.size() == 2);
    CHECK_FALSE(frames[0].walk.late);
    CHECK(frames[1].walk.late);
    CHECK(frames[1].walk.there > 26.5);
}

TEST_CASE("who does what goes by the spell, with a turn for each time it is cast", "[fight-plan][plan-sheet]") {
    const Sheet s(raid(kMoves));
    REQUIRE(s->abilities().size() == 2);
    const SheetAbility& soak = s->abilities()[0];
    CHECK(soak.name == "Soak");
    REQUIRE(soak.turns.size() == 2);
    CHECK(soak.turns[1].begins == 60);
    CHECK(soak.turns[1].lands == 63);
    // Two alike are told apart by a number, one with a name isn't
    REQUIRE(soak.turns[0].jobs.size() == 2);
    CHECK(s->jobs()[soak.turns[0].jobs[0]].number == 1);
    CHECK(s->jobs()[soak.turns[0].jobs[1]].number == 2);
    CHECK(s->jobs()[s->abilities()[1].turns[0].jobs[0]].number == 0);
    CHECK(s->jobs()[soak.turns[1].jobs[1]].people.empty());

    // The second cast has no name of its own in the file
    CHECK(s->casts().back().name == "Soak");
    CHECK(s.namesOf(s->casts().front().people) == std::vector<std::string>{"Quill", "Wren"});
    CHECK(s->casts().front().ends == 25);
}

TEST_CASE("a job is on around its cast and its key frame", "[fight-plan][plan-sheet]") {
    const Sheet s(raid(kMoves));
    CHECK_FALSE(s->jobOn(0, 15));
    CHECK(s->jobOn(0, 20.5));
    CHECK(s->jobOn(0, 24));
    CHECK_FALSE(s->jobOn(0, 30));
    CHECK(s->placeOf(0, 21).spot == Spot{-14, 0});
    // Nobody said where the second one of the later pair goes: beside the boss
    CHECK(s->placeOf(3, 61).unit == "boss");
    // Away from the group: only those whose key frame has an end
    CHECK(s.namesOf(s->busy(23)) == std::vector<std::string>{"Quill", "Wren"});
    CHECK(s->busy(30).empty());
}

TEST_CASE("one player's part is what they do, by time", "[fight-plan][plan-sheet]") {
    const Sheet s(raid(kMoves));
    const auto whats = [&](size_t player) {
        std::vector<std::string> all;
        for (const Part& part : s->partsOf(player)) all.push_back(part.what);
        return all;
    };
    // The tank goes with everyone from the start, which is no news
    CHECK(whats(0) == std::vector<std::string>{"Aldric, Ione"});
    CHECK(whats(2) == std::vector<std::string>{L("common.melee"), "Quill", "Soak, 1"});
    CHECK(whats(3) == std::vector<std::string>{L("common.ranged"), "Soak, 2", "Soak, 1"});
    const Part soak = s->partsOf(2).back();
    CHECK_THAT(soak.at, WithinAbs(22, 0.11));
    CHECK(soak.from < soak.at);
    CHECK(soak.until == 25);

    // A job without a key frame still is something to do
    const Sheet none(raid(R"({"who": "everyone", "at": 0, "to": [0, 0]})"));
    const std::vector<Part> parts = none->partsOf(3);
    REQUIRE(parts.size() == 2);
    CHECK(parts[0].what == "Soak 1, 2");
    CHECK(parts[0].at == 23);
}

TEST_CASE("a reminder note tells everybody their own part", "[fight-plan]") {
    const Sheet sheet(R"({"format":1,"name":"First; try","encounter":3540,"encounterName":"Azhemoth","difficulty":16,"seconds":60,"map":1,"middle":[0,0],
        "players":[{"id":"a","name":"Ana-Realm","spec":73},{"id":"b","name":"Bo","spec":257},{"id":"c","name":"Mage","spec":64},{"id":"d","name":"Dee","spec":254}],
        "enemies":[{"id":"boss","name":"Azhemoth","boss":true,"at":[0,0]}],
        "casts":[{"id":"one","by":"boss","spell":100,"name":"Slam","at":10,"seconds":2,"note":"Stack; now"},{"id":"two","by":"boss","spell":200,"name":"Spikes","at":20,"seconds":2}],
        "jobs":[{"id":"s1","does":"soak","cast":"one"},{"id":"s2","does":"soak","cast":"one"},{"id":"d1","does":"debuff","cast":"two","whoever":["everyone"]}],
        "assigned":{"s1":["b"],"s2":["c"]},
        "moves":[{"who":["a","b","c","d"],"by":0,"to":[0,-10]},{"who":["s1"],"by":{"cast":"one"},"to":[10,0]},{"who":["s2"],"by":{"cast":"one"},"to":[-10,0]}],
        "markers":[{"marker":"star","to":[10,0]}]})");
    const Reminders note = remindersFor(sheet.plan, *sheet.sheet);
    INFO(note.text);
    CHECK(note.text.starts_with("EncounterID:3540;Difficulty:Mythic;Name:First, try\n"));
    CHECK(note.text.contains(";ph:1;tag:everyone;text:Stack, now;"));
    CHECK(note.text.contains(";tag:Bo;text:" + sheet.sheet->kindTitle(0) + " 1 {rt1};"));
    CHECK(note.nameless == 1);                              // the mage has a soak and no name
    CHECK_FALSE(note.text.contains("tag:Mage"));
    CHECK_FALSE(note.text.contains("bossSpell:200"));       // nobody knows whom it picks
    CHECK(note.lines == std::ranges::count(note.text, '\n') - 1);
    CHECK(note.lines == 2);
}

// Prints the note of a plan: AWL_PLAN_FILE=plan.awplan
TEST_CASE("the reminder note of any plan", "[.reminders]") {
    const char* path = std::getenv("AWL_PLAN_FILE");
    if (!path) SKIP("AWL_PLAN_FILE isn't set");
    std::ifstream file(path, std::ios::binary);
    const auto plan = readPlan(std::string(std::istreambuf_iterator<char>(file), {}));
    REQUIRE(plan);
    const PlannedFight fight = playPlan(*plan);
    const Reminders note = remindersFor(*plan, PlanSheet(*plan, fight));
    WARN(note.lines << " lines, " << note.nameless << " without a name\n" << note.text);
}

TEST_CASE("a long plan is cut into short films", "[fight-plan]") {
    for (const auto& entry : std::filesystem::directory_iterator(std::filesystem::path(HASTE_BUFFS_DIR) / "boss_timelines")) {
        std::ifstream file(entry.path(), std::ios::binary);
        const FightPlan plan = readPlan(std::string(std::istreambuf_iterator<char>(file), {})).value();
        const PlannedFight fight = playPlan(plan);
        const PlanSheet sheet(plan, fight);
        const auto clips = clipsOf(plan, sheet, 75);
        double from = 0;
        for (const auto& [begins, ends] : clips) {
            CHECK(begins == from);           // nothing is left out or shown twice
            CHECK(ends > begins);
            CHECK(ends - begins <= 75.01);
            from = ends;
        }
        CHECK(from == plan.seconds);
        CHECK(clips.size() <= plan.seconds / 75 + 2 * plan.stages.size() + 1);
        for (const FightStage& stage : plan.stages) {
            const double at = secondsOf(plan, stage.at);
            CHECK((at < 1 || at > plan.seconds - 1 || std::ranges::any_of(clips, [&](const auto& clip) { return std::abs(clip.first - at) < 1.01; })));
        }
    }
}

TEST_CASE("a player reads only what is theirs", "[fight-plan][plan-sheet]") {
    const Sheet s(R"({"format": 1, "encounter": 1, "encounterName": "Test", "seconds": 90,
        "enemies": [{"id": "boss", "name": "Bossy", "npc": 7, "boss": true, "at": [0, 0]}],
        "casts": [{"id": "a", "by": "boss", "spell": 5, "name": "Pools", "at": 20, "seconds": 4, "note": "Behind the boss"},
                  {"id": "b", "by": "boss", "spell": 6, "name": "Slam", "at": 50, "seconds": 4}, {"id": "c", "by": "boss", "spell": 7, "name": "Shout", "at": 70}],
        "jobs": [{"id": "d1", "does": "debuff", "cast": "a", "whoever": ["ranged"]}, {"id": "d2", "does": "debuff", "cast": "a", "whoever": ["ranged"]},
                 {"id": "s1", "does": "soak", "cast": "b"}, {"id": "s2", "does": "soak", "cast": "b"}, {"id": "hold", "does": "boss", "cast": "b"}],
        "assigned": {"d1": ["mage"], "s2": ["mage"], "s1": ["rogue"], "hold": ["boss"]},
        "players": [{"id": "mage", "name": "Quill", "spec": 62}, {"id": "tank", "name": "Aldric", "spec": 73}, {"id": "rogue", "name": "Wren", "spec": 259}],
        "markers": [{"marker": "moon", "to": [20, 1]}],
        "moves": [{"who": "everyone", "at": 0, "to": [0, -9]}, {"who": "d1", "at": {"cast": "a", "plus": 4}, "to": [5, 20]}, {"who": "d2", "at": {"cast": "a", "plus": 4}, "to": [9, 20]},
                  {"who": "s2", "by": {"cast": "b", "plus": 4}, "to": [20, 0]}, {"who": "s1", "by": {"cast": "b", "plus": 4}, "to": [-20, 0]}, {"who": "hold", "by": {"cast": "b"}, "to": [0, 5]}]})");
    const FightPlan& plan = s.plan;
    const PlanSheet& sheet = *s.sheet;
    const auto says = [&](size_t player) {
        std::vector<std::string> all;
        for (const Duty& duty : dutiesOf(plan, sheet, player)) {
            std::string one;
            for (const std::string& words : wordsFor(plan, sheet, duty, player)) one += (one.empty() ? "" : "; ") + words;
            all.push_back(one);
        }
        return all;
    };
    const std::string beside = ", " + LF("planner.duty_beside_fmt", L("ctx.marker.moon"));
    // The game may pick the mage, who then takes either spot. Nobody has anything to do for the last cast.
    const Spot there = sheet.whereIs("mage", dutiesOf(plan, sheet, 0).back().at);
    CAPTURE(there.east, there.north, dutiesOf(plan, sheet, 0).back().at, sheet.roomAt(54));
    const std::vector<std::string> mage = says(0);
    REQUIRE(mage.size() == 3);
    CHECK(mage[0] == LF("planner.duty_start_fmt", sheet.titleOf({"everyone"}).c_str()));
    CHECK(mage[1] == LF("planner.duty_maybe_fmt", 2));
    CHECK(mage[2] == L("planner.kind_soak") + std::string(" 2") + beside);
    // The tank isn't picked, but reads the note, and is the one who holds the boss
    const std::vector<std::string> tank = says(1);
    REQUIRE(tank.size() == 3);
    CHECK(tank[1].empty());
    CHECK(tank[2] == L("planner.duty_boss"));
    const std::vector<Duty> rogue = dutiesOf(plan, sheet, 2);
    REQUIRE(rogue.size() == 3);
    CHECK_THAT(rogue[2].at, WithinAbs(54, 0.11));
    CHECK(rogue[2].leaves < 53);
}

TEST_CASE("two jobs far apart at the same time can't be one player's", "[fight-plan][plan-sheet]") {
    const Sheet fine(raid(kMoves));
    CHECK(std::ranges::none_of(fine->jobs(), &SheetJob::twoPlaces));
    const Sheet clash(raid(kMoves, R"("a1": "rogue", "a2": "rogue", "b1": "mage")"));
    CHECK(clash->jobs()[0].twoPlaces);
    CHECK(clash->jobs()[1].twoPlaces);
    CHECK_FALSE(clash->jobs()[2].twoPlaces);
    // 28 yards take 4 seconds from when the first is over
    const auto later = [](const char* by, const char* until) {
        std::string moves = kMoves;
        const std::string was = R"("a2", "by": {"cast": "one", "plus": 2}, "until": {"cast": "one", "plus": 5})";
        moves.replace(moves.find(was), was.size(), std::string(R"("a2", "by": {"cast": "one", "plus": )") + by + R"(}, "until": {"cast": "one", "plus": )" + until + "}");
        const Sheet s(raid(moves.c_str(), R"("a1": "rogue", "a2": "rogue", "b1": "mage")"));
        return s->jobs()[0].twoPlaces;
    };
    CHECK(later("6", "9"));
    CHECK_FALSE(later("9", "12"));
}

TEST_CASE("everybody is where the replay has them", "[fight-plan][plan-sheet]") {
    const Sheet s(raid(kMoves));
    const auto check = [&](const char* id, double seconds, double east, double north) {
        INFO(id << " at " << seconds);
        const Spot at = s->whereIs(id, seconds);
        CHECK_THAT(at.east, WithinAbs(east, 0.15));
        CHECK_THAT(at.north, WithinAbs(north, 0.15));
    };
    check("monk", 5, 0, 0);
    check("monk", 15, 0, 7);
    check("monk", 55, 3, 3);
    check("rogue", 23, -14, 0);
    check("boss", 23, 0, 20);
    const Spot beside = s->where({"boss", {5, -3}}, 23);
    CHECK_THAT(beside.east, WithinAbs(5, 0.15));
    CHECK_THAT(beside.north, WithinAbs(17, 0.15));
}

TEST_CASE("who is there, and how far the fight goes", "[fight-plan][plan-sheet]") {
    std::string json = raid(kMoves);
    json.back() = ',';
    json += R"("deaths": [{"who": "monk", "at": 60, "back": 70}, {"who": "rogue", "at": 80}],
               "stages": [{"name": "One", "at": 0}, {"name": "Two", "at": 50, "groups": {"back row": ["evoker", "mage"]}}]})";
    const Sheet s(json);
    CHECK(s->isThere("monk", 59));
    CHECK_FALSE(s->isThere("monk", 65));
    CHECK(s->isThere("monk", 70));
    CHECK_FALSE(s->isThere("rogue", 89));
    CHECK(s->isThere("boss", 0));

    const auto [low, high] = s->ground(0);
    CHECK_THAT(low.north, WithinAbs(-35, 0.15));
    CHECK_THAT(high.north, WithinAbs(20, 0.15));
    CHECK_THAT(high.east, WithinAbs(20, 0.15));

    CHECK(s->stageAt(49) == 0);
    CHECK(s->stageAt(50) == 1);
    REQUIRE(s->groups().size() == 3);
    CHECK(s->groups()[0].name == "Back row");
    CHECK(s->groups()[0].people.size() == 1);
    CHECK(s->groups()[1].from == 50);
    CHECK(s->groups()[1].people.size() == 2);
    CHECK(s->groups()[2].name == "Pair");
}

TEST_CASE("casts that overlap are drawn below each other", "[fight-plan][plan-sheet]") {
    CHECK(stacked({{0.f, 10.f}, {5.f, 20.f}, {15.f, 30.f}, {40.f, 50.f}}, 4, 4) == std::vector<int>{0, 1, 0, 0});
    // Closer than the gap counts as over it
    CHECK(stacked({{0.f, 10.f}, {12.f, 20.f}}, 4, 4) == std::vector<int>{0, 1});
    // No more rows than there is room for: the one that is free soonest
    CHECK(stacked({{0.f, 30.f}, {1.f, 20.f}, {2.f, 40.f}}, 4, 2) == std::vector<int>{0, 1, 1});
}

TEST_CASE("hopping between key frames goes round", "[fight-plan][plan-sheet]") {
    const std::vector<double> stops{5, 12.5, 30};
    CHECK(hopTo(stops, 0, 1) == 5);
    CHECK(hopTo(stops, 5, 1) == 12.5);
    CHECK(hopTo(stops, 30, 1) == 5);
    CHECK(hopTo(stops, 12.5, -1) == 5);
    CHECK(hopTo(stops, 13, -1) == 12.5);
    CHECK(hopTo(stops, 2, -1) == 30);
    CHECK_FALSE(hopTo({}, 2, 1));
}

TEST_CASE("roles go by what the spec does", "[fight-plan][plan-sheet]") {
    CHECK(roleOf(73) == Role::Tank);
    CHECK(roleOf(256) == Role::Healer);
    CHECK(roleOf(259) == Role::Melee);
    CHECK(roleOf(62) == Role::Ranged);
    CHECK(roleOf(1467) == Role::Ranged);
    CHECK(groupTitle("second pair") == "Second pair");
}
