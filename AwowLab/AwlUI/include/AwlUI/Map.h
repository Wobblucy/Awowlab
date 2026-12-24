#pragma once

#include <cstdint>

#include "imgui.h"

// Paths across the floor of a fight, drawn to scale.
namespace awlui {

struct MapPath {
    const float* x = nullptr;
    const float* y = nullptr;
    const int32_t* timesMs = nullptr;   // pull-relative, for playback
    int count = 0;
    ImVec4 colour;
    const char* label = nullptr;        // in the key at the top right
};

// Every path in [min, max] on one scale, x and y equal, in yards with a grid.
// With `bossAtOrigin` a cross marks the boss at 0,0. `playheadMs` < 0 draws
// whole paths; otherwise each is drawn up to that time, over a faint copy
// of all of it, from `trailMs` back (0 keeps the whole trail), with a dot
// where the player is.
void PathMap(ImVec2 min, ImVec2 max, const MapPath* paths, int count, bool bossAtOrigin, int32_t playheadMs,
             int32_t trailMs);

}  // namespace awlui
