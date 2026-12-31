#pragma once
#include <memory>
#include <string>
#include <optional>
#include <utility>
#include <vector>
#include <unordered_map>
#include "UI/UISettings.h"
#include "UI/ActorVisibilitySettings.h"
#include "UI/CameraSettings.h"
#include "UI/NameplateSettings.h"
#include "UI/FacingIndicatorSettings.h"
#include "UI/DebugSettings.h"
#include "UI/ContextMenus.h"
#include "UI/Panels/Settings/SettingsRows.h"
#include "Core/SnapshotSaveResult.h"
#include <string_view>

class PlaybackBand;
class UIHelpPanel;
class UIActorSelector;
class UIPlayerPanel;
class UIRaidFramePanel;
class UIEnemyGridPanel;
class UnitLookSheet;
class CustomShapeRegistry;
class UIActorBreakdownPanel;
class StoredBreakdownRoles;
struct ExtractedData;
class UIMeterPanel;  // Multi-instance meter (replaces Combat/Healing/DamageTaken/Unified)
class UIDeathRecapPanel;
class UIDeathsPanel;
class UIAvoidanceBreakdownPanel;
class UIAuraDebugPanel;
class UISpellsSheet;
class UIRaidCooldownPanel;
class UIPlayerBuffPanel;
class UIPlayerDebuffPanel;
class ActorAppearanceSettings;
class AuraDatabase;
class DeathDatabase;
class PlaybackController;
class ActorColorGenerator;
class Camera3D;
class SpellIconLoader;
class FrameDataProvider;
class SpellCastDatabase;
class SpellGCDDatabase;
class CombatDatabase;
class MapNotesPanel;
class BossTimerStrip;
class UIMobWeightPanel;
class UIPhaseEditorPanel;
class UISettingsHub;
class ActorAppearanceExporter;
class SpellAssignmentExporter;
class NameplateSettingsExporter;
class FacingIndicatorExporter;
class BossTimerExporter;
class UILayoutExporter;
class MobWeightsExporter;
struct BossTimerSettings;
struct InterpolatedPosition;
struct HostileCreatureSpells;

// Menu bar action results
enum class MenuAction {
    None,
    ChangeEncounter,
    ReturnToLandingPage,
    ExportSnapshot,
    PlayAlong,        // set up Play Along, on the selected player if one is
    StopPlayAlong
};

// Export snapshot request data
struct ExportSnapshotRequest {
    bool active = false;
    int32_t startTimeMs = 0;
    int32_t endTimeMs = 0;
};

// Manages UI window layout and panel orchestration
class UIWindowManager {
public:
    UIWindowManager();
    ~UIWindowManager();

    UIWindowManager(const UIWindowManager&) = delete;
    UIWindowManager& operator=(const UIWindowManager&) = delete;

    // Load/save UI settings
    void loadSettings();
    void saveSettings();

    // Accessors for settings
    ActorVisibilitySettings& getVisibilitySettings() { return visibilitySettings_; }
    const ActorVisibilitySettings& getVisibilitySettings() const { return visibilitySettings_; }
    CameraSettings& getCameraSettings() { return cameraSettings_; }

    // For the Tools menu's Play Along item: whether it is on, and who is
    // selected (empty for nobody)
    void setPlayAlongState(bool on, const std::string& selectedGuid) {
        playAlongOn_ = on;
        selectedGuid_ = selectedGuid;
    }
    const CameraSettings& getCameraSettings() const { return cameraSettings_; }
    NameplateSettings& getNameplateSettings() { return nameplateSettings_; }
    const NameplateSettings& getNameplateSettings() const { return nameplateSettings_; }
    FacingIndicatorSettings& getFacingIndicatorSettings() { return facingIndicatorSettings_; }
    const FacingIndicatorSettings& getFacingIndicatorSettings() const { return facingIndicatorSettings_; }
    DebugSettings& getDebugSettings() { return debugSettings_; }
    const DebugSettings& getDebugSettings() const { return debugSettings_; }
    UISettings& getUISettings() { return uiSettings_; }
    const UISettings& getUISettings() const { return uiSettings_; }
    ActorAppearanceSettings& getAppearanceSettings() { return *appearanceSettings_; }
    const ActorAppearanceSettings& getAppearanceSettings() const { return *appearanceSettings_; }
    std::shared_ptr<ActorAppearanceSettings> getAppearanceSettingsPtr() { return appearanceSettings_; }

    // Set dependencies
    void setPlaybackController(std::shared_ptr<PlaybackController> playback);
    void setColorGenerator(std::shared_ptr<ActorColorGenerator> colorGen);
    void setCamera(std::shared_ptr<Camera3D> camera);
    void setCustomShapeRegistry(CustomShapeRegistry* registry, const std::string& customModelsPath);

    // Load database references
    void loadDeathDatabase(const DeathDatabase* db);
    void loadAuraDatabase(const AuraDatabase* db);

    // Database accessors (for debug dumping)
    const AuraDatabase* getAuraDatabase() const { return auraDatabase_; }

    // Load health scaling data for mob size scaling
    void loadHealthScalingData(uint64_t avgPlayerHealth,
                               const std::unordered_map<std::string, uint64_t>& actorMaxHealth);

    // WCL actor id -> creature id (their GUIDs encode the actor id, not the
    // npc id). Lets baked model defaults resolve. Empty for real logs.
    void loadActorNpcIdMap(const std::unordered_map<int32_t, uint32_t>& actorIdToNpcId);

    // Render all UI panels
    void renderPanels(FrameDataProvider* dataProvider,
                      SpellIconLoader* spellIconLoader,
                      const SpellGCDDatabase* gcdDatabase,
                      uint32_t currentTime);

    // Scene only: no bar, panels or band (H)
    bool sceneOnly() const { return sceneOnly_; }
    void toggleSceneOnly() { sceneOnly_ = !sceneOnly_; }
    // Ctrl+1 to Ctrl+5: Meter 1, Raid frames, Deaths, Raid cooldowns, Selected player
    void toggleQuickPanel(int index);

    // Render menu bar (returns action if menu item was clicked)
    MenuAction renderMenuBar();

    // Get actor selector for external use
    UIActorSelector* getActorSelector() { return actorSelector_.get(); }
    const UIActorSelector* getActorSelector() const { return actorSelector_.get(); }

    // Get meter panel for target selection (Taken By view)
    UIMeterPanel* getMeterPanel1() { return meterPanel1_.get(); }
    UIMeterPanel* getMeterPanel2() { return meterPanel2_.get(); }
    UIMeterPanel* getMeterPanel3() { return meterPanel3_.get(); }
    // The breakdown a meter row opens
    UIActorBreakdownPanel* getBreakdownPanel() { return breakdownPanel_.get(); }

    // The pull the replay shows, for the breakdown's role suggestions
    void setExtractedData(const ExtractedData* data);

    // Get selected actor GUID
    std::optional<std::string> getSelectedActor() const;

    // Update known players list
    void updateKnownPlayers(const std::shared_ptr<ActorColorGenerator>& colorGen,
                            const std::unordered_map<std::string, std::string>& players);

    // Clear spell assignment cache (call when encounter changes)
    void clearSpellAssignmentCache();

    // Forgets the fight being unloaded: selection, meter targets, panel
    // caches, open breakdowns and the phase list. Saved settings and the
    // panel layout stay.
    void resetForNewReplay();
    // Another version of the same pull is about to be loaded over this one:
    // only what was worked out from the old one goes. The selection, the
    // panels and what they show stay.
    void pullChanged();

    // Map notes (owned by MapVisualizer, opened from the menus and drawn here)
    void setMapNotesPanel(MapNotesPanel* panel) { mapNotesPanel_ = panel; }

    // Boss timer accessors
    BossTimerSettings& getBossTimerSettings();
    BossTimerStrip* getBossTimerStrip() { return bossTimerStrip_.get(); }
    UIMobWeightPanel* getMobWeightPanel() { return mobWeightPanel_.get(); }

    // Initialize boss timer with pre-built hostile creature spell data
    // (uses same data as Auto Annotations - called after buildHostileCreatureSpells())
    void setHostileCreatureSpells(const std::vector<HostileCreatureSpells>& creatureSpells);

    // Help panel accessor (for keyboard shortcut toggle)
    UIHelpPanel* getHelpPanel() { return helpPanel_.get(); }

    // Settings hub accessor
    UISettingsHub* getSettingsHub() { return settingsHub_.get(); }

    // The Shape and colour sheet for a unit (from its menu, or Settings)
    void openUnitLook(const std::string& guid);

    // Spells, on a spec (0: the selected player's, else the pull's first)
    void openSpellAssignmentPanelForSpec(uint16_t specId);
    void openSpells(uint16_t specId, uint32_t spellId = 0);

    // A player's or enemy's menu, wherever it was opened: what the replay
    // knows about them, how the menu names them, and carrying out its rows
    ui::UnitFacts unitFacts(std::string_view guid) const;
    ui::UnitMenuSubject describeUnit(std::string_view guid) const;
    void runUnitAction(ui::UnitAction action, const std::string& guid);
    // The breakdown beside Meter 1, for a unit picked outside the meters
    void openBreakdownFor(const std::string& guid);

    // Saving a snapshot: the band picks the range, then the request goes to
    // MapVisualizer, which writes the file and hands the result back here
    void beginSnapshotPick();
    const ExportSnapshotRequest& getExportRequest() const { return exportRequest_; }
    void clearExportRequest() { exportRequest_.active = false; }
    void snapshotFinished(const SnapshotSaveResult& result);

#if AWOWLAB_UI_CAPTURE
    // Puts every panel back to how it was the first time this was called and
    // closes the dialogs, so each UI capture screen starts from one layout
    void resetForCapture();
    // The warnings strip at once, without waiting for the second it waits
    void showWarningsNow();
    // Folds the warnings strip into its count in the bar
    void foldWarnings();
    // Where the band draws its next boss cast
    std::optional<ImVec2> bossCastPointForCapture() const;
    // The death recap of the first player who died, as Watch their death
    // opens it; with no deaths in the pull, the recap saying so
    void openDeathRecapForCapture();
    // The deaths list with the first death's analysis window open
    void openDeathAnalysisForCapture();
    // The avoidance breakdown, which only the overlay opens, for the player
    // who avoided the most
    void openAvoidanceForCapture();
    // Spells' spec menu (1) or its first row's role menu (2)
    void openSpellsMenuForCapture(int which);
    // The Shape and colour sheet on the first player, or the first enemy
    void openUnitLookForCapture(bool enemy);
#endif

private:
#if AWOWLAB_UI_CAPTURE
    UISettings captureLayout_;
    CameraSettings captureCamera_;
    std::vector<bool> capturePanelsShown_;
    std::unique_ptr<UIAvoidanceBreakdownPanel> captureAvoidance_;
    bool captureAvoidancePending_ = false;
#endif

    // UI Panels
    std::unique_ptr<PlaybackBand> playbackBand_;
    // Log times the second and later phases start at, for the band
    std::vector<int32_t> phaseStarts_;
    std::unique_ptr<UIActorSelector> actorSelector_;
    std::unique_ptr<UIPlayerPanel> playerPanel_;
    std::unique_ptr<UIRaidFramePanel> raidFramePanel_;
    std::unique_ptr<UIEnemyGridPanel> enemyGridPanel_;
    std::unique_ptr<UnitLookSheet> unitLookSheet_;
    CustomShapeRegistry* customShapes_ = nullptr;
    std::string customModelsPath_;
    std::unique_ptr<UIActorBreakdownPanel> breakdownPanel_;
    std::unique_ptr<UIMeterPanel> meterPanel1_;  // Meter 1 (visible by default)
    std::unique_ptr<UIMeterPanel> meterPanel2_;  // Meter 2
    std::unique_ptr<UIMeterPanel> meterPanel3_;  // Meter 3
    std::unique_ptr<UIDeathRecapPanel> deathRecapPanel_;
    // The meter whose row opened the breakdown, and whose row it is; that
    // meter's time is the breakdown's, and its row shows the selection
    UIMeterPanel* breakdownOwner_ = nullptr;
    std::string breakdownGuid_;
    int breakdownView_ = -1;   // the owner's view when it opened, as its MeterViewType
    std::unique_ptr<StoredBreakdownRoles> breakdownRoles_;
    std::unique_ptr<UIDeathsPanel> deathsPanel_;
    std::unique_ptr<UIAuraDebugPanel> auraDebugPanel_;
    std::unique_ptr<UISpellsSheet> spellsSheet_;
    // Raid cooldowns: the one panel with tabs, and in Free its three groups
    // side by side
    std::unique_ptr<UIRaidCooldownPanel> raidCooldownPanel_;
    std::unique_ptr<UIRaidCooldownPanel> raidCooldownPanel1_;  // Major
    std::unique_ptr<UIRaidCooldownPanel> raidCooldownPanel2_;  // Minor
    std::unique_ptr<UIRaidCooldownPanel> raidCooldownPanel3_;  // Utility
    // The pull whose players' roles were suggested at load
    const ExtractedData* rolesPreparedFor_ = nullptr;
    std::unique_ptr<UIPlayerBuffPanel> playerBuffPanel_;
    std::unique_ptr<UIPlayerDebuffPanel> playerDebuffPanel_;
    std::unique_ptr<UIHelpPanel> helpPanel_;

    // Boss timer components
    std::unique_ptr<BossTimerStrip> bossTimerStrip_;
    std::unique_ptr<BossTimerSettings> bossTimerSettings_;

    // Settings hub
    std::unique_ptr<UISettingsHub> settingsHub_;

    // Mob weighting panel
    std::unique_ptr<UIMobWeightPanel> mobWeightPanel_;

    // Boss phase editor panel
    std::unique_ptr<UIPhaseEditorPanel> phaseEditorPanel_;

    // Database references
    const DeathDatabase* deathDatabase_;
    const AuraDatabase* auraDatabase_;

    // External panels (not owned)
    MapNotesPanel* mapNotesPanel_ = nullptr;
    // The pull whose boss abilities Map notes was given
    const ExtractedData* bossRolesFor_ = nullptr;

    // Dependencies
    std::shared_ptr<PlaybackController> playbackController_;
    std::shared_ptr<ActorColorGenerator> colorGenerator_;
    std::shared_ptr<Camera3D> camera3D_;

    // Settings
    ActorVisibilitySettings visibilitySettings_;
    CameraSettings cameraSettings_;
    NameplateSettings nameplateSettings_;
    FacingIndicatorSettings facingIndicatorSettings_;
    DebugSettings debugSettings_;
    UISettings uiSettings_;
    std::shared_ptr<ActorAppearanceSettings> appearanceSettings_;

    // Parse warnings: a strip under the bar a second after the first new
    // one, then a count in the bar once the strip is closed
    enum class WarningState { None, Waiting, Strip, Chip };
    WarningState warningState_ = WarningState::None;
    double warningSince_ = 0.0;
    struct WarningLine {
        std::string time;
        std::string categoryKey;
        std::string message;
        std::string logged;   // the line as the log file has it, for Copy all
    };
    std::vector<WarningLine> warnings_;
    size_t warningsSeen_ = 0;          // how many the strip or the count showed last
    double warningFlashAt_ = -10.0;    // when the count last grew
    void updateWarnings();
    void drawWarningDetails(float width);
    void clearWarnings();

    // The one strip under the bar: the reset question, else a snapshot's
    // result, else the warnings. Returns its height this frame.
    float drawStrip();
    std::optional<SnapshotSaveResult> snapshotResult_;
    double snapshotResultAt_ = 0.0;
    ExportSnapshotRequest lastSnapshotRange_;

    // Menu bar auto-hide: whether it was drawn last frame, its height then,
    // and whether one of its menus was open
    bool menuBarShown_ = true;
    float menuBarHeight_ = 0.0f;
    bool menuOpen_ = false;

    // Reset Layout asks first; once confirmed the reset runs at the start of
    // the next frame, before any window begins
    bool resetLayoutConfirmRequested_ = false;
    bool sceneOnly_ = false;
    // Reset layout asks in a strip under the bar
    bool resetAsking_ = false;
    void renderResetQuestion();
    // The panels whose open state is saved in UISettings::openPanels
    std::vector<std::pair<const char*, bool*>> rememberedPanels() const;
    bool layoutResetPending_ = false;

    ExportSnapshotRequest exportRequest_;

    // Helper functions
    // Default layout and visibility for the UISettings windows, and default
    // places for every other panel window
    void resetLayout();
    void registerSettingsExporters();

    // Rebuild the boss phase windows for the current encounter from
    // PhaseSettings rules (first casts, elapsed times, emotes) and
    // push them to all three meter panels. Called when an encounter
    // loads and after a phase rule is added or removed.
    void rebuildPhases(FrameDataProvider* dataProvider);

    // What is kept by the address of a pull's data. The next pull's can land
    // at the same one.
    void forgetPullAddresses();

    // Track when a new encounter (or a fresh pull) comes in so phases
    // are rebuilt exactly once per load
    uint32_t phaseEncounterId_ = 0;
    const SpellCastDatabase* phaseSpellCastDb_ = nullptr;

    // Settings export adapters (keep alive for duration of UIWindowManager)
    std::unique_ptr<ActorAppearanceExporter> actorAppearanceExporter_;
    std::unique_ptr<SpellAssignmentExporter> spellAssignmentExporter_;
    std::unique_ptr<NameplateSettingsExporter> nameplateSettingsExporter_;
    std::unique_ptr<FacingIndicatorExporter> facingIndicatorExporter_;
    std::unique_ptr<BossTimerExporter> bossTimerExporter_;
    std::unique_ptr<UILayoutExporter> uiLayoutExporter_;
    std::unique_ptr<MobWeightsExporter> mobWeightsExporter_;

    // What the Settings rows edit, and saving after a change there
    void fillSettingsContext(settings_ui::Context& context);

    // Sections of renderPanels()
    void renderFramePanels(FrameDataProvider* dataProvider, SpellIconLoader* spellIconLoader, uint32_t currentTime);
    void renderCombatPanels(FrameDataProvider* dataProvider, SpellIconLoader* spellIconLoader, uint32_t currentTime);
    void renderCooldownPanels(FrameDataProvider* dataProvider, SpellIconLoader* spellIconLoader,
                              const SpellGCDDatabase* gcdDatabase, uint32_t currentTime);
    void renderDebugPanels(FrameDataProvider* dataProvider, SpellIconLoader* spellIconLoader, uint32_t currentTime);
    void renderModalPanels(FrameDataProvider* dataProvider, SpellIconLoader* spellIconLoader, uint32_t currentTime);
    bool playAlongOn_ = false;
    // A meter row's "Play along as" item, carried out by the next bar
    bool playAlongRequested_ = false;
    std::string selectedGuid_;
};
