#pragma once

#include "AwlUI/Layout.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Timeline.h"
#include "Database/ResourceDatabase.h"

#include <algorithm>
#include <cstdint>
#include <vector>

// What the death recap and the deaths list's analysis window both draw: the
// health a player had in the seconds before they died
namespace death_view {

// The share of max health at `ms`, from the last reading at or before it;
// full health when there is none
inline float healthAt(const std::vector<ResourceEvent>& history, int32_t ms) {
    for (auto it = history.rbegin(); it != history.rend(); ++it) {
        if (it->timestamp_ms <= ms && it->max_health > 0) {
            return std::clamp(static_cast<float>(it->current_health) / static_cast<float>(it->max_health), 0.0f,
                              1.0f);
        }
    }
    return 1.0f;
}

// Health from `startMs` to the death as a filled line, in Danger under 35%,
// dropping to nothing at the death, with the time before the death under it
// ("-0:30" to "0:00"). Takes `width` and `height` plus the time labels.
inline void HealthTrack(const std::vector<ResourceEvent>& history, int32_t startMs, int32_t deathMs, float width,
                        float height) {
    const float s = awlui::Scale();
    const float axisHeight = 18.0f * s;
    const ImVec2 at = awlui::Cursor();
    awlui::PullAxis axis;
    axis.x0 = at.x;
    axis.x1 = at.x + width;
    axis.startMs = startMs;
    axis.lengthMs = std::max(deathMs - startMs, 1);
    awlui::FillRect(at, ImVec2(at.x + width, at.y + height), awlui::theme::Surface0, 3.0f * s);

    std::vector<int32_t> times;
    std::vector<float> values;
    times.reserve(history.size() + 1);
    values.reserve(history.size() + 1);
    for (const auto& reading : history) {
        if (reading.timestamp_ms < startMs || reading.timestamp_ms > deathMs || reading.max_health == 0) continue;
        times.push_back(reading.timestamp_ms);
        values.push_back(std::clamp(
            static_cast<float>(reading.current_health) / static_cast<float>(reading.max_health), 0.0f, 1.0f));
    }
    if (!times.empty()) {
        times.push_back(deathMs);
        values.push_back(0.0f);
        const ImVec4 low = awlui::theme::Danger;
        awlui::TrackArea(axis, at.y + 4.0f * s, height - 4.0f * s, times.data(), values.data(),
                         static_cast<int>(times.size()), 1.0f, awlui::theme::Success, 0.16f, &low, 0.35f);
    }
    awlui::MoveTo(ImVec2(at.x, at.y + height));
    awlui::TimeAxis(axis, at.y + height, axisHeight, -1, deathMs);
    awlui::Reserve(ImVec2(width, axisHeight));
}

}  // namespace death_view
