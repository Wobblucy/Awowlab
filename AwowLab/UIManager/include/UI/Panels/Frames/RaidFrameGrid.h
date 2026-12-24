#pragma once

#include <algorithm>

// How the raid frames lay out their cells. A column is a raid group of five
// while the groups fit across; when they don't, the cells reflow into as
// many columns as fit and the columns get longer, so no one is cut off.
struct RaidFrameGrid {
    int columns = 1;
    int rows = 1;          // cells per column, top to bottom
    float cellWidth = 0.0f;
};

inline RaidFrameGrid layoutRaidFrameGrid(int players, float width, float edge, float gap,
                                         float minCellWidth, float maxCellWidth) {
    constexpr int kGroupSize = 5;
    RaidFrameGrid grid;
    if (players <= 0) return grid;

    const float room = std::max(0.0f, width - 2.0f * edge);
    const int fit = std::max(1, static_cast<int>((room + gap) / (minCellWidth + gap)));
    const int groups = (players + kGroupSize - 1) / kGroupSize;
    if (groups <= fit) {
        grid.columns = groups;
        grid.rows = std::min(kGroupSize, players);
    } else {
        grid.columns = fit;
        grid.rows = (players + fit - 1) / fit;
    }
    const float cell = (room - static_cast<float>(grid.columns - 1) * gap) / static_cast<float>(grid.columns);
    grid.cellWidth = std::min(cell, maxCellWidth);
    return grid;
}
