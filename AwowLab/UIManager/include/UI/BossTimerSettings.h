#pragma once

#include <string>
#include <cstdint>

#include "UI/BossCastFilter.h"

// What the Playback band's timeline shows, from its ⋯ menu.
// Persisted via UnifiedSettings as JSON.
struct BossTimerSettings {
    // The boss casts lane, and its Next line on the band's top line
    bool enabled = true;
    bool showDeaths = true;
    bool showPhases = true;

    // Which enemy casts show: bosses' on, everyone else's off, with the
    // user's own choices on top
    BossCastFilter casts;

    // Casts of one spell within this window share an icon
    uint32_t groupingWindowMs = 5000;
    // How far ahead the Next line looks
    float nextWithinSeconds = 30.0f;

    // JSON serialization for UnifiedSettings. An older file's spell list is
    // left behind: it was rewritten on every load, so it held no choice of
    // the user's.
    std::string serializeToJson() const;
    static BossTimerSettings deserializeFromJson(const std::string& json);
};
