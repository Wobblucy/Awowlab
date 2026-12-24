#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <imgui.h>

#include "UI/ContextMenus.h"

class AnnotationManager;

// The replay's right-click menu for what is in the scene: a player or an
// enemy (from the scene, a raid frame or the enemy grid), a spot on the
// ground, or a placed note. Spells have their own (SpellContextMenu), drawn
// from the same awlui rows, so every menu reads the same.
namespace replay {

struct Subject {
    enum class Kind { None, Unit, MapSpot, Note, NoteDelete };
    Kind kind = Kind::None;
    std::string guid;          // Unit
    uint64_t noteId = 0;       // Note, NoteDelete
    float worldX = 0.0f;       // MapSpot, and a unit's spot when it was clicked
    float worldY = 0.0f;
    bool hasSpot = false;
    int32_t atMs = 0;          // the replay's time when it opened (log time)
    bool hasTime = false;      // without it, the time the menu first draws
    bool fromScene = false;    // opened on the scene: the scene draws it held
};

// Opens the menu for a subject at `at` (usually the mouse)
void openSubjectMenu(const Subject& subject, ImVec2 at);
// A unit's menu, from a raid frame or enemy grid cell
void openUnitMenu(std::string_view guid, ImVec2 at);

void closeSubjectMenu();

// The open menu's subject, or null when no menu is open
const Subject* heldSubject();
// A unit's menu is open
bool unitHeld(std::string_view guid);

// What the menu needs from the replay, handed over each frame
struct SubjectMenuOwners {
    AnnotationManager* notes = nullptr;
    int32_t nowMs = 0;          // log time
    int32_t pullStartMs = 0;    // log time of the pull's start, for times shown
    // A unit's name, spec and colour as the menu shows them
    std::function<ui::UnitMenuSubject(std::string_view guid)> describe;
    // Where a unit stands now, in world coordinates
    std::function<std::optional<ImVec2>(std::string_view guid)> spotOf;
    std::function<void(ui::UnitAction action, const std::string& guid)> act;
    std::function<void()> openMapNotes;
    // Puts the camera back over the fight
    std::function<void()> resetCamera;
    std::function<void(uint64_t noteId)> editNote;
};

// Once per frame, at the top level
void drawSubjectMenu(const SubjectMenuOwners& owners);

// The rows of a unit's "Add to map" submenu: shapes that follow it, then
// markers at its spot. For ui::UnitMenuHooks::addToMap.
void drawAddToMapRows(const SubjectMenuOwners& owners, std::string_view guid, std::string_view name);

}  // namespace replay
