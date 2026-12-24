#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

struct EncounterSegment;

// Every fight the app has seen, from combat logs and WarcraftLogs reports
// alike: what was pulled, how it went and who was there. Written whenever
// something is learned (a log scanned, a report fetched, a pull parsed) and
// read by the home page and the cache browser, so they never parse a whole
// report or log to draw a row. Kept in "User Settings/fight_index.json".

// One player in a pull. The spec is 0 when it isn't known for this pull,
// which for a report means the player played more than one spec in it.
struct IndexedPlayer {
    uint16_t specId = 0;
    std::string className;   // WarcraftLogs spelling: "DemonHunter"
};

struct IndexedPull {
    int32_t fightId = -1;        // reports: the fight's id in the report
    int32_t startMs = 0;         // from the start of the log or report
    // Logs: where the pull sits in the file, so it can be read without
    // scanning the whole log again. Logs only grow at the end, so these hold
    // while the log's fingerprint still matches.
    uint64_t startByte = 0;
    uint64_t endByte = 0;
    int64_t startedAtMs = 0;     // wall time, Unix epoch ms; 0 when unknown
    int32_t durationMs = 0;
    uint32_t encounterId = 0;
    std::string name;
    uint32_t difficulty = 0;     // the game's numbering for logs, WarcraftLogs' for reports
    uint32_t keystone = 0;
    uint32_t challengeMode = 0;  // logs: which dungeon a key run was, in any language
    uint32_t groupSize = 0;      // logs: as the encounter start line says
    bool dungeonRun = false;     // logs: a whole key run, not one boss
    bool kill = false;           // boss killed or key completed
    std::vector<IndexedPlayer> players;   // empty until known
    bool playersExact = false;   // from parsing the pull, not a report's summary
    std::string lead;            // reports: the group's first player, to tell groups apart
};

// What a pull was: a keystone, a raid boss, or anything else with a boss
// (a dungeon without a key, a delve)
enum class FightKind : uint8_t { MythicPlus, Raid, Other };

// Reports number difficulties the WarcraftLogs way, combat logs
// (`fromLog`) the game's
FightKind fightKindOf(const IndexedPull& pull, bool fromLog);

struct IndexedSource {
    enum class Kind : uint8_t { Log, Report };
    Kind kind = Kind::Log;
    std::string id;              // a log's path (where it was last seen) or a report's code
    // Logs: a hash of the file's first 64 KB (or all of it, if it was
    // shorter: `fingerprintBytes` says how much). It names the log wherever
    // it is moved and stays the same while WoW appends to it.
    std::string fingerprint;
    uint32_t fingerprintBytes = 0;
    int64_t openedAtMs = 0;      // the last time the user opened it
    int64_t startedAtMs = 0;     // wall time of the log's first line or the report's start
    // Which version of the app's indexing wrote this entry: a report is
    // indexed again from its cached metadata, a log scanned again
    uint32_t version = 0;
    uint64_t size = 0;           // logs: when scanned; a log still being written grows
    int64_t mtimeMs = 0;         // logs
    std::vector<IndexedPull> pulls;
};

class FightIndex {
public:
    explicit FightIndex(std::string filePath = "User Settings/fight_index.json");

    void load();
    bool save() const;

    // A combat log's pulls as its scan found them; it becomes the most
    // recently opened. Players already known for a pull are kept.
    void recordLog(const std::string& path, const std::vector<EncounterSegment>& segments, int64_t nowMs);

    // A report's pulls. `opened` marks it as just opened by the user; a
    // report indexed from the cache keeps `openedAtMs` as given. Players
    // already known for a pull (from parsing it) are kept over the report's.
    void recordReport(const std::string& code, int64_t startedAtMs, std::vector<IndexedPull> pulls,
                      int64_t openedAtMs);

    // Who was in one pull, from parsing it: exact specs, which beat what a
    // report's summary says. `pull` is the fight id for reports and the
    // start (ms into the log) for logs. An empty list records that the pull
    // was looked at and its group can't be known from what is cached.
    void recordPlayers(IndexedSource::Kind kind, const std::string& id, int32_t pull,
                       std::vector<IndexedPlayer> players);

    void remove(const std::string& id);
    bool contains(const std::string& id) const;
    const IndexedSource* source(const std::string& id) const;

    // Every boss's name the index has seen, logs and reports alike, by
    // encounter id
    std::unordered_map<uint32_t, std::string> encounterNames() const;

    // Reports indexed by an older version than this are indexed again.
    // 2: every fight (trash too) and each group's first player.
    static constexpr uint32_t kReportVersion = 2;

    const std::vector<IndexedSource>& sources() const { return sources_; }
    void setSources(std::vector<IndexedSource> sources) { sources_ = std::move(sources); }

    // When a log started, from its name (WoWCombatLog-MMDDYY_HHMMSS.txt, the
    // local time WoW opened it), or `fallbackMs` when the name doesn't say
    static int64_t logStartFromName(const std::string& path, int64_t fallbackMs);

    // A hash of a file's first `bytes` bytes (fewer if it is shorter; the
    // count used goes to `hashed`), empty when it can't be read
    static std::string fingerprintOf(const std::string& path, uint32_t bytes = kFingerprintBytes,
                                     uint32_t* hashed = nullptr);
    static constexpr uint32_t kFingerprintBytes = 64 * 1024;

    // Whether the file at `path` starts the way this log did
    static bool sameLog(const IndexedSource& log, const std::string& path);

    // The log known by this fingerprint, wherever it was seen; null if none
    const IndexedSource* findLog(const std::string& fingerprint) const;

    // The log at `path` as the index knows it, if the file on disk is still
    // that log: the same fingerprint, and no shorter than when it was
    // indexed (logs only grow). Null otherwise, and the log has to be scanned.
    const IndexedSource* findCurrentLog(const std::string& path) const;

    // A log as its scan found it, with the players the index already knows
    // for its pulls and when it started; reads nothing but the index
    IndexedSource logView(const std::string& path, const std::vector<EncounterSegment>& segments) const;

    // A log's pulls as the encounter scan would give them, from the index
    static std::vector<EncounterSegment> segmentsOf(const IndexedSource& log);

    // The user opened this log or report again
    void markOpened(const std::string& id, int64_t nowMs);

private:
    IndexedSource* find(const std::string& id);

    std::string filePath_;
    std::vector<IndexedSource> sources_;
};
