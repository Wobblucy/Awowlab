#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>
#include <imgui.h>

class BreakdownRoles;

// What a right-click menu holds for a player, an enemy or a spell. The same
// subject gets the same rows wherever it is clicked (the scene, a raid
// frame, a meter row, a cooldown icon), so the rows live here and each
// place only opens the menu and carries out what was picked.
//
// The overlay links this too. It has no replay, so it sets no hooks, and its
// menus keep to what makes sense there (the breakdown, copying a line).
namespace ui {

// --- Players and enemies -----------------------------------------------------------

// What the replay knows about a unit when its menu opens
struct UnitFacts {
    bool inScene = false;          // the replay is showing: select, follow and the map apply
    bool selected = false;
    int32_t deathMs = -1;          // from the pull's start; -1 when they didn't die
    bool playAlongReady = false;   // Play Along has a spell list for their spec
    bool loading = false;          // the pull is still being read
};

struct UnitMenuHooks {
    std::function<UnitFacts(std::string_view guid)> facts;
    // Draws the rows of the "Add to map" submenu for a unit; null hides the slot
    std::function<void(std::string_view guid, std::string_view name)> addToMap;
    // The replay can open a unit's Shape and colour sheet; off in the overlay
    bool shapeAndColour = false;
};
void setUnitMenuHooks(UnitMenuHooks hooks);

enum class UnitAction { None, Breakdown, Select, Follow, WatchDeath, PlayAlong, CopyLine, ShapeColour };

struct UnitMenuSubject {
    std::string guid;
    std::string name;
    std::string spec;          // "Frost", players only
    ImVec4 colour = ImVec4(1, 1, 1, 1);   // class colour, players only
    bool isPlayer = false;
    bool isBoss = false;
    bool canBreakdown = true;
    bool copyLine = false;     // the meter adds "Copy this line"
};

// The rows of a unit's menu, inside BeginContextMenu: its name, at most five
// actions, then the slots that open somewhere else (Add to map, Shape and
// colour). Returns what was picked.
UnitAction drawUnitMenu(const UnitMenuSubject& subject);

// --- Spells ---------------------------------------------------------------------------

struct SpellMenuSubject;

struct SpellMenuHooks {
    BreakdownRoles* roles = nullptr;   // where a spell's role is kept; null: no Role row
    bool replay = false;               // hide on the timeline, draw on the map
    std::function<uint16_t(std::string_view guid)> specOf;
    // Draws the rows of a boss spell's "Draw on the map when cast" submenu;
    // null hides the slot
    std::function<void(const SpellMenuSubject& subject)> drawOnMap;
};
void setSpellMenuHooks(SpellMenuHooks hooks);

struct SpellMenuSubject {
    uint32_t spellId = 0;
    std::string name;
    bool hostile = false;           // a boss or enemy spell
    std::string casterGuid;
    uint16_t specId = 0;            // the caster's spec; 0 looks it up from casterGuid
    uint32_t roleSpellId = 0;       // the id the role is kept under; 0 is spellId
    bool pet = false;               // a pet's spell has no Role row
    bool melee = false;             // auto attacks: no id, no Wowhead, no role
    int32_t atMs = -1;
    std::vector<int32_t> groupedTimestamps;
};

enum class SpellAction { None, Wowhead, Phase, HideOnTimeline, DrawWhenCast, LeaveOut, Role, Places };

// The rows of a spell's menu, inside BeginContextMenu. Requests that the
// replay carries out go through SpellContextMenu's queues; the rest (Role,
// Leave out) are done here. Returns what was picked.
SpellAction drawSpellMenu(const SpellMenuSubject& subject);

// "1:12.4" from milliseconds, for times in menus
std::string menuTime(int32_t ms);

}  // namespace ui
