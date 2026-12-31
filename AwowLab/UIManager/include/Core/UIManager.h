#pragma once
#include "Core/WindowManager.h"
#include "Vulkan/Rendering/VulkanRenderer.h"
#include "Vulkan/Textures/VulkanTextureManager.h"
#include "UI/Panels/Navigation/UILandingPage.h"
#include <memory>
#include <vector>
#include <string>
#include <functional>
#include <unordered_map>
#include <unordered_set>
#include <cstdint>
#include "PlayAlong/UIPlayerSelector.h"

namespace progress { class ProgressScreen; }
class Camera3D;
namespace planner { class PlannerScreen; class PlanView; }
struct ActorEvent;
struct EncounterSegment;
struct CombatantInfoEvent;
struct MapChangeEvent;
struct DeathEvent;
struct ResurrectEvent;
struct ExtractedData;
struct Annotation;
struct AutoAnnotationTrigger;
struct CachedAnnotationEvent;

// Callback type for snapshot export requests
#include "Core/SnapshotSaveResult.h"

using ExportSnapshotCallback = std::function<SnapshotSaveResult(
    const ExtractedData* data,
    const std::vector<Annotation>& annotations,
    const std::vector<AutoAnnotationTrigger>& triggers,
    const std::vector<CachedAnnotationEvent>& cachedEvents,
    int32_t startTimeMs,
    int32_t endTimeMs
)>;
namespace ability_preview { class NoteEffects; }
class EventDatabase;
class SpellCastDatabase;
class ResourceDatabase;
class CombatDatabase;
class DeathDatabase;
class AuraDatabase;
class DispelDatabase;
class AvoidanceDatabase;
class EmoteDatabase;

namespace warcraftlogs {
    class WarcraftLogsSession;
    class ResponseCache;
}
class UIWarcraftLogsPanel;

class UIManager {
public:
    UIManager(int width, int height, const std::string& title);
    ~UIManager();

    UIManager(const UIManager&) = delete;
    UIManager& operator=(const UIManager&) = delete;

    // Initialize the UI system (GLFW + Vulkan)
    bool initialize();

    // Load event database for visualization
    void loadEventDatabase(const EventDatabase* db);

    // Load spell cast database for GCD history
    void loadSpellCastDatabase(const SpellCastDatabase* db);

    // Load spell GCD data from CSV file
    bool loadSpellGCDData(const std::string& csvPath);

    // Load resource database for health/power tracking
    void loadResourceDatabase(const ResourceDatabase* db);

    // Load combat database for damage/healing metrics
    void loadCombatDatabase(const CombatDatabase* db);

    // Load death database for unit death/resurrection tracking
    void loadDeathDatabase(const DeathDatabase* db);

    // Load aura database for buff/debuff tracking
    void loadAuraDatabase(const AuraDatabase* db);

    // Load dispel database for dispel/interrupt tracking
    void loadDispelDatabase(const DispelDatabase* db);

    // Load avoidance database for dodge/parry/block/miss tracking
    void loadAvoidanceDatabase(const AvoidanceDatabase* db);

    // Load emote database for boss phase rules
    void loadEmoteDatabase(const EmoteDatabase* db);

    // Load combatant info (spec IDs) for role-based rendering
    void loadCombatantInfo(const std::vector<CombatantInfoEvent>& combatantInfo);

    // Generate fallback colors for actors without COMBATANT_INFO (NPCs, pets, etc.)
    // Call after loadCombatantInfo() so player class colors are already set
    void generateFallbackColors();

    // Load map change events for worldmap floor textures
    void loadMapChangeEvents(const std::vector<MapChangeEvent>& mapChanges, uint32_t encounterId = 0);

    // Load spell name map for UI display
    void loadSpellNameMap(const std::unordered_map<uint32_t, std::string>& spellNameMap);

    // Load spell data (icon mappings) for a set of spell IDs (lazy loading)
    // Call this after parsing to load only the icons needed for this encounter
    void loadSpellDataForIds(const std::unordered_set<uint32_t>& spellIds);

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

    // Show encounter selector UI and wait for user selection
    // Returns true if a selection was made, false if canceled/closed
    bool showEncounterSelector(const std::vector<EncounterSegment>& encounters);

    // Show encounter selector with refresh support
    // refreshCallback is called when user clicks Refresh button, returns true if new content found
    // The callback should update encounters and re-pass them if new ones are found
    bool showEncounterSelectorWithRefresh(
        const std::vector<EncounterSegment>& encounters,
        size_t totalLines,
        size_t parsedBytes,
        size_t totalBytes,
        std::function<bool()> refreshCallback
    );

    // The combat log the next encounter selector is for, so it can name it
    // and show what the fight index knows of its pulls
    void setEncounterLogPath(const std::string& path) { encounterLogPath_ = path; }

    // Get the encounter selection result (call after showEncounterSelector returns true)
    size_t getSelectedEncounterIndex() const;

    // Update window title
    void setWindowTitle(const std::string& title);

    // Main render loop
    void run();


    // Ask which player to build a reference from. Runs before the fight's
    // events are fetched - the roster comes from report metadata, so
    // cancelling costs nothing.
    // Before an uncached fight downloads from WarcraftLogs: says what it
    // costs from the user's points and asks. True to download. Never asks
    // once the user ticked "Don't ask again".
    bool confirmPointsSpend(const std::string& fightName, int points);

    PlayAlong::PlayerSelection pickBenchmarkPlayer(
        const std::vector<PlayAlong::PlayerInfo>& players, const PlayAlong::PickContext& context = {});

    // Rule on what each of the reference's spells does. Runs after the events
    // are in and the profile is built. Neither step enters the replay:
    // preparing a reference needs events, not a 3D view.
    void runClassificationReview(
        uint16_t specId,
        const std::unordered_map<uint32_t, std::string>& spellNames);

    // Show the finished comparison. Runs on its own, without the replay:
    // the report card is the answer, and the replay is something the user
    // opens from it if they want to see a finding in context.
    void runBenchmarkReport();

    // The report card, kept open and refreshed as new pulls land.
    //
    // `onPoll` is called once per frame; whatever it returns is shown on the
    // card as a status line, so the user can tell a pull being read from
    // nothing happening. The card rebuilds from the session every frame, so
    // a callback that swaps in a newer comparison needs to do nothing else
    // for the numbers to move.
    //
    // Runs until the user dismisses the card or closes the window.
    // What the live watch is doing, for the strip over the card
    struct LiveWatchState {
        std::string status;
        bool reading = false;   // a pull is being read right now
    };
    void runLiveCompareReport(const std::function<LiveWatchState()>& onPoll);

    // Show what a freshly prepared reference contains. Returns true when the
    // user asked to change a ruling, so the caller can reopen the review and
    // re-cut before showing this again.
    bool runMentorPreview(const std::unordered_map<uint32_t, std::string>& spellNames);

    // The boss preview page, until the user goes back or closes the window
    void runBossPreview();

    // The progress report page, until the user picks a moment to watch; false
    // when they go back or close the window instead. The page is kept, so
    // coming back from the replay finds it as it was.
    bool runProgressReport(progress::ProgressScreen& screen);

    // The Fight Planner's page, until the user picks a plan to open; false
    // when they leave it, close the window, or another instance sends a file
    // (shouldLoadPendingFile)
    bool runPlannerPage(planner::PlannerScreen& screen);
    ability_preview::NoteEffects* enemyArt();      // how enemies look and what their casts do
    std::vector<uint16_t> roomsOf(uint32_t encounter) const;   // that there are floor pictures of

    // Moves the loaded replay to a time in the pull
    void showReplayAt(int32_t ms);

    // Run the three prepare steps - spell roles, phases, mob weights - and
    // return true when the user confirmed. All three shape what the extractor
    // produces, so they are settled before a reference is cut rather than
    // discovered afterwards in three different corners of the app.
    bool runPrepareWizard(uint16_t specId,
                          const std::string& playerName,
                          const std::unordered_map<uint32_t, std::string>& spellNames);

    // Get the underlying GLFW window (for single-instance window hook)
    void* getGlfwWindow() const;

    // Navigation control
    bool shouldReturnToEncounterSelector() const;
    bool shouldReturnToLandingPage() const;
    bool shouldRefreshEncounters() const;
    bool shouldLoadPendingFile() const;
    void resetNavigationFlags();
    void resetRefreshFlag();

    // Set callback to check for externally queued files (e.g., from another instance)
    // If callback returns true, the render loop will exit to allow loading the new file
    void setPendingFileChecker(std::function<bool()> checker);

    // Unload databases before switching encounters
    void unloadDatabases();

    // See MapVisualizer: what is loaded between these takes the place of the
    // pull on screen without anything else moving
    void beginSwap();
    void endSwap();
    bool canSwap() const;

    // See MapVisualizer: what is loaded is a plan, shown in the planner's view
    void setPlanView(planner::PlanView* view);
    void setSceneOverlay(std::function<void(Camera3D& camera, double seconds)> overlay);
    void goTo(double seconds);           // of the pull on the screen

    // Loads the Chinese, Japanese and Korean glyphs these need. Between frames.
    void loadLetters(const std::vector<std::string>& texts);

    // Called by run() before each picture, for a pull that can change while
    // it is on screen. Empty for none.
    void setFrameTask(std::function<void()> task) { frameTask_ = std::move(task); }

    // Get auto-annotation trigger manager for direct access (e.g., snapshot import)
    AutoAnnotationTriggerManager* getAutoAnnotationTriggerManager();
    // The hand-placed notes that came with a snapshot
    void showSnapshotNotes(const std::vector<Annotation>& notes);

    // What the last package or season-list action did. Lives here rather than
    // on the landing page because that is rebuilt every time the menu opens,
    // so a message set during an action would be gone before it was read.
    // What a tool run ended with, shown on the home page when it next opens
    void setLandingToolResult(const ToolResult& result) { landingToolResult_ = result; }


    // Something that went wrong opening a fight, shown across the top of the
    // home page the next time it shows
    void setLandingNotice(const std::string& message) { landingNotice_ = message; }
    // For another page to say it
    std::string takeLandingNotice() { return std::exchange(landingNotice_, {}); }

    // Show landing page and wait for user choice
    // Returns the user's choice (LocalFile, WarcraftLogs, CachedFight, or Exit)
    // responseCache: optional cache for browsing previously loaded WarcraftLogs fights
    // A failed WarcraftLogs load (awow::wclLoadFailure) reopens the report strip
    LandingPageResult showLandingPage(warcraftlogs::ResponseCache* responseCache = nullptr);

    // Show WarcraftLogs fight selector and wait for user selection
    // Returns the selected fight ID, or -1 if cancelled
    int32_t showFightSelector(warcraftlogs::WarcraftLogsSession* session);

    // Show a progress overlay while executing a long-running task
    // Renders the loading UI while the task runs
    // Returns true if the task completed successfully (not cancelled by window close)
    bool showLoadingOverlay(const std::string& title,
                           std::function<bool(std::function<void(const std::string&, float)>)> task);

    // Single-frame progress update (for use with existing progress callbacks)
    void renderProgressFrame(const std::string& message, float progress);


#if AWOWLAB_UI_CAPTURE
    // The UI capture mode draws its own frames instead of running the loops above
    VulkanRenderer* getRendererForCapture() { return vulkanRenderer.get(); }
#endif

private:
    std::string encounterLogPath_;
    // Textures behind awlui::Image, freed when the app closes
    std::unique_ptr<VulkanTextureManager> imageTextures_;
    std::vector<TextureHandle> images_;

    ToolResult landingToolResult_;
    // The step the next prepare wizard opens on, set when Check sends the
    // user back to fix something
    int prepareStartStep_ = 0;
    std::string landingNotice_;

    std::unique_ptr<WindowManager> windowManager;
    std::unique_ptr<VulkanRenderer> vulkanRenderer;

    // Encounter selection state
    size_t selectedEncounterIndex_;

    // External file checker callback
    std::function<bool()> pendingFileChecker_;
    bool pendingFileFlag_ = false;
    std::function<void()> frameTask_;
};
