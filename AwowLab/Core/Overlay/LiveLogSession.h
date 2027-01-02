#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>
#include <memory>
#include <chrono>
#include <functional>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <mutex>
#include <atomic>

#include "PullSegment.h"
#include "LiveLogEvents.h"
#include "Parser/Include/Encounter/EncounterSegment.h"

// Incremental parser for a combat log that WoW is still writing. Each poll()
// reads only the bytes added since the last one and leaves a partly written
// last line for the next poll. Pull and encounter boundaries are recorded with
// byte offsets so a past pull can be re-parsed on demand.
//
//   LiveLogSession session;
//   session.attach("C:/.../_retail_/Logs/WoWCombatLog-123.txt");
//   if (session.poll()) {
//       // new events were parsed
//   }
//
// A session belongs to one thread: the one that polls it. Only snapshot(),
// isScanningSegments() and setTrackedDefensiveIds() may be called from others.
// What others need of the data they get as a finished copy, made in the
// data-update callback (see LiveCombatStats).
class LiveLogSession {
public:
    // Where the log stands: which pulls there are and what is going on. A new
    // one is made after every change and never altered, so it can be read on
    // any thread for as long as it is held. Past pulls are only labels,
    // offsets and times; their events are read again when one is opened.
    struct Snapshot {
        std::filesystem::path logPath;
        uint32_t logNumber = 0;     // goes up with every log attached; pull indices are only good within one
        int64_t logStart_ms = 0;    // epoch time all pull times count from
        PullSegment currentPull;
        bool inCombat = false;
        // The scan ended inside a pull, which poll() then reads from its
        // start and shows as the live one
        bool resumesOpenPull = false;
        std::vector<PullSegment> pullHistory;  // oldest first
    };

    using PullStartCallback = std::function<void(const PullSegment&)>;
    using PullEndCallback = std::function<void(const PullSegment&)>;
    using DataUpdateCallback = std::function<void()>;
    using DungeonStartCallback = std::function<void(uint32_t runId, const std::string& name, uint32_t level)>;

    LiveLogSession();
    ~LiveLogSession();

    LiveLogSession(const LiveLogSession&) = delete;
    LiveLogSession& operator=(const LiveLogSession&) = delete;

    // With scanExisting, the existing content is scanned for segment
    // boundaries only. A pull still going on is then read from its start by
    // the next poll(); anything before it is not parsed.
    bool attach(const std::filesystem::path& logPath, bool scanExisting = false);

    // Records byte offsets and metadata for ENCOUNTER_START/END and
    // CHALLENGE_MODE_START/END, and players' specs, without parsing combat
    // data. poll() goes on from the start of whatever is still open.
    void scanForSegments();

    void detach();
    bool isAttached() const { return !logPath_.empty(); }
    const std::filesystem::path& getLogPath() const { return logPath_; }

    // Parses bytes added since the last poll, a few MB at most. True if any
    // lines were parsed; poll again until it is false to catch up.
    bool poll();

    const std::vector<PullSegment>& getPullHistory() const { return pullHistory_; }

    std::shared_ptr<const Snapshot> snapshot() const;

    // What was read since the last pull began, and everyone the log has named
    const CombatDataBundle& data() const { return live_; }
    const LogNames& names() const { return names_; }

    // True during the initial segment scan, so the UI can say it is
    // scanning the log rather than show the generic spinner
    bool isScanningSegments() const { return segmentScanInProgress_.load(); }

    // Buffs are stored only for these ids, for the death recap's defensive
    // tracking; an empty set stores none. Counts from the next poll on.
    void setTrackedDefensiveIds(std::unordered_set<uint32_t> ids);

    size_t getLastParsedOffset() const { return lastParsedOffset_; }
    size_t getCurrentFileSize() const;

    const std::vector<EncounterSegment>& getEncounters() const { return encounters_; }
    void setOnPullStart(PullStartCallback callback) { onPullStart_ = std::move(callback); }
    void setOnPullEnd(PullEndCallback callback) { onPullEnd_ = std::move(callback); }
    void setOnDataUpdate(DataUpdateCallback callback) { onDataUpdate_ = std::move(callback); }
    void setOnDungeonStart(DungeonStartCallback callback) { onDungeonStart_ = std::move(callback); }

private:
    std::filesystem::path logPath_;
    size_t lastParsedOffset_ = 0;
    bool resumesOpenPull_ = false;
    uint32_t logNumber_ = 0;

    // Guards the two that other threads touch
    mutable std::mutex mutex_;
    std::shared_ptr<const Snapshot> snapshot_ = std::make_shared<const Snapshot>();
    std::shared_ptr<const std::unordered_set<uint32_t>> trackedDefensives_ =
        std::make_shared<const std::unordered_set<uint32_t>>();

    CombatDataBundle live_;
    LogNames names_;
    std::vector<EncounterSegment> encounters_;

    std::vector<PullSegment> pullHistory_;
    PullSegment currentPull_;
    uint32_t nextPullNumber_ = 1;
    uint32_t currentTrashNumber_ = 0;
    uint32_t currentBossNumber_ = 0;

    CombatState combatState_ = CombatState::Idle;
    int32_t lastCombatEventTime_ms_ = 0;
    int64_t logStartTimestamp_ = 0;  // Epoch ms of the first line
    bool logStartTimestampSet_ = false;

    bool inMythicPlus_ = false;
    uint32_t currentKeystoneLevel_ = 0;

    uint32_t currentDungeonRunId_ = 0;    // Bumped at each key start and at the session's first raid boss
    std::string currentDungeonName_;      // Zone name, or the boss name for a raid

    // Where the current key began, for its Overall segment
    size_t challengeModeStartOffset_ = 0;
    int32_t challengeModeStartTime_ms_ = 0;

    PullStartCallback onPullStart_;
    PullEndCallback onPullEnd_;
    DataUpdateCallback onDataUpdate_;
    DungeonStartCallback onDungeonStart_;

    std::atomic<bool> segmentScanInProgress_{false};

    // Hands the lines to pull tracking and into the live data. They are views
    // into buffer, which starts at file offset bufferOffset.
    void processLines(const std::vector<std::vector<std::string_view>>& lines,
                      std::string_view buffer, size_t bufferOffset);
    void handleCombatEvent(int32_t timestamp_ms, size_t byteOffset);

    void handleEncounterStart(const std::vector<std::string_view>& tokens, size_t byteOffset);
    void handleEncounterEnd(const std::vector<std::string_view>& tokens, size_t byteOffset);
    void handleChallengeModeStart(const std::vector<std::string_view>& tokens, size_t byteOffset);
    void handleChallengeModeEnd(const std::vector<std::string_view>& tokens, size_t byteOffset);
    // clearData=false keeps the current data, for a boss start: the boss's
    // own records are only written at the kill.
    void startNewPull(int32_t timestamp_ms, size_t byteOffset, const std::string& label,
                      bool clearData = true);
    void endCurrentPull(int32_t timestamp_ms, size_t byteOffset);
    // ENCOUNTER_START and ENCOUNTER_END, shared by the live poll and the
    // initial scan. clearData is passed through to startNewPull().
    void beginBossPull(std::string_view encounterName, uint32_t encounterId,
                       uint32_t difficultyId, int32_t timestamp_ms,
                       size_t byteOffset, bool clearData);
    void finishBossPull(bool success, int32_t timestamp_ms, size_t byteOffset);
    // Adds a scanned trash segment of the current key to pullHistory_
    void pushTrashSegment(size_t startOffset, size_t endOffset,
                          int32_t startTime_ms, int32_t endTime_ms);
    // Adds the "Overall - <dungeon>" segment spanning the current key
    const PullSegment& pushDungeonOverall(size_t endOffset, int32_t endTime_ms);
    // One boundary line found by scanForSegments(). lastBoundaryOffset and
    // lastBoundaryTime_ms mark where the key's next trash segment starts.
    void handleScannedBoundary(std::string_view eventType, std::string_view line,
                               size_t absLineStart, size_t absLineEnd, bool trashHasCombat,
                               size_t& lastBoundaryOffset, int32_t& lastBoundaryTime_ms);
    // Sets the group header fields from the current key; no-op outside M+
    void stampGroupInfo(PullSegment& seg) const;

    // Ends the current key: adds an EmptyRun placeholder if it left no
    // segments, then sets the end time on all its segments. Called at the
    // next key start, at CHALLENGE_MODE_END and at the end of a scan.
    void closeCurrentRun(size_t endOffset, int32_t endTime_ms);
    // Puts out a new snapshot and tells whoever listens
    void publish();
};
