#pragma once
#include <climits>
#include <cstdint>
#include <string>
#include <memory>
#include <optional>
#include "UnifiedSettings.h"

#include <functional>

struct ExtractedData;
class UIManager;
class LogSession;
class FightIndex;

namespace awow {
    class SingleInstance;
}
namespace awow::analysis {
    struct FightData;
    enum class PackageSource;
}

namespace fight_plan {
    class NameBook;
    struct FightPlan;
}
namespace planner {
    class PlannerScreen;
}

namespace warcraftlogs {
    class WarcraftLogsSession;
    class ResponseCache;
}

#if AWOWLAB_UI_CAPTURE
namespace ui_capture {
    struct Options;
}
#endif

class Application {
public:
    Application(int width, int height, const std::string& title);
    ~Application();

    // Non-copyable
    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;

    // Run the application, returns exit code
    int run();

    // Set initial snapshot to open (skips landing page)
    void setInitialSnapshot(const std::string& filepath);

#if AWOWLAB_UI_CAPTURE
    // Opens the window at the capture size and saves screenshots of the
    // requested screens instead of running the app. Returns the exit code.
    int runUiCapture(const ui_capture::Options& options);
#endif

private:
    // Opens a combat log: from the fight index when it knows this log (no
    // scan), else by scanning it. `pullChosen` says a pull was picked
    // already, so a log that has grown since it was indexed needn't be
    // scanned for a list nobody will look at.
    bool loadCombatLog(const std::string& filepath, bool pullChosen = false);
    bool runEncounterLoop();

    // The index of the pull picked on the home page in the open log, once;
    // empty when none was picked or it isn't in the log any more
    std::optional<size_t> takePendingPull();

    // The fight index (every fight seen, for the home page and the cache
    // browser): load it, apply `change`, save it
    void updateFightIndex(const std::function<void(FightIndex&)>& change);

    // A cached report's pulls into the fight index. `opened` marks it as just
    // opened by the user; otherwise it is listed by when it was cached.
    void indexCachedReport(const warcraftlogs::ResponseCache& cache, const std::string& code, bool opened);

    // Who was in the pull just parsed, into the fight index
    void indexParsedPlayers(bool fromReport, const std::string& source, int32_t pull,
                            const ExtractedData& data);

    // Pick a combat log, pick an encounter in it, pick whose pull it is, then
    // write that fight out as a zip for an AI to read. Reuses the file dialog
    // and encounter selector the replay flow uses, so the only new decision is
    // which player the package is about.
    // Packages one pull of a log for AI: the pull starting at pullStartMs,
    // for a player picked from it
    bool runPackageForAnalysis(const std::string& filepath, int32_t pullStartMs);
    // Writes one fight's package and shows the result on the home page
    bool writeAnalysisPackage(awow::analysis::FightData& fight, awow::analysis::PackageSource source,
                              const std::string& playerName);

    // Import the snapshot another instance handed over, if it sent one.
    // True when a snapshot was opened and viewed.
    bool importPendingSnapshot();

    bool runWarcraftLogsFlow(const std::string& urlOrCode, const std::string& cachedAccessToken = "");
    bool runWarcraftLogsFlowWithFight(const std::string& reportCode, int32_t fightId);
    // Open one fight of the report in wclSession_. pickAnother is set when the
    // replay closed asking for the report's fight list again.
    bool playWarcraftLogsFight(int32_t fightId, bool& pickAnother);

    // Build a reference from one picked player in already-parsed events, walk
    // the user through classification, then re-cut the profile so the fresh
    // rulings reach the numbers. Shared by the local-log and report prepare
    // paths; the origin comes from whatever setLoadedSource recorded when the
    // log was opened.
    void prepareMentorFrom(const ExtractedData& data,
                           const std::string& playerGuid,
                           const std::string& playerName,
                           uint16_t specId);

    // Re-read the events a stored reference was cut from, following the
    // origin it recorded (a cached report or a local log). False when the
    // origin is missing or the source could not be reached; `data` is only
    // meaningful when it returns true.
    bool loadMentorSourceEvents(ExtractedData& data);

    // Re-open the log a stored reference was cut from and walk the prepare
    // steps against it again.
    //
    // The profile records where it came from precisely so this is possible
    // without asking the user to find the same report, fight and player a
    // second time. Returns false when the origin is missing (an older profile
    // saved before origins were recorded) or the source could not be reached.
    bool reopenMentorPrepare();

    // Show the report card, then act on any rebuild it asked for. The card
    // can only request; re-opening a log or report is this layer's job.
    void showBenchmarkReport();
    // Shows a snapshot, or a plan (.awplan) in the planner. False when a snapshot couldn't be opened; what is wrong with
    // a plan is on the planner's page.
    bool runSnapshotImport(const std::string& filepath);
    bool showSnapshot(const std::string& filepath, std::string& next);
    // The Fight Planner: its page and the plans opened from it, until the user goes home. Starts with `file`, when there
    // is one.
    // `watch`: the file is shown as a replay first
    void runPlanner(std::filesystem::path file, bool watch = false);
    // Reads the pull the planner's page asks for, and gives it what a plan can use of it
    void readPullFor(planner::PlannerScreen& screen);
    // Shows a plan, and each new version of its file, until the user leaves it. False when it can't be opened.
    // True when the plan is to be shown again: it was left for the replay, and that for the plan
    enum class PlanEnd : uint8_t { Failed, Left, Again, Pull };      // Pull: to pick one to hold against it
    struct HeldPull;                     // a pull held against a plan
    void readNight(HeldPull& held);      // the other pulls of its night that need no download
    PlanEnd runPlan(const std::filesystem::path& file, bool fresh, fight_plan::NameBook& names, HeldPull& held);
    // That pull as any other, with what the plan wants drawn over it
    PlanEnd watchPull(const HeldPull& held, fight_plan::FightPlan plan, double at);
    // Reads a pull of a log or a report, and shows it unless takePull_ takes it. False when it can't be read.
    bool openPull(const std::string& log, int32_t startMs, const std::string& report, int32_t fight, const std::string& token);
    void startAtMoment();
    PlanEnd endOfReplay() const;
    // The plan as any other pull
    PlanEnd watchPlan(fight_plan::FightPlan plan, double at, const fight_plan::NameBook& names);
    // Starts AwowLabOverlay.exe, or says on the home page why it couldn't
    void launchOverlay();

    // Watch the live combat log and keep the report card on the newest pull
    // of the reference's encounter.
    //
    // No overlay: the only thing being watched for is "a pull of that boss
    // ended", at which point the comparison is re-run and the card - which
    // rebuilds from the session every frame - shows the new numbers.
    void runLiveCompareMode();
    void loadSettings();
    void clearCombatLog();

    int width_;
    int height_;
    std::string title_;

    std::unique_ptr<UIManager> uiManager_;
    std::unique_ptr<LogSession> logSession_;  // Manages log parsing state
    // Start (ms into the log) of the pull a recent-log row asked for
    int32_t pendingPullStartMs_ = INT32_MIN;
    // Where in that pull the replay starts; INT32_MIN: at its beginning
    int32_t pendingMomentMs_ = INT32_MIN;
    // The report pull being opened is packaged for AI rather than replayed
    bool packageNext_ = false;
    // While it is set, a pull that was read goes to it and not into a replay
    std::function<void(const ExtractedData&, int32_t which)> takePull_;      // `which`: its start in the log, or the report's fight
    // The replay on screen was opened from a plan, and goes back to that
    bool fromPlan_ = false;
    // The combat log open now, for indexing the pulls parsed from it
    std::string loadedLogPath_;
    std::unique_ptr<warcraftlogs::WarcraftLogsSession> wclSession_;  // WarcraftLogs API session
    std::unique_ptr<awow::SingleInstance> singleInstance_;  // Single-instance enforcement

    // Initial snapshot to load (set via command-line argument)
    std::string initialSnapshotPath_;
};
