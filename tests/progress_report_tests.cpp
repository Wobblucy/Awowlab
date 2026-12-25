#include "Core/Progress/AssignedHits.h"
#include "Core/Progress/ProgressReader.h"
#include "Database/OutputWriter.h"
#include "Encounter/EncounterScanner.h"
#include "Txttokenizer/Txttokenizer.h"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <random>
#include <string>
#include <thread>

// The progress report: a pull in short from its log lines, the search for
// pulls in a log, and who stands out over many pulls. All made up.

using namespace progress;

namespace {

constexpr const char* kBoss = "Creature-0-3017-3004-10881-260474-0002519EA4";
constexpr uint32_t kEncounter = 9001;
constexpr uint32_t kMythic = 16;
constexpr uint32_t kFire = 5001, kPool = 5002, kDoom = 5003, kCleave = 5004, kAimed = 5005, kPhaseTwo = 5010;

std::string guid(int player) { return std::format("Player-1-{:08X}", player); }
std::string name(int player) { return std::format("Someone{}-Realm", player); }
// The first player writes the log
std::string flags(int player) { return player == 1 ? "0x511" : "0x514"; }

// A log's text, line by line
struct Log {
    std::string text;
    int64_t base = 0;            // ms after midnight, 15 October 2026

    void line(int64_t ms, const std::string& rest) {
        const int64_t t = base + ms;
        text += std::format("10/{:02}/2026 {:02}:{:02}:{:02}.{:03}-6  {}\r\n", 15 + t / 86400000, t / 3600000 % 24,
                            t / 60000 % 60, t / 1000 % 60, t % 1000, rest);
    }
    void start(int64_t ms, uint32_t encounter = kEncounter, uint32_t difficulty = kMythic) {
        line(ms, std::format("ENCOUNTER_START,{},\"Someone, the Loud\",{},20,3004", encounter, difficulty));
    }
    void end(int64_t ms, bool kill = false, uint32_t encounter = kEncounter, uint32_t difficulty = kMythic) {
        line(ms, std::format("ENCOUNTER_END,{},\"Someone, the Loud\",{},20,{},{}", encounter, difficulty, kill ? 1 : 0, ms));
    }
    void player(int64_t ms, int who, int spec) {
        line(ms, std::format("COMBATANT_INFO,{},1,1,1,1,0,0,0,{},[(1,2,3)],(0,0),[],[]", guid(who), spec));
    }
    static std::string advanced(const std::string& about, int64_t health, int64_t most) {
        return std::format("{},0000000000000000,{},{},1,1,1,0,0,0,1,1,0,1.0,2.0,1,3.0,80,0", about, health, most);
    }
    void hit(int64_t ms, int who, uint32_t spell, const std::string& spellName, bool killing = false,
             const std::string& source = kBoss, const std::string& sourceFlags = "0x10a48") {
        line(ms, std::format("SPELL_DAMAGE,{},\"Boss\",{},0x0,{},\"{}\",{},0x0,{},\"{}\",0x4,{},100,100,{},4,0,0,0,nil,nil,nil", source,
                             sourceFlags, guid(who), name(who), flags(who), spell, spellName, advanced(guid(who), 10, 100),
                             killing ? 5 : -1));
    }
    void hitBoss(int64_t ms, int who, uint32_t spell, int64_t health, int64_t most) {
        line(ms, std::format("SPELL_DAMAGE,{},\"{}\",{},0x0,{},\"Boss\",0x10a48,0x0,{},\"Own\",0x4,{},100,100,-1,4,0,0,0,nil,nil,nil",
                             guid(who), name(who), flags(who), kBoss, spell, advanced(kBoss, health, most)));
    }
    void died(int64_t ms, int who, bool feigned = false) {
        line(ms, std::format("UNIT_DIED,0000000000000000,nil,0x80000000,0x80000000,{},\"{}\",{},0x0,{}", guid(who), name(who), flags(who),
                             feigned ? 1 : 0));
    }
    void bossCast(int64_t ms, uint32_t spell, const std::string& spellName) {
        line(ms, std::format("SPELL_CAST_SUCCESS,{},\"Boss\",0x10a48,0x0,0000000000000000,nil,0x80000000,0x80000000,{},\"{}\",0x1,{}", kBoss,
                             spell, spellName, advanced(kBoss, 50, 100)));
    }
};

const PlayerFacts& who(const PullFacts& pull, int player) {
    const auto it = std::ranges::find(pull.players, guid(player), &PlayerFacts::guid);
    REQUIRE(it != pull.players.end());
    return *it;
}
int hitsOf(const PlayerFacts& player, uint32_t spell) {
    int count = 0;
    for (const SpellHits& h : player.hits) {
        for (const HitRun& run : h.runs) count += h.spellId == spell ? static_cast<int>(run.hits) : 0;
    }
    return count;
}

// A pull made directly: ten players, the first two tanks
PullFacts pullAt(int64_t startedAtMs, int32_t durationMs = 300000) {
    PullFacts pull;
    pull.encounterId = kEncounter;
    pull.difficulty = kMythic;
    pull.startedAtMs = startedAtMs;
    pull.durationMs = durationMs;
    for (int i = 1; i <= 10; ++i) {
        PlayerFacts p;
        p.guid = guid(i);
        p.name = name(i);
        p.specId = i == 1 ? 73 : (i == 2 ? 250 : 62);
        p.alive = {{0, durationMs}};
        pull.players.push_back(std::move(p));
    }
    pull.units = {{260474, 1000, 400}};
    return pull;
}
void addHits(PullFacts& pull, int player, uint32_t spell, const std::string& spellName, std::vector<int32_t> times, uint8_t wide = 10) {
    SpellHits hits{spell, {}};
    for (const int32_t ms : times) hits.runs.push_back({ms, ms, 1});
    pull.players[static_cast<size_t>(player - 1)].hits.push_back(std::move(hits));
    if (!pull.spell(spell)) pull.spells.push_back({spell, spellName, 1, wide});
}
std::vector<int32_t> every(int32_t step, int32_t end) {
    std::vector<int32_t> out;
    for (int32_t ms = step; ms < end; ms += step) out.push_back(ms);
    return out;
}

// Somewhere in the pull, another place each time: at the same moment every
// pull it would be an assignment
int32_t anywhere(int n, int player) { return 10000 + (n * 48271 + player * 7919 + n * n * 911) % 250000; }

EncounterNorm norms() {
    EncounterNorm norm;
    norm.kills = 15;
    norm.lengthSec = 300;
    norm.spells[kFire] = {0.03f, 0.0f, 0.4f, 0.05f};                       // to stay out of
    norm.spells[kPool] = {0.9f, 0.9f, 1.0f, 0.1f, false, {{1, {2.0f, 4.0f, 6.0f}}}};
    norm.spells[kDoom] = {0.1f, 0.1f, 0.1f, 1.0f};                         // the raid failed something
    norm.spells[kCleave] = {0.02f, 0.9f, 1.0f, 0.05f};                     // the tanks' own
    norm.spells[kAimed] = {0.2f, 0.0f, 1.0f, 0.05f};                       // someone gets it in every kill
    norm.phases.push_back({2, MarkKind::Cast, kPhaseTwo, 1000, false});
    norm.stages[1] = {1, false};
    norm.stages[2] = {1, true};
    return norm;
}
const Mechanic* find(const std::vector<Mechanic>& list, uint32_t spell) {
    const auto it = std::ranges::find_if(list, [&](const Mechanic& m) { return std::ranges::contains(m.spells, spell); });
    return it == list.end() ? nullptr : &*it;
}
const PlayerRow& row(const ProgressReport& report, int player) {
    const auto it = std::ranges::find(report.players, guid(player), &PlayerRow::guid);
    REQUIRE(it != report.players.end());
    return *it;
}
const Cell& cell(const ProgressReport& report, int player, uint32_t spell) {
    const Mechanic* m = find(report.mechanics, spell);
    REQUIRE(m);
    return row(report, player).cells[static_cast<size_t>(m - report.mechanics.data())];
}

struct TempFolder {
    std::filesystem::path path;
    TempFolder() {
        path = std::filesystem::temp_directory_path() /
               ("awowlab_progress_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(path);
    }
    ~TempFolder() {
        std::error_code error;
        std::filesystem::remove_all(path, error);
    }
};
void write(const std::filesystem::path& path, const std::string& text) {
    std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
}

// Three pulls of the boss, a dungeon boss, and a pull cut off by a crash
Log night() {
    Log log;
    log.base = 20LL * 3600 * 1000;
    log.line(0, "COMBAT_LOG_VERSION,22,ADVANCED_LOG_ENABLED,1,BUILD_VERSION,12.1.5,PROJECT_ID,1");
    for (int n = 0; n < 3; ++n) {
        const int64_t at = 60000 + n * 300000;
        log.start(at);
        for (int p = 1; p <= 4; ++p) log.player(at, p, 62);
        log.hit(at + 5000 + n, 2, kFire, "Fire");
        log.hitBoss(at + 119000, 1, 111, 500, 1000);
        log.end(at + 120000, n == 2);
    }
    log.start(1000000, 77, 8);
    log.hit(1001000, 2, kFire, "Fire");
    log.end(1020000, true, 77, 8);
    log.start(1100000);
    log.hit(1101000, 2, kFire, "Fire");
    return log;
}

}  // namespace

TEST_CASE("a pull in short: who was hit by what, and who died to what", "[progress]") {
    Log log;
    for (int p = 1; p <= 5; ++p) log.player(0, p, p == 1 ? 73 : 62);
    log.hit(1000, 2, kFire, "Fire");
    log.hit(2000, 2, kFire, "Fire");       // the same stay
    log.hit(9000, 2, kFire, "Fire");       // again
    log.line(9500, std::format("SPELL_MISSED,{},\"Boss\",0x10a48,0x0,{},\"{}\",0x514,0x0,{},\"Fire\",0x4,ABSORB,nil,500,500,nil", kBoss, guid(3), name(3), kFire));
    log.line(9600, std::format("SPELL_MISSED,{},\"Boss\",0x10a48,0x0,{},\"{}\",0x514,0x0,{},\"Fire\",0x4,DODGE,nil", kBoss, guid(4), name(4), kFire));
    log.hitBoss(9700, 1, 111, 900, 1000);
    log.line(9800, std::format("SPELL_CAST_SUCCESS,{},\"{}\",0x511,0x0,0000000000000000,nil,0x80000000,0x80000000,111,\"Own\",0x1", guid(1), name(1)));
    log.hit(20000, 3, kDoom, "Doom", true);
    log.died(20010, 3);
    log.died(21000, 4, true);              // a hunter playing dead
    log.hitBoss(30000, 1, 111, 420, 1000);
    const PullFacts pull = readPull(log.text);

    REQUIRE(pull.players.size() == 5);
    CHECK(pull.durationMs == 30000);
    CHECK(who(pull, 1).specId == 73);
    CHECK(who(pull, 2).name == name(2));
    CHECK(hitsOf(who(pull, 2), kFire) == 3);
    REQUIRE(who(pull, 2).hits.size() == 1);
    CHECK(who(pull, 2).hits[0].runs.size() == 2);
    CHECK(hitsOf(who(pull, 3), kFire) == 1);   // a shield took it, but it hit
    CHECK(hitsOf(who(pull, 4), kFire) == 0);   // dodged
    REQUIRE(pull.deaths.size() == 1);
    CHECK(pull.players[pull.deaths[0].player].guid == guid(3));
    CHECK(pull.deaths[0].spellId == kDoom);
    CHECK(who(pull, 3).aliveAt(15000));
    CHECK_FALSE(who(pull, 3).aliveAt(25000));
    CHECK(who(pull, 4).aliveAt(25000));
    REQUIRE(pull.units.size() == 1);
    CHECK(pull.units[0].npcId == 260474);
    CHECK(pull.units[0].health == 420);
    REQUIRE(pull.self >= 0);
    CHECK(pull.players[static_cast<size_t>(pull.self)].guid == guid(1));
}

TEST_CASE("a mind controlled player's own spells aren't the boss's", "[progress]") {
    Log log;
    for (int p = 1; p <= 4; ++p) log.player(0, p, 62);
    log.hitBoss(1000, 2, 222, 900, 1000);
    // Their pet, still theirs, and the player as an enemy's creature
    log.hit(2000, 3, 223, "Bite", false, "Creature-0-3017-3004-10881-61029-0002519EA5", "0x2148");
    log.hit(3000, 3, 222, "Plague", false, "Creature-0-3017-3004-10881-61030-0002519EA5", "0xa28");
    log.hit(4000, 3, kFire, "Fire");
    const PullFacts pull = readPull(log.text);
    CHECK_FALSE(pull.spell(223));
    REQUIRE(pull.spell(222));
    CHECK(pull.spell(222)->raidToo);
    REQUIRE(pull.spell(kFire));
    CHECK_FALSE(pull.spell(kFire)->raidToo);

    std::vector<PullFacts> pulls;
    for (int n = 0; n < 6; ++n) {
        pulls.push_back(pullAt(n * 600000));
        addHits(pulls.back(), 3, 222, "Plague", {1000});
        pulls.back().spells.back().raidToo = true;
    }
    const EncounterNorm norm = norms();
    CHECK_FALSE(find(build(pulls, &norm).mechanics, 222));
    CHECK_FALSE(find(build(pulls, nullptr).mechanics, 222));
}

TEST_CASE("a pull is kept and read back the same, and damage is noticed", "[progress]") {
    Log log;
    for (int p = 1; p <= 5; ++p) log.player(0, p, 62);
    for (int i = 0; i < 40; ++i) log.hit(1000 + i * 1700, 1 + i % 5, i % 3 ? kFire : kPool, i % 3 ? "Fire" : "Pool");
    log.bossCast(30000, kPhaseTwo, "Rise");
    log.hitBoss(40000, 1, 111, 420, 1000);
    log.hit(70000, 3, kDoom, "Doom", true);
    log.died(70000, 3);
    PullFacts pull = readPull(log.text);
    pull.encounterId = kEncounter;
    pull.difficulty = kMythic;
    pull.kill = true;
    pull.players[0].casts = {{740, {1000, 200000}}};
    pull.players[0].often = {585, 2061};

    const std::string bytes = pack(pull);
    PullFacts back;
    REQUIRE(unpack(bytes, back));
    CHECK(pack(back) == bytes);
    CHECK(back.kill);
    CHECK(back.self == pull.self);
    CHECK(back.startedAtMs == pull.startedAtMs);
    CHECK(back.players.size() == 5);
    CHECK(hitsOf(who(back, 2), kFire) == hitsOf(who(pull, 2), kFire));
    CHECK(back.deaths.size() == 1);
    CHECK(back.marks.size() == pull.marks.size());
    CHECK(back.players[0].casts[0].atMs == pull.players[0].casts[0].atMs);
    CHECK(back.players[0].often == pull.players[0].often);
    for (size_t cut = 0; cut < bytes.size(); ++cut) {
        PullFacts damaged;
        CHECK_FALSE(unpack(std::string_view(bytes).substr(0, cut), damaged));
    }
}

TEST_CASE("pulls are found in a log, and only what is new is read again", "[progress]") {
    TempFolder folder;
    const std::filesystem::path path = folder.path / "WoWCombatLog-101526_200000.txt";
    Log log = night();
    write(path, log.text);
    const std::atomic<bool> stop{false};
    std::atomic<uint64_t> done{0};

    const auto found = searchLog(path, nullptr, stop, done);
    REQUIRE(found);
    CHECK(done == log.text.size());
    REQUIRE(found->pulls.size() == 3);   // not the dungeon's, nor the one without an end
    CHECK(found->pulls[0].name == "Someone, the Loud");
    CHECK(found->pulls[0].startMs == 60000);
    CHECK(found->pulls[0].durationMs == 120000);
    CHECK_FALSE(found->pulls[0].kill);
    CHECK(found->pulls[2].kill);
    CHECK(found->pulls[1].startedAtMs - found->pulls[0].startedAtMs == 300000);

    SECTION("the open pull's end comes later") {
        log.end(1160000);
        write(path, log.text);
        done = 0;
        const auto more = searchLog(path, &*found, stop, done);
        REQUIRE(more);
        REQUIRE(more->pulls.size() == 4);
        CHECK(more->pulls[3].startMs == 1100000);
        // The same as reading it all
        done = 0;
        const auto whole = searchLog(path, nullptr, stop, done);
        REQUIRE(whole);
        REQUIRE(whole->pulls.size() == 4);
        for (size_t i = 0; i < 4; ++i) {
            CHECK(whole->pulls[i].startByte == more->pulls[i].startByte);
            CHECK(whole->pulls[i].endByte == more->pulls[i].endByte);
        }
    }
    SECTION("another log under the same name starts over") {
        Log other;
        other.base = 22LL * 3600 * 1000;
        other.line(0, "COMBAT_LOG_VERSION,22,ADVANCED_LOG_ENABLED,1,BUILD_VERSION,12.1.5,PROJECT_ID,1");
        other.start(1000);
        other.player(1000, 1, 62);
        other.end(90000);
        while (other.text.size() < log.text.size()) other.line(100000, "ZONE_CHANGE,1,\"Somewhere\",0");
        write(path, other.text);
        done = 0;
        const auto fresh = searchLog(path, &*found, stop, done);
        REQUIRE(fresh);
        CHECK(fresh->pulls.size() == 1);
    }
    SECTION("a pull read once is kept when its log goes") {
        const std::filesystem::path cache = folder.path / "cache";
        CHECK_FALSE(isKept(found->pulls[1], cache));
        const auto pull = loadPull(*found, found->pulls[1], cache);
        REQUIRE(pull);
        CHECK(pull->players.size() == 4);
        CHECK(hitsOf(who(*pull, 2), kFire) == 1);
        CHECK(isKept(found->pulls[1], cache));
        std::filesystem::remove(path);
        const auto again = loadPull(*found, found->pulls[1], cache);
        REQUIRE(again);
        CHECK(pack(*again) == pack(*pull));
        CHECK_FALSE(loadPull(*found, found->pulls[2], cache));
    }
    SECTION("the list comes back as it was") {
        const std::filesystem::path list = folder.path / "logs.json";
        REQUIRE(saveLogList(list, {*found}));
        const std::vector<LogFile> back = loadLogList(list);
        REQUIRE(back.size() == 1);
        CHECK(back[0].path == found->path);
        CHECK(back[0].searchedTo == found->searchedTo);
        REQUIRE(back[0].pulls.size() == 3);
        CHECK(back[0].pulls[2].kill);
        CHECK(back[0].pulls[2].startByte == found->pulls[2].startByte);
        CHECK(back[0].pulls[2].name == found->pulls[2].name);
        write(list, "{\"version\":1,\"logs\":[{\"path\":3}]}");
        CHECK(loadLogList(list).empty());
        write(list, "not json");
        CHECK(loadLogList(list).empty());
    }
}

TEST_CASE("a moment in the report is the same moment in the replay", "[progress]") {
    TempFolder folder;
    const std::filesystem::path path = folder.path / "WoWCombatLog-101526_200000.txt";
    Log log = night();
    log.end(1160000);
    log.start(1200000);
    for (int p = 1; p <= 3; ++p) log.player(1200000, p, 62);
    log.died(1200012, 2);
    log.hit(1234567, 3, kDoom, "Doom", true);
    log.died(1234600, 3);
    log.end(1300000);
    write(path, log.text);
    const std::atomic<bool> stop{false};
    std::atomic<uint64_t> done{0};
    const auto found = searchLog(path, nullptr, stop, done);
    REQUIRE(found);
    REQUIRE(found->pulls.size() == 5);

    // The pulls the replay's own search finds, by the same start and lines
    size_t at = 0;
    for (const EncounterSegment& segment : EncounterScanner::scanForEncountersLightweight(log.text.data(), log.text.size())) {
        if (!isRaid(segment.difficultyId) || segment.encounterId != kEncounter) continue;
        REQUIRE(at < found->pulls.size());
        CHECK(segment.startTimestamp_ms == found->pulls[at].startMs);
        CHECK(segment.startByteOffset == found->pulls[at].startByte);
        ++at;
    }
    CHECK(at == 5);

    // The replay counts from the first event after the players' lines, which
    // real logs have within 50 ms
    const LoggedPull& last = found->pulls.back();
    const std::string_view text = std::string_view(log.text).substr(last.startByte, last.endByte - last.startByte);
    tokenized_segment tokenizer;
    const ExtractedData replay = OutputWriter::extractAllEvents(tokenizer.tokenize(text.data(), text.size()));
    const PullFacts pull = readPull(text);
    REQUIRE(replay.deathEvents.size() == 2);
    REQUIRE(pull.deaths.size() == 2);
    CHECK(pull.deaths[1].atMs == 34600);
    CHECK(replay.deathEvents[1].timestamp_ms == 34600 - 12);
}

TEST_CASE("the report is put together in the background, once per pull", "[progress]") {
    TempFolder folder;
    std::filesystem::create_directories(folder.path / "Logs" / "archive");
    const Log log = night();
    write(folder.path / "Logs" / "WoWCombatLog-101526_200000.txt", log.text);
    // The uploader's copy of the same night
    write(folder.path / "Logs" / "archive" / "Archive-WoWCombatLog-101526_200000.txt", log.text);
    write(folder.path / "Logs" / "Client.txt", log.text);

    ProgressReader reader(folder.path / "cache", folder.path / "none.json");
    reader.look({folder.path / "Logs"});
    reader.open(kEncounter, kMythic);
    ProgressReader::State state;
    for (int i = 0; i < 500; ++i) {
        state = reader.state();
        if (!state.looking && !state.reading && state.card && state.card->report.pulls.size() == 3) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    REQUIRE(state.bosses->size() == 1);
    CHECK(state.bosses->front().pulls == 3);
    CHECK(state.bosses->front().kills == 1);
    REQUIRE(state.card);
    CHECK(state.card->report.pulls.size() == 3);
    CHECK(state.card->places.size() == 3);
    CHECK(state.card->unreadable == 0);
    CHECK(findLogs({folder.path / "Logs"}).size() == 2);

    // The raid goes on: another pull in the log, found by looking again
    Log more = log;
    more.end(1160000);
    more.start(1200000);
    for (int p = 1; p <= 4; ++p) more.player(1200000, p, 62);
    more.hit(1210000, 1, kFire, "Fire");                // which tells the player's name
    more.hitBoss(1319000, 1, 111, 300, 1000);
    more.end(1320000);
    write(folder.path / "Logs" / "WoWCombatLog-101526_200000.txt", more.text);
    reader.look({folder.path / "Logs"});
    for (int i = 0; i < 500; ++i) {
        state = reader.state();
        if (!state.looking && !state.reading && state.card && state.card->report.pulls.size() == 4) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    REQUIRE(state.card);
    CHECK(state.card->report.pulls.size() == 4);
    CHECK(state.bosses->front().pulls == 5);          // with the one a crash cut off, now short
    CHECK_FALSE(state.card->fromNote);

    // The raid's note is kept, also for the next time the app runs
    const std::string note = std::format("EncounterID:{};Difficulty:Mythic\ntime:30;ph:1;tag:{};spellid:740;\n", kEncounter, name(1));
    const auto waitFor = [](const ProgressReader& from, int notes) {
        for (int i = 0; i < 500; ++i) {
            const ProgressReader::State s = from.state();
            if (!s.reading && s.card && (s.card->fromNote ? s.card->plan.notes : 0) == notes) return s.card;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return std::shared_ptr<const Card>();
    };
    reader.setNote(kEncounter, kMythic, note);
    std::shared_ptr<const Card> card = waitFor(reader, 1);
    REQUIRE(card);
    CHECK(card->plan.list.size() == 1);
    CHECK(card->report.pulls.size() == 4);
    reader.setNote(kEncounter, 15, note);             // another difficulty has its own
    {
        ProgressReader again(folder.path / "cache", folder.path / "none.json");
        again.open(kEncounter, kMythic);
        CHECK(waitFor(again, 1));
    }
    // The next one doesn't push it out, and taking that away brings it back
    reader.setNote(kEncounter, kMythic, note);
    const std::string next = std::format("EncounterID:{};Difficulty:Mythic\ntime:50;ph:1;tag:{};spellid:740;\n", kEncounter, name(1));
    reader.setNote(kEncounter, kMythic, next);
    card = waitFor(reader, 2);
    REQUIRE(card);
    REQUIRE(card->plan.list.size() == 1);
    CHECK(card->plan.list[0].atMs == 50000);
    CHECK(card->plan.list[0].wasAtMs == 30000);
    reader.setNote(kEncounter, kMythic, "");
    card = waitFor(reader, 1);
    REQUIRE(card);
    CHECK(card->plan.list[0].atMs == 30000);
    reader.setNote(kEncounter, kMythic, "");
    CHECK(waitFor(reader, 0));
}

// --- The raid's note --------------------------------------------------------------

TEST_CASE("a raid note is read as the add-on reads it", "[progress]") {
    const std::vector<RaidNote> notes = readNotes(
        "time:5;tag:Early;spellid:1;\n"                            // no boss yet
        "EncounterID:3429;Difficulty:Mythic;Name:The Coiled Altar\r\n"
        "time:124.99;ph:1;bossSpell:1299684;tag:Anna;spellid:51052;\r\n"
        "ph:2.5; tag:Bert Carla-Realm ;time:7 ;spellid:740;dur:8;TTS:Now;\r\n"
        "\r\n"
        "time:-6;ph:3;tag:everyone;text:Potion: now;\r\n"
        "time:40;ph:2;tag:Anna;\r\n"                              // nothing to do
        "time:40;ph:2;spellid:740;\r\n"                           // nobody to do it
        "just some words\n"
        "EncounterID:3420\n"
        "time:10;tag:healer;spellid:740\n"
        "EncounterID:3497;Name:Nothing in it\n"
        "EncounterID:3429;Difficulty:Mythic\n"
        "time:3;tag:Dora;spellid:62618;");
    REQUIRE(notes.size() == 2);
    const RaidNote& altar = notes[0];
    CHECK(altar.encounterId == 3429);
    CHECK(altar.difficulty == 16);
    CHECK(altar.name == "The Coiled Altar");
    REQUIRE(altar.lines.size() == 4);                              // with the second part of the same boss
    CHECK(altar.lines[0].atMs == 124990);
    CHECK(altar.lines[0].bossSpellId == 1299684);
    CHECK(altar.lines[0].spellId == 51052);
    CHECK(altar.lines[1].phase == 2.5f);
    CHECK(altar.lines[1].atMs == 7000);
    CHECK(altar.lines[1].who == std::vector<std::string>{"Bert", "Carla-Realm"});
    CHECK(altar.lines[2].spellId == 0);
    CHECK(altar.lines[2].phase == 1.0f);                           // before the pull is before the first phase
    CHECK(altar.lines[3].who == std::vector<std::string>{"Dora"});
    CHECK(notes[1].difficulty == 0);
    CHECK(notes[1].lines[0].phase == 1.0f);
    CHECK(readNotes("").empty());
    CHECK(readNotes("{time:0:10} Anna {spell:740}").empty());
    // What is kept is read the same again
    const std::vector<RaidNote> kept = readNotes(altar.text);
    REQUIRE(kept.size() == 1);
    CHECK(kept[0].lines.size() == 4);

    const std::string written = writeNote(altar);
    CHECK(written.starts_with("EncounterID:3429;Difficulty:Mythic;Name:The Coiled Altar\ntime:125;ph:1;tag:Anna;spellid:51052;bossSpell:1299684;\n"
                              "time:7;ph:2.5;tag:Bert Carla-Realm;spellid:740;\n"));
    const std::vector<RaidNote> again = readNotes(written);
    REQUIRE(again.size() == 1);
    CHECK(again[0].lines.size() == 3);

    const std::vector<DatedNote> history = readHistory(writeHistory({{1000, altar}, {5000, notes[1]}, {kPastedAnytime, altar}}));
    REQUIRE(history.size() == 3);
    CHECK(history[0].pastedAtMs == 1000);
    CHECK(history[0].note.lines.size() == 4);
    CHECK(history[1].pastedAtMs == 5000);
    CHECK(history[1].note.encounterId == 3420);
    CHECK(history[2].note.text == altar.text);
    REQUIRE(readHistory(altar.text).size() == 1);
    CHECK(readHistory(altar.text)[0].pastedAtMs == kPastedAnytime);
    CHECK(readHistory("").empty());
}

TEST_CASE("a note's words find the players they mean", "[progress]") {
    CHECK(isFor("anna", "Anna-Realm", 62));
    CHECK(isFor("ANNA-realm", "Anna-Realm", 62));
    CHECK(isFor("Anna-Elsewhere", "Anna", 62));                    // the report's names have no realm
    CHECK_FALSE(isFor("Ann", "Anna", 62));
    CHECK(isFor("\xC3\xA9lise", "\xC3\x89lise", 62));             // élise, Élise
    CHECK(isFor("\xD1\x8F\xD0\xBD\xD0\xB0", "\xD0\xAF\xD0\xBD\xD0\xB0", 62));   // яна, Яна
    CHECK(isFor("everyone", "Anna", 0));
    CHECK(isFor("Healer", "Anna", 65));
    CHECK(isFor("tank", "Anna", 73));
    CHECK(isFor("damager", "Anna", 62));
    CHECK_FALSE(isFor("healer", "Anna", 62));
    CHECK(isFor("melee", "Anna", 65));
    CHECK(isFor("ranged", "Anna", 62));
    CHECK(isFor("8", "Anna", 62));                                 // mages
    CHECK(isFor("62", "Anna", 62));                                // arcane
    CHECK_FALSE(isFor("63", "Anna", 62));
    CHECK(isGroupWord("Everyone"));
    CHECK(isGroupWord("257"));
    CHECK_FALSE(isGroupWord("Anna"));
    CHECK(isRaidGroup("group3"));
    CHECK_FALSE(isRaidGroup("group9"));
}

TEST_CASE("a note's phases are found without touching our own", "[progress]") {
    // Phase two at 100 s, one of the boss's casts every 20 s from there
    std::vector<PullFacts> pulls;
    for (int n = 0; n < 8; ++n) {
        PullFacts pull = pullAt(n * 600000LL);
        const int32_t two = 90000 + n * 3000;
        pull.marks = {{MarkKind::Cast, kFire, {two + 14000, two + 34000, two + 54000}},
                      {MarkKind::Cast, kPool, {two + 25000}},
                      {MarkKind::Cast, kPhaseTwo, {two}},
                      {MarkKind::Gained, kDoom, {1000, 60000, 61000, 120000}}};
        pulls.push_back(std::move(pull));
    }
    std::vector<const PullFacts*> all;
    for (const PullFacts& p : pulls) all.push_back(&p);
    const auto startOf = [](const NoteStarts& starts, float phase) {
        for (const auto& [number, ms] : starts) {
            if (number == phase) return ms;
        }
        return -1;
    };
    EncounterNorm norm = norms();
    norm.stages = {{1, {1, false}}, {2, {1, true}}, {3, {2, false}}};
    norm.phases = {{2, MarkKind::Cast, kPhaseTwo, 1000, false}};
    const std::vector<PhaseSpan> ours = phasesOf(pulls[0], &norm);
    RaidNote note;
    const auto line = [&](float phase, int32_t ms, uint32_t boss) { note.lines.push_back({phase, ms, {"healer"}, 740, boss}); };

    // As the norm says, here 5 s after the cast
    norm.notePhases = {{2.5f, MarkKind::Cast, kPhaseTwo, 5000}, {3.0f, MarkKind::Cast, kFire, 0, 2}};
    std::vector<NoteStarts> starts = placePhases(note, all, &norm);
    CHECK(startOf(starts[0], 1.0f) == 0);
    CHECK(startOf(starts[0], 2.5f) == 95000);
    CHECK(startOf(starts[0], 3.0f) == 124000);                     // the second time
    CHECK(startOf(starts[7], 2.5f) == 116000);
    CHECK(ours.size() == phasesOf(pulls[0], &norm).size());

    // Lines meant three seconds before the boss's cast are the plan, not another way to count
    line(2.5f, 6000, kFire);
    line(2.5f, 17000, kPool);
    line(2.5f, 26000, kFire);
    CHECK(startOf(placePhases(note, all, &norm)[0], 2.5f) == 95000);

    // Every time starts the next one; two at once are one, and the pull's start is none
    norm.notePhases = {{0.0f, MarkKind::Gained, kDoom}};
    starts = placePhases({}, all, &norm);
    CHECK(startOf(starts[0], 2.0f) == 60000);
    CHECK(startOf(starts[0], 3.0f) == 120000);
    CHECK(startOf(starts[0], 4.0f) == -1);

    // Nobody looked at this boss: the note's boss casts say where it counts from
    norm.notePhases.clear();
    note.lines.clear();
    line(2.0f, 10000, kFire);
    line(2.0f, 21000, kPool);
    line(2.0f, 30000, kFire);
    starts = placePhases(note, all, &norm);
    CHECK(startOf(starts[0], 2.0f) == 94000);
    CHECK(startOf(starts[5], 2.0f) == 109000);
    // Without them it is counted as raiders do: 1.5 is the intermission after the first stage
    note.lines.clear();
    line(1.5f, 10000, 0);
    line(4.0f, 10000, 0);
    starts = placePhases(note, all, &norm);
    CHECK(startOf(starts[0], 1.5f) == 91000);
    CHECK(startOf(starts[0], 4.0f) == -1);
    // Where notes only count from the pull there is no second phase
    norm.noteSinglePhase = true;
    CHECK(startOf(placePhases(note, all, &norm)[0], 1.5f) == -1);
}

TEST_CASE("cooldowns are held to the note", "[progress]") {
    constexpr uint32_t kHymn = 64843, kZone = 51052, kCry = 97462, kFlash = 2061;
    const auto cast = [](PullFacts& pull, int player, uint32_t spell, std::vector<int32_t> times) {
        pull.players[static_cast<size_t>(player - 1)].casts.push_back({spell, std::move(times)});
    };
    std::vector<PullFacts> pulls;
    for (int n = 0; n < 60; ++n) {
        PullFacts pull = pullAt(n * 600000LL, n % 10 == 9 ? 100000 : 300000);
        for (int p = 3; p <= 7; ++p) cast(pull, p, kHymn, {60000 + p * 100, n % 12 == 0 ? 170000 : 151000});
        // Forgets it every other time; one is late, one early
        cast(pull, 8, kZone, n % 2 ? std::vector<int32_t>{61500} : (n == 0 ? std::vector<int32_t>{75000} : n == 2 ? std::vector<int32_t>{41000} : std::vector<int32_t>{200000}));
        // Learned it
        cast(pull, 9, kCry, n < 25 ? std::vector<int32_t>{} : std::vector<int32_t>{59000});
        if (n < 25) pull.players[8].casts.back().atMs = {250000};
        pull.players[9].often = {kFlash};
        if (n == 5) pull.players[2].alive = {{0, 40000}};
        if (n == 5) pull.players[2].casts.clear();
        if (n == 6) pull.players[2].specId = 63;                   // another spec, without that spell
        if (n == 6) std::erase_if(pull.players[2].casts, [&](const SpellCasts& c) { return c.spellId == kHymn; });
        pulls.push_back(std::move(pull));
    }
    RaidNote note{kEncounter, kMythic, "", {}, ""};
    for (int p = 3; p <= 7; ++p) note.lines.push_back({1.0f, 60000, {name(p)}, kHymn, 0});
    note.lines.push_back({1.0f, 150000, {name(3), name(4)}, kHymn, 0});
    note.lines.push_back({1.0f, 60000, {name(8)}, kZone, 0});
    note.lines.push_back({1.0f, 60000, {name(9)}, kCry, 0});
    note.lines.push_back({1.0f, 20000, {name(10)}, kFlash, 0});
    note.lines.push_back({1.0f, 20000, {name(10)}, 740, 0});       // never casts it
    note.lines.push_back({1.0f, 20000, {"Nobody", name(10)}, 0, 0});
    note.lines.push_back({1.0f, 20000, {"Nobody"}, 740, 0});
    note.lines.push_back({1.0f, 20000, {"group2"}, 740, 0});
    note.lines.push_back({7.0f, 20000, {name(3)}, kHymn, 0});
    note.lines.push_back({1.0f, 60000, {name(8)}, kZone, 0});      // twice the same

    const EncounterNorm norm = norms();
    ProgressReport report = build(pulls, &norm);
    const size_t before = report.findings.size();
    const Assignments plan = judge(note, pulls, &norm, report);
    CHECK(plan.cooldowns == 14);
    CHECK(plan.texts == 1);
    CHECK(plan.groups == 1);
    CHECK(plan.unplaced == 1);
    CHECK(plan.strangers == std::vector<std::string>{"Nobody"});
    REQUIRE(plan.list.size() == 11);
    const auto of = [&](int player, uint32_t spell, int32_t atMs = 60000) -> const Assignment& {
        const auto it = std::ranges::find_if(plan.list, [&](const Assignment& a) {
            return report.players[static_cast<size_t>(a.player)].guid == guid(player) && a.spellId == spell && a.atMs == atMs;
        });
        REQUIRE(it != plan.list.end());
        return *it;
    };
    CHECK(of(4, kHymn).due == 60);
    CHECK(of(4, kHymn).onTime == 60);
    CHECK_FALSE(of(4, kHymn).standsOut);
    CHECK(of(3, kHymn).due == 58);
    CHECK(of(3, kHymn).dead == 1);
    const Assignment& second = of(4, kHymn, 150000);
    CHECK(second.due == 54);                                       // six pulls ended before
    CHECK(second.late == 5);
    CHECK(second.usuallyMs == 1000);

    const Assignment& zone = of(8, kZone);
    CHECK(zone.due == 60);
    CHECK(zone.onTime == 30);
    CHECK(zone.late == 1);
    CHECK(zone.early == 1);
    CHECK(zone.none == 28);
    CHECK(zone.standsOut);
    REQUIRE(zone.missed.size() == 30);
    CHECK(zone.missed.front().pull == 58);
    CHECK(zone.missed.front().atMs == 60000);
    CHECK(zone.how.front().press == Press::None);
    CHECK(zone.how.back().press == Press::Late);
    CHECK(zone.how.back().offMs == 15000);
    CHECK(zone.course.all.amount == 30.0f);
    const Assignment& cry = of(9, kCry);
    CHECK(cry.none == 25);
    CHECK_FALSE(cry.standsOut);
    CHECK(cry.course.trend == Trend::Better);

    CHECK(of(10, kFlash, 20000).tooOften);
    CHECK_FALSE(of(10, kFlash, 20000).judged());
    CHECK(of(10, 740, 20000).neverCast);
    CHECK_FALSE(of(10, 740, 20000).standsOut);
    REQUIRE(report.findings.size() == before + 2);
    for (const Finding& f : report.findings) {
        if (f.assignment < 0) continue;
        const Assignment& a = plan.list[static_cast<size_t>(f.assignment)];
        CHECK(a.player == f.player);
        CHECK(a.spellId == (f.kind == FindingKind::PlayerNeedsHelp ? kZone : kCry));
    }

    // Without a note: what most pulls have at the same moment, which blames nobody
    ProgressReport plain = build(pulls, &norm);
    const RaidNote habits = habitsOf(pulls, &norm, plain);
    CHECK(habits.encounterId == kEncounter);
    const auto usual = [&](int player, uint32_t spell) {
        return std::ranges::count_if(habits.lines, [&](const NoteLine& l) { return l.spellId == spell && isFor(l.who.front(), name(player), 0); });
    };
    CHECK(usual(4, kHymn) == 2);
    CHECK(usual(8, kZone) == 0);                                   // half of them isn't a habit
    CHECK(usual(9, kCry) == 1);
    CHECK(usual(10, kFlash) == 0);
    const Assignments learned = judge(habits, pulls, &norm, plain, false);
    CHECK(plain.findings.size() == before);
    CHECK(learned.list.size() == habits.lines.size());
    for (const Assignment& a : learned.list) CHECK_FALSE(a.standsOut);
    CHECK(habitsOf({}, nullptr, build({}, nullptr)).lines.empty());
}

TEST_CASE("the further off a cooldown is, the less credit it gets", "[progress]") {
    CHECK(creditFor(0) == 1.0f);
    CHECK(creditFor(1500) == 1.0f);
    CHECK(creditFor(-1500) == 1.0f);
    CHECK(creditFor(2750) == 0.75f);
    CHECK(creditFor(-2750) == 0.75f);
    CHECK(creditFor(4000) == 0.5f);
    CHECK(creditFor(-4000) == 0.5f);
    CHECK(creditFor(4001) == 0.0f);
    CHECK(creditFor(-20000) == 0.0f);

    std::vector<PullFacts> pulls;
    for (int n = 0; n < 60; ++n) {
        PullFacts pull = pullAt(n * 600000LL);
        const auto at = [&](int player, int32_t ms) { pull.players[static_cast<size_t>(player - 1)].casts = {{740, {ms}}}; };
        for (int p = 1; p <= 7; ++p) at(p, 61000);
        at(8, n < 30 ? 63900 : 60000);                             // learned it
        at(9, 57250);                                              // always half the credit
        at(10, 61600);                                             // hardly off
        if (n == 0) {                                              // pressed it a bit late, then died
            at(3, 62750);
            pull.players[2].alive = {{0, 63000}};
        }
        pulls.push_back(std::move(pull));
    }
    RaidNote note{kEncounter, kMythic, "", {}, ""};
    for (int p = 1; p <= 10; ++p) note.lines.push_back({1.0f, 60000, {name(p)}, 740, 0});
    ProgressReport report = build(pulls, nullptr);
    const Assignments plan = judge(note, pulls, nullptr, report);
    REQUIRE(plan.list.size() == 10);
    const auto of = [&](int player) -> const Assignment& {
        return *std::ranges::find_if(plan.list, [&](const Assignment& a) { return report.players[static_cast<size_t>(a.player)].guid == guid(player); });
    };
    CHECK(of(4).onTime == 60);
    CHECK(of(4).course.all.amount == 0.0f);
    CHECK(of(4).missed.empty());
    CHECK(of(3).due == 60);
    CHECK(of(3).dead == 0);
    CHECK(of(3).course.all.amount == 0.25f);
    CHECK(of(9).early == 60);
    CHECK(of(9).course.all.amount == 15.0f);
    CHECK(of(9).standsOut);
    CHECK(of(9).how.front().offMs == -2750);
    CHECK_FALSE(of(10).standsOut);
    CHECK(of(10).course.trend == Trend::Same);
    CHECK_FALSE(of(8).standsOut);
    CHECK(of(8).course.trend == Trend::Better);
}

TEST_CASE("a pull is held to the note it was played with", "[progress]") {
    constexpr int64_t kPull = 600000;
    // No plan for four pulls. Then everyone at 1:00; from pull 36 on 3 half a minute
    // later, 4 not at all and 5 a second time. 6 never does it.
    std::vector<PullFacts> pulls;
    for (int n = 0; n < 60; ++n) {
        PullFacts pull = pullAt(n * kPull);
        for (int p = 3; p <= 10; ++p) {
            std::vector<int32_t> times{200000};
            if (n >= 4 && p != 6) times = {60000};
            if (n >= 36 && p == 3) times = {90000};
            if (n >= 36 && p == 4) times = {200000};
            if (n >= 36 && p == 5) times = {60000, 150000};
            pull.players[static_cast<size_t>(p - 1)].casts = {{740, times}};
        }
        pulls.push_back(std::move(pull));
    }
    RaidNote first{kEncounter, kMythic, "", {}, ""}, second = first, third = first;
    for (int p = 3; p <= 10; ++p) {
        first.lines.push_back({1.0f, 60000, {name(p)}, 740, 0});
        if (p != 4) second.lines.push_back({1.0f, p == 3 ? 90000 : 60000, {name(p)}, 740, 0});
        third.lines.push_back({1.0f, 25000, {name(p)}, 740, 0});
    }
    second.lines.push_back({1.0f, 150000, {name(5)}, 740, 0});
    ProgressReport report = build(pulls, nullptr);
    const auto of = [&](const Assignments& plan, int player, int32_t atMs) -> const Assignment& {
        const auto it = std::ranges::find_if(plan.list, [&](const Assignment& a) {
            return report.players[static_cast<size_t>(a.player)].guid == guid(player) && a.atMs == atMs;
        });
        REQUIRE(it != plan.list.end());
        return *it;
    };

    // Both pasted some pulls after the raid began with them
    const Assignments plan = judge({{10 * kPull, first}, {40 * kPull, second}}, pulls, nullptr, report);
    CHECK(plan.notes == 2);
    CHECK(plan.since == 36);
    CHECK(plan.list.size() == 8);
    const Assignment& moved = of(plan, 3, 90000);
    CHECK(moved.due == 56);
    CHECK(moved.onTime == 56);
    CHECK(moved.wasAtMs == 60000);
    CHECK(moved.movedIn == 36);
    CHECK(moved.usuallyMs == 0);
    const Assignment& added = of(plan, 5, 150000);
    CHECK(added.due == 24);
    CHECK(added.onTime == 24);
    CHECK(added.since == 36);
    CHECK_FALSE(added.wasAtMs);
    CHECK(of(plan, 5, 60000).due == 56);
    CHECK(of(plan, 7, 60000).onTime == 56);
    // Nobody knows whether it was 6's from the start, but from when it was pasted it was
    const Assignment& never = of(plan, 6, 60000);
    CHECK(never.due == 50);
    CHECK(never.none == 50);
    CHECK(never.since == 10);
    CHECK(never.standsOut);
    CHECK(std::ranges::count_if(report.findings, [](const Finding& f) { return f.assignment >= 0; }) == 1);

    // Pasted only now: the pulls tell from when, and what nobody did isn't held against them
    report = build(pulls, nullptr);
    const Assignments late = judge({{kPastedAnytime, first}}, pulls, nullptr, report);
    CHECK(late.since == 4);
    CHECK(of(late, 7, 60000).due == 56);
    CHECK(of(late, 6, 60000).notYet);
    CHECK_FALSE(of(late, 6, 60000).judged());
    CHECK(std::ranges::none_of(report.findings, [&](const Finding& f) {
        return f.assignment >= 0 && report.players[static_cast<size_t>(f.player)].guid == guid(6);
    }));

    // A plan for tomorrow
    const Assignments next = judge({{10 * kPull, first}, {kPastedAnytime, third}}, pulls, nullptr, report, false);
    CHECK(next.since == -1);
    CHECK(of(next, 7, 25000).wasAtMs == 60000);
    CHECK(of(next, 7, 25000).movedIn == -1);
    CHECK(of(next, 7, 25000).due == 56);
}

TEST_CASE("misses by luck alone are hardly ever held against anyone", "[progress]") {
    uint32_t seed = 5;
    const auto roll = [&seed](int below) {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<int>((seed >> 16) % static_cast<uint32_t>(below));
    };
    RaidNote note{kEncounter, kMythic, "", {}, ""};
    for (int p = 3; p <= 10; ++p) {
        for (const int32_t ms : {40000, 130000, 220000}) note.lines.push_back({1.0f, ms, {name(p)}, 740, 0});
    }
    int claimed = 0;
    constexpr int kSeasons = 60;
    for (int season = 0; season < kSeasons; ++season) {
        std::vector<PullFacts> pulls;
        for (int n = 0; n < 50; ++n) {
            PullFacts pull = pullAt(n * 600000LL, 120000 + roll(200000));
            for (int p = 3; p <= 10; ++p) {
                std::vector<int32_t> times{1000};
                for (const int32_t ms : {40000, 130000, 220000}) {
                    if (roll(100) >= 15 && ms < pull.durationMs) times.push_back(ms + roll(5000));
                }
                pull.players[static_cast<size_t>(p - 1)].casts = {{740, times}};
            }
            pulls.push_back(std::move(pull));
        }
        ProgressReport report = build(pulls, nullptr);
        judge(note, pulls, nullptr, report);
        claimed += std::ranges::any_of(report.findings, [](const Finding& f) { return f.assignment >= 0; }) ? 1 : 0;
    }
    CHECK(claimed * 10 <= kSeasons);
}

TEST_CASE("what counts as a mistake comes from kills", "[progress]") {
    std::vector<PullFacts> pulls;
    for (int n = 0; n < 20; ++n) {
        PullFacts pull = pullAt(n * 600000LL);
        if (n % 2 == 0) addHits(pull, 5, kFire, "Fire", {10000, 11000, 60000});
        if (n == 3) addHits(pull, 6, kFire, "Fire", {20000});
        for (int p = 1; p <= 10; ++p) addHits(pull, p, kPool, "Pool", every(p == 7 ? 5000 : 30000, 300000));
        for (int p = 1; p <= 10 && n < 3; ++p) addHits(pull, p, kDoom, "Doom", {200000}, 100);
        addHits(pull, 1, kCleave, "Cleave", every(20000, 300000));
        addHits(pull, 3 + n % 8, kAimed, "Aimed", {90000});
        pulls.push_back(std::move(pull));
    }
    const EncounterNorm norm = norms();
    const ProgressReport report = build(pulls, &norm);
    CHECK(report.measured);
    REQUIRE(report.pulls.size() == 20);

    const Mechanic* fire = find(report.mechanics, kFire);
    REQUIRE(fire);
    CHECK(fire->kind == MechanicKind::Mistake);
    CHECK(fire->pulls == 11);
    CHECK(cell(report, 5, kFire).pulls == 10);
    CHECK(cell(report, 5, kFire).standsOut);
    CHECK(cell(report, 5, kFire).moments.size() == 10);
    CHECK(cell(report, 5, kFire).moments.front().pull == 18);   // the newest first
    CHECK(cell(report, 5, kFire).moments.front().atMs == 10000);
    CHECK(cell(report, 6, kFire).pulls == 1);
    CHECK_FALSE(cell(report, 6, kFire).standsOut);

    const Mechanic* pool = find(report.mechanics, kPool);
    REQUIRE(pool);
    CHECK(pool->kind == MechanicKind::TooLong);
    CHECK(cell(report, 7, kPool).standsOut);
    CHECK(cell(report, 7, kPool).perMinute > 11.0f);
    CHECK_FALSE(cell(report, 8, kPool).standsOut);

    CHECK_FALSE(find(report.mechanics, kDoom));          // it hits everyone, so it's nobody's own mistake
    CHECK_FALSE(find(report.mechanics, kCleave));
    CHECK_FALSE(find(report.mechanics, kAimed));

    // Without kills to compare with, a rare hit still counts, and nothing
    // that hits everyone does
    const ProgressReport own = build(pulls, nullptr);
    CHECK_FALSE(own.measured);
    CHECK(find(own.mechanics, kFire));
    CHECK_FALSE(find(own.mechanics, kPool));
    CHECK_FALSE(find(own.mechanics, kCleave));
}

TEST_CASE("a player who takes a hit for the raid isn't making a mistake", "[progress]") {
    const EncounterNorm norm = norms();
    std::vector<PullFacts> soaked, careless;
    for (int n = 0; n < 20; ++n) {
        // Half the pulls end before it comes
        PullFacts pull = pullAt(n * 600000LL, n % 2 ? 300000 : 90000);
        if (n % 2) addHits(pull, 5, kFire, "Fire", {120000, 180000, 240000});
        soaked.push_back(pull);
        pull = pullAt(n * 600000LL);
        if (n % 2) addHits(pull, 5, kFire, "Fire", {120000, 180000, 240000});
        careless.push_back(pull);
    }
    CHECK_FALSE(find(build(soaked, &norm).mechanics, kFire));
    CHECK(find(build(careless, &norm).mechanics, kFire));
}

TEST_CASE("who learned it is left alone, who still does it isn't", "[progress]") {
    const EncounterNorm norm = norms();
    std::vector<PullFacts> pulls;
    for (int n = 0; n < 100; ++n) {
        PullFacts pull = pullAt(n * 600000LL);
        if (n < 10 || (n < 40 && n % 2 == 0)) addHits(pull, 5, kFire, "Fire", {anywhere(n, 5)});      // 25 times, never since
        if (n % 5 == 2) addHits(pull, 6, kFire, "Fire", {20000});                            // 20 times, all along
        if (n >= 70 && n % 3 == 0) addHits(pull, 7, kFire, "Fire", {20000});                 // 9 times, only lately
        addHits(pull, 8, kPool, "Pool", every(n < 40 ? 5000 : 30000, 300000));
        for (int p = 3; p <= 10; ++p) {
            if (p != 8) addHits(pull, p, kPool, "Pool", every(p == 9 ? 6000 : 30000, 300000));
        }
        // Someone who joined for the last ones, as bad as anyone at first
        if (n < 88) pull.players.pop_back();
        else if (n % 3 == 0) addHits(pull, 10, kFire, "Fire", {20000});
        if (n % 2 && n < 40) pull.deaths.push_back({30000, 2, kFire});
        pull.deaths.push_back({30000, static_cast<uint16_t>(3 + n % 6), kFire});
        pulls.push_back(std::move(pull));
    }
    const ProgressReport report = build(pulls, &norm);

    const Cell& learned = cell(report, 5, kFire);
    CHECK(learned.pulls == 25);
    CHECK(learned.course.trend == Trend::Better);
    CHECK(learned.course.latest.pulls == kFadePulls);
    CHECK(learned.course.latest.amount == 0.0f);
    CHECK(learned.course.now.rate() < 0.1f);              // a quarter over all pulls
    CHECK_FALSE(learned.standsOut);
    REQUIRE(learned.course.steps.size() == 10);
    CHECK(learned.course.steps[0].own.rate() == 1.0f);
    CHECK(learned.course.steps[9].own.rate() == 0.0f);

    const Cell& still = cell(report, 6, kFire);
    CHECK(still.pulls == 20);
    CHECK(still.course.trend == Trend::Same);
    CHECK(still.standsOut);

    CHECK(cell(report, 7, kFire).course.trend == Trend::Worse);
    CHECK(cell(report, 7, kFire).standsOut);

    // Twelve pulls in, next to people with a hundred
    CHECK(cell(report, 10, kFire).pulls == 4);
    CHECK(cell(report, 10, kFire).course.trend == Trend::Learning);
    CHECK_FALSE(cell(report, 10, kFire).standsOut);

    CHECK(cell(report, 8, kPool).course.trend == Trend::Better);
    CHECK_FALSE(cell(report, 8, kPool).standsOut);
    CHECK(cell(report, 9, kPool).course.trend == Trend::Same);
    CHECK(cell(report, 9, kPool).standsOut);

    CHECK(row(report, 3).earlyDeaths == 20);              // more than anyone, all in the first forty
    CHECK(row(report, 4).earlyDeaths == 17);
    CHECK(row(report, 3).early.trend == Trend::Better);
    CHECK_FALSE(row(report, 3).earlyStandsOut);
    // Who stands out comes first, not who did in the first nights
    CHECK_FALSE(report.players.front().guid == guid(5));
    CHECK_FALSE(report.players.front().guid == guid(3));

    // The same, as said at the top of the page
    const auto claims = [&](FindingKind kind) {
        std::vector<std::string> who;
        for (const Finding& f : report.findings) {
            if (f.kind == kind) who.push_back(report.players[static_cast<size_t>(f.player)].guid + (f.mechanic < 0 ? " dies" : " " + report.mechanics[static_cast<size_t>(f.mechanic)].name));
        }
        std::ranges::sort(who);
        return who;
    };
    CHECK(claims(FindingKind::PlayerNeedsHelp) == std::vector<std::string>{guid(6) + " Fire", guid(7) + " Fire", guid(9) + " Pool"});
    CHECK(claims(FindingKind::PlayerLearned) == std::vector<std::string>{guid(3) + " dies", guid(5) + " Fire", guid(8) + " Pool"});
}

TEST_CASE("a player without a mistake in their latest pulls needs no help", "[progress]") {
    const EncounterNorm norm = norms();
    for (const bool learned : {true, false}) {
        std::vector<PullFacts> pulls;
        for (int n = 0; n < 46; ++n) {
            PullFacts pull = pullAt(n * 600000LL);
            if ((n < 25 || !learned) && n % 2) addHits(pull, 5, kFire, "Fire", {20000});
            if (n % 3 == 1) addHits(pull, 6, kFire, "Fire", {20000});    // or it would look like 5's job
            if (n % 5 == 2) addHits(pull, 7, kFire, "Fire", {20000});
            for (int p = 3; p <= 10; ++p) addHits(pull, p, kPool, "Pool", every(p == 8 && (n < 25 || !learned) ? 5000 : 30000, 300000));
            pulls.push_back(std::move(pull));
        }
        const ProgressReport report = build(pulls, &norm);
        CHECK(cell(report, 5, kFire).course.now.rate() > 0.15f);          // the old ones haven't faded yet
        CHECK(cell(report, 5, kFire).standsOut == !learned);
        CHECK(cell(report, 8, kPool).standsOut == !learned);
        for (const int p : {5, 8}) {
            CHECK((cell(report, p, p == 5 ? kFire : kPool).course.trend == Trend::Better) == learned);
        }
    }
}

TEST_CASE("being hit at the same moment every pull is an assignment", "[progress]") {
    EncounterNorm norm = norms();
    norm.spells[kPool].perMinute[2] = norm.spells[kPool].perMinute[1];
    std::mt19937 random(11);
    const auto roll = [&random](int below) { return static_cast<int>(random() % static_cast<uint32_t>(below)); };
    std::vector<PullFacts> pulls;
    for (int n = 0; n < 60; ++n) {
        // The second phase comes sooner or later, and one of the moments is in it
        const int32_t two = 120000 + roll(40000);
        PullFacts pull = pullAt(n * 600000LL);
        pull.marks = {{MarkKind::Cast, kPhaseTwo, {two}}};
        const auto stand = [&](int player, std::vector<int32_t> at) {
            std::ranges::sort(at);
            SpellHits hits{kPool, {}};
            for (const int32_t ms : at) hits.runs.push_back({ms, ms + 3000, 8});
            pull.players[static_cast<size_t>(player - 1)].hits.push_back(std::move(hits));
        };
        const auto about = [&](int32_t ms) { return ms + roll(3000) - 1500; };
        for (int p = 3; p <= 10; ++p) {
            if (p == 5 || p == 8) continue;
            stand(p, {10000 + roll(270000)});
        }
        // 5 fetches something from it in thirty pulls, then 8 does. 9 has the
        // same number of hits, but anywhere, and 10 is there in only half the pulls
        stand(n < 30 ? 5 : 8, {about(40000), about(80000), about(two + 41000)});
        stand(n < 30 ? 8 : 5, {10000 + roll(270000)});
        for (int k = 0; k < 3; ++k) pull.players[8].hits.front().runs.push_back({10000 + roll(270000), 0, 8});
        for (HitRun& run : pull.players[8].hits.front().runs) run.lastMs = run.startMs + 3000;
        std::ranges::sort(pull.players[8].hits.front().runs, {}, &HitRun::startMs);
        if (n % 2) pull.players[9].hits.front().runs = {{about(60000), 63000, 8}};
        pull.spells.push_back({kPool, "Pool", 1, 10});
        pulls.push_back(std::move(pull));
    }
    const ProgressReport report = build(pulls, &norm);
    for (const int p : {5, 8}) {
        const Cell& job = cell(report, p, kPool);
        CHECK(job.assigned >= 30 * 3 * 8 * 9 / 10);           // or they would be the next after 9
        CHECK_FALSE(job.standsOut);
        CHECK(job.course.trend == Trend::Same);
    }
    CHECK(cell(report, 9, kPool).assigned <= 40);
    CHECK(cell(report, 9, kPool).standsOut);
    CHECK(cell(report, 10, kPool).assigned <= 60);
    CHECK(cell(report, 3, kPool).assigned == 0);
    CHECK_FALSE(find(report.mechanics, kPool)->likeKills());

    // Someone always in it isn't there for a moment
    std::vector<HitsInPull> always(20);
    const std::vector<PhaseSpan> phases{{1, 0, 300000}};
    PlayerFacts player;
    player.alive = {{0, 300000}};
    for (HitsInPull& pull : always) {
        pull = {&player, &phases, 300000, {}};
        for (const int32_t ms : every(6000, 300000)) pull.runs.push_back({ms, ms + 2000, 2});
    }
    for (const std::vector<bool>& runs : assignedHits(always)) CHECK(std::ranges::none_of(runs, std::identity{}));
    // With too few pulls nothing can be told
    always.resize(5);
    for (HitsInPull& pull : always) pull.runs = {{60000, 61000, 1}};
    for (const std::vector<bool>& runs : assignedHits(always)) CHECK_FALSE(runs.front());
    CHECK(assignedHits({}).empty());
}

TEST_CASE("what the whole raid does is nobody's own mistake", "[progress]") {
    const EncounterNorm norm = norms();
    const auto season = [&](int32_t everyone, int32_t one) {
        std::vector<PullFacts> pulls;
        for (int n = 0; n < 30; ++n) {
            PullFacts pull = pullAt(n * 600000LL);
            for (int p = 3; p <= 10; ++p) addHits(pull, p, kPool, "Pool", every(p == 4 ? one : everyone, 300000));
            if (n % 2) addHits(pull, 5 + n % 5, kFire, "Fire", {20000, 80000, 200000});
            for (int p = 1; p <= 10 && n % 2 == 0; ++p) addHits(pull, p, kDoom, "Doom", {200000}, 100);
            pulls.push_back(std::move(pull));
        }
        return build(pulls, &norm);
    };
    const auto needHelp = [](const ProgressReport& report, const std::string& name) {
        return std::ranges::count_if(report.findings, [&](const Finding& f) {
            return f.kind == FindingKind::PlayerNeedsHelp && report.mechanics[static_cast<size_t>(f.mechanic)].name == name;
        });
    };
    const ProgressReport alike = season(12000, 12000), one = season(31000, 4000);
    CHECK(needHelp(alike, "Pool") == 0);
    CHECK(needHelp(one, "Pool") == 1);
    CHECK(cell(one, 4, kPool).standsOut);
    // Spread over the raid, so nobody in particular
    CHECK(needHelp(one, "Fire") == 0);
    CHECK_FALSE(find(one.mechanics, kDoom));
}

TEST_CASE("luck alone is hardly ever taken for more", "[progress]") {
    const EncounterNorm norm = norms();
    uint32_t seed = 11;
    const auto roll = [&seed](int below) {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<int>((seed >> 16) % static_cast<uint32_t>(below));
    };
    int claimed = 0;
    constexpr int kSeasons = 60;
    for (int season = 0; season < kSeasons; ++season) {
        std::vector<PullFacts> pulls;
        for (int n = 0; n < 50; ++n) {
            PullFacts pull = pullAt(n * 600000LL, 120000 + roll(200000));
            for (int p = 1; p <= 10; ++p) {
                if (roll(100) < 8) addHits(pull, p, kFire, "Fire", {5000 + roll(100000)});
                std::vector<int32_t> pool;
                for (int32_t ms = roll(60000); ms < pull.durationMs; ms += 1000 + roll(60000)) pool.push_back(ms);
                addHits(pull, p, kPool, "Pool", pool);
            }
            const uint16_t first = static_cast<uint16_t>(roll(10));
            pull.deaths = {{pull.durationMs - 2000, first, kFire}, {pull.durationMs - 1000, static_cast<uint16_t>((first + 1 + roll(9)) % 10), kFire}};
            pulls.push_back(std::move(pull));
        }
        const ProgressReport report = build(pulls, &norm);
        claimed += report.findings.empty() ? 0 : 1;
    }
    CHECK(claimed * 10 <= kSeasons);

    // Twenty things looked at: one at 4 % is what luck does
    std::vector<double> lucks(20, 0.6);
    lucks[3] = 0.04;
    CHECK(believable(lucks, 0.05) < 0.0);
    lucks[7] = 0.001;
    CHECK(believable(lucks, 0.05) == 0.001);
    lucks[9] = 0.004;
    CHECK(believable(lucks, 0.05) == 0.004);
    CHECK(believable({}, 0.05) < 0.0);
}

TEST_CASE("getting further isn't getting worse", "[progress]") {
    const EncounterNorm norm = norms();
    std::vector<PullFacts> pulls;
    for (int n = 0; n < 60; ++n) {
        // Later pulls last four times as long, and it comes every minute
        const int32_t length = n < 30 ? 70000 : 280000;
        PullFacts pull = pullAt(n * 600000LL, length);
        for (int p = 3; p <= 10; ++p) {
            for (int32_t minute = 0; minute * 60000 + 50000 < length; ++minute) {
                if ((n * 7 + p * 5 + minute * 3) % 12 == 0) {
                    addHits(pull, p, kFire, "Fire", {minute * 60000 + 50000});
                    break;
                }
            }
        }
        // Only the later phase has this, so the first thirty never saw it
        if (n >= 30) {
            pull.marks.push_back({MarkKind::Cast, kPhaseTwo, {150000}});
            if (n % 3 == 0) addHits(pull, 4, kAimed + 1000, "Later", {200000});
        }
        pulls.push_back(std::move(pull));
    }
    const ProgressReport report = build(pulls, &norm);
    int worse = 0;
    for (int p = 3; p <= 10; ++p) worse += cell(report, p, kFire).course.trend == Trend::Worse ? 1 : 0;
    CHECK(worse == 0);
    CHECK(cell(report, 5, kFire).course.latest.rate() > cell(report, 5, kFire).course.steps[0].own.rate());
    CHECK(cell(report, 4, kFire).course.all.pulls == 60);
    CHECK(cell(report, 4, kAimed + 1000).course.all.pulls == 30);
    CHECK(cell(report, 4, kAimed + 1000).course.trend == Trend::Same);
    CHECK(cell(report, 4, kAimed + 1000).standsOut);
}

TEST_CASE("nothing counts once a pull is lost, and short pulls are left out", "[progress]") {
    const EncounterNorm norm = norms();
    std::vector<PullFacts> pulls;
    for (int n = 0; n < 5; ++n) {
        PullFacts pull = pullAt(n * 600000LL);
        for (uint16_t d = 0; d < 3; ++d) pull.deaths.push_back({100000 + d * 1000, static_cast<uint16_t>(d + 3), kDoom});
        addHits(pull, 5, kFire, "Fire", {50000});
        addHits(pull, 8, kFire, "Fire", {150000});           // after the third death
        pulls.push_back(std::move(pull));
    }
    pulls.push_back(pullAt(4000000, 30000));
    pulls.push_back(pulls[1]);                                // the same pull from another log
    pulls.back().startedAtMs += 1000;
    const ProgressReport report = build(pulls, &norm);
    CHECK(report.pulls.size() == 5);
    CHECK(report.tooShort == 1);
    CHECK(cell(report, 5, kFire).pulls == 5);
    CHECK(cell(report, 8, kFire).pulls == 0);
    // Only the first two to die are early
    CHECK(row(report, 4).earlyDeaths == 5);
    CHECK(row(report, 5).earlyDeaths == 5);
    CHECK(row(report, 6).earlyDeaths == 0);
    // Raised and dead again: still one of two players
    PullFacts twice = pullAt(9000000);
    twice.deaths = {{50000, 3, kDoom}, {60000, 3, kDoom}, {70000, 4, kDoom}};
    const ProgressReport again = build({twice}, &norm);
    CHECK(row(again, 4).earlyDeaths == 1);
    CHECK(row(again, 5).earlyDeaths == 1);
    REQUIRE(row(report, 4).killers.size() == 1);
    CHECK(row(report, 4).killers[0].count == 5);
}

TEST_CASE("nights, phases and how far a pull went", "[progress]") {
    const EncounterNorm norm = norms();
    PullFacts early = pullAt(0), late = pullAt(600000), next = pullAt(90000000);
    late.marks.push_back({MarkKind::Cast, kPhaseTwo, {150000}});
    late.units[0].health = 900;
    next.kill = true;
    next.players.pop_back();
    const std::vector<PhaseSpan> spans = phasesOf(late, &norm);
    REQUIRE(spans.size() == 2);
    CHECK(spans[0].endMs == 151000);
    CHECK(spans[1].phase == 2);
    CHECK(spans[1].endMs == late.durationMs);

    const ProgressReport report = build({next, late, early}, &norm);
    REQUIRE(report.nights.size() == 2);
    CHECK(report.nights[0].pulls == 2);
    CHECK(report.nights[0].best == 1);           // the later phase, with more health left
    CHECK(report.pulls[1].stage.intermission);
    CHECK(report.pulls[0].healthPercent == 40.0f);
    CHECK(report.pulls[2].kill);
    CHECK(report.pulls[2].healthPercent == 0.0f);
    CHECK(row(report, 10).pullsByNight == std::vector<int>{2, 0});
    CHECK(row(report, 10).earlyByNight[1] == -1);

    // A fight that goes back and forth: only health tells
    CHECK(wentFurther(report.pulls[1], report.pulls[0]));
    CHECK_FALSE(wentFurther(report.pulls[1], report.pulls[0], true));
    CHECK(build({}, &norm).pulls.empty());
}

TEST_CASE("the numbers from kills that ship make sense", "[progress]") {
    EncounterNorms known;
    REQUIRE(known.load(std::string(HASTE_BUFFS_DIR) + "/encounter_norms.json"));
    CHECK_FALSE(EncounterNorms().load("nowhere.json"));
    CHECK_FALSE(known.find(1, kMythic));
    // The Coiled Altar
    const EncounterNorm* mythic = known.find(3429, kMythic);
    REQUIRE(mythic);
    CHECK(mythic->kills >= 8);
    CHECK(mythic->lengthSec > 180);
    CHECK(mythic->spells.at(1283290).perMinute.at(1).high > 1.0f);
    CHECK(mythic->phases.size() == 3);
    CHECK(mythic->stages.at(3).intermission);
    CHECK_FALSE(mythic->phasesRepeat);
    CHECK(known.find(3420, kMythic)->phasesRepeat);
    CHECK(mythic->notePhases.size() == 3);
    CHECK(mythic->notePhases[1].number == 2.5f);
    CHECK(mythic->notePhases[1].shiftMs == 3200);
    CHECK_FALSE(mythic->noteSinglePhase);
    CHECK(known.find(3420, kMythic)->noteSinglePhase);
    CHECK(known.find(3497, 15)->notePhases.size() == 3);   // any of them starts the next
    CHECK(known.find(3497, 15)->notePhases[0].number == 0.0f);
    CHECK(known.find(3429, 14) == known.find(3429, 15));   // Normal reads Heroic's
    for (const auto& [id, spell] : mythic->spells) {
        CHECK(spell.nonTanksHit <= 1.0f);
        CHECK(spell.killsSeen <= 1.0f);
        for (const auto& [phase, rate] : spell.perMinute) {
            CHECK(rate.middle <= rate.high);
            CHECK(rate.high <= rate.highest);
        }
    }
}
