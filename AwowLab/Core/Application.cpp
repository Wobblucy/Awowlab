#include "SessionFilm.h"
#include "Application.h"
#include "Core/CombatLogsFolder.h"
#include "Core/Tools/ToolsFolder.h"
#include "Core/FightIndex.h"
#include "Core/FightIndexSources.h"
#include "FileDialog.h"
#include "AwowLabBuildOptions.h"
#include "Database/AnalysisPackage/PackageBuilder.h"
#include "Models/SeasonZones.h"
#include "Models/Fight.h"
#include "Version.h"
#include "Models/RankingSample.h"
#include "LogSession.h"
#include "WarcraftLogsSession.h"
#include "PerfMonitor.h"
#include "LocalizationManager.h"
#include "SpellNameDatabase.h"
#include "HeroTalents.h"
#include "ErrorLogger.h"
#include "CurrentEncounter.h"
#include "EncounterDataLoader.h"
#include "FileAssociation.h"
#include "ReplayNavigation.h"
#include "SingleInstance.h"
#include "Core/UpdateCheck.h"
#include "Core/Utils/ExecutablePath.h"
#include "Overlay/LiveLogManager.h"
#include "Overlay/PullSegment.h"
#include "Benchmark/BenchmarkSession.h"
#include "Parser/Include/Parser/SpecializationColors.h"
#include "Utils/FileNameUtils.h"

#include <future>
#include <chrono>
#include <algorithm>
#include <cctype>
#include <ctime>
#include <fstream>
#include <functional>
#include <optional>
#include "AwlUI/Layout.h"
#include "Settings/WclSettings.h"
#include "Database/OutputWriter.h"
#include "Database/HasteBuffData.h"
#include "SnapshotManager/include/SnapshotImporter.h"
#include "Core/PlanSession.h"
#include "SnapshotManager/include/SnapshotExporter.h"
#include "AnnotationManager/include/AnnotationTypes.h"  // For Annotation struct
#include "AnnotationManager/include/AutoAnnotationTypes.h"  // For AutoAnnotationTrigger struct
#include "AnnotationManager/include/AutoAnnotationTriggerManager.h"  // For direct access to trigger manager
#include "Database/CooldownModifiers/CooldownModifierRegistry.h"  // For early WCL loading
#include "Parser/Include/Encounter/EncounterScanner.h"
#include "Parser/Include/Encounter/EncounterSegment.h"
#include "UIManager/include/Core/BrowserHelper.h"
#include "UIManager/include/Core/UIManager.h"
#include "UIManager/include/Planner/PlannerScreen.h"
#include "UIManager/include/Planner/PullGuide.h"
#include "UIManager/include/Progress/ProgressScreen.h"
#include "UIManager/include/UI/SpellLinkOpener.h"
#include "UIManager/include/UI/UISettings.h"
#include "UIManager/include/UI/Panels/Navigation/UILandingPage.h"
#include "UIManager/include/UI/Panels/WarcraftLogs/ReportStrip.h"
#include "warcraftlogs_manager/include/Auth/Site.h"
#include "warcraftlogs_manager/include/Storage/ResponseCache.h"
#include "Utils/ExecutablePath.h"
#include <GLFW/glfw3.h>
#include <filesystem>

namespace {
#if AWOWLAB_ENABLE_UPDATER
// Install pending updater if one was staged by the auto-updater
void installPendingUpdater() {
    std::string exeDir = awow::getExecutableDirectory();
    std::filesystem::path pendingPath = std::filesystem::path(exeDir) / "updater" / "pending" / "AwowLabUpdater.exe";
    std::filesystem::path targetPath = std::filesystem::path(exeDir) / "updater" / "AwowLabUpdater.exe";

    if (std::filesystem::exists(pendingPath)) {
        std::error_code ec;
        std::filesystem::copy_file(pendingPath, targetPath,
            std::filesystem::copy_options::overwrite_existing, ec);
        if (!ec) {
            std::filesystem::remove(pendingPath, ec);
            AWOW_LOG_INFO("UPDATER", "Installed pending updater update");
        } else {
            AWOW_LOG_WARNING("UPDATER", "Failed to install pending updater: " + ec.message());
        }
    }
}

// Once at start and once at the end: when the old one has just started the
// app, it is still in use at first
void renewInstaller() {
    std::error_code ec;
    if (awow::update_check::renewInstaller(awow::getExecutableDirectory(), ec)) {
        AWOW_LOG_INFO("UPDATER", "Replaced the old AwowLabUpdater.exe beside the app");
    } else if (ec) {
        AWOW_LOG_WARNING("UPDATER", "Could not replace the old AwowLabUpdater.exe: " + ec.message());
    }
}
#endif

// Report data cached on disk, relative to the working directory
constexpr const char* kWclCacheDir = "./wcl_cache";

// Unix epoch milliseconds
int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

// Home wins if more than one was asked for in the same frame
awow::ReplayExit replayExitReason(const UIManager& ui) {
    if (ui.shouldReturnToLandingPage()) return awow::ReplayExit::ReturnHome;
    if (ui.shouldRefreshEncounters()) return awow::ReplayExit::Refresh;
    if (ui.shouldReturnToEncounterSelector()) return awow::ReplayExit::ChangeEncounter;
    return awow::ReplayExit::Closed;
}

// Used when nothing is saved and the monitor cannot be asked
constexpr int kFallbackWindowWidth = 1280;
constexpr int kFallbackWindowHeight = 720;
// A first-run window takes this share of the primary monitor
constexpr double kDefaultWindowScreenFraction = 0.8;

std::string reportFightUrl(const std::string& reportCode, int32_t fightId) {
    return std::string("https://") + warcraftlogs::site::host() + "/reports/" + reportCode
         + "#fight=" + std::to_string(fightId);
}

// No expiry check: a stale token surfaces as a failed request, which is
// where the sign-in prompt belongs.
std::string storedWclAccessToken() {
    return WclSettings::readFrom(SettingsCache::instance().get()).accessToken;
}

// The points notice: they ran out, and when they come back. The reset time
// is the one the last report request brought back, or failing that the
// stored estimate's.
std::string userPointsSpentText(const warcraftlogs::WarcraftLogsSession& session) {
    const int64_t now = static_cast<int64_t>(std::time(nullptr));
    int64_t resetAt = session.userPointsResetAt();
    if (resetAt <= now) {
        resetAt = awow::wclPointUsage(now).resetsAt;
    }
    return resetAt > now ? LF("wcl.user_points_spent", static_cast<int>((resetAt - now + 59) / 60))
                         : std::string(L("wcl.user_points_spent_unknown"));
}

// Keeps why a WarcraftLogs load failed for the home page's report strip.
// Spent points leave the sign-in alone; a refused sign-in forgets the token.
void noteWclFailure(const warcraftlogs::WarcraftLogsSession* session, const std::string& error) {
    auto& failure = awow::wclLoadFailure();
    if (session && awow::isUserPointsError(error)) {
        failure.kind = awow::WclFailure::Points;
        failure.message = userPointsSpentText(*session);
    } else if (awow::isConnectionError(error)) {   // before the sign-in check: an address can contain "auth"
        failure.kind = awow::WclFailure::Report;
        failure.message = L("wcl.err_no_answer");
    } else if (awow::isSignInError(error)) {
        failure.kind = awow::WclFailure::SignIn;
        failure.message.clear();
        ReportStrip::forgetToken();
    } else {
        failure.kind = awow::WclFailure::Report;
        failure.message = error;
    }
}

// Adds a fight load to the running estimate of the user's WarcraftLogs
// points and keeps the reset time WarcraftLogs sent back with it. A fight
// from the cache cost nothing; one player's events are a page or two.
void noteFightPoints(const warcraftlogs::WarcraftLogsSession& session, int32_t fightId,
                     bool wasCached, bool onePlayer) {
    const int64_t now = static_cast<int64_t>(std::time(nullptr));
    awow::setWclPointsResetAt(session.userPointsResetAt(), now);
    if (wasCached) return;

    int points = 1;
    if (!onePlayer) {
        for (const auto& fight : session.getFights()) {
            if (fight.id == fightId) {
                points = awow::estimateFightPoints(fight.duration(), fight.isMythicPlus());
                break;
            }
        }
    }
    awow::addWclPointUsage(points, now);
}

// Global encounter info for a local log's encounter, read by trigger
// persistence and snapshot export
void publishCurrentEncounter(const EncounterSegment& encounter) {
    auto& current = CurrentEncounter::instance();
    current.set(
        encounter.encounterName,
        encounter.encounterId,
        static_cast<uint16_t>(encounter.difficultyId),
        0,  // mapId will be derived from mapChangeEvents during export
        encounter.endTimestamp_ms - encounter.startTimestamp_ms
    );

    current.setKill(encounter.isSuccess);
    if (encounter.isMythicPlus()) {
        current.setMythicPlusInfo(encounter.keystoneLevel);
    }
}

// Spell names for an analysis package come from the shipped database rather
// than the log, so packages from every source read the same.
std::function<std::string_view(uint32_t)> shippedSpellNameResolver() {
    return [](uint32_t id) -> std::string_view {
        auto& spellDb = SpellNameDatabase::instance();
        return spellDb.hasSpellName(id) ? std::string_view(spellDb.getSpellName(id))
                                        : std::string_view{};
    };
}

// Where the snapshot save dialog opens: the folder used last time, at first
// Documents\AwowLab\Snapshots (made if it isn't there yet)
std::string& lastSnapshotFolder() {
    static std::string folder;
    return folder;
}

std::string snapshotFolder() {
    std::string& folder = lastSnapshotFolder();
    if (folder.empty()) folder = awow::snapshotsFolder();
    return folder;
}

// Snapshot export, the same from every view that can save one
SnapshotSaveResult exportSnapshot(const ExtractedData* data,
                                  const std::vector<Annotation>& annotations,
                                  const std::vector<AutoAnnotationTrigger>& triggers,
                                  const std::vector<CachedAnnotationEvent>& cachedEvents,
                                  int32_t startTimeMs,
                                  int32_t endTimeMs) {
    SnapshotSaveResult saved;
    if (!data) {
        AWOW_LOG_ERROR("EXPORT", "No data available for export");
        saved.outcome = SnapshotSaveResult::Outcome::Failed;
        saved.error = "The pull isn't loaded.";
        return saved;
    }

    const auto& encounter = CurrentEncounter::instance();
    std::string defaultFilename = encounter.generateSnapshotFilename(startTimeMs, endTimeMs);
    const std::string folder = snapshotFolder();
    if (!folder.empty()) {
        const std::u8string full = (std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(folder.c_str()))) / std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(defaultFilename.c_str())))).u8string();
        defaultFilename.assign(full.begin(), full.end());
    }

    std::string outputPath = FileDialog::saveSnapshotFile(defaultFilename);
    if (outputPath.empty()) {
        AWOW_LOG_INFO("EXPORT", "Export cancelled by user.");
        saved.outcome = SnapshotSaveResult::Outcome::Cancelled;
        return saved;
    }
    {
        const std::u8string parent = std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(outputPath.c_str()))).parent_path().u8string();
        lastSnapshotFolder().assign(parent.begin(), parent.end());
    }

    snapshot::ExportOptions options;
    options.windowStartMs = startTimeMs;
    options.windowEndMs = endTimeMs;
    options.encounterId = encounter.getId();
    options.encounterName = encounter.getName();
    options.difficulty = encounter.getDifficulty();
    options.encounterDurationMs = encounter.getDurationMs();
    options.mapId = encounter.getMapId();  // Use the currently loaded map

    snapshot::SnapshotExporter exporter;
    auto result = exporter.exportSnapshot(*data, annotations, triggers, cachedEvents, options, outputPath);

    saved.path = outputPath;
    if (result.success) {
        AWOW_LOG_INFO("EXPORT", "Snapshot exported successfully to: " + outputPath);
        AWOW_LOG_INFO("EXPORT", "  Uncompressed: " + std::to_string(result.uncompressedSize / 1024) + " KB");
        AWOW_LOG_INFO("EXPORT", "  Compressed: " + std::to_string(result.compressedSize / 1024) + " KB");
        saved.outcome = SnapshotSaveResult::Outcome::Saved;
        saved.bytes = result.compressedSize;
    } else {
        // Logged as a warning: the strip already says it wasn't saved
        AWOW_LOG_WARNING("EXPORT", "Snapshot export failed: " + result.errorMessage);
        saved.outcome = SnapshotSaveResult::Outcome::Failed;
        saved.error = result.errorMessage;
    }
    return saved;
}

} // anonymous namespace

Application::Application(int width, int height, const std::string& title)
    : width_(width)
    , height_(height)
    , title_(title)
    , uiManager_(nullptr)
    , logSession_(nullptr)
    , singleInstance_(std::make_unique<awow::SingleInstance>())
{
    singleInstance_->tryAcquire();
    // Wowhead shortcuts open in the browser; offline builds skip this
    // registration and the shortcuts stay hidden
    ui::setSpellLinkOpener([](uint32_t spellId) {
        BrowserHelper::openWowheadSpell(spellId);
    });
    // Initialize the settings cache (loads from disk, migrates legacy if needed)
    SettingsCache::instance().initialize();
    // Move any plain-text WCL token from older builds into DPAPI-protected storage
    awow::moveWclTokenToProtectedStorage();

    // Initialize error logger (log file goes next to executable)
    ErrorLogger::instance().initialize(awow::getExecutableDirectory());

    // Initialize localization (must happen before UI is created)
    auto& locMgr = LocalizationManager::instance();
    if (!locMgr.loadTranslations("data/lang")) {
        AWOW_LOG_WARNING("LOCALE", "Localization files not found in data/lang - using English keys as fallback");
    }

    const auto& settings = SettingsCache::instance().get();
    if (!settings.locale.empty()) {
        auto savedLocale = LocalizationManager::parseLocale(settings.locale);
        if (savedLocale) {
            locMgr.setLocale(*savedLocale);
            if (*savedLocale == Locale::zh_CN) warcraftlogs::site::useChina();
        }
    }

    // Set spell name database directory and locale (lazy loading - names loaded on demand after parsing)
    auto& spellDb = SpellNameDatabase::instance();
    spellDb.setDataDirectory(
        awow::shippedDataFile("", "spellnames/spell_names.csv.gz").parent_path().generic_string());
    spellDb.setPlayerDirectory(awow::getExecutableDirectoryPath() / "spellnames");
    spellDb.setSpellNameLocale(locMgr.getLocale());  // Match UI locale

    // Percentage haste buffs for the spell data version in use. Every log path
    // reads them through the haste tracker, so they are loaded before any is.
    awow::loadHasteBuffs(awow::getExecutableDirectory() + "data\\haste_buffs_" +
                         settings.spellDataVersion + ".json");

    loadSettings();
}

void Application::loadSettings() {
    auto& cache = SettingsCache::instance();
    const auto& settings = cache.get();

    if (settings.windowWidth > 0 && settings.windowHeight > 0) {
        width_ = settings.windowWidth;
        height_ = settings.windowHeight;
        AWOW_LOG_INFO("APP", "Loaded window size from settings: " + std::to_string(width_) + "x" + std::to_string(height_));
    } else {
        // No saved settings - size to a share of the primary monitor
        AWOW_LOG_INFO("APP", "No valid window size in settings, calculating default.");

        // Need to init GLFW temporarily to get monitor info
        if (!glfwInit()) {
            AWOW_LOG_ERROR("GLFW", "Failed to initialize GLFW for screen resolution detection");
            width_ = kFallbackWindowWidth;
            height_ = kFallbackWindowHeight;
        } else {
            GLFWmonitor* primaryMonitor = glfwGetPrimaryMonitor();
            if (primaryMonitor) {
                const GLFWvidmode* mode = glfwGetVideoMode(primaryMonitor);
                if (mode) {
                    width_ = static_cast<int>(mode->width * kDefaultWindowScreenFraction);
                    height_ = static_cast<int>(mode->height * kDefaultWindowScreenFraction);
                    AWOW_LOG_INFO("APP", "Using 80% of screen resolution: " + std::to_string(width_) + "x" + std::to_string(height_)
                              + " (screen: " + std::to_string(mode->width) + "x" + std::to_string(mode->height) + ")");
                }
            }

            if (width_ <= 0 || height_ <= 0) {
                width_ = kFallbackWindowWidth;
                height_ = kFallbackWindowHeight;
                AWOW_LOG_INFO("APP", "Using fallback resolution: " + std::to_string(width_) + "x" + std::to_string(height_));
            }
        }

        cache.get().windowWidth = width_;
        cache.get().windowHeight = height_;
        cache.markDirty();
    }
}

Application::~Application() {
#if AWOWLAB_ENABLE_UPDATER
    awow::update_check::finish();
    renewInstaller();
#endif
    SettingsCache::instance().flush();
}

void Application::setInitialSnapshot(const std::string& filepath) {
    initialSnapshotPath_ = filepath;
}

bool Application::importPendingSnapshot() {
    if (!singleInstance_) {
        return false;
    }

    const std::string pendingPath = singleInstance_->getAndClearPendingFile();
    if (!awow::files::isSnapshotPath(pendingPath) && !awow::files::isPlanPath(pendingPath) && !awow::files::isPagePath(pendingPath)) {
        return false;
    }

    if (!runSnapshotImport(pendingPath)) {
        AWOW_LOG_ERROR("SNAPSHOT", "Failed to import snapshot from another instance: " + pendingPath);
        return false;
    }
    return true;
}

int Application::run() {
#if AWOWLAB_ENABLE_UPDATER
    installPendingUpdater();
    renewInstaller();
    if (SettingsCache::instance().get().lookForUpdates) awow::update_check::start();
#endif

#if AWOWLAB_UI_CAPTURE
    if (session_film::wanted()) session_film::size(width_, height_);
#endif

    // Initialize UI Manager first (needed for landing page)
    uiManager_ = std::make_unique<UIManager>(width_, height_, title_);
    if (!uiManager_->initialize()) {
        AWOW_LOG_ERROR("UI", "Failed to initialize UI Manager - check GPU drivers and Vulkan support");
        return -1;
    }

#if AWOWLAB_UI_CAPTURE
    if (session_film::wanted() && !session_film::begin(*uiManager_)) return 1;
    const bool filming = session_film::wanted();   // leaves this PC's file types alone
#else
    constexpr bool filming = false;
#endif

    // Install single-instance window hook for receiving file paths from other instances
    if (singleInstance_) {
        singleInstance_->installWindowHook(uiManager_->getGlfwWindow());

        // Set up callback so UIManager can check for pending files during render loop
        uiManager_->setPendingFileChecker([this]() {
            return singleInstance_ && singleInstance_->hasPendingFile();
        });
    }

    // Register the .awsnap and .awplan file associations on first run (HKCU, no admin required)
    if (!filming && !awow::FileAssociation::isRegistered()) {
        if (awow::FileAssociation::registerAssociation()) {
            AWOW_LOG_INFO("FILEASSOC", "Registered the file associations");
        } else {
            AWOW_LOG_WARNING("FILEASSOC", "Failed to register the file associations");
        }
    }

    // If initial snapshot was set via command line, load it directly (skip landing page)
    if (!initialSnapshotPath_.empty()) {
        if (runSnapshotImport(initialSnapshotPath_)) {
            initialSnapshotPath_.clear();
        } else {
            AWOW_LOG_ERROR("SNAPSHOT", "Failed to import initial snapshot: " + initialSnapshotPath_);
            initialSnapshotPath_.clear();
        }
    }

    // Create shared ResponseCache for WarcraftLogs (reused across flows)
    warcraftlogs::ResponseCache responseCache(kWclCacheDir);

    // Reports cached before the fight index existed (or by an older
    // version) are indexed once from their saved metadata; no API calls
    {
        FightIndex index;
        index.load();
        bool changed = false;
        for (const std::string& code : responseCache.getCachedReportCodes()) {
            const IndexedSource* known = index.source(code);
            if (known && known->version >= FightIndex::kReportVersion) continue;
            if (!known && responseCache.isSampled(code)) continue;
            if (const auto report = responseCache.loadReport(code)) {
                index.recordReport(code, report->startTime, indexedPullsFromReport(*report),
                                   responseCache.reportCachedAtMs(code));
                changed = true;
            }
        }
        // Pulls whose events are cached but whose group isn't known exactly:
        // the first page of events names every player's spec
        std::vector<std::pair<std::string, int32_t>> unknownGroups;
        for (const IndexedSource& source : index.sources()) {
            if (source.kind != IndexedSource::Kind::Report) continue;
            for (const IndexedPull& pull : source.pulls) {
                if (!pull.playersExact && responseCache.hasCachedFightEvents(source.id, pull.fightId)) {
                    unknownGroups.emplace_back(source.id, pull.fightId);
                }
            }
        }
        for (const auto& [code, fightId] : unknownGroups) {
            if (const auto page = responseCache.loadFightEventsPage(code, fightId, 1)) {
                std::vector<IndexedPlayer> players = indexedPlayersFromEventsPage(*page);
                // One player is a fetch of that player's events alone, which
                // older versions cached in the fight's own place; it says
                // nothing about the group. Recorded as looked at, so the page
                // isn't read again.
                if (players.size() <= 1) players.clear();
                index.recordPlayers(IndexedSource::Kind::Report, code, fightId, std::move(players));
                changed = true;
            }
        }
        if (changed && !index.save()) {
            AWOW_LOG_WARNING("APP", "Could not save the fight index");
        }
    }

    // A failed WarcraftLogs load names its link, so the page can put it back
    const auto noteFailedLink = [](const std::string& url) {
        auto& failure = awow::wclLoadFailure();
        if (failure.kind != awow::WclFailure::None) failure.url = url;
    };

    // Each pass starts at the landing page
    while (true) {
        if (singleInstance_ && singleInstance_->hasPendingFile() && importPendingSnapshot()) {
            continue;  // Return to landing page after viewing
        }

        LandingPageResult landingResult = uiManager_->showLandingPage(&responseCache);

        switch (landingResult.choice) {
            case LandingPageChoice::Exit:
                AWOW_LOG_INFO("APP", "User exited from landing page.");
                return 0;

            case LandingPageChoice::ChooseLogsFolder: {
                // Saved where the overlay keeps it, which is where
                // combatLogsFolder() looks first
                const std::string picked = FileDialog::selectLogsFolder(L("home.choose_folder"),
                                                                        awow::combatLogsFolder().string());
                if (!picked.empty()) {
                    auto& cache = SettingsCache::instance();
                    cache.get().overlayLogsFolder = picked;
                    cache.markDirty();
                }
                continue;  // Back to the landing page, which reads the install again
            }

            case LandingPageChoice::LocalFile:
            case LandingPageChoice::RecentLog: {
                // A recent log's row names its file; otherwise ask
                std::string filepath = landingResult.localFilePath;
                if (filepath.empty()) {
                    AWOW_LOG_INFO("APP", "Opening file browser...");
                    filepath = FileDialog::openCombatLogFile(awow::combatLogsFolder().string());
                }

                if (filepath.empty()) {
                    AWOW_LOG_INFO("APP", "No file selected. Returning to landing page.");
                    continue;  // Return to landing page
                }

                if (!loadCombatLog(filepath, landingResult.localPullStartMs != INT32_MIN)) {
                    AWOW_LOG_ERROR("APP", "Failed to load combat log: " + filepath);
                    continue;  // Return to landing page
                }

                pendingPullStartMs_ = landingResult.localPullStartMs;
                if (!runEncounterLoop()) {
                    return -1;
                }

                clearCombatLog();
                continue;
            }

            case LandingPageChoice::WarcraftLogs: {
                AWOW_LOG_INFO("WCL", "WarcraftLogs URL: " + landingResult.warcraftLogsUrl);
                if (!landingResult.accessToken.empty()) {
                    AWOW_LOG_INFO("WCL", "Using cached access token from dialog.");
                }

                if (!runWarcraftLogsFlow(landingResult.warcraftLogsUrl, landingResult.accessToken)) {
                    AWOW_LOG_ERROR("WCL", "WarcraftLogs flow failed for URL: " + landingResult.warcraftLogsUrl);
                    noteFailedLink(landingResult.warcraftLogsUrl);
                }
                continue;
            }

            case LandingPageChoice::CachedFight: {
                AWOW_LOG_INFO("WCL", "Loading cached fight: " + landingResult.cachedReportCode
                          + " fight " + std::to_string(landingResult.cachedFightId));

                // Passing the fight id skips the fight selector
                if (!runWarcraftLogsFlowWithFight(landingResult.cachedReportCode,
                                                   landingResult.cachedFightId)) {
                    AWOW_LOG_ERROR("WCL", "Failed to load cached fight: " + landingResult.cachedReportCode + " fight " + std::to_string(landingResult.cachedFightId));
                    noteFailedLink(landingResult.cachedReportCode);
                }
                continue;
            }

            case LandingPageChoice::ImportSnapshot: {
                AWOW_LOG_INFO("SNAPSHOT", "Opening snapshot browser...");
                const std::string filepath = !landingResult.localFilePath.empty() ? landingResult.localFilePath
                                                                                  : FileDialog::openSnapshotFile();

                if (filepath.empty()) {
                    AWOW_LOG_INFO("SNAPSHOT", "No snapshot selected. Returning to landing page.");
                    continue;
                }

                if (!runSnapshotImport(filepath)) {
                    AWOW_LOG_ERROR("SNAPSHOT", "Failed to import snapshot: " + filepath);
                }
                continue;
            }

            case LandingPageChoice::LoadPendingFile: {
                // File received from another instance while on landing page
                importPendingSnapshot();
                continue;
            }

            case LandingPageChoice::OverlayMode: {
                launchOverlay();
                continue;
            }

            case LandingPageChoice::BossPreview: {
                AWOW_LOG_INFO("APP", "Opening the boss preview");
                uiManager_->runBossPreview();
                continue;
            }

            case LandingPageChoice::ProgressReport: {
                AWOW_LOG_INFO("APP", "Opening the progress report");
                progress::ProgressScreen screen;
                while (uiManager_->runProgressReport(screen)) {
                    const progress::ProgressScreen::Pick& pick = screen.pick();
                    if (!loadCombatLog(pick.log, true)) {
                        AWOW_LOG_ERROR("APP", "Failed to load combat log: " + pick.log);
                        break;   // the home page says why
                    }
                    pendingPullStartMs_ = pick.pullStartMs;
                    pendingMomentMs_ = pick.atMs;
                    const bool ok = runEncounterLoop();
                    pendingMomentMs_ = INT32_MIN;
                    if (!ok) return -1;
                    clearCombatLog();
                }
                continue;
            }

            case LandingPageChoice::FightPlanner: {
                AWOW_LOG_INFO("APP", "Opening the fight planner");
                runPlanner({});
                continue;
            }

            case LandingPageChoice::PrepareMentorLocal: {
                // Same as LocalFile, but flagged so the encounter loop stops
                // at the player pick instead of opening the replay.
                AWOW_LOG_INFO("BENCHMARK", "Preparing a reference from a local log");
                std::string filepath = landingResult.localFilePath;
                if (filepath.empty()) {
                    filepath = FileDialog::openCombatLogFile(awow::combatLogsFolder().string());
                }
                if (filepath.empty()) continue;

                if (!loadCombatLog(filepath, landingResult.localPullStartMs != INT32_MIN)) {
                    AWOW_LOG_ERROR("BENCHMARK", "Failed to load combat log: " + filepath);
                    continue;
                }
                pendingPullStartMs_ = landingResult.localPullStartMs;

                auto& prepSession = benchmark::BenchmarkSession::instance();
                prepSession.setPrepareMentorPending(true);
                const bool loopOk = runEncounterLoop();
                prepSession.setPrepareMentorPending(false);
                clearCombatLog();
                if (!loopOk) {
                    return -1;
                }
                continue;
            }

            case LandingPageChoice::PrepareMentor: {
                // Load the chosen log and turn one of its players into a
                // reference. The flag is what separates this from opening the
                // same log as an ordinary replay.
                auto& prepSession = benchmark::BenchmarkSession::instance();
                prepSession.setPrepareMentorPending(true);
                AWOW_LOG_INFO("BENCHMARK",
                    "PrepareMentor chosen: report=" + landingResult.cachedReportCode +
                    " fight=" + std::to_string(landingResult.cachedFightId) +
                    " pendingFlag=" + (prepSession.isPrepareMentorPending() ? "true" : "false"));

                if (!runWarcraftLogsFlowWithFight(landingResult.cachedReportCode,
                                                  landingResult.cachedFightId)) {
                    AWOW_LOG_ERROR("BENCHMARK", "Prepare reference flow failed");
                    prepSession.setPrepareMentorPending(false);
                }
                continue;
            }

            case LandingPageChoice::CompareLive: {
                // The reference was already chosen in the picker, so live mode
                // starts armed and knows exactly what it is measuring against.
                AWOW_LOG_INFO("APP", "Launching live compare mode");
                auto& session = benchmark::BenchmarkSession::instance();
                if (!session.activateMentor({landingResult.benchmarkEncounterId,
                                             landingResult.benchmarkSpecId})) {
                    AWOW_LOG_ERROR("APP", "Chosen reference could not be loaded");
                    continue;
                }
                // Not the overlay: this mode is the report card, kept on the
                // newest pull. The live log is watched only to know when a
                // pull of that boss ended and the card's numbers should move.
                // The overlay is its own mode and stays that way.
                session.setLiveCompareArmed(true);
                // No fight is open: the card is about the reference's boss
                CurrentEncounter::instance().clear();
                CurrentEncounter::instance().set(landingResult.benchmarkEncounter, landingResult.benchmarkEncounterId,
                                                 0, 0, 0);
                runLiveCompareMode();
                session.setLiveCompareArmed(false);
                continue;
            }

            case LandingPageChoice::CompareReports: {
                // Reference already chosen; this loads the pull to measure
                // against it. Both are for the same encounter because the
                // picker only offered matching ones.
                AWOW_LOG_INFO("APP", "Launching report compare mode");
                auto& session = benchmark::BenchmarkSession::instance();
                if (!session.activateMentor({landingResult.benchmarkEncounterId,
                                             landingResult.benchmarkSpecId})) {
                    AWOW_LOG_ERROR("APP", "Chosen reference could not be loaded");
                    continue;
                }
                session.setReportComparePending(true);
                if (!runWarcraftLogsFlowWithFight(landingResult.cachedReportCode,
                                                  landingResult.cachedFightId)) {
                    AWOW_LOG_ERROR("WCL", "Report compare flow failed");
                }
                continue;
            }

            case LandingPageChoice::PackageForAnalysis: {
                // A pull picked from the recent list: from a log on disk, or
                // through the WarcraftLogs flow for a report
                bool ok = true;
                if (!landingResult.localFilePath.empty()) {
                    ok = runPackageForAnalysis(landingResult.localFilePath, landingResult.localPullStartMs);
                } else {
                    packageNext_ = true;
                    ok = runWarcraftLogsFlowWithFight(landingResult.cachedReportCode, landingResult.cachedFightId);
                    packageNext_ = false;
                }
                if (!ok) AWOW_LOG_ERROR("PACKAGE", "Analysis package was not written");
                continue;
            }

            default:
                return 0;
        }
    }

    return 0;
}

bool Application::loadCombatLog(const std::string& filepath, bool pullChosen) {
    AWOW_LOG_INFO("APP", "Selected file: " + filepath);

    // Remembered so any reference built from this log can be re-cut later
    // without asking the user where it came from.
    benchmark::BenchmarkSession::instance().setLoadedSource(std::string(), filepath, 0);
    uiManager_->setEncounterLogPath(filepath);

    // A log the index already knows needs no scan: its pulls and where they
    // sit in the file are in the index. If WoW has written more since, that
    // only matters when the user will pick from the list, so a log that has
    // grown is scanned unless a pull was already chosen (refresh finds the
    // rest either way).
    {
        FightIndex index;
        index.load();
        if (const IndexedSource* known = index.findCurrentLog(filepath)) {
            std::error_code error;
            const bool grown = std::filesystem::file_size(filepath, error) > known->size;
            auto session = std::make_unique<LogSession>();
            if ((!grown || pullChosen) &&
                session->openKnown(filepath, FightIndex::segmentsOf(*known), static_cast<size_t>(known->size))) {
                AWOW_LOG_INFO("APP", "Opened from the fight index, no scan: " +
                                         std::to_string(known->pulls.size()) + " pulls");
                logSession_ = std::move(session);
                loadedLogPath_ = filepath;
                index.markOpened(filepath, nowMs());
                index.save();
                return true;
            }
        }
    }

    logSession_ = std::make_unique<LogSession>();
    if (!logSession_->open(filepath)) {
        AWOW_LOG_ERROR("APP", "Error opening combat log file: " + filepath);
        logSession_.reset();
        // Said on the home page, where the user is taken back to
        uiManager_->setLandingNotice(LF("home.load_failed",
                                        std::filesystem::path(filepath).filename().string().c_str(),
                                        L("home.reason_unreadable")));
        return false;
    }

    // Listed on the home page from now on, with the pulls the scan found
    loadedLogPath_ = filepath;
    updateFightIndex([&](FightIndex& index) {
        index.recordLog(filepath, logSession_->getEncounters(), nowMs());
    });

    return true;
}

void Application::updateFightIndex(const std::function<void(FightIndex&)>& change) {
    FightIndex index;
    index.load();
    change(index);
    if (!index.save()) {
        AWOW_LOG_WARNING("APP", "Could not save the fight index");
    }
}

void Application::indexCachedReport(const warcraftlogs::ResponseCache& cache, const std::string& code,
                                    bool opened) {
    const auto report = cache.loadReport(code);
    if (!report) return;
    const int64_t openedAt = opened ? nowMs() : cache.reportCachedAtMs(code);
    updateFightIndex([&](FightIndex& index) {
        index.recordReport(code, report->startTime, indexedPullsFromReport(*report), openedAt);
    });
}

void Application::indexParsedPlayers(bool fromReport, const std::string& source, int32_t pull,
                                     const ExtractedData& data) {
    std::vector<IndexedPlayer> players = indexedPlayersFromCombatants(data.combatantInfoEvents);
    if (players.empty() || source.empty()) return;
    // A report pull with one player was loaded from a slot older versions
    // filled with that player's events alone: not the group
    if (fromReport && players.size() <= 1) return;
    updateFightIndex([&](FightIndex& index) {
        index.recordPlayers(fromReport ? IndexedSource::Kind::Report : IndexedSource::Kind::Log, source, pull,
                            std::move(players));
    });
}

std::optional<size_t> Application::takePendingPull() {
    const int32_t startMs = pendingPullStartMs_;
    pendingPullStartMs_ = INT32_MIN;
    if (startMs == INT32_MIN || !logSession_) return std::nullopt;
    const auto& encounters = logSession_->getEncounters();
    for (size_t i = 0; i < encounters.size(); ++i) {
        if (encounters[i].startTimestamp_ms == startMs) return i;
    }
    // The log was rewritten since; the user picks the pull instead
    AWOW_LOG_INFO("APP", "Pull starting at " + std::to_string(startMs) + " ms not found; showing the list");
    return std::nullopt;
}

// A little before what is to be seen
void Application::startAtMoment() {
    if (pendingMomentMs_ == INT32_MIN) return;
    constexpr int32_t kLeadMs = 5000;
    uiManager_->showReplayAt((std::max)(0, pendingMomentMs_ - kLeadMs));
    pendingMomentMs_ = INT32_MIN;
}

bool Application::runEncounterLoop() {
    if (!logSession_ || !logSession_->isOpen()) {
        AWOW_LOG_ERROR("APP", "No log session open - cannot run encounter loop");
        return false;
    }

    while (true) {
        std::vector<std::vector<std::string_view>> linesToParse;
        std::string encounterName;
        // The pull being parsed, by its start in the log, for the fight index
        std::optional<int32_t> parsedPullStartMs;

        const auto& encounters = logSession_->getEncounters();

        if (encounters.empty()) {
            AWOW_LOG_INFO("APP", "No encounters found. Loading full log.");
            // On-demand: tokenize the full file only when needed
            linesToParse = logSession_->getAllLines();
        } else {
            // A pull picked on the home page opens directly, the first time
            // round; going back from it shows the list as usual
            const std::optional<size_t> preset = takePendingPull();
            if (!preset) {
                bool selectionMade = uiManager_->showEncounterSelectorWithRefresh(
                    encounters,
                    logSession_->getTotalLines(),
                    logSession_->getScannedBytes(),
                    logSession_->getTotalBytes(),
                    [this]() -> bool {
                        AWOW_LOG_INFO("APP", "Refreshing log...");
                        bool hasNew = logSession_->refresh();
                        if (hasNew) {
                            AWOW_LOG_INFO("APP", "Found new content!");
                        }
                        return hasNew;
                    }
                );

                if (!selectionMade) {
                    AWOW_LOG_INFO("APP", "No selection made. Returning to landing page.");
                    return true;
                }
            }

            size_t selectedIndex = preset ? *preset : uiManager_->getSelectedEncounterIndex();

            // Re-fetch encounters in case refresh happened
            const auto& currentEncounters = logSession_->getEncounters();

            if (selectedIndex >= currentEncounters.size()) {
                AWOW_LOG_ERROR("APP", "Invalid encounter index: " + std::to_string(selectedIndex) + " (max: " + std::to_string(currentEncounters.size()) + ")");
                continue;
            }
            const auto& selectedEncounter = currentEncounters[selectedIndex];
            AWOW_LOG_INFO("APP", "Loading encounter: " + selectedEncounter.encounterName);
            publishCurrentEncounter(selectedEncounter);
            parsedPullStartMs = selectedEncounter.startTimestamp_ms;

            // A long key takes seconds to parse, and the picker can't react
            // to anything meanwhile
            uiManager_->renderProgressFrame(LF("loading.fight", selectedEncounter.encounterName.c_str()), 0.1f);

            // On-demand: tokenize only the selected encounter's byte range
            linesToParse = logSession_->getEncounterLines(selectedIndex);
            encounterName = selectedEncounter.encounterName
                          + " (" + getDifficultyName(selectedEncounter.difficultyId) + ")";

            uiManager_->setWindowTitle("AwowLab - " + encounterName);
        }

        ExtractedData extractedData;
        {
            AWOW_PERF_SCOPE("OutputWriter::extractAllEvents");
            extractedData = OutputWriter::extractAllEvents(linesToParse);
        }
        if (parsedPullStartMs) {
            indexParsedPlayers(false, loadedLogPath_, *parsedPullStartMs, extractedData);
        }

        AWOW_LOG_INFO("APP", "Parsed " + std::to_string(extractedData.actorEvents.size()) + " position events, "
                  + std::to_string(extractedData.spellCastEvents.size()) + " spell cast events, "
                  + std::to_string(extractedData.resourceEvents.size()) + " resource events, "
                  + std::to_string(extractedData.combatantInfoEvents.size()) + " combatant info events, "
                  + std::to_string(extractedData.mapChangeEvents.size()) + " map change events");

#ifndef NDEBUG
        // Written before the mapping is released: the events still point into it
        std::string csvOutputPath = "debug_parsed_positions.csv";
        if (OutputWriter::writeToCSV(extractedData.actorEvents, csvOutputPath)) {
            AWOW_LOG_INFO("APP", "Debug CSV written to: " + csvOutputPath);
        }
#endif

        // Preparing a reference from a local log. Unlike the imported path
        // there is no metadata roster to ask from first, so the roster comes
        // from the events that were just parsed.
        if (benchmark::BenchmarkSession::instance().isPrepareMentorPending()) {
            auto& benchSession = benchmark::BenchmarkSession::instance();

            std::vector<PlayAlong::PlayerInfo> roster;
            for (const auto& info : extractedData.combatantInfoEvents) {
                if (info.player_guid.empty()) continue;
                // One entry per player: a local log repeats COMBATANT_INFO at
                // every encounter start.
                const bool seen = std::any_of(
                    roster.begin(), roster.end(),
                    [&info](const PlayAlong::PlayerInfo& p) {
                        return p.guid == info.player_guid;
                    });
                if (seen) continue;

                PlayAlong::PlayerInfo player;
                player.guid = info.player_guid;
                player.specId = info.spec_id;
                // Local logs carry the spec id itself, so the class comes from
                // the same table the report path resolves against.
                if (info.spec_id != 0) {
                    player.className = parser::getClassName(info.spec_id);
                }
                if (auto it = extractedData.guidToNameMap.find(info.player_guid);
                    it != extractedData.guidToNameMap.end()) {
                    player.name = it->second;
                }
                if (player.name.empty()) player.name = info.player_guid;
                roster.push_back(std::move(player));
            }

            AWOW_LOG_INFO("BENCHMARK",
                "Prepare (local): offering " + std::to_string(roster.size()) + " players");

            const auto picked = roster.empty()
                ? PlayAlong::PlayerSelection{}
                : uiManager_->pickBenchmarkPlayer(
                      roster, {PlayAlong::PickFor::Reference, CurrentEncounter::instance().getName(),
                               benchSession.selfPlayerName()});

            if (picked.selected) {
                prepareMentorFrom(extractedData, picked.playerGuid,
                                  picked.playerName, picked.specId);
            }

            benchSession.setPrepareMentorPending(false);
            linesToParse.clear();
            logSession_->releaseFileMapping();
            return true;   // Back to the landing page, never into the replay
        }

        if (takePull_) {
            takePull_(extractedData, parsedPullStartMs.value_or(INT32_MIN));
            linesToParse.clear();
            logSession_->releaseFileMapping();
            return true;
        }

        EncounterDataLoader loader;
        loader.setPerformanceMonitoring(true);
#ifndef NDEBUG
        loader.setDebugDumping(true, "loc_");
#endif
        DatabaseBundle bundle = loader.loadFromExtractedData(extractedData);

        // The databases own their strings now, so the mapping can go
        linesToParse.clear();
        logSession_->releaseFileMapping();

        if (!bundle.isValid()) {
            AWOW_LOG_ERROR("APP", "Failed to create database bundle");
            continue;
        }

        loader.loadIntoUI(uiManager_.get(), bundle, extractedData, CurrentEncounter::instance().getId());


        uiManager_->setExportCallback(exportSnapshot);

        startAtMoment();

        uiManager_->resetNavigationFlags();
        uiManager_->run();
        if (fromPlan_) {
            uiManager_->unloadDatabases();
            return true;
        }

        switch (awow::nextAfterReplay(awow::ReplaySource::LocalLog,
                                      replayExitReason(*uiManager_))) {
            case awow::ReplayNext::RescanThenSelect:
                uiManager_->unloadDatabases();
                uiManager_->resetRefreshFlag();
                AWOW_LOG_INFO("APP", "Refreshing encounters (F5)...");
                logSession_->refresh();
                AWOW_LOG_INFO("APP", "Found " + std::to_string(logSession_->getEncounters().size()) + " encounter(s).");
                break;
            case awow::ReplayNext::EncounterSelector:
                // Unload databases before they go out of scope
                uiManager_->unloadDatabases();
                AWOW_LOG_INFO("APP", "Returning to encounter selector...");
                break;
            default:
                uiManager_->unloadDatabases();
                AWOW_LOG_INFO("APP", "Returning to landing page...");
                return true;
        }
    }
}

void Application::clearCombatLog() {
    logSession_.reset();

    uiManager_->setWindowTitle("AwowLab - Combat Log Visualizer");

    AWOW_LOG_INFO("APP", "Combat log data cleared.");
}

bool Application::runWarcraftLogsFlow(const std::string& urlOrCode, const std::string& cachedAccessToken) {
    using namespace warcraftlogs;

    wclSession_ = std::make_unique<WarcraftLogsSession>();
    wclSession_->setCacheEnabled(true, kWclCacheDir);

    // Loaded before any fight data: the WCL adapter matches talents against it
    auto& modifierRegistry = awow::CooldownModifierRegistry::instance();
    {
        std::string spellDataVersion = SettingsCache::instance().get().spellDataVersion;
        std::string modifierPath = awow::getExecutableDirectory() +
            "data\\cooldown_modifiers_" + spellDataVersion + ".json";
        if (!modifierRegistry.loadFromJson(modifierPath)) {
            AWOW_LOG_WARNING("DATA", "Failed to load talent CD modifiers from: " + modifierPath + " - using base cooldown values");
        }
    }

    AWOW_LOG_INFO("WCL", "Parsing WarcraftLogs URL...");
    if (!wclSession_->initialize(urlOrCode)) {
        AWOW_LOG_ERROR("WCL", "Failed to parse URL '" + urlOrCode + "': " + wclSession_->getLastError());
        wclSession_.reset();
        return false;
    }

    AWOW_LOG_INFO("WCL", "Report code: " + wclSession_->getReportCode());

    // If we have a cached access token from the dialog, inject it into the session
    // Token will be used if an API call is needed (cache miss)
    if (!cachedAccessToken.empty()) {
        AWOW_LOG_INFO("WCL", "Injecting cached access token into session.");
        wclSession_->setUserAccessToken(cachedAccessToken);
    }

    // No sign-in check up front. Auth happens only when a cache miss needs
    // the API, so cached fights load without it.

    awow::wclLoadFailure() = {};
    AWOW_LOG_INFO("WCL", "Fetching report metadata...");
    if (!wclSession_->fetchReport([this](const std::string& msg, float progress) {
        uiManager_->renderProgressFrame(msg, progress);
    })) {
        std::string error = wclSession_->getLastError();
        AWOW_LOG_ERROR("WCL", "Failed to fetch report for code '" + wclSession_->getReportCode() + "': " + error);
        noteWclFailure(wclSession_.get(), error);
        wclSession_.reset();
        return false;
    }

    // Fetching keeps the report in the cache; the index lists it as opened now
    indexCachedReport(warcraftlogs::ResponseCache(kWclCacheDir), wclSession_->getReportCode(), true);

    const auto& fights = wclSession_->getFights();
    AWOW_LOG_INFO("WCL", "Found " + std::to_string(fights.size()) + " fights in report.");

    if (fights.empty()) {
        AWOW_LOG_ERROR("WCL", "No fights found in report: " + wclSession_->getReportCode());
        noteWclFailure(nullptr, L("wcl.err_no_fights"));
        wclSession_.reset();
        return false;
    }

    // A fight named in the URL (or picked from the cache list) opens straight
    // away. Change Encounter and F5 come back to this report's fight list,
    // which is already loaded, so going round again costs nothing.
    std::optional<int32_t> requestedFightId = wclSession_->getRequestedFightId();
    bool backFromReplay = false;
    bool ok = true;

    while (true) {
        int32_t selectedFightId = -1;

        if (requestedFightId.has_value()) {
            selectedFightId = *requestedFightId;
            requestedFightId.reset();
            AWOW_LOG_INFO("WCL", "Using fight from URL: " + std::to_string(selectedFightId));
        } else {
            selectedFightId = uiManager_->showFightSelector(wclSession_.get());

            if (selectedFightId < 0) {
                AWOW_LOG_INFO("WCL", "Fight selection cancelled.");
                // Backing out after a replay is just going home, not a failure
                ok = backFromReplay;
                break;
            }
        }

        if (selectedFightId < 0) {
            AWOW_LOG_ERROR("WCL", "No fight selected for report: " + wclSession_->getReportCode());
            ok = false;
            break;
        }

        bool pickAnother = false;
        ok = playWarcraftLogsFight(selectedFightId, pickAnother);
        if (!ok || !pickAnother) {
            break;
        }
        backFromReplay = true;
        AWOW_LOG_INFO("WCL", "Returning to fight selector...");
    }

    wclSession_.reset();
    if (ok) {
        AWOW_LOG_INFO("WCL", "Returning to landing page...");
    }
    return ok;
}

bool Application::playWarcraftLogsFight(int32_t selectedFightId, bool& pickAnother) {
    const auto& fights = wclSession_->getFights();

    // Find fight info for window title and CurrentEncounter
    std::string fightName = "Unknown Fight";
    int32_t encounterId = 0;
    uint16_t difficulty = 0;
    int32_t durationMs = 0;
    int32_t keystoneLevel = 0;
    bool killed = false;
    std::vector<int32_t> inFight;
    for (const auto& fight : fights) {
        if (fight.id == selectedFightId) {
            killed = fight.kill;
            inFight = fight.friendlyPlayers;
            fightName = fight.name;
            encounterId = fight.encounterID;
            difficulty = static_cast<uint16_t>(warcraftlogs::wclDifficultyToWow(fight.difficulty));
            durationMs = static_cast<int32_t>(fight.duration());
            keystoneLevel = fight.keystoneLevel;
            break;
        }
    }

    // Global encounter info, read by trigger persistence and snapshot export
    // Ensures annotations transfer between WarcraftLogs and local logs for same encounter
    CurrentEncounter::instance().set(
        fightName,
        encounterId,
        difficulty,
        0,  // mapId will be derived from mapChangeEvents during export
        durationMs
    );
    if (keystoneLevel > 0) {
        CurrentEncounter::instance().setMythicPlusInfo(static_cast<uint32_t>(keystoneLevel));
    }
    if (encounterId > 0 || keystoneLevel > 0) CurrentEncounter::instance().setKill(killed);  // not for trash

    uiManager_->setWindowTitle("AwowLab - " + fightName + " (WarcraftLogs)");

    // Both benchmark flows ask who to profile before the events are fetched.
    // The roster is already in the report metadata, so picking costs nothing;
    // cancelling here avoids downloading and parsing a fight nobody wanted.
    std::string prepareGuid;
    std::string prepareName;
    uint16_t prepareSpecId = 0;
    bool comparingAgainstReference = false;

    if (benchmark::BenchmarkSession::instance().isPrepareMentorPending() ||
        benchmark::BenchmarkSession::instance().isReportComparePending() || packageNext_) {

        comparingAgainstReference =
            benchmark::BenchmarkSession::instance().isReportComparePending();
        std::vector<PlayAlong::PlayerInfo> roster;
        if (const auto* metadata = wclSession_->getReportMetadata()) {
            for (const auto& actor : metadata->actors) {
                if (actor.actorType != warcraftlogs::WclActorType::Player) continue;
                // The report also lists players the log only saw nearby
                if (!inFight.empty() && std::find(inFight.begin(), inFight.end(), actor.id) == inFight.end()) continue;
                PlayAlong::PlayerInfo player;
                player.guid = actor.guid;
                player.name = actor.name.empty() ? actor.guid : actor.name;
                player.specId = actor.specId;
                player.className = actor.className;
                roster.push_back(std::move(player));
            }
        }

        // Comparing narrows to the reference's class, not its spec. Report
        // metadata names the class for every player but only carries a spec
        // for some - a bare "DemonHunter" icon with no suffix is common - so
        // filtering on spec dropped players who do play it and simply were not
        // labelled. Class is the strongest filter the metadata can support,
        // and a wrong-spec pick is caught by the engine rather than silently
        // compared.
        auto& benchSession = benchmark::BenchmarkSession::instance();
        if (comparingAgainstReference) {
            const std::string wantedClass =
                parser::getClassName(benchSession.specId());

            if (!wantedClass.empty() && wantedClass != "Unknown") {
                const auto squash = [](std::string text) {
                    text.erase(std::remove_if(text.begin(), text.end(),
                                              [](unsigned char c) {
                                                  return std::isspace(c) != 0;
                                              }),
                               text.end());
                    std::transform(text.begin(), text.end(), text.begin(),
                                   [](unsigned char c) {
                                       return static_cast<char>(std::tolower(c));
                                   });
                    return text;
                };

                // "Demon Hunter" from the table vs "DemonHunter" from the
                // report - same class, different spacing.
                const std::string wanted = squash(wantedClass);
                roster.erase(std::remove_if(roster.begin(), roster.end(),
                                            [&](const PlayAlong::PlayerInfo& p) {
                                                return squash(p.className) != wanted;
                                            }),
                             roster.end());
            }
        }

        AWOW_LOG_INFO("BENCHMARK",
            std::string(comparingAgainstReference ? "Compare" : "Prepare") +
            ": offering " + std::to_string(roster.size()) + " players from metadata");

        const auto clearPending = [&benchSession]() {
            benchSession.setPrepareMentorPending(false);
            benchSession.setReportComparePending(false);
        };

        if (roster.empty()) {
            AWOW_LOG_ERROR("BENCHMARK",
                comparingAgainstReference
                    ? "Nobody in this report plays the reference's spec"
                    : "No players in this report's metadata");
            clearPending();
            return false;
        }

        const auto picked = uiManager_->pickBenchmarkPlayer(
            roster, {packageNext_                ? PlayAlong::PickFor::Package
                     : comparingAgainstReference ? PlayAlong::PickFor::Compare
                                                 : PlayAlong::PickFor::Reference,
                     fightName, benchSession.selfPlayerName()});
        if (!picked.selected) {
            AWOW_LOG_INFO("BENCHMARK", "Cancelled before loading the fight");
            clearPending();
            return true;
        }

        prepareGuid = picked.playerGuid;
        prepareName = picked.playerName;
        prepareSpecId = picked.specId;
        AWOW_LOG_INFO("BENCHMARK",
            prepareName + " picked, loading their events");
    }

    AWOW_LOG_INFO("WCL", "Loading fight " + std::to_string(selectedFightId) + " (" + fightName + ")...");
    benchmark::BenchmarkSession::instance().setLoadedSource(
        wclSession_ ? wclSession_->getReportCode() : std::string(),
        std::string(), selectedFightId);

    const bool fightWasCached = wclSession_->isFightCached(selectedFightId);
    // A download spends the user's points: say how many and ask first.
    // Back returns to the report's fight list.
    if (!fightWasCached &&
        !uiManager_->confirmPointsSpend(fightName, awow::estimateFightPoints(durationMs, keystoneLevel > 0))) {
        benchmark::BenchmarkSession::instance().setPrepareMentorPending(false);
        benchmark::BenchmarkSession::instance().setReportComparePending(false);
        pickAnother = true;
        return true;
    }

    ExtractedData extractedData;
    try {
        extractedData = wclSession_->loadFight(selectedFightId, [this, &fightName](const std::string& /*msg*/, float progress) {
            uiManager_->renderProgressFrame(LF("loading.fight", fightName.c_str()), progress);
        });
        noteFightPoints(*wclSession_, selectedFightId, fightWasCached, false);
        indexParsedPlayers(true, wclSession_->getReportCode(), selectedFightId, extractedData);
    } catch (const std::exception& e) {
        std::string error = e.what();
        AWOW_LOG_ERROR("WCL", "Failed to load fight " + std::to_string(selectedFightId) + " from " + wclSession_->getReportCode() + ": " + error);
        noteWclFailure(wclSession_.get(), error);
        return false;
    }

    AWOW_LOG_INFO("WCL", "Parsed " + std::to_string(extractedData.actorEvents.size()) + " position events, "
              + std::to_string(extractedData.spellCastEvents.size()) + " spell cast events, "
              + std::to_string(extractedData.resourceEvents.size()) + " resource events");

    if (takePull_) {
        takePull_(extractedData, selectedFightId);
        return true;
    }

    // Preparing a reference wants the events, not the replay. Building the
    // databases and entering the render loop would be work nobody asked for,
    // and it drops the user into a 3D view when all they wanted was to pick a
    // player and classify some spells.
    // Packaging a report's pull for AI: the picked player's tables, then home
    if (!prepareGuid.empty() && packageNext_) {
        namespace pkg = awow::analysis;
        pkg::FightData fight;
        fight.data = &extractedData;
        fight.info.fightKey = "01_" + std::to_string(encounterId);
        fight.info.sourceName = wclSession_->getReportCode();
        fight.info.fightId = static_cast<uint32_t>(selectedFightId);
        fight.info.encounterId = encounterId;
        fight.info.encounterName = fightName;
        fight.info.difficultyId = difficulty;
        fight.info.keystoneLevel = static_cast<uint32_t>(std::max(keystoneLevel, 0));
        fight.info.durationMs = durationMs;
        fight.info.playerGuid = prepareGuid;
        fight.info.playerName = prepareName;
        fight.info.specId = prepareSpecId;
        for (const auto& info : extractedData.combatantInfoEvents) {
            if (info.player_guid == prepareGuid) fight.info.itemLevel = std::max<uint32_t>(fight.info.itemLevel, info.item_level);
        }
        for (const auto& candidate : wclSession_->getFights()) {
            if (candidate.id == selectedFightId) fight.info.kill = candidate.kill;
        }
        writeAnalysisPackage(fight, pkg::PackageSource::Wcl, prepareName);
        return true;
    }

    if (!prepareGuid.empty()) {
        auto& benchSession = benchmark::BenchmarkSession::instance();

        if (comparingAgainstReference) {
            // Measure this pull against the reference and show the result.
            // Never opens the replay: the report card is the answer, and the
            // replay is something the user opens from it if they want it.
            AWOW_LOG_INFO("BENCHMARK", "Comparing " + prepareName + " to the reference");

            const auto& result = benchSession.compareAgainst(
                extractedData, prepareGuid, prepareName);

            if (!result.valid) {
                AWOW_LOG_INFO("BENCHMARK",
                    "Comparison blocked: " + result.blockingReason);

                // Unconfirmed classifications are the one blocker the user can
                // clear right here, so offer that instead of a dead end.
                if (result.blockingReason == "unconfirmed_spells") {
                    uiManager_->runClassificationReview(benchSession.specId(),
                                                        benchSession.spellNames());
                    // The user's side is re-extracted, not just re-scored -
                    // the rulings that just landed decide what its numbers
                    // even mean, and the events are right here. The reference
                    // was built on an earlier night from a log this flow does
                    // not have; if its rulings moved too, the card says so
                    // and offers a rebuild.
                    benchSession.compareAgainst(extractedData, prepareGuid,
                                                prepareName);
                }
            }

            AWOW_LOG_INFO("BENCHMARK",
                std::string("Comparison ") +
                (benchSession.result().valid ? "ready - showing the report card"
                                             : "could not run"));

            showBenchmarkReport();

            benchSession.setReportComparePending(false);
            return true;
        }

        AWOW_LOG_INFO("BENCHMARK", "Building reference for " + prepareName);

        // The origin comes from setLoadedSource above, which recorded the
        // report code and fight id when this log was opened.
        prepareMentorFrom(extractedData, prepareGuid, prepareName, prepareSpecId);

        benchSession.setPrepareMentorPending(false);
        return true;
    }

    EncounterDataLoader loader;
    loader.setPerformanceMonitoring(true);
#ifndef NDEBUG
    loader.setDebugDumping(true, "wcl_");
#endif
    DatabaseBundle bundle = loader.loadFromExtractedData(extractedData);

    if (!bundle.isValid()) {
        AWOW_LOG_ERROR("WCL", "Failed to create database bundle");
        return false;
    }

    loader.loadIntoUI(uiManager_.get(), bundle, extractedData, CurrentEncounter::instance().getId());


    uiManager_->setExportCallback(exportSnapshot);

    startAtMoment();
    uiManager_->resetNavigationFlags();
    uiManager_->run();

    uiManager_->unloadDatabases();
    pickAnother = !fromPlan_ && awow::nextAfterReplay(awow::ReplaySource::WarcraftLogs,
                                        replayExitReason(*uiManager_)) ==
                  awow::ReplayNext::FightSelector;
    return true;
}

bool Application::loadMentorSourceEvents(ExtractedData& data) {
    auto& benchSession = benchmark::BenchmarkSession::instance();
    const auto origin = benchSession.mentorOrigin();
    if (!origin.isValid()) {
        AWOW_LOG_WARNING("BENCHMARK",
            "The reference has no recorded source to reopen");
        return false;
    }

    if (!origin.reportCode.empty()) {
        // Cached reports only. A rebuild is a consequence of the user changing
        // a spell role, and silently spending API budget on it is not a cost
        // they asked for.
        //
        // A session of its own: wclSession_ is open on whatever report the
        // user is looking at now, which need not be the reference's. It is
        // given no access token, so a cache miss fails instead of fetching.
        warcraftlogs::WarcraftLogsSession session;
        session.setCacheEnabled(true, kWclCacheDir);
        if (!session.initialize(origin.reportCode) || !session.fetchReport()) {
            AWOW_LOG_WARNING("BENCHMARK",
                "The reference's report is not cached: " + session.getLastError());
            return false;
        }
        try {
            data = session.loadFight(origin.fightId, nullptr);
        } catch (const std::exception& e) {
            AWOW_LOG_ERROR("BENCHMARK",
                std::string("Could not reload the report: ") + e.what());
            return false;
        }
    } else {
        LogSession session;
        if (!session.open(origin.logPath)) {
            AWOW_LOG_ERROR("BENCHMARK",
                "Could not reopen " + origin.logPath);
            return false;
        }

        const auto* profile = benchSession.mentorProfile();
        if (!profile) return false;

        // Found by boss id, not by the index recorded at prepare time: a log
        // that has grown since then has different indices, and rebuilding
        // against the wrong pull would be worse than not rebuilding at all.
        // Benchmarking is raid-only for now, so the id identifies the fight.
        const auto& encounters = session.getEncounters();
        size_t index = encounters.size();
        for (size_t i = 0; i < encounters.size(); ++i) {
            if (encounters[i].encounterId == profile->encounterId) {
                index = i;
                break;
            }
        }
        if (index == encounters.size()) {
            AWOW_LOG_ERROR("BENCHMARK",
                "Could not find the original encounter in " + origin.logPath);
            return false;
        }

        data = OutputWriter::extractAllEvents(session.getEncounterLines(index));
    }

    return true;
}

bool Application::reopenMentorPrepare() {
    auto& benchSession = benchmark::BenchmarkSession::instance();

    const auto* profile = benchSession.mentorProfile();
    if (!profile) return false;

    // Captured before the reload: prepareMentorFrom re-cuts the profile, and
    // reading these back off it afterwards would read the new one.
    const std::string playerGuid = profile->origin.actorGuid;
    const std::string playerName = profile->playerName;
    const uint16_t specId = profile->specId;

    ExtractedData data;
    if (!loadMentorSourceEvents(data)) {
        return false;
    }

    // Straight back into the same three steps, against the mentor's own log
    // rather than whatever happens to be loaded. prepareMentorFrom re-cuts on
    // the way out, so a role, phase or weight changed here lands in the
    // numbers before the preview reappears.
    prepareMentorFrom(data, playerGuid, playerName, specId);
    return true;
}

void Application::prepareMentorFrom(const ExtractedData& data,
                                    const std::string& playerGuid,
                                    const std::string& playerName,
                                    uint16_t specId) {
    auto& benchSession = benchmark::BenchmarkSession::instance();

    // The prepare flow stops before EncounterDataLoader runs, so nothing else
    // hands the session these events - and without them the phase step has no
    // spells or emotes to offer, leaving fixed-time splits as the only option.
    benchSession.setLiveExtractedData(&data);

    const size_t pending = benchSession.setMentor(
        data, playerGuid, playerName, specId, std::string(),
        CurrentEncounter::instance().getName(),
        CurrentEncounter::instance().getId(),
        CurrentEncounter::instance().getDifficulty());

    AWOW_LOG_INFO("BENCHMARK",
        "Reference built - " + std::to_string(pending) + " spells to classify");

    // Spell roles, phases and mob weights all shape what the extractor
    // produces, so all three are settled before the reference is kept. The
    // profile above exists only to generate the suggestions the first step
    // rules on; it is re-cut below once those answers are in.
    if (!uiManager_->runPrepareWizard(specId, playerName,
                                      benchSession.spellNames())) {
        // Cancelled: leave nothing half-prepared behind, and drop the events
        // pointer before returning past the clear at the end.
        benchSession.clear();
        benchSession.setLiveExtractedData(nullptr);
        AWOW_LOG_INFO("BENCHMARK", "Prepare cancelled");
        return;
    }

    if (benchSession.refreshMentorAfterReview(data)) {
        AWOW_LOG_INFO("BENCHMARK", "Reference cut with the chosen settings");
    }

    // Show what was built, so a broken reference is caught now rather than
    // in a confusing comparison later. "Change prepared log" reopens the
    // three steps against the log still in hand and re-cuts, so a changed
    // spell role, phase boundary or mob weight shows up straight away.
    while (uiManager_->runMentorPreview(benchSession.spellNames())) {
        if (!uiManager_->runPrepareWizard(specId, playerName,
                                          benchSession.spellNames())) {
            break;   // Cancelled out of the settings; keep what was built.
        }
        if (benchSession.refreshMentorAfterReview(data)) {
            AWOW_LOG_INFO("BENCHMARK", "Reference re-cut after settings change");
        }
    }

    // These events belong to the caller and are about to go out of scope, so
    // the session must not keep pointing at them.
    benchSession.setLiveExtractedData(nullptr);
}

void Application::showBenchmarkReport() {
    uiManager_->runBenchmarkReport();

    // The card closed asking to go back to the reference. Done here rather
    // than in the panel: the mentor's own log has to be re-opened, and only
    // this layer can reach a file or a report.
    //
    // Opens the prepare steps rather than re-cutting silently, because the
    // reason to come back is rarely just a spell role - a phase boundary or a
    // mob weight is as likely, and all three live in those steps.
    auto& benchSession = benchmark::BenchmarkSession::instance();
    if (benchSession.isMentorRebuildRequested()) {
        benchSession.clearMentorRebuildRequest();
        if (!reopenMentorPrepare()) {
            // Both paths read the same origin, so there is nothing to fall
            // back to - the profile predates origins being recorded, or the
            // report is no longer cached. loadMentorSourceEvents logged why.
            AWOW_LOG_WARNING("BENCHMARK",
                "Could not reopen the reference; it is unchanged");
        }
    }
}

bool Application::runWarcraftLogsFlowWithFight(const std::string& reportCode, int32_t fightId) {
    const std::string url = reportFightUrl(reportCode, fightId);
    AWOW_LOG_INFO("WCL", "Loading cached fight via URL: " + url);
    return runWarcraftLogsFlow(url, storedWclAccessToken());
}

bool Application::runPackageForAnalysis(const std::string& filepath, int32_t pullStartMs) {
    if (!loadCombatLog(filepath, true)) {
        AWOW_LOG_ERROR("PACKAGE", "Failed to load combat log: " + filepath);
        uiManager_->setLandingToolResult({true, false, L("common.package_a_fight_for_ai"), {}, L("package.err_no_pulls"), {}});
        return false;
    }

    // The pull picked on the home page, found by where it starts
    pendingPullStartMs_ = pullStartMs;
    const std::optional<size_t> pickedPull = takePendingPull();
    const auto& current = logSession_->getEncounters();
    if (!pickedPull || *pickedPull >= current.size()) {
        AWOW_LOG_INFO("PACKAGE", "The picked pull is no longer in this log");
        uiManager_->setLandingToolResult({true, false, L("common.package_a_fight_for_ai"), {}, L("package.err_no_pulls"), {}});
        clearCombatLog();
        return false;
    }
    const size_t index = *pickedPull;
    const auto& segment = current[index];

    auto lines = logSession_->getEncounterLines(index);
    if (lines.empty()) {
        AWOW_LOG_ERROR("PACKAGE", "Selected encounter tokenized to nothing");
        clearCombatLog();
        return false;
    }
    ExtractedData data = OutputWriter::extractAllEvents(lines);

    // Whose pull this is. COMBATANT_INFO names everyone who was there, and it
    // is already parsed, so there is no need to re-read the file for a roster.
    std::vector<PlayAlong::PlayerInfo> players;
    players.reserve(data.combatantInfoEvents.size());
    for (const auto& info : data.combatantInfoEvents) {
        auto nameIt = data.guidToNameMap.find(info.player_guid);
        players.push_back({info.player_guid,
                           nameIt == data.guidToNameMap.end() ? info.player_guid
                                                             : nameIt->second,
                           info.spec_id,
                           {}});
    }
    if (players.empty()) {
        AWOW_LOG_ERROR("PACKAGE",
                       "No COMBATANT_INFO in this encounter, so there is nobody to scope to");
        uiManager_->setLandingToolResult({true, false, L("common.package_a_fight_for_ai"), {}, L("package.err_no_players"), {}});
        clearCombatLog();
        return false;
    }

    const auto picked = uiManager_->pickBenchmarkPlayer(
        players, {PlayAlong::PickFor::Package, segment.encounterName,
                  benchmark::BenchmarkSession::instance().selfPlayerName()});
    if (!picked.selected) {
        AWOW_LOG_INFO("PACKAGE", "No character picked. Returning to landing page.");
        clearCombatLog();
        return true;
    }

    namespace pkg = awow::analysis;
    pkg::FightData fight;
    fight.data = &data;
    fight.info = pkg::fightInfoFromSegment(
        segment, data, picked.playerGuid, static_cast<uint32_t>(index + 1),
        std::filesystem::path(filepath).filename().string());
    const bool written = writeAnalysisPackage(fight, pkg::PackageSource::LocalLog, picked.playerName);
    clearCombatLog();
    return written;
}

bool Application::writeAnalysisPackage(awow::analysis::FightData& fight, awow::analysis::PackageSource source,
                                       const std::string& playerName) {
    // The tools' folder, asked for once on the baselines page rather than
    // every time
    const std::string outputDir = awow::toolsFolder();
    std::error_code folderError;
    std::filesystem::create_directories(std::filesystem::path(reinterpret_cast<const char8_t*>(outputDir.c_str())),
                                        folderError);

    namespace pkg = awow::analysis;
    pkg::PackageRequest request;
    request.type = pkg::PackageType::ReviewEncounter;
    request.source = source;

    SpellNameDatabase::instance().loadSpellIds(fight.data->collectAllSpellIds());
    request.resolveSpellName = shippedSpellNameResolver();

    const auto result = pkg::buildPackage(outputDir, request, {fight});

    ToolResult shown;
    shown.open = true;
    shown.caption = L("common.package_a_fight_for_ai");
    shown.ok = result.ok;
    if (!result.ok) {
        AWOW_LOG_ERROR("PACKAGE", "Could not write the package: " + result.error);
        shown.status = LF("tool.err_write", result.error.c_str());
        uiManager_->setLandingToolResult(shown);
        return false;
    }

    AWOW_LOG_INFO("PACKAGE", "Wrote " + std::to_string(result.fileCount)
                                 + " files to " + result.zipPath);
    shown.path = result.zipPath;
    shown.file = std::filesystem::path(reinterpret_cast<const char8_t*>(result.zipPath.c_str())).filename().string();
    char size[32];
    std::snprintf(size, sizeof(size), "%.1f MB", static_cast<double>(result.zipBytes) / (1024.0 * 1024.0));
    shown.status = LF("package.done", fight.info.encounterName.c_str(), playerName.c_str(),
                      static_cast<int>(result.fileCount), size);
    uiManager_->setLandingToolResult(shown);
    return true;
}

void Application::launchOverlay() {
    // The overlay is its own program, so this window stays usable while it
    // runs. It reads the settings file when it starts; anything changed
    // here since the last save goes to disk first.
    SettingsCache::instance().flush();

    ToolResult shown;
    shown.open = true;
    shown.caption = L("home.launch_overlay");
    shown.again = LandingPageChoice::OverlayMode;
    const std::filesystem::path exe = awow::getExecutableDirectoryPath() / "AwowLabOverlay.exe";
    std::error_code error;
    if (!std::filesystem::is_regular_file(exe, error)) {
        AWOW_LOG_ERROR("OVERLAY", "AwowLabOverlay.exe is missing next to AwowLab.exe");
        shown.status = L("overlay.err_missing");
        uiManager_->setLandingToolResult(shown);
        return;
    }
#ifdef _WIN32
    // A second launch while it runs brings the open overlay forward; the
    // overlay sees to that itself
    std::wstring commandLine = L"\"" + exe.wstring() + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    const std::wstring folder = exe.parent_path().wstring();
    if (!CreateProcessW(exe.c_str(), commandLine.data(), nullptr, nullptr, FALSE, 0, nullptr, folder.c_str(), &startup,
                        &process)) {
        const DWORD code = GetLastError();
        AWOW_LOG_ERROR("OVERLAY", "Could not start the overlay, error " + std::to_string(code));
        shown.status = LF("overlay.err_start", static_cast<int>(code));
        uiManager_->setLandingToolResult(shown);
        return;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    AWOW_LOG_INFO("OVERLAY", "Started the overlay");
#endif
}

void Application::runLiveCompareMode() {
    auto& session = benchmark::BenchmarkSession::instance();

    // Where WoW is writing. The overlay saved this the last time it ran, and
    // both modes watch the same folder, so there is nothing new to ask.
    const std::filesystem::path logsFolder = awow::combatLogsFolder();
    if (logsFolder.empty()) {
        AWOW_LOG_ERROR("BENCHMARK",
            "No Logs folder to watch - run overlay mode once to pick one");
        return;
    }

    // May start empty. The first pull's roster is offered as a picker, and
    // the answer is kept here and in settings for every pull after.
    std::string selfName = session.selfPlayerName();

    // Raised by the watcher thread when a pull of the right boss finishes,
    // and lowered by the render loop once it has re-run the comparison. The
    // comparison itself re-reads the log from disk, which is far too slow to
    // do on the poll thread.
    std::atomic<bool> pullReady{false};
    std::mutex pendingMutex;
    struct PendingPull {
        std::string logPath;
        size_t startOffset = 0;
        size_t endOffset = 0;
        uint32_t encounterId = 0;
        int32_t durationMs = 0;
        bool kill = false;
    };
    // A new watch starts a new row of pulls
    session.clearLivePulls();
    session.clearComparison();
    PendingPull pending;

    LiveLogManager watcher;
    watcher.setOnPullEnd([&](const PullSegment& segment) {
        // Only pulls of the boss the reference is for. Trash, other bosses
        // and non-encounter segments are what the watcher spends most of its
        // time seeing, and none of them have anything to compare against.
        if (!segment.isEncounter) return;
        if (segment.encounterId == 0) return;
        if (!session.hasMentorFor(segment.encounterId)) return;

        auto* logSession = watcher.getSession();
        if (!logSession) return;

        // Kills count here, unlike the overlay's banner. The card is being
        // read after the fact rather than flashed mid-raid, and "what did the
        // kill look like against the reference" is the more useful question.
        {
            std::lock_guard<std::mutex> lock(pendingMutex);
            pending.logPath = logSession->getLogPath().string();
            pending.startOffset = segment.startByteOffset;
            pending.endOffset = segment.endByteOffset;
            pending.encounterId = segment.encounterId;
            pending.durationMs = segment.getDurationMs();
            pending.kill = segment.success;
        }
        pullReady.store(true, std::memory_order_release);
    });

    if (!watcher.start(logsFolder)) {
        AWOW_LOG_ERROR("BENCHMARK",
            "Could not watch " + logsFolder.string());
        return;
    }

    AWOW_LOG_INFO("BENCHMARK",
        "Watching " + logsFolder.string() + " for " + session.mentorName());

    // Re-reading a raid pull takes seconds, so it runs on a worker rather
    // than on the render thread. Blocking there froze the window for the whole
    // parse, which looked like a hang at exactly the moment the app was
    // supposed to be showing new numbers.
    std::future<bool> comparing;
    PendingPull reading;
    std::string statusLine = LF("benchmark.live_waiting", session.mentorName().c_str());
    int pullsSeen = 0;
    // A skipped pull says why for a while, then the strip goes back to waiting
    std::chrono::steady_clock::time_point skippedAt{};
    const auto skip = [&](const PendingPull& pull, const std::string& reason) {
        session.recordSkippedLivePull(pullsSeen, pull.durationMs, pull.kill, reason);
        statusLine = LF("benchmark.live_skipped", pullsSeen, reason.c_str());
        skippedAt = std::chrono::steady_clock::now();
    };

    // The card rebuilds its context every frame from the session, so swapping
    // in a new comparison behind it is all that "update the card" takes.
    // What the strip over the card shows
    const auto state = [&]() { return UIManager::LiveWatchState{statusLine, comparing.valid()}; };
    uiManager_->runLiveCompareReport([&]() -> UIManager::LiveWatchState {
        // A parse already running. Nothing else can start until it lands,
        // because it is writing the session the card reads from.
        if (comparing.valid()) {
            if (comparing.wait_for(std::chrono::seconds(0)) !=
                std::future_status::ready) {
                return state();
            }

            const bool ok = comparing.get();
            comparing = {};
            if (ok) {
                AWOW_LOG_INFO("BENCHMARK", "Pull " + std::to_string(pullsSeen) + " compared");
                session.recordLivePull(pullsSeen, reading.durationMs, reading.kill);
                statusLine = L("benchmark.live_waiting_next");
            } else {
                AWOW_LOG_WARNING("BENCHMARK", "A pull ended but would not compare");
                skip(reading, session.liveSkipReason());
            }
            return state();
        }

        if (!pullReady.exchange(false, std::memory_order_acq_rel)) {
            if (skippedAt != std::chrono::steady_clock::time_point{} &&
                std::chrono::steady_clock::now() - skippedAt > std::chrono::seconds(8)) {
                skippedAt = {};
                statusLine = L("benchmark.live_waiting_next");
            }
            return state();
        }

        PendingPull pull;
        {
            std::lock_guard<std::mutex> lock(pendingMutex);
            pull = pending;
        }
        ++pullsSeen;

        // Nothing in a combat log says which character belongs to the person
        // sitting here, so the first pull of a session is where that gets
        // settled: show its roster and let them point at themselves. The
        // answer is saved, so this only happens once.
        if (selfName.empty()) {
            const auto roster = session.rosterForPull(
                pull.logPath, pull.startOffset, pull.endOffset);

            if (roster.empty()) {
                AWOW_LOG_WARNING("BENCHMARK",
                    "A pull ended but carried no roster to pick from");
                skip(pull, L("benchmark.skip_no_roster"));
                return state();
            }

            std::vector<PlayAlong::PlayerInfo> players;
            players.reserve(roster.size());
            // The log names everyone's spec, so only those who can be compared
            // are offered. Nobody on it: show them all, and the skip says why.
            const auto comparable = [&session](const auto& entry) { return entry.specId == session.specId(); };
            const bool narrowed = std::ranges::any_of(roster, comparable);
            for (const auto& entry : roster) {
                if (narrowed && !comparable(entry)) continue;
                players.push_back({entry.guid, entry.name, entry.specId,
                                   entry.specId != 0 ? parser::wclClassName(entry.specId) : std::string()});
            }

            PlayAlong::PickContext context;
            context.purpose = PlayAlong::PickFor::Self;
            const auto picked = uiManager_->pickBenchmarkPlayer(players, context);
            if (!picked.selected) {
                AWOW_LOG_INFO("BENCHMARK", "No character picked; nothing to measure");
                skip(pull, L("benchmark.skip_no_pick"));
                return state();
            }

            session.setSelfPlayerName(picked.playerName);
            selfName = picked.playerName;
            AWOW_LOG_INFO("BENCHMARK", "Measuring " + selfName + " from here on");
        }

        AWOW_LOG_INFO("BENCHMARK", "Reading pull " + std::to_string(pullsSeen));
        statusLine = LF("benchmark.live_reading", pullsSeen);
        reading = pull;

        comparing = std::async(std::launch::async, [&session, pull, selfName]() {
            return session.compareLivePull(pull.logPath, pull.startOffset,
                                           pull.endOffset, pull.encounterId,
                                           selfName);
        });

        return state();
    });

    // The worker writes the session, which is about to go out of scope here.
    if (comparing.valid()) comparing.wait();

    watcher.stop();
}

struct Application::HeldPull {
    std::optional<fight_plan::PullSketch> sketch;
    planner::PullPage::Wish source;
    std::optional<size_t> miss;          // the one that was told last
    uint32_t encounter = 0;              // the plan's, held or not
    std::string boss;
    planner::PlanView::Night night;      // all of that night, once they are asked for
    std::vector<planner::RaidMenu::Raid> raids;      // of the other plans
};

namespace {

// The boss pull that was just read
fight_plan::PullSketch sketchOfPull(const ExtractedData& data) {
    const CurrentEncounter& fight = CurrentEncounter::instance();
    // Reports number the bosses of a test realm their own way
    constexpr uint32_t kTestRealm = 50000;
    const uint32_t encounter = fight.getId() % kTestRealm;
    // An empty plan's name for it, for some bosses had another one then
    const auto known = std::ranges::find(fight_plan::raidBosses(), encounter, &fight_plan::RaidBoss::encounter);
    const fight_plan::PullInfo info = planner::guideTo(awow::getExecutableDirectoryPath() / "data", data, encounter, fight.getDifficulty(),
                                                       fight.getDurationMs() / 1000.0, known != fight_plan::raidBosses().end() ? known->name : fight.getName());
    return fight_plan::sketchOf(data, info);
}

// The pulls of the same boss in the same log or report, in the order they were played
std::vector<planner::PullPage::Wish> nightOf(const planner::PullPage::Wish& pull) {
    constexpr int32_t kLeastMs = 15000;      // a shorter one was called off
    FightIndex index;
    index.load();
    const bool log = !pull.log.empty();
    const IndexedSource* source = log ? index.findCurrentLog(pull.log) : nullptr;
    for (const IndexedSource& one : index.sources()) {
        if (!log && one.kind == IndexedSource::Kind::Report && !one.id.empty() && pull.report.find(one.id) != std::string::npos) source = &one;
    }
    if (!source) return {};
    const auto same = std::ranges::find_if(source->pulls, [&](const IndexedPull& p) { return log ? p.startMs == pull.startMs : p.fightId == pull.fight; });
    if (same == source->pulls.end()) return {};
    const warcraftlogs::ResponseCache reports(kWclCacheDir);
    std::vector<planner::PullPage::Wish> night;
    for (const IndexedPull& one : source->pulls) {
        if (one.encounterId != same->encounterId || one.difficulty != same->difficulty || one.durationMs < kLeastMs) continue;
        // Never one that would have to be downloaded, which costs points
        if (!log && !reports.hasCachedFightEvents(source->id, one.fightId)) continue;
        planner::PullPage::Wish wish = pull;
        if (log) wish.startMs = one.startMs;
        else wish.report = source->id, wish.fight = one.fightId;
        night.push_back(std::move(wish));
    }
    return night;
}

}  // namespace

void Application::readNight(HeldPull& held) {
    AWOW_LOG_INFO("PLAN", "Reading a night for a plan");
    std::vector<fight_plan::PullSketch> pulls;
    takePull_ = [&pulls](const ExtractedData& data, int32_t) {
        if (fight_plan::PullSketch sketch = sketchOfPull(data); !sketch.people.empty()) pulls.push_back(std::move(sketch));
    };
    // One that can't be read is left out
    for (const planner::PullPage::Wish& wish : nightOf(held.source)) openPull(wish.log, wish.startMs, wish.report, wish.fight, wish.token);
    takePull_ = {};
    awow::wclLoadFailure() = {};
    uiManager_->takeLandingNotice();
    uiManager_->resetNavigationFlags();
    held.night = std::make_shared<const std::vector<fight_plan::PullSketch>>(std::move(pulls));
}

void Application::runPlanner(std::filesystem::path file, bool watch) {
    const std::filesystem::path settings = std::filesystem::path(awow::getExecutableDirectory()) / "User Settings";
    // Who is who in the plans isn't kept beside them, where it could be handed on with them
    fight_plan::NameBook names(settings / "plan names");
    planner::PlannerScreen screen(settings / "plans", names);
    warcraftlogs::ResponseCache reports(kWclCacheDir);
    screen.pulls().setReports(&reports);
    if (!file.empty()) file = screen.bring(file);
    while (true) {
        if (file.empty()) {
            uiManager_->setWindowTitle("AwowLab - Fight Planner");
            uiManager_->resetNavigationFlags();
            if (!uiManager_->runPlannerPage(screen)) break;
            if (screen.pulls().wishes()) {
                readPullFor(screen);
                continue;
            }
            file = screen.picked();
        }
        screen.remember(file);
        const bool fresh = screen.takeFresh();
        PlanEnd end = PlanEnd::Again;
        if (std::exchange(watch, false)) {
            // What can't be read is left to the planner, which says why
            if (auto plan = fight_plan::readPlanFile(file).and_then([](const std::string& text) { return fight_plan::readPlan(text); })) {
                names.dress(*plan);
                end = watchPlan(std::move(*plan), 0, names);
            }
        }
        HeldPull held{.sketch = screen.takePull(), .source = screen.pulls().source(), .raids = screen.raids(file)};
        while (end == PlanEnd::Again) end = runPlan(file, fresh, names, held);
        if (end == PlanEnd::Failed) {
            screen.explain(file);
        } else if (end == PlanEnd::Pull) {
            screen.askForPull(file, held.encounter, held.boss);
        } else if (uiManager_->shouldReturnToLandingPage() || uiManager_->shouldLoadPendingFile()) {
            break;
        }
        file.clear();
    }
    // A file another instance sent is opened from the home page
    uiManager_->resetNavigationFlags();
}

void Application::readPullFor(planner::PlannerScreen& screen) {
    planner::PullPage& page = screen.pulls();
    planner::PullPage::Wish wish = *page.takeWish();
    AWOW_LOG_INFO("PLAN", "Reading a pull for a plan");
    page.fail({});
    awow::wclLoadFailure() = {};
    if (wish.lastOf && loadCombatLog(wish.log, false)) {
        // One that was called off only when there is no other
        constexpr int32_t kCalledOffMs = 15000;
        const EncounterSegment* last = nullptr;
        for (const EncounterSegment& one : logSession_->getEncounters()) {
            const bool raid = one.difficultyId >= 14 && one.difficultyId <= 16;
            if (!raid || (*wish.lastOf && one.encounterId != *wish.lastOf)) continue;
            if (!last || one.endTimestamp_ms - one.startTimestamp_ms >= kCalledOffMs || last->endTimestamp_ms - last->startTimestamp_ms < kCalledOffMs) last = &one;
        }
        if (last) wish.startMs = last->startTimestamp_ms;
        clearCombatLog();
        uiManager_->setWindowTitle("AwowLab - Fight Planner");
    }
    wish.lastOf.reset();
    takePull_ = [&page, &wish](const ExtractedData& data, int32_t which) {
        const CurrentEncounter& fight = CurrentEncounter::instance();
        if (fight.isMythicPlus() || fight.getId() == 0) {
            page.fail(L("planner.only_bosses"));
            return;
        }
        fight_plan::PullSketch sketch = sketchOfPull(data);
        if (sketch.people.empty()) page.fail(L("planner.no_raid"));
        else {
            planner::PullPage::Wish same = wish;
            (wish.log.empty() ? same.fight : same.startMs) = which;
            page.take(std::move(sketch), std::move(same));
        }
    };
    if (!openPull(wish.log, wish.startMs, wish.report, wish.fight, wish.token)) {
        if (wish.log.empty()) page.reportFailed();
        else page.fail(uiManager_->takeLandingNotice());
    }
    takePull_ = {};
    screen.pullIsThere();
}

bool Application::openPull(const std::string& log, int32_t startMs, const std::string& report, int32_t fight, const std::string& token) {
    if (!log.empty()) {
        if (!loadCombatLog(log, startMs != INT32_MIN)) return false;
        pendingPullStartMs_ = startMs;
        runEncounterLoop();
        clearCombatLog();
        return true;
    }
    const std::string link = fight >= 0 ? reportFightUrl(report, fight) : report;
    if (runWarcraftLogsFlow(link, token.empty() ? storedWclAccessToken() : token)) return true;
    // Back to the link, with the reason
    if (awow::wclLoadFailure().kind != awow::WclFailure::None) awow::wclLoadFailure().url = link;
    return false;
}

Application::PlanEnd Application::runPlan(const std::filesystem::path& file, bool fresh, fight_plan::NameBook& names, HeldPull& held) {
    // Neither the file's name nor what is wrong with it goes into the log: both can have somebody's name in them
    AWOW_LOG_INFO("PLAN", "Opening a plan");
    uiManager_->unloadDatabases();
    std::optional<PlanSession::Watch> watch;
    std::optional<double> pullFrom;
    bool night = false;
    std::optional<fight_plan::FightPlan> plan;
    {
        PlanSession session(*uiManager_, file, fresh, names);
        if (const auto opened = session.open(); !opened) {
            // Not logged as an error, which the next replay would show a warning for
            AWOW_LOG_INFO("PLAN", "Plan not opened");
            return PlanEnd::Failed;
        }
        uiManager_->setWindowTitle("AwowLab - " + session.plan().encounterName + " (Plan)");
        uiManager_->resetNavigationFlags();
        held.encounter = session.plan().encounter;
        held.boss = session.plan().encounterName;
        session.setRaids(held.raids);
        if (held.sketch) {
            session.holdAgainst(*held.sketch, held.miss);
            if (held.night) session.holdNight(held.night);
            else session.offerNight(nightOf(held.source).size());
        }
        uiManager_->setFrameTask([&session] { session.follow(awlui::Now()); });
        uiManager_->run();
        uiManager_->setFrameTask({});
        if (session.wantsPull()) return PlanEnd::Pull;
        watch = session.toWatch();
        held.miss = session.miss();
        if (!session.holdsPull()) held.sketch.reset();       // put away
        if (!session.holdsNight()) held.night.reset();
        night = session.wantsNight();
        pullFrom = session.wantsPullReplay();
        if (pullFrom) plan = session.plan();
    }
    if (night) {
        readNight(held);
        return PlanEnd::Again;
    }
    if (pullFrom) return watchPull(held, std::move(*plan), *pullFrom);
    return watch ? watchPlan(std::move(watch->plan), watch->at, names) : PlanEnd::Left;
}

Application::PlanEnd Application::watchPlan(fight_plan::FightPlan plan, double at, const fight_plan::NameBook& names) {
    AWOW_LOG_INFO("PLAN", "Showing a plan as a replay");
    uiManager_->unloadDatabases();
    uiManager_->setWindowTitle("AwowLab - " + plan.encounterName + " (Plan)");
    const std::string shared = names.shared(plan, false);
    PlanReplay replay(*uiManager_, std::move(plan), shared);
    // Everybody in a snapshot has a stand-in, as in the plan's file
    uiManager_->setExportCallback([&replay](const ExtractedData*, const std::vector<Annotation>& notes, const std::vector<AutoAnnotationTrigger>& rules,
                                            const std::vector<CachedAnnotationEvent>& events, int32_t from, int32_t until) {
        return exportSnapshot(replay.toShare(), notes, rules, events, from, until);
    });
    uiManager_->goTo(at);
    uiManager_->resetNavigationFlags();
    uiManager_->run();
    uiManager_->setExportCallback(exportSnapshot);
    return endOfReplay();
}

Application::PlanEnd Application::watchPull(const HeldPull& held, fight_plan::FightPlan plan, double at) {
    AWOW_LOG_INFO("PLAN", "Showing a pull with a plan over it");
    uiManager_->unloadDatabases();
    const PlanOverPull over(*uiManager_, std::move(plan), *held.sketch);
    fromPlan_ = true;
    pendingMomentMs_ = static_cast<int32_t>(std::lround(at * 1000));
    const planner::PullPage::Wish& from = held.source;
    const bool opened = openPull(from.log, from.startMs, from.report, from.fight, from.token);
    fromPlan_ = false;
    pendingMomentMs_ = INT32_MIN;
    pendingPullStartMs_ = INT32_MIN;
    // The log may be gone since; the plan is still there
    return opened ? endOfReplay() : PlanEnd::Again;
}

Application::PlanEnd Application::endOfReplay() const {
    return uiManager_->shouldReturnToLandingPage() || uiManager_->shouldLoadPendingFile() || !uiManager_->shouldReturnToEncounterSelector() ? PlanEnd::Left : PlanEnd::Again;
}

bool Application::runSnapshotImport(const std::string& filepath) {
    if (awow::files::isPlanPath(filepath) || awow::files::isPagePath(filepath)) {
        // Whoever opens a plan wants to see it, and whoever drops it here to work on it
        runPlanner(awow::files::pathFromUtf8(filepath), !singleInstance_ || !singleInstance_->wasDropped());
        return true;
    }
    AWOW_LOG_INFO("SNAPSHOT", "Importing snapshot: " + filepath);

    // Ensure clean state before importing - clear any leftover data from previous sessions
    uiManager_->unloadDatabases();

    snapshot::SnapshotImporter importer;
    auto result = importer.importSnapshot(filepath, [this](const std::string& phase, float progress) {
        uiManager_->renderProgressFrame(LF("loading.snapshot", phase.c_str()), progress);
    });

    if (!result.success) {
        AWOW_LOG_ERROR("SNAPSHOT", "Import failed: " + result.errorMessage);
        return false;
    }

    if (!result.data) {
        AWOW_LOG_ERROR("SNAPSHOT", "Import succeeded but no data returned");
        return false;
    }

    AWOW_LOG_INFO("SNAPSHOT", "Snapshot imported successfully.");
    AWOW_LOG_INFO("SNAPSHOT", "  Encounter: " + result.encounterName);
    AWOW_LOG_INFO("SNAPSHOT", "  Time window: " + std::to_string(result.windowStartMs) + "ms - " + std::to_string(result.windowEndMs) + "ms");
    AWOW_LOG_INFO("SNAPSHOT", "  Position events: " + std::to_string(result.data->actorEvents.size()));
    AWOW_LOG_INFO("SNAPSHOT", "  Spell casts: " + std::to_string(result.data->spellCastEvents.size()));
    AWOW_LOG_INFO("SNAPSHOT", "  Annotations: " + std::to_string(result.annotations.size()));
    AWOW_LOG_INFO("SNAPSHOT", "  Triggers JSON: " + std::to_string(result.triggersJson.size()) + " bytes");

    // Global encounter info, read by trigger persistence and snapshot export
    CurrentEncounter::instance().set(
        result.encounterName,
        result.encounterId,
        result.difficulty,
        result.mapId,
        result.encounterDurationMs
    );

    std::string title = "AwowLab - " + result.encounterName + " (Snapshot)";
    uiManager_->setWindowTitle(title);

    EncounterDataLoader loader;
    loader.setPerformanceMonitoring(true);
    DatabaseBundle bundle = loader.loadFromExtractedData(*result.data);

    if (!bundle.isValid()) {
        AWOW_LOG_ERROR("SNAPSHOT", "Failed to create database bundle from snapshot data");
        return false;
    }
    bundle.combatDb->setClipStart(result.windowStartMs);

    loader.loadIntoUI(uiManager_.get(), bundle, *result.data, result.encounterId);

    // Load triggers and cached events directly into AutoAnnotationTriggerManager
    auto* triggerManager = uiManager_->getAutoAnnotationTriggerManager();
    if (triggerManager) {
        // These define the auto-annotation rules that created the cached events
        if (!result.triggersJson.empty()) {
            if (triggerManager->deserializeTriggersFromJson(result.triggersJson)) {
                AWOW_LOG_INFO("SNAPSHOT", "Loaded triggers from snapshot JSON (" + std::to_string(result.triggersJson.size()) + " bytes)");
            } else {
                AWOW_LOG_WARNING("SNAPSHOT", "Failed to parse triggers JSON from snapshot");
            }
        }

        // This restores pre-computed trigger results so annotations display correctly
        if (!result.cachedEvents.empty()) {
            triggerManager->setCachedEvents(result.cachedEvents);
            AWOW_LOG_INFO("SNAPSHOT", "Loaded " + std::to_string(result.cachedEvents.size()) + " cached annotation events");
        }
    }

    uiManager_->showSnapshotNotes(result.annotations);

    uiManager_->setExportCallback(exportSnapshot);

    uiManager_->resetNavigationFlags();
    uiManager_->run();

    // Check if we exited because a new file was received
    if (uiManager_->shouldLoadPendingFile() && singleInstance_) {
        // Reset flag before getting the file to allow subsequent loads
        uiManager_->resetNavigationFlags();

        std::string pendingPath = singleInstance_->getAndClearPendingFile();
        if (!pendingPath.empty()) {
            uiManager_->unloadDatabases();
            return runSnapshotImport(pendingPath);
        }
    }

    uiManager_->unloadDatabases();

    AWOW_LOG_INFO("SNAPSHOT", "Returning to landing page...");
    return true;
}
