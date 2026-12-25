#pragma once

#include "Core/Progress/Assignments.h"
#include "Core/Progress/ProgressLogs.h"
#include "Core/Progress/ProgressReport.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// Puts a boss's report card together in the background: looks through the
// logs for pulls, reads the ones of the chosen boss, and builds the card. The
// page asks for `state` each frame and never waits.
namespace progress {

// A raid boss at one difficulty, as the logs have it
struct Boss {
    uint32_t encounterId = 0;
    uint32_t difficulty = 0;
    std::string name;
    int pulls = 0;
    int kills = 0;
    int64_t lastAtMs = 0;
};

struct Card {
    uint32_t encounterId = 0;
    uint32_t difficulty = 0;
    ProgressReport report;
    // Where each pull is, by PullLine::source: the log and the pull's start in it
    struct Place {
        std::string log;
        int32_t startMs = 0;
    };
    std::vector<Place> places;
    int unreadable = 0;          // pulls whose log is gone or cut short
    // The raid's note held against the pulls, or without one what the raid
    // usually does, which `habits` has as a note to copy
    Assignments plan;
    bool fromNote = false;
    std::string habits;
};

// Fills in the card's report and plan. `notes` are the raid's own, as
// `writeHistory` has them, or empty.
void fillCard(Card& card, const std::vector<PullFacts>& pulls, const EncounterNorm* norm, const std::string& bossName,
              const std::string& notes);

class ProgressReader {
public:
    // `cache` keeps what was read, `norms` is data/encounter_norms.json
    ProgressReader(std::filesystem::path cache, const std::filesystem::path& norms);
    ~ProgressReader();
    ProgressReader(const ProgressReader&) = delete;
    ProgressReader& operator=(const ProgressReader&) = delete;

    // Folders and single logs to look through, again if already done: only
    // what is new is read
    void look(std::vector<std::filesystem::path> places);

    // The boss to put together; the card comes with `state` when it is ready
    void open(uint32_t encounterId, uint32_t difficulty);

    // The raid's note for a boss from now on. It is kept with the pulls and the
    // notes before it; an empty text takes the last one away again. An open
    // card is put together again.
    void setNote(uint32_t encounterId, uint32_t difficulty, const std::string& text);
    void setNote(uint32_t encounterId, uint32_t difficulty, const std::string& text, int64_t pastedAtMs);

    struct State {
        bool looking = false;
        float looked = 0.0f;                         // 0 to 1
        std::shared_ptr<const std::vector<Boss>> bosses;   // the last pulled first
        bool reading = false;
        int read = 0;
        int toRead = 0;
        std::shared_ptr<const Card> card;            // null until ready
    };
    State state() const;

private:
    void lookThrough();
    void makeCards();
    // The logs with this boss in them, and its pulls, from what is known
    std::vector<std::pair<LogFile, LoggedPull>> pullsOf(uint32_t encounterId, uint32_t difficulty) const;
    std::filesystem::path noteFile(uint32_t encounterId, uint32_t difficulty) const;
    void countBosses();                              // with mutex_ held

    std::filesystem::path cache_;
    EncounterNorms norms_;

    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::atomic<bool> stop_{false};

    std::vector<std::filesystem::path> places_;
    bool lookAgain_ = false;
    bool looking_ = false;
    std::atomic<uint64_t> bytesDone_{0};
    uint64_t bytesTotal_ = 0;
    std::vector<LogFile> logs_;
    uint64_t logsVersion_ = 0;
    std::shared_ptr<const std::vector<Boss>> bosses_ = std::make_shared<std::vector<Boss>>();

    uint32_t wantedEncounter_ = 0;
    uint32_t wantedDifficulty_ = 0;
    uint64_t wantedVersion_ = 0;                     // goes up with each `open`
    bool reading_ = false;
    std::atomic<int> read_{0};
    int toRead_ = 0;
    std::shared_ptr<const Card> card_;

    std::thread looker_;
    std::thread maker_;
};

}  // namespace progress
