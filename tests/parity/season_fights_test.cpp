#include <catch2/catch_all.hpp>

#include "../../AwowLab/Core/SeasonEncounters.h"

#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;

namespace {

fs::path scratch(const char* name) {
    const fs::path folder = fs::temp_directory_path() / "awowlab-season-tests";
    fs::create_directories(folder);
    return folder / name;
}

fs::path write(const char* name, const std::string& text) {
    std::ofstream(scratch(name), std::ios::binary) << text;
    return scratch(name);
}

// One zone of WarcraftLogs' listing. Raids offer four difficulties, keys one.
std::string zone(int id, bool frozen, bool raid, int encounterId, const std::string& encounter) {
    return R"({"id":)" + std::to_string(id) + R"(,"name":"Zone","frozen":)" + (frozen ? "true" : "false") +
           R"(,"difficulties":)" + (raid ? R"([{"id":5},{"id":4},{"id":3},{"id":1}])" : R"([{"id":10}])") +
           R"(,"encounters":[{"id":)" + std::to_string(encounterId) + R"(,"name":")" + encounter + R"("}]})";
}

std::string listing(const std::string& zones) {
    return R"({"data":{"worldData":{"expansions":[{"id":7,"zones":[)" + zones + "]}]}}}";
}

fs::path season() {
    return write("season.json", R"({"version":"12.2",
        "dungeons":[{"name":"New Dungeon","challengeModes":[601]}],
        "raidBosses":[{"id":3540,"name":"New Boss"}]})");
}

const std::string kOldRaid = zone(53, false, true, 3470, "Old Boss");
const std::string kOldKeys = zone(55, false, false, 12993, "Old Dungeon");

}  // namespace

TEST_CASE("a season WarcraftLogs has not opened yet comes from the game data", "[season]") {
    // The test realm's copy of the new raid does not open the season
    const std::string ptr = zone(58, true, true, 53540, "New Boss");
    for (const std::string& zones : {kOldRaid + "," + kOldKeys, kOldRaid + "," + kOldKeys + "," + ptr}) {
        const SeasonFights fights = currentSeasonFights(write("zones.json", listing(zones)), season());
        CHECK(fights.has("New Boss", 0, 0));
        CHECK(fights.has("New Dungeon", 0, 0));
        CHECK(fights.has("Old Boss", 0, 0));   // still open on WarcraftLogs
        CHECK(fights.has("Old Dungeon", 0, 0));
        // In a log in another language only the ids match
        CHECK(fights.has("Neuer Boss", 3540, 0));
        CHECK(fights.has("Alter Boss", 3470, 0));
        CHECK(fights.has("Neuer Dungeon", 0, 601));
        CHECK_FALSE(fights.has("Neuer Boss", 1234, 0));
        CHECK_FALSE(fights.has("", 0, 0));
    }
}

TEST_CASE("the zone listing ends a season", "[season]") {
    const std::string oldFrozen = zone(53, true, true, 3470, "Old Boss");
    SeasonFights fights = currentSeasonFights(
        write("zones.json", listing(oldFrozen + "," + zone(59, false, true, 3540, "New Boss"))), season());
    CHECK(fights.has("New Boss", 0, 0));
    CHECK(fights.has("Neuer Dungeon", 0, 601));
    CHECK_FALSE(fights.has("Old Boss", 3470, 0));

    const std::string newFrozen = zone(59, true, true, 3540, "New Boss");
    fights = currentSeasonFights(
        write("zones.json", listing(newFrozen + "," + zone(61, false, true, 3600, "Next Boss"))), season());
    CHECK_FALSE(fights.has("New Boss", 3540, 0));
    CHECK_FALSE(fights.has("New Dungeon", 0, 601));
    CHECK(fights.has("Next Boss", 0, 0));
}

TEST_CASE("either season file will do", "[season]") {
    const fs::path none = scratch("none.json");
    CHECK(currentSeasonFights(none, season()).has("New Boss", 0, 0));
    CHECK(currentSeasonFights(write("zones.json", listing(kOldRaid)), none).has("Old Boss", 0, 0));
    CHECK(currentSeasonFights(none, none).empty());
}

TEST_CASE("the shipped season knows its fights in any language", "[season]") {
    const fs::path data(SEASON_DATA_DIR);
    const SeasonFights fights = currentSeasonFights(data / "season_zones.json", data / "season_encounters.json");
    REQUIRE_FALSE(fights.empty());
    CHECK(fights.bossIds.size() >= 5);
    CHECK(fights.challengeModes.size() >= 8);
}
