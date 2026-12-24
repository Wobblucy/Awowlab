#pragma once

#include <imgui.h>
#include "AwlUI/Components.h"
#include <cstdint>

// A one-line list row for one boss or dungeon: what it was, who was there,
// every pull as a bar, how it ended, and actions on hover. Strings come in already formatted and
// translated; the row draws them and reports what was clicked.
namespace awlui {

struct PullMark {
    int32_t durationMs = 0;
    bool kill = false;
    bool ready = true;   // false: has to be downloaded before it opens; drawn hollow
};

// One bar per pull, oldest left, in the `width` x `height` box at `pos`:
// right-aligned, bottom-aligned in a band of up to 22px across the middle. Bar
// heights follow the pulls' lengths. When they don't all fit at full size,
// the bars get thinner rather than any being left out.
// `highlighted` (-1 for none) is drawn as hovered, for keyboard walking.
// Returns the pull under the mouse, or -1. Draws only; takes no input.
int PullStrip(ImVec2 pos, const PullMark* pulls, int count, float width, float height, int highlighted);

// How many full-size bars fit in `width`
int PullStripCapacity(float width);

struct FightRowData {
    const char* badge = "";          // "M", "H", "+15"
    ImVec4 badgeColour = ImVec4(1, 1, 1, 1);
    const char* name = "";
    const char* source = "";         // after the name, quieter; gives way first
    const char* count = "";          // the pull or run count, formatted
    const PullMark* pulls = nullptr; // oldest first
    int pullCount = 0;
    const char* result = "";         // "Kill", "Wipe", "Completed"
    bool success = false;            // the result is a kill or a completed key
    const char* duration = "";
    const char* time = "";
    bool missing = false;            // the source is gone: dimmed, no actions; `source` says why
    GroupMarks group;                // the players by role, as class colours
    bool nameIsWhen = false;         // the name slot holds when it was played, under a boss heading
    bool dimmed = false;             // shown faded, such as a row a cleanup would take
    bool inert = false;              // can't be opened or acted on: no hover actions, no click
    ImVec4 edge = ImVec4(0, 0, 0, 0);   // a 2px bar on the left edge when its alpha isn't 0
};

// Column widths, measured once by the caller for the current language. A
// width of 0 hides that column.
struct FightRowColumns {
    float badge = 0.0f;      // difficulty, before the name
    float group = 0.0f;      // the group's class marks
    float groupLeft = 0.0f;  // of which the tank and healer block
    bool groupSmall = false; // smaller marks, for narrow lists
    float count = 0.0f;      // the pull count
    float strip = 0.0f;      // a bar per pull
    float result = 0.0f;     // the result word; hidden, the length takes its colour
    float duration = 0.0f;
    float time = 0.0f;
};

// Where each column sits in a row `width` wide, from the row's left edge,
// so labels over the rows can line up with them
struct FightRowLayout {
    float badge = 0.0f;
    float name = 0.0f;
    float nameRight = 0.0f;
    float group = 0.0f;
    float countRight = 0.0f;
    float stripRight = 0.0f;
    float result = 0.0f;
    float durationRight = 0.0f;
    float timeRight = 0.0f;
};
FightRowLayout LayoutFightRow(float width, const FightRowColumns& columns);

// The labels over the columns; null leaves one out
struct FightRowLabels {
    const char* fight = nullptr;
    const char* group = nullptr;
    const char* pulls = nullptr;
    const char* result = nullptr;
    const char* length = nullptr;
    const char* played = nullptr;
};

// One line of column labels in the caption style, ruled underneath
void FightRowHeader(const FightRowColumns& columns, const FightRowLabels& labels, float width, float height);

enum class FightRowAction {
    None,
    Open,       // the row body: the caller picks which pull
    OpenPull,   // one bar, by index
    Replay,
    Menu,       // the "more" button, or Shift+F10; open a popup now
};

struct FightRowResult {
    FightRowAction action = FightRowAction::None;
    int pull = -1;            // for OpenPull
    int hoveredPull = -1;     // the bar under the mouse or walked to by keyboard
    bool bodyHovered = false; // over the row but not a bar or an action
    bool bodyTooltip = false; // hovered that way long enough for a tooltip
    bool groupHovered = false; // and over the group's marks
    ImVec2 menuMin{0, 0};     // for Menu: what the menu should open under
    ImVec2 menuMax{0, 0};
};

// `id` must be unique in the window. Enter replays, Left and Right walk the
// bars while the row has keyboard focus. When picking, the replay button is
// the one action: `showMenu` false leaves the menu out.
FightRowResult FightRow(const char* id, const FightRowData& row, float width, float height,
                        const FightRowColumns& columns, const char* replayLabel, bool showMenu = true);

// A boss's or dungeon's heading when a list is grouped by encounter: a
// chevron at the difficulty column saying whether its rows show, its name
// at the name column, and a summary at the right end. The whole heading is
// a toggle; returns true when clicked.
bool GroupHeader(const char* id, const char* name, const char* summary, const FightRowColumns& columns,
                 float width, float height, bool expanded);

// A day's heading inside such a list ("Today", "Yesterday"), with an
// optional summary at the right end ("33 pulls · 2 kills")
void ListDayHeader(const char* text, const char* summary, float height);

}  // namespace awlui
