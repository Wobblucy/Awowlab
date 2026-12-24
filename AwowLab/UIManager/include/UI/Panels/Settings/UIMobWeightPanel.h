#pragma once

#include <imgui.h>

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "AwlUI/Timeline.h"

class CombatDatabase;
struct ExtractedData;

// Per-mob damage weighting: the mobs of the fight, how much damage each took,
// and a weight per mob; damage-done meters and every comparison then count
// damage to that mob at the chosen fraction. The body is drawn through awlui;
// the replay and the overlay show it in their own window, saving a reference
// shows it with the reference player's damage and the pull's time axis.
class UIMobWeightPanel {
public:
    UIMobWeightPanel();
    ~UIMobWeightPanel();

    // Render the panel in its own window (no-op while hidden)
    void render(const CombatDatabase* combatDb,
                const std::unordered_map<std::string, std::string>* guidToName);

    // The body inside [min, max], gathered from raw extracted events: saving
    // a reference runs before any database is built. `actorGuid` is the player
    // whose damage the rows show (all damage when empty); with an axis each
    // mob shows when it was being hit.
    void renderFromEvents(const ExtractedData* data, const std::string& actorGuid, const std::string& who, ImVec2 min,
                          ImVec2 max, const awlui::PullAxis* axis);

    // Visibility control
    bool isVisible() const { return visible_; }
    void setVisible(bool visible) { visible_ = visible; }
    void toggleVisible() { visible_ = !visible_; }

    // True once after any edit since the last call; the owner polls
    // this to refresh the combat database's weight cache
    bool consumeWeightsChanged() {
        bool changed = weightsChanged_;
        weightsChanged_ = false;
        return changed;
    }

    // Size ImGui laid out on the last rendered frame; (0,0) until the
    // panel has rendered once. The overlay's auto-grow uses this so
    // the panel isn't clipped by the small at-a-glance window.
    ImVec2 getLastMeasuredSize() const { return lastMeasuredSize_; }

private:
    // One row per npc id, aggregated across every spawn of that mob
    struct CreatureRow {
        uint32_t npcId = 0;
        std::string name;
        size_t hitCount = 0;     // damage-taken records summed over spawns
        int64_t damage = 0;      // from the player the rows are for, or everyone
        int spawns = 0;
        std::vector<awlui::TrackSpan> activity;   // when it was being hit
    };

    bool visible_ = false;
    bool weightsChanged_ = false;
    ImVec2 lastMeasuredSize_ = ImVec2(0, 0);

    // Row list cached per combat database. Rebuilt when the panel opens,
    // when the database pointer changes, or when the loaded segment's
    // data changes underneath a stable pointer (the overlay reuses one
    // CombatDatabase and rebuilds it in place on every segment switch, so
    // the pointer alone can't tell us the contents moved). builtFingerprint_
    // captures max-timestamp + row count so a segment change auto-refreshes
    // without a manual click.
    const CombatDatabase* cachedDb_ = nullptr;
    const ExtractedData* cachedEvents_ = nullptr;
    std::string cachedActor_;
    uint64_t builtFingerprint_ = 0;
    bool wasVisible_ = false;
    std::vector<CreatureRow> rows_;
    int64_t totalDamage_ = 0;
    bool showOthers_ = true;
    bool confirmReset_ = false;
    int tab_ = 0;            // All, Changed
    char search_[64] = {};

    // Cheap "has the loaded data changed?" fingerprint for combatDb.
    static uint64_t databaseFingerprint(const CombatDatabase* combatDb);

    void rebuildRows(const CombatDatabase* combatDb,
                     const std::unordered_map<std::string, std::string>* guidToName);

    // Same rows, gathered from raw events. Kept separate from the database
    // path rather than merged behind a common interface: the two sources
    // answer "who owns this pet" differently, and the database's answer is
    // the resolved one.
    void rebuildRowsFromEvents(const ExtractedData* data, const std::string& actorGuid);

    // The ledger, the saved weights for other mobs and Reset, inside
    // [min, max]; shared by both entry points so they can't drift apart
    void renderBody(const std::string& who, ImVec2 min, ImVec2 max, const awlui::PullAxis* axis);

    // Persist current weights to the settings cache and raise the
    // changed flag for the owner
    void saveAndFlagChanged();
};
