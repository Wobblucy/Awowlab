#include "Core/UIManager.h"
#include "AbilityPreview/BossPreviewScreen.h"
#include "Planner/PlannerScreen.h"
#include "Progress/ProgressScreen.h"
#include "Core/ErrorLogger.h"
#include "Core/GameSpellNames.h"
#include "../../Database/EventDatabase.h"
#include "../../Database/SpellCastDatabase.h"
#include "../../Database/OutputWriter.h"
#include "../../Parser/Include/Encounter/EncounterSegment.h"
#include "AnnotationManager/include/TriggerEvaluators/TriggerEvaluatorCommon.h"
#include "UI/Panels/Navigation/UIEncounterSelector.h"
#include "UI/Panels/Navigation/UILandingPage.h"
#include "UI/Panels/WarcraftLogs/UIWarcraftLogsPanel.h"
#include "UI/SpellIconLoader.h"
#include "UI/UISettings.h"
#include "Core/Utils/ExecutablePath.h"
#include "Core/WarcraftLogsSession.h"
#include "Core/UnifiedSettings.h"
#include "Core/MapVisualizer.h"
#include "Core/UIWindowManager.h"
#include "UI/ActorAppearanceSettings.h"
#include "Core/CurrentEncounter.h"
#include "Core/Benchmark/BenchmarkSession.h"
#include "Core/StringInterner.h"
#include "Core/LocalizationManager.h"
#include "Core/SettingsSync.h"
#include "Core/SpellNameDatabase.h"
#include "Parser/SpecializationColors.h"
#include "AwlUI/Components.h"
#include "AwlUI/Images.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Widgets.h"
#include "UI/Benchmark/UIClassificationReview.h"
#include "UI/Benchmark/UIMentorPreview.h"
#include "UI/Benchmark/UIPrepareWizard.h"
#include "UI/Benchmark/UIBenchmarkReportCard.h"
#include "UI/Benchmark/ReportContextBuilder.h"
#include "PlayAlong/UIPlayerSelector.h"
#include "UI/Panels/WarcraftLogs/UISpendConfirm.h"
#include "Core/Settings/WclSettings.h"
#include <ctime>
#include <algorithm>
#include <optional>
#include <string_view>
#include <unordered_set>
#include <GLFW/glfw3.h>

UIManager::UIManager(int width, int height, const std::string& title)
    : windowManager(std::make_unique<WindowManager>(width, height, title))
    , vulkanRenderer(std::make_unique<VulkanRenderer>())
    , selectedEncounterIndex_(0)
{
}

UIManager::~UIManager() {
    // Before the renderer and its device go
    awlui::ClearImages();
    if (imageTextures_ && vulkanRenderer && vulkanRenderer->getDevice() != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(vulkanRenderer->getDevice());
        for (TextureHandle& texture : images_) {
            imageTextures_->destroyTexture(texture);
        }
        imageTextures_->flushDeletionQueue(true);
    }
    images_.clear();
    imageTextures_.reset();
}

bool UIManager::initialize() {
    if (!windowManager->initialize()) {
        AWOW_LOG_ERROR("UI", "Failed to initialize window manager - check GLFW and display configuration");
        return false;
    }

    if (!vulkanRenderer->initialize(windowManager->getWindow())) {
        AWOW_LOG_ERROR("UI", "Failed to initialize Vulkan renderer - check GPU drivers and Vulkan support");
        return false;
    }

    // Images the UI asks awlui for by path are loaded here, as textures
    imageTextures_ = std::make_unique<VulkanTextureManager>();
    if (imageTextures_->initialize(vulkanRenderer->getDevice(), vulkanRenderer->getPhysicalDevice(),
                                   vulkanRenderer->getGraphicsQueue(),
                                   vulkanRenderer->getCommandPool(), VK_NULL_HANDLE)) {
        awlui::SetImageLoader([this](const char* path) {
            const std::string fullPath = awow::getExecutableDirectory() + path;
            auto texture = imageTextures_->loadTextureFromFile(fullPath, path);
            if (!texture) {
                AWOW_LOG_WARNING("UI", std::string("Image not found: ") + fullPath);
                return ImTextureID{};
            }
            images_.push_back(*texture);
            return reinterpret_cast<ImTextureID>(texture->descriptorSet);
        });
    }

    AWOW_LOG_INFO("UI", "UI Manager initialized successfully");
    return true;
}

void UIManager::loadEventDatabase(const EventDatabase* db) {
    if (vulkanRenderer) {
        vulkanRenderer->loadEventDatabase(db);
    }
}

void UIManager::loadSpellCastDatabase(const SpellCastDatabase* db) {
    if (vulkanRenderer) {
        vulkanRenderer->loadSpellCastDatabase(db);
    }
}

bool UIManager::loadSpellGCDData(const std::string& csvPath) {
    if (vulkanRenderer) {
        return vulkanRenderer->loadSpellGCDData(csvPath);
    }
    return false;
}

void UIManager::loadResourceDatabase(const ResourceDatabase* db) {
    if (vulkanRenderer) {
        vulkanRenderer->loadResourceDatabase(db);
    }
}

void UIManager::loadCombatDatabase(const CombatDatabase* db) {
    if (vulkanRenderer) {
        vulkanRenderer->loadCombatDatabase(db);
    }
}

void UIManager::loadDeathDatabase(const DeathDatabase* db) {
    if (vulkanRenderer) {
        vulkanRenderer->loadDeathDatabase(db);
    }
}

void UIManager::loadAuraDatabase(const AuraDatabase* db) {
    if (vulkanRenderer) {
        vulkanRenderer->loadAuraDatabase(db);
    }
}

void UIManager::loadDispelDatabase(const DispelDatabase* db) {
    if (vulkanRenderer) {
        vulkanRenderer->loadDispelDatabase(db);
    }
}

void UIManager::loadAvoidanceDatabase(const AvoidanceDatabase* db) {
    if (vulkanRenderer) {
        vulkanRenderer->loadAvoidanceDatabase(db);
    }
}

void UIManager::loadEmoteDatabase(const EmoteDatabase* db) {
    if (vulkanRenderer) {
        vulkanRenderer->loadEmoteDatabase(db);
    }
}

void UIManager::loadCombatantInfo(const std::vector<CombatantInfoEvent>& combatantInfo) {
    if (vulkanRenderer) {
        vulkanRenderer->loadCombatantInfo(combatantInfo);
    }
}

void UIManager::generateFallbackColors() {
    if (vulkanRenderer) {
        vulkanRenderer->generateFallbackColors();
    }
}

void UIManager::loadMapChangeEvents(const std::vector<MapChangeEvent>& mapChanges, uint32_t encounterId) {
    if (vulkanRenderer) {
        vulkanRenderer->loadMapChangeEvents(mapChanges, encounterId);
    }
}

void UIManager::loadSpellNameMap(const std::unordered_map<uint32_t, std::string>& spellNameMap) {
    if (vulkanRenderer) {
        vulkanRenderer->loadSpellNameMap(spellNameMap);
    }
}

void UIManager::loadSpellDataForIds(const std::unordered_set<uint32_t>& spellIds) {
    if (vulkanRenderer) {
        auto* iconLoader = vulkanRenderer->getSpellIconLoader();
        if (iconLoader) {
            iconLoader->loadMappingsForIds(spellIds);
        }
    }
}

void UIManager::loadActorNpcIdMap(const std::unordered_map<int32_t, uint32_t>& actorIdToNpcId) {
    if (vulkanRenderer) {
        vulkanRenderer->loadActorNpcIdMap(actorIdToNpcId);
    }
}

void UIManager::loadGuidToNameMap(const std::unordered_map<std::string, std::string>& guidToNameMap) {
    if (vulkanRenderer) {
        vulkanRenderer->loadGuidToNameMap(guidToNameMap);
    }
}

void UIManager::loadHealthScalingData(uint64_t avgPlayerHealth,
                                       const std::unordered_map<std::string, uint64_t>& actorMaxHealth) {
    if (vulkanRenderer) {
        vulkanRenderer->loadHealthScalingData(avgPlayerHealth, actorMaxHealth);
    }
}

void UIManager::setExtractedData(const ExtractedData* data) {
    if (vulkanRenderer) {
        vulkanRenderer->setExtractedData(data);
    }
}

void UIManager::setExportCallback(ExportSnapshotCallback callback) {
    if (vulkanRenderer) {
        vulkanRenderer->setExportCallback(std::move(callback));
    }
}

bool UIManager::showEncounterSelector(const std::vector<EncounterSegment>& encounters) {
    return showEncounterSelectorWithRefresh(encounters, 0, 0, 0, nullptr);
}

namespace {

// A log or report from a Chinese or Korean game names its bosses in that
// language, and the fonts only hold the letters asked for so far.
template <class Fight>
void loadFightNameLetters(ImGuiManager& imgui, const std::vector<Fight>& fights, std::string Fight::*name) {
    std::vector<std::string> names;
    names.reserve(fights.size());
    for (const Fight& fight : fights) names.push_back(fight.*name);
    imgui.loadCjkFontsForStrings(names);
}

}  // namespace

bool UIManager::showEncounterSelectorWithRefresh(
    const std::vector<EncounterSegment>& encounters,
    size_t totalLines,
    size_t parsedBytes,
    size_t totalBytes,
    std::function<bool()> refreshCallback
) {
    UIEncounterSelector selector;
    selector.setEncounters(encounters, encounterLogPath_);
    selector.setFileInfo(totalLines, parsedBytes, totalBytes);
    loadFightNameLetters(*vulkanRenderer->getImGuiManager(), encounters, &EncounterSegment::encounterName);

    AWOW_LOG_INFO("UI", "Showing encounter selector UI...");

    std::vector<EncounterSegment> currentEncounters = encounters;

    while (!windowManager->shouldClose()) {
        windowManager->waitForNextFrame();

        if (windowManager->wasResized()) {
            vulkanRenderer->handleResize();
            windowManager->resetResizedFlag();
        }

        if (pendingFileChecker_ && pendingFileChecker_()) {
            AWOW_LOG_INFO("UI", "Pending file received while in encounter selector");
            pendingFileFlag_ = true;
            return false;  // Exit to handle pending file
        }

        if (selector.isReturnToHomeRequested()) {
            AWOW_LOG_INFO("UI", "Return to home requested");
            return false;  // Causes caller to return to landing page
        }

        if (selector.isRefreshRequested()) {
            selector.clearRefreshRequest();

            if (refreshCallback) {
                AWOW_LOG_INFO("UI", "Refresh requested, calling callback...");
                bool foundNew = refreshCallback();

                if (foundNew) {
                    // The caller re-fetches and shows the selector again
                    return false;
                } else {
                    AWOW_LOG_INFO("UI", "No new encounters found.");
                }
            }
        }

        bool selectionMade = vulkanRenderer->drawFrameWithEncounterSelector(&selector);

        if (selectionMade) {
            selectedEncounterIndex_ = selector.getSelectedEncounterIndex();
            AWOW_LOG_INFO("UI", "Encounter selected");
            return true;
        }
    }

    return false;
}

size_t UIManager::getSelectedEncounterIndex() const {
    return selectedEncounterIndex_;
}

void UIManager::setWindowTitle(const std::string& title) {
    if (windowManager) {
        windowManager->setWindowTitle(title);
    }
}

void* UIManager::getGlfwWindow() const {
    if (windowManager) {
        return windowManager->getWindow();
    }
    return nullptr;
}

void UIManager::run() {
    AWOW_LOG_INFO("UI", "Starting render loop...");

    while (!windowManager->shouldClose()) {
        const MapVisualizer* replay = vulkanRenderer->getMapVisualizer();
        if (replay && replay->filmSize()) windowManager->pollEvents();   // as fast as it goes
        else windowManager->waitForNextFrame(replay && replay->isPlaybackActive());

        if (windowManager->wasResized()) {
            vulkanRenderer->handleResize();
            windowManager->resetResizedFlag();
        }

        // The home page may have been left while it was reading them
        pollGameSpellNames();
        if (frameTask_) frameTask_();
        vulkanRenderer->drawFrame();

        // Check for auto-save of settings (every 10s if dirty), and take in
        // what the overlay saved
        SettingsCache::instance().tick();
        for (const std::string& name : awow::takeSettingsFromOtherProgram()) {
            if (name != "locale") continue;
            if (auto locale = LocalizationManager::parseLocale(SettingsCache::instance().get().locale)) {
                LocalizationManager::instance().setLocale(*locale);
                SpellNameDatabase::instance().setSpellNameLocale(*locale);
            }
        }

        if (pendingFileChecker_ && pendingFileChecker_()) {
            AWOW_LOG_INFO("UI", "Pending file received from another instance, exiting render loop");
            pendingFileFlag_ = true;
            break;
        }

        if (vulkanRenderer->shouldReturnToEncounterSelector() ||
            vulkanRenderer->shouldReturnToLandingPage() ||
            vulkanRenderer->shouldRefreshEncounters()) {
            AWOW_LOG_INFO("UI", "User requested navigation, exiting render loop");
            break;
        }
    }

    // Wait for GPU to finish all in-flight frames before exiting
    // This prevents semaphore reuse issues when transitioning between replays
    vulkanRenderer->waitForDeviceIdle();

    AWOW_LOG_INFO("UI", "Render loop ended");
}

bool UIManager::shouldReturnToEncounterSelector() const {
    if (vulkanRenderer) {
        return vulkanRenderer->shouldReturnToEncounterSelector();
    }
    return false;
}

bool UIManager::shouldReturnToLandingPage() const {
    if (vulkanRenderer) {
        return vulkanRenderer->shouldReturnToLandingPage();
    }
    return false;
}

void UIManager::resetNavigationFlags() {
    if (vulkanRenderer) {
        vulkanRenderer->resetNavigationFlags();
    }
    pendingFileFlag_ = false;
}

bool UIManager::shouldRefreshEncounters() const {
    if (vulkanRenderer) {
        return vulkanRenderer->shouldRefreshEncounters();
    }
    return false;
}

void UIManager::resetRefreshFlag() {
    if (vulkanRenderer) {
        vulkanRenderer->resetRefreshFlag();
    }
}

bool UIManager::shouldLoadPendingFile() const {
    return pendingFileFlag_;
}

void UIManager::setPendingFileChecker(std::function<bool()> checker) {
    pendingFileChecker_ = std::move(checker);
}

void UIManager::unloadDatabases() {
    if (vulkanRenderer) {
        vulkanRenderer->unloadDatabases();
    }
}

void UIManager::beginSwap() {
    if (MapVisualizer* map = vulkanRenderer->getMapVisualizer()) map->beginSwap();
}

void UIManager::endSwap() {
    if (MapVisualizer* map = vulkanRenderer->getMapVisualizer()) map->endSwap();
}

void UIManager::setPlanView(planner::PlanView* view) {
    if (MapVisualizer* map = vulkanRenderer->getMapVisualizer()) map->setPlanView(view);
}

void UIManager::setSceneOverlay(std::function<void(Camera3D& camera, double seconds)> overlay) {
    if (MapVisualizer* map = vulkanRenderer->getMapVisualizer()) map->setSceneOverlay(std::move(overlay));
}

void UIManager::goTo(double seconds) {
    if (MapVisualizer* map = vulkanRenderer->getMapVisualizer()) map->goTo(seconds);
}

void UIManager::loadLetters(const std::vector<std::string>& texts) {
    vulkanRenderer->getImGuiManager()->loadCjkFontsForStrings(texts);
}

bool UIManager::canSwap() const {
    const MapVisualizer* map = vulkanRenderer->getMapVisualizer();
    return map && map->canSwap();
}

void UIManager::showSnapshotNotes(const std::vector<Annotation>& notes) {
    MapVisualizer* visualizer = vulkanRenderer ? vulkanRenderer->getMapVisualizer() : nullptr;
    if (visualizer) visualizer->showSnapshotNotes(notes);
}

AutoAnnotationTriggerManager* UIManager::getAutoAnnotationTriggerManager() {
    return vulkanRenderer ? vulkanRenderer->getAutoAnnotationTriggerManager() : nullptr;
}

LandingPageResult UIManager::showLandingPage(warcraftlogs::ResponseCache* responseCache) {
    UILandingPage landingPage;

    // Carry over whatever the last action reported, then clear it so the
    // message shows once rather than on every return to the menu.
    if (landingToolResult_.open) {
        landingPage.setToolResult(landingToolResult_);
        landingToolResult_ = ToolResult{};
    }
    if (!landingNotice_.empty()) {
        landingPage.setNotice(awlui::Status::Error, landingNotice_);
        landingNotice_.clear();
    }

    if (responseCache) {
        landingPage.setResponseCache(responseCache);
    }

    AWOW_LOG_INFO("UI", "Showing landing page...");

    LandingPageResult result{LandingPageChoice::Exit, ""};

    // Once nothing moves and no input has come for a few frames (hover and
    // popups take a frame or two to settle), the page waits for input
    // instead of drawing the same frame again. The timeout keeps the pending
    // file check running.
    constexpr int kSettleFrames = 3;
    constexpr double kIdleWaitSeconds = 0.25;
    int quietFrames = 0;

    while (!windowManager->shouldClose()) {
        if (quietFrames >= kSettleFrames && !awlui::Animating()) {
            windowManager->waitEvents(kIdleWaitSeconds);
        } else {
            windowManager->waitForNextFrame();
        }
        quietFrames = awlui::InputPending() ? 0 : quietFrames + 1;

        if (windowManager->wasResized()) {
            vulkanRenderer->handleResize();
            windowManager->resetResizedFlag();
            quietFrames = 0;
        }

        if (pendingFileChecker_ && pendingFileChecker_()) {
            AWOW_LOG_INFO("UI", "Pending file received while on landing page");
            result = LandingPageResult{LandingPageChoice::LoadPendingFile, ""};
            break;
        }

        if (const auto names = landingPage.takeNewNames(); !names.empty()) {
            vulkanRenderer->getImGuiManager()->loadCjkFontsForStrings(names);
        }
        bool selectionMade = vulkanRenderer->drawFrameWithLandingPage(&landingPage);

        // Once its art and fonts are up, for the debug memory log
        static bool homeMemoryLogged = false;
        static bool firstFrameLogged = false;
        if (!firstFrameLogged) {
            vulkanRenderer->logGpuMemory("first frame");
            firstFrameLogged = true;
        }
        if (!homeMemoryLogged && awlui::FrameNumber() > 30) {
            char label[96];
            const ImVec2 atlas = awlui::FontAtlasSize();
            std::snprintf(label, sizeof(label), "home page shown (font atlas %dx%d)", static_cast<int>(atlas.x),
                          static_cast<int>(atlas.y));
            vulkanRenderer->logGpuMemory(label);
            homeMemoryLogged = true;
        }

        if (selectionMade) {
            result = landingPage.getResult();
            AWOW_LOG_INFO("UI", "Landing page choice made: " + std::to_string(static_cast<int>(result.choice)));
            break;
        }
    }

    return result;
}

int32_t UIManager::showFightSelector(warcraftlogs::WarcraftLogsSession* session) {
    UIWarcraftLogsPanel fightSelector;
    fightSelector.setSession(session);
    if (session) {
        loadFightNameLetters(*vulkanRenderer->getImGuiManager(), session->getFights(), &warcraftlogs::WclFight::name);
    }

    AWOW_LOG_INFO("UI", "Showing WarcraftLogs fight selector...");

    while (!windowManager->shouldClose()) {
        windowManager->waitForNextFrame();

        if (windowManager->wasResized()) {
            vulkanRenderer->handleResize();
            windowManager->resetResizedFlag();
        }

        if (pendingFileChecker_ && pendingFileChecker_()) {
            AWOW_LOG_INFO("UI", "Pending file received while in fight selector");
            pendingFileFlag_ = true;
            return -2;  // Special return value to indicate pending file
        }

        bool selectionMade = vulkanRenderer->drawFrameWithFightSelector(&fightSelector);

        if (selectionMade) {
            int32_t fightId = fightSelector.getSelectedFightId();
            AWOW_LOG_INFO("UI", "Fight selected: " + std::to_string(fightId));
            return fightId;
        }

        if (fightSelector.isCancelled()) {
            AWOW_LOG_INFO("UI", "Fight selection cancelled");
            return -1;
        }
    }

    return -1;
}

bool UIManager::showLoadingOverlay(
    const std::string& title,
    std::function<bool(std::function<void(const std::string&, float)>)> task
) {
    std::string currentMessage = L("loading.starting");
    float currentProgress = -1.0f;  // Indeterminate
    bool taskSuccess = false;

    auto progressCallback = [&](const std::string& msg, float progress) {
        currentMessage = msg;
        currentProgress = progress;

        if (!windowManager->shouldClose()) {
            windowManager->pollEvents();

            if (windowManager->wasResized()) {
                vulkanRenderer->handleResize();
                windowManager->resetResizedFlag();
            }

            vulkanRenderer->getImGuiManager()->loadCjkFontsForStrings({title, currentMessage});
            vulkanRenderer->drawFrameWithProgress(title, currentMessage, currentProgress);
        }
    };

    taskSuccess = task(progressCallback);

    return taskSuccess && !windowManager->shouldClose();
}

void UIManager::renderProgressFrame(const std::string& message, float progress) {
    if (windowManager->shouldClose()) {
        return;
    }

    windowManager->pollEvents();

    if (windowManager->wasResized()) {
        vulkanRenderer->handleResize();
        windowManager->resetResizedFlag();
    }

    vulkanRenderer->getImGuiManager()->loadCjkFontsForStrings({message});
    vulkanRenderer->drawFrameWithProgress(L("common.loading"), message, progress);
}

bool UIManager::confirmPointsSpend(const std::string& fightName, int points) {
    auto& settings = SettingsCache::instance();
    if (!settings.get().wclAskBeforeSpending) return true;

    const int64_t now = static_cast<int64_t>(std::time(nullptr));
    vulkanRenderer->getImGuiManager()->loadCjkFontsForStrings({fightName});
    awow::UISpendConfirm confirm(fightName, points, awow::wclPointUsage(now).used);
    while (!windowManager->shouldClose()) {
        windowManager->waitForNextFrame();
        if (windowManager->wasResized()) {
            vulkanRenderer->handleResize();
            windowManager->resetResizedFlag();
        }
        awow::UISpendConfirm::Result result = awow::UISpendConfirm::Result::Waiting;
        vulkanRenderer->drawFrameWithImGuiCallback([&]() { result = confirm.render(); });
        if (result == awow::UISpendConfirm::Result::Back) return false;
        if (result == awow::UISpendConfirm::Result::Download) {
            if (confirm.dontAskAgain()) {
                settings.get().wclAskBeforeSpending = false;
                settings.markDirty();
            }
            return true;
        }
    }
    return false;   // Window closed
}

void UIManager::runBossPreview() {
    // The page can replace the art files
    ability_preview::BossPreviewScreen screen;
    if (MapVisualizer* map = vulkanRenderer->getMapVisualizer()) {
        map->letGoOfEffectArt();
        const RoleDefaults& looks = map->getWindowManager()->getAppearanceSettings().getRoleDefaults();
        screen.setCreaturesMove(looks.enemyLook != EnemyLook::InGameStill);
    }
    screen.open(vulkanRenderer->getPhysicalDevice(), vulkanRenderer->getDevice(), vulkanRenderer->getGraphicsQueue(),
                vulkanRenderer->getCommandPool(), vulkanRenderer->hasSrgbSurface());
    bool done = false;
    while (!done && !windowManager->shouldClose()) {
        windowManager->waitForNextFrame();
        if (windowManager->wasResized()) {
            vulkanRenderer->handleResize();
            windowManager->resetResizedFlag();
        }
        vulkanRenderer->drawFrameWithImGuiCallback(
            [&]() { done = screen.render(); },
            [&](VkCommandBuffer cmd, uint32_t slot) { screen.record(cmd, slot); });
    }
}

bool UIManager::runProgressReport(progress::ProgressScreen& screen) {
    screen.setIcons(vulkanRenderer->getSpellIconLoader());
    screen.refresh();
    while (!windowManager->shouldClose()) {
        windowManager->waitForNextFrame();
        if (windowManager->wasResized()) {
            vulkanRenderer->handleResize();
            windowManager->resetResizedFlag();
        }
        if (const std::vector<std::string> names = screen.takeNewNames(); !names.empty()) {
            vulkanRenderer->getImGuiManager()->loadCjkFontsForStrings(names);
        }
        auto outcome = progress::ProgressScreen::Outcome::Stay;
        vulkanRenderer->drawFrameWithImGuiCallback([&]() { outcome = screen.render(); });
        if (outcome == progress::ProgressScreen::Outcome::Replay) return true;
        if (outcome == progress::ProgressScreen::Outcome::Leave) return false;
    }
    return false;
}

bool UIManager::runPlannerPage(planner::PlannerScreen& screen) {
    using planner::PlannerScreen;
    vulkanRenderer->ensureSceneResources();   // the floors come with them
    screen.setIcons(vulkanRenderer->getSpellIconLoader());
    screen.setFloors([this](uint32_t encounter) -> std::optional<PlannerScreen::Floor> {
        MapVisualizer* map = vulkanRenderer->getMapVisualizer();
        if (!map) return std::nullopt;
        const auto [texture, bounds] = map->floorOf(encounter);
        if (!texture) return std::nullopt;
        return PlannerScreen::Floor{(ImTextureID)texture, bounds.minX, bounds.maxX, bounds.minY, bounds.maxY};
    });
    screen.refresh();
    while (!windowManager->shouldClose()) {
        windowManager->waitForNextFrame();
        if (windowManager->wasResized()) {
            vulkanRenderer->handleResize();
            windowManager->resetResizedFlag();
        }
        if (pendingFileChecker_ && pendingFileChecker_()) {
            pendingFileFlag_ = true;
            return false;
        }
        if (const std::vector<std::string> names = screen.takeNewNames(); !names.empty()) loadLetters(names);
        auto outcome = PlannerScreen::Outcome::Stay;
        vulkanRenderer->drawFrameWithImGuiCallback([&]() { outcome = screen.render(); });
        if (outcome != PlannerScreen::Outcome::Stay) return outcome != PlannerScreen::Outcome::Leave;
    }
    return false;
}

ability_preview::NoteEffects* UIManager::enemyArt() {
    MapVisualizer* map = vulkanRenderer->getMapVisualizer();
    return map ? &map->enemyArt() : nullptr;
}

std::vector<uint16_t> UIManager::roomsOf(uint32_t encounter) const {
    const MapVisualizer* map = vulkanRenderer->getMapVisualizer();
    return map ? map->roomsOf(encounter) : std::vector<uint16_t>{};
}

void UIManager::showReplayAt(int32_t ms) {
    if (MapVisualizer* map = vulkanRenderer->getMapVisualizer()) map->setCurrentTime(ms);
}

PlayAlong::PlayerSelection UIManager::pickBenchmarkPlayer(
    const std::vector<PlayAlong::PlayerInfo>& players, const PlayAlong::PickContext& context) {

    // Same selector Play Along uses. Picking a player out of a report is the
    // same job in both cases, and a second list would drift away from this one.
    // Their names may need Chinese or Korean glyphs, which come with the fight
    // otherwise
    std::vector<std::string> names;
    names.reserve(players.size());
    for (const auto& player : players) names.push_back(player.name);
    vulkanRenderer->getImGuiManager()->loadCjkFontsForStrings(names);

    PlayAlong::UIPlayerSelector selector;
    selector.setPlayers(players);
    selector.setContext(context);
    selector.open();

    while (!windowManager->shouldClose()) {
        windowManager->waitForNextFrame();

        if (windowManager->wasResized()) {
            vulkanRenderer->handleResize();
            windowManager->resetResizedFlag();
        }

        bool finished = false;
        vulkanRenderer->drawFrameWithImGuiCallback([&]() {
            finished = selector.render();
        });

        if (finished) return selector.getSelection();
    }

    return {};   // Window closed
}

void UIManager::runClassificationReview(
    uint16_t specId,
    const std::unordered_map<uint32_t, std::string>& spellNames) {

    benchmark_ui::UIClassificationReview review;
    benchmark_ui::ClassificationReviewContext context;
    context.specId = specId;
    // The referenced map is the session's, which outlives this modal loop.
    context.spellNames = &spellNames;
    context.iconLoader = vulkanRenderer ? vulkanRenderer->getSpellIconLoader() : nullptr;

    review.setVisible(true);

    while (!windowManager->shouldClose() && review.isVisible()) {
        windowManager->waitForNextFrame();

        if (windowManager->wasResized()) {
            vulkanRenderer->handleResize();
            windowManager->resetResizedFlag();
        }

        vulkanRenderer->drawFrameWithImGuiCallback([&]() {
            // Returns true the frame everything is confirmed. Closing early is
            // allowed - the reference is already saved, and the comparison
            // blocks until the rest are ruled on.
            if (review.render(context)) {
                review.setVisible(false);
            }
        });
    }
}

bool UIManager::runPrepareWizard(
    uint16_t specId,
    const std::string& playerName,
    const std::unordered_map<uint32_t, std::string>& spellNames) {

    benchmark_ui::UIPrepareWizard wizard;
    benchmark_ui::PrepareWizardContext context;
    benchmark_ui::fillPrepareContext(context, specId, playerName, spellNames);
    benchmark_ui::setPrepareIcons(context, vulkanRenderer ? vulkanRenderer->getSpellIconLoader() : nullptr);

    // Back from Check through a step tab or a check's fix link opens there
    wizard.open(prepareStartStep_);
    prepareStartStep_ = 0;
    bool confirmed = false;
    bool reviewRequested = false;

    while (!windowManager->shouldClose() && wizard.isOpen()) {
        windowManager->waitForNextFrame();

        if (windowManager->wasResized()) {
            vulkanRenderer->handleResize();
            windowManager->resetResizedFlag();
        }

        // Deferred out of the frame, as in runLiveCompareReport
        if (reviewRequested) {
            reviewRequested = false;
            runClassificationReview(specId, spellNames);
        }

        vulkanRenderer->drawFrameWithImGuiCallback([&]() {
            const auto result = wizard.render(context);
            if (result == benchmark_ui::PrepareResult::Confirmed) confirmed = true;
        });

        reviewRequested = wizard.consumeReviewRequest();
    }

    return confirmed;
}

bool UIManager::runMentorPreview(
    const std::unordered_map<uint32_t, std::string>& spellNames) {

    auto& session = benchmark::BenchmarkSession::instance();
    if (!session.mentorProfile()) return false;

    benchmark_ui::UIMentorPreview preview;
    benchmark_ui::MentorPreviewContext context;
    context.spellNames = spellNames;
    context.encounterName = CurrentEncounter::instance().getName();
    context.iconLoader = vulkanRenderer ? vulkanRenderer->getSpellIconLoader()
                                        : nullptr;

    preview.setVisible(true);
    bool reviewRequested = false;

    while (!windowManager->shouldClose() && preview.isVisible()) {
        windowManager->waitForNextFrame();

        if (windowManager->wasResized()) {
            vulkanRenderer->handleResize();
            windowManager->resetResizedFlag();
        }

        // Re-read each frame: a re-cut after the review reassigns the profile,
        // and a pointer captured once would be left dangling.
        context.profile = session.mentorProfile();
        if (!context.profile) break;

        vulkanRenderer->drawFrameWithImGuiCallback([&]() {
            const auto action = preview.render(context);
            if (action == benchmark_ui::PreviewAction::ReopenPrepare) {
                // Deferred out of the frame, as in runLiveCompareReport
                reviewRequested = true;
                prepareStartStep_ = preview.reopenStep();
                preview.setVisible(false);
            }
        });
    }

    return reviewRequested;
}

void UIManager::runBenchmarkReport() {
    runLiveCompareReport(nullptr);
}

void UIManager::runLiveCompareReport(const std::function<LiveWatchState()>& onPoll) {
    auto& session = benchmark::BenchmarkSession::instance();

    benchmark_ui::UIBenchmarkReportCard card;
    benchmark_ui::ReportContext context;

    // Rebuilt every frame rather than captured once. The context holds raw
    // pointers into the session, and recompare() reassigns the profiles and
    // the result behind them - a cached pointer would be left dangling the
    // moment the user cleared a blocker from inside this loop.
    SpellIconLoader* iconLoader =
        vulkanRenderer ? vulkanRenderer->getSpellIconLoader() : nullptr;
    const auto refreshContext = [&]() {
        context = benchmark_ui::buildReportContext(session, iconLoader);
    };
    refreshContext();

    card.setVisible(true);

    // Set inside the frame callback, acted on after it closes. The review runs
    // its own render loop, and starting one from within an open frame nests
    // two render loops, which crashes.
    bool reviewRequested = false;

    while (!windowManager->shouldClose() && card.isVisible()) {
        windowManager->waitForNextFrame();

        if (windowManager->wasResized()) {
            vulkanRenderer->handleResize();
            windowManager->resetResizedFlag();
        }

        if (reviewRequested) {
            reviewRequested = false;
            runClassificationReview(session.specId(), session.spellNames());
            session.recompare();
        }

        // Live mode: swap in a newer pull if one finished. Done before the
        // context is rebuilt so the card draws the new numbers this frame
        // rather than the next one, and outside the frame callback below
        // because this can open a picker with a render loop of its own.
        std::string liveStatus;
        bool liveReading = false;
        if (onPoll) {
            LiveWatchState state = onPoll();
            liveStatus = std::move(state.status);
            liveReading = state.reading;
        }

        refreshContext();
        context.liveReading = liveReading;
        context.liveStatus = std::move(liveStatus);

        vulkanRenderer->drawFrameWithImGuiCallback([&]() {
            const auto action = card.render(context);

            switch (action) {
                case benchmark_ui::ReportAction::ReviewClasses:
                    // Blocked on classification; deferred to after this frame
                    reviewRequested = true;
                    break;

                case benchmark_ui::ReportAction::RebuildMentor:
                    // Closes the card: the rebuild happens a layer up, after
                    // this loop returns and the source log can be re-opened.
                    session.requestMentorRebuild();
                    card.setVisible(false);
                    break;

                case benchmark_ui::ReportAction::Dismiss:
                    card.setVisible(false);
                    break;

                case benchmark_ui::ReportAction::ShowLivePull:
                    session.showLivePull(card.getRequestedLivePull());
                    break;

                default:
                    // OpenReplay and JumpToTime need the replay loaded, which
                    // this flow deliberately never did. Left for when the card
                    // can hand the loaded log back to the encounter view.
                    break;
            }
        });
    }
}

