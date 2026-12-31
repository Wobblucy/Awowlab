#pragma once

#include "UI/Panels/WarcraftLogs/ReportStrip.h"
#include "Core/GameSpellNames.h"
#include "Core/Tools/BaselineRun.h"
#include "UI/LandingPage/RecentFights.h"
#include "Core/FightIndex.h"
#include "Core/SetupProbe.h"
#include "Core/Cleanup.h"
#include <future>
#include <climits>
#include "Core/UpdateCheck.h"
#include "Core/Version.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Text.h"
#include "AwlUI/GroupedList.h"
#include <string>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace warcraftlogs {
    class ResponseCache;
}

enum class LandingPageChoice {
    None,
    LocalFile,
    WarcraftLogs,
    CachedFight,    // User selected a cached fight
    ImportSnapshot, // Open localFilePath, an .awsnap or .awplan file, or ask for one when it is empty
    LoadPendingFile, // Load file received from another instance
    ExitForUpdate,  // Exit app to run updater
    OverlayMode,    // Launch real-time combat overlay
    // Compare a pull against a reference. Preparing a reference comes first -
    // the other two are inert until at least one exists.
    PrepareMentor,      // Cached report -> pick a player -> reference
    PrepareMentorLocal, // Same, from a combat log on disk
    CompareReports,  // Reference vs a recorded log
    CompareLive,     // Reference vs each pull as it happens
    // Export a fight's tables as a zip. The fight is picked with the same
    // cached-report and local-log pickers the rest of the page uses.
    PackageForAnalysis,
    // A combat log from the recent list: open localFilePath, and go straight
    // to the pull starting at localPullStartMs when it is set
    RecentLog,
    // What a boss's abilities look like, played without a log
    BossPreview,
    // Repeated mistakes across every pull of a boss
    ProgressReport,
    // Plans of fights: who stands where and when
    FightPlanner,
    // Where WoW's Logs folder is, for an install outside the default place
    ChooseLogsFolder,
    Exit
};

// What a tool run ended with, shown in the strip under the home page's bar
struct ToolResult {
    bool open = false;
    bool ok = false;
    std::string caption;   // the tool, "Package a fight for AI"
    std::string file;      // the file it wrote, shown in monospace
    std::string status;
    std::string path;      // for Show in folder, or the file to try again with
    LandingPageChoice again = LandingPageChoice::None;   // what Try again does; None: pick a fight to package
};

struct LandingPageResult {
    LandingPageChoice choice = LandingPageChoice::None;
    std::string warcraftLogsUrl;  // If WarcraftLogs chosen, contains the URL/report ID
    bool useUserAuth = false;     // Whether to use user OAuth token
    std::string accessToken;      // User access token if authenticated

    // Cached fight selection (when choice == CachedFight)
    std::string cachedReportCode;
    int32_t cachedFightId = -1;

    // Which stored reference the comparison should run against. Set for
    // CompareReports and CompareLive; the encounter also tells CompareReports
    // which cached fights are worth offering as the log to measure.
    uint32_t benchmarkEncounterId = 0;
    uint16_t benchmarkSpecId = 0;
    std::string benchmarkEncounter;     // the boss's name, as the home page shows it

    // A combat log picked on the page rather than in the file dialog. Set
    // for RecentLog, and for LocalFile and
    // PrepareMentorLocal when they come from a recent log's row.
    std::string localFilePath;
    int32_t localPullStartMs = INT32_MIN;   // INT32_MIN: let the user pick the pull
};

class UILandingPage {
public:
    UILandingPage();
    ~UILandingPage() = default;

    // Render the landing page. Returns true if a selection was made.
    bool render();

    // Get the user's choice
    LandingPageResult getResult() const { return result_; }

    // What a tool run ended with, in the strip under the bar
    void setToolResult(const ToolResult& result) { toolResult_ = result; }
    // Player names the page began to show since the last call. Their Chinese,
    // Japanese or Korean glyphs are loaded between frames.
    std::vector<std::string> takeNewNames() { return std::exchange(newNames_, {}); }

    // A message across the top of the page, such as a fight that failed to
    // open. An empty text clears it.
    void setNotice(awlui::Status status, const std::string& text) {
        noticeStatus_ = status;
        noticeText_ = text;
    }

    // Reset for re-display
    void reset();

    // Set response cache for browsing cached fights
    void setResponseCache(warcraftlogs::ResponseCache* cache);

    // Get number of cached fights (for UI display)
    size_t getCachedFightCount() const;


#if AWOWLAB_UI_CAPTURE
    // Season baselines: the form, or a run shown `seconds` in with this
    // progress (and its result in the strip once finished). No run starts.
    void showBaselineForCapture(const awow::baseline::Progress* progress, double seconds) {
        openBaseline();
        if (!progress) return;
        baselineProgress_ = *progress;
        baselineShowRun_ = true;
        baselineStartedAt_ = awlui::Now() - seconds;
        baselineEndedAt_ = progress->finished ? awlui::Now() : 0.0;
        if (progress->finished) showBaselineResult();
    }

    // The report strip in a given state, as if this link had been pasted
    void showReportStripForCapture(ReportStrip::State state, const std::string& link, const std::string& message) {
        reportStrip_->showForCapture(state, link, message);
        std::snprintf(pasteBuffer_, sizeof(pasteBuffer_), "%s", link.c_str());
        lastPaste_ = pasteBuffer_;
    }

    // Forgets what the page keeps for the session (More tools open), so
    // every screen starts the same
    static void resetSessionForCapture();

    // Recent fights from these instead of the fight index, listed as of
    // `nowMs`, with the cache said to hold `cachedCount` fights
    void setRecentFightsForCapture(std::vector<IndexedSource> sources, int64_t nowMs, size_t cachedCount) {
        fightIndex_.setSources(std::move(sources));
        countCachedFights();
        scanStarted_ = false;   // the cleanup reads kinds from the index
        captureNowMs_ = nowMs;
        captureCachedCount_ = cachedCount;
        textLocale_ = -1;
    }
#endif

    // Sizes and positions for this frame, from the window size and what the
    // page has to show. Public so the layout rules can be read in one place.
    struct Layout {
        float scale = 1.0f;
        ImVec2 origin{0, 0};
        float width = 0.0f;
        float height = 0.0f;
        float margin = 32.0f;
        float bar = 52.0f;          // the command bar across the top
        float footer = 32.0f;
        float rowHeight = 40.0f;
        float dayHeight = 30.0f;
        float strip = 0.0f;         // the report strip under the bar, 0 when closed
        float bannerHeight = 0.0f;  // the notice or spell names banner, 0 when none
        float contentTop = 0.0f;    // under the bar and any banner
        float tools = 300.0f;       // the tools column's width
        bool toolsAsMenu = false;   // under 1100 wide: the tools fold into a menu
        float toolsLeft = 0.0f;
        float listLeft = 0.0f;
        float listRight = 0.0f;
        bool filtersWrapped = false; // the filter menus go on a line under the tabs
        float pickBar = 0.0f;       // the pick bar's height, 0 when not picking
        float tabsTop = 0.0f;
        float headerTop = 0.0f;     // the column labels
        float listTop = 0.0f;
        float bottom = 0.0f;        // content ends here, above the footer
        bool narrowBar = false;     // the paste field gives way to a button
    };

    // A saved reference as the tools column lists it
    struct ReferenceLine {
        std::string name;
        std::string detail;         // "Fury · Vashnik the Malignant"
        uint32_t colour = 0;        // the player's class colour
        uint32_t encounterId = 0;
        uint16_t specId = 0;
        std::string encounter;      // the boss's name
        std::string spec;           // "Fury"
        std::string length;         // the reference pull's length
        int64_t lastUsedMs = 0;
    };
    // Indexes into referenceLines_, most recently used first
    std::vector<int> referencesByUse_;
    void orderReferencesByUse();

#if AWOWLAB_UI_CAPTURE
    // The first-run check shows this, not what this machine's install says
    void setSetupForCapture(SetupProbe probe) {
        setup_ = std::move(probe);
        setupProbed_ = true;
        setupFixed_ = true;
    }

    // Screens show these references, whatever the machine running the
    // capture has saved
    void setReferencesForCapture(std::vector<ReferenceLine> lines) {
        referenceLines_ = std::move(lines);
        orderReferencesByUse();
        referenceCount_ = referenceLines_.size();
        referencesCounted_ = true;
        textLocale_ = -1;
    }
#endif

private:
    Layout computeLayout() const;
    bool gameNamesWanted() const;
    bool gameNamesOffered() const { return gameNames_.available() && !gameNamesFailed_; }
    bool gameFolderWanted() const;
    void chooseGameFolder();
    void declineSpellNames();
    void lookForGameNames();
    void pollGameNames();
    void buildGameNamesText();

    void renderCommandBar(const Layout& layout);
    void renderBanner(const Layout& layout);
    void renderLedger(const Layout& layout);
    void renderTabs(const Layout& layout);
    void renderFirstRun(const Layout& layout);
    void renderRecentList(const Layout& layout);
    void renderNoMatches(const Layout& layout, ImVec2 pos);
    void clearFilters();
    RecentFilter defaultFilter() const;
    void loadFilters();
    void saveFilters() const;
    void openRecentRow(const RecentRow& row, int pull, LandingPageChoice choice);
    void renderRowMenu();
    void removeRecentLog(const std::string& path);
    void rebuildRecent();
    size_t cachedFightCount() const;
    void renderFooter(const Layout& layout);
    void renderReportStrip(const Layout& layout);
    void loadFromStrip();
    void renderAccount(float right, float midY);

    // The tools column, or the same sections in the Tools menu
    void renderTools(const Layout& layout);
    void toolsSections(float width);
    void toolsReferences(float width);
    void toolsPreview(float width);
    void toolsOverlay(float width);
    void toolsExport(float width);
    void toolsCleanup(float width);
    void purgePanel(float width);

    // The cleanup: a scan of the cache and logs, and purges, both off the UI
    // thread
    void startCleanupScan();
    void pollCleanup();
    cleanup::Choice cleanupChoice() const;
    void updatePurgePreview();
    void removeDeadLogs();
    std::future<cleanup::Scan> scanJob_;
    std::future<cleanup::Result> purgeJob_;
    cleanup::Scan scan_;
    bool scanStarted_ = false;
    bool scanned_ = false;
    bool cleanupOpen_ = false;
    bool scrollToPurge_ = false;
    int cleanupKind_ = 0;     // tab: All, Raid, Mythic+, Other
    int cleanupSource_ = 0;   // WarcraftLogs, Local logs, Both
    int cleanupDays_ = 1;     // 30, 90, 180 or 365 days
    std::unordered_set<std::string> purgePreview_;   // the reports and logs it would take
    awlui::Status cleanupStatus_ = awlui::Status::Success;
    std::string cleanupStatusText_;

    // What the user's WoW install says about logging, read when the
    // first-run check shows
    SetupProbe setup_;
    bool setupProbed_ = false;
    bool setupFixed_ = false;   // a capture's, not to be read again

    // Compare a pull: the references on the left, the chosen one's boss's
    // pulls on the right, in place of the list
    enum class HomeView { List, Compare, Baseline, Settings };
    // App-wide settings: logs folder, text size, language, files,
    // WarcraftLogs, version
    void renderSettings(const Layout& layout);
    void openSettings();
    // The language menu's change, from the bar or Settings
    void setLanguage(int locale);
    HomeView view_ = HomeView::List;
    void openCompare(int reference);
    void buildCompareRows();
    void renderCompare(const Layout& layout);
    void renderPrepareSourceMenu();

    // Season baselines: the choices and what a run will cost, then the run's
    // steps, then its result in the strip under the bar
    void openBaseline();
    void renderBaseline(const Layout& layout);
    void renderBaselineForm(float left, float width);
    void renderBaselineRun(float left, float width);
    void baselineChanged();
    void pollBaseline();
    void showBaselineResult();
    std::string toolsFolder() const;
    void renderToolStrip(const Layout& layout);
    std::vector<std::string> baselineClasses_;
    std::vector<ImVec4> baselineClassColours_;
    int baselineClass_ = 0;
    std::vector<uint16_t> baselineSpecs_;
    std::vector<std::string> baselineSpecNames_;
    int baselineSpec_ = 0;
    std::vector<std::string> baselineTrees_;   // "Every tree" first
    int baselineHero_ = 0;
    int baselineContent_ = 0;
    // Starts a run of the chosen baseline: Start, Continue, and carrying on
    // after a pause
    void startBaselineRun();
    // 0 for every encounter of the season, else 1 + an index into the list
    int baselineEncounter_ = 0;
    std::vector<awow::baseline::SeasonEncounterChoice> baselineEncounters_;
    std::vector<std::string> baselineEncounterNames_;
    awow::baseline::Plan baselinePlan_;
    awow::baseline::Choice baselineChoice_;
    std::unique_ptr<awow::baseline::Run> baselineRun_;
    awow::baseline::Progress baselineProgress_;
    std::vector<std::string> newNames_;
    bool baselineShowRun_ = false;     // the run's steps, rather than the form
    double baselineStartedAt_ = 0.0;
    double baselineEndedAt_ = 0.0;
    std::future<std::string> seasonRebuild_;
    std::string seasonNote_;
    bool seasonNoteBad_ = false;

    // A finished tool run's result, in the strip under the bar
    ToolResult toolResult_;
    int compareRef_ = 0;        // the reference chosen, in referenceLines_
    int deletingRef_ = -1;      // the reference whose delete is being asked
    RecentFights compareRows_;
    awlui::GroupedList compareList_;
    std::vector<std::string> compareKeys_;
    std::vector<int> compareGroupRows_;
    std::unordered_set<std::string> compareNames_;
    std::string compareClass_;  // the reference's class, to grey groups without one

    // Strings formatted once per language rather than every frame
    void refreshText();

    LandingPageResult result_;

    // The WarcraftLogs link field and the strip under the bar
    std::unique_ptr<ReportStrip> reportStrip_;
    char pasteBuffer_[512] = {0};
    std::string lastPaste_;          // to see the field change while the strip is open
    float pasteTextX_ = 0.0f;        // where the field's text starts, for the strip
    bool stripOpenAtStart_ = false;  // Esc closed the strip this frame; it mustn't quit too
    std::string pointsShort_;        // the footer's points this hour, formatted when it changes
    int pointsShown_ = -1;

    // How many report fights are downloaded, counted when the cache or the
    // index changes rather than every frame
    size_t cachedCount_ = 0;
    void countCachedFights();

    // Choosing a fight from the list for something other than a replay
    enum class PickPurpose { None, Reference, Package };
    PickPurpose pick_ = PickPurpose::None;


    bool moreToolsRequested_ = false;

    awlui::Status noticeStatus_ = awlui::Status::Error;
    std::string noticeText_;


    // The stored references; read when the page opens and when the picker
    // closes, since listing them reads every reference file
    size_t referenceCount_ = 0;
    bool referencesCounted_ = false;
    std::vector<ReferenceLine> referenceLines_;

    std::string updaterArgs_;  // Arguments to pass to updater

    // Spell names in the app's language: read from the player's game when it
    // has them, else a pack to download (Korean only)
    game_files::SpellNameSetup& gameNames_ = gameSpellNames();
    int gameNamesLocale_ = -1;                  // the language it was last asked about
    bool gameNamesFailed_ = false;              // so it isn't offered again until asked

    // Formatted strings, rebuilt when the language or the counts change
    int textLocale_ = -1;
    size_t textCachedCount_ = static_cast<size_t>(-1);
    size_t textReferenceCount_ = static_cast<size_t>(-1);
    std::string referencesSaved_;
    std::string gameNamesText_;

    // Every fight seen, the recent rows built from it, and the widths of
    // their measured columns
    FightIndex fightIndex_;
    RecentFights recent_;
    warcraftlogs::ResponseCache* responseCache_ = nullptr;
    float timeColumn_ = 0.0f;
    float resultColumn_ = 0.0f;
    float badgeColumn_ = 0.0f;
    float countColumn_ = 0.0f;
    int menuRow_ = -1;   // the row whose menu is open
    ImVec2 menuAnchorMin_{0, 0};   // what that menu opens under
    ImVec2 menuAnchorMax_{0, 0};
    // What the user picked; a sub-filter is kept while its kind is off, but
    // only applied while it is on
    RecentFilter recentFilter_;
    bool filtersLoaded_ = false;
    bool filtersApplied_ = false;   // any filter is changing the list
    bool scrollRecentToTop_ = false;
    // Measured when the list is rebuilt: the tab counts, the widest the
    // filter menus can be in this language, and the key level choices,
    // highest first
    std::string tabCounts_[4];
    float filterMenusMaxW_ = 0.0f;
    std::vector<int> keyLevelsDesc_;
    std::vector<std::string> keyLabels_;
    std::vector<ImVec4> keyColours_;
    std::string dateLabels_[5];
    // This season's bosses and dungeons
    SeasonFights season_;
    double seasonCheckedAt_ = -10.0;
    std::string orderLabels_[2];
    // The list laid out under its days or bosses, from each group's key and
    // row count; under encounter order it remembers which bosses are open
    awlui::GroupedList list_;
    std::vector<std::string> groupKeys_;
    std::vector<int> groupRows_;
    // Encounters that have a stored reference, for "Compare with a reference"
    std::vector<uint32_t> referenceEncounters_;

#if AWOWLAB_UI_CAPTURE
    int64_t captureNowMs_ = 0;
    size_t captureCachedCount_ = 0;
#endif

    // Whether a newer version is out: the button that asks, and the banner
    // that says so
    awow::update_check::Status update_;
    bool updateAsked_ = false;    // the user pressed the button, so any answer is shown
    bool updateInBar_ = false;    // the top bar had room for the button
    bool updateBannerWanted() const;
    void renderUpdateBanner(float width);
    std::string updateButtonLabel() const;
    void updateButton(const std::string& label, awlui::ButtonVariant variant);

    // Closes the app and starts the updater
    void launchUpdater(const std::string& args);
};
