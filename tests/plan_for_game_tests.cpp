// The text a plan becomes for the addon in the game. tests/addon/test_addon.py reads the same fixtures with the addon's own
// code, so what is written here and what is read there can't drift apart. AWL_WRITE_FIXTURES=1 writes them again.
#include <catch2/catch_test_macros.hpp>
#include "Core/Plan/PlanFile.h"
#include "Core/Plan/PlanForGame.h"
#include "Core/Plan/PlanSheet.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <string>

using namespace fight_plan;

namespace {

struct Loaded {
    FightPlan plan;
    PlannedFight fight;
    std::unique_ptr<PlanSheet> sheet;

    explicit Loaded(const std::string& json) {
        auto read = readPlan(json);
        INFO((read ? std::string() : read.error()));
        REQUIRE(read);
        plan = std::move(*read);
        fight = playPlan(plan);
        sheet = std::make_unique<PlanSheet>(plan, fight);
    }
};

// The boss is known and its size too, of the add only how it looks
std::optional<GameLook> looks(uint32_t npc, uint32_t) {
    if (npc == 1) return GameLook{146141, 15.2};
    return npc == 2 ? std::optional(GameLook{130546, 0}) : std::nullopt;
}

const char* const kRaid = R"({"format": 1, "name": "Our plan", "encounter": 3546, "encounterName": "Echo of Archaedas", "seconds": 90, "map": 2710, "middle": [-5641, 771], "between": {},
    "players": [{"id": "tank", "name": "Aldric", "spec": 73}, {"id": "priest", "name": "Ioné-Area52", "spec": 256},
                {"id": "rogue", "name": "Quill", "spec": 259}, {"id": "mage", "name": "Mage 2", "spec": 62},
                {"id": "evoker", "name": "Sable", "spec": 1467}, {"id": "monk", "name": "Tam", "spec": 269}],
    "enemies": [{"id": "boss", "name": "Archaedas", "npc": 1, "boss": true, "at": [0, 20]},
                {"id": "add", "name": "Shade", "npc": 2, "at": [20, 0]}],
    "groups": {"left side": ["rogue", "mage"]},
    "stages": [{"name": "Stage One", "at": 0}, {"name": "Stage Two", "at": 70}],
    "casts": [
        {"id": "one", "by": "boss", "spell": 1300100, "name": "Soak", "at": 20, "seconds": 3, "target": ["a1", "a2"], "shows": 2},
        {"id": "shot", "by": "boss", "spell": 1300200, "name": "Beam", "at": 40, "seconds": 4.5, "target": "beam", "shows": 1},
        {"id": "hand", "by": "boss", "spell": 0, "name": "Homemade", "at": 60, "seconds": 2},
        {"id": "two", "by": "boss", "spell": 1300100, "at": 75, "seconds": 3, "target": "b1", "shows": 2}],
    "jobs": [{"id": "a1", "does": "soak", "cast": "one"}, {"id": "a2", "does": "soak", "cast": "one", "instead": ["monk", "evoker"]},
             {"id": "b1", "does": "soak", "cast": "two"},
             {"id": "beam", "does": "debuff", "name": "out", "cast": "shot", "whoever": ["ranged", "healers"]},
             {"id": "hold", "does": "boss", "cast": "hand"}, {"id": "stop", "does": "kick", "cast": "hand"}, {"id": "take", "does": "add", "cast": "hand"}],
    "assigned": {"a1": ["rogue"], "a2": ["mage"], "b1": ["mage"], "beam": ["priest"], "hold": ["boss"], "stop": ["rogue"], "take": ["add"]},
    "moves": [
        {"who": "everyone", "at": 0, "to": [0, 0], "size": 0},
        {"who": "left side", "by": 10, "to": [-20, 5], "size": 0},
        {"who": "a1", "by": {"cast": "one", "plus": 2}, "until": {"cast": "one", "plus": 5}, "to": [-14, 0.5]},
        {"who": "a2", "by": {"cast": "one", "plus": 2}, "until": {"cast": "one", "plus": 5}, "to": [14, -7]},
        {"who": "beam", "by": {"cast": "shot", "plus": 4}, "to": [0, -30]},
        {"who": "hold", "by": {"cast": "hand"}, "to": [0, 25]},
        {"who": "take", "by": {"cast": "hand", "plus": 2}, "to": [30, 4]},
        {"who": "everyone", "by": 72, "to": [0, 0], "shape": "ring", "size": 12}]})";

// The same raid with markers on the floor: a text without any is as it was before there were markers
std::string withMarkers() {
    std::string json = kRaid;
    json.insert(json.rfind("}"), R"(, "markers": [{"marker": "star", "to": [-14, 0.5]}, {"marker": "square", "to": [14, -7], "until": 30},
        {"marker": "star", "to": [20, 20], "at": 70}, {"marker": "skull", "to": [0, 0], "room": 5}])");
    return json;
}

// The same raid going along with a boss that is dragged through the room
std::string withRests() {
    std::string json = kRaid;
    const std::string nobody = R"("between": {},)";
    json.erase(json.find(nobody), nobody.size());
    json.insert(json.rfind("{\"who\": \"everyone\", \"by\": 72"), R"({"who": "boss", "by": 34, "to": [45, 10]}, {"who": "boss", "by": 55, "to": [-10, -30]}, )");
    return json;
}

std::string fixture(const std::string& name, const std::string& text) {
    const std::filesystem::path file = std::filesystem::path(PLANS_DIR).parent_path() / "addon" / name;
    if (std::getenv("AWL_WRITE_FIXTURES")) std::ofstream(file, std::ios::binary) << text;
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

Verdict missOf(const FightPlan& plan, const std::string& job, Spot planned, Spot was) {
    Verdict one;
    one.is = Verdict::Is::Away;
    for (size_t j = 0; j < plan.jobs.size(); ++j) {
        if (plan.jobs[j].id == job) one.job = j;
    }
    one.planned = planned;
    one.was = was;
    return one;
}

}  // namespace

TEST_CASE("the text of a plan for the game", "[fight-plan][for-game]") {
    const Loaded raid(kRaid);
    const auto text = planForGame(raid.plan, *raid.sheet, looks);
    REQUIRE(text);
    CHECK(text->starts_with("AWL1P"));
    CHECK(text->size() < 600);
    // Nobody can be read from it
    for (const Player& player : raid.plan.players) CHECK(text->find(player.name) == std::string::npos);
    CHECK(fixture("plan.txt", *text) == *text);

    SECTION("markers have a place of their own") {
        const Loaded marked(withMarkers());
        const auto more = planForGame(marked.plan, *marked.sheet, looks);
        REQUIRE(more);
        CHECK(fixture("markers.txt", *more) == *more);
        // The rest is as it was, before them and after them; without any there is one letter for that
        const std::string without = text->substr(0, text->size() - 4), with = more->substr(0, more->size() - 4);
        const auto before = std::ranges::mismatch(without, with).in1 - without.begin();
        const auto after = std::mismatch(without.rbegin(), without.rend(), with.rbegin(), with.rend()).first - without.rbegin();
        CHECK(with.size() > without.size());
        CHECK(before + after + 1 >= static_cast<std::ptrdiff_t>(without.size()));
    }
    SECTION("where they go along with the boss is in it") {
        const Loaded resting(withRests());
        const auto more = planForGame(resting.plan, *resting.sheet, looks);
        REQUIRE(more);
        CHECK(more->size() < text->size() + 300);
        CHECK(fixture("resting.txt", *more) == *more);
        // For the game's end to be held against
        std::string where;
        for (int t = 0; t <= 90; t += 3) {
            for (const Player& player : resting.plan.players) {
                const Spot at = resting.sheet->whereIs(player.id, t);
                where += std::to_string(std::lround(at.east)) + "," + std::to_string(std::lround(at.north)) + (&player == &resting.plan.players.back() ? "\n" : " ");
            }
        }
        CHECK(fixture("resting_where.txt", where) == where);
    }
    SECTION("what it says in a sentence is in it") {
        FightPlan told = raid.plan;
        told.casts[0].note = "Tanks swap | after the second hit";
        told.casts[1].note = std::string(239, 'x');
        const PlannedFight fight = playPlan(told);
        const auto more = planForGame(told, PlanSheet(told, fight), looks);
        REQUIRE(more);
        CHECK(fixture("notes.txt", *more) == *more);
    }
    SECTION("the same plan gives the same text, another one doesn't") {
        CHECK(planForGame(raid.plan, *raid.sheet, looks) == text);
        FightPlan other = raid.plan;
        other.moves[3].to.spot.east += 3;
        const PlannedFight fight = playPlan(other);
        CHECK(planForGame(other, PlanSheet(other, fight), looks) != text);
    }
}

TEST_CASE("what somebody missed, for the game", "[fight-plan][for-game]") {
    const Loaded raid(kRaid);
    GameMiss known{"Mage 2", 62, {{missOf(raid.plan, "a2", {14, -7}, {3, -2}), 1}, {missOf(raid.plan, "a2", {14, -7}, {5.5, 1}), 4}}, 2, 5};
    known.times[1].verdict.is = Verdict::Is::Late;
    known.times[1].verdict.late = 1.5;
    const GameMiss stranger{"Newcomer", 64, {{missOf(raid.plan, "beam", {0, -30}, {-8, -11})}}, 1, 1};
    const std::string text = missesForGame(raid.plan, *raid.sheet, {known, stranger}, looks);
    CHECK(text.starts_with("AWL1M"));
    CHECK(text.size() < 60);
    CHECK(fixture("misses.txt", text) == text);
    // Nothing says where to stand for a kick
    CHECK(missesForGame(raid.plan, *raid.sheet, {{"Quill", 259, {{missOf(raid.plan, "stop", {}, {1, 1})}}}}).empty());
    CHECK(missesForGame(raid.plan, *raid.sheet, {}).empty());
}

TEST_CASE("a name without its realm, in any case", "[fight-plan][for-game]") {
    CHECK(gameNameOf("Quill-Area52") == gameNameOf("quill"));
    CHECK(gameNameOf("Quill") != gameNameOf("Quinn"));
}

TEST_CASE("a plan that is too long for the game", "[fight-plan][for-game]") {
    std::string moves;
    for (int i = 0; i < 1500; ++i) moves += R"(,{"who": "everyone", "at": )" + std::to_string(i * 0.05 + 0.1) + R"(, "to": [)" + std::to_string(i % 40) + R"(, 3], "shape": "spread", "size": 20})";
    std::string json = kRaid;
    json.insert(json.rfind("]}"), moves);
    const Loaded raid(json);
    const auto text = planForGame(raid.plan, *raid.sheet, looks);
    REQUIRE_FALSE(text);
    CHECK(text.error() > kMostGameText);
}

// AWL_PLAN_FILE=plan.awplan: its text
TEST_CASE("a plan's own text for the game", "[.game-text]") {
    const char* file = std::getenv("AWL_PLAN_FILE");
    REQUIRE(file);
    const Loaded one(readPlanFile(file).value());
    const char* npcs = std::getenv("AWL_LOOKS");     // creature_sizes.csv
    std::map<uint32_t, GameLook> known;
    std::ifstream sizes(npcs ? npcs : "");
    for (std::string line; std::getline(sizes, line);) {
        unsigned npc = 0, display = 0;
        float height = 0;
        if (sscanf_s(line.c_str(), "%u,%*f,%f,%u", &npc, &height, &display) == 3) known[npc] = {display, height};
    }
    const auto text = planForGame(one.plan, *one.sheet, [&](uint32_t npc, uint32_t body) -> std::optional<GameLook> {
        for (const auto& [id, look] : known) {
            if (body ? look.display == body : id == npc) return look;
        }
        return body ? std::optional(GameLook{body, 0}) : std::nullopt;
    });
    std::cout << (text ? *text : "too long: " + std::to_string(text.error())) << "\n";
}
