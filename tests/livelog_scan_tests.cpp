// Segment scan tests: the chunked scanForSegments must find the same
// boundaries at the same absolute byte offsets as a whole-file read,
// including boundary events that straddle chunk edges.

#include <catch2/catch_test_macros.hpp>

#include "Core/Overlay/LiveLogSession.h"
#include "Core/Overlay/LiveCombatStats.h"
#include "Core/Overlay/ActiveLogWatcher.h"
#include "Core/StringInterner.h"
#include "Database/OutputWriter.h"
#include "Txttokenizer/Txttokenizer.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace fs = std::filesystem;

namespace {

// Build a synthetic combat log big enough to span several 8 MB scan
// chunks, with encounter boundaries at recorded byte offsets.
struct SyntheticLog {
    fs::path path;
    std::vector<size_t> encounterStartOffsets;
    std::vector<std::string> encounterNames;

    ~SyntheticLog() {
        std::error_code ec;
        fs::remove(path, ec);
    }
};

std::string fillerLine(int second, int index) {
    char buf[256];
    snprintf(buf, sizeof(buf),
             "7/29/2025 22:%02d:%02d.100-6  SPELL_DAMAGE,Player-11-0E960000,\"Someone-Realm-US\","
             "0x514,0x0,Creature-0-1-1-1-231075-0000000001,\"Chrome King Gallywix\",0xa48,0x0,"
             "466752,\"Filler Spell %d\",0x4,Player-11-0E960000,0000000000000000,"
             "1000,1000,100,100,100,0,3,0,100,100,0,-491.04,-691.87,2409,3.8887,684,"
             "12345,15000,-1,4,0,0,0,nil,nil,nil,nil",
             (second / 60) % 60, second % 60, index);
    return std::string(buf) + "\n";
}

SyntheticLog writeSyntheticLog(size_t targetBytes, int encounterCount) {
    SyntheticLog log;
    log.path = fs::temp_directory_path() / "awowlab_scan_test_log.txt";

    std::ofstream file(log.path, std::ios::binary | std::ios::trunc);
    REQUIRE(file.good());

    size_t written = 0;
    int second = 0;
    int fillerIndex = 0;
    size_t perEncounter = targetBytes / static_cast<size_t>(encounterCount);

    for (int enc = 0; enc < encounterCount; ++enc) {
        // Filler before the encounter
        while (written < perEncounter * static_cast<size_t>(enc) + perEncounter / 4) {
            std::string line = fillerLine(second++, fillerIndex++);
            file << line;
            written += line.size();
        }

        std::string name = "Test Boss " + std::to_string(enc + 1);
        log.encounterNames.push_back(name);
        log.encounterStartOffsets.push_back(written);

        char start[256];
        snprintf(start, sizeof(start),
                 "7/29/2025 22:%02d:%02d.200-6  ENCOUNTER_START,%d,\"%s\",16,20,2769\n",
                 (second / 60) % 60, second % 60, 3000 + enc, name.c_str());
        file << start;
        written += strlen(start);
        second += 2;

        // Filler inside the encounter
        while (written < perEncounter * static_cast<size_t>(enc) + (perEncounter * 3) / 4) {
            std::string line = fillerLine(second++, fillerIndex++);
            file << line;
            written += line.size();
        }

        char end[256];
        snprintf(end, sizeof(end),
                 "7/29/2025 22:%02d:%02d.300-6  ENCOUNTER_END,%d,\"%s\",16,20,%d,123456\n",
                 (second / 60) % 60, second % 60, 3000 + enc, name.c_str(),
                 enc % 2 == 0 ? 1 : 0);
        file << end;
        written += strlen(end);
        second += 2;
    }

    file.close();
    return log;
}

} // namespace

TEST_CASE("Chunked segment scan finds encounters across chunk boundaries", "[livelog][scan]") {
    // 20 MB spans three 8 MB scan chunks; 5 encounters guarantee at
    // least one boundary event lands away from a chunk edge and the
    // filler forces lines to straddle edges.
    constexpr size_t kLogSize = 20 * 1024 * 1024;
    constexpr int kEncounters = 5;
    SyntheticLog log = writeSyntheticLog(kLogSize, kEncounters);

    LiveLogSession session;
    REQUIRE(session.attach(log.path, /*scanExisting=*/false));
    session.scanForSegments();

    const auto& encounters = session.getEncounters();
    REQUIRE(encounters.size() == static_cast<size_t>(kEncounters));

    // Verify each recorded start offset points at the actual
    // ENCOUNTER_START line in the file
    std::ifstream file(log.path, std::ios::binary);
    REQUIRE(file.good());

    for (int i = 0; i < kEncounters; ++i) {
        CHECK(encounters[i].encounterName == log.encounterNames[i]);
        CHECK(encounters[i].startByteOffset == log.encounterStartOffsets[i]);
        CHECK(encounters[i].endByteOffset > encounters[i].startByteOffset);
        CHECK(encounters[i].isSuccess == (i % 2 == 0));

        file.seekg(static_cast<std::streamoff>(encounters[i].startByteOffset));
        std::string line;
        std::getline(file, line);
        INFO("encounter " << i << " offset " << encounters[i].startByteOffset);
        CHECK(line.find("ENCOUNTER_START") != std::string::npos);
        CHECK(line.find(log.encounterNames[i]) != std::string::npos);
    }

    // Raid encounters (no M+) land in pull history as boss pulls
    const auto& pulls = session.getPullHistory();
    REQUIRE(pulls.size() == static_cast<size_t>(kEncounters));
    for (int i = 0; i < kEncounters; ++i) {
        CHECK(pulls[i].isEncounter);
        CHECK(pulls[i].label == log.encounterNames[i]);
    }

    // poll() must resume from the end of everything scanned
    CHECK(session.getLastParsedOffset() == fs::file_size(log.path));
}

TEST_CASE("Scan handles a partial trailing line", "[livelog][scan]") {
    // An actively-written WoW log usually ends mid-line. The scan must
    // consume it without incident (this exact case used to throw
    // out_of_range from the chunk-refill bookkeeping).
    SyntheticLog log = writeSyntheticLog(1024 * 1024, 1);

    {
        std::ofstream file(log.path, std::ios::binary | std::ios::app);
        file << "7/29/2025 23:59:59.900-6  SPELL_DAMAGE,Player-11-0E960000,\"Trunc";
        // No newline - simulates WoW mid-write
    }

    LiveLogSession session;
    REQUIRE(session.attach(log.path, /*scanExisting=*/false));
    session.scanForSegments();

    REQUIRE(session.getEncounters().size() == 1);
    CHECK(session.getEncounters()[0].startByteOffset == log.encounterStartOffsets[0]);

    // The unfinished line is left for poll(), which reads it once it is whole
    std::ifstream file(log.path, std::ios::binary);
    file.seekg(static_cast<std::streamoff>(session.getLastParsedOffset()));
    std::string rest;
    std::getline(file, rest);
    CHECK(rest.starts_with("7/29/2025 23:59:59.900-6  SPELL_DAMAGE"));
}

TEST_CASE("Live capture records first casts, emotes and specs", "[livelog][capture]") {
    // A short boss pull with a COMBATANT_INFO line, a boss SPELL_CAST_SUCCESS
    // (repeated - only the first should be kept), and an EMOTE. Poll() must
    // surface all three in the snapshot as phase-rule / class-color inputs.
    fs::path path = fs::temp_directory_path() / "awowlab_capture_test_log.txt";
    {
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file << "5/1/2025 20:00:00.000-6  ENCOUNTER_START,3011,\"Capture Boss\",16,20,2769\n";
        // Player COMBATANT_INFO: guid, faction, 22 stats, specID 268 (Brewmaster), talents
        file << "5/1/2025 20:00:00.100-6  COMBATANT_INFO,Player-1-DEADBEEF,0,"
                "100,100,100,100,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,268,[]\n";
        // Boss cast (hostile source flags 0xa48). Two of them - keep the first.
        file << "5/1/2025 20:00:05.000-6  SPELL_CAST_SUCCESS,Creature-0-1-1-1-99999-0001,"
                "\"Capture Boss\",0xa48,0x0,0000000000000000,nil,0x80000000,0x0,"
                "88888,\"Doom Bolt\",0x20,Creature-0-1-1-1-99999-0001,0000000000000000,"
                "100,100,0,0,0,0,3,0,0,0,0,-100.0,-100.0,2000,1.5,70\n";
        file << "5/1/2025 20:00:09.000-6  SPELL_CAST_SUCCESS,Creature-0-1-1-1-99999-0001,"
                "\"Capture Boss\",0xa48,0x0,0000000000000000,nil,0x80000000,0x0,"
                "88888,\"Doom Bolt\",0x20,Creature-0-1-1-1-99999-0001,0000000000000000,"
                "100,100,0,0,0,0,3,0,0,0,0,-100.0,-100.0,2000,1.5,70\n";
        // Boss emote
        file << "5/1/2025 20:00:07.000-6  EMOTE,Creature-0-1-1-1-99999-0001,\"Capture Boss\","
                "0000000000000000,nil,You cannot hide from the dark!\n";
        // A feigned death, then a real one
        for (const char* end : {"10.000-6  UNIT_DIED,0000000000000000,nil,0x80000000,0x80000000,Player-1-DEADBEEF,\"Someone\",0x514,0x0,1\n",
                                "12.000-6  UNIT_DIED,0000000000000000,nil,0x80000000,0x80000000,Player-1-DEADBEEF,\"Someone\",0x514,0x0,0\n"}) {
            file << "5/1/2025 20:00:" << end;
        }
        file << "5/1/2025 20:00:20.000-6  ENCOUNTER_END,3011,\"Capture Boss\",16,20,1,20000\n";
    }

    LiveLogSession session;
    REQUIRE(session.attach(path, /*scanExisting=*/false));
    session.poll();

    auto snap = *session.snapshot();

    REQUIRE(session.data().deathEvents.size() == 1);
    CHECK(session.data().deathEvents[0].timestamp_ms == 12000);

    // Spec id captured for the player
    auto specIt = session.names().guidToSpecId.find("Player-1-DEADBEEF");
    REQUIRE(specIt != session.names().guidToSpecId.end());
    CHECK(specIt->second == 268);

    // First cast recorded once, flagged hostile, at the earlier time
    auto castIt = session.data().firstCasts.find(88888);
    REQUIRE(castIt != session.data().firstCasts.end());
    CHECK(castIt->second.hostile_source);
    CHECK(castIt->second.spell_name == "Doom Bolt");
    CHECK(castIt->second.time_ms == 5000);  // relative to ENCOUNTER_START

    // Emote captured with cleaned text
    REQUIRE(session.data().emotes.size() == 1);
    CHECK(session.data().emotes[0].text == "You cannot hide from the dark!");
    CHECK(session.data().emotes[0].timestamp_ms == 7000);

    std::error_code ec;
    fs::remove(path, ec);
}

// LIVE TRASH COLLATION - the top "live" segment slides over the active
// combat segment, and inter-boss trash collates into a single segment.

namespace {

// Minimal helper for driving LiveLogSession the way WoW writes: append
// lines to the log, then poll() to parse whatever is now on disk. Because
// parsing is timestamp-ordered and poll() only reads bytes already
// written, appending an ENCOUNTER_START before its boss's damage lines
// reproduces the real "boss records don't flush until the kill" ordering.
struct LiveFeed {
    fs::path path;
    LiveLogSession session;

    explicit LiveFeed(const std::string& name) {
        path = fs::temp_directory_path() / name;
        std::ofstream(path, std::ios::binary | std::ios::trunc);  // truncate
        REQUIRE(session.attach(path, /*scanExisting=*/false));
    }
    ~LiveFeed() {
        std::error_code ec;
        fs::remove(path, ec);
    }

    void append(const std::string& line) {
        std::ofstream file(path, std::ios::binary | std::ios::app);
        file << line;
        if (line.empty() || line.back() != '\n') file << '\n';
    }
    bool poll() { return session.poll(); }
};

// A SPELL_DAMAGE line at "20:MM:SS" (dungeon-relative minutes/seconds).
// Full advanced-info block so the parser accepts it as combat data.
std::string damageAt(int minute, int second) {
    char buf[400];
    snprintf(buf, sizeof(buf),
             "5/1/2025 20:%02d:%02d.000-6  SPELL_DAMAGE,Player-11-0E960000,\"Someone-Realm-US\","
             "0x512,0x0,Creature-0-1-1-1-231075-0000000001,\"Trash Mob\",0x10a48,0x0,"
             "466752,\"Filler Spell\",0x4,Player-11-0E960000,0000000000000000,"
             "1000,1000,0,0,42857,0,0,0,3,89,100,0,-491.04,-691.87,2409,3.8887,83,"
             "10000,8000,-1,4,0,0,0,nil,nil,nil,ST",
             minute, second);
    return buf;
}

std::string encounterStartAt(int minute, int second, int id, const char* name) {
    char buf[160];
    snprintf(buf, sizeof(buf),
             "5/1/2025 20:%02d:%02d.000-6  ENCOUNTER_START,%d,\"%s\",16,20,2769",
             minute, second, id, name);
    return buf;
}

std::string encounterEndAt(int minute, int second, int id, const char* name, int success) {
    char buf[160];
    snprintf(buf, sizeof(buf),
             "5/1/2025 20:%02d:%02d.000-6  ENCOUNTER_END,%d,\"%s\",16,20,%d,120000",
             minute, second, id, name, success);
    return buf;
}

std::string challengeStartAt(int minute, int second, const char* zone, int keyLevel) {
    char buf[200];
    snprintf(buf, sizeof(buf),
             "5/1/2025 20:%02d:%02d.000-6  CHALLENGE_MODE_START,\"%s\",2290,375,%d,[9,122,4]",
             minute, second, zone, keyLevel);
    return buf;
}

std::string challengeEndAt(int minute, int second, int keyLevel) {
    char buf[160];
    snprintf(buf, sizeof(buf),
             "5/1/2025 20:%02d:%02d.000-6  CHALLENGE_MODE_END,2290,1,%d,1800000",
             minute, second, keyLevel);
    return buf;
}

// ms since 20:00:00 for the relative timestamps LiveLogSession produces
// (the first line seen anchors log-relative zero).
int32_t ms(int minute, int second) { return (minute * 60 + second) * 1000; }

// A SPELL_AURA_APPLIED (BUFF) line: player self-applies a buff. 15 tokens:
// base(11) + spell(3) + auraType(1).
std::string auraAppliedAt(int minute, int second, uint32_t spellId,
                          const char* spellName, const char* destGuid) {
    char buf[320];
    snprintf(buf, sizeof(buf),
             "5/1/2025 20:%02d:%02d.000-6  SPELL_AURA_APPLIED,%s,\"Someone-Realm-US\","
             "0x511,0x0,%s,\"Someone-Realm-US\",0x511,0x0,%u,\"%s\",0x1,BUFF",
             minute, second, destGuid, destGuid, spellId, spellName);
    return buf;
}

std::string auraRemovedAt(int minute, int second, uint32_t spellId,
                          const char* spellName, const char* destGuid) {
    char buf[320];
    snprintf(buf, sizeof(buf),
             "5/1/2025 20:%02d:%02d.000-6  SPELL_AURA_REMOVED,%s,\"Someone-Realm-US\","
             "0x511,0x0,%s,\"Someone-Realm-US\",0x511,0x0,%u,\"%s\",0x1,BUFF",
             minute, second, destGuid, destGuid, spellId, spellName);
    return buf;
}

} // namespace

TEST_CASE("Inter-boss trash collates into one segment across idle gaps", "[livelog][trash]") {
    LiveFeed feed("awowlab_trash_collate.txt");

    // Trash burst 1, a quiet gap well past the 5s idle timeout, then
    // trash burst 2 - all before any boss. Under the old idle-splitting
    // this produced two "Trash #" pulls; now it must stay one open pull.
    feed.append(damageAt(0, 0));
    feed.append(damageAt(0, 1));
    feed.poll();
    feed.append(damageAt(0, 30));   // >5s gap since last event
    feed.append(damageAt(0, 31));
    feed.poll();
    feed.append(damageAt(2, 0));    // another long idle gap
    feed.poll();

    auto snap = *feed.session.snapshot();
    // No pull has closed yet: no boss boundary, no dungeon/session reset.
    CHECK(snap.pullHistory.empty());
    CHECK(snap.currentPull.segmentType == PullSegmentType::TrashPull);
    CHECK(snap.currentPull.startTime_ms == ms(0, 0));
    CHECK(snap.inCombat);
}

TEST_CASE("Pre-boss trash tail is attributed to trash, not the boss", "[livelog][trash]") {
    LiveFeed feed("awowlab_trash_boundary.txt");

    // Trash up to 1:44, boss pull ENCOUNTER_START at 1:45.
    feed.append(damageAt(0, 0));
    feed.append(damageAt(1, 30));
    feed.append(damageAt(1, 44));
    feed.poll();
    feed.append(encounterStartAt(1, 45, 3001, "Boss One"));
    feed.poll();

    auto snap = *feed.session.snapshot();
    // The trash segment closed retroactively at the boss's start (1:45),
    // owning the whole pre-boss block including the 1:30-1:44 tail.
    REQUIRE(snap.pullHistory.size() == 1);
    const auto& trash = snap.pullHistory[0];
    CHECK(trash.segmentType == PullSegmentType::TrashPull);
    CHECK(trash.startTime_ms == ms(0, 0));
    CHECK(trash.endTime_ms == ms(1, 45));  // boss ENCOUNTER_START timestamp

    // The current pull is now the boss, owning from its ENCOUNTER_START.
    CHECK(snap.currentPull.isEncounter);
    CHECK(snap.currentPull.startTime_ms == ms(1, 45));
}

TEST_CASE("Live view slides over trash, session fallback, then boss window", "[livelog][trash]") {
    LiveFeed feed("awowlab_live_slide.txt");
    LiveCombatStats stats;

    auto liveRange = [&]() {
        stats.refresh(feed.session);
        return stats.live()->window();
    };

    // --- Between bosses: trash window [trashStart, now] ---
    feed.append(damageAt(0, 0));
    feed.append(damageAt(1, 30));
    feed.poll();
    {
        auto [start, end] = liveRange();
        CHECK(start == ms(0, 0));
        // In-progress trash pull keeps INT32_MAX end (render clamps).
        CHECK(end == INT32_MAX);
    }

    // --- Boss ENCOUNTER_START parsed, boss records NOT flushed yet ---
    // (the kill burst hasn't been written). Live view falls back to
    // session-so-far: the preceding trash [min, max].
    feed.append(encounterStartAt(1, 45, 3001, "Boss One"));
    feed.poll();
    {
        auto [start, end] = liveRange();
        // Session-so-far over the still-loaded trash: 0:00 .. 1:30.
        CHECK(start == ms(0, 0));
        CHECK(end == ms(1, 30));
    }

    // --- Boss data flushes (kill burst), then ENCOUNTER_END ---
    feed.append(damageAt(1, 45));
    feed.append(damageAt(3, 0));
    feed.append(damageAt(3, 15));
    feed.append(encounterEndAt(3, 15, 3001, "Boss One", 1));
    feed.poll();
    {
        auto [start, end] = liveRange();
        // Snapped to exactly the boss window - trash tail excluded by the
        // lower bound at the boss's ENCOUNTER_START.
        CHECK(start == ms(1, 45));
        CHECK(end == ms(3, 15));
    }
}

TEST_CASE("Boss owns exactly its ENCOUNTER window", "[livelog][trash]") {
    LiveFeed feed("awowlab_boss_window.txt");

    feed.append(damageAt(0, 0));
    feed.append(encounterStartAt(1, 45, 3001, "Boss One"));
    feed.append(damageAt(2, 0));
    feed.append(encounterEndAt(3, 15, 3001, "Boss One", 1));
    feed.poll();

    auto snap = *feed.session.snapshot();
    // History holds the closed trash (0:00-1:45) and the closed boss
    // (1:45-3:15); currentPull_ still references the just-ended boss.
    REQUIRE(snap.pullHistory.size() == 2);
    CHECK(snap.pullHistory[0].segmentType == PullSegmentType::TrashPull);
    CHECK(snap.pullHistory[0].startTime_ms == ms(0, 0));
    CHECK(snap.pullHistory[0].endTime_ms == ms(1, 45));
    CHECK(snap.pullHistory[1].segmentType == PullSegmentType::BossPull);
    CHECK(snap.currentPull.isEncounter);
    CHECK(snap.currentPull.startTime_ms == ms(1, 45));
    CHECK(snap.currentPull.endTime_ms == ms(3, 15));
    CHECK(snap.currentPull.getDurationMs() == 90 * 1000);  // 1:45 -> 3:15
}

TEST_CASE("A completed M+ key gets an Overall segment live", "[livelog][mplus]") {
    LiveFeed feed("awowlab_mplus_overall.txt");

    // Key starts, one boss, some trash, key ends.
    feed.append(challengeStartAt(0, 0, "Test Dungeon", 15));
    feed.append(damageAt(0, 10));
    feed.append(encounterStartAt(1, 0, 4001, "Dungeon Boss"));
    feed.append(damageAt(1, 30));
    feed.append(encounterEndAt(2, 0, 4001, "Dungeon Boss", 1));
    feed.append(damageAt(2, 30));
    feed.append(challengeEndAt(3, 0, 15));
    feed.poll();

    auto snap = *feed.session.snapshot();

    // The run must produce an "Overall" segment spanning the whole key,
    // the aggregate entry that was missing from the live path.
    const PullSegment* overall = nullptr;
    for (const auto& p : snap.pullHistory) {
        if (p.segmentType == PullSegmentType::DungeonOverall) overall = &p;
    }
    REQUIRE(overall != nullptr);
    CHECK(overall->startTime_ms == ms(0, 0));   // CHALLENGE_MODE_START
    CHECK(overall->endTime_ms == ms(3, 0));     // CHALLENGE_MODE_END
    CHECK(overall->inMythicPlus);
    CHECK(overall->keystoneLevel == 15);
}

namespace {

// Every damage record the session holds, flattened into comparable tuples.
std::vector<std::tuple<int32_t, uint32_t, uint64_t, uint32_t>>
damageRecords(LiveLogSession& session) {
    std::vector<std::tuple<int32_t, uint32_t, uint64_t, uint32_t>> out;
    for (const auto& [id, table] : session.data().actorMap) {
        for (const auto& r : table.damage_dealt_table) {
            out.emplace_back(r.timestamp_ms, r.spell_id, r.amount, r.target_guid_id);
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

} // namespace

TEST_CASE("Polling a log written mid-line matches one whole read", "[livelog][poll]") {
    // WoW flushes in arbitrary chunks, so a poll often ends inside a line.
    // That line must be read once, whole, on a later poll.
    std::string content;
    for (int s = 0; s < 8; ++s) content += damageAt(0, s) + "\n";

    LiveFeed whole("awowlab_poll_whole.txt");
    {
        std::ofstream file(whole.path, std::ios::binary | std::ios::app);
        file << content;
    }
    whole.poll();
    const auto expected = damageRecords(whole.session);
    REQUIRE(expected.size() == 8);

    const size_t lineLen = content.find('\n') + 1;
    const std::vector<size_t> cuts = {
        1, 200, lineLen - 1, lineLen, lineLen + 1, 2 * lineLen + 57,
        5 * lineLen - 3, content.size()
    };

    LiveFeed chunked("awowlab_poll_chunked.txt");
    size_t written = 0;
    for (size_t cut : cuts) {
        {
            std::ofstream file(chunked.path, std::ios::binary | std::ios::app);
            file << content.substr(written, cut - written);
        }
        written = cut;
        chunked.poll();
    }

    CHECK(damageRecords(chunked.session) == expected);
    CHECK(chunked.session.getLastParsedOffset() == content.size());
}

TEST_CASE("The event that opens a trash pull is kept", "[livelog][trash]") {
    // Opening a trash pull clears the previous pull's data. The event that
    // opened it must survive that clear, after a boss as well as at the
    // start of the log.
    LiveFeed feed("awowlab_trash_first_event.txt");
    feed.append(damageAt(0, 0));
    feed.append(damageAt(0, 1));
    feed.poll();
    CHECK(damageRecords(feed.session).size() == 2);

    feed.append(encounterStartAt(1, 0, 3001, "Boss One"));
    feed.append(damageAt(1, 10));
    feed.append(encounterEndAt(1, 30, 3001, "Boss One", 1));
    feed.append(damageAt(2, 0));
    feed.poll();
    const auto records = damageRecords(feed.session);
    REQUIRE(records.size() == 1);
    CHECK(std::get<0>(records[0]) == ms(2, 0));
}

TEST_CASE("Live pull byte offsets are real file positions", "[livelog][poll]") {
    // Quoted names, the double space after the time and CRLF endings are
    // all bytes the tokens do not carry; the offsets must still land on
    // the line starts, or a re-parse of the pull reads the wrong window.
    const std::string trash = damageAt(0, 5) + "\r\n";
    const std::string start = encounterStartAt(1, 0, 3011, "Offset Boss") + "\r\n";
    const std::string boss = damageAt(1, 10) + "\r\n";
    const std::string end = encounterEndAt(2, 0, 3011, "Offset Boss", 1) + "\r\n";

    LiveFeed feed("awowlab_poll_offsets.txt");
    std::string content;
    for (int i = 0; i < 20; ++i) content += trash;
    const size_t startOffset = content.size();
    content += start;
    for (int i = 0; i < 20; ++i) content += boss;
    const size_t endOffset = content.size();
    content += end;
    {
        std::ofstream file(feed.path, std::ios::binary | std::ios::app);
        file << content;
    }
    feed.poll();

    REQUIRE(feed.session.getEncounters().size() == 1);
    CHECK(feed.session.getEncounters()[0].startByteOffset == startOffset);
    CHECK(feed.session.getEncounters()[0].endByteOffset == endOffset);

    const auto snap = *feed.session.snapshot();
    REQUIRE(snap.pullHistory.size() == 2);
    CHECK(snap.pullHistory[0].startByteOffset == 0);
    CHECK(snap.pullHistory[0].endByteOffset == startOffset);
    CHECK(snap.pullHistory[1].startByteOffset == startOffset);
    CHECK(snap.pullHistory[1].endByteOffset == endOffset);
}

// TWO-MAP: viewing history must not pause live parsing. The live bundle keeps
// filling while a past segment is displayed; returning to live shows the
// up-to-date data and no pull is ever dropped.

namespace {

// Waits for a picked segment to be read
std::shared_ptr<const CombatView> waitShown(const LiveCombatStats& stats) {
    for (int i = 0; i < 1000; ++i) {
        if (auto view = stats.shown()) return view;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    FAIL("the segment was never read");
    return nullptr;
}

int64_t damageIn(const CombatView& view) {
    int64_t sum = 0;
    for (const auto& actor : view.combat.getRankedByActorWithPets(
             CombatMetricType::DamageDealt, INT32_MIN, INT32_MAX, 100, false)) {
        sum += actor.total_amount;
    }
    return sum;
}

} // namespace

TEST_CASE("The live parse keeps running while a past segment is shown", "[livelog][history]") {
    LiveFeed feed("awowlab_history_live_parse.txt");
    feed.append(encounterStartAt(1, 0, 5001, "Boss One"));
    feed.append(damageAt(1, 10));
    feed.append(encounterEndAt(1, 30, 5001, "Boss One", 1));
    feed.poll();

    LiveCombatStats stats;
    stats.refresh(feed.session);
    REQUIRE(stats.live()->log->pullHistory.size() == 1);
    stats.selectPastPull(0, {});
    const auto past = waitShown(stats);
    REQUIRE(past->past);
    CHECK(past->past->label == "Boss One");
    CHECK(past->window() == std::pair<int32_t, int32_t>{0, 30'000});
    CHECK(past->combat.getMaxTimestamp() == 10'000);  // counted from the pull
    const int64_t one = damageIn(*past);
    CHECK(one > 0);

    // A new pull starts meanwhile. The view held is not touched by it.
    feed.append(damageAt(2, 0));
    feed.append(damageAt(2, 5));
    CHECK(feed.poll());
    stats.refresh(feed.session);
    CHECK(stats.shown() == past);
    CHECK(damageIn(*past) == one);
    const auto live = stats.live();
    CHECK(live->log->pullHistory.size() == 1);
    CHECK(live->log->currentPull.segmentType == PullSegmentType::TrashPull);

    stats.selectLive();
    CHECK(stats.shown() == live);
    CHECK(damageIn(*live) == 2 * one);
}

TEST_CASE("The segment picked last is the one shown", "[livelog][history]") {
    LiveFeed feed("awowlab_history_last_pick.txt");
    feed.append(encounterStartAt(0, 30, 6001, "Boss A"));
    for (int s = 31; s < 59; ++s) feed.append(damageAt(0, s));
    feed.append(encounterEndAt(1, 0, 6001, "Boss A", 1));
    feed.append(encounterStartAt(1, 30, 6002, "Boss B"));
    feed.append(damageAt(1, 40));
    feed.append(encounterEndAt(2, 0, 6002, "Boss B", 1));
    feed.poll();

    LiveCombatStats stats;
    stats.refresh(feed.session);
    for (int i = 0; i < 20; ++i) {
        stats.selectPastPull(0, {});
        stats.selectPastPull(1, {});
        const auto view = waitShown(stats);
        CHECK(view->past->label == "Boss B");
        CHECK(view->combat.getMaxTimestamp() == 10'000);
    }

    // Going back to live drops a reading under way
    stats.selectPastPull(0, {});
    stats.selectLive();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(stats.shown() == stats.live());

    // And so does closing the overlay
    stats.selectPastPull(0, {});
}

TEST_CASE("A new log file empties the live view", "[livelog][history]") {
    LiveFeed feed("awowlab_history_first_log.txt");
    LiveFeed next("awowlab_history_second_log.txt");
    LiveCombatStats stats;
    feed.session.setOnDataUpdate([&] { stats.refresh(feed.session); });
    feed.append(encounterStartAt(1, 0, 5001, "Boss One"));
    feed.append(damageAt(1, 10));
    feed.append(encounterEndAt(1, 30, 5001, "Boss One", 1));
    feed.poll();
    const auto before = stats.live();
    REQUIRE(before->log->pullHistory.size() == 1);
    REQUIRE_FALSE(before->combat.empty());

    REQUIRE(feed.session.attach(next.path, /*scanExisting=*/false));
    const auto after = stats.live();
    CHECK(after->log->logNumber != before->log->logNumber);
    CHECK(after->log->pullHistory.empty());
    CHECK(after->combat.empty());
    CHECK(after->names.guidToName.empty());
    CHECK_FALSE(before->combat.empty());  // still whole for whoever is drawing it
}

TEST_CASE("The overlay can draw while the log is read", "[livelog][threads]") {
    // One thread polls, one draws and picks segments. The damage-taken figures
    // follow pointers into the hits, so they are the ones to ask for.
    LiveFeed feed("awowlab_threads.txt");
    LiveCombatStats stats;
    feed.session.setOnDataUpdate([&] { stats.refresh(feed.session); });
    feed.append(encounterStartAt(0, 0, 6001, "Boss A"));
    feed.append(damageAt(0, 5));
    feed.append(encounterEndAt(0, 10, 6001, "Boss A", 1));
    feed.poll();

    std::atomic<bool> done{false};
    std::thread reader([&] {
        for (int i = 0; i < 200; ++i) {
            std::string lines;
            for (int n = 0; n < 20; ++n) lines += damageAt(1 + i / 60, i % 60) + "\n";
            feed.append(lines);
            feed.poll();
        }
        done = true;
    });
    int64_t last = 0;
    bool shrank = false;
    for (int i = 0; !done; ++i) {
        if (i % 7 == 0) stats.selectPastPull(0, {});
        if (i % 7 == 3) stats.selectLive();
        const auto view = stats.live();
        int64_t taken = 0;
        for (const auto& actor : view->combat.getRankedByDamageTaken(INT32_MIN, INT32_MAX, 100)) taken += actor.total_amount;
        shrank = shrank || (view->combat.getMaxTimestamp() > 60'000 && taken < last);
        if (view->combat.getMaxTimestamp() > 60'000) last = taken;
        (void)stats.shown();
    }
    reader.join();
    CHECK_FALSE(shrank);
    CHECK(damageRecords(feed.session).size() == 4000);
}

TEST_CASE("A past segment brings its own phase inputs and names", "[livelog][history]") {
    const std::string bossCast =
        "5/1/2025 20:01:05.000-6  SPELL_CAST_SUCCESS,Creature-0-1-1-1-99999-0001,"
        "\"Replay Boss\",0xa48,0x0,0000000000000000,nil,0x80000000,0x0,"
        "88888,\"Doom Bolt\",0x20,Creature-0-1-1-1-99999-0001,0000000000000000,"
        "100,100,0,0,0,0,3,0,0,0,0,-100.0,-100.0,2000,1.5,70";
    const std::string bossEmote =
        "5/1/2025 20:01:07.000-6  EMOTE,Creature-0-1-1-1-99999-0001,\"Replay Boss\","
        "0000000000000000,nil,You cannot hide from the dark!";

    LiveFeed feed("awowlab_history_phase_inputs.txt");
    feed.append(encounterStartAt(1, 0, 5003, "Replay Boss"));
    feed.append(bossCast);
    feed.append(bossEmote);
    feed.append(damageAt(1, 10));
    feed.append(encounterEndAt(1, 30, 5003, "Replay Boss", 1));
    feed.append(damageAt(2, 0));  // trash opens a new pull and clears them

    // One that was there all along, and one that only scanned the file
    LiveLogSession scanned;
    REQUIRE(scanned.attach(feed.path, /*scanExisting=*/true));
    CHECK(scanned.names().guidToName.empty());
    feed.poll();
    for (const LiveLogSession* session : std::initializer_list<const LiveLogSession*>{&feed.session, &scanned}) {
        LiveCombatStats stats;
        stats.refresh(*session);
        CHECK(stats.live()->firstCasts.empty());
        CHECK(stats.live()->emotes.empty());

        stats.selectPastPull(0, {});
        const auto view = waitShown(stats);
        REQUIRE(view->firstCasts.contains(88888));
        CHECK(view->firstCasts.at(88888).time_ms == 5000);
        REQUIRE(view->emotes.size() == 1);
        CHECK(view->emotes[0].timestamp_ms == 7000);
        CHECK(view->names.guidToName.at("Creature-0-1-1-1-99999-0001") == "Replay Boss");
        CHECK(view->nameViews.at("Creature-0-1-1-1-99999-0001") == "Replay Boss");
    }
}

TEST_CASE("A key read in one go keeps its last events", "[livelog][mplus]") {
    // The ends of its segments are the lines' own places in the file, not
    // wherever the batch before happened to stop
    LiveFeed feed("awowlab_mplus_one_poll.txt");
    feed.append(challengeStartAt(0, 0, "Test Dungeon", 15));
    feed.append(damageAt(0, 10));
    feed.append(encounterStartAt(1, 0, 4001, "Dungeon Boss"));
    feed.append(damageAt(1, 30));
    feed.append(encounterEndAt(2, 0, 4001, "Dungeon Boss", 1));
    feed.append(damageAt(2, 30));
    feed.append(challengeEndAt(3, 0, 15));
    feed.poll();

    LiveCombatStats stats;
    stats.refresh(feed.session);
    const auto& pulls = stats.live()->log->pullHistory;
    const std::vector<std::pair<std::string, size_t>> expected = {
        {"Trash #1", 1}, {"Boss 1: Dungeon Boss", 1}, {"Trash #2", 1}, {"Overall - Test Dungeon", 3}};
    REQUIRE(pulls.size() == expected.size());
    for (size_t i = 0; i < pulls.size(); ++i) {
        INFO(pulls[i].label);
        CHECK(pulls[i].label == expected[i].first);
        CombatDataBundle data;
        LogNames names;
        readLogSegment(stats.live()->log->logPath, stats.live()->log->logStart_ms, pulls[i], {}, data, names);
        size_t hits = 0;
        for (const auto& [id, table] : data.actorMap) hits += table.damage_dealt_table.size();
        CHECK(hits == expected[i].second);
    }
}

TEST_CASE("The overlay's numbers are the replay's", "[livelog][same-numbers]") {
    std::ifstream in(std::string(TEST_FIXTURES) + "/combat/vexamus.txt", std::ios::binary);
    REQUIRE(in.good());
    const std::string content((std::istreambuf_iterator<char>(in)), {});

    // A few lines the fixture has none of: an Augmentation Evoker's share, a
    // kill by a spell with its death line, a shot into a shield
    std::string more;
    SECTION("as logged") {}
    SECTION("with rarer lines") {
        const std::string at = "7/4/2026 11:12:00.000-6  ";
        const std::string units = "Player-1-AAAA,\"One\",0x512,0x0,Creature-0-1-1-1-777-0001,\"Target\",0xa48,0x0,";
        const std::string advanced = "Creature-0-1-1-1-777-0001,0000000000000000,900,1000,0,0,0,0,0,0,1,0,0,0,1.0,2.0,2097,1.0,90,";
        const auto damage = [&](const char* kind, const char* numbers, const char* rest) {
            return at + kind + "," + units + "55,\"Bolt\",0x4," + advanced + numbers + "," + rest + "\n";
        };
        more += damage("SPELL_DAMAGE", "900,400,120,4,0,0,0", "1,nil,nil,ST");
        more += damage("SPELL_DAMAGE_SUPPORT", "90,40,-1,4,0,0,0", "1,nil,nil,Player-1-BBBB");
        more += at + "RANGE_MISSED," + units + "75,\"Auto Shot\",0x1,ABSORB,nil,250,300,nil,ST\n";
        more += at + "SPELL_INSTAKILL," + units + "56,\"Gone\",0x1,0\n";
        more += at + "UNIT_DIED,0000000000000000,nil,0x80000000,0x80000000,Creature-0-1-1-1-777-0001,\"Target\",0xa48,0x0,0\n";
        more += at + "UNIT_DISSIPATES,0000000000000000,nil,0x80000000,0x80000000,Creature-0-1-1-1-778-0001,\"Smoke\",0xa48,0x0,0\n";
    }
    const std::string text = content + more;

    // The replay
    tokenized_segment tokenizer;
    const auto lines = tokenizer.tokenize(text.data(), text.size());
    const auto extracted = OutputWriter::extractAllEvents(lines);
    const ActorMap actors = OutputWriter::buildActorMap(extracted);
    const auto owners = OutputWriter::buildSummonPetToOwnerMap(extracted);
    CombatDatabase replay;
    replay.loadFromActorMap(&actors, &owners);

    // The overlay
    const fs::path path = fs::temp_directory_path() / "awowlab_same_numbers.txt";
    std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
    PullSegment all;
    all.endByteOffset = text.size();
    CombatDataBundle data;
    LogNames names;
    readLogSegment(path, 0, all, {}, data, names);
    std::error_code ec;
    fs::remove(path, ec);
    CHECK(data.deathEvents.size() == extracted.deathEvents.size());
    CHECK(data.missedEvents.size() == extracted.missedEvents.size());
    CHECK(data.absorbEvents.size() == extracted.absorbEvents.size());
    CHECK(data.dispelEvents.size() == extracted.dispelInterruptEvents.size());
    CHECK(data.resurrectEvents.size() == extracted.resurrectEvents.size());
    const auto overlay = CombatView::make(std::make_shared<const LiveLogSession::Snapshot>(), all, std::move(data), names);

    const auto figures = [](const std::vector<ActorCombatStats>& actorsRanked) {
        std::map<std::string, int64_t> out;
        for (const auto& actor : actorsRanked) {
            if (actor.total_amount != 0) out[std::string(actor.actor_guid)] = actor.total_amount;
        }
        return out;
    };
    for (const auto metric : {CombatMetricType::DamageDealt, CombatMetricType::HealingDone}) {
        const auto expected = figures(replay.getRankedByActorWithPets(metric, INT32_MIN, INT32_MAX, 1000, false));
        CHECK(expected.size() > 4);
        CHECK(figures(overlay->combat.getRankedByActorWithPets(metric, INT32_MIN, INT32_MAX, 1000, false)) == expected);
    }
    CHECK(figures(overlay->combat.getRankedByDamageTaken(INT32_MIN, INT32_MAX, 1000)) ==
          figures(replay.getRankedByDamageTaken(INT32_MIN, INT32_MAX, 1000)));
}

TEST_CASE("Pull duration survives the midnight rollover", "[livelog][scan]") {
    // A pull running from 23:58 to 00:07 the next day must come out as
    // nine minutes, not negative. Time-of-day-only timestamps made the
    // end land "before" the start and every such pull showed "..." as
    // its duration.
    fs::path path = fs::temp_directory_path() / "awowlab_midnight_test_log.txt";
    {
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file << "7/29/2025 23:50:00.000-6  SPELL_DAMAGE,Player-11-0E960000,\"Someone\",0x514,0x0,"
                "Creature-0-1-1-1-231075-0000000001,\"Boss\",0xa48,0x0,466752,\"Spell\",0x4,"
                "Player-11-0E960000,0000000000000000,1000,1000,100,100,100,0,3,0,100,100,0,"
                "-491.04,-691.87,2409,3.8887,684,12345,15000,-1,4,0,0,0,nil,nil,nil,nil\n";
        file << "7/29/2025 23:58:00.000-6  ENCOUNTER_START,3009,\"Midnight Boss\",16,20,2769\n";
        file << "7/30/2025 0:03:00.000-6  SPELL_DAMAGE,Player-11-0E960000,\"Someone\",0x514,0x0,"
                "Creature-0-1-1-1-231075-0000000001,\"Boss\",0xa48,0x0,466752,\"Spell\",0x4,"
                "Player-11-0E960000,0000000000000000,1000,1000,100,100,100,0,3,0,100,100,0,"
                "-491.04,-691.87,2409,3.8887,684,12345,15000,-1,4,0,0,0,nil,nil,nil,nil\n";
        file << "7/30/2025 0:07:00.000-6  ENCOUNTER_END,3009,\"Midnight Boss\",16,20,1,540000\n";
    }

    LiveLogSession session;
    REQUIRE(session.attach(path, /*scanExisting=*/false));
    session.scanForSegments();

    const auto& pulls = session.getPullHistory();
    REQUIRE(pulls.size() == 1);
    // 23:58:00 -> 0:07:00 = 9 minutes. The scan anchors log start on
    // the first boundary event (filler lines are fast-rejected without
    // timestamp parsing), so the pull starts at relative zero.
    CHECK(pulls[0].getDurationMs() == 9 * 60 * 1000);
    CHECK(pulls[0].getDurationString() == "9:00");
    CHECK(pulls[0].startTime_ms == 0);
    CHECK(pulls[0].endTime_ms == 9 * 60 * 1000);

    std::error_code ec;
    fs::remove(path, ec);
}

// M+ RUN GROUPING - two runs of the same dungeon both survive in history,
// carry distinct run ids, and get group-header metadata backfilled.

// A COMBATANT_INFO line: guid, faction, 22 stats, spec id, talents
std::string combatantAt(int minute, int second, const char* guid, int specId) {
    char buf[240];
    snprintf(buf, sizeof(buf),
             "5/1/2025 20:%02d:%02d.100-6  COMBATANT_INFO,%s,0,"
             "100,100,100,100,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,%d,[]",
             minute, second, guid, specId);
    return buf;
}

TEST_CASE("Opening a log in the middle of a fight shows the whole fight", "[livelog][scan]") {
    // The overlay is often started during a pull. Whatever the moment, it has
    // to end up with what it would show had it watched from the start.
    const char* player = "Player-11-0E960000";
    std::vector<std::string> lines;
    SECTION("in a key") {
        lines = {challengeStartAt(0, 0, "Algethar Academy", 10), combatantAt(0, 0, player, 268),
                 damageAt(0, 20), damageAt(0, 25), damageAt(0, 50),
                 encounterStartAt(1, 0, 3001, "First"), combatantAt(1, 0, player, 268),
                 damageAt(1, 5), damageAt(1, 10), encounterEndAt(1, 30, 3001, "First", 1),
                 damageAt(2, 0), damageAt(2, 10),
                 encounterStartAt(3, 0, 3002, "Second"), combatantAt(3, 0, player, 268),
                 damageAt(3, 5), damageAt(3, 6), damageAt(3, 7)};
    }
    SECTION("in a key, ending on trash") {
        lines = {challengeStartAt(0, 0, "Algethar Academy", 10), combatantAt(0, 0, player, 268),
                 encounterStartAt(1, 0, 3001, "First"), damageAt(1, 5),
                 encounterEndAt(1, 30, 3001, "First", 0),
                 damageAt(2, 0), damageAt(2, 10), damageAt(2, 20)};
    }
    SECTION("in a raid") {
        lines = {encounterStartAt(1, 0, 3001, "First"), combatantAt(1, 0, player, 268),
                 damageAt(1, 5), damageAt(1, 10), encounterEndAt(1, 30, 3001, "First", 0),
                 encounterStartAt(3, 0, 3001, "First"), combatantAt(3, 0, player, 268),
                 damageAt(3, 5), damageAt(3, 6), damageAt(3, 7)};
    }
    std::string content;
    std::vector<size_t> cuts;
    for (const auto& line : lines) {
        cuts.push_back(content.size() + line.size() / 2);  // Mid-line
        content += line + "\n";
        cuts.push_back(content.size());
    }

    struct Shown {
        std::vector<std::string> pulls;
        std::string current;
        int32_t start;
        std::vector<std::tuple<int32_t, uint32_t, uint64_t, uint32_t>> damage;
        std::unordered_map<std::string, uint16_t> specs;
        bool operator==(const Shown&) const = default;
    };
    auto shown = [](LiveLogSession& session) {
        const auto snapshot = *session.snapshot();
        Shown out;
        for (const auto& pull : snapshot.pullHistory) out.pulls.push_back(pull.label);
        out.current = snapshot.currentPull.label;
        out.start = snapshot.currentPull.startTime_ms;
        // A boss keeps the trash before it in the live data until the kill
        for (const auto& hit : damageRecords(session)) {
            if (std::get<0>(hit) >= out.start) out.damage.push_back(hit);
        }
        out.specs = session.names().guidToSpecId;
        return out;
    };

    LiveFeed whole("awowlab_join_whole.txt");
    whole.append(content);
    while (whole.poll()) {}
    const Shown expected = shown(whole.session);
    REQUIRE(expected.damage.size() == 3);
    REQUIRE(expected.specs.at(player) == 268);

    for (size_t cut : cuts) {
        INFO("opened after " << cut << " of " << content.size() << " bytes");
        const fs::path path = fs::temp_directory_path() / "awowlab_join_late.txt";
        std::ofstream(path, std::ios::binary | std::ios::trunc) << content.substr(0, cut);
        LiveLogSession late;
        REQUIRE(late.attach(path, /*scanExisting=*/true));
        while (late.poll()) {}
        std::ofstream(path, std::ios::binary | std::ios::app) << content.substr(cut);
        while (late.poll()) {}
        const Shown got = shown(late);
        CHECK(got.pulls == expected.pulls);
        CHECK(got.current == expected.current);
        CHECK(got.start == expected.start);
        CHECK(got.damage == expected.damage);
        CHECK(got.specs == expected.specs);
        late.detach();
        std::error_code ec;
        fs::remove(path, ec);
    }
}

TEST_CASE("A long pull is read in pieces without losing a line", "[livelog][poll]") {
    LiveFeed feed("awowlab_poll_pieces.txt");
    std::string content;
    size_t count = 0;
    while (content.size() < 20 * 1024 * 1024) {
        content += damageAt(static_cast<int>(count / 60 % 60), static_cast<int>(count % 60)) + "\n";
        ++count;
    }
    feed.append(content);
    int polls = 0;
    while (feed.poll()) ++polls;
    CHECK(polls > 1);
    CHECK(feed.session.getLastParsedOffset() == content.size());
    CHECK(damageRecords(feed.session).size() == count);
}

TEST_CASE("Two M+ runs of the same dungeon both persist and group", "[livelog][grouping]") {
    LiveFeed feed("awowlab_mplus_grouping.txt");

    // --- Run 1: +10 Algethar, one boss, then finish the key ---
    feed.append(challengeStartAt(0, 0, "Algethar Academy", 10));
    feed.append(damageAt(0, 5));                              // trash
    feed.poll();
    feed.append(encounterStartAt(1, 0, 3001, "Echo of Doragosa"));
    feed.append(encounterEndAt(3, 0, 3001, "Echo of Doragosa", 1));
    feed.poll();
    feed.append(challengeEndAt(4, 0, 10));
    feed.poll();

    // --- Run 2: +12 Algethar, wipes on the first boss, key abandoned ---
    feed.append(challengeStartAt(10, 0, "Algethar Academy", 12));
    feed.append(damageAt(10, 5));                             // trash
    feed.poll();
    feed.append(encounterStartAt(11, 0, 3001, "Echo of Doragosa"));
    feed.append(encounterEndAt(12, 30, 3001, "Echo of Doragosa", 0));  // wipe
    feed.poll();
    feed.append(challengeEndAt(13, 0, 12));
    feed.poll();

    const auto& pulls = feed.session.getPullHistory();

    // Both runs still present - the second CHALLENGE_MODE_START must NOT
    // have wiped run 1 (the bug this fixes).
    std::set<uint32_t> runIds;
    int overalls = 0;
    for (const auto& p : pulls) {
        if (p.inMythicPlus) runIds.insert(p.dungeonRunId);
        if (p.segmentType == PullSegmentType::DungeonOverall) ++overalls;
    }
    REQUIRE(runIds.size() == 2);          // two distinct runs
    CHECK(overalls == 2);                  // one Overall per run

    // Every M+ segment carries its group header info and a backfilled
    // run end time (both runs are finished).
    for (const auto& p : pulls) {
        if (!p.inMythicPlus) continue;
        CHECK(p.dungeonName == "Algethar Academy");
        CHECK(p.dungeonEndTime_ms > p.dungeonStartTime_ms);
    }

    // The two runs carry their respective keystone levels.
    std::set<uint32_t> keys;
    for (const auto& p : pulls) if (p.inMythicPlus) keys.insert(p.keystoneLevel);
    CHECK(keys.count(10) == 1);
    CHECK(keys.count(12) == 1);
}

TEST_CASE("Abandoned keys (no combat) still show as groups", "[livelog][grouping]") {
    // WoW writes no combat for a key that's started then abandoned, so
    // back-to-back CHALLENGE_MODE_STARTs produce runs with zero segments.
    // Each should still leave a placeholder so it groups in the selector.
    LiveFeed feed("awowlab_empty_runs.txt");

    // A real run with a boss...
    feed.append(challengeStartAt(0, 0, "Algethar Academy", 10));
    feed.append(damageAt(0, 5));
    feed.poll();
    feed.append(encounterStartAt(1, 0, 3001, "Echo of Doragosa"));
    feed.append(encounterEndAt(3, 0, 3001, "Echo of Doragosa", 1));
    feed.poll();
    // ...then three instant restarts with no combat between them...
    feed.append(challengeStartAt(5, 0, "Algethar Academy", 10));
    feed.append(challengeStartAt(5, 30, "Algethar Academy", 10));
    feed.append(challengeStartAt(6, 0, "Algethar Academy", 10));
    feed.poll();
    // ...and a final real run so the last empty one is flushed at the next start.
    feed.append(damageAt(6, 30));
    feed.append(encounterStartAt(7, 0, 3001, "Echo of Doragosa"));
    feed.append(encounterEndAt(9, 0, 3001, "Echo of Doragosa", 1));
    feed.poll();

    const auto& pulls = feed.session.getPullHistory();

    std::set<uint32_t> runIds;
    int emptyRuns = 0;
    for (const auto& p : pulls) {
        if (p.inMythicPlus) runIds.insert(p.dungeonRunId);
        if (p.segmentType == PullSegmentType::EmptyRun) ++emptyRuns;
    }

    // Four key-starts: run 1 (boss) -> restart -> restart -> run 4 (boss).
    // The two middle restarts have no combat and become placeholders; the
    // first and last runs pull a boss. So four distinct runs, two empty.
    CHECK(runIds.size() == 4);
    CHECK(emptyRuns == 2);

    // Every empty placeholder still carries its group header so it renders
    // as a collapsible run, not an orphan row.
    for (const auto& p : pulls) {
        if (p.segmentType != PullSegmentType::EmptyRun) continue;
        CHECK(p.inMythicPlus);
        CHECK(p.dungeonName == "Algethar Academy");
    }

    // Every closed M+ run - with combat or empty - carries a run duration
    // (start-of-key to end-of-run), so all group headers show a time. Runs
    // 1-3 are closed by later starts; the last run (4) is still open here.
    for (const auto& p : pulls) {
        if (!p.inMythicPlus) continue;
        if (p.dungeonRunId == 4) continue;  // still-open final run
        CHECK(p.dungeonEndTime_ms > p.dungeonStartTime_ms);
    }
}

// DEFENSIVE TRACKING - buff applies are captured ONLY for the tracked spell
// ids, and the AuraDatabase then answers "active at death" the recap uses.

TEST_CASE("Tracked defensive auras are captured; untracked ones ignored", "[livelog][defensives]") {
    LiveFeed feed("awowlab_defensives.txt");
    const char* player = "Player-1-DEADBEEF";

    // Track spell 61336 (Survival Instincts). 22812 (Barkskin) is NOT tracked.
    feed.session.setTrackedDefensiveIds({61336});

    feed.append(damageAt(0, 0));                                   // anchor log start
    feed.append(auraAppliedAt(0, 5, 61336, "Survival Instincts", player));  // tracked
    feed.append(auraAppliedAt(0, 6, 22812, "Barkskin", player));            // untracked
    feed.append(auraRemovedAt(0, 9, 61336, "Survival Instincts", player));  // tracked
    feed.poll();

    const auto& auras = feed.session.data().auraEvents;
    // Only the two tracked-spell events (apply + remove) are stored.
    int tracked = 0, untracked = 0;
    for (const auto& a : auras) {
        if (a.spell_id == 61336) ++tracked;
        if (a.spell_id == 22812) ++untracked;
    }
    CHECK(tracked == 2);
    CHECK(untracked == 0);
}

TEST_CASE("AuraDatabase reports a tracked defensive active at death", "[livelog][defensives]") {
    LiveFeed feed("awowlab_defensives_active.txt");
    const char* player = "Player-1-DEADBEEF";
    feed.session.setTrackedDefensiveIds({61336});

    feed.append(damageAt(0, 0));
    feed.append(auraAppliedAt(0, 5, 61336, "Survival Instincts", player)); // pressed at 5s
    // No removal: still active when they die at 8s.
    feed.poll();

    // Build the AuraDatabase the way LiveCombatStats does and query it.
    AuraDatabase auraDb;
    auto copy = feed.session.data().auraEvents;
    auraDb.loadFromEvents(std::move(copy));

    auto instances = auraDb.getAllAurasOnTarget(player);
    bool activeAtDeath = false, pressedInWindow = false;
    int32_t deathT = ms(0, 8);
    for (const auto* inst : instances) {
        if (inst->spell_id != 61336) continue;
        if (inst->isActiveAt(deathT)) activeAtDeath = true;
        if (inst->applied_at_ms >= deathT - 10000 && inst->applied_at_ms <= deathT)
            pressedInWindow = true;
    }
    CHECK(activeAtDeath);
    CHECK(pressedInWindow);
}

TEST_CASE("Deleting or renaming away an old log does not make it active", "[livelog][watcher]") {
    const fs::path dir = fs::temp_directory_path() / "awowlab_watcher_test";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    const fs::path active = dir / "WoWCombatLog-050125_200000.txt";
    const fs::path old = dir / "WoWCombatLog-040125_200000.txt";
    const fs::path older = dir / "WoWCombatLog-030125_200000.txt";
    std::ofstream(old, std::ios::binary) << "old\n";
    std::ofstream(older, std::ios::binary) << "older\n";
    std::ofstream(active, std::ios::binary) << "active\n";

    std::mutex seenMutex;
    std::vector<fs::path> seen;
    {
        ActiveLogWatcher watcher;
        watcher.setWriteCallback([&](const fs::path& p) {
            std::lock_guard<std::mutex> lock(seenMutex);
            seen.push_back(p);
        });
        REQUIRE(watcher.start(dir));

        // Wait until a write to the active log has been seen `count` times.
        auto waitForWrites = [&](size_t count) {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (std::chrono::steady_clock::now() < deadline) {
                {
                    std::lock_guard<std::mutex> lock(seenMutex);
                    if (static_cast<size_t>(std::count(seen.begin(), seen.end(), active)) >= count) {
                        return true;
                    }
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            return false;
        };

        // The watch arms on its own thread; keep writing until one is seen,
        // so it is live before anything else changes.
        bool armed = false;
        for (int attempt = 0; attempt < 50 && !armed; ++attempt) {
            std::ofstream(active, std::ios::binary | std::ios::app) << "more\n";
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            std::lock_guard<std::mutex> lock(seenMutex);
            armed = std::find(seen.begin(), seen.end(), active) != seen.end();
        }
        REQUIRE(armed);
        const size_t writesBefore = [&] {
            std::lock_guard<std::mutex> lock(seenMutex);
            return static_cast<size_t>(std::count(seen.begin(), seen.end(), active));
        }();

        fs::remove(old);
        fs::rename(older, dir / "renamed.txt");
        // Changes arrive in order, so once this write is seen the delete
        // and the rename have been handled too.
        std::ofstream(active, std::ios::binary | std::ios::app) << "more\n";
        REQUIRE(waitForWrites(writesBefore + 1));
    }

    CHECK(std::find(seen.begin(), seen.end(), active) != seen.end());
    CHECK(std::find(seen.begin(), seen.end(), old) == seen.end());
    CHECK(std::find(seen.begin(), seen.end(), older) == seen.end());
    fs::remove_all(dir, ec);
}

TEST_CASE("Names can be stored from two threads at once", "[interner][threads]") {
    StringInterner interner;
    const auto name = [](int i) { return "Creature-0-1-1-1-" + std::to_string(i); };
    const auto work = [&](int from) {
        for (int i = from; i < from + 3000; ++i) {
            const auto id = interner.intern(name(i));
            if (interner.lookup(id) != name(i)) throw std::runtime_error("another name");
        }
    };
    auto one = std::async(std::launch::async, work, 0);
    auto two = std::async(std::launch::async, work, 1000);
    CHECK_NOTHROW(one.get());
    CHECK_NOTHROW(two.get());
    for (int i = 0; i < 4000; ++i) CHECK(interner.lookup(interner.find(name(i))) == name(i));
    CHECK(interner.size() == [&] { StringInterner other; for (int i = 0; i < 4000; ++i) other.intern(name(i)); return other.size(); }());
}
