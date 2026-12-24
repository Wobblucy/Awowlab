#pragma once

#include <imgui.h>

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

#include "AwlUI/Timeline.h"
#include "Core/PhaseResolver.h"

// Everything the phase editor needs, as plain data. Both apps fill
// this from their own sources: the main app from its encounter
// databases, the overlay from the live session snapshot. The rules
// themselves live in PhaseSettings and are read/edited in place.
struct PhaseEditorData {
    uint32_t encounterId = 0;

    // Trigger lookups + pull window for the "-> 2:30 / not reached"
    // display next to each rule
    phase::RuleInputs ruleInputs;

    // Emote lines of this pull, time-sorted; the editor lists each
    // distinct text once so a split can be dropped on it
    struct EmoteRow {
        int32_t time_ms = 0;
        std::string source_name;
        std::string text;
    };
    std::vector<EmoteRow> emotes;

    // First casts of this pull worth splitting on (hostile casters),
    // time-sorted. Optional: the overlay fills this from live capture;
    // the main app leaves it empty (cast rules come from the spell
    // context menu there) and the section stays hidden.
    struct CastRow {
        uint32_t spellId = 0;
        int32_t time_ms = 0;          // the first cast
        std::string spell_name;
        std::vector<int32_t> times;   // every cast, in order; empty means just the first
    };
    std::vector<CastRow> casts;

    // A spell's icon, when the owner has them; empty draws none
    std::function<ImTextureID(uint32_t spellId)> iconFor;

    // Spell names for cast-rule descriptors (nullptr = show the id)
    const std::unordered_map<uint32_t, std::string>* spellNames = nullptr;
};

// Boss phase rules: the phases the saved splits cut this pull into, a way
// to add a split at a time, and every boss ability and emote of the pull so
// a split can start on one. The body is drawn through awlui; the replay and
// the overlay show it in their own window, saving a reference shows it with
// the pull's time axis.
class UIPhaseEditorPanel {
public:
    UIPhaseEditorPanel();
    ~UIPhaseEditorPanel();

    // Render the panel in its own window (no-op while hidden)
    void render(const PhaseEditorData& data);

    // The editor inside [min, max]. With an axis every phase and every cast
    // is drawn on it; without one the same ledgers are drawn alone.
    void renderBody(const PhaseEditorData& data, ImVec2 min, ImVec2 max, const awlui::PullAxis* axis);

    // Visibility control
    bool isVisible() const { return visible_; }
    void setVisible(bool visible) {
        if (visible && !visible_) justOpened_ = true;
        visible_ = visible;
    }
    void toggleVisible() { setVisible(!visible_); }

    // True once after any rule edit since the last call; the owner
    // polls this to rebuild the meter phase windows
    bool consumeRulesChanged() {
        bool changed = rulesChanged_;
        rulesChanged_ = false;
        return changed;
    }

    // Size ImGui laid out on the last rendered frame; (0,0) until the
    // panel has rendered once. The overlay's auto-grow uses this so
    // the panel isn't clipped by the small at-a-glance window.
    ImVec2 getLastMeasuredSize() const { return lastMeasuredSize_; }

private:
    bool visible_ = false;
    bool justOpened_ = false;  // Focus + raise the window the first frame it shows
    bool rulesChanged_ = false;
    ImVec2 lastMeasuredSize_ = ImVec2(0, 0);

    // "m:ss" text for the add-time-split input
    char timeInput_[16] = {};
    // The rule being asked about before it's removed, or -1
    int removing_ = -1;
    // The time under the mouse on the ability rows last frame, or -1
    int32_t hoverMs_ = -1;

    // Persist the current rules to the settings cache and raise the
    // changed flag for the owner
    void saveAndFlagChanged();

};
