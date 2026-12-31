#include "Core/MapVisualizer.h"
#include "Core/FrameDataProvider.h"
#include "Core/RenderingCoordinator.h"
#include "Core/UIWindowManager.h"
#include "Core/NoteIconOverlay.h"
#include "Core/HostileSpellCollector.h"
#include "Geometry/CustomShapeRegistry.h"
#include "Vulkan/Textures/VulkanTextureManager.h"
#include "UI/SpellIconLoader.h"  // For SpellIconLoader -> ISpellIconRenderer conversion
#include "Core/MapChangeController.h"
#include "UI/EncounterTextureManager.h"
#include "UI/UIActorSelector.h"
#include "UI/Panels/Navigation/UIHelpPanel.h"
#include "UI/Panels/Combat/UIMeterPanel.h"
#include "Color/ActorColorGenerator.h"
#include "Playback/PlaybackController.h"
#include "Camera/Camera3D.h"
#include "Animation/ActorPositionInterpolator.h"
#include "Camera/CameraController.h"
#include "Input/MouseRaycaster.h"
#include "../../Database/EventDatabase.h"
#include "../../Database/SpellCastDatabase.h"
#include "../../Database/ResourceDatabase.h"
#include "../../Database/CombatDatabase.h"
#include "../../Database/DeathDatabase.h"
#include "../../Database/AuraDatabase.h"
#include "../../Database/AvoidanceDatabase.h"
#include "../../Database/OutputWriter.h"
#ifndef NDEBUG
#include "../../Database/DebugDatabaseDumper.h"
#endif
#include "AnnotationManager/include/AnnotationManager.h"
#include "UI/Replay/SubjectMenu.h"
#include "AwlUI/Layout.h"
#include "AbilityPreview/NoteEffects.h"
#include "AnnotationManager/include/AutoAnnotationTriggerManager.h"
#include "UI/Panels/MapNotes/MapNotesPanel.h"
#include "Core/ReplayLayout.h"
#include "AssetResolver.h"
#include <fstream>
#include <iterator>
#include <set>
#include "Core/SpellNameDatabase.h"
#include "AnnotationManager/include/AutoAnnotationTypes.h"
#include "UI/SpellGCDDatabase.h"
#include "UI/Panels/Navigation/BossTimerStrip.h"
#include "Core/FrameProfiler.h"
#include "Core/DebugConfig.h"
#include "Core/UnifiedSettings.h"
#include "Core/Utils/ExecutablePath.h"
#include "Core/Benchmark/BenchmarkSession.h"
#include "Core/CurrentEncounter.h"
#include "AwlUI/Widgets.h"
#include "AwlUI/Theme.h"
#include "Core/LocalizationManager.h"
#include "Core/ErrorLogger.h"
#include "Planner/PlanTimeline.h"
#include "Planner/PlanView.h"
#include "PlayAlong/PlayAlongLayer.h"
#include "PlayAlong/PlayAlongSetup.h"
#include <imgui.h>
#include <cmath>
#include <unordered_set>

namespace {
    // Screen-space distance threshold for actor selection (in pixels)
    constexpr float kScreenProximityThreshold = 100.0f;
    constexpr float kScreenProximityThresholdSq = kScreenProximityThreshold * kScreenProximityThreshold;

    // How near a unit a right-click has to be for the unit's menu
    constexpr float kMenuPickRadius = 20.0f;

    constexpr float kMouseRotateSensitivity = 0.005f;   // radians per pixel, right drag
    constexpr float kMiddleDragPanSensitivity = 0.005f;
    constexpr float kWheelZoomStep = 5.0f;
    constexpr int32_t kKeyboardSkipMs = 5000;           // Q / E

    float distanceBetween(const ImVec2& a, const ImVec2& b) {
        float dx = a.x - b.x;
        float dy = a.y - b.y;
        return std::sqrt(dx * dx + dy * dy);
    }
}

MapVisualizer::MapVisualizer()
    : frameDataProvider_(std::make_unique<FrameDataProvider>())
    , renderingCoordinator_(std::make_unique<RenderingCoordinator>())
    , uiWindowManager_(std::make_unique<UIWindowManager>())
    , colorGenerator_(std::make_shared<ActorColorGenerator>())
    , playbackController_(std::make_shared<PlaybackController>())
    , camera3D_(std::make_shared<Camera3D>())
    , positionInterpolator_(std::make_shared<ActorPositionInterpolator>())
    , cameraController_(std::make_shared<CameraController>())
    , mouseRaycaster_(std::make_unique<MouseRaycaster>())
    , annotationManager_(std::make_unique<AnnotationManager>())
    , mapNotesPanel_(std::make_unique<MapNotesPanel>())
    , autoAnnotationTriggerManager_(std::make_unique<AutoAnnotationTriggerManager>())
    , mapChangeController_(std::make_unique<MapChangeController>())
    , rightClickStartPos_(0.0f, 0.0f)
    , lastFrameTime_(-1.0)
    , shouldReturnToEncounterSelector_(false)
    , shouldReturnToLandingPage_(false)
    , shouldRefreshEncounters_(false)
{
    frameDataProvider_->setPlaybackController(playbackController_);
    frameDataProvider_->setPositionInterpolator(positionInterpolator_);
    frameDataProvider_->setColorGenerator(colorGenerator_);
    frameDataProvider_->setActorSelector(uiWindowManager_->getActorSelector());

    renderingCoordinator_->setCamera(camera3D_);
    renderingCoordinator_->setCameraController(cameraController_);
    renderingCoordinator_->setColorGenerator(colorGenerator_);
    renderingCoordinator_->setAppearanceSettings(uiWindowManager_->getAppearanceSettingsPtr());
    renderingCoordinator_->setAnnotationManager(annotationManager_.get());

    uiWindowManager_->setPlaybackController(playbackController_);
    uiWindowManager_->setColorGenerator(colorGenerator_);
    uiWindowManager_->setCamera(camera3D_);
    uiWindowManager_->loadSettings();

    mapChangeController_->setRenderingCoordinator(renderingCoordinator_.get());
    mapChangeController_->setFrameDataProvider(frameDataProvider_.get());
    mapChangeController_->setPlaybackController(playbackController_.get());

    playbackController_->setResetCallback([this]() {
        positionInterpolator_->reset();
        // Clear active auto-annotations when timeline resets (cache stays valid)
        if (autoAnnotationTriggerManager_) {
            autoAnnotationTriggerManager_->clearAutoAnnotations(annotationManager_.get());
        }
    });

    {
        MapNotesPanel::Owners owners;
        owners.notes = annotationManager_.get();
        owners.rules = autoAnnotationTriggerManager_.get();
        owners.icons = renderingCoordinator_->getSpellIconLoader();
        owners.nowMs = [this]() { return getCurrentTime(); };
        owners.pullStartMs = [this]() { return playbackController_->getMinTime(); };
        owners.seek = [this](int32_t ms) { playbackController_->setCurrentTime(ms); };
        owners.loadSpells = [this](const std::unordered_set<uint32_t>& spellIds) {
            SpellNameDatabase::instance().loadSpellIds(spellIds);
            if (auto* icons = renderingCoordinator_->getSpellIconLoader()) icons->loadMappingsForIds(spellIds);
        };
        owners.spellName = [this](uint32_t spellId) -> std::string {
            if (const auto it = spellNameMap_.find(spellId); it != spellNameMap_.end() && !it->second.empty()) {
                return it->second;
            }
            const char* name = SPELL_NAME(spellId);
            return name ? std::string(name) : std::string();
        };
        owners.unitName = [this](const std::string& guid) { return uiWindowManager_->describeUnit(guid).name; };
        owners.unitColour = [this](const std::string& guid) {
            const ui::UnitMenuSubject unit = uiWindowManager_->describeUnit(guid);
            return unit.isPlayer ? awlui::theme::ClassTextColour(unit.colour) : awlui::theme::TextSecondary;
        };
        owners.lookAt = [this](float x, float y) {
            camera3D_->setTarget(x, y, 0.0f);
            uiWindowManager_->getCameraSettings().enableFollow = false;
        };
        owners.canPlayEffect = [this](const AutoAnnotationTrigger& note) {
            return renderingCoordinator_->noteEffects().canPlay(note);
        };
        owners.switchToFree = []() { replay::ReplayLayout::instance().setMode(replay::LayoutMode::Free); };
        mapNotesPanel_->setOwners(owners);
    }
    uiWindowManager_->setMapNotesPanel(mapNotesPanel_.get());

    autoAnnotationTriggerManager_->setEffectCheck([this](const AutoAnnotationTrigger& note) {
        return renderingCoordinator_->noteEffects().canPlay(note);
    });

    // When triggers are modified (added/updated/removed), invalidate cache to force rebuild
    autoAnnotationTriggerManager_->setChangeCallback([this]() {
        if (autoAnnotationTriggerManager_ && annotationManager_) {
            autoAnnotationTriggerManager_->clearAutoAnnotations(annotationManager_.get());
        }
    });

    // Auto-load spell GCD data from binary data file (version selected in settings)
    std::string spellDataVersion = SettingsCache::instance().get().spellDataVersion;
    std::string binPath = awow::getExecutableDirectory() + "data\\spell_data_" + spellDataVersion + ".bin";
    loadSpellGCDData(binPath);

    setUpSubjectMenu();
}

void MapVisualizer::setUpSubjectMenu() {
    subjectOwners_.notes = annotationManager_.get();
    subjectOwners_.describe = [this](std::string_view guid) { return uiWindowManager_->describeUnit(guid); };
    subjectOwners_.spotOf = [this](std::string_view guid) -> std::optional<ImVec2> {
        if (!frameDataProvider_ || !frameDataProvider_->hasPositions()) return std::nullopt;
        const auto& positions = frameDataProvider_->getActorPositions();
        const auto it = positions.find(guid);
        if (it == positions.end() || !it->second.hasPosition) return std::nullopt;
        return ImVec2(it->second.x, it->second.y);
    };
    subjectOwners_.act = [this](ui::UnitAction action, const std::string& guid) {
        uiWindowManager_->runUnitAction(action, guid);
    };
    subjectOwners_.openMapNotes = [this]() { mapNotesPanel_->openTab(MapNotesPanel::Tab::Placed); };
    subjectOwners_.resetCamera = [this]() { uiWindowManager_->getCameraSettings().resetRequested = true; };
    subjectOwners_.editNote = [this](uint64_t noteId) { mapNotesPanel_->openNote(noteId); };
    ui::UnitMenuHooks hooks;
    hooks.facts = [this](std::string_view guid) { return uiWindowManager_->unitFacts(guid); };
    hooks.addToMap = [this](std::string_view guid, std::string_view name) {
        replay::drawAddToMapRows(subjectOwners_, guid, name);
    };
    hooks.shapeAndColour = true;
    ui::setUnitMenuHooks(std::move(hooks));
}

MapVisualizer::~MapVisualizer() {
    // The menus' hooks point into this object
    ui::setUnitMenuHooks({});
    uiWindowManager_->saveSettings();
}

bool MapVisualizer::initialize3D(VkDevice device, VkPhysicalDevice physicalDevice, VkRenderPass renderPass,
                                  VkQueue graphicsQueue, VkCommandPool commandPool, bool srgbTarget) {
    if (!renderingCoordinator_->initialize3D(device, physicalDevice, renderPass, graphicsQueue, commandPool, srgbTarget)) {
        return false;
    }

    // The texture manager for MTL files is attached later, in initializeSpellIcons
    std::string customModelsPath = awow::getExecutableDirectory() + "custom_models";
    auto customShapeRegistry = std::make_shared<CustomShapeRegistry>(device, physicalDevice);
    customShapeRegistry->loadRotations();
    customShapeRegistry->scanDirectory(customModelsPath);  // Models load lazily

    // Baked season model pack: pre-decimated creature models in the GPU wire
    // format. getShape() resolves these instantly (memcpy -> GPU) with no OBJ
    // parsing. There is one pack per season, and around a new patch both the
    // old and the new season's ship. In name order, so the newer one counts
    // where they differ.
    {
        const std::filesystem::path appDir = awow::getExecutableDirectory();
        std::set<std::filesystem::path> packs;
        for (const char* folder : {awow::kGameDataFolder, "data"}) {
            std::error_code ec;
            std::filesystem::directory_iterator dit(appDir / folder, ec), dend;
            for (; !ec && dit != dend; dit.increment(ec)) {
                if (dit->path().extension() == ".awmp") packs.insert(dit->path().filename());
            }
        }
        for (const std::filesystem::path& pack : packs) {
            customShapeRegistry->loadBakedPack(awow::shippedDataFile(appDir, pack).string());
        }
    }

    // A directory refresh destroys shape textures; drop the descriptor sets
    // that were built for them
    customShapeRegistry->setShapesReplacedCallback([this]() {
        renderingCoordinator_->clearTexturedModelDescriptorCache();
    });

    renderingCoordinator_->setCustomShapeRegistry(customShapeRegistry);

    uiWindowManager_->setCustomShapeRegistry(customShapeRegistry.get(), customModelsPath);

    return true;
}

bool MapVisualizer::initializeSpellIcons(VkDevice device, VkPhysicalDevice physicalDevice,
                                          VkQueue graphicsQueue, VkCommandPool commandPool,
                                          VkDescriptorPool descriptorPool) {
    // This must happen after initialize3D which creates the registry
    auto* customRegistry = renderingCoordinator_->getCustomShapeRegistry();
    if (customRegistry) {
        auto customModelTextureManager = std::make_shared<VulkanTextureManager>();
        if (customModelTextureManager->initialize(device, physicalDevice, graphicsQueue,
                                                   commandPool, descriptorPool)) {
            customRegistry->setTextureManager(customModelTextureManager);
            customModelTextureManager_ = std::move(customModelTextureManager);
        }
    }

    encounterTextureManager_ = std::make_unique<EncounterTextureManager>();
    if (encounterTextureManager_->initialize(device, physicalDevice, graphicsQueue, commandPool, descriptorPool)) {
        mapChangeController_->setEncounterTextureManager(encounterTextureManager_.get());
    } else {
        AWOW_LOG_WARNING("Rendering", "Encounter texture manager failed to initialize; per-encounter floor textures are disabled");
    }

    return renderingCoordinator_->initializeSpellIcons(device, physicalDevice, graphicsQueue,
                                                        commandPool, descriptorPool);
}

void MapVisualizer::letGoOfEffectArt() {
    renderingCoordinator_->noteEffects().letGo();
}

void MapVisualizer::cleanup3D(VkDevice device) {
    if (auto* customRegistry = renderingCoordinator_->getCustomShapeRegistry()) {
        customRegistry->cleanup(device);
    }
    if (customModelTextureManager_) {
        customModelTextureManager_->flushDeletionQueue(true);
        customModelTextureManager_.reset();
    }

    if (encounterTextureManager_) {
        encounterTextureManager_->cleanup();
    }
    renderingCoordinator_->cleanup3D(device);
}

void MapVisualizer::beginSwap() {
    swapping_ = true;
    uiWindowManager_->pullChanged();
    // The ones on the map right now were made from the old version
    if (autoAnnotationTriggerManager_) {
        autoAnnotationTriggerManager_->clearAutoAnnotations(annotationManager_.get());
        autoAnnotationTriggerManager_->clearCache();
    }
}

void MapVisualizer::endSwap() {
    swapping_ = false;
    // Somebody the new version hasn't got can't stay picked
    const std::string selected = getSelectedActorGuid();
    if (!selected.empty() && !frameDataProvider_->getGuidToName().contains(selected)) {
        uiWindowManager_->getActorSelector()->clearSelection();
    }
}

void MapVisualizer::loadEventDatabase(const EventDatabase* db) {
    frameDataProvider_->loadEventDatabase(db, swapping_);
    if (swapping_) {
        updateMinimapBounds();
        return;
    }

    // The time spent in menus or loading isn't a frame delta
    lastFrameTime_ = -1.0;

    // Clear loaded custom models on encounter swap (lazy reload as needed)
    if (auto* registry = renderingCoordinator_->getCustomShapeRegistry()) {
        registry->clearLoadedModels();
    }

    updateMinimapBounds();
    centerCameraOnEncounter();

    // Set initial map from first event's mapId (handles cases where MAP_CHANGE doesn't fire)
    if (db && !db->empty()) {
        uint16_t initialMapId = db->getFirstMapId();
        float firstX = db->getFirstX();
        float firstY = db->getFirstY();
        mapChangeController_->setInitialMap(initialMapId, firstX, firstY);
    }
}

void MapVisualizer::updateMinimapBounds() {
    if (!frameDataProvider_->hasBounds()) {
        return;
    }
    renderingCoordinator_->setMinimapBounds(
        static_cast<int32_t>(frameDataProvider_->getMinX()), static_cast<int32_t>(frameDataProvider_->getMaxX()),
        static_cast<int32_t>(frameDataProvider_->getMinY()), static_cast<int32_t>(frameDataProvider_->getMaxY()));
}

void MapVisualizer::centerCameraOnEncounter() {
    if (!frameDataProvider_->hasBounds()) {
        return;
    }
    float centerX = (frameDataProvider_->getMinX() + frameDataProvider_->getMaxX()) / 2.0f;
    float centerY = (frameDataProvider_->getMinY() + frameDataProvider_->getMaxY()) / 2.0f;
    camera3D_->setTarget(centerX, centerY, 0.0f);
}

void MapVisualizer::loadSpellCastDatabase(const SpellCastDatabase* db) {
    frameDataProvider_->loadSpellCastDatabase(db, swapping_);

    if (db && !db->empty()) {
        renderingCoordinator_->preloadSpellIcons(db->getUniqueSpellIDs());
    }
}

bool MapVisualizer::loadSpellGCDData(const std::string& path) {
    spellGCDDatabase_ = std::make_unique<SpellGCDDatabase>();
    // Try binary format first (preferred), fall back to CSV
    if (path.ends_with(".bin")) {
        if (spellGCDDatabase_->loadFromBinary(path)) {
            return true;
        }
    } else if (spellGCDDatabase_->loadFromCSV(path)) {
        return true;
    }
    AWOW_LOG_WARNING("Data", "Failed to load spell GCD data from " + path + "; GCD display falls back to 1.5s");
    return false;
}

void MapVisualizer::loadResourceDatabase(const ResourceDatabase* db) {
    frameDataProvider_->loadResourceDatabase(db);
}

void MapVisualizer::loadCombatDatabase(const CombatDatabase* db) {
    frameDataProvider_->loadCombatDatabase(db);
}

void MapVisualizer::loadDeathDatabase(const DeathDatabase* db) {
    frameDataProvider_->loadDeathDatabase(db);
    uiWindowManager_->loadDeathDatabase(db);
}

void MapVisualizer::loadAuraDatabase(const AuraDatabase* db) {
    uiWindowManager_->loadAuraDatabase(db);
    frameDataProvider_->loadAuraDatabase(db);

    // Needs both SpellCastDatabase and AuraDatabase, so it runs here
    buildHostileCreatureSpells();
    if (swapping_) return;

    if (autoAnnotationTriggerManager_) {
        autoAnnotationTriggerManager_->setSpellNameMap(&spellNameMap_);
        std::unordered_set<uint32_t> enemySpells;
        for (const HostileCreatureSpells& creature : hostileCreatureSpells_) {
            for (const auto* ids : {&creature.spell_ids, &creature.debuff_ids, &creature.damage_ids, &creature.buff_ids}) {
                enemySpells.insert(ids->begin(), ids->end());
            }
        }
        autoAnnotationTriggerManager_->loadFromFile(enemySpells);
    }

    // Placed notes are saved per boss, under the same name the rules use
    const auto& encounter = CurrentEncounter::instance();
    if (annotationManager_ && encounter.hasEncounter()) {
        annotationManager_->setCurrentEncounter(encounter.getId(), encounter.getName(), "");
    }
}

void MapVisualizer::loadDispelDatabase(const DispelDatabase* db) {
    frameDataProvider_->loadDispelDatabase(db);
}

void MapVisualizer::loadAvoidanceDatabase(const AvoidanceDatabase* db) {
    frameDataProvider_->loadAvoidanceDatabase(db);
}

void MapVisualizer::loadEmoteDatabase(const EmoteDatabase* db) {
    frameDataProvider_->loadEmoteDatabase(db);
}

void MapVisualizer::loadCombatantInfo(const std::vector<CombatantInfoEvent>& combatantInfo) {
    // Only spec IDs are cached. The generator applies class colors at lookup
    // time from the cached spec, so the class-colors setting can switch
    // between class and generated colors without a reload.
    combatants_.clear();
    for (const auto& info : combatantInfo) {
        if (!info.player_guid.empty() && info.spec_id > 0) {
            colorGenerator_->cacheSpecId(info.player_guid, info.spec_id);
        }
        // A local log repeats COMBATANT_INFO at every encounter start
        const bool seen = std::any_of(combatants_.begin(), combatants_.end(),
                                      [&info](const auto& c) { return c.first == info.player_guid; });
        if (!info.player_guid.empty() && !seen) {
            combatants_.emplace_back(info.player_guid, info.spec_id);
            const auto name = guidToNameMap_.find(info.player_guid);
            if (name != guidToNameMap_.end()) frameDataProvider_->addPlayer(info.player_guid, name->second);
        }
    }
}

bool MapVisualizer::openPlayAlongSetup(const std::string& self, const std::string& where,
                                       const std::string& startWith) {
    // Offered: every player of the pull with a name, so one who took part
    std::vector<PlayAlong::PlayerInfo> players;
    for (const auto& [guid, specId] : combatants_) {
        std::string name;
        if (const auto it = guidToNameMap_.find(guid); it != guidToNameMap_.end()) name = it->second;
        if (name.empty()) name = std::string(colorGenerator_->getActorName(guid));
        if (name.empty()) continue;
        PlayAlong::PlayerInfo player;
        player.guid = guid;
        player.name = name;
        player.specId = specId;
        players.push_back(std::move(player));
    }
    if (players.empty()) return false;

    stopPlayAlong();
    playbackController_->pause();
    PlayAlong::PickContext context;
    context.purpose = PlayAlong::PickFor::PlayAlong;
    context.where = where;
    context.self = self;
    playAlongSetup_ = std::make_unique<PlayAlong::PlayAlongSetup>(
        players, context, frameDataProvider_->getSpellCastDatabase(), extractedData_, startWith);
    return true;
}

std::optional<VkExtent2D> MapVisualizer::filmSize() const {
    const auto size = planView_ ? planView_->filmSize() : std::nullopt;
    if (!size) return std::nullopt;
    return VkExtent2D{size->first, size->second};
}

MapVisualizer::FilmPicture MapVisualizer::nextFilmPicture() {
    using Next = planner::PlanView::FilmNext;
    if (!planView_) return FilmPicture::None;
    const Next next = planView_->nextFilmPicture(*playbackController_);
    if (next == Next::None) return FilmPicture::None;
    if (next == Next::Soon) return FilmPicture::Soon;
    followTime();
    return next == Next::Keep ? FilmPicture::Keep : FilmPicture::Unkept;
}

void MapVisualizer::drawFilmScene(VkDevice device, VkCommandBuffer cmd, VkExtent2D extent) {
    const VkExtent2D window = cachedExtent_;
    const Camera3D users = *camera3D_;
    planView_->placeFilmCamera(*camera3D_);
    drawingFilm_ = true;
    render3D(device, cmd, extent);
    drawingFilm_ = false;
    *camera3D_ = users;
    cachedExtent_ = window;
}

void MapVisualizer::drawOverFilm(ImDrawList* draw, ImVec2 size) {
    const Camera3D users = *camera3D_;
    planView_->placeFilmCamera(*camera3D_);
    if (annotationManager_) NoteIconOverlay::renderMarkers(*annotationManager_, *camera3D_, playbackController_->getCurrentTime(), draw, size);
    planView_->drawOverFilm({*playbackController_, *camera3D_, renderingCoordinator_->getSpellIconLoader()}, draw, size);
    *camera3D_ = users;
}

void MapVisualizer::takeFilmPicture(const uint8_t* pixels, bool bgra) { planView_->takeFilmPicture(pixels, bgra); }
void MapVisualizer::showFilmPicture(ImTextureID picture) { planView_->showFilmPicture(picture); }
void MapVisualizer::filmFailed() { planView_->filmFailed(); }

void MapVisualizer::goTo(double seconds) { planner::goTo(*playbackController_, seconds); }

void MapVisualizer::setPlanView(planner::PlanView* view) {
    if (planView_) planView_->giveCameraBack(*camera3D_);
    planView_ = view;
    if (planView_) planView_->takeCamera(*camera3D_);
}

std::pair<void*, MapWorldBounds> MapVisualizer::floorOf(uint32_t encounterId) {
    if (!encounterTextureManager_ || !encounterTextureManager_->isInitialized()) return {};
    const MapWorldBounds bounds = encounterTextureManager_->setCurrentEncounter(encounterId);
    return {bounds.valid ? encounterTextureManager_->getCurrentImGuiTextureID() : nullptr, bounds};
}

ability_preview::NoteEffects& MapVisualizer::enemyArt() { return renderingCoordinator_->noteEffects(); }

std::vector<uint16_t> MapVisualizer::roomsOf(uint32_t encounterId) const {
    return encounterTextureManager_ ? encounterTextureManager_->roomsOf(encounterId) : std::vector<uint16_t>{};
}

void MapVisualizer::generateFallbackColors() {
    // Call after loadCombatantInfo() so player class colors are already set
    frameDataProvider_->generateFallbackColors();
}

void MapVisualizer::loadMapChangeEvents(const std::vector<MapChangeEvent>& mapChanges, uint32_t encounterId) {
    if (swapping_) {
        mapChangeController_->replaceMapChangeEvents(mapChanges);
        return;
    }
    mapChangeController_->setCurrentEncounterId(encounterId);
    mapChangeController_->loadMapChangeEvents(mapChanges);
}

void MapVisualizer::loadSpellNameMap(const std::unordered_map<uint32_t, std::string>& spellNameMap) {
    spellNameMap_ = spellNameMap;
    frameDataProvider_->loadSpellNameMap(&spellNameMap_);
}

void MapVisualizer::loadGuidToNameMap(const std::unordered_map<std::string, std::string>& guidToNameMap) {
    guidToNameMap_ = guidToNameMap;
    frameDataProvider_->loadGuidToNameMap(&guidToNameMap_);
}

void MapVisualizer::loadActorNpcIdMap(const std::unordered_map<int32_t, uint32_t>& actorIdToNpcId) {
    uiWindowManager_->loadActorNpcIdMap(actorIdToNpcId);
}

void MapVisualizer::loadHealthScalingData(uint64_t avgPlayerHealth,
                                           const std::unordered_map<std::string, uint64_t>& actorMaxHealth) {
    uiWindowManager_->loadHealthScalingData(avgPlayerHealth, actorMaxHealth);
}

void MapVisualizer::setExtractedData(const ExtractedData* data) {
    extractedData_ = data;
    if (uiWindowManager_) uiWindowManager_->setExtractedData(data);
}

void MapVisualizer::setExportCallback(ExportSnapshotCallback callback) {
    exportCallback_ = std::move(callback);
}

void MapVisualizer::buildHostileCreatureSpells() {
    HostileSpellCollector collector;
    hostileCreatureSpells_ = collector.collect(
        frameDataProvider_->getSpellCastDatabase(),
        uiWindowManager_->getAuraDatabase(),
        frameDataProvider_->getCombatDatabase(),
        frameDataProvider_->getEventDatabase(),
        colorGenerator_.get()
    );

    {
        MapNotesPanel::Owners& owners = mapNotesPanel_->owners();
        owners.casts = frameDataProvider_->getSpellCastDatabase();
        owners.combat = frameDataProvider_->getCombatDatabase();
        owners.auras = uiWindowManager_->getAuraDatabase();
        owners.events = frameDataProvider_->getEventDatabase();
        owners.enemies = &hostileCreatureSpells_;
    }
    uiWindowManager_->setHostileCreatureSpells(hostileCreatureSpells_);

    if (auto* bossTimer = uiWindowManager_->getBossTimerStrip()) {
        mapNotesPanel_->owners().enemyCasts = &bossTimer->enemies();
        bossTimer->setDatabases(
            frameDataProvider_->getSpellCastDatabase(),
            uiWindowManager_->getAuraDatabase(),
            frameDataProvider_->getCombatDatabase(),
            colorGenerator_.get()
        );
    }

}

// Playback control delegations
void MapVisualizer::setTimeRange(int32_t start_ms, int32_t end_ms) {
    playbackController_->loadTimeRange(start_ms, end_ms);
}

void MapVisualizer::setCurrentTime(int32_t time_ms) {
    playbackController_->setCurrentTime(time_ms);
}

int32_t MapVisualizer::getCurrentTime() const {
    return playbackController_->getCurrentTime();
}

int32_t MapVisualizer::getMaxTime() const {
    return playbackController_->getMaxTime();
}

void MapVisualizer::play() { playbackController_->play(); }
void MapVisualizer::pause() { playbackController_->pause(); }
void MapVisualizer::togglePlayPause() { playbackController_->togglePlayPause(); }
bool MapVisualizer::isPlaybackActive() const { return playbackController_->isPlaying(); }
void MapVisualizer::setPlaybackSpeed(float speed) { playbackController_->setSpeed(speed); }

bool MapVisualizer::shouldReturnToEncounterSelector() const {
    return shouldReturnToEncounterSelector_;
}

bool MapVisualizer::shouldReturnToLandingPage() const {
    return shouldReturnToLandingPage_;
}

bool MapVisualizer::shouldRefreshEncounters() const {
    return shouldRefreshEncounters_;
}

void MapVisualizer::resetNavigationFlags() {
    shouldReturnToEncounterSelector_ = false;
    shouldReturnToLandingPage_ = false;
    shouldRefreshEncounters_ = false;
}

void MapVisualizer::resetRefreshFlag() {
    shouldRefreshEncounters_ = false;
}

void MapVisualizer::startPlayAlong(const std::string& playerGuid, const std::string& playerName,
                                   const PlayAlong::PlayAlongKeybindSettings& keybinds) {
    stopPlayAlong();
    playAlong_ = std::make_unique<PlayAlong::PlayAlongLayer>(playerGuid, playerName, keybinds,
                                                             frameDataProvider_->getSpellCastDatabase(),
                                                             *colorGenerator_);
    frameDataProvider_->setPositionAdjuster(
        [layer = playAlong_.get()](auto& positions) { layer->adjustPositions(positions); });

    // Paused where the replay was: Start counts down and plays on from here
    playbackController_->setLoop(false);
    playbackController_->pause();

    // The game's camera: behind the clone, looking a little down. V swaps to
    // the orbit view and back.
    cameraBeforePlayAlong_ = {camera3D_->getYaw(), camera3D_->getPitch(), camera3D_->getDistance(),
                              camera3D_->getHeightOffset(), camera3D_->isChaseMode(),
                              camera3D_->isOrthographicMode()};
    camera3D_->setOrthographicMode(false);
    camera3D_->zoom(12.0f - camera3D_->getDistance());
    camera3D_->setHeightOffset(5.0f);
    camera3D_->rotate(0.0f, 0.3f);
    camera3D_->setChaseMode(true);
}

void MapVisualizer::stopPlayAlong() {
    if (!playAlong_) return;
    frameDataProvider_->setPositionAdjuster(nullptr);
    playAlong_.reset();
    playbackController_->setLoop(true);
    playbackController_->pause();

    const CameraBefore& before = cameraBeforePlayAlong_;
    camera3D_->setChaseMode(before.chase);
    camera3D_->setHeightOffset(before.height);
    camera3D_->zoom(before.distance - camera3D_->getDistance());
    camera3D_->rotate(before.yaw - camera3D_->getYaw(), before.pitch - camera3D_->getPitch());
    camera3D_->setOrthographicMode(before.orthographic);
}

void MapVisualizer::unloadDatabases() {
    // Play Along and its setup hold the casts
    playAlongSetup_.reset();
    stopPlayAlong();

    // Clear database pointers before the databases go out of scope
    frameDataProvider_->loadEventDatabase(nullptr);
    frameDataProvider_->loadSpellCastDatabase(nullptr);
    frameDataProvider_->loadResourceDatabase(nullptr);
    frameDataProvider_->loadCombatDatabase(nullptr);
    frameDataProvider_->loadDeathDatabase(nullptr);
    frameDataProvider_->loadAuraDatabase(nullptr);
    frameDataProvider_->loadDispelDatabase(nullptr);
    frameDataProvider_->loadAvoidanceDatabase(nullptr);
    frameDataProvider_->loadEmoteDatabase(nullptr);
    uiWindowManager_->resetForNewReplay();

    // With every database gone this hands the panels that took them an
    // empty creature list and null pointers
    buildHostileCreatureSpells();

    // The events these point into belong to the caller and are about to go
    extractedData_ = nullptr;
    benchmark::BenchmarkSession::instance().setLiveExtractedData(nullptr);

    // The fight's names and positions are not wanted on the landing page or
    // by the next fight
    spellNameMap_ = {};
    guidToNameMap_ = {};
    positionInterpolator_->reset();
    renderingCoordinator_->clearNameplates();
    renderingCoordinator_->clearMinimapWorldMap();

    uiWindowManager_->clearSpellAssignmentCache();

    if (autoAnnotationTriggerManager_) {
        autoAnnotationTriggerManager_->saveToFile();
        autoAnnotationTriggerManager_->clearAutoAnnotations(annotationManager_.get());  // Delete annotations before clearing cache
        autoAnnotationTriggerManager_->clearCache();  // Now safe to clear tracking map
        autoAnnotationTriggerManager_->clearTriggers();
    }

    if (annotationManager_) {
        annotationManager_->saveForEncounter();
        annotationManager_->clearCurrentEncounter();
    }

    // Clear cached textured model descriptor sets to prevent stale texture references
    if (renderingCoordinator_) {
        renderingCoordinator_->clearTexturedModelDescriptorCache();
    }

    mapChangeController_->clear();
}

SpellIconLoader* MapVisualizer::getSpellIconLoader() {
    return renderingCoordinator_ ? renderingCoordinator_->getSpellIconLoader() : nullptr;
}

void MapVisualizer::showSnapshotNotes(const std::vector<Annotation>& notes) {
    if (annotationManager_) annotationManager_->showSnapshotNotes(notes);
}

AutoAnnotationTriggerManager* MapVisualizer::getAutoAnnotationTriggerManager() {
    return autoAnnotationTriggerManager_.get();
}

void MapVisualizer::processTextureCleanup() {
    if (renderingCoordinator_) {
        renderingCoordinator_->processTextureCleanup();
    }
    if (encounterTextureManager_) {
        encounterTextureManager_->processTextureCleanup();
    }
    if (customModelTextureManager_) {
        customModelTextureManager_->processDeletionQueue();
    }
}

std::string MapVisualizer::getSelectedActorGuid() const {
    auto selected = uiWindowManager_->getSelectedActor();
    return selected.value_or("");
}

void MapVisualizer::render3D(VkDevice device, VkCommandBuffer commandBuffer, VkExtent2D extent) {

    cachedExtent_ = extent;

    if (playAlongSetup_ || !renderingCoordinator_->isInitialized() || !frameDataProvider_->hasEvents()) {
        return;
    }
    // The window shows the film's last picture, and effects can't be asked for two views at once
    if (planView_ && planView_->filmSize() && !drawingFilm_) return;

    {
        FRAME_PROFILE_SCOPE("Frame data");
        frameDataProvider_->updateFrame();
    }
    if (!frameDataProvider_->hasPositions()) {
        return;
    }

    {
        FRAME_PROFILE_SCOPE("Map change");
        frameDataProvider_->checkMapChange();
    }
    updateMinimapBounds();

    // Update worldmap floor texture based on actor position map_id (checked every 0.5 seconds)
    {
        FRAME_PROFILE_SCOPE("Map from positions");
        mapChangeController_->updateMapFromActorPositions();
    }

    if (mouseRaycaster_ && camera3D_) {
        FRAME_PROFILE_SCOPE("Mouse over the floor");
        float viewMatrix[16], projMatrix[16];
        camera3D_->getViewMatrix(viewMatrix);
        camera3D_->getProjectionMatrix(projMatrix, static_cast<float>(extent.width) / static_cast<float>(extent.height));
        mouseRaycaster_->updateMatrices(viewMatrix, projMatrix);
        mouseRaycaster_->setViewport(static_cast<float>(extent.width), static_cast<float>(extent.height));
    }

    // The frame's length, for frame-rate-independent camera smoothing
    float deltaTime = awlui::FrameSeconds();

    // Play Along steers the camera itself, in perspective
    CameraSettings cameraSettings = uiWindowManager_->getCameraSettings();
    if (playAlong_) {
        cameraSettings.enableFollow = false;
        cameraSettings.orthographicMode = false;
    }

    {
        FRAME_PROFILE_SCOPE("Scene record");
        renderingCoordinator_->render3D(device, commandBuffer, extent,
                                         frameDataProvider_.get(),
                                         planView_ ? planView_->units() : uiWindowManager_->getVisibilitySettings(),
                                         planView_ ? planView_->camera() : cameraSettings,
                                         planView_ ? planView_->nameplates() : uiWindowManager_->getNameplateSettings(),
                                         uiWindowManager_->getFacingIndicatorSettings(),
                                         planView_ ? std::string() : getSelectedActorGuid(),
                                         deltaTime);
    }
}

// Everything the scene and the notes over it need for the moment the playback is at
void MapVisualizer::followTime() {
    int32_t currentTime = playbackController_->getCurrentTime();
    // Map notes' menu can hide every automatic note at once. A plan's are
    // what its casts look like.
    const bool automaticShown = planView_ || mapNotesPanel_->automaticShown();
    if (!automaticShown && automaticDrawn_ && autoAnnotationTriggerManager_) {
        autoAnnotationTriggerManager_->clearAutoAnnotations(annotationManager_.get());
    }
    automaticDrawn_ = automaticShown;
    renderingCoordinator_->noteEffects().setNotes(automaticShown ? autoAnnotationTriggerManager_.get() : nullptr);
    if (automaticShown && autoAnnotationTriggerManager_ && autoAnnotationTriggerManager_->hasTriggers()) {
        FRAME_PROFILE_SCOPE("Map notes (automatic)");
        if (!autoAnnotationTriggerManager_->isCacheValid()) {
            autoAnnotationTriggerManager_->buildCache(
                frameDataProvider_->getSpellCastDatabase(),
                frameDataProvider_->getCombatDatabase(),
                uiWindowManager_->getAuraDatabase(),
                frameDataProvider_->getEventDatabase(),
                frameDataProvider_->getDeathDatabase()
            );
        }

        // Cache has pre-computed positions, so scrubbing works correctly
        autoAnnotationTriggerManager_->updateAnnotations(
            currentTime,
            annotationManager_.get()
        );
    }

    // Preload upcoming map textures (10s lookahead, cheap if already cached)
    mapChangeController_->preloadUpcomingMapTextures();

    {
        FRAME_PROFILE_SCOPE("Frame data (UI pass)");
        frameDataProvider_->updateFrame();
    }

    if (annotationManager_ && frameDataProvider_ && frameDataProvider_->hasPositions()) {
        FRAME_PROFILE_SCOPE("Map notes (positions)");
        annotationManager_->updatePositions(frameDataProvider_->getActorPositions(),
                                            playbackController_->getCurrentTime());
    }
}

void MapVisualizer::render() {
    double currentFrameTime = awlui::Now();
    if (lastFrameTime_ < 0.0) {
        // First frame: initialize without updating (no valid delta yet)
        lastFrameTime_ = currentFrameTime;
    } else {
        playbackController_->update(currentFrameTime - lastFrameTime_);
        lastFrameTime_ = currentFrameTime;
    }
#if AWOWLAB_UI_CAPTURE
    if (heldTimeForCapture_) playbackController_->setCurrentTime(*heldTimeForCapture_);
#endif

    // Setting up Play Along: its screen in place of the replay's view
    if (playAlongSetup_) {
        using SetupResult = PlayAlong::PlayAlongSetup::Result;
        const SetupResult result = playAlongSetup_->render(renderingCoordinator_->getSpellIconLoader());
        if (result == SetupResult::Start) {
            const PlayAlong::PlayerInfo player = playAlongSetup_->player();
            const PlayAlong::PlayAlongKeybindSettings keybinds = playAlongSetup_->keybinds();
            playAlongSetup_.reset();
            startPlayAlong(player.guid, player.name, keybinds);
        } else if (result == SetupResult::Replay) {
            playAlongSetup_.reset();
        }
        return;
    }

    if (playAlong_ && playAlong_->wantsToStop()) {
        stopPlayAlong();
    }
    if (playAlong_) {
        playAlong_->update(*playbackController_, *camera3D_, awlui::FrameSeconds());
    }

    if (auto* registry = renderingCoordinator_->getCustomShapeRegistry()) {
        registry->processLoadQueue();
    }

    followTime();

    if (annotationManager_) NoteIconOverlay::renderMarkers(*annotationManager_, *camera3D_, playbackController_->getCurrentTime(), awlui::SceneDrawList(), awlui::DisplaySize());

    if (planView_) {
        FRAME_PROFILE_SCOPE("Plan");
        const auto goes = planView_->render({*playbackController_, *camera3D_, renderingCoordinator_->getSpellIconLoader()});
        shouldReturnToLandingPage_ = shouldReturnToLandingPage_ || goes == planner::PlanView::Goes::Home;
        shouldReturnToEncounterSelector_ = shouldReturnToEncounterSelector_ || goes == planner::PlanView::Goes::Planner;
        return;
    }

    if (sceneOverlay_) sceneOverlay_(*camera3D_, playbackController_->getCurrentTime() / 1000.0);

    // While practising, the bar (its trail only) and the band are the only
    // things over the scene: the windows and the minimap come back as they
    // were on leaving. Scene only (H) hides the bar too.
    if (!uiWindowManager_->sceneOnly()) {
        FRAME_PROFILE_SCOPE("Scene bar");
        uiWindowManager_->setPlayAlongState(playAlong_ != nullptr, getSelectedActorGuid());
        MenuAction menuAction = uiWindowManager_->renderMenuBar();
        if (menuAction == MenuAction::ChangeEncounter) {
            shouldReturnToEncounterSelector_ = true;
        } else if (menuAction == MenuAction::ReturnToLandingPage) {
            shouldReturnToLandingPage_ = true;
        } else if (menuAction == MenuAction::PlayAlong) {
            // On the selected player's keys, when the selection is a player
            openPlayAlongSetup(benchmark::BenchmarkSession::instance().selfPlayerName(),
                               CurrentEncounter::instance().getName(), getSelectedActorGuid());
        } else if (menuAction == MenuAction::StopPlayAlong) {
            stopPlayAlong();
        }
    }


    {
        auto exportRequest = uiWindowManager_->getExportRequest();
        if (exportRequest.active && exportCallback_) {
            uiWindowManager_->clearExportRequest();

            std::vector<Annotation> annotations;
            std::vector<AutoAnnotationTrigger> triggers;
            std::vector<CachedAnnotationEvent> cachedEvents;

            if (annotationManager_) {
                annotations = annotationManager_->getAnnotations();
            }
            if (autoAnnotationTriggerManager_) {
                triggers = autoAnnotationTriggerManager_->getTriggers();
                cachedEvents = autoAnnotationTriggerManager_->getCachedEvents();
            }

            uiWindowManager_->snapshotFinished(exportCallback_(extractedData_, annotations, triggers, cachedEvents,
                                                               exportRequest.startTimeMs, exportRequest.endTimeMs));
        } else if (exportRequest.active) {
            uiWindowManager_->clearExportRequest();
        }
    }

    if (uiWindowManager_->getCameraSettings().resetRequested) {
        uiWindowManager_->getCameraSettings().resetRequested = false;
        centerCameraOnEncounter();
    }

    if (!playAlong_ && !uiWindowManager_->sceneOnly()) {
        FRAME_PROFILE_SCOPE("Panels");
        uiWindowManager_->renderPanels(frameDataProvider_.get(),
                                        renderingCoordinator_->getSpellIconLoader(),
                                        spellGCDDatabase_.get(),
                                        playbackController_->getCurrentTime());
    }

    if (playAlong_) {
        playAlong_->render(*playbackController_, renderingCoordinator_->getSpellIconLoader());
    }

#ifndef NDEBUG
    if (uiWindowManager_->getDebugSettings().dumpDatabasesRequested) {
        uiWindowManager_->getDebugSettings().dumpDatabasesRequested = false;
        DebugDatabaseDumper::dumpAll(
            ".",
            "ui_",  // Manual UI dump (source unknown at this point)
            frameDataProvider_->getEventDatabase(),
            frameDataProvider_->getSpellCastDatabase(),
            frameDataProvider_->getResourceDatabase(),
            frameDataProvider_->getCombatDatabase(),
            frameDataProvider_->getDeathDatabase(),
            uiWindowManager_->getAuraDatabase(),
            nullptr,  // ActorMap not available here
            nullptr,  // combatantInfo
            nullptr,  // mapChanges
            nullptr,  // summons
            nullptr,  // resurrects
            autoAnnotationTriggerManager_.get(),  // annotation triggers (owned by MapVisualizer)
            &spellNameMap_,   // spell names (owned by MapVisualizer)
            &guidToNameMap_,  // GUID to name map (owned by MapVisualizer)
            nullptr,  // auraEventsRaw - not available
            nullptr   // extractedData - not available
        );
    }
#endif

    if (!playAlong_ && uiWindowManager_->getUISettings().minimapWindow.visible) {
        FRAME_PROFILE_SCOPE("Minimap");
        renderMinimapWindow();
    }

    {
        FRAME_PROFILE_SCOPE("Camera input");
        handleCameraInput();
    }

    // Play Along shows its own prompts over the scene
    if (!playAlong_ && annotationManager_ && renderingCoordinator_->getSpellIconLoader()) {
        FRAME_PROFILE_SCOPE("Note icons");
        SpellIconLoader* icons = renderingCoordinator_->getSpellIconLoader();
        std::function<void(uint32_t)> tip;
        if (planView_) tip = [&](uint32_t spell) { planView_->spellTip({*playbackController_, *camera3D_, icons}, spell); };
        NoteIconOverlay::render(*annotationManager_, *camera3D_, *icons, playbackController_->getCurrentTime(), tip);
    }

    {
        FRAME_PROFILE_SCOPE("Nameplates");
        renderingCoordinator_->renderNameplateOverlay(uiWindowManager_->getNameplateSettings(),
                                                       frameDataProvider_.get());
    }

    {
        FRAME_PROFILE_SCOPE("Facing cones");
        renderingCoordinator_->renderFacingIndicator(uiWindowManager_->getFacingIndicatorSettings(),
                                                      frameDataProvider_.get(),
                                                      getSelectedActorGuid(),
                                                      cachedExtent_);
    }

#ifndef NDEBUG
    // Floor coordinates under the mouse cursor (debug builds only)
    bool showFloorCoords = mouseRaycaster_ && !awlui::MouseOverAnyWindow();
#if AWOWLAB_UI_CAPTURE
    showFloorCoords = showFloorCoords && !awow::debugOverlaysHidden();
#endif
    if (showFloorCoords) {
        const ImVec2 mouse = awlui::MousePos();
        auto hit = mouseRaycaster_->raycastToFloor(mouse.x, mouse.y, -1.0f);
        if (hit.has_value()) perf::renderFloorReadout(hit->worldX, hit->worldY);
    }
#endif
}

void MapVisualizer::renderMinimapWindow() {
    auto& windowState = uiWindowManager_->getUISettings().minimapWindow;
    if (!windowState.visible) return;

    auto& layout = replay::ReplayLayout::instance();
    const awlui::ToolWindowFrame frame = layout.beginPanel("minimap", L("menu.minimap_2d"), &windowState.visible);
    if (frame.shown) {
        const ImVec2 canvasPos = frame.min;
        const ImVec2 canvasSize(std::max(frame.max.x - frame.min.x, 50.0f), std::max(frame.max.y - frame.min.y, 50.0f));
        awlui::MoveTo(canvasPos);
        awlui::FillRect(canvasPos, ImVec2(canvasPos.x + canvasSize.x, canvasPos.y + canvasSize.y),
                        awlui::ToColour(IM_COL32(20, 20, 20, 255)));

        renderingCoordinator_->renderMinimap(awlui::DrawList(), canvasPos, canvasSize,
                                              frameDataProvider_.get(),
                                              uiWindowManager_->getVisibilitySettings(),
                                              uiWindowManager_->getNameplateSettings(),
                                              getSelectedActorGuid());

        awlui::HitArea("##minimap_canvas", canvasSize);
        renderingCoordinator_->handleMinimapInput(canvasSize);
    }
    layout.endPanel();
}

void MapVisualizer::handleCameraInput() {
    renderAnnotationPanels();

    // Play Along has the keys and the mouse: its keybinds are often 1 to 5,
    // and WASD walks the clone
    if (playAlong_) return;

    if (!awlui::MouseOnUi()) handleMouseInput();

    // The keys work wherever the mouse is: it is on the playback bar after a
    // click on Play. Typing into a field, an open menu and a key being bound
    // have them first. Not WantCaptureKeyboard: that stays set whenever any
    // panel has focus, so one click on a panel would turn the hotkeys off.
    if (!awlui::KeysFree()) return;

    handleKeyboardShortcuts();
}

void MapVisualizer::renderAnnotationPanels() {
    subjectOwners_.nowMs = getCurrentTime();
    subjectOwners_.pullStartMs = playbackController_->getMinTime();
#if AWOWLAB_UI_CAPTURE
    openPendingNoteMenuForCapture();
#endif
    replay::drawSubjectMenu(subjectOwners_);
    drawHeldSubject();

}

// Left drag pans, right drag rotates, middle drag pans, wheel zooms.
// A left click selects the nearest actor; a right click opens the annotation menu.
void MapVisualizer::handleMouseInput() {
    using awlui::MouseButton;
    const ImVec2 mouse = awlui::MousePos();
    const ImVec2 moved = awlui::MouseMoved();
    const auto& cameraSettings = uiWindowManager_->getCameraSettings();

    if (awlui::MouseClicked(MouseButton::Left)) {
        leftClickStartPos_ = mouse;
        leftClickStarted_ = true;
    }

    if (awlui::MouseDown(MouseButton::Left)) {
        camera3D_->moveRelative(-moved.x * cameraSettings.panSensitivity,
                                -moved.y * cameraSettings.panSensitivity);
    }

    if (awlui::MouseReleased(MouseButton::Left) && leftClickStarted_) {
        if (distanceBetween(mouse, leftClickStartPos_) < CLICK_VS_DRAG_THRESHOLD) {
            selectActorAt(mouse);
        }
        leftClickStarted_ = false;
    }

    if (const float wheel = awlui::MouseWheel(); wheel != 0.0f) {
        camera3D_->zoom(-wheel * kWheelZoomStep);
    }

    if (awlui::MouseClicked(MouseButton::Right)) {
        rightClickStartPos_ = mouse;
        rightClickStarted_ = true;
    }

    if (awlui::MouseDown(MouseButton::Right) && rightClickStarted_) {
        camera3D_->rotate(-moved.x * kMouseRotateSensitivity, -moved.y * kMouseRotateSensitivity);
    }

    if (awlui::MouseReleased(MouseButton::Right) && rightClickStarted_) {
        if (distanceBetween(mouse, rightClickStartPos_) < CLICK_VS_DRAG_THRESHOLD) {
            openAnnotationMenuAt(mouse);
        }
        rightClickStarted_ = false;
    }

    if (awlui::MouseDown(MouseButton::Middle)) {
        camera3D_->moveRelative(-moved.x * kMiddleDragPanSensitivity, -moved.y * kMiddleDragPanSensitivity);
    }
}

void MapVisualizer::selectActorAt(const ImVec2& screenPos) {
    auto nearestActor = findNearestActorAtScreenPos(screenPos, true);
    if (!nearestActor.has_value()) {
        return;
    }

    uiWindowManager_->getActorSelector()->setSelectedActor(*nearestActor);

    // Also the target for the "Taken By" view on every meter panel
    for (UIMeterPanel* meterPanel : {uiWindowManager_->getMeterPanel1(),
                                     uiWindowManager_->getMeterPanel2(),
                                     uiWindowManager_->getMeterPanel3()}) {
        if (meterPanel) {
            meterPanel->setSelectedTarget(*nearestActor);
        }
    }
}

void MapVisualizer::openAnnotationMenuAt(const ImVec2& screenPos) {
    replay::Subject subject;
    subject.atMs = getCurrentTime();
    subject.hasTime = true;
    subject.fromScene = true;

    // A unit near the mouse first, then a note under it, then the ground
    if (const auto guid = findNearestActorAtScreenPos(screenPos, true, kMenuPickRadius)) {
        subject.kind = replay::Subject::Kind::Unit;
        subject.guid = *guid;
        if (const auto spot = subjectOwners_.spotOf(*guid)) {
            subject.worldX = spot->x;
            subject.worldY = spot->y;
            subject.hasSpot = true;
        }
        replay::openSubjectMenu(subject, screenPos);
        return;
    }
    if (!mouseRaycaster_) return;
    const auto hit = mouseRaycaster_->raycastToFloor(screenPos.x, screenPos.y, 0.0f);
    if (!hit.has_value()) return;
    subject.worldX = hit->worldX;
    subject.worldY = hit->worldY;
    subject.hasSpot = true;
    if (annotationManager_) {
        if (const Annotation* note = annotationManager_->getAnnotationAtPosition(hit->worldX, hit->worldY, 1.0f)) {
            for (const Annotation* shown : annotationManager_->getVisibleAnnotations(subject.atMs)) {
                if (shown->id != note->id) continue;
                subject.kind = replay::Subject::Kind::Note;
                subject.noteId = note->id;
                replay::openSubjectMenu(subject, screenPos);
                return;
            }
        }
    }
    subject.kind = replay::Subject::Kind::MapSpot;
    replay::openSubjectMenu(subject, screenPos);
}

std::optional<ImVec2> MapVisualizer::worldToScreenPoint(float worldX, float worldY) const {
    if (!camera3D_) return std::nullopt;
    const ImVec2 display = awlui::DisplaySize();
    const auto projection = camera3D_->worldToScreen(worldX, worldY, 0.0f, display.x, display.y);
    if (!projection.visible) return std::nullopt;
    return ImVec2(projection.x, projection.y);
}

void MapVisualizer::drawHeldSubject() {
    const replay::Subject* held = replay::heldSubject();
    if (!held || !held->fromScene) return;
    switch (held->kind) {
        case replay::Subject::Kind::Unit:
            if (const auto spot = subjectOwners_.spotOf(held->guid)) {
                if (const auto at = worldToScreenPoint(spot->x, spot->y)) awlui::HeldRing(*at, 17.0f);
            }
            break;
        case replay::Subject::Kind::MapSpot:
            if (const auto at = worldToScreenPoint(held->worldX, held->worldY)) awlui::SpotMark(*at);
            break;
        case replay::Subject::Kind::Note:
        case replay::Subject::Kind::NoteDelete: {
            const Annotation* note = annotationManager_ ? annotationManager_->getAnnotation(held->noteId) : nullptr;
            if (note) {
                if (const auto at = worldToScreenPoint(note->currentX, note->currentY)) awlui::SpotMark(*at);
            }
            break;
        }
        case replay::Subject::Kind::None:
            break;
    }
}

void MapVisualizer::handleKeyboardShortcuts() {
    // Space: Toggle play/pause. While a control shows the keyboard focus
    // ring, Space presses that control instead.
    if (awlui::SceneKeyPressed(ImGuiKey_Space) && !awlui::FocusRingShown()) {
        playbackController_->togglePlayPause();
    }

    // Q/E: Skip back/forward
    if (awlui::SceneKeyPressed(ImGuiKey_Q)) {
        int32_t current = playbackController_->getCurrentTime();
        int32_t minTime = playbackController_->getMinTime();
        playbackController_->setCurrentTime(std::max(current - kKeyboardSkipMs, minTime));
    }
    if (awlui::SceneKeyPressed(ImGuiKey_E)) {
        int32_t current = playbackController_->getCurrentTime();
        int32_t maxTime = playbackController_->getMaxTime();
        playbackController_->setCurrentTime(std::min(current + kKeyboardSkipMs, maxTime));
    }

    // 1-5: Playback speed steps; Ctrl+1-5 open the five most-used panels
    const ImGuiKey numbers[] = {ImGuiKey_1, ImGuiKey_2, ImGuiKey_3, ImGuiKey_4, ImGuiKey_5};
    const float speeds[] = {0.25f, 0.5f, 1.0f, 2.0f, 4.0f};
    for (int i = 0; i < 5; ++i) {
        if (!awlui::SceneKeyPressed(numbers[i])) continue;
        if (awlui::CtrlHeld()) uiWindowManager_->toggleQuickPanel(i);
        else playbackController_->setSpeed(speeds[i]);
    }

    // H: the scene only, without the bar, the panels or the band
    if (awlui::SceneKeyPressed(ImGuiKey_H)) uiWindowManager_->toggleSceneOnly();

    // T: look straight down at the map
    if (awlui::SceneKeyPressed(ImGuiKey_T)) {
        auto& camSettings = uiWindowManager_->getCameraSettings();
        camSettings.orthographicMode = !camSettings.orthographicMode;
    }

    // WASD: Camera movement (continuous while held). The speed is per
    // second so it doesn't change with frame rate. The delta is capped so a
    // stalled frame doesn't fling the camera.
    constexpr float keyboardPanUnitsPerSecond = 40.0f;
    const float keyboardPanSpeed = keyboardPanUnitsPerSecond * std::min(awlui::FrameSeconds(), 0.1f);
    if (awlui::SceneKeyHeld(ImGuiKey_W)) camera3D_->moveRelative(0.0f, -keyboardPanSpeed);
    if (awlui::SceneKeyHeld(ImGuiKey_S)) camera3D_->moveRelative(0.0f, keyboardPanSpeed);
    if (awlui::SceneKeyHeld(ImGuiKey_A)) camera3D_->moveRelative(-keyboardPanSpeed, 0.0f);
    if (awlui::SceneKeyHeld(ImGuiKey_D)) camera3D_->moveRelative(keyboardPanSpeed, 0.0f);

    // M: Map notes, opened or closed
    if (awlui::SceneKeyPressed(ImGuiKey_M, false)) {
        if (mapNotesPanel_->isVisible()) mapNotesPanel_->setVisible(false);
        else mapNotesPanel_->open();
    }

    // R: Toggle camera auto-follow
    if (awlui::SceneKeyPressed(ImGuiKey_R)) {
        auto& camSettings = uiWindowManager_->getCameraSettings();
        camSettings.enableFollow = !camSettings.enableFollow;
    }

    // F1 or Shift+?: Toggle help panel
    if (awlui::SceneKeyPressed(ImGuiKey_F1) ||
        (awlui::ShiftHeld() && awlui::SceneKeyPressed(ImGuiKey_Slash))) {
        if (uiWindowManager_->getHelpPanel()) {
            uiWindowManager_->getHelpPanel()->toggle();
        }
    }

    // F5: Refresh log and return to encounter selector
    if (awlui::SceneKeyPressed(ImGuiKey_F5)) {
        shouldRefreshEncounters_ = true;
    }

    // Del: delete the selected note, asked about at the note
    if (awlui::SceneKeyPressed(ImGuiKey_Delete, false) && annotationManager_ && annotationManager_->hasSelection()) {
        if (const Annotation* note = annotationManager_->getSelectedAnnotation()) {
            replay::Subject subject;
            subject.kind = replay::Subject::Kind::NoteDelete;
            subject.noteId = note->id;
            subject.atMs = getCurrentTime();
            subject.hasTime = true;
            subject.fromScene = true;
            replay::openSubjectMenu(subject,
                                    worldToScreenPoint(note->currentX, note->currentY).value_or(awlui::MousePos()));
        }
    }

    // Shift+F10 or the Menu key: the selected unit's menu, at the unit
    if (awlui::MenuKeyPressed()) {
        const std::string guid = getSelectedActorGuid();
        if (!guid.empty()) {
            replay::Subject subject;
            subject.kind = replay::Subject::Kind::Unit;
            subject.guid = guid;
            subject.atMs = getCurrentTime();
            subject.hasTime = true;
            subject.fromScene = true;
            ImVec2 at = awlui::MousePos();
            if (const auto spot = subjectOwners_.spotOf(guid)) {
                subject.worldX = spot->x;
                subject.worldY = spot->y;
                subject.hasSpot = true;
                at = worldToScreenPoint(spot->x, spot->y).value_or(at);
            }
            replay::openSubjectMenu(subject, at);
        }
    }
}

std::optional<std::string> MapVisualizer::findNearestActorAtScreenPos(const ImVec2& screenPos,
                                                                      bool renderedActorsOnly,
                                                                      float maxDistance) const {
    if (!frameDataProvider_ || !frameDataProvider_->hasPositions() || !camera3D_) {
        return std::nullopt;
    }

    const ImVec2 display = awlui::DisplaySize();
    const auto& actorPositions = frameDataProvider_->getActorPositions();

    float closestDistSq = std::min(kScreenProximityThresholdSq, maxDistance * maxDistance);
    std::string nearestActorGuid;

    for (const auto& [guid, pos] : actorPositions) {
        if (!pos.hasPosition) continue;

        // Same visibility logic as SceneRenderer3D
        if (renderedActorsOnly) {
            ActorType actorType = ActorType::Unknown;
            if (const ActorType* typePtr = colorGenerator_->getActorType(guid)) {
                actorType = *typePtr;
            }

            UnitReaction reaction = UnitReaction::Neutral;
            if (const UnitFlags* flagsPtr = colorGenerator_->getActorFlags(guid)) {
                reaction = flagsPtr->reaction;
            }

            if (!uiWindowManager_->getVisibilitySettings().shouldRender(actorType, reaction)) {
                continue;
            }
        }

        auto projection = camera3D_->worldToScreen(pos.x, pos.y, 0.0f,
                                                    display.x, display.y);
        if (!projection.visible) continue;

        float dx = projection.x - screenPos.x;
        float dy = projection.y - screenPos.y;
        float distSq = dx * dx + dy * dy;

        if (distSq < closestDistSq) {
            closestDistSq = distSq;
            nearestActorGuid = std::string(guid);
        }
    }

    if (!nearestActorGuid.empty()) {
        return nearestActorGuid;
    }
    return std::nullopt;
}

#if AWOWLAB_UI_CAPTURE
void MapVisualizer::resetForCapture() {
    playAlongSetup_.reset();
    stopPlayAlong();
    replay::closeSubjectMenu();
    mapNotesPanel_->resetForCapture();
    // The screens add and change rules: never written, and put back each time
    if (autoAnnotationTriggerManager_) {
        autoAnnotationTriggerManager_->setSavingEnabled(false);
        if (!captureRules_) {
            captureRules_ = AutoAnnotationTriggerManager::serializeTriggersToJson(
                autoAnnotationTriggerManager_->getTriggers(), nullptr, "capture",
                &autoAnnotationTriggerManager_->dismissed());
        } else {
            autoAnnotationTriggerManager_->clearAutoAnnotations(annotationManager_.get());
            autoAnnotationTriggerManager_->loadFromJson(*captureRules_);
        }
    }
    if (annotationManager_) annotationManager_->setSavingEnabled(false);
    if (captureAnnotationId_ != 0 && annotationManager_) {
        annotationManager_->deleteAnnotation(captureAnnotationId_);
        captureAnnotationId_ = 0;
    }
    uiWindowManager_->resetForCapture();

    // Following a selected player moves the camera; put it back
    if (!cameraForCapture_) {
        cameraForCapture_ = std::make_shared<Camera3D>(*camera3D_);
    } else {
        *camera3D_ = *cameraForCapture_;
    }
}

void MapVisualizer::loadShippedRulesForCapture(const std::string& encounterName) {
    if (!autoAnnotationTriggerManager_) return;
    const std::string path = awow::AssetResolver::resolveShipped("triggers", encounterName + ".json");
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) return;
    const std::string json((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    autoAnnotationTriggerManager_->clearAutoAnnotations(annotationManager_.get());
    autoAnnotationTriggerManager_->loadFromJson(json);
}

std::optional<ImVec2> MapVisualizer::playerScreenPosition() const {
    if (!frameDataProvider_ || !frameDataProvider_->hasPositions() || !camera3D_) {
        return std::nullopt;
    }

    const ImVec2 display = awlui::DisplaySize();
    std::optional<std::string> firstGuid;
    std::optional<ImVec2> position;
    for (const auto& [guid, pos] : frameDataProvider_->getActorPositions()) {
        if (!pos.hasPosition || !guid.starts_with("Player-")) continue;
        if (firstGuid && *firstGuid <= guid) continue;

        auto projection = camera3D_->worldToScreen(pos.x, pos.y, 0.0f,
                                                    display.x, display.y);
        if (!projection.visible) continue;

        firstGuid = std::string(guid);
        position = ImVec2(projection.x, projection.y);
    }
    return position;
}

void MapVisualizer::addAnnotationForCapture() {
    if (!annotationManager_ || !frameDataProvider_ || !frameDataProvider_->hasPositions()) {
        return;
    }

    std::optional<std::string_view> firstGuid;
    float worldX = 0.0f;
    float worldY = 0.0f;
    for (const auto& [guid, pos] : frameDataProvider_->getActorPositions()) {
        if (!pos.hasPosition || !guid.starts_with("Player-")) continue;
        if (firstGuid && *firstGuid <= guid) continue;
        firstGuid = guid;
        worldX = pos.x;
        worldY = pos.y;
    }

    captureAnnotationId_ = annotationManager_->createAnnotation(
        AnnotationShape::Circle, worldX, worldY, getCurrentTime());
    annotationManager_->setSelectedAnnotation(captureAnnotationId_);
}

void MapVisualizer::openNoteMenuForCapture(ImVec2 screenPos) {
    captureNoteMenuAt_ = screenPos;
}

void MapVisualizer::openPendingNoteMenuForCapture() {
    if (!captureNoteMenuAt_) return;
    const ImVec2 screenPos = *captureNoteMenuAt_;
    captureNoteMenuAt_.reset();
    if (captureAnnotationId_ == 0) return;
    replay::Subject subject;
    subject.kind = replay::Subject::Kind::Note;
    subject.noteId = captureAnnotationId_;
    subject.atMs = getCurrentTime();
    subject.hasTime = true;
    subject.fromScene = true;
    replay::openSubjectMenu(subject, screenPos);
}

void MapVisualizer::lookAtPlayersForCapture() {
    if (playerScreenPosition() || !frameDataProvider_ || !frameDataProvider_->hasPositions() || !camera3D_) return;
    std::optional<std::string_view> firstGuid;
    for (const auto& [guid, pos] : frameDataProvider_->getActorPositions()) {
        if (!pos.hasPosition || !guid.starts_with("Player-")) continue;
        if (firstGuid && *firstGuid <= guid) continue;
        firstGuid = guid;
        camera3D_->setTarget(pos.x, pos.y, 0.0f);
    }
}

void MapVisualizer::standOverForCapture(float x, float y, float distance) {
    uiWindowManager_->getCameraSettings().enableFollow = false;
    camera3D_->setTarget(x, y, 0.0f);
    camera3D_->zoom(distance - camera3D_->getDistance());
}

void MapVisualizer::moveCameraForCapture(float distance, float turn, float tilt) {
    camera3D_->zoom(distance - camera3D_->getDistance());
    camera3D_->orbit(turn, tilt);
}

std::optional<std::pair<float, float>> MapVisualizer::followPlayAlongForCapture() {
    if (!playAlong_) return std::nullopt;
    return playAlong_->followForCapture();
}

std::optional<std::array<float, 5>> MapVisualizer::playAlongSpotForCapture() {
    if (!playAlong_) return std::nullopt;
    return playAlong_->spotForCapture();
}

std::vector<std::pair<int32_t, int>> MapVisualizer::playAlongCastsForCapture() const {
    if (!playAlong_) return {};
    return playAlong_->castsForCapture();
}

void MapVisualizer::filmCameraForCapture(float x, float y, float distance, float turn, float tilt) {
    if (camera3D_->isChaseMode()) {
        // Behind Play Along's clone: all the way in, then out by half of what zoom is given
        camera3D_->zoom(-1000.0f);
        camera3D_->zoom((distance - 6.0f) * 2.0f);
    } else {
        standOverForCapture(x, y, distance);
    }
    camera3D_->orbit(turn - camera3D_->getYaw(), tilt - camera3D_->getPitch());
}

void MapVisualizer::addNoteAtForCapture(ImVec2 screenPos, bool marker) {
    if (!annotationManager_ || !mouseRaycaster_) return;
    const auto hit = mouseRaycaster_->raycastToFloor(screenPos.x, screenPos.y, 0.0f);
    if (!hit.has_value()) return;
    captureAnnotationId_ = marker ? annotationManager_->createWorldMarker(WorldMarkerType::Star, hit->worldX,
                                                                         hit->worldY, getCurrentTime() - 4000)
                                  : annotationManager_->createAnnotation(AnnotationShape::Circle, hit->worldX,
                                                                         hit->worldY, getCurrentTime() - 4000);
    if (Annotation* note = annotationManager_->getAnnotationMutable(captureAnnotationId_); note && !marker) {
        note->durationType = AnnotationDuration::Timed;
        note->durationMs = 10000;
    }
    annotationManager_->setSelectedAnnotation(captureAnnotationId_);
}
#endif
