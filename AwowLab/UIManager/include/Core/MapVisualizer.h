#pragma once
#include <array>
#include <vector>
#include <string>
#include <memory>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <utility>
#include <functional>
#include <vulkan/vulkan.h>
#include <imgui.h>
#include "Core/SnapshotSaveResult.h"
#include "UI/Replay/SubjectMenu.h"
#include "UI/WorldMapTextureManager.h"  // For MapWorldBounds

namespace ability_preview { class NoteEffects; }
class EventDatabase;
class SpellCastDatabase;
class SpellGCDDatabase;
class ResourceDatabase;
class CombatDatabase;
class DeathDatabase;
class AuraDatabase;
class DispelDatabase;
class AvoidanceDatabase;
class EmoteDatabase;
struct ActorEvent;
struct CombatantInfoEvent;
struct MapChangeEvent;
struct WindowState;
struct ExtractedData;

// Forward declarations for components
class FrameDataProvider;
class RenderingCoordinator;
class UIWindowManager;
class ActorColorGenerator;
class PlaybackController;
class Camera3D;
class ActorPositionInterpolator;
class CameraController;
class MouseRaycaster;
class AnnotationManager;
class VulkanTextureManager;
class AutoAnnotationTriggerManager;
class MapNotesPanel;
namespace planner { class PlanView; }
class MapChangeController;
class EncounterTextureManager;
struct HostileCreatureSpells;
struct Annotation;
struct AutoAnnotationTrigger;
struct CachedAnnotationEvent;
namespace PlayAlong {
class PlayAlongLayer;
class PlayAlongKeybindSettings;
class PlayAlongSetup;
}

// Callback type for snapshot export requests
using ExportSnapshotCallback = std::function<SnapshotSaveResult(
    const ExtractedData* data,
    const std::vector<Annotation>& annotations,
    const std::vector<AutoAnnotationTrigger>& triggers,
    const std::vector<CachedAnnotationEvent>& cachedEvents,
    int32_t startTimeMs,
    int32_t endTimeMs
)>;

class MapVisualizer {
public:
    MapVisualizer();
    ~MapVisualizer();

    MapVisualizer(const MapVisualizer&) = delete;
    MapVisualizer& operator=(const MapVisualizer&) = delete;

    // Initialize 3D rendering
    bool initialize3D(VkDevice device, VkPhysicalDevice physicalDevice, VkRenderPass renderPass,
                      VkQueue graphicsQueue, VkCommandPool commandPool, bool srgbTarget);

    // Initialize spell icon loader
    bool initializeSpellIcons(VkDevice device, VkPhysicalDevice physicalDevice,
                              VkQueue graphicsQueue, VkCommandPool commandPool,
                              VkDescriptorPool descriptorPool);

    // Cleanup 3D resources
    void cleanup3D(VkDevice device);

    // Closes the encounter art file the notes play from, so it can be replaced
    void letGoOfEffectArt();

    // Load event database reference
    void loadEventDatabase(const EventDatabase* db);

    // Load spell cast database reference
    void loadSpellCastDatabase(const SpellCastDatabase* db);

    // Load spell GCD data from CSV file
    bool loadSpellGCDData(const std::string& csvPath);

    // Load resource database reference (health/power tracking)
    void loadResourceDatabase(const ResourceDatabase* db);

    // Load combat database reference (damage/healing metrics)
    void loadCombatDatabase(const CombatDatabase* db);

    // Load death database reference (death/resurrection tracking)
    void loadDeathDatabase(const DeathDatabase* db);

    // Load aura database reference (buff/debuff tracking)
    void loadAuraDatabase(const AuraDatabase* db);

    // Load dispel database reference (dispel/interrupt tracking)
    void loadDispelDatabase(const DispelDatabase* db);

    // Load avoidance database reference (dodge/parry/block/miss tracking)
    void loadAvoidanceDatabase(const AvoidanceDatabase* db);

    // Load emote database reference (boss emote lines for phase rules)
    void loadEmoteDatabase(const EmoteDatabase* db);

    // Load combatant info (spec IDs) for role-based rendering
    void loadCombatantInfo(const std::vector<CombatantInfoEvent>& combatantInfo);

    // Generate fallback colors for actors without COMBATANT_INFO (NPCs, pets, etc.)
    // Call after loadCombatantInfo() so player class colors are already set
    void generateFallbackColors();

    // Load map change events for worldmap floor textures
    // encounterId: optional encounter ID for encounter-specific texture loading (0 = use mapId-based)
    void loadMapChangeEvents(const std::vector<MapChangeEvent>& mapChanges, uint32_t encounterId = 0);

    // Load spell name map for UI display
    void loadSpellNameMap(const std::unordered_map<uint32_t, std::string>& spellNameMap);

    // Load GUID to name map for resolving pet/guardian names
    void loadGuidToNameMap(const std::unordered_map<std::string, std::string>& guidToNameMap);
    // WCL actor id -> creature id (their GUIDs encode the actor id, not the
    // npc id). Empty for real combat logs.
    void loadActorNpcIdMap(const std::unordered_map<int32_t, uint32_t>& actorIdToNpcId);

    // Load health scaling data for mob size scaling
    void loadHealthScalingData(uint64_t avgPlayerHealth,
                               const std::unordered_map<std::string, uint64_t>& actorMaxHealth);

    // Store ExtractedData reference for snapshot export
    void setExtractedData(const ExtractedData* data);

    // Set callback for snapshot export requests
    void setExportCallback(ExportSnapshotCallback callback);

    // Render the ImGui UI
    void render();

    // Render the 3D scene
    void render3D(VkDevice device, VkCommandBuffer commandBuffer, VkExtent2D extent);

    // Timeline control (delegates to PlaybackController)
    // Supports negative timestamps for pre-encounter events
    void setTimeRange(int32_t start_ms, int32_t end_ms);
    void setCurrentTime(int32_t time_ms);
    int32_t getCurrentTime() const;
    int32_t getMaxTime() const;

    // Playback controls (delegates to PlaybackController)
    void play();
    void pause();
    void togglePlayPause();
    bool isPlaybackActive() const;
    void setPlaybackSpeed(float speed);

    // Navigation control
    bool shouldReturnToEncounterSelector() const;
    bool shouldReturnToLandingPage() const;
    bool shouldRefreshEncounters() const;
    void resetNavigationFlags();
    void resetRefreshFlag();

    // Unload databases before switching encounters
    void unloadDatabases();

    // Everything loaded between these two is another version of the pull on
    // screen, in the same room: a plan that was changed. The camera, the
    // clock, the models, the floor, the placed notes, the selection and the
    // open panels stay. The old version has to live until endSwap().
    void beginSwap();
    void endSwap();
    // Not while Play Along or its setup is on: they hold the pull's casts
    bool canSwap() const { return !playAlong_ && !playAlongSetup_; }

    // Shows the pull, which is a plan's, in the planner's view instead of the
    // replay's: its bar, map and timeline, and its own camera. Null puts the
    // replay's back. Leaving by the view's trail sets the navigation flags:
    // the landing page for Home, the encounter selector for one step back.
    void setPlanView(planner::PlanView* view);
    void goTo(double seconds);           // of the pull
    // Drawn over the scene, under the panels, at so many seconds of the pull
    using SceneOverlay = std::function<void(Camera3D& camera, double seconds)>;
    void setSceneOverlay(SceneOverlay overlay) { sceneOverlay_ = std::move(overlay); }

    // The open plan being saved as a video, for VulkanRenderer: how big, or nothing when none is
    std::optional<VkExtent2D> filmSize() const;
    enum class FilmPicture : uint8_t { None, Soon, Unkept, Keep };   // Unkept: only to get things going
    FilmPicture nextFilmPicture();       // goes to its moment
    void drawFilmScene(VkDevice device, VkCommandBuffer cmd, VkExtent2D extent);
    void drawOverFilm(ImDrawList* draw, ImVec2 size);
    void takeFilmPicture(const uint8_t* pixels, bool bgra);
    void showFilmPicture(ImTextureID picture);
    void filmFailed();

    // A boss's floor from above, for a page to draw: its picture, north up,
    // and the world coordinates of its edges. Null picture without one.
    std::pair<void*, MapWorldBounds> floorOf(uint32_t encounterId);
    // The rooms of a fight there are floor pictures of, from 1
    std::vector<uint16_t> roomsOf(uint32_t encounterId) const;
    ability_preview::NoteEffects& enemyArt();

    // Play Along over this pull as the given player. Opens at 0:00, paused,
    // and stops at the end rather than looping. Esc and a yes go back to
    // the plain replay.
    void startPlayAlong(const std::string& playerGuid, const std::string& playerName,
                        const PlayAlong::PlayAlongKeybindSettings& keybinds);
    void stopPlayAlong();
    bool isPlayingAlong() const { return playAlong_ != nullptr; }

    // Play Along's setup (pick a player, then keys), drawn in place of the
    // replay's view; backing out returns to the replay. `self` starts under
    // the cursor; with `startWith` (a GUID) it opens on that player's keys.
    // False when the pull has no players.
    bool openPlayAlongSetup(const std::string& self, const std::string& where, const std::string& startWith = {});
    bool isSettingUpPlayAlong() const { return playAlongSetup_ != nullptr; }

    // Get spell icon loader for external use (e.g., PlayAlong mode)
    class SpellIconLoader* getSpellIconLoader();

    // Get auto-annotation trigger manager for direct access (e.g., snapshot import)
    AutoAnnotationTriggerManager* getAutoAnnotationTriggerManager();
    void showSnapshotNotes(const std::vector<Annotation>& notes);

    // Process deferred texture deletions - call once per frame
    void processTextureCleanup();

    UIWindowManager* getWindowManager() { return uiWindowManager_.get(); }

#if AWOWLAB_UI_CAPTURE
    PlaybackController* getPlaybackController() { return playbackController_.get(); }

    // Closes the map's own menus and panels and puts the window manager's
    // panels back the way they were the first time this was called
    void resetForCapture();

    // Where a player is drawn on screen, the first by GUID that is in view
    std::optional<ImVec2> playerScreenPosition() const;

    // Puts a selected circle under that player, for screens that need an
    // annotation picked. The next reset removes it.
    void addAnnotationForCapture();
    // A circle or a star marker on the ground under a screen point
    void addNoteAtForCapture(ImVec2 screenPos, bool marker);
    // The menu of the note just added, at its spot, as a right-click on it opens it
    void openNoteMenuForCapture(ImVec2 screenPos);
    void openPendingNoteMenuForCapture();
    // Points the camera at the player playerScreenPosition picks, when none is in view
    void lookAtPlayersForCapture();
    void standOverForCapture(float x, float y, float distance);
    // Moves the camera around what it looks at, following stays as it is.
    void moveCameraForCapture(float distance, float turn, float tilt);
    // Puts the camera at an exact place and stops following
    void filmCameraForCapture(float x, float y, float distance, float turn, float tilt);
    // While set, a playing pull stands at this time instead of following the clock
    void holdTimeForCapture(std::optional<int32_t> ms) { heldTimeForCapture_ = ms; }
    // One frame of Play Along being filmed; where the clone stands, if it's on
    std::optional<std::pair<float, float>> followPlayAlongForCapture();
    std::vector<std::pair<int32_t, int>> playAlongCastsForCapture() const;
    std::optional<std::array<float, 5>> playAlongSpotForCapture();
    Camera3D* cameraForCapture() { return camera3D_.get(); }
    MapNotesPanel* mapNotesForCapture() { return mapNotesPanel_.get(); }
    // A shipped rules file (data/triggers/<name>.json) in place of the pull's
    // rules, as a fight with them would load it. The next reset puts them back.
    void loadShippedRulesForCapture(const std::string& encounterName);
#endif

private:
#if AWOWLAB_UI_CAPTURE
    std::shared_ptr<Camera3D> cameraForCapture_;
    std::optional<int32_t> heldTimeForCapture_;
    uint64_t captureAnnotationId_ = 0;
    // The pull's rules as they were before the first screen, put back before each
    std::optional<std::string> captureRules_;
    // A note's menu to open on the next frame: menus open inside a frame
    std::optional<ImVec2> captureNoteMenuAt_;
#endif

    // Core subsystems
    std::unique_ptr<FrameDataProvider> frameDataProvider_;
    std::unique_ptr<RenderingCoordinator> renderingCoordinator_;
    std::unique_ptr<UIWindowManager> uiWindowManager_;

    // Shared components
    std::shared_ptr<ActorColorGenerator> colorGenerator_;
    std::shared_ptr<PlaybackController> playbackController_;
    std::shared_ptr<Camera3D> camera3D_;
    std::shared_ptr<ActorPositionInterpolator> positionInterpolator_;
    std::shared_ptr<CameraController> cameraController_;
    std::unique_ptr<MouseRaycaster> mouseRaycaster_;

    // Spell GCD database (owned)
    std::unique_ptr<SpellGCDDatabase> spellGCDDatabase_;

    // Annotation system
    std::unique_ptr<AnnotationManager> annotationManager_;
    // What the replay's right-click menu reaches: the notes, the units, the panels
    replay::SubjectMenuOwners subjectOwners_;
    std::unique_ptr<MapNotesPanel> mapNotesPanel_;

    // Auto-annotation system
    std::unique_ptr<AutoAnnotationTriggerManager> autoAnnotationTriggerManager_;
    // Automatic notes were drawn last frame (Map notes can hide them all)
    bool automaticDrawn_ = true;
    std::vector<HostileCreatureSpells> hostileCreatureSpells_;

    // Play Along, while it's on, and the camera as it was before
    std::unique_ptr<PlayAlong::PlayAlongLayer> playAlong_;
    std::unique_ptr<PlayAlong::PlayAlongSetup> playAlongSetup_;
    // The pull's players and their specs, from COMBATANT_INFO, for the setup
    std::vector<std::pair<std::string, uint16_t>> combatants_;
    planner::PlanView* planView_ = nullptr;
    SceneOverlay sceneOverlay_;
    bool drawingFilm_ = false;
    void followTime();
    struct CameraBefore {
        float yaw = 0.0f, pitch = 0.0f, distance = 0.0f, height = 0.0f;
        bool chase = false;
        bool orthographic = false;
    } cameraBeforePlayAlong_;

    // Map change controller (handles map switching with anti-flicker)
    std::unique_ptr<MapChangeController> mapChangeController_;

    // Encounter texture manager (handles per-encounter floor textures)
    std::unique_ptr<EncounterTextureManager> encounterTextureManager_;

    // Texture manager for custom model (MTL) textures. The shape registry
    // owns it too; kept here so its deletion queue gets drained each frame.
    std::shared_ptr<VulkanTextureManager> customModelTextureManager_;

    // Right-click tracking for context menu vs camera rotation
    ImVec2 rightClickStartPos_;
    bool rightClickStarted_ = false;
    static constexpr float CLICK_VS_DRAG_THRESHOLD = 5.0f;

    // Left-click tracking for actor selection vs camera panning
    ImVec2 leftClickStartPos_;
    bool leftClickStarted_ = false;

    // Cached extent from render3D for use in render()
    VkExtent2D cachedExtent_ = {0, 0};

    // Frame timing for playback
    double lastFrameTime_;
    bool swapping_ = false;

    // Navigation flags
    bool shouldReturnToEncounterSelector_;
    bool shouldReturnToLandingPage_;
    bool shouldRefreshEncounters_;

    // Spell name map for UI display (stored here for lifetime management)
    std::unordered_map<uint32_t, std::string> spellNameMap_;

    // GUID to name map for resolving pet/guardian names (stored here for lifetime management)
    std::unordered_map<std::string, std::string> guidToNameMap_;

    // ExtractedData reference for snapshot export (non-owning, must outlive this object)
    const ExtractedData* extractedData_ = nullptr;

    // Export callback for snapshot requests
    ExportSnapshotCallback exportCallback_;

    // Helper functions
    void handleCameraInput();
    void renderAnnotationPanels();
    void handleMouseInput();
    void handleKeyboardShortcuts();
    void selectActorAt(const ImVec2& screenPos);
    // The right-click menu for what is under the mouse: a unit, a note, or the ground
    void openAnnotationMenuAt(const ImVec2& screenPos);
    void setUpSubjectMenu();
    // The subject of an open menu opened on the scene, drawn held
    void drawHeldSubject();
    std::optional<ImVec2> worldToScreenPoint(float worldX, float worldY) const;
    void renderMinimapWindow();
    void updateMinimapBounds();
    void centerCameraOnEncounter();
    std::string getSelectedActorGuid() const;
    // Nearest actor whose screen position is within the pick radius. With
    // renderedActorsOnly, actors hidden by the visibility settings are skipped.
    std::optional<std::string> findNearestActorAtScreenPos(const ImVec2& screenPos,
                                                           bool renderedActorsOnly,
                                                           float maxDistance = 100.0f) const;

    // Build hostile creature spells from databases (for auto-annotation config)
    void buildHostileCreatureSpells();
};
