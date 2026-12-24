#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include <imgui.h>

#include "UI/ContextMenus.h"

/**
 * The menu a right-click on a spell icon opens (the band's boss lane, GCD
 * history, cooldowns, raid cooldowns, upcoming casts), with the rows from
 * ui::drawSpellMenu, and the queue of what it asked the replay to do.
 *
 * Static: only one spell menu is open at a time.
 */
class SpellContextMenu {
public:
    /**
     * Call after drawing a spell icon. A right-click on it (released where
     * it was pressed) opens the menu; while the menu is about this icon it
     * is drawn held.
     * @param actorGuid the caster, for the spell's role
     * @return true on the frame the menu was opened
     */
    static bool checkAndShow(uint32_t spellId, const std::string& spellName,
                             int32_t timestamp_ms, bool isHostile,
                             const std::vector<int32_t>& groupedTimestamps = {},
                             std::string_view actorGuid = {});

    /**
     * The same for an icon drawn straight into a draw list at [min, max].
     * `upward` opens the menu above the mouse, for icons on the band.
     */
    static bool checkAndShowRect(uint32_t spellId, const std::string& spellName,
                                  int32_t timestamp_ms, bool isHostile,
                                  ImVec2 min, ImVec2 max,
                                  const std::vector<int32_t>& groupedTimestamps = {},
                                  std::string_view actorGuid = {}, bool upward = false);

    /**
     * Draws the menu while it is open. Call once per frame from UIWindowManager.
     */
    static void renderPopup();

    static bool isPopupOpen();
    // The open menu is about this icon (same spell, same time)
    static bool isHeld(uint32_t spellId, int32_t timestamp_ms);

    /**
     * Navigation request for opening settings panels.
     */
    struct NavigationRequest {
        enum class Target { None, SpellSettings, AutoAnnotations };
        Target target = Target::None;
        uint32_t spellId = 0;
        bool isHostile = false;  // For smart routing
        std::string actorGuid;   // For spec lookup in spell settings
    };

    /**
     * Consume pending navigation request (returns and clears).
     */
    static NavigationRequest consumePendingNavigation();

    /**
     * Requests from the spell menus, wherever they were drawn, carried out
     * by the window manager in one place.
     */
    static void requestNavigation(NavigationRequest request) { s_pendingNavigation = std::move(request); }

    /**
     * A boss spell to leave off the band's boss lane
     */
    static void requestHideOnTimeline(uint32_t spellId) { s_pendingHideSpellId = spellId; }
    static uint32_t consumeHideOnTimeline() {
        const uint32_t spellId = s_pendingHideSpellId;
        s_pendingHideSpellId = 0;
        return spellId;
    }

    /**
     * Set the active encounter id. The menu itself has no encounter
     * context, but needs it for the phase-trigger row. UIWindowManager
     * calls this when an encounter loads.
     */
    static void setCurrentEncounterId(uint32_t encounterId) { s_currentEncounterId = encounterId; }

    /**
     * Active encounter id (0 when none)
     */
    static uint32_t getCurrentEncounterId() { return s_currentEncounterId; }

    /**
     * Queue a phase trigger request: the first cast of the marked spell
     * starts a new phase in the meters for this encounter
     */
    static void requestPhaseToggle(uint32_t spellId, bool add) {
        s_pendingPhaseRequest = PhaseRequest{spellId, add};
        s_hasPendingPhaseRequest = true;
    }

    /**
     * Phase trigger request: mark or unmark a boss spell as a phase
     * boundary for the current encounter.
     */
    struct PhaseRequest {
        uint32_t spellId = 0;
        bool add = true;  // false = remove the existing trigger
    };

    /**
     * Check if there's a pending phase trigger request.
     */
    static bool hasPendingPhaseRequest();

    /**
     * Consume the phase trigger request (returns and clears).
     */
    static PhaseRequest consumePhaseRequest();

private:
    static void open(uint32_t spellId, const std::string& spellName, int32_t timestamp_ms, bool isHostile,
                     const std::vector<int32_t>& groupedTimestamps, std::string_view actorGuid, bool upward);

    // The spell the open menu is about
    static ui::SpellMenuSubject s_subject;

    // Pending requests (set when user selects an option)
    static NavigationRequest s_pendingNavigation;
    static uint32_t s_pendingHideSpellId;

    // Phase trigger integration
    static uint32_t s_currentEncounterId;
    static PhaseRequest s_pendingPhaseRequest;
    static bool s_hasPendingPhaseRequest;
};
