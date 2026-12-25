#pragma once

#include "Core/Progress/EncounterNorms.h"
#include "Core/Progress/PullFacts.h"

#include <cstdint>
#include <vector>

// Whether a player stands in something because the raid sent them there. No
// boss has to be known for it: who is hit at the same moment of the fight in
// nearly every pull has a job there, who makes mistakes is hit now and then.
// Being hit all the time isn't a moment.
namespace progress {

constexpr float kAssignedShare = 0.75f;     // of the pulls that get there
constexpr int kAssignedPulls = 15;          // in a row, as jobs change hands; with fewer, half the pulls pass for three quarters
constexpr int kLeastAssignedPulls = 6;      // with fewer nothing can be told
constexpr int32_t kSameMomentMs = 4000;     // before or after

// One player in one pull
struct HitsInPull {
    const PlayerFacts* player = nullptr;
    const std::vector<PhaseSpan>* phases = nullptr;
    int32_t endMs = 0;                      // what comes later doesn't count
    std::vector<HitRun> runs;               // by the spells in question, in time order
};

// `pulls` are one player's, in time order. For each the runs that are their
// job, true or false.
std::vector<std::vector<bool>> assignedHits(const std::vector<HitsInPull>& pulls);

}  // namespace progress
