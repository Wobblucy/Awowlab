#pragma once
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <algorithm>
#include "CombatDatabase.h"
#include "DispelDatabase.h"
#include "AuraDatabase.h"
#include "AvoidanceDatabase.h"
#include "AbsorbDatabase.h"
#include "Core/MeterTypes.h"
#include "Core/MobWeightSettings.h"
#include "UI/SpellGroupSettings.h"

class ActorColorGenerator;
namespace awow { class ISpellIconRenderer; }
class DeathDatabase;
class ResourceDatabase;
struct DeathEvent;

// Meter view types - what metric to display
enum class MeterViewType {
    DamageDealt,           // DPS
    HealingDone,           // HPS
    DamageTaken,           // DTPS (damage taken by actor)
    DamageTakenByAbility,  // Damage taken grouped by source ability
    DamageTakenBy,         // Damage dealt TO selected target, grouped by source actor
    Dispels,               // Dispels only
    Interrupts,            // Interrupts only
    // New meter types
    Overhealing,           // Wasted healing (overheal amount)
    HealingTaken,          // Healing received by actor
    FriendlyFire,          // Damage dealt to friendly targets
    CCBreaks,              // Crowd control breaks
    Deaths,                // Death count by actor
    Avoidance,             // Dodge/parry/block/miss stats
    Absorbs,               // Damage prevented by shields
    EnemyDamage,           // Damage dealt by hostile actors (bosses/adds)
    EnemyHealing           // Healing cast by hostile actors
};

// Whether a view's rows are players or enemies with a spell breakdown behind them
bool opensBreakdown(MeterViewType view);

// The breakdown a row of that view opens
CombatMetricType breakdownMetricFor(MeterViewType view);

// Time range mode
enum class MeterTimeMode {
    Cumulative,       // From encounter start to current playback time ("Up to now")
    FullEncounter     // Full encounter totals ("Whole pull")
};

// One row of the meter, built when the figures refresh (once a second) so
// drawing a frame formats nothing
struct MeterLine {
    std::string guid;          // the actor; for an enemy type, one of its spawns
    uint32_t spellId = 0;      // rows that are spells (Damage taken by spell)
    std::string name;          // without the realm
    std::string fullName;      // "Name-Realm", for the tooltip
    std::string realm;
    std::string spec;          // "Retribution Paladin", players only
    std::string specName;      // "Retribution", for the row's menu
    ImVec4 colour = ImVec4(1, 1, 1, 1);   // class colour, for the tooltip and the menu
    ImU32 barColour = 0;
    double value = 0.0;
    char figures[3][16] = {};
    std::string list;          // utility views: what was dispelled, kicked or broken, one per line
    bool isPlayer = false;
    bool isEnemy = false;
};

// What a row's menu asked for; the window manager carries it out
struct MeterRowRequest {
    enum class Kind { Select, Follow, PlayAlong, WatchDeath, Appearance };
    Kind kind = Kind::Select;
    std::string guid;
};

// One phase window of the current pull. UIWindowManager builds these
// from the encounter's phase rules (first cast of a marked boss spell
// starts a new phase) and pushes the same list to every meter panel;
// the panel offers them in its time menu.
struct MeterPhase {
    std::string label;      // "P1", "P2" or a user-provided name
    int32_t start_ms = 0;
    int32_t end_ms = 0;
};

// Panel configuration
struct MeterPanelConfig {
    MeterViewType view_type = MeterViewType::DamageDealt;
    MeterTimeMode time_mode = MeterTimeMode::Cumulative;
    bool show_percent = true;
    bool show_amount_per_second = true;
    float bar_height = 20.0f;
    float bar_spacing = 2.0f;
};

// Multi-instance meter panel (replaces separate damage/healing/taken meters)
// Each instance (1, 2, 3) can be configured to show different views
class UIMeterPanel {
public:
    // Constructor takes instance ID (1, 2, or 3) for unique window identification
    explicit UIMeterPanel(int instanceId);
    ~UIMeterPanel() = default;

    // Render the panel (creates its own ImGui window)
    // Returns true if window is still open
    bool render(
        const CombatDatabase* combatDb,
        const DispelDatabase* dispelDb,
        const std::shared_ptr<ActorColorGenerator>& colorGen,
        const std::unordered_map<std::string_view, std::string_view>& guidToName,
        uint32_t currentTime_ms,
        awow::ISpellIconRenderer* iconLoader = nullptr,
        const std::unordered_map<std::string, std::string>* combatGuidToName = nullptr,
        const DeathDatabase* deathDb = nullptr,
        const ResourceDatabase* resourceDb = nullptr,
        const AuraDatabase* auraDb = nullptr,
        const AvoidanceDatabase* avoidanceDb = nullptr
    );

    // The same ledger inside the overlay's own window, in the room left at the cursor
    // filterStartTime_ms: If non-zero, overrides database min timestamp for encounter filtering
    // filterEndTime_ms: If non-zero, overrides database max timestamp for segment filtering
    // spellNameFallback: overlay-mode name lookup keyed by spell ID.
    // LiveLogSession populates this from the combat log's own spell-name
    // field so drill-downs show real names without a SpellDataTable
    // binary loaded. Pass nullptr in the main-app path.
    void renderEmbeddedContent(
        const CombatDatabase* combatDb,
        const DispelDatabase* dispelDb,
        const std::shared_ptr<ActorColorGenerator>& colorGen,
        const std::unordered_map<std::string_view, std::string_view>& guidToName,
        uint32_t currentTime_ms,
        awow::ISpellIconRenderer* iconLoader = nullptr,
        const std::unordered_map<std::string, std::string>* combatGuidToName = nullptr,
        const DeathDatabase* deathDb = nullptr,
        const ResourceDatabase* resourceDb = nullptr,
        const AuraDatabase* auraDb = nullptr,
        const AbsorbDatabase* absorbDb = nullptr,
        const AvoidanceDatabase* avoidanceDb = nullptr,
        int32_t filterStartTime_ms = 0,
        int32_t filterEndTime_ms = 0,
        const std::unordered_map<uint32_t, std::string>* spellNameFallback = nullptr
    );

    // Window visibility
    bool isVisible() const { return visible_; }
    void setVisible(bool visible) { visible_ = visible; }
    void toggleVisible() { visible_ = !visible_; }
    bool* getVisiblePtr() { return &visible_; }

    // Instance identification
    int getInstanceId() const { return instanceId_; }

    // Get clicked actor GUID (for selection integration)
    std::optional<std::string> getClickedActor() const { return clickedActor_; }
    void clearClickedActor() { clickedActor_ = std::nullopt; }

    // Get breakdown request (for opening detailed breakdown panel)
    std::optional<ui::BreakdownRequest> getBreakdownRequest() const { return breakdownRequest_; }
    void clearBreakdownRequest() { breakdownRequest_ = std::nullopt; }

    // Raise a breakdown request for a specific actor. The enemy-damage
    // view uses this so clicking an enemy opens that enemy's own damage
    // breakdown, the same panel a player row opens.
    void requestActorBreakdown(const std::string& guid, const ActorCombatStats& stats,
                               uint32_t duration_ms) {
        breakdownRequest_ = ui::BreakdownRequest{guid, stats, duration_ms};
    }

    // What the meter shows now, for the breakdown it opened: the window its
    // figures cover (log time), the pull, and its time's name
    int32_t shownFromMs() const { return std::max(cachedWindowStart_ms_, 0); }
    int32_t shownToMs() const { return std::max(cachedWindowEnd_ms_, 0); }
    int32_t pullStartMs() const { return pullStart_ms_; }
    // For data that holds more than the pull shown (the overlay's live view):
    // where that pull starts. -1: at the first event.
    void setPullStart(int32_t ms) { givenPullStart_ms_ = ms; }
    int32_t pullEndMs() const { return pullEnd_ms_; }
    bool showsUpToNow() const { return selectedPhase_ < 0 && config_.time_mode == MeterTimeMode::Cumulative; }
    const char* timeLabel() const;
    // The key of a view's name ("meter.view.damage_done")
    static const char* viewNameKey(MeterViewType view);
    // Damage done and Healing done leave out the spells the user left out
    bool leavesOutSpells() const {
        return config_.view_type == MeterViewType::DamageDealt || config_.view_type == MeterViewType::HealingDone;
    }
    // Switches this meter to the whole pull (the empty breakdown's link)
    void showWholePull() { chooseTime(MeterTimeMode::FullEncounter, -1); }

    // Where the meter is, and the row of its open breakdown when it showed
    // this frame, for the breakdown's pointer
    const char* layoutKey() const { return layoutKey_.c_str(); }
    float frameLeft() const { return frameLeft_; }
    bool shownRowVisible() const { return shownRowVisible_; }
    float shownRowMidY() const { return shownRowMidY_; }

    // Access configuration
    MeterPanelConfig& getConfig() { return config_; }
    const MeterPanelConfig& getConfig() const { return config_; }

    // The view and time this instance opens with: Meter 1 Damage done,
    // Meter 2 Healing done, Meter 3 Damage taken, all Up to now
    static MeterViewType defaultView(int instanceId);
    void restoreDefaults();

    // The player whose breakdown this meter opened, while it is open (empty
    // otherwise). The window manager sets it each frame; the row gets the
    // selection edge.
    void setBreakdownShown(const std::string& guid) { breakdownShownGuid_ = guid; }
    // True once after the open breakdown's row was clicked again, or Esc
    bool consumeBreakdownClose() {
        bool requested = breakdownCloseRequested_;
        breakdownCloseRequested_ = false;
        return requested;
    }
    std::optional<MeterRowRequest> consumeRowRequest() {
        auto request = std::move(rowRequest_);
        rowRequest_.reset();
        return request;
    }
    // True once after the mob weights link or menu item was clicked
    bool consumeMobWeightsRequest() {
        bool requested = mobWeightsRequested_;
        mobWeightsRequested_ = false;
        return requested;
    }

    // Target selection for "Taken By" view. The drill-down covers every
    // spawn of the target's enemy type, so we remember the npc id alongside
    // the representative guid. An external click (enemy grid, map) selects
    // one specific mob; resolving its npc id here keeps that consistent with
    // the picker so those clicks group the whole type too. A guid with no
    // npc id (npcIdFromGuid returns 0) means "just this one target".
    void setSelectedTarget(const std::string& target_guid) {
        selectedTargetGuid_ = target_guid;
        selectedTargetNpcId_ = MobWeightSettings::npcIdFromGuid(target_guid);
        // The cached figures are for the last target, or the picker
        cachedCombatStats_.clear();
    }
    const std::string& getSelectedTarget() const { return selectedTargetGuid_; }
    uint32_t getSelectedTargetNpcId() const { return selectedTargetNpcId_; }
    void clearSelectedTarget() {
        selectedTargetGuid_.clear();
        selectedTargetNpcId_ = 0;
        cachedCombatStats_.clear();
        cachedEnemyTypes_.clear();
    }

    // Drops the target, the rows and any pending clicks
    // and feedback, so the next fight (or UI capture screen) sees the meter
    // as it first opens. Saved choices like the view and time mode stay.
    void resetForNewFight() {
        clickedActor_.reset();
        breakdownRequest_.reset();
        clearSelectedTarget();
        dropFigures();
        cursorRow_ = -1;
        menuGuid_.clear();
        menuSpellId_ = 0;
        breakdownShownGuid_.clear();
        rowRequest_.reset();
        tooltipGuid_.clear();
    }

    // Another version of the same pull: the figures are worked out again, and
    // what is picked stays
    void pullChanged() { dropFigures(); }

    // Replace the phase list for the current pull. Resets the phase
    // selection and clears any phase time filter that was active.
    void setPhases(std::vector<MeterPhase> phases);

    // Show the phase selector + editor button in the embedded
    // (overlay) path. The overlay flips this per segment: phases only
    // make sense on boss pulls, so it stays hidden for trash/unknown
    // segments. The windowed path always shows the controls.
    void setShowPhaseControls(bool show) { showPhaseControls_ = show; }
    bool getShowPhaseControls() const { return showPhaseControls_; }

    // The overlay draws the phase controls in its own header row, so it
    // sets this to keep the meter body from drawing a second copy.
    void setPhaseControlsExternal(bool external) { phaseControlsExternal_ = external; }

    // True once after Edit phases in the time menu was
    // clicked; the owner polls this to open the phase editor panel
    bool consumePhaseEditorRequest() {
        bool requested = phaseEditorRequested_;
        phaseEditorRequested_ = false;
        return requested;
    }

    // Force the next frame to re-aggregate from the database. The views
    // cache their ranked stats and only refresh on their own triggers
    // (scrub, filter, view switch, a periodic tick). A mob-weight edit
    // and new data behind the same view aren't among them, so the owner calls
    // this after changing weights
    // so the discounted numbers show immediately instead of on the next
    // periodic refresh. No reparse - the records are unchanged, only the
    // query-time aggregation re-runs.
    void invalidateStatsCache() { dropFigures(); }

    // The overlay draws the phase "+" button and selector in its own top
    // header row (next to the mob-weight button) rather than inside the
    // meter body. These let it drive the same state the embedded controls
    // use. requestPhaseEditor() opens the editor; hasPhases()/phaseCount()
    // and get/setSelectedPhase() run the selector. selectPhase(-1) means
    // "all phases". The windowed app keeps drawing the controls inline.
    void requestPhaseEditor() { phaseEditorRequested_ = true; }
    bool hasPhases() const { return !phases_.empty(); }
    int phaseCount() const { return static_cast<int>(phases_.size()); }
    const char* phaseLabel(int index) const {
        return (index >= 0 && index < static_cast<int>(phases_.size()))
                   ? phases_[index].label.c_str() : "";
    }
    int getSelectedPhase() const { return selectedPhase_; }
    void selectPhase(int index) {
        if (index < 0 || index >= static_cast<int>(phases_.size())) {
            selectedPhase_ = -1;
            filterStartTime_ms_ = 0;
            filterEndTime_ms_ = 0;
            return;
        }
        selectedPhase_ = index;
        const auto& phase = phases_[index];
        filterStartTime_ms_ = (phase.start_ms > 0) ? phase.start_ms : 1;
        filterEndTime_ms_ = phase.end_ms;
    }

private:
    int instanceId_;
    std::string windowTitle_;   // "Meter 1", "Meter 2", etc.
    std::string layoutKey_;     // "meter1"
    float frameLeft_ = 0.0f;
    bool shownRowVisible_ = false;
    float shownRowMidY_ = 0.0f;

    bool visible_ = false;
    MeterPanelConfig config_;
    std::optional<std::string> clickedActor_;
    std::optional<ui::BreakdownRequest> breakdownRequest_;
    std::string selectedTargetGuid_;  // Selected target (representative guid) for "Taken By" view
    uint32_t selectedTargetNpcId_ = 0;  // Enemy-type group of the selected target (0 = single mob)
    spell_grouping::SpellGroupSettings spellGroupSettings_;  // For blacklist filtering

    // Throttling: only refresh stats once per second (reduces CPU load)
    static constexpr float REFRESH_INTERVAL_MS = 1000.0f;
    uint32_t lastRefreshTime_ms_ = 0;
    uint32_t lastPlaybackTime_ms_ = 0;

    // Encounter/segment filtering: if non-zero, overrides database timestamps
    int32_t filterStartTime_ms_ = 0;
    int32_t filterEndTime_ms_ = 0;
    int32_t cachedFilterStartTime_ms_ = 0;  // Track changes to filter for cache invalidation
    int32_t cachedFilterEndTime_ms_ = 0;

    // Boss phase filter: phases for the current pull, plus which one is
    // selected (-1 = all phases). Selecting a phase drives the same
    // filterStartTime_ms_/filterEndTime_ms_ window the segment filter uses.
    std::vector<MeterPhase> phases_;
    int selectedPhase_ = -1;

    // Embedded-path visibility for the phase selector + editor button
    // (see setShowPhaseControls)
    bool showPhaseControls_ = false;

    // When set, the meter body skips its own phase controls because the
    // owner (the overlay) draws them elsewhere (see setPhaseControlsExternal)
    bool phaseControlsExternal_ = false;

    // Raised by Edit phases in the time menu; the window
    // manager consumes it and opens the phase editor
    bool phaseEditorRequested_ = false;

    // The ledger (UIMeterPanel_Ledger.cpp), drawn by the replay and, through
    // renderEmbeddedContent, by the overlay
    std::vector<MeterLine> lines_;
    bool linesDirty_ = true;

    // Every view's figures. A view that keeps its own would go on showing the
    // last fight's rows until the next periodic refresh.
    bool figuresDropped_ = true;
    void dropFigures() {
        figuresDropped_ = true;
        cachedCombatStats_.clear();
        cachedEnemyTypes_.clear();
        cachedSpellsTaken_.clear();
        cachedRawHealing_.clear();
        cachedDispelStats_.clear();
        cachedCCBreakStats_.clear();
        cachedAvoidanceStats_.clear();
        cachedAbsorbStats_.clear();
        cachedDeathActorGuids_.clear();
        cachedDeathTimes_.clear();
        lines_.clear();
        linesDirty_ = true;
    }
    MeterViewType linesView_ = MeterViewType::DamageDealt;
    // What the window and the footer cover, formatted with the lines
    char footerTotal_[24] = {};
    char footerRate_[40] = {};
    char footerSpan_[32] = {};
    char nowLabel_[16] = {};
    int32_t pullStart_ms_ = 0;  // above 0 only in a snapshot; shown times count from it
    int32_t givenPullStart_ms_ = -1;
    int32_t pullEnd_ms_ = 0;
    int cursorRow_ = -1;             // the row the keys act on
    std::string menuGuid_;           // the row whose menu is open
    uint32_t menuSpellId_ = 0;       // or its spell, for Damage taken by spell
    ImVec2 cursorRowAt_;             // where the keys' row is, for its menu
    std::string breakdownShownGuid_;
    bool breakdownCloseRequested_ = false;
    std::optional<MeterRowRequest> rowRequest_;
    bool mobWeightsRequested_ = false;
    std::string lastCopied_;
    // The hovered row's three biggest spells, fetched once per row per refresh
    std::string tooltipGuid_;
    std::string tooltipMost_;
    // Raw healing per healer, for Overhealing's share of what they cast
    std::unordered_map<std::string, int64_t> cachedRawHealing_;
    // Damage taken by spell, and the picker's enemy types
    struct SpellTaken {
        uint32_t spell_id = 0;
        int64_t amount = 0;
        uint32_t hits = 0;
    };
    std::vector<SpellTaken> cachedSpellsTaken_;
    struct EnemyType {
        std::string guid;        // the spawn that took the most
        uint32_t npc_id = 0;
        int64_t amount = 0;
        uint32_t spawns = 0;
    };
    std::vector<EnemyType> cachedEnemyTypes_;
    std::vector<int32_t> cachedDeathTimes_;   // with cachedDeathActorGuids_
    // The frame's sources, kept for the row tooltip's lazy query
    const CombatDatabase* frameCombatDb_ = nullptr;
    awow::ISpellIconRenderer* frameIcons_ = nullptr;

    // Cached data per view type
    std::vector<ActorCombatStats> cachedCombatStats_;
    std::vector<ActorDispelStats> cachedDispelStats_;
    std::vector<ActorCCBreakStats> cachedCCBreakStats_;
    std::vector<ActorAvoidanceStats> cachedAvoidanceStats_;
    std::vector<ActorAbsorbStats> cachedAbsorbStats_;
    // GUIDs of the dead, copied: the death list behind the live overlay is
    // reassigned on each refresh, so pointers into it would dangle.
    std::vector<std::string> cachedDeathActorGuids_;
    int64_t cachedGrandTotal_ = 0;
    uint32_t cachedDispelTotal_ = 0;
    uint32_t cachedCCBreakTotal_ = 0;
    uint32_t cachedAvoidanceTotal_ = 0;
    int64_t cachedAvoidanceAmount_ = 0;
    int64_t cachedAbsorbTotal_ = 0;
    uint32_t cachedDeathTotal_ = 0;
    uint32_t cachedDuration_ms_ = 0;
    // Window bounds the last ranking cache was computed over: the row
    // tooltip and the breakdown query the same window, so their figures
    // line up with the rows
    int32_t cachedWindowStart_ms_ = 0;
    int32_t cachedWindowEnd_ms_ = 0;
    // The overlay's spell names from the log itself, set each frame by
    // renderEmbeddedContent; null in the replay
    const std::unordered_map<uint32_t, std::string>* currentSpellNameFallback_ = nullptr;
    MeterViewType cachedViewType_ = MeterViewType::DamageDealt;
    MeterTimeMode cachedTimeMode_ = MeterTimeMode::Cumulative;

    // The ledger (UIMeterPanel_Ledger.cpp)
    struct LedgerSources {
        const CombatDatabase* combat = nullptr;
        const DispelDatabase* dispel = nullptr;
        const AuraDatabase* aura = nullptr;
        const DeathDatabase* death = nullptr;
        const AvoidanceDatabase* avoidance = nullptr;
        const AbsorbDatabase* absorb = nullptr;
    };
    void refreshLedger(const LedgerSources& sources,
                       const std::shared_ptr<ActorColorGenerator>& colorGen,
                       const std::unordered_map<std::string_view, std::string_view>& guidToName,
                       const std::unordered_map<std::string, std::string>* combatGuidToName,
                       uint32_t currentTime_ms);
    void buildLines(const std::shared_ptr<ActorColorGenerator>& colorGen,
                    const std::unordered_map<std::string_view, std::string_view>& guidToName,
                    const std::unordered_map<std::string, std::string>* combatGuidToName);
    void drawLedger(ImVec2 bodyMin, ImVec2 bodyMax, const CombatDatabase* combatDb,
                    const std::unordered_map<std::string_view, std::string_view>& guidToName,
                    const std::unordered_map<std::string, std::string>* combatGuidToName,
                    uint32_t currentTime_ms);
    float preferredHeight() const;
    void activateRow(size_t index);
    void drawRowMenu();
    void drawRowTooltip(const MeterLine& line, float meterLeft, float rowTop);
    std::string copyText() const;
    std::string lineText(const MeterLine& line) const;
    void chooseTime(MeterTimeMode mode, int phase);

    // Re-query a view's figures when they are stale; true when they were
    bool refreshCombatStats(MeterViewType view, const CombatDatabase* combatDb,
                            const std::shared_ptr<ActorColorGenerator>& colorGen, uint32_t currentTime_ms);
    bool refreshDispelStats(MeterViewType view, const DispelDatabase* dispelDb, uint32_t currentTime_ms);
    bool refreshCCBreakStats(const AuraDatabase* auraDb, uint32_t currentTime_ms);
    bool refreshDeathStats(const DeathDatabase* deathDb, uint32_t currentTime_ms);
    bool refreshAvoidanceStats(const AvoidanceDatabase* avoidanceDb,
                               const std::shared_ptr<ActorColorGenerator>& colorGen, uint32_t currentTime_ms);
    bool refreshAbsorbStats(const AbsorbDatabase* absorbDb, uint32_t currentTime_ms);
    bool refreshEnemyTypes(const CombatDatabase* combatDb,
                           const std::shared_ptr<ActorColorGenerator>& colorGen, uint32_t currentTime_ms);

    // Stats cache bookkeeping shared by the views. A view re-queries when
    // its cache is empty, another view drew last, playback jumped, the
    // time mode or filter changed, or REFRESH_INTERVAL_MS has passed.
    bool statsCacheStale(MeterViewType view, uint32_t currentTime_ms) const;
    // Window to query: the segment/phase filter when set, otherwise the
    // database's own bounds, clamped to playback in cumulative mode
    ui::TimeWindow queryWindow(uint32_t currentTime_ms, int32_t dbMin_ms, int32_t dbMax_ms) const;
    // queryWindow, plus remembering which filter the new cache was built with
    ui::TimeWindow beginStatsRefresh(uint32_t currentTime_ms, int32_t dbMin_ms, int32_t dbMax_ms);
    void finishStatsRefresh(MeterViewType view, const ui::TimeWindow& window, uint32_t currentTime_ms);
};
