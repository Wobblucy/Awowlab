#include "SessionFilm.h"
#include "Application.h"
#include "ApplicationParts.h"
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

// Unix epoch milliseconds
int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

// Used when nothing is saved and the monitor cannot be asked
constexpr int kFallbackWindowWidth = 1280;
constexpr int kFallbackWindowHeight = 720;
// A first-run window takes this share of the primary monitor
constexpr double kDefaultWindowScreenFraction = 0.8;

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

}  // namespace

namespace app_parts {

awow::ReplayExit replayExitReason(const UIManager& ui) {
    if (ui.shouldReturnToLandingPage()) return awow::ReplayExit::ReturnHome;
    if (ui.shouldRefreshEncounters()) return awow::ReplayExit::Refresh;
    if (ui.shouldReturnToEncounterSelector()) return awow::ReplayExit::ChangeEncounter;
    return awow::ReplayExit::Closed;
}

std::string reportFightUrl(const std::string& reportCode, int32_t fightId) {
    return std::string("https://") + warcraftlogs::site::host() + "/reports/" + reportCode
         + "#fight=" + std::to_string(fightId);
}

std::string storedWclAccessToken() {
    return WclSettings::readFrom(SettingsCache::instance().get()).accessToken;
}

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

}  // namespace app_parts

using namespace app_parts;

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
    // It works on a copy of the session, since the card goes on reading this one.
    std::future<bool> comparing;
    std::shared_ptr<benchmark::BenchmarkSession> apart;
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
        // One pull at a time
        if (comparing.valid()) {
            if (comparing.wait_for(std::chrono::seconds(0)) !=
                std::future_status::ready) {
                return state();
            }

            const bool ok = comparing.get();
            comparing = {};
            if (ok) {
                AWOW_LOG_INFO("BENCHMARK", "Pull " + std::to_string(pullsSeen) + " compared");
                session.takeComparison(*apart);
                session.recordLivePull(pullsSeen, reading.durationMs, reading.kill);
                statusLine = L("benchmark.live_waiting_next");
            } else {
                AWOW_LOG_WARNING("BENCHMARK", "A pull ended but would not compare");
                skip(reading, apart->liveSkipReason());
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

        apart = std::make_shared<benchmark::BenchmarkSession>(session);
        comparing = std::async(std::launch::async, [work = apart, pull, selfName]() {
            return work->compareLivePull(pull.logPath, pull.startOffset,
                                         pull.endOffset, pull.encounterId,
                                         selfName);
        });

        return state();
    });

    if (comparing.valid()) comparing.wait();

    watcher.stop();
}

bool Application::runSnapshotImport(const std::string& filepath) {
    // One opened while another is on screen takes its place
    std::string next = filepath;
    bool shown = false;
    while (!next.empty()) {
        const std::string path = std::exchange(next, {});
        shown = showSnapshot(path, next);
    }
    return shown;
}

bool Application::showSnapshot(const std::string& filepath, std::string& next) {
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

        next = singleInstance_->getAndClearPendingFile();
    }

    uiManager_->unloadDatabases();

    AWOW_LOG_INFO("SNAPSHOT", "Returning to landing page...");
    return true;
}
