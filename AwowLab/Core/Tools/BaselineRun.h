#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// Season baselines: the top ranked pulls of one spec this season, fetched from
// WarcraftLogs and written as one analysis package. The work runs on its own
// thread so the window keeps drawing; the page reads its progress each frame.
namespace awow::baseline {

// Which content a baseline is taken from. Dummy is its own choice rather than
// a variant of the others: a dummy has no mechanics and no forced movement, so
// it shows the priority unobstructed, where an encounter shows the same
// priority surviving a real pull. Averaging the two would describe neither.
enum class Content : uint8_t { Dungeon, Raid, Dummy };

struct Choice {
    uint16_t specId = 0;
    std::string className;      // "Demon Hunter", for showing the user
    std::string apiClassName;   // "DemonHunter", which is what the API accepts
    std::string specName;       // "Arms"
    std::string heroTree;       // "Colossus"; empty means every hero tree
    Content content = Content::Dungeon;
    // One boss or dungeon (its WarcraftLogs encounter id); 0 for every one
    // of the season. One encounter costs a fraction of the points.
    int32_t encounterId = 0;
};

// The season's encounters of a kind, from the season list on disk (empty
// when there is none yet), for choosing one
struct SeasonEncounterChoice {
    int32_t id = 0;
    std::string name;
};
std::vector<SeasonEncounterChoice> seasonEncounters(Content content);

// Class names in alphabetical order, and the playable specs of one, built
// from the spec table so they can't drift from what getClassName reports
std::vector<std::string> classNames();
std::vector<uint16_t> specsOfClass(const std::string& className);
Choice choiceFor(uint16_t specId, const std::string& heroTree, Content content);

// The run's file name, without the folder: baseline_fury_dungeons_2026-11-02.zip
std::string zipName(const Choice& choice);

// What a run would do, worked out from what is on disk before it starts
struct Plan {
    bool haveSeason = false;    // the season list is on disk
    std::string seasonName;     // the first zone's name
    int encounters = 0;         // bosses, dungeons or dummy configurations
    int rankingsSaved = 0;      // of them, with a ranking list on disk
    int pulls = 0;              // pulls a run would download, at most 3 per encounter
    int pullsSaved = 0;         // of them, already in the report cache
    int points = 0;             // the user's points the rest would cost, about
    int64_t seasonListAtMs = 0; // when the season list was fetched
};
Plan plan(const Choice& choice);

enum class Step : uint8_t { Season, Rankings, Pulls, Zip, Done };

// Why a run ended without a package. Set where it happened, never read from
// message text by the page.
enum class Failure : uint8_t {
    None,
    Stopped,      // the user stopped it
    SignIn,       // WarcraftLogs refused the sign-in
    Network,      // the season list couldn't be fetched
    NoSeason,     // the listing has no current season of this kind
    NoRankings,   // no ranked pulls came back
    PointsSpent,  // the hour's points ran out part way
    Paused,       // this batch's share of the hour's points is used; the
                  // downloads so far are saved and the next run goes on
    NoFights,     // every pull was skipped
    Write,        // the zip couldn't be written
};

// A pull or encounter left out of the package, with why
enum class SkipReason : uint8_t { NoRankingList, ReportUnreadable, NotInReport, EmptyDownload, Failed };
struct Skipped {
    SkipReason reason = SkipReason::Failed;
    std::string encounter;
    std::string player;     // empty for an encounter with no ranking list
    std::string detail;     // the server's words, when it gave any
};

struct Progress {
    Step step = Step::Season;
    bool seasonFromDisk = false;
    std::string seasonName;
    int encounters = 0;
    int rankingsDone = 0;
    int rankingsSaved = 0;
    int pullsTotal = 0;
    int pullsDone = 0;
    int pullsSaved = 0;
    std::string currentEncounter;
    std::string currentPlayer;
    std::vector<Skipped> skipped;

    bool finished = false;
    Failure failure = Failure::None;
    std::string detail;         // the server's or the file system's words
    std::string zipPath;
    size_t fileCount = 0;
    uint64_t zipBytes = 0;
    int fights = 0;

    // Points spent since the page last took them, and when they reset; the
    // page adds them to the hour's tally on its own thread
    int pointsSpent = 0;
    int64_t pointsResetAt = 0;
    // When Paused: when the points refill, Unix seconds, for carrying on
    int64_t resumeAt = 0;
};

class Run {
public:
    Run() = default;
    ~Run();
    Run(const Run&) = delete;
    Run& operator=(const Run&) = delete;

    // Starts the run on its own thread. `folder` is where the zip goes;
    // `token` is the stored WarcraftLogs sign-in.
    void start(const Choice& choice, const std::string& folder, const std::string& token);
    // Asks the run to end after the request under way
    void stop() { stop_ = true; }
    bool running() const { return thread_.joinable() && !done_; }
    bool stopping() const { return stop_; }

    // Copies the progress when it changed since the last call and hands over
    // the points spent meanwhile. Returns false when nothing changed.
    bool poll(Progress& out);

private:
    void work(Choice choice, std::string folder, std::string token);
    template <typename Change>
    void update(Change change) {
        std::lock_guard<std::mutex> lock(mutex_);
        change(progress_);
        ++version_;
    }

    std::thread thread_;
    std::atomic<bool> stop_ = false;
    std::atomic<bool> done_ = false;
    std::mutex mutex_;
    Progress progress_;
    uint64_t version_ = 0;
    uint64_t seen_ = 0;
};

}  // namespace awow::baseline
