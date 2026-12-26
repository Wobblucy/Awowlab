#pragma once
#include <memory>
#include <string>
#include <string_view>
#include <functional>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <cstdint>
#include <vector>
#include <imgui.h>
#include "Database/CombatDatabase.h"
#include "Database/DeathDatabase.h"
#include "Database/ResourceDatabase.h"
#include "Database/AuraDatabase.h"
#include "UI/Panels/Combat/DeathDefensives.h"

class SpellCastDatabase;

class ActorColorGenerator;
namespace awow { class ISpellIconRenderer; }

// A window for post-mortem analysis.
//
// Left pane lists every death recorded for the selected actor with its
// timestamp and killing ability. Clicking one loads the right pane
// with:
//   - HP over the 30 seconds before death
//   - Filter slider that hides small hits
//   - Event ledger with spell names, amounts, and a per-row HP bar
//
// Snapshot-based: on open() we cache the DeathEvent list plus any
// data we need out of the databases so the modal keeps rendering even
// if the databases rebuild under it.
class UIDeathRecapPanel {
public:
    UIDeathRecapPanel() = default;

    // Open the modal for the given actor with every death of theirs.
    // `deaths` should already be sorted by timestamp (any order); the
    // panel will render them in chronological order. It opens on the latest
    // one at `atMs`, the playhead: INT32_MAX for the last of all.
    void open(const std::string& actorGuid,
              const std::string& actorName,
              std::vector<DeathEvent> deaths,
              int32_t atMs);

    void close();
    bool isOpen() const { return isOpen_; }

    // Where the pull starts, in the deaths' own time: shown times count from it
    void setPullStart(int32_t ms) { pullStartMs_ = ms; }

    ImVec2 getLastMeasuredSize() const { return lastMeasuredSize_; }

    // Where the dead player's own defensives come from: what they cast this
    // pull, which of those are a defensive of their spec, and the ones their
    // spec has without a talent. Without casts (the overlay) the tracked
    // list is read off the auras instead.
    struct DefensiveSources {
        const SpellCastDatabase* casts = nullptr;
        std::function<bool(const std::string& guid, uint32_t spellId)> isDefensive;
        std::function<std::vector<uint32_t>(const std::string& guid)> baseline;
        // Gets names and icons ready. A defensive nobody pressed isn't in the
        // log, and only the log's own spells have theirs loaded.
        std::function<void(const std::unordered_set<uint32_t>& spellIds)> loadSpells;
    };

    // Called every frame; no-ops when closed. combatDb + resourceDb
    // are queried once when the user picks a death on the left pane
    // so the modal keeps working across data refreshes.
    void render(
        const CombatDatabase* combatDb,
        const ResourceDatabase* resourceDb,
        const std::shared_ptr<ActorColorGenerator>& colorGen,
        const std::unordered_map<std::string_view, std::string_view>& guidToName,
        awow::ISpellIconRenderer* iconLoader,
        const std::unordered_map<std::string, std::string>* combatGuidToName,
        const std::unordered_map<uint32_t, std::string>* spellNameFallback,
        // Optional: aura data + the user's tracked-defensive spell ids drive
        // the "Defensives (last 10s)" summary. Null/empty -> section hidden.
        const AuraDatabase* auraDb = nullptr,
        const std::vector<uint32_t>* trackedDefensiveIds = nullptr,
        const DefensiveSources* defensiveSources = nullptr
    );

private:
    bool isOpen_ = false;
    bool shouldOpenPopup_ = false;
    ImVec2 lastMeasuredSize_ = ImVec2(0, 0);

    // Actor context (constant for the lifetime of the modal).
    std::string actorGuid_;
    std::string actorName_;
    std::vector<DeathEvent> deaths_;
    int32_t pullStartMs_ = 0;

    // Currently selected death index in deaths_ (SIZE_MAX = none).
    size_t selectedDeathIndex_ = SIZE_MAX;

    // Cached data for the currently selected death.
    std::vector<TargetCombatEvent> cachedEvents_;
    std::vector<ResourceEvent> cachedHealthHistory_;
    uint64_t cachedMaxHealth_ = 0;

    // The dead player's defensives at the selected death; empty hides the
    // section
    std::vector<death_defensives::Line> cachedDefensives_;

    // How far back "pressed a defensive" looks. Auras still active at death
    // are shown regardless of when they were applied.
    static constexpr int32_t kDefensiveWindowMs = 10000;

    // How far before the death the event list and HP chart reach
    static constexpr int32_t kRecapWindowMs = 30000;
    static int32_t recapWindowStart(int32_t death_ms) {
        return (death_ms > kRecapWindowMs) ? death_ms - kRecapWindowMs : 0;
    }

    // Filter slider (0-20%): hide hits smaller than this % of max HP.
    // Default 7% so small ticks don't drown out the actual killing blows.
    float eventFilterThreshold_ = 7.0f;

    // Refresh cachedEvents_ / cachedHealthHistory_ / cachedDefensives_ for
    // the selected death.
    void loadSelectedDeath(const CombatDatabase* combatDb,
                           const ResourceDatabase* resourceDb,
                           const AuraDatabase* auraDb = nullptr,
                           const std::vector<uint32_t>* trackedDefensiveIds = nullptr,
                           const DefensiveSources* defensiveSources = nullptr);

    // Render the "Defensives (last 10s)" summary for the selected death.
    void renderDefensivesSummary(awow::ISpellIconRenderer* iconLoader,
                                 const std::unordered_map<uint32_t, std::string>* spellNameFallback);

    // Render helpers - each takes the fallback map so spell names in
    // the tables resolve from the combat log rather than the (unloaded)
    // SpellDataTable in overlay mode.
    void renderDeathList();
    void renderSelectedDeathPanel(
        awow::ISpellIconRenderer* iconLoader,
        const std::unordered_map<uint32_t, std::string>* spellNameFallback);
    void renderHealthChart(float width, float height);
    void renderEventList(
        awow::ISpellIconRenderer* iconLoader,
        const std::unordered_map<uint32_t, std::string>* spellNameFallback);

    static std::string formatTimestamp(int32_t timestamp_ms);
    static std::string formatRelativeTime(int32_t offset_ms);
};
