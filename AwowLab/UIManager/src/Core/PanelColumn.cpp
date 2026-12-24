#include "Core/ReplayLayout.h"

#include <algorithm>

namespace replay {

std::vector<PlacedPanel> stackColumn(float x0, float x1, float top, float bottom, float gap, float titleHeight,
                                     const std::vector<ColumnEntry>& entries) {
    std::vector<PlacedPanel> placed;
    if (entries.empty()) return placed;
    const float room = std::max(0.0f, bottom - top - gap * static_cast<float>(entries.size() - 1));

    // What each would like, and how much the expanded ones can give up
    float wanted = 0.0f;
    float spare = 0.0f;
    float bodies = 0.0f;   // at their smallest, below the titles
    for (const ColumnEntry& entry : entries) {
        const float height = entry.collapsed ? titleHeight : std::max(entry.height, entry.minHeight);
        wanted += height;
        if (entry.collapsed) continue;
        spare += std::max(0.0f, height - entry.minHeight);
        bodies += std::max(0.0f, entry.minHeight - titleHeight);
    }
    const float over = std::max(0.0f, wanted - room);
    const float share = spare > 0.0f ? std::min(1.0f, over / spare) : 0.0f;
    // More open than fit even at their smallest, as with large text: they go
    // below it together, so none covers the playback bar or leaves the window
    const float squeeze = bodies > 0.0f ? std::min(1.0f, std::max(0.0f, over - spare) / bodies) : 0.0f;

    float y = top;
    for (const ColumnEntry& entry : entries) {
        float height = titleHeight;
        if (!entry.collapsed) {
            const float full = std::max(entry.height, entry.minHeight);
            height = full - (full - entry.minHeight) * share -
                     std::max(0.0f, entry.minHeight - titleHeight) * squeeze;
        }
        placed.push_back({entry.key, ImVec2(x0, y), ImVec2(x1, y + height)});
        y += height + gap;
    }
    return placed;
}

}  // namespace replay
