#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "Database/CombatDatabase.h"
#include "Database/EventTypes.h"

namespace death_view {

// Which of a player's deaths, in time order, the death recap opens on: the
// latest one that has happened at `ms`, or the first when none has yet
inline size_t deathAt(const std::vector<DeathEvent>& deaths, int32_t ms) {
    if (deaths.empty()) return SIZE_MAX;
    const auto later = std::upper_bound(deaths.begin(), deaths.end(), ms, [](int32_t at, const DeathEvent& death) {
        return at < death.timestamp_ms;
    });
    return later == deaths.begin() ? 0 : static_cast<size_t>(later - deaths.begin()) - 1;
}

// The last hit before the death, of events newest first. It stays in the list
// however little health it had left to take; null when nothing hit them.
inline const TargetCombatEvent* lastHit(const std::vector<TargetCombatEvent>& newestFirst) {
    for (const TargetCombatEvent& event : newestFirst) {
        if (event.is_damage) return &event;
    }
    return nullptr;
}

// Whether the list leaves an event out: what it took or gave back is under
// `percent` of the player's max health
inline bool tooSmall(const TargetCombatEvent& event, uint64_t maxHealth, float percent) {
    return maxHealth > 0 && percent > 0.0f &&
           static_cast<float>(event.effective_amount) / static_cast<float>(maxHealth) * 100.0f < percent;
}

}  // namespace death_view
