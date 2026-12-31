#include "Core/UIWindowManager.h"
#include "Core/ReplayLayout.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Widgets.h"
#include "AwlUI/Icons.h"
#include "AwlUI/Fields.h"
#include "Core/FrameDataProvider.h"
#include "Core/FrameProfiler.h"
#include "Core/LocalizationManager.h"
#include "Core/ErrorLogger.h"
#include "UI/LandingPage/RecentFights.h"
#include "UI/Panels/Navigation/PlaybackBand.h"
#include "UI/Panels/Navigation/UIHelpPanel.h"
#include "UI/UIActorSelector.h"
#include "UI/Panels/Cooldowns/UIPlayerPanel.h"
#include "UI/Panels/Frames/UIRaidFramePanel.h"
#include "UI/Panels/Frames/UIEnemyGridPanel.h"
#include "UI/UnitLookSheet.h"
#include "Geometry/CustomShapeRegistry.h"
#include "UI/Panels/Combat/UIActorBreakdownPanel.h"
#include "UI/Panels/Combat/StoredBreakdownRoles.h"
#include "UI/Panels/Combat/UIDeathRecapPanel.h"
#include "UI/Panels/Combat/UIAvoidanceBreakdownPanel.h"
#include "UI/Panels/Combat/UIMeterPanel.h"
#include "UI/Panels/Debug/UIDeathsPanel.h"
#include "UI/Panels/Debug/UIAuraDebugPanel.h"
#include "UI/UISpellsSheet.h"
#include "UI/SpellPlaces.h"
#include "UI/SpellPlacesModel.h"
#include "UI/PullRoster.h"
#include "UI/Panels/Cooldowns/UIRaidCooldownPanel.h"
#include "UI/Panels/Frames/UIPlayerBuffPanel.h"
#include "UI/Panels/Frames/UIPlayerDebuffPanel.h"
#include "UI/ActorAppearanceSettings.h"
#include "UI/Panels/MapNotes/MapNotesPanel.h"
#include "Encounter/BossAbilityRoles.h"
#include "AnnotationManager/include/AutoAnnotationTypes.h"
#include "Parser/WowClass.h"
#include "../../Database/AuraDatabase.h"
#include "../../Database/DeathDatabase.h"
#include "UI/SpellIconLoader.h"
#include "Playback/PlaybackController.h"
#include "Color/ActorColorGenerator.h"
#include "AwlUI/Format.h"
#include "Camera/Camera3D.h"
#include "../../Database/SpellCastDatabase.h"
#include "../../Database/EmoteDatabase.h"
#include "UI/SpellGCDDatabase.h"
#include "UI/BossTimerSettings.h"
#include "UI/Panels/Navigation/BossTimerStrip.h"
#include "UI/Panels/Settings/UIMobWeightPanel.h"
#include "UI/Panels/Settings/UIPhaseEditorPanel.h"
#include "Core/Benchmark/BenchmarkStore.h"
#include "Core/Benchmark/BenchmarkSession.h"
#include "Core/Benchmark/SpellClassification.h"
#include "Core/Benchmark/ProfileExtractor.h"
#include "Database/ClassSpellTable.h"
#include "UI/Panels/Settings/UISettingsHub.h"
#include "Core/Settings/SettingsBackup.h"
#include "UI/SpellContextMenu.h"
#include "Core/UnifiedSettings.h"
#include "Core/MobWeightSettings.h"
#include "Core/PhaseSettings.h"
#include "Core/PhaseResolver.h"
#include "Core/CurrentEncounter.h"
#include "../../Database/CombatDatabase.h"
#include "Core/Settings/SettingsExportManager.h"
#include "Core/Settings/ExportableSettingsAdapters.h"
#include "AwlUI/Components.h"
#include "AwlUI/Theme.h"
#include "Core/BrowserHelper.h"
#include "Parser/SpecializationColors.h"
#include <imgui.h>
#include <imgui_internal.h>
#include <algorithm>
#include <cstdio>
#include <filesystem>

namespace {

// A spell's entry in the class spell table when it is one a player of the
// spec presses: their own class's, and not one that fires on its own
const awow::ClassSpellTable::Entry* pressedClassSpell(const awow::ClassSpellTable* table, uint16_t specId,
                                                      uint32_t spellId) {
    if (!table || specId == 0) return nullptr;
    const uint8_t classId = table->classOfSpec(specId);
    const auto* entry = classId != 0 ? table->find(spellId, specId) : nullptr;
    if (!entry || entry->classId != classId || entry->source == awow::ClassSpellTable::Source::FamilyOnly) {
        return nullptr;
    }
    return entry;
}

// Whether a spell is one of the spec's defensives: the role the user gave it,
// else the game's own grouping. A suggested role doesn't settle it: Anti-Magic
// Zone is suggested as a major cooldown and still saves its caster.
bool isSpecDefensive(const awow::ClassSpellTable* table, uint16_t specId, uint32_t spellId) {
    const auto* spec = benchmark::ClassificationStore::instance().find(specId);
    const auto* spell = spec ? spec->findSpell(spellId) : nullptr;
    if (spell && (spell->confirmed || spell->role == benchmark::CastRole::Defensive)) {
        return spell->role == benchmark::CastRole::Defensive;
    }
    constexpr uint8_t kAnyDefensive = awow::ClassSpellTable::kDefensive | awow::ClassSpellTable::kPersonalDefensive |
                                      awow::ClassSpellTable::kImmunity;
    const auto* entry = pressedClassSpell(table, specId, spellId);
    return entry && (entry->flags & kAnyDefensive) != 0;
}

// The spec's defensives every player of it has, talents aside: on one of the
// spec's bars and taught by the class or the spec itself
std::vector<uint32_t> baselineDefensives(const awow::ClassSpellTable* table, uint16_t specId) {
    std::vector<uint32_t> spells;
    if (!table || specId == 0) return spells;
    constexpr uint8_t kOnBar = awow::ClassSpellTable::kEssential | awow::ClassSpellTable::kUtility;
    for (uint32_t spellId : table->spellsOfSpec(specId)) {
        const auto* entry = pressedClassSpell(table, specId, spellId);
        if (!entry || (entry->flags & kOnBar) == 0) continue;
        if (entry->source != awow::ClassSpellTable::Source::SkillLine &&
            entry->source != awow::ClassSpellTable::Source::Spec) {
            continue;
        }
        if (isSpecDefensive(table, specId, spellId)) spells.push_back(spellId);
    }
    return spells;
}

// The breakdown a meter row drills into, for each meter view
CombatMetricType breakdownMetricFor(MeterViewType viewType) {
    switch (viewType) {
        case MeterViewType::HealingDone:
        case MeterViewType::Overhealing:
            return CombatMetricType::HealingDone;
        case MeterViewType::HealingTaken:
            // "who healed X" - synthesizes a per-spell breakdown
            // from every source that healed this actor.
            return CombatMetricType::HealingReceived;
        case MeterViewType::DamageTaken:
        case MeterViewType::DamageTakenByAbility:
            return CombatMetricType::DamageTaken;
        case MeterViewType::DamageTakenBy:
            // Rows here are players ranked by the damage they did
            // to the selected enemy, so their drill-down is damage
            // dealt - their abilities against that target - not the
            // damage they took.
            return CombatMetricType::DamageDealt;
        case MeterViewType::FriendlyFire:
            // Restrict the actor's damage breakdown to hits on
            // player targets so the drill-down only lists
            // FF-relevant spells.
            return CombatMetricType::FriendlyFire;
        case MeterViewType::EnemyHealing:
            return CombatMetricType::HealingDone;
        default:
            return CombatMetricType::DamageDealt;
    }
}

// Views whose rows have a spell breakdown behind them
bool viewHasBreakdown(MeterViewType view) {
    switch (view) {
        case MeterViewType::DamageDealt:
        case MeterViewType::HealingDone:
        case MeterViewType::DamageTaken:
        case MeterViewType::DamageTakenBy:
        case MeterViewType::Overhealing:
        case MeterViewType::HealingTaken:
        case MeterViewType::FriendlyFire:
        case MeterViewType::EnemyDamage:
        case MeterViewType::EnemyHealing:
            return true;
        default:
            return false;
    }
}

// How close to the top of the window the mouse has to be to bring back an
// auto-hidden menu bar, in pixels at 1x scale
constexpr float kMenuBarRevealEdge = 6.0f;

// The warnings strip waits this long after the first new one, so a burst
// while loading becomes one strip
constexpr double kWarningDelaySeconds = 1.0;
// A saved snapshot's strip hides itself after this long, unless hovered
constexpr double kSnapshotStripSeconds = 8.0;
constexpr float kStripHeight = 36.0f;

// A logged category as the warnings list names it
const char* warningCategoryKey(std::string_view category) {
    if (category.starts_with("ERROR:")) category.remove_prefix(6);
    if (category == "PARSER" || category == "TOKENIZER") return "warnings.cat.parser";
    if (category.find("ICON") != std::string_view::npos) return "warnings.cat.icons";
    if (category == "EXPORT") return "common.snapshot";
    if (category.find("MAP") != std::string_view::npos) return "warnings.cat.maps";
    return "warnings.cat.other";
}

// "412 KB", "1.2 MB"
std::string fileSizeText(size_t bytes) {
    char text[32];
    if (bytes >= 1024 * 1024) {
        std::snprintf(text, sizeof(text), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    } else {
        std::snprintf(text, sizeof(text), "%zu KB", (bytes + 1023) / 1024);
    }
    return text;
}

// A path cut in the middle to fit `maxWidth`, keeping its drive and its last folder
std::string elideMiddle(const std::string& text, float maxWidth) {
    if (awlui::TextWidth(awlui::TextRole::Body, text.c_str()) <= maxWidth || text.size() < 8) return text;
    size_t keepEnd = text.size() / 2;
    size_t keepStart = text.size() / 2;
    std::string shown;
    while (keepStart > 3 && keepEnd > 3) {
        --keepStart;
        --keepEnd;
        shown = text.substr(0, keepStart) + "\xE2\x80\xA6" + text.substr(text.size() - keepEnd);
        if (awlui::TextWidth(awlui::TextRole::Body, shown.c_str()) <= maxWidth) break;
    }
    return shown;
}

} // namespace

UIWindowManager::UIWindowManager()
    : playbackBand_(std::make_unique<PlaybackBand>())
    , actorSelector_(std::make_unique<UIActorSelector>())
    , playerPanel_(std::make_unique<UIPlayerPanel>())
    , raidFramePanel_(std::make_unique<UIRaidFramePanel>())
    , enemyGridPanel_(std::make_unique<UIEnemyGridPanel>())
    , unitLookSheet_(std::make_unique<UnitLookSheet>())
    , breakdownPanel_(std::make_unique<UIActorBreakdownPanel>())
    , meterPanel1_(std::make_unique<UIMeterPanel>(1))
    , meterPanel2_(std::make_unique<UIMeterPanel>(2))
    , meterPanel3_(std::make_unique<UIMeterPanel>(3))
    , deathRecapPanel_(std::make_unique<UIDeathRecapPanel>())
    , deathsPanel_(std::make_unique<UIDeathsPanel>())
    , auraDebugPanel_(std::make_unique<UIAuraDebugPanel>())
    , spellsSheet_(std::make_unique<UISpellsSheet>())
    , raidCooldownPanel_(std::make_unique<UIRaidCooldownPanel>(0))
    , raidCooldownPanel1_(std::make_unique<UIRaidCooldownPanel>(1))
    , raidCooldownPanel2_(std::make_unique<UIRaidCooldownPanel>(2))
    , raidCooldownPanel3_(std::make_unique<UIRaidCooldownPanel>(3))
    , playerBuffPanel_(std::make_unique<UIPlayerBuffPanel>())
    , playerDebuffPanel_(std::make_unique<UIPlayerDebuffPanel>())
    , helpPanel_(std::make_unique<UIHelpPanel>())
    , bossTimerStrip_(std::make_unique<BossTimerStrip>())
    , bossTimerSettings_(std::make_unique<BossTimerSettings>())
    , settingsHub_(std::make_unique<UISettingsHub>())
    , mobWeightPanel_(std::make_unique<UIMobWeightPanel>())
    , phaseEditorPanel_(std::make_unique<UIPhaseEditorPanel>())
    , deathDatabase_(nullptr)
    , auraDatabase_(nullptr)
    , appearanceSettings_(std::make_shared<ActorAppearanceSettings>())
{
    breakdownRoles_ = std::make_unique<StoredBreakdownRoles>();
    breakdownPanel_->setRoles(breakdownRoles_.get());

    // Spell menus anywhere in the replay: roles from the same store, and the
    // replay's own rows (the timeline, the map)
    ui::SpellMenuHooks spellHooks;
    spellHooks.roles = breakdownRoles_.get();
    spellHooks.replay = true;
    spellHooks.specOf = [this](std::string_view guid) -> uint16_t {
        return colorGenerator_ ? colorGenerator_->getSpecId(guid) : 0;
    };
    spellHooks.drawOnMap = [this](const ui::SpellMenuSubject& subject) {
        if (mapNotesPanel_) mapNotesPanel_->drawCastMenu(subject);
    };
    ui::setSpellMenuHooks(std::move(spellHooks));

    bossTimerStrip_->setSettings(bossTimerSettings_.get());

    settingsHub_->setContextSource([this](settings_ui::Context& context) { fillSettingsContext(context); });
    // "Free, 6 panels": the layout, and how many panels are open
    settings_ui::setLayoutFigure([this]() {
        int open = 0;
        for (UIMeterPanel* meter : {meterPanel1_.get(), meterPanel2_.get(), meterPanel3_.get()}) {
            open += meter && meter->isVisible() ? 1 : 0;
        }
        for (UIRaidCooldownPanel* panel : {raidCooldownPanel_.get(), raidCooldownPanel1_.get(),
                                           raidCooldownPanel2_.get(), raidCooldownPanel3_.get()}) {
            open += panel && panel->isVisible() ? 1 : 0;
        }
        open += uiSettings_.raidFramePanel.visible ? 1 : 0;
        open += uiSettings_.enemyGridPanel.visible ? 1 : 0;
        open += deathsPanel_ && deathsPanel_->isVisible() ? 1 : 0;
        open += playerPanel_ && playerPanel_->isVisible() ? 1 : 0;
        open += playerBuffPanel_ && playerBuffPanel_->isVisible() ? 1 : 0;
        open += playerDebuffPanel_ && playerDebuffPanel_->isVisible() ? 1 : 0;
        const bool free = replay::ReplayLayout::instance().mode() == replay::LayoutMode::Free;
        return LF("backup.layout_fmt", L(free ? "layout.free" : "layout.beginner"), open);
    });

    registerSettingsExporters();
}

UIWindowManager::~UIWindowManager() {
    // The spell menus' hooks point into this object
    ui::setSpellMenuHooks({});
}

void UIWindowManager::setExtractedData(const ExtractedData* data) {
    if (breakdownRoles_) breakdownRoles_->setPull(data);
    // Roles for every player of the pull, once, so Raid cooldowns, Selected
    // player and Spells open full; the store is written at most once
    if (breakdownRoles_ && data && data != rolesPreparedFor_) {
        rolesPreparedFor_ = data;
        std::vector<std::pair<std::string, uint16_t>> players;
        for (const auto& info : data->combatantInfoEvents) {
            if (info.player_guid.empty() || info.spec_id <= 0) continue;
            const bool seen = std::any_of(players.begin(), players.end(),
                                          [&info](const auto& p) { return p.first == info.player_guid; });
            if (!seen) players.emplace_back(info.player_guid, static_cast<uint16_t>(info.spec_id));
        }
        breakdownRoles_->prepareAll(players);
    }
    // What each boss ability did, once per pull, for the map-note suggestions
    if (mapNotesPanel_ && data && data != bossRolesFor_) {
        bossRolesFor_ = data;
        // The Adventure Guide's roles and sizes, read once; the pull fills the
        // rest. Where two seasons' files name the same thing, the newest wins.
        static const std::vector<std::string> hints = boss_spells::hintFiles("data");
        static const boss_roles::JournalHints journal = [] {
            boss_roles::JournalHints all;
            for (const std::string& file : hints) all.merge(boss_roles::loadJournalHints(file));
            return all;
        }();
        static const boss_spells::GuideSpells guide = [] {
            boss_spells::GuideSpells all;
            for (const std::string& file : hints) all.merge(boss_spells::loadGuideSpells(file));
            return all;
        }();
        mapNotesPanel_->setGuideSpells(&guide);
        boss_roles::PullRoles roles = boss_roles::classify(*data);
        boss_roles::applyJournal(roles, journal);
        mapNotesPanel_->setRoles(std::move(roles));
    }
}

std::vector<std::pair<const char*, bool*>> UIWindowManager::rememberedPanels() const {
    // The names are saved, so they stay as they are. The raid frames, enemy
    // grid and minimap keep their flag in uiSettings_ already.
    std::vector<std::pair<const char*, bool*>> panels;
    const auto add = [&panels](const char* name, const auto& panel) {
        if (panel) panels.emplace_back(name, panel->getVisiblePtr());
    };
    add("meter1", meterPanel1_);
    add("meter2", meterPanel2_);
    add("meter3", meterPanel3_);
    add("deaths", deathsPanel_);
    add("raidCooldowns", raidCooldownPanel_);
    add("raidCooldowns1", raidCooldownPanel1_);
    add("raidCooldowns2", raidCooldownPanel2_);
    add("raidCooldowns3", raidCooldownPanel3_);
    add("player", playerPanel_);
    add("playerBuffs", playerBuffPanel_);
    add("playerDebuffs", playerDebuffPanel_);
    return panels;
}

void UIWindowManager::loadSettings() {
    // Missing files leave the defaults in place
    uiSettings_.loadFromFile();
    if (uiSettings_.openPanels) {
        const auto& open = *uiSettings_.openPanels;
        for (const auto& [name, visible] : rememberedPanels()) {
            *visible = std::find(open.begin(), open.end(), name) != open.end();
        }
    }
    appearanceSettings_->loadFromFile();

    const auto& cache = SettingsCache::instance().get();
    if (!cache.nameplateSettingsJson.empty()) {
        nameplateSettings_.fromJson(cache.nameplateSettingsJson);
    }
    if (!cache.raidFrameConfigJson.empty()) {
        raidFramePanel_->getConfig().fromJson(cache.raidFrameConfigJson);
    }
    if (!cache.bossTimerSettingsJson.empty()) {
        *bossTimerSettings_ = BossTimerSettings::deserializeFromJson(cache.bossTimerSettingsJson);
    }
    if (!cache.facingIndicatorSettingsJson.empty()) {
        facingIndicatorSettings_.fromJson(cache.facingIndicatorSettingsJson);
    }
    // Pan and follow speed, as Settings' Camera rows left them
    if (const auto it = cache.extraValues.find("cameraSpeeds"); it != cache.extraValues.end()) {
        float pan = 0.0f;
        float follow = 0.0f;
        if (std::sscanf(it->second.c_str(), "[%f,%f]", &pan, &follow) == 2) {
            cameraSettings_.panSensitivity = std::clamp(pan, 0.05f, 1.0f);
            cameraSettings_.followSpeed = std::clamp(follow, 1.0f, 10.0f);
        }
    }
    if (!cache.mobWeightSettingsJson.empty()) {
        MobWeightSettings::instance().fromJson(cache.mobWeightSettingsJson);
    }
    // Where spells show; the old spell display lists are carried over once
    spell_places::SpellPlaces::instance().loadFromSettings();
    if (!cache.phaseSettingsJson.empty()) {
        PhaseSettings::instance().fromJson(cache.phaseSettingsJson);
    }
    // Spell classifications live in a plain file so they can be shared or
    // deleted without touching the encrypted settings. Anything saved by an
    // older build is migrated across on first run, so no rulings are lost.
    {
        std::string classifications =
            benchmark::store::readFile(benchmark::store::classificationsPath());

        if (classifications.empty()) {
            if (auto it = cache.extraValues.find("benchmarkClassifications");
                it != cache.extraValues.end() && !it->second.empty()) {
                classifications = it->second;
                benchmark::store::writeFile(benchmark::store::classificationsPath(),
                                            classifications);
            }
        }

        if (!classifications.empty()) {
            benchmark::ClassificationStore::instance().fromJson(classifications);
        }
    }
    // Saved reference logs, keyed by encounter. Live mode looks one up when a
    // pull ends, so they have to be in memory before any pull happens.
    benchmark::BenchmarkSession::instance().loadSavedMentors();

    // Font scale is applied in ImGuiManager::initialize(), once the ImGui context exists
}

void UIWindowManager::saveSettings() {
    uiSettings_.openPanels.emplace();
    for (const auto& [name, visible] : rememberedPanels()) {
        if (*visible) uiSettings_.openPanels->push_back(name);
    }
    uiSettings_.saveToFile();

    auto& cache = SettingsCache::instance();
    cache.get().nameplateSettingsJson = nameplateSettings_.toJson();
    cache.get().raidFrameConfigJson = raidFramePanel_->getConfig().toJson();
    cache.get().bossTimerSettingsJson = bossTimerSettings_->serializeToJson();
    cache.get().facingIndicatorSettingsJson = facingIndicatorSettings_.toJson();
    char speeds[64];
    std::snprintf(speeds, sizeof(speeds), "[%.2f,%.1f]", cameraSettings_.panSensitivity, cameraSettings_.followSpeed);
    cache.get().extraValues["cameraSpeeds"] = speeds;
    cache.markDirty();
}

void UIWindowManager::fillSettingsContext(settings_ui::Context& context) {
    context.appearance = appearanceSettings_.get();
    context.nameplates = &nameplateSettings_;
    context.facing = &facingIndicatorSettings_;
    context.camera = &cameraSettings_;
    context.appearanceChanged = [this]() { appearanceSettings_->saveToFile(); };
    context.sceneChanged = [this]() { saveSettings(); };
    context.modelsFolder = customModelsPath_;
    context.modelCount = customShapes_ ? static_cast<int>(customShapes_->folderModelNames().size()) : 0;
    context.changedUnits = changedUnits(*appearanceSettings_, colorGenerator_.get());
    context.editUnit = [this](const settings_ui::ChangedUnit& unit) {
        if (!unit.byName) {
            openUnitLook(unit.key);
        } else if (colorGenerator_) {
            const auto* guids = colorGenerator_->getGuidsForName(unit.key);
            if (guids && !guids->empty()) openUnitLook(std::string(guids->front()));
        }
    };
}

void UIWindowManager::registerSettingsExporters() {
    auto& manager = SettingsExportManager::instance();

    actorAppearanceExporter_ = std::make_unique<ActorAppearanceExporter>(appearanceSettings_.get());
    manager.registerProvider(actorAppearanceExporter_.get());

    spellAssignmentExporter_ = std::make_unique<SpellAssignmentExporter>();
    manager.registerProvider(spellAssignmentExporter_.get());

    nameplateSettingsExporter_ = std::make_unique<NameplateSettingsExporter>(&nameplateSettings_);
    manager.registerProvider(nameplateSettingsExporter_.get());

    facingIndicatorExporter_ = std::make_unique<FacingIndicatorExporter>(&facingIndicatorSettings_);
    manager.registerProvider(facingIndicatorExporter_.get());

    bossTimerExporter_ = std::make_unique<BossTimerExporter>(bossTimerSettings_.get());
    manager.registerProvider(bossTimerExporter_.get());

    uiLayoutExporter_ = std::make_unique<UILayoutExporter>(&uiSettings_);
    manager.registerProvider(uiLayoutExporter_.get());

    mobWeightsExporter_ = std::make_unique<MobWeightsExporter>();
    manager.registerProvider(mobWeightsExporter_.get());
}

void UIWindowManager::setPlaybackController(std::shared_ptr<PlaybackController> playback) {
    playbackController_ = std::move(playback);
    if (bossTimerStrip_ && playbackController_) {
        bossTimerStrip_->setPlaybackController(playbackController_.get());
    }
}

void UIWindowManager::setColorGenerator(std::shared_ptr<ActorColorGenerator> colorGen) {
    colorGenerator_ = std::move(colorGen);
}

void UIWindowManager::setCamera(std::shared_ptr<Camera3D> camera) {
    camera3D_ = std::move(camera);
}

void UIWindowManager::setCustomShapeRegistry(CustomShapeRegistry* registry, const std::string& customModelsPath) {
    customShapes_ = registry;
    customModelsPath_ = customModelsPath;

    // Baked model pack ships default creature -> model assignments; feed them
    // to the appearance settings as the lowest-priority name layer (user
    // NameGroup overrides still win, and these are never saved to settings).
    if (appearanceSettings_ && registry) {
        appearanceSettings_->setDefaultModelAssignments(registry->getBakedAssignments());
        if (!appearanceSettings_->loadCreatureSizes(awow::getExecutableDirectory() + "data/creature_sizes.csv")) {
            AWOW_LOG_WARNING("Models", "Could not read data/creature_sizes.csv; enemies are sized by their health");
        }

        // Saved overrides can reference models that no longer exist (renamed or
        // removed between sessions); without a validity check those dead
        // references shadow the baked defaults and silently fall back to
        // spheres. The registry outlives the settings' use of this callback
        // (both live for the visualizer's lifetime).
        appearanceSettings_->setCustomShapeValidator(
            [registry](const std::string& name) { return registry->hasShape(name); });
    }
}

void UIWindowManager::loadDeathDatabase(const DeathDatabase* db) {
    deathDatabase_ = db;
}

void UIWindowManager::loadAuraDatabase(const AuraDatabase* db) {
    auraDatabase_ = db;
}

void UIWindowManager::loadActorNpcIdMap(const std::unordered_map<int32_t, uint32_t>& actorIdToNpcId) {
    if (appearanceSettings_) {
        appearanceSettings_->setActorNpcIdMap(actorIdToNpcId);
    }
}

void UIWindowManager::loadHealthScalingData(uint64_t avgPlayerHealth,
                                             const std::unordered_map<std::string, uint64_t>& actorMaxHealth) {
    if (appearanceSettings_) {
        appearanceSettings_->setAveragePlayerHealth(avgPlayerHealth);
        for (const auto& [guid, maxHealth] : actorMaxHealth) {
            appearanceSettings_->cacheActorMaxHealth(guid, maxHealth);
        }
    }
}

std::optional<std::string> UIWindowManager::getSelectedActor() const {
    if (actorSelector_) {
        return actorSelector_->getSelectedActor();
    }
    return std::nullopt;
}

void UIWindowManager::updateKnownPlayers(const std::shared_ptr<ActorColorGenerator>& colorGen,
                                          const std::unordered_map<std::string, std::string>& players) {
    if (actorSelector_) {
        actorSelector_->updateKnownPlayers(colorGen, players);
    }
}

void UIWindowManager::renderPanels(FrameDataProvider* dataProvider,
                                    SpellIconLoader* spellIconLoader,
                                    const SpellGCDDatabase* gcdDatabase,
                                    uint32_t currentTime) {
    // Ctrl+, opens Settings, the same key as on the home page
    if (settingsHub_ && !playAlongOn_ && awlui::GlobalShortcut(ImGuiMod_Ctrl | ImGuiKey_Comma)) {
        settingsHub_->setVisible(true);
    }

    // Playback is the band along the bottom; the panels sit between it and
    // the menu bar while the bar stays shown
    {
        const ImVec2 pageOrigin = awlui::PageOrigin();
        const ImVec2 pageSize = awlui::PageSize();
        updateWarnings();
        const float stripH = drawStrip();
        // The panels slide down under a strip rather than jump
        const float shownStripH = awlui::Animate(awlui::IdOf("##strip_slot"), stripH, 25.0f);
        const float top = awlui::SceneBarHeight() + shownStripH;
        const float bandTop = pageOrigin.y + pageSize.y - playbackBand_->height();
        awlui::SetPopupBounds(ImVec2(pageOrigin.x, pageOrigin.y + awlui::SceneBarHeight()),
                              ImVec2(pageOrigin.x + pageSize.x, bandTop));
        replay::ReplayLayout::instance().beginFrame(ImVec2(pageOrigin.x, pageOrigin.y + top),
                                                    ImVec2(pageOrigin.x + pageSize.x, bandTop));
        if (playbackController_) {
            PlaybackBand::Inputs band;
            band.playback = playbackController_.get();
            band.deaths = deathDatabase_;
            band.bossCasts = bossTimerStrip_.get();
            band.bossSettings = bossTimerSettings_.get();
            band.camera = &cameraSettings_;
            band.icons = spellIconLoader;
            band.phaseStarts = &phaseStarts_;
            band.previewSpellId = mapNotesPanel_ ? mapNotesPanel_->previewSpellId() : 0;
            FRAME_PROFILE_SCOPE("Playback bar");
            playbackBand_->render(band);
            if (playbackBand_->takeSettingsChanged()) saveSettings();
            if (const auto save = playbackBand_->takeSaveRequest()) {
                exportRequest_ = ExportSnapshotRequest{true, save->fromMs, save->toMs};
                lastSnapshotRange_ = exportRequest_;
            }
        }
    }

    // Before any window begins this frame, so all of them pick up their
    // default places
    if (layoutResetPending_) {
        layoutResetPending_ = false;
        resetLayout();
    }

    // Phase rules apply per encounter, so rebuild the meter phase list
    // whenever a new encounter (or a fresh pull of the same one, which
    // swaps the spell cast database) arrives
    uint32_t encounterId = CurrentEncounter::instance().getId();
    const SpellCastDatabase* spellCastDb = dataProvider ? dataProvider->getSpellCastDatabase() : nullptr;
    if (encounterId != phaseEncounterId_ || spellCastDb != phaseSpellCastDb_) {
        phaseEncounterId_ = encounterId;
        phaseSpellCastDb_ = spellCastDb;
        SpellContextMenu::setCurrentEncounterId(encounterId);
        rebuildPhases(dataProvider);
    }

    renderFramePanels(dataProvider, spellIconLoader, currentTime);
    renderCombatPanels(dataProvider, spellIconLoader, currentTime);
    renderCooldownPanels(dataProvider, spellIconLoader, gcdDatabase, currentTime);
    renderDebugPanels(dataProvider, spellIconLoader, currentTime);
    renderModalPanels(dataProvider, spellIconLoader, currentTime);

    if (helpPanel_) {
        helpPanel_->render();
    }
}

void UIWindowManager::rebuildPhases(FrameDataProvider* dataProvider) {
    auto pushPhases = [this](std::vector<MeterPhase> phases) {
        phaseStarts_.clear();
        for (size_t i = 1; i < phases.size(); ++i) phaseStarts_.push_back(phases[i].start_ms);
        if (meterPanel1_) meterPanel1_->setPhases(phases);
        if (meterPanel2_) meterPanel2_->setPhases(phases);
        if (meterPanel3_) meterPanel3_->setPhases(std::move(phases));
    };

    uint32_t encounterId = CurrentEncounter::instance().getId();
    const auto* rules = PhaseSettings::instance().rulesFor(encounterId);
    const auto* spellCastDb = dataProvider ? dataProvider->getSpellCastDatabase() : nullptr;
    const auto* combatDb = dataProvider ? dataProvider->getCombatDatabase() : nullptr;
    const auto* emoteDb = dataProvider ? dataProvider->getEmoteDatabase() : nullptr;
    if (!rules || !spellCastDb || !combatDb) {
        pushPhases({});
        return;
    }

    // Resolve the rules through the shared resolver so the main app and
    // the live overlay produce identical phase windows.
    phase::RuleInputs inputs;
    inputs.pullStart_ms = combatDb->getMinTimestamp();
    inputs.pullEnd_ms = combatDb->getMaxTimestamp();
    inputs.firstCastTime = [spellCastDb](uint32_t spellId) {
        return spellCastDb->firstCastTime(spellId);
    };
    if (emoteDb) {
        inputs.firstEmoteTime = [emoteDb](std::string_view text) {
            return emoteDb->firstEmoteTime(text);
        };
    }

    auto resolved = phase::resolvePhases(*rules, inputs);
    std::vector<MeterPhase> phases;
    phases.reserve(resolved.size());
    for (auto& p : resolved) {
        phases.push_back(MeterPhase{std::move(p.label), p.start_ms, p.end_ms});
    }
    pushPhases(std::move(phases));
}

void UIWindowManager::updateWarnings() {
    auto& logger = ErrorLogger::instance();
    if (!logger.hasNewErrors()) return;
    // A copy only when the list grew, with the times, categories and the
    // lines as logged worked out once
    warnings_.clear();
    for (const ErrorLogger::Warning& warning : logger.getWarnings()) {
        WarningLine line;
        const size_t space = warning.timestamp.rfind(' ');
        line.time = space == std::string::npos ? warning.timestamp : warning.timestamp.substr(space + 1);
        line.categoryKey = warningCategoryKey(warning.category);
        line.message = warning.message;
        line.logged = "[" + warning.timestamp + "] [" + warning.category + "] " + warning.message;
        warnings_.push_back(std::move(line));
    }
    switch (warningState_) {
        case WarningState::None:
            warningState_ = WarningState::Waiting;
            warningSince_ = awlui::Now();
            break;
        case WarningState::Chip:
            // The count grows and flashes; the strip doesn't come back
            if (warnings_.size() > warningsSeen_) warningFlashAt_ = awlui::Now();
            warningsSeen_ = warnings_.size();
            break;
        case WarningState::Waiting:
        case WarningState::Strip:
            break;
    }
}

void UIWindowManager::clearWarnings() {
    ErrorLogger::instance().clearWarnings();
    warnings_.clear();
    warningsSeen_ = 0;
    warningState_ = WarningState::None;
}

void UIWindowManager::drawWarningDetails(float width) {
    const float s = awlui::Scale();
    const std::string count = std::to_string(warnings_.size());
    awlui::TextIn(awlui::TextRole::Subheading, awlui::theme::TextPrimary, L("warnings.header"));
    awlui::SameLineGap(8.0f * s);
    awlui::TextIn(awlui::TextRole::NumberSmall, awlui::theme::TextMuted, count.c_str());
    awlui::Divider(6.0f * s);

    // The newest first; the list scrolls past six or so
    float listH = 0.0f;
    for (const WarningLine& line : warnings_) {
        const float textH = awlui::WrappedHeight(awlui::TextRole::Body, line.message.c_str(), width - 124.0f * s,
                                                 awlui::LineHeight(awlui::TextRole::Body) + 4.0f * s);
        const float leftH = awlui::LineHeight(awlui::TextRole::NumberSmall) + 2.0f * s +
                            awlui::LineHeight(awlui::TextRole::Caption);
        // The line's padding, the divider and the gap after it
        listH += std::max(textH, leftH) + 32.0f * s;
    }
    const float shownH = std::min(std::max(listH, 40.0f * s), 360.0f * s);
    awlui::BeginArea("##warning_list", ImVec2(width, shownH));
    for (size_t i = warnings_.size(); i-- > 0;) {
        const WarningLine& line = warnings_[i];
        awlui::LogLine(line.time.c_str(), L(line.categoryKey.c_str()), line.message.c_str(), width - 4.0f * s);
        if (i > 0) awlui::LineH(awlui::Cursor(), width, awlui::theme::Divider);
    }
    awlui::FadeAreaBottom(22.0f * s, awlui::theme::Surface2);
    awlui::EndArea();

    // The footer: where the log is, and what can be done with it
    awlui::Divider(6.0f * s);
    const std::string logPath = ErrorLogger::instance().getLogFilePath().string();
    const std::string fileName = ErrorLogger::instance().getLogFilePath().filename().string();
    const std::string kept = LF("warnings.kept_fmt", fileName.c_str());
    const ImVec2 row = awlui::Cursor();
    const float rowH = awlui::theme::ControlHeight * s;
    const char* clearLabel = L("warnings.clear_list");
    const char* copyLabel = L("warnings.copy_all");
    const char* folderLabel = L("common.open_folder");
    float x = row.x + width;
    x -= awlui::ButtonWidth(clearLabel, awlui::ButtonSize::Md, false, false, awlui::ButtonVariant::Ghost);
    awlui::MoveTo(ImVec2(x, row.y));
    const bool clear = awlui::Button(clearLabel, awlui::ButtonVariant::Ghost);
    x -= 8.0f * s + awlui::ButtonWidth(copyLabel);
    awlui::MoveTo(ImVec2(x, row.y));
    if (awlui::Button(copyLabel)) {
        std::string all;
        for (const WarningLine& line : warnings_) all += line.logged + "\n";
        awlui::SetClipboard(all.c_str());
    }
    x -= 8.0f * s + awlui::ButtonWidth(folderLabel);
    awlui::MoveTo(ImVec2(x, row.y));
    if (awlui::Button(folderLabel)) BrowserHelper::showInFolder(logPath);
    const float keptY = row.y + (rowH - awlui::LineHeight(awlui::TextRole::Body)) * 0.5f;
    awlui::TextAt(ImVec2(row.x, keptY), awlui::TextRole::Body, kept.c_str(), x - 12.0f * s - row.x,
                  awlui::theme::TextMuted);
    if (awlui::MouseIn(ImVec2(row.x, row.y), ImVec2(x - 12.0f * s, row.y + rowH))) {
        awlui::ShowTooltip(L("warnings.kept_tip"));
    }
    awlui::MoveTo(ImVec2(row.x, row.y + rowH));
    awlui::Reserve(ImVec2(width, 2.0f * s));
    // Clearing loses nothing (the log file keeps them), so it doesn't ask
    if (clear) clearWarnings();
}

float UIWindowManager::drawStrip() {
    const float s = awlui::Scale();
    const ImVec2 page = awlui::PageOrigin();
    const ImVec2 pageSize = awlui::PageSize();
    const float top = page.y + awlui::SceneBarHeight();

    // A question takes the slot first
    if (resetLayoutConfirmRequested_) {
        resetLayoutConfirmRequested_ = false;
        resetAsking_ = true;
    }
    if (resetAsking_) {
        renderResetQuestion();
        return 40.0f * s;
    }

    // Then a snapshot's result
    if (snapshotResult_) {
        const SnapshotSaveResult& result = *snapshotResult_;
        const bool saved = result.outcome == SnapshotSaveResult::Outcome::Saved;
        const float height = kStripHeight * s;
        const awlui::BandFrame strip = awlui::BeginBand("##SnapshotResult", top, height);
        const ImVec2 min(page.x, top);
        const ImVec2 max(page.x + pageSize.x, top + height);
        const ImVec4 edge = saved ? awlui::theme::Success : awlui::theme::Danger;
        awlui::BarStrip(min, max, &edge);
        const std::filesystem::path path = std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(result.path.c_str())));
        const std::u8string fileU8 = path.filename().u8string();
        const std::u8string folderU8 = path.parent_path().u8string();
        const std::string file(fileU8.begin(), fileU8.end());
        const std::string folder(folderU8.begin(), folderU8.end());
        awlui::StripButton button;
        button.label = L(saved ? "common.show_in_folder" : "common.try_again");
        awlui::StripContent content;
        content.caption = L(saved ? "snapshot.saved" : "snapshot.not_saved");
        content.captionIcon = saved ? awlui::icons::Check : awlui::icons::Close;
        content.captionIconColour = edge;
        content.contentX = strip.min.x + 140.0f * s;
        std::string status;
        if (saved) {
            content.code = file.c_str();
            content.codeRole = awlui::TextRole::Number;
            const float statusRoom = std::max(300.0f * s, (strip.max.x - strip.min.x) * 0.45f -
                                                              awlui::TextWidth(awlui::TextRole::Number, file.c_str()));
            status = LF("snapshot.in_folder_fmt", elideMiddle(folder, statusRoom).c_str()) + " \xC2\xB7 " +
                     fileSizeText(result.bytes);
        } else {
            status = result.error;
        }
        content.status = status.c_str();
        content.buttons = &button;
        content.buttonCount = 1;
        content.closeTooltip = L("btn.close");
        const awlui::StripResult answer = awlui::StripLine("##snapshot_strip", min, max, strip.margin, content);
        const bool hovered = awlui::MouseIn(min, max);
        if (hovered) snapshotResultAt_ = awlui::Now();
        if (answer.pressed == 0) {
            if (saved) {
                BrowserHelper::showInFolder(result.path);
            } else {
                exportRequest_ = lastSnapshotRange_;
                exportRequest_.active = true;
            }
        }
        awlui::EndBand();
        // A saved one hides itself after a while; a failure stays until closed
        if (answer.closed || (saved && awlui::Now() - snapshotResultAt_ > kSnapshotStripSeconds)) {
            snapshotResult_.reset();
        }
        if (saved) awlui::KeepAnimating();
        return height;
    }

    // Then a map note just made from a menu
    if (mapNotesPanel_) {
        if (const float height = mapNotesPanel_->drawStrip(top); height > 0.0f) return height;
    }

    // Then the warnings, a second after the first new one, never in the
    // middle of a drag, a menu or practice
    if (warningState_ == WarningState::Waiting && awlui::Now() - warningSince_ >= kWarningDelaySeconds &&
        !awlui::AnyMenuOpen() && !playbackBand_->scrubbing() && !playAlongOn_) {
        warningState_ = WarningState::Strip;
        warningsSeen_ = warnings_.size();
    }
    if (warningState_ == WarningState::Waiting) awlui::KeepAnimating();
    if (warningState_ != WarningState::Strip || warnings_.empty()) return 0.0f;

    const float height = kStripHeight * s;
    const awlui::BandFrame strip = awlui::BeginBand("##WarningsStrip", top, height);
    const ImVec2 min(page.x, top);
    const ImVec2 max(page.x + pageSize.x, top + height);
    awlui::BarStrip(min, max, &awlui::theme::Warn);
    const std::string count = warnings_.size() == 1 ? std::string(L("warnings.count_one"))
                                                    : LF("warnings.count_fmt", static_cast<int>(warnings_.size()));
    awlui::StripButton details;
    details.label = L("warnings.details");
    awlui::StripContent content;
    content.caption = L("warnings.caption");
    content.captionIcon = awlui::icons::Warning;
    content.captionIconColour = awlui::theme::Warn;
    content.contentX = strip.min.x + 140.0f * s;
    content.status = warnings_.back().message.c_str();
    content.statusColour = awlui::theme::TextPrimary;
    content.figure = pageSize.x / s >= 1200.0f ? count.c_str() : nullptr;
    content.buttons = &details;
    content.buttonCount = 1;
    content.closeTooltip = L("warnings.hide_tip");
    const awlui::StripResult answer = awlui::StripLine("##warnings_strip", min, max, strip.margin, content);
    if (answer.pressed == 0) awlui::OpenMenu("##warning_details");
    // Details: under the strip, its right edge at the strip's
    const float popupW = std::min(560.0f * s, pageSize.x - 32.0f * s);
    awlui::PlaceNextPopup(ImVec2(max.x - strip.margin, max.y + 2.0f * s), ImVec2(1.0f, 0.0f));
    if (awlui::BeginPanelPopup("##warning_details", popupW, 16.0f * s)) {
        drawWarningDetails(popupW - 32.0f * s);
        awlui::EndPanelPopup();
    }
    awlui::EndBand();
    if (answer.closed) {
        warningState_ = WarningState::Chip;
        warningsSeen_ = warnings_.size();
    }
    return height;
}

void UIWindowManager::beginSnapshotPick() {
    if (!playbackController_) return;
    snapshotResult_.reset();
    playbackBand_->beginPickRange(playbackController_->getCurrentTime(), playbackController_->getMinTime(),
                                  playbackController_->getMaxTime());
}

void UIWindowManager::snapshotFinished(const SnapshotSaveResult& result) {
    // Cancelled: the band stays as it was, the range kept
    if (result.outcome == SnapshotSaveResult::Outcome::Cancelled) return;
    playbackBand_->endPickRange();
    snapshotResult_ = result;
    snapshotResultAt_ = awlui::Now();
}

ui::UnitFacts UIWindowManager::unitFacts(std::string_view guid) const {
    ui::UnitFacts facts;
    facts.inScene = true;
    facts.selected = actorSelector_ && actorSelector_->getSelectedActor().value_or(std::string()) == guid;
    const ActorType* type = colorGenerator_ ? colorGenerator_->getActorType(guid) : nullptr;
    const bool player = type && *type == ActorType::Player;
    if (player && deathDatabase_ && playbackController_) {
        for (const DeathEvent* death : deathDatabase_->getPlayerDeaths()) {
            if (death->actor_guid != guid) continue;
            facts.deathMs = death->timestamp_ms - playbackController_->getMinTime();
            break;
        }
    }
    facts.playAlongReady = player && colorGenerator_ && colorGenerator_->getSpecId(guid) != 0 && !playAlongOn_;
    return facts;
}

ui::UnitMenuSubject UIWindowManager::describeUnit(std::string_view guid) const {
    ui::UnitMenuSubject subject;
    subject.guid = std::string(guid);
    if (!colorGenerator_) return subject;
    const ActorType* type = colorGenerator_->getActorType(guid);
    subject.isPlayer = type && *type == ActorType::Player;
    const std::string name(colorGenerator_->getActorName(guid));
    subject.name = subject.isPlayer ? awlui::format::playerName(name) : name;
    if (subject.name.empty()) subject.name = subject.guid;
    const uint16_t specId = colorGenerator_->getSpecId(guid);
    if (specId != 0) {
        const parser::ClassColor c = parser::getColorFromSpecId(specId);
        subject.colour = ImVec4(c.rf(), c.gf(), c.bf(), 1.0f);
        subject.spec = parser::getSpecName(specId);
    } else {
        const ActorColor c = colorGenerator_->getCachedColor(guid);
        subject.colour = ImVec4(c.r, c.g, c.b, 1.0f);
    }
    const auto& encounter = CurrentEncounter::instance();
    subject.isBoss = !subject.isPlayer && encounter.isBossNpc(MobWeightSettings::npcIdFromGuid(guid));
    return subject;
}

void UIWindowManager::openBreakdownFor(const std::string& guid) {
    if (!breakdownPanel_ || !meterPanel1_) return;
    *meterPanel1_->getVisiblePtr() = true;
    const MeterViewType view = meterPanel1_->getConfig().view_type;
    const bool meterHasOne = viewHasBreakdown(view);
    if (actorSelector_) actorSelector_->setSelectedActor(guid);
    breakdownPanel_->open(guid, meterHasOne ? breakdownMetricFor(view) : CombatMetricType::DamageDealt);
    breakdownOwner_ = meterHasOne ? meterPanel1_.get() : nullptr;
    breakdownGuid_ = guid;
    breakdownView_ = static_cast<int>(view);
}

void UIWindowManager::runUnitAction(ui::UnitAction action, const std::string& guid) {
    switch (action) {
        case ui::UnitAction::Breakdown:
            openBreakdownFor(guid);
            break;
        case ui::UnitAction::Select:
            // Selected already: choosing it again clears the selection
            if (actorSelector_) {
                if (actorSelector_->getSelectedActor().value_or(std::string()) == guid) {
                    actorSelector_->clearSelection();
                } else {
                    actorSelector_->setSelectedActor(guid);
                }
            }
            break;
        case ui::UnitAction::Follow:
            if (actorSelector_) actorSelector_->setSelectedActor(guid);
            cameraSettings_.enableFollow = true;
            break;
        case ui::UnitAction::WatchDeath: {
            if (!deathDatabase_ || !playbackController_) break;
            std::vector<DeathEvent> deaths;
            std::string name;
            for (const DeathEvent* death : deathDatabase_->getPlayerDeaths()) {
                if (death->actor_guid != guid) continue;
                if (name.empty()) name = death->actor_name;
                deaths.push_back(*death);
            }
            if (deaths.empty()) break;
            if (actorSelector_) actorSelector_->setSelectedActor(guid);
            const int32_t diedMs = deaths.front().timestamp_ms;
            playbackController_->setCurrentTime(std::max(playbackController_->getMinTime(), diedMs - 5000));
            if (deathRecapPanel_) deathRecapPanel_->open(guid, name, std::move(deaths), diedMs);
            break;
        }
        case ui::UnitAction::PlayAlong:
            if (actorSelector_) actorSelector_->setSelectedActor(guid);
            playAlongRequested_ = true;
            break;
        case ui::UnitAction::ShapeColour:
            openUnitLook(guid);
            break;
        case ui::UnitAction::CopyLine:
        case ui::UnitAction::None:
            break;
    }
}

MenuAction UIWindowManager::renderMenuBar() {
    // A meter row asked to play along as its player, now selected
    MenuAction action = playAlongRequested_ && !playAlongOn_ ? MenuAction::PlayAlong : MenuAction::None;
    playAlongRequested_ = false;
    namespace T = awlui::theme;
    const float s = awlui::Scale();

    // The trail: Recent fights › the encounter (its pulls in this log) › this pull
    const auto& encounter = CurrentEncounter::instance();
    const std::string encounterName = encounter.hasEncounter() ? encounter.getName() : std::string(L("common.this_pull"));
    std::string pull;
    if (encounter.isKillKnown()) {
        pull = std::string(L(pullResultKey(encounter.isMythicPlus(), encounter.wasKill()))) + " ";
    }
    pull += awlui::format::formatDuration(encounter.getDurationMs());
    // While practising, Play along is the last crumb and the pull's crumb
    // goes back to the replay; the panels and tools wait until then
    const awlui::Crumb crumbs[4] = {{L("common.home")}, {encounterName.c_str()}, {pull.c_str()},
                                    {L("pick.for_play_along")}};
    const awlui::SceneBarFrame bar = awlui::BeginSceneBar("##SceneBar", L("landing.title"), crumbs,
                                                          playAlongOn_ ? 4 : 3, playAlongOn_ ? 3 : 2);
    menuBarHeight_ = awlui::SceneBarHeight();
    menuBarShown_ = true;
    if (bar.crumbClicked == 0) action = MenuAction::ReturnToLandingPage;
    if (bar.crumbClicked == 1) action = MenuAction::ChangeEncounter;
    if (bar.crumbClicked == 2) action = MenuAction::StopPlayAlong;
    if (playAlongOn_) {
        const float midY = (bar.min.y + bar.max.y) * 0.5f;
        const float w = awlui::ButtonWidth("?", awlui::ButtonSize::Md, false, false, awlui::ButtonVariant::Ghost);
        awlui::MoveTo(ImVec2(bar.max.x - w, midY - awlui::theme::ControlHeight * s * 0.5f));
        if (awlui::Button("?", awlui::ButtonVariant::Ghost) && helpPanel_) helpPanel_->toggle();
        awlui::EndSceneBar();
        menuOpen_ = awlui::AnyMenuOpen();
        return action;
    }

    // At the right, right to left: help, settings, Tools, Panels, the layout
    const float midY = (bar.min.y + bar.max.y) * 0.5f;
    const float controlY = midY - T::ControlHeight * s * 0.5f;
    const float gap = 8.0f * s;
    float x = bar.max.x;
    const auto place = [&](float width) {
        x -= width;
        awlui::MoveTo(ImVec2(x, controlY));
        x -= gap;
    };

    place(awlui::ButtonWidth("?", awlui::ButtonSize::Md, false, false, awlui::ButtonVariant::Ghost));
    if (awlui::Button("?", awlui::ButtonVariant::Ghost) && helpPanel_) helpPanel_->toggle();
    awlui::ItemTooltip(L("replay.keys_tip"));

    const char* settingsLabel = L("common.settings");
    place(awlui::ButtonWidth(settingsLabel, awlui::ButtonSize::Md, true, false, awlui::ButtonVariant::Ghost));
    if (awlui::Button(settingsLabel, awlui::ButtonVariant::Ghost, awlui::ButtonSize::Md, ImVec2(0, 0),
                      awlui::icons::Gear) &&
        settingsHub_) {
        settingsHub_->setVisible(true);
    }

    const char* toolsLabel = L("common.tools");
    place(awlui::ButtonWidth(toolsLabel, awlui::ButtonSize::Md, false, true, awlui::ButtonVariant::Ghost));
    if (awlui::Button(toolsLabel, awlui::ButtonVariant::Ghost, awlui::ButtonSize::Md, ImVec2(0, 0), nullptr, true)) {
        awlui::OpenMenu("##tools_menu");
    }
    if (awlui::BeginMenuPopup("##tools_menu", awlui::MenuAlign::Right)) {
        // Play Along: as the selected player when one is selected
        if (playAlongOn_) {
            if (awlui::MenuItem(L("menu.play_along_stop"))) action = MenuAction::StopPlayAlong;
        } else {
            std::string label = L("menu.play_along");
            if (!selectedGuid_.empty() && colorGenerator_) {
                const ActorType* type = colorGenerator_->getActorType(selectedGuid_);
                const std::string_view name = colorGenerator_->getActorName(selectedGuid_);
                if (type && *type == ActorType::Player && !name.empty()) {
                    label = LF("menu.play_along_as", awlui::format::playerName(std::string(name)).c_str());
                }
            }
            if (awlui::MenuItem(label.c_str())) action = MenuAction::PlayAlong;
        }
        awlui::MenuSeparator();
        awlui::MenuCaption(L("replay.tools_fight"));
        if (spellsSheet_ && awlui::MenuItem(L("menu.spells"))) openSpells(0);
        if (mobWeightPanel_ && awlui::MenuItem(L("common.mob_weights_more"))) mobWeightPanel_->setVisible(true);
        awlui::MenuCaption(L("common.notes"));
        if (mapNotesPanel_ && awlui::MenuItem(L("common.map_notes"), "M")) mapNotesPanel_->open();
        awlui::MenuSeparator();
        if (awlui::MenuItem(L("snapshot.menu"))) beginSnapshotPick();
#ifndef NDEBUG
        awlui::MenuSeparator();
        if (auraDebugPanel_ && awlui::MenuItem(L("common.aura_debug"))) *auraDebugPanel_->getVisiblePtr() = true;
#endif
        awlui::EndMenuPopup();
    }

    // Panels: every panel, open ones checked, grouped by what they show
    struct PanelItem {
        const char* label;
        bool* visible;
    };
    const auto ptr = [](auto& panel) -> bool* { return panel ? panel->getVisiblePtr() : nullptr; };
    const PanelItem fight[] = {{L("common.deaths"), ptr(deathsPanel_)},
                               {L("common.enemy_grid"), &uiSettings_.enemyGridPanel.visible},
                               {L("menu.minimap_2d"), &uiSettings_.minimapWindow.visible}};
    // Free can open Raid cooldowns' three groups side by side as well
    const bool freeLayout = replay::ReplayLayout::instance().mode() == replay::LayoutMode::Free;
    const PanelItem raid[] = {{L("common.raid_frames"), &uiSettings_.raidFramePanel.visible},
                              {L("common.raid_cooldowns"), ptr(raidCooldownPanel_)},
                              {L("panel.raid_cd1"), freeLayout ? ptr(raidCooldownPanel1_) : nullptr},
                              {L("panel.raid_cd2"), freeLayout ? ptr(raidCooldownPanel2_) : nullptr},
                              {L("panel.raid_cd3"), freeLayout ? ptr(raidCooldownPanel3_) : nullptr}};
    const PanelItem player[] = {{L("panels.player_cds"), ptr(playerPanel_)},
                                {L("common.player_buffs"), ptr(playerBuffPanel_)},
                                {L("common.player_debuffs"), ptr(playerDebuffPanel_)}};
    const PanelItem meters[] = {{L("common.meter_1"), ptr(meterPanel1_)},
                                {L("common.meter_2"), ptr(meterPanel2_)},
                                {L("common.meter_3"), ptr(meterPanel3_)}};
    int openCount = 0;
    for (const PanelItem& item : fight) openCount += item.visible && *item.visible;
    for (const PanelItem& item : raid) openCount += item.visible && *item.visible;
    for (const PanelItem& item : player) openCount += item.visible && *item.visible;
    for (const PanelItem& item : meters) openCount += item.visible && *item.visible;

    const std::string panelsLabel = LF("replay.panels_n", openCount);
    place(awlui::ButtonWidth(panelsLabel.c_str(), awlui::ButtonSize::Md, false, true, awlui::ButtonVariant::Ghost));
    if (awlui::Button(panelsLabel.c_str(), awlui::ButtonVariant::Ghost, awlui::ButtonSize::Md, ImVec2(0, 0), nullptr,
                      true)) {
        awlui::OpenMenu("##panels_menu");
    }
    if (awlui::BeginMenuPopup("##panels_menu", awlui::MenuAlign::Right)) {
        const auto group = [](const char* caption, const PanelItem* items, int count) {
            awlui::MenuCaption(caption);
            for (int i = 0; i < count; ++i) {
                if (!items[i].visible) continue;
                if (awlui::MenuItem(items[i].label, nullptr, true, nullptr, awlui::MenuItemStyle::Normal,
                                    *items[i].visible)) {
                    *items[i].visible = !*items[i].visible;
                }
            }
        };
        group(L("replay.panels_fight"), fight, static_cast<int>(std::size(fight)));
        group(L("replay.panels_raid"), raid, static_cast<int>(std::size(raid)));
        group(L("replay.panels_player"), player, static_cast<int>(std::size(player)));
        group(L("replay.panels_meters"), meters, static_cast<int>(std::size(meters)));
        awlui::MenuSeparator();
        // The dialog opens outside the menu, where the confirm can find it
        if (awlui::MenuItem(L("menu.reset_layout"))) resetLayoutConfirmRequested_ = true;
        awlui::EndMenuPopup();
    }

    // The warnings' count, left of Panels, once their strip was closed
    if (warningState_ == WarningState::Chip && !warnings_.empty()) {
        const std::string count = std::to_string(warnings_.size());
        const std::string tip = LF("warnings.chip_tip_fmt", static_cast<int>(warnings_.size()));
        const float flash = std::clamp(1.0f - static_cast<float>(awlui::Now() - warningFlashAt_) / 0.6f, 0.0f, 1.0f);
        if (flash > 0.0f) awlui::KeepAnimating();
        place(awlui::BarCountChipWidth(count.c_str()));
        const ImVec2 chipAt = awlui::Cursor();
        if (awlui::BarCountChip("##warnings_chip", awlui::icons::Warning, T::Warn, count.c_str(), tip.c_str(), flash)) {
            awlui::OpenMenu("##warning_details_bar");
        }
        const float popupW = std::min(560.0f * s, awlui::PageSize().x - 32.0f * s);
        awlui::PlaceNextPopup(ImVec2(chipAt.x + awlui::BarCountChipWidth(count.c_str()), bar.max.y + 2.0f * s),
                              ImVec2(1.0f, 0.0f));
        if (awlui::BeginPanelPopup("##warning_details_bar", popupW, 16.0f * s)) {
            drawWarningDetails(popupW - 32.0f * s);
            awlui::EndPanelPopup();
        }
    }

    // Beginner or Free, where it can be seen
    auto& layout = replay::ReplayLayout::instance();
    const char* modes[2] = {L("layout.beginner"), L("layout.free")};
    int mode = layout.mode() == replay::LayoutMode::Free ? 1 : 0;
    const float modesW = awlui::SegmentedChoiceWidth(modes, 2);
    place(modesW);
    if (awlui::SegmentedChoice("##layout_mode", modes, 2, &mode)) {
        layout.setMode(mode == 1 ? replay::LayoutMode::Free : replay::LayoutMode::Beginner);
    }
    awlui::ItemTooltip(L("layout.mode_tip"));
    const char* layoutLabel = L("layout.label");
    const float labelW = awlui::TextWidth(awlui::TextRole::Caption, layoutLabel);
    x -= labelW;
    awlui::TextAt(ImVec2(x, midY - awlui::LineHeight(awlui::TextRole::Caption) * 0.5f), awlui::TextRole::Caption,
                  layoutLabel, 0.0f, T::TextMuted);

    awlui::EndSceneBar();
    menuOpen_ = awlui::AnyMenuOpen();
    return action;
}

void UIWindowManager::resetLayout() {
    uiSettings_ = UISettings();
    uiSettings_.saveToFile();

    // The Beginner set: Meter 1 and the raid frames open, every other panel
    // closed (the band shows deaths and boss casts)
    if (meterPanel1_) *meterPanel1_->getVisiblePtr() = true;
    for (UIMeterPanel* meter : {meterPanel2_.get(), meterPanel3_.get()}) {
        if (meter) *meter->getVisiblePtr() = false;
    }
    for (UIRaidCooldownPanel* panel : {raidCooldownPanel_.get(), raidCooldownPanel1_.get(),
                                       raidCooldownPanel2_.get(), raidCooldownPanel3_.get()}) {
        if (panel) *panel->getVisiblePtr() = false;
    }
    if (deathsPanel_) *deathsPanel_->getVisiblePtr() = false;
    if (playerPanel_) playerPanel_->setVisible(false);
    if (spellsSheet_) spellsSheet_->setVisible(false);
    if (playerBuffPanel_) *playerBuffPanel_->getVisiblePtr() = false;
    if (playerDebuffPanel_) *playerDebuffPanel_->getVisiblePtr() = false;

    // Every Free place is forgotten, so each panel starts again where the
    // Beginner layout puts it. The ids are stable, so this finds windows
    // opened in any language.
    for (const std::string& id : replay::knownPanelIds()) awlui::ForgetWindowPlace(id.c_str());
    // Map notes is a known panel (above); these are the windows it replaced,
    // still in the saved places of older installs
    for (const char* id : {"###awl.mobweights", "###awl.phases", "###awl.annotations", "###awl.annotationprops",
                           "###awl.autoannotations", "###awl.Auto Annotations", "###awl.Annotation Properties"}) {
        awlui::ForgetWindowPlace(id);
    }
}

void UIWindowManager::toggleQuickPanel(int index) {
    bool* visible = nullptr;
    switch (index) {
        case 0: visible = meterPanel1_ ? meterPanel1_->getVisiblePtr() : nullptr; break;
        case 1: visible = &uiSettings_.raidFramePanel.visible; break;
        case 2: visible = deathsPanel_ ? deathsPanel_->getVisiblePtr() : nullptr; break;
        case 3: visible = raidCooldownPanel_ ? raidCooldownPanel_->getVisiblePtr() : nullptr; break;
        case 4: visible = playerPanel_ ? playerPanel_->getVisiblePtr() : nullptr; break;
        default: break;
    }
    if (visible) *visible = !*visible;
}

void UIWindowManager::renderResetQuestion() {
    const float height = 40.0f * awlui::Scale();
    const awlui::BandFrame strip = awlui::BeginBand("##ResetLayoutQuestion", awlui::PageOrigin().y + awlui::SceneBarHeight(),
                                                    height);
    const bool free = replay::ReplayLayout::instance().mode() == replay::LayoutMode::Free;
    awlui::MoveTo(ImVec2(strip.min.x, strip.min.y));
    const awlui::ConfirmResult answer =
        awlui::InlineConfirm("##reset_layout", L(free ? "layout.reset_free_q" : "layout.reset_beginner_q"),
                             L("layout.reset"), L("btn.keep"), strip.max.x - strip.min.x, height);
    if (answer == awlui::ConfirmResult::Confirmed) {
        layoutResetPending_ = true;
        resetAsking_ = false;
    } else if (answer == awlui::ConfirmResult::Cancelled) {
        resetAsking_ = false;
    }
    awlui::EndBand();
}

void UIWindowManager::clearSpellAssignmentCache() {
    if (spellsSheet_) spellsSheet_->resetForNewFight();
}

void UIWindowManager::forgetPullAddresses() {
    // Phases are rebuilt when the encounter or the cast database changes
    phaseEncounterId_ = 0;
    phaseSpellCastDb_ = nullptr;
    bossRolesFor_ = nullptr;
    rolesPreparedFor_ = nullptr;
    spell_places::PlacesCache::instance().setPull(nullptr);
    pull_roster::forgetRoster();
    if (spellsSheet_) spellsSheet_->resetForNewFight();
    if (raidFramePanel_) raidFramePanel_->resetForNewFight();
    if (enemyGridPanel_) enemyGridPanel_->resetForNewFight();

    // Max health is added per actor on every load, so without this it grows
    // with every fight opened and an old value can size a new mob
    if (appearanceSettings_) appearanceSettings_->clearHealthData();
}

void UIWindowManager::pullChanged() {
    forgetPullAddresses();
    for (UIMeterPanel* meter : {meterPanel1_.get(), meterPanel2_.get(), meterPanel3_.get()}) {
        if (meter) meter->pullChanged();
    }
    // These two are about something that happened in the old version
    if (breakdownPanel_ && breakdownPanel_->isOpen()) breakdownPanel_->close();
    if (deathRecapPanel_ && deathRecapPanel_->isOpen()) deathRecapPanel_->close();
    if (mapNotesPanel_) mapNotesPanel_->pullChanged();
}

void UIWindowManager::resetForNewReplay() {
    deathDatabase_ = nullptr;
    auraDatabase_ = nullptr;
    forgetPullAddresses();

    if (actorSelector_) actorSelector_->clearSelection();
    for (UIMeterPanel* meter : {meterPanel1_.get(), meterPanel2_.get(), meterPanel3_.get()}) {
        if (meter) {
            meter->resetForNewFight();
            meter->setPhases({});
        }
    }
    if (breakdownPanel_ && breakdownPanel_->isOpen()) breakdownPanel_->close();
    if (deathRecapPanel_ && deathRecapPanel_->isOpen()) deathRecapPanel_->close();
    if (mapNotesPanel_) mapNotesPanel_->resetForNewPull();

    exportRequest_.active = false;
    playbackBand_->endPickRange();
    snapshotResult_.reset();
    // The warnings of the last pull go with it; the log file keeps them
    warningsSeen_ = ErrorLogger::instance().warningCount();
    warningState_ = WarningState::None;
    warnings_.clear();
}

void UIWindowManager::openUnitLook(const std::string& guid) {
    if (unitLookSheet_ && !guid.empty()) unitLookSheet_->open(guid);
}

void UIWindowManager::openSpellAssignmentPanelForSpec(uint16_t specId) {
    openSpells(specId);
}

void UIWindowManager::openSpells(uint16_t specId, uint32_t spellId) {
    if (!spellsSheet_) return;
    // The spec it was opened for, else the selected player's, else the pull's first
    if (specId == 0 && actorSelector_ && colorGenerator_) {
        if (const auto selected = actorSelector_->getSelectedActor()) specId = colorGenerator_->getSpecId(*selected);
    }
    spellsSheet_->open(specId, spellId);
}

#if AWOWLAB_UI_CAPTURE
void UIWindowManager::resetForCapture() {
    struct Shown {
        std::function<bool()> get;
        std::function<void(bool)> set;
    };
    std::vector<Shown> panels;
    auto add = [&panels](auto* panel) {
        if (panel) {
            panels.push_back({[panel]() { return panel->isVisible(); },
                              [panel](bool visible) { panel->setVisible(visible); }});
        }
    };
    add(mobWeightPanel_.get());
    add(playerPanel_.get());
    add(raidCooldownPanel_.get());
    add(raidCooldownPanel1_.get());
    add(raidCooldownPanel2_.get());
    add(raidCooldownPanel3_.get());
    add(meterPanel1_.get());
    add(meterPanel2_.get());
    add(meterPanel3_.get());
    add(deathsPanel_.get());
    add(auraDebugPanel_.get());
    add(playerBuffPanel_.get());
    add(playerDebuffPanel_.get());
    add(spellsSheet_.get());
    add(helpPanel_.get());
    add(settingsHub_.get());
    add(phaseEditorPanel_.get());
    add(mapNotesPanel_);

    if (capturePanelsShown_.empty()) {
        captureLayout_ = uiSettings_;
        captureCamera_ = cameraSettings_;
        for (const auto& panel : panels) {
            capturePanelsShown_.push_back(panel.get());
        }
    } else {
        uiSettings_ = captureLayout_;
        cameraSettings_ = captureCamera_;
        for (size_t i = 0; i < panels.size() && i < capturePanelsShown_.size(); ++i) {
            panels[i].set(capturePanelsShown_[i]);
        }
    }

    if (actorSelector_) actorSelector_->clearSelection();
    if (raidCooldownPanel_) raidCooldownPanel_->setTab(0);
    for (UIMeterPanel* meter : {meterPanel1_.get(), meterPanel2_.get(), meterPanel3_.get()}) {
        if (meter) {
            meter->resetForNewFight();
            meter->restoreDefaults();
        }
    }
    breakdownOwner_ = nullptr;
    breakdownGuid_.clear();
    if (breakdownPanel_) breakdownPanel_->restoreDefaults();
    playAlongRequested_ = false;
    if (unitLookSheet_) unitLookSheet_->close();
    if (settingsHub_) settingsHub_->setTab(settings_ui::Tab::Display);
    // Every screen starts from a fresh install's looks and nameplates
    appearanceSettings_->getRoleDefaults() = RoleDefaults();
    appearanceSettings_->clearOverrides();
    nameplateSettings_ = NameplateSettings();
    facingIndicatorSettings_ = FacingIndicatorSettings();
    settings_ui::leaveBackup();
    settings_backup::SettingsBackup::instance().forgetFile();
    if (breakdownPanel_ && breakdownPanel_->isOpen()) breakdownPanel_->close();
    if (deathRecapPanel_ && deathRecapPanel_->isOpen()) deathRecapPanel_->close();
    if (deathsPanel_) deathsPanel_->closeAnalysis();
    if (captureAvoidance_) captureAvoidance_->close();
    captureAvoidancePending_ = false;
    exportRequest_.active = false;
    playbackBand_->endPickRange();
    snapshotResult_.reset();
    clearWarnings();
    resetLayoutConfirmRequested_ = false;
    resetAsking_ = false;
}

void UIWindowManager::showWarningsNow() {
    updateWarnings();
    if (!warnings_.empty()) {
        warningState_ = WarningState::Strip;
        warningsSeen_ = warnings_.size();
    }
}

std::optional<ImVec2> UIWindowManager::bossCastPointForCapture() const {
    return playbackBand_->nextCastPoint();
}

void UIWindowManager::openDeathRecapForCapture() {
    if (deathDatabase_) {
        const auto deaths = deathDatabase_->getPlayerDeaths();
        if (!deaths.empty()) {
            runUnitAction(ui::UnitAction::WatchDeath, deaths.front()->actor_guid);
            return;
        }
    }
    if (deathRecapPanel_) deathRecapPanel_->open(std::string(), std::string(), {}, 0);
}

void UIWindowManager::openDeathAnalysisForCapture() {
    if (deathsPanel_) deathsPanel_->openFirstDeathNextFrame();
}

void UIWindowManager::openAvoidanceForCapture() {
    if (!captureAvoidance_) captureAvoidance_ = std::make_unique<UIAvoidanceBreakdownPanel>();
    captureAvoidancePending_ = true;
}

void UIWindowManager::openSpellsMenuForCapture(int which) {
    if (spellsSheet_) spellsSheet_->openMenuForCapture(which);
}

void UIWindowManager::openUnitLookForCapture(bool enemy) {
    if (!colorGenerator_) return;
    // The busiest kind of enemy, else the first player with a spec, by name so it is the same each run
    std::string pick;
    if (enemy) {
        size_t most = 0;
        std::string_view name;
        for (const auto& [groupName, guids] : colorGenerator_->getNonFriendlyNameGroups()) {
            if (guids.empty()) continue;
            const ActorType* type = colorGenerator_->getActorType(guids.front());
            if (!type || *type != ActorType::Creature) continue;
            if (guids.size() > most || (guids.size() == most && groupName < name)) {
                most = guids.size();
                name = groupName;
                pick = std::string(guids.front());
            }
        }
    } else {
        std::string_view best;
        for (const auto& [guid, type] : colorGenerator_->getActorTypes()) {
            if (type != ActorType::Player || colorGenerator_->getSpecId(guid) == 0) continue;
            const std::string_view name = colorGenerator_->getActorName(guid);
            if (pick.empty() || name < best) {
                best = name;
                pick = std::string(guid);
            }
        }
    }
    if (!pick.empty()) openUnitLook(pick);
}

void UIWindowManager::foldWarnings() {
    showWarningsNow();
    if (warningState_ == WarningState::Strip) warningState_ = WarningState::Chip;
}
#endif


void UIWindowManager::renderFramePanels(FrameDataProvider* dataProvider,
                                         SpellIconLoader* spellIconLoader,
                                         uint32_t currentTime) {
    if (uiSettings_.raidFramePanel.visible && dataProvider && dataProvider->hasEvents()) {
        FRAME_PROFILE_SCOPE("Raid frames");
        const bool raidFramesShown = replay::ReplayLayout::instance()
                .beginPanel("raidframes", L("common.raid_frames"), &uiSettings_.raidFramePanel.visible,
                            raidFramePanel_->preferredHeight())
                .shown;
        if (raidFramesShown) raidFramePanel_->render(colorGenerator_, dataProvider->getActorPositions(),
                                dataProvider->getActorResources(),
                                dataProvider->getGuidToName(),
                                dataProvider->getSpellCastDatabase(),
                                dataProvider->getAuraDatabase(),
                                deathDatabase_,
                                spellIconLoader,
                                currentTime);

        if (auto clicked = raidFramePanel_->getClickedPlayer()) {
            actorSelector_->setSelectedActor(*clicked);
            raidFramePanel_->clearClickedPlayer();
        }

        if (raidFramePanel_->isClearSelectionRequested()) {
            actorSelector_->clearSelection();
            raidFramePanel_->clearClearSelectionRequest();
        }
        replay::ReplayLayout::instance().endPanel();
    }

    if (uiSettings_.enemyGridPanel.visible && dataProvider && dataProvider->hasEvents()) {
        FRAME_PROFILE_SCOPE("Enemy grid");
        const bool enemyGridShown = replay::ReplayLayout::instance()
                .beginPanel("enemygrid", L("common.enemy_grid"), &uiSettings_.enemyGridPanel.visible,
                            enemyGridPanel_->preferredHeight())
                .shown;
        if (enemyGridShown) enemyGridPanel_->render(colorGenerator_, dataProvider->getActorPositions(),
                                dataProvider->getActorResources(),
                                dataProvider->getGuidToName(), visibilitySettings_.renderPets());

        if (enemyGridPanel_->isClearSelectionRequested()) {
            actorSelector_->clearSelection();
            enemyGridPanel_->clearClearSelectionRequest();
        }

        // Handle enemy click for "Taken By" meter view (propagate to all meters)
        if (auto clickedEnemy = enemyGridPanel_->getClickedEnemy()) {
            if (meterPanel1_) meterPanel1_->setSelectedTarget(*clickedEnemy);
            if (meterPanel2_) meterPanel2_->setSelectedTarget(*clickedEnemy);
            if (meterPanel3_) meterPanel3_->setSelectedTarget(*clickedEnemy);
            enemyGridPanel_->clearClickedEnemy();
        }
        replay::ReplayLayout::instance().endPanel();
    }

    // With no player selected these say so rather than disappearing
    if (dataProvider && dataProvider->hasEvents() && actorSelector_) {
        const std::string targetGuid = actorSelector_->getSelectedActor().value_or("");

        if (playerBuffPanel_ && playerBuffPanel_->isVisible()) {
            FRAME_PROFILE_SCOPE("Player buffs");
            playerBuffPanel_->render(
                dataProvider->getAuraDatabase(),
                spellIconLoader,
                colorGenerator_.get(),
                targetGuid,
                currentTime
            );
        }

        if (playerDebuffPanel_ && playerDebuffPanel_->isVisible()) {
            FRAME_PROFILE_SCOPE("Player debuffs");
            playerDebuffPanel_->render(
                dataProvider->getAuraDatabase(),
                spellIconLoader,
                colorGenerator_.get(),
                targetGuid,
                currentTime
            );
        }
    }
}

void UIWindowManager::renderCombatPanels(FrameDataProvider* dataProvider,
                                          SpellIconLoader* spellIconLoader,
                                          uint32_t currentTime) {
    const auto* combatDb = dataProvider ? dataProvider->getCombatDatabase() : nullptr;
    const auto* dispelDb = dataProvider ? dataProvider->getDispelDatabase() : nullptr;

    if (combatDb && !combatDb->hasFigures()) return;     // a plan: a meter would stay empty

    const bool breakdownOpen = breakdownPanel_ && breakdownPanel_->isOpen();
    if (!breakdownOpen) breakdownOwner_ = nullptr;
    auto renderMeterPanel = [&](UIMeterPanel* panel) {
        if (!panel || !panel->isVisible() || !dataProvider) return;

        panel->setBreakdownShown(breakdownOpen && breakdownOwner_ == panel ? breakdownGuid_ : std::string());
        panel->render(combatDb, dispelDb, colorGenerator_,
                      dataProvider->getGuidToName(), currentTime, spellIconLoader,
                      dataProvider->getGuidToNameMap(),
                      deathDatabase_,
                      dataProvider->getResourceDatabase(),
                      dataProvider->getAuraDatabase(),
                      dataProvider->getAvoidanceDatabase());

        if (auto request = panel->getBreakdownRequest()) {
            actorSelector_->setSelectedActor(request->actorGuid);
            if (breakdownPanel_) {
                breakdownPanel_->open(request->actorGuid, breakdownMetricFor(panel->getConfig().view_type));
                breakdownOwner_ = panel;
                breakdownGuid_ = request->actorGuid;
                breakdownView_ = static_cast<int>(panel->getConfig().view_type);
            }
            panel->clearBreakdownRequest();
            panel->clearClickedActor();
        }
        if (panel->consumeBreakdownClose() && breakdownOwner_ == panel && breakdownPanel_) {
            breakdownPanel_->close();
            breakdownOwner_ = nullptr;
        }
        // The breakdown follows its meter: another view shows that view's
        // breakdown for the same player, and a view without one closes it
        if (breakdownOwner_ == panel && breakdownPanel_ && breakdownPanel_->isOpen()) {
            const MeterViewType view = panel->getConfig().view_type;
            if (!panel->isVisible() || !viewHasBreakdown(view)) {
                breakdownPanel_->close();
                breakdownOwner_ = nullptr;
            } else if (static_cast<int>(view) != breakdownView_) {
                breakdownPanel_->open(breakdownGuid_, breakdownMetricFor(view));
                breakdownView_ = static_cast<int>(view);
            }
        }
        if (auto row = panel->consumeRowRequest()) {
            switch (row->kind) {
                case MeterRowRequest::Kind::Select: runUnitAction(ui::UnitAction::Select, row->guid); break;
                case MeterRowRequest::Kind::Follow: runUnitAction(ui::UnitAction::Follow, row->guid); break;
                case MeterRowRequest::Kind::PlayAlong: runUnitAction(ui::UnitAction::PlayAlong, row->guid); break;
                case MeterRowRequest::Kind::WatchDeath: runUnitAction(ui::UnitAction::WatchDeath, row->guid); break;
                case MeterRowRequest::Kind::ShapeColour: runUnitAction(ui::UnitAction::ShapeColour, row->guid); break;
            }
        }
        if (panel->consumeMobWeightsRequest() && mobWeightPanel_) mobWeightPanel_->setVisible(true);

        if (auto clickedGuid = panel->getClickedActor()) {
            if (panel->getConfig().view_type == MeterViewType::Deaths && deathRecapPanel_) {
                // Collect every death for this actor so the new
                // recap panel can list them all on its left pane.
                if (deathDatabase_) {
                    auto deathPtrs = deathDatabase_->getPlayerDeaths();
                    std::vector<DeathEvent> actorDeaths;
                    std::string actorName;
                    for (const auto* death : deathPtrs) {
                        if (death->actor_guid == *clickedGuid) {
                            if (actorName.empty()) actorName = death->actor_name;
                            actorDeaths.push_back(*death);
                        }
                    }
                    deathRecapPanel_->open(
                        *clickedGuid, actorName, std::move(actorDeaths), static_cast<int32_t>(currentTime));
                }
            }
            panel->clearClickedActor();
        }
    };

    if (meterPanel1_) {
        FRAME_PROFILE_SCOPE("Meter 1");
        renderMeterPanel(meterPanel1_.get());
    }

    if (meterPanel2_) {
        FRAME_PROFILE_SCOPE("Meter 2");
        renderMeterPanel(meterPanel2_.get());
    }

    if (meterPanel3_) {
        FRAME_PROFILE_SCOPE("Meter 3");
        renderMeterPanel(meterPanel3_.get());
    }
}

void UIWindowManager::renderCooldownPanels(FrameDataProvider* dataProvider,
                                            SpellIconLoader* spellIconLoader,
                                            const SpellGCDDatabase* gcdDatabase,
                                            uint32_t currentTime) {
    const auto* spellCastDb = dataProvider ? dataProvider->getSpellCastDatabase() : nullptr;
    (void)gcdDatabase;
    if (!dataProvider || !spellCastDb) return;
    const int32_t now = static_cast<int32_t>(currentTime);
    const int32_t pullStart = playbackController_ ? playbackController_->getMinTime() : 0;
    const auto& names = dataProvider->getGuidToName();
    spell_places::PlacesCache::instance().setPull(spellCastDb);

    // A request from either panel, carried out in one place
    const auto carryOut = [this](std::optional<int32_t> seek, std::optional<std::string> select,
                                 std::optional<std::string> pick) {
        if (seek && playbackController_) playbackController_->setCurrentTime(*seek);
        if (select && actorSelector_) actorSelector_->setSelectedActor(*select);
        if (pick) {
            uint16_t specId = 0;
            if (!pick->empty() && colorGenerator_) specId = colorGenerator_->getSpecId(*pick);
            openSpells(specId);
        }
    };

    // Selected player: their cooldowns and recent casts, or the group to pick from
    if (playerPanel_ && playerPanel_->isVisible()) {
        FRAME_PROFILE_SCOPE("Selected player");
        UIPlayerPanel::Inputs inputs;
        inputs.guid = actorSelector_ ? actorSelector_->getSelectedActor() : std::nullopt;
        inputs.casts = spellCastDb;
        inputs.auras = auraDatabase_;
        inputs.deaths = deathDatabase_;
        inputs.icons = spellIconLoader;
        inputs.colours = colorGenerator_.get();
        inputs.names = &names;
        inputs.nowMs = now;
        inputs.pullStartMs = pullStart;
        playerPanel_->render(inputs);
        carryOut(playerPanel_->takeSeek(), playerPanel_->takeSelect(), playerPanel_->takePickSpells());
        if (playerPanel_->takeFollow() && inputs.guid) runUnitAction(ui::UnitAction::Follow, *inputs.guid);
    }

    // Raid cooldowns: the one panel, or in Free its groups side by side
    UIRaidCooldownPanel::Inputs raid;
    raid.casts = spellCastDb;
    raid.auras = auraDatabase_;
    raid.deaths = deathDatabase_;
    raid.icons = spellIconLoader;
    raid.colours = colorGenerator_.get();
    raid.names = &names;
    raid.nowMs = now;
    raid.pullStartMs = pullStart;
    raid.free = replay::ReplayLayout::instance().mode() == replay::LayoutMode::Free;
    UIRaidCooldownPanel* const split[3] = {raidCooldownPanel1_.get(), raidCooldownPanel2_.get(),
                                           raidCooldownPanel3_.get()};
    for (UIRaidCooldownPanel* panel : {raidCooldownPanel_.get(), split[0], split[1], split[2]}) {
        if (!panel || !panel->isVisible()) continue;
        // The split panels belong to Free; Beginner shows the one
        if (panel->fixedGroup() > 0 && !raid.free) continue;
        FRAME_PROFILE_SCOPE("Raid cooldowns");
        panel->render(raid);
        carryOut(panel->takeSeek(), panel->takeSelect(), panel->takePickSpells());
        if (panel->takeSplit()) {
            panel->setVisible(false);
            for (UIRaidCooldownPanel* group : split) group->setVisible(true);
        }
        if (panel->takeJoin()) {
            for (UIRaidCooldownPanel* group : split) group->setVisible(false);
            raidCooldownPanel_->setVisible(true);
        }
    }
}

void UIWindowManager::renderDebugPanels(FrameDataProvider* dataProvider,
                                         SpellIconLoader* spellIconLoader,
                                         uint32_t currentTime) {
    const auto* combatDb = dataProvider ? dataProvider->getCombatDatabase() : nullptr;

    if (deathsPanel_ && deathsPanel_->isVisible() && deathDatabase_) {
        FRAME_PROFILE_SCOPE("Deaths");
        deathsPanel_->render(
            deathDatabase_,
            playbackController_,
            actorSelector_.get(),
            combatDb,
            dataProvider ? dataProvider->getResourceDatabase() : nullptr,
            dataProvider ? dataProvider->getSpellNameMap() : nullptr,
            spellIconLoader
        );
    }

#if AWOWLAB_UI_CAPTURE
    if (captureAvoidance_ && dataProvider) {
        const AvoidanceDatabase* avoidance = dataProvider->getAvoidanceDatabase();
        if (captureAvoidancePending_ && avoidance && !avoidance->empty()) {
            captureAvoidancePending_ = false;
            const int32_t from = avoidance->getMinTimestamp();
            const int32_t to = avoidance->getMaxTimestamp();
            const auto ranked = avoidance->getRankedByTarget(from, to, 1);
            if (!ranked.empty()) {
                const std::string& guid = ranked.front().actor_guid;
                std::string name = guid;
                const auto& names = dataProvider->getGuidToName();
                if (auto it = names.find(std::string_view(guid)); it != names.end()) name = std::string(it->second);
                captureAvoidance_->open(guid, name, avoidance->getBreakdownForTarget(guid, from, to),
                                        static_cast<uint32_t>(std::max(to - from, 0)));
            }
        }
        captureAvoidance_->render(dataProvider->getGuidToName(), spellIconLoader, dataProvider->getGuidToNameMap(),
                                  dataProvider->getSpellNameMap());
    }
#endif

    if (auraDebugPanel_ && auraDebugPanel_->isVisible() && auraDatabase_ && dataProvider) {
        FRAME_PROFILE_SCOPE("Aura debug");
        auraDebugPanel_->render(auraDatabase_, dataProvider->getGuidToName(),
                                 currentTime, playbackController_);
    }

    if (mapNotesPanel_) {
        FRAME_PROFILE_SCOPE("Map notes window");
        mapNotesPanel_->setLayoutFree(replay::ReplayLayout::instance().mode() == replay::LayoutMode::Free);
        mapNotesPanel_->render();
    }
}

void UIWindowManager::renderModalPanels(FrameDataProvider* dataProvider,
                                         SpellIconLoader* spellIconLoader,
                                         uint32_t currentTime) {
    const auto* combatDb = dataProvider ? dataProvider->getCombatDatabase() : nullptr;

    if (unitLookSheet_ && unitLookSheet_->isOpen()) {
        FRAME_PROFILE_SCOPE("Unit look");
        UnitLookSheet::Inputs inputs;
        inputs.appearance = appearanceSettings_.get();
        inputs.colours = colorGenerator_.get();
        inputs.models = customShapes_;
        inputs.modelsFolder = customModelsPath_;
        inputs.free = replay::ReplayLayout::instance().mode() == replay::LayoutMode::Free;
        inputs.inScene = [dataProvider](std::string_view guid) {
            if (!dataProvider || !dataProvider->hasPositions()) return false;
            const auto& positions = dataProvider->getActorPositions();
            const auto it = positions.find(guid);
            return it != positions.end() && it->second.hasPosition;
        };
        inputs.changed = [this]() { appearanceSettings_->saveToFile(); };
        unitLookSheet_->render(inputs);
    }

    if (breakdownPanel_ && breakdownPanel_->isOpen()) {
        // The breakdown shares the sheets' spot beside the right column
        replay::ReplayLayout::instance().claimSheet("breakdown", [this]() {
            if (breakdownPanel_ && breakdownPanel_->isOpen()) breakdownPanel_->close();
        });
    }
    if (breakdownPanel_ && breakdownPanel_->isOpen() && dataProvider && combatDb) {
        FRAME_PROFILE_SCOPE("Breakdown");
        // The figures cover the time of the meter that opened it, so they
        // match the row they came from
        UIMeterPanel* owner = breakdownOwner_ ? breakdownOwner_ : meterPanel1_.get();
        BreakdownTime time;
        time.nowMs = static_cast<int32_t>(currentTime);
        time.phaseStartsMs = phaseStarts_;
        BreakdownPlace place;
        if (owner) {
            time.fromMs = owner->shownFromMs();
            time.toMs = owner->shownToMs();
            time.pullStartMs = owner->pullStartMs();
            time.pullEndMs = owner->pullEndMs();
            time.upToNow = owner->showsUpToNow();
            time.label = owner->timeLabel();
            time.viewName = L(UIMeterPanel::viewNameKey(owner->getConfig().view_type));
            time.leaveOutSpells = owner->leavesOutSpells();
            place.anchorKey = owner->layoutKey();
            place.rowVisible = owner->shownRowVisible();
            place.rowMidY = owner->shownRowMidY();
            place.anchorLeft = owner->frameLeft();
        }
        BreakdownSources sources;
        sources.combat = combatDb;
        sources.avoidance = dataProvider->getAvoidanceDatabase();
        sources.colorGen = colorGenerator_;
        sources.guidToName = &dataProvider->getGuidToName();
        sources.combatGuidToName = dataProvider->getGuidToNameMap();
        sources.icons = spellIconLoader;
        breakdownPanel_->render(sources, time, place);
        if (auto seek = breakdownPanel_->consumeSeek(); seek && playbackController_) {
            playbackController_->setCurrentTime(*seek);
        }
        if (breakdownPanel_->consumeWholePull() && owner) owner->showWholePull();
        if (!breakdownPanel_->isOpen()) breakdownOwner_ = nullptr;
    }

    if (deathRecapPanel_ && dataProvider && combatDb) {
        FRAME_PROFILE_SCOPE("Death recap");
        UIDeathRecapPanel::DefensiveSources defensives;
        defensives.casts = dataProvider->getSpellCastDatabase();
        const auto specOf = [this](const std::string& guid) -> uint16_t {
            return colorGenerator_ ? colorGenerator_->getSpecId(guid) : 0;
        };
        defensives.isDefensive = [specOf](const std::string& guid, uint32_t spellId) {
            return isSpecDefensive(benchmark::shippedClassSpells(), specOf(guid), spellId);
        };
        defensives.baseline = [specOf](const std::string& guid) {
            return baselineDefensives(benchmark::shippedClassSpells(), specOf(guid));
        };
        defensives.loadSpells = [spellIconLoader](const std::unordered_set<uint32_t>& spellIds) {
            SpellNameDatabase::instance().loadSpellIds(spellIds);
            if (spellIconLoader) spellIconLoader->loadMappingsForIds(spellIds);
        };
        deathRecapPanel_->setPullStart(playbackController_ ? playbackController_->getMinTime() : 0);
        deathRecapPanel_->render(
            combatDb,
            dataProvider->getResourceDatabase(),
            colorGenerator_,
            dataProvider->getGuidToName(),
            spellIconLoader,
            dataProvider->getGuidToNameMap(),
            dataProvider->getSpellNameMap(),
            dataProvider->getAuraDatabase(),
            &SettingsCache::instance().get().trackedDefensiveSpellIds,
            &defensives);
    }

    if (spellsSheet_ && spellsSheet_->isVisible() && dataProvider) {
        FRAME_PROFILE_SCOPE("Spells");
        UISpellsSheet::Inputs inputs;
        inputs.casts = dataProvider->getSpellCastDatabase();
        inputs.auras = auraDatabase_;
        inputs.icons = spellIconLoader;
        inputs.colours = colorGenerator_.get();
        inputs.names = &dataProvider->getGuidToName();
        spellsSheet_->render(inputs);
    }

    if (mobWeightPanel_ && mobWeightPanel_->isVisible()) {
        FRAME_PROFILE_SCOPE("Mob weights");
        mobWeightPanel_->render(combatDb, dataProvider ? dataProvider->getGuidToNameMap() : nullptr);
        // Weight edits invalidate the database's per-target weight cache;
        // rebuild it and nudge each open meter to re-aggregate this frame
        // (the meters cache their ranked stats and a weight edit isn't one
        // of their own refresh triggers, so without this the discounted
        // numbers would only appear on the next periodic tick).
        if (mobWeightPanel_->consumeWeightsChanged() && combatDb) {
            combatDb->refreshTargetWeights();
            if (meterPanel1_) meterPanel1_->invalidateStatsCache();
            if (meterPanel2_) meterPanel2_->invalidateStatsCache();
            if (meterPanel3_) meterPanel3_->invalidateStatsCache();
        }
    }

    // The "+" button next to any meter's phase combo opens the editor
    bool phaseEditorRequested = false;
    if (meterPanel1_ && meterPanel1_->consumePhaseEditorRequest()) phaseEditorRequested = true;
    if (meterPanel2_ && meterPanel2_->consumePhaseEditorRequest()) phaseEditorRequested = true;
    if (meterPanel3_ && meterPanel3_->consumePhaseEditorRequest()) phaseEditorRequested = true;
    if (phaseEditorRequested && phaseEditorPanel_) {
        phaseEditorPanel_->toggleVisible();
    }

    if (phaseEditorPanel_ && phaseEditorPanel_->isVisible()) {
        FRAME_PROFILE_SCOPE("Phase editor");

        // Feed the editor plain data assembled from the frame's
        // databases so the same panel drives the standalone overlay
        // (which has no FrameDataProvider).
        const auto* spellCastDb = dataProvider ? dataProvider->getSpellCastDatabase() : nullptr;
        const auto* emoteDb = dataProvider ? dataProvider->getEmoteDatabase() : nullptr;

        PhaseEditorData editorData;
        editorData.encounterId = CurrentEncounter::instance().getId();
        editorData.spellNames = dataProvider ? dataProvider->getSpellNameMap() : nullptr;
        editorData.ruleInputs.pullStart_ms = combatDb ? combatDb->getMinTimestamp() : 0;
        editorData.ruleInputs.pullEnd_ms = combatDb ? combatDb->getMaxTimestamp() : 0;
        if (spellCastDb) {
            editorData.ruleInputs.firstCastTime = [spellCastDb](uint32_t spellId) {
                return spellCastDb->firstCastTime(spellId);
            };
        }
        if (emoteDb) {
            editorData.ruleInputs.firstEmoteTime = [emoteDb](std::string_view text) {
                return emoteDb->firstEmoteTime(text);
            };
            for (const auto& e : emoteDb->getEmotes()) {
                editorData.emotes.push_back(
                    {e.timestamp_ms, e.source_name, e.text});
            }
        }
        // Cast rules in the main app come from the spell context menu,
        // so the editor's cast section stays empty here.

        phaseEditorPanel_->render(editorData);
        // The panel already persisted the edit; rebuild the meter
        // phase windows so the change shows up right away
        if (phaseEditorPanel_->consumeRulesChanged()) {
            rebuildPhases(dataProvider);
        }
    }

    if (settingsHub_) {
        settingsHub_->render();
    }

    SpellContextMenu::renderPopup();

    auto navRequest = SpellContextMenu::consumePendingNavigation();
    if (navRequest.target == SpellContextMenu::NavigationRequest::Target::SpellSettings) {
        if (navRequest.isHostile) {
            // An enemy's spell: Boss casts shown, from the band
            playbackBand_->openBossCastsShown();
        } else {
            // A player's spell: Spells, on their spec, that spell the cursor
            uint16_t specId = 0;
            if (!navRequest.actorGuid.empty() && colorGenerator_) specId = colorGenerator_->getSpecId(navRequest.actorGuid);
            openSpells(specId, navRequest.spellId);
        }
    } else if (navRequest.target == SpellContextMenu::NavigationRequest::Target::AutoAnnotations) {
        if (mapNotesPanel_) mapNotesPanel_->openNewRule(navRequest.spellId, {});
    }

    if (SpellContextMenu::hasPendingPhaseRequest()) {
        auto phaseRequest = SpellContextMenu::consumePhaseRequest();
        uint32_t encounterId = CurrentEncounter::instance().getId();
        if (encounterId != 0 && phaseRequest.spellId != 0) {
            if (phaseRequest.add) {
                PhaseSettings::instance().addRule(encounterId, phaseRequest.spellId);
            } else {
                PhaseSettings::instance().removeRule(encounterId, phaseRequest.spellId);
            }

            auto& cache = SettingsCache::instance();
            cache.get().phaseSettingsJson = PhaseSettings::instance().toJson();
            cache.markDirty();

            rebuildPhases(dataProvider);
        }
    }

    // A boss spell left off the band's boss lane, from its menu
    if (const uint32_t hidden = SpellContextMenu::consumeHideOnTimeline()) {
        if (bossTimerStrip_) {
            for (const EnemyCasts& enemy : bossTimerStrip_->enemies()) {
                for (const EnemyCasts::Spell& spell : enemy.spells) {
                    if (spell.spellId == hidden) bossTimerSettings_->casts.setShown(enemy.npcId, hidden, enemy.isBoss, false);
                }
            }
            bossTimerStrip_->markDirty();
        }
        saveSettings();
    }
}

BossTimerSettings& UIWindowManager::getBossTimerSettings() {
    return *bossTimerSettings_;
}

void UIWindowManager::setHostileCreatureSpells(const std::vector<HostileCreatureSpells>& creatureSpells) {
    // A new pull's enemies: the casts are read again. What shows is the
    // user's choices, which loading never writes.
    if (bossTimerStrip_) {
        bossTimerStrip_->setHostileCreatureSpells(creatureSpells);
    }
}
