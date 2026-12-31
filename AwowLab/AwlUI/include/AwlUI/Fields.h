#pragma once

#include <cstddef>
#include <cstdint>

#include "imgui.h"
#include "AwlUI/Theme.h"

// Small editable cells for ledger rows: a one-line field, a shift in
// seconds, a weight, and a choice between a few words.
namespace awlui {

// A one-line field `width` wide, in the Number font when `mono`. `error`
// draws its border in Danger. True when Enter is pressed in it.
bool InlineField(const char* id, char* buf, size_t size, const char* hint, float width, bool mono = false,
                 bool error = false);

// Text that turns into a field when clicked: Enter keeps the edit, Esc
// drops it. `placeholder` shows while it is empty. True when an edit is
// kept; `buf` then holds it.
bool LabelField(const char* id, char* buf, size_t size, const char* placeholder, float width, bool rowHovered);

// A signed shift in seconds ("-2.0s"): drag sideways, or click it and use
// the arrow keys (Shift for 5s steps, Delete for none). True when it changed.
bool SecondsField(const char* id, int32_t* ms, int32_t minMs, int32_t maxMs, float width);

// A weight from 0 to 1 as a bar with its percent: drag or click to set it in
// 5% steps; on a focused cell the arrow keys move it, 0 zeroes it and Delete
// puts it back to 100%. True when it changed.
bool WeightCell(const char* id, float* weight, float width, bool rowHovered, bool enabled = true);

// A whole number in a field `width` wide, in the Number font, with a small
// minus and plus at its ends. Type to edit (Enter or leaving the field keeps
// it, Esc drops it); Up/Down step, Shift ten steps, the mouse wheel steps
// while hovered. Out-of-range text gets a Danger edge and is not kept.
// `clock` shows and takes the value as m:ss (milliseconds), stepping 1 s and
// 10 s with Shift. `tenths` takes one decimal: the value then counts tenths
// (35 is 3.5), or with `clock` it is shown as m:ss.t and steps half a second
// and 5 s with Shift. True when the value changed.
struct NumberSpec {
    int32_t lo = 0;
    int32_t hi = 1 << 30;
    int32_t step = 1;
    const char* zeroLabel = nullptr;   // shown for 0, such as "No minimum"
    const char* suffix = nullptr;      // Caption after the number inside the field: "s", "stacks"
    bool clock = false;
    bool tenths = false;
};
bool NumberField(const char* id, int32_t* value, const NumberSpec& spec, float width);

// A few words side by side, the chosen one outlined. True when it changed.
bool SegmentedChoice(const char* id, const char* const labels[], int count, int* chosen);
float SegmentedChoiceWidth(const char* const labels[], int count);

}  // namespace awlui
