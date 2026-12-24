#include <catch2/catch_all.hpp>
#include "../AwowLab/Core/FightIndex.h"
#include "../AwowLab/Parser/Include/Encounter/EncounterSegment.h"

#include <ctime>
#include <filesystem>
#include <fstream>

namespace {

int64_t localMs(int year, int month, int day, int hour, int minute, int second) {
    std::tm tm{};
    tm.tm_year = year - 1900;
    tm.tm_mon = month - 1;
    tm.tm_mday = day;
    tm.tm_hour = hour;
    tm.tm_min = minute;
    tm.tm_sec = second;
    tm.tm_isdst = -1;
    return static_cast<int64_t>(std::mktime(&tm)) * 1000;
}

EncounterSegment boss(const char* name, uint32_t id, int32_t start, int32_t end, bool kill,
                      size_t startByte = 0, size_t endByte = 0) {
    EncounterSegment segment;
    segment.encounterName = name;
    segment.encounterId = id;
    segment.difficultyId = 16;
    segment.startTimestamp_ms = start;
    segment.endTimestamp_ms = end;
    segment.isSuccess = kill;
    segment.startByteOffset = startByte;
    segment.endByteOffset = endByte;
    return segment;
}

std::filesystem::path scratch(const char* name) {
    const auto folder = std::filesystem::temp_directory_path() / "awowlab-fight-index-tests";
    std::filesystem::create_directories(folder);
    return folder / name;
}

// A stand-in combat log with the given first line
std::string writeLog(const char* name, const std::string& firstLine) {
    const auto path = scratch(name);
    std::ofstream(path, std::ios::binary | std::ios::trunc) << firstLine << "\n";
    return path.string();
}

IndexedPull reportPull(int32_t fightId, std::vector<IndexedPlayer> players = {}) {
    IndexedPull pull;
    pull.fightId = fightId;
    pull.encounterId = 3176;
    pull.name = "Sszorak";
    pull.players = std::move(players);
    return pull;
}

}  // namespace

TEST_CASE("a log's start comes from WoW's file name, else the fallback", "[fightindex]") {
    CHECK(FightIndex::logStartFromName("D:/Logs/WoWCombatLog-110126_194502.txt", 7) ==
          localMs(2026, 11, 1, 19, 45, 2));
    CHECK(FightIndex::logStartFromName("C:\\Logs\\WoWCombatLog-031527_090000.txt", 7) ==
          localMs(2027, 3, 15, 9, 0, 0));
    CHECK(FightIndex::logStartFromName("D:/Logs/WoWCombatLog.txt", 7) == 7);
    CHECK(FightIndex::logStartFromName("D:/Logs/raid-night.txt", 7) == 7);
    CHECK(FightIndex::logStartFromName("D:/Logs/WoWCombatLog-11a126_194502.txt", 7) == 7);
}

TEST_CASE("a log keeps its pulls, their place in the file and its fingerprint", "[fightindex]") {
    const std::string path = writeLog("a.txt", "11/1 19:45:02.000  COMBAT_LOG_VERSION,22");
    FightIndex index(scratch("index_a.json").string());
    index.recordLog(path, {boss("Sszorak", 3176, 1000, 61000, false, 100, 900)}, 300);

    REQUIRE(index.sources().size() == 1);
    const IndexedSource& log = index.sources()[0];
    CHECK(log.kind == IndexedSource::Kind::Log);
    CHECK(log.openedAtMs == 300);
    CHECK(log.fingerprint == FightIndex::fingerprintOf(path));
    CHECK_FALSE(log.fingerprint.empty());
    REQUIRE(log.pulls.size() == 1);
    CHECK(log.pulls[0].durationMs == 60000);
    CHECK(log.pulls[0].startByte == 100);
    CHECK(log.pulls[0].endByte == 900);
}

TEST_CASE("a moved log is the same log, and keeps the players parsed from it", "[fightindex]") {
    const std::string firstLine = "11/2 20:00:00.000  COMBAT_LOG_VERSION,22";
    const std::string before = writeLog("before.txt", firstLine);
    FightIndex index(scratch("index_moved.json").string());
    index.recordLog(before, {boss("Sszorak", 3176, 1000, 61000, true)}, 100);
    index.recordPlayers(IndexedSource::Kind::Log, before, 1000, {{263, "Shaman"}, {66, "Paladin"}});

    const std::string after = writeLog("after.txt", firstLine);
    index.recordLog(after, {boss("Sszorak", 3176, 1000, 61000, true)}, 200);

    REQUIRE(index.sources().size() == 1);
    CHECK(index.sources()[0].id == after);
    REQUIRE(index.sources()[0].pulls[0].players.size() == 2);
    CHECK(index.sources()[0].pulls[0].playersExact);
}

TEST_CASE("players parsed from a pull win over a report's summary", "[fightindex]") {
    FightIndex index(scratch("index_report.json").string());
    index.recordReport("ABC", 1000, {reportPull(3, {{0, "Priest"}})}, 50);
    index.recordPlayers(IndexedSource::Kind::Report, "ABC", 3, {{257, "Priest"}});

    // Fetched again: the summary has the player without a spec
    index.recordReport("ABC", 1000, {reportPull(3, {{0, "Priest"}})}, 80);
    const IndexedPull& pull = index.sources()[0].pulls[0];
    REQUIRE(pull.players.size() == 1);
    CHECK(pull.players[0].specId == 257);
    CHECK(index.sources()[0].openedAtMs == 80);
}

TEST_CASE("the index survives a reload", "[fightindex]") {
    const auto file = scratch("index_reload.json");
    std::filesystem::remove(file);
    const std::string path = writeLog("reload.txt", "11/3 21:00:00.000  COMBAT_LOG_VERSION,22");
    {
        FightIndex index(file.string());
        EncounterSegment kill = boss("Ula'tek", 3179, 5000, 305000, true, 10, 20);
        kill.challengeModeId = 601;
        index.recordLog(path, {kill}, 100);
        index.recordReport("XYZ", 2000, {reportPull(7, {{581, "DemonHunter"}})}, 150);
        REQUIRE(index.save());
    }
    FightIndex reloaded(file.string());
    reloaded.load();
    REQUIRE(reloaded.sources().size() == 2);
    REQUIRE(reloaded.contains(path));
    REQUIRE(reloaded.contains("XYZ"));
    for (const IndexedSource& source : reloaded.sources()) {
        if (source.kind == IndexedSource::Kind::Log) {
            CHECK(source.fingerprint == FightIndex::fingerprintOf(path));
            CHECK(source.pulls[0].endByte == 20);
            CHECK(source.pulls[0].challengeMode == 601);
            CHECK(source.pulls[0].kill);
        } else {
            CHECK(source.pulls[0].fightId == 7);
            CHECK(source.pulls[0].players[0].className == "DemonHunter");
            CHECK(source.pulls[0].players[0].specId == 581);
        }
    }
}

TEST_CASE("an indexed log opens without a scan only while it is still that log", "[fightindex]") {
    const std::string path = writeLog("known.txt", "11/4 19:00:00.000  COMBAT_LOG_VERSION,22");
    EncounterSegment run = boss("Ruby Life Pools", 0, 5000, 905000, true, 40, 4000);
    run.segmentType = SegmentType::MythicPlusDungeon;
    run.keystoneLevel = 15;
    run.challengeModeId = 601;
    run.groupSize = 5;
    FightIndex index(scratch("index_known.json").string());
    index.recordLog(path, {boss("Sszorak", 3176, 1000, 61000, false, 100, 900), run}, 100);

    const IndexedSource* known = index.findCurrentLog(path);
    REQUIRE(known);
    const auto segments = FightIndex::segmentsOf(*known);
    REQUIRE(segments.size() == 2);
    CHECK(segments[0].encounterName == "Sszorak");
    CHECK(segments[0].startByteOffset == 100);
    CHECK(segments[0].endByteOffset == 900);
    CHECK(segments[0].endTimestamp_ms == 61000);
    CHECK_FALSE(segments[0].isMythicPlus());
    CHECK(segments[1].isMythicPlus());
    CHECK(segments[1].keystoneLevel == 15);
    CHECK(segments[1].groupSize == 5);
    CHECK(segments[0].challengeModeId == 0);
    CHECK(segments[1].challengeModeId == 601);
    CHECK(segments[1].isSuccess);

    SECTION("WoW wrote more: still the same log") {
        std::ofstream(path, std::ios::binary | std::ios::app) << "more lines\n";
        CHECK(index.findCurrentLog(path));
    }
    SECTION("another file in its place: scanned instead") {
        writeLog("known.txt", "11/5 20:00:00.000  COMBAT_LOG_VERSION,22");
        CHECK_FALSE(index.findCurrentLog(path));
    }
}
