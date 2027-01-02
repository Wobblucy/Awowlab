#pragma once
#include "LiveLogSession.h"
#include "Database/CombatDatabase.h"
#include "Database/DispelDatabase.h"
#include "Database/DeathDatabase.h"
#include "Database/ResourceDatabase.h"
#include "Database/AuraDatabase.h"
#include "Database/AbsorbDatabase.h"
#include "Database/AvoidanceDatabase.h"

#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>

// Everything the overlay's meters draw for one stretch of the log: the fight
// going on, or a past segment. Finished before anyone sees it and not changed
// afterwards, so it can be drawn without a lock for as long as it is held.
struct CombatView {
    std::shared_ptr<const LiveLogSession::Snapshot> log;
    std::optional<PullSegment> past;  // the segment, if it isn't the live view

    LogNames names;
    std::unordered_map<std::string_view, std::string_view> nameViews;  // into names

    // First casts and emotes, for the phase rules; the rest is in the databases
    std::unordered_map<uint32_t, LiveFirstCast> firstCasts;
    std::vector<EmoteEvent> emotes;

    CombatDatabase combat;
    ResourceDatabase resources;
    AbsorbDatabase absorbs;
    DispelDatabase dispels;
    AvoidanceDatabase avoidance;
    DeathDatabase deaths;
    AuraDatabase auras;

    // The pull's start and end. A past segment counts from its own start, the
    // live view from the start of the log. An end still open is INT32_MAX.
    std::pair<int32_t, int32_t> window() const;

    static std::shared_ptr<const CombatView> make(std::shared_ptr<const LiveLogSession::Snapshot> log,
                                                  std::optional<PullSegment> past,
                                                  CombatDataBundle data, LogNames names);

private:
    ActorMap actors_;  // combat and resources read it
};

// Turns what a LiveLogSession reads into views to draw. The live one is made
// on the thread that polls the log; a past segment is read by a worker of its
// own, so neither holds up the drawing.
//
//   stats.refresh(session);                // polling thread, after new data
//   if (auto view = stats.shown()) ...     // drawing thread
//
class LiveCombatStats {
public:
    LiveCombatStats();
    ~LiveCombatStats();

    LiveCombatStats(const LiveCombatStats&) = delete;
    LiveCombatStats& operator=(const LiveCombatStats&) = delete;

    // Makes the live view anew. Only from the session's own thread.
    void refresh(const LiveLogSession& session);

    // Forgets the log and any segment picked in it
    void reset();

    // Shows a past segment of the log in the live view. Picking another one,
    // or going back to live, drops a reading that isn't finished.
    void selectPastPull(size_t pullIndex, std::unordered_set<uint32_t> trackedDefensives);
    void selectLive();

    // Never null
    std::shared_ptr<const CombatView> live() const;
    // What was selected last; null while it is still being read
    std::shared_ptr<const CombatView> shown() const;

private:
    struct Reading {
        std::shared_ptr<const LiveLogSession::Snapshot> log;
        PullSegment segment;
        std::unordered_set<uint32_t> trackedDefensives;
        uint64_t number = 0;
    };

    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::shared_ptr<const CombatView> live_;
    std::shared_ptr<const CombatView> past_;
    bool showsPast_ = false;
    uint64_t selection_ = 0;           // the number of the last one made
    std::optional<Reading> wanted_;    // for the worker to take
    bool stopping_ = false;
    std::thread worker_;               // started by the first past segment

    void readPastPulls();
};
