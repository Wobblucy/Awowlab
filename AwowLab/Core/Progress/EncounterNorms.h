#pragma once

#include "Core/Progress/PullFacts.h"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

// How often each enemy spell hits players in kills, from other guilds' kills
// on WarcraftLogs (data/encounter_norms.json, written by
// tools/spell-data-generator/build_encounter_norms.py). A spell that hits
// hardly anyone in a kill is one to stay out of; one that hits everybody is
// part of the fight.
namespace progress {

struct SpellNorm {
    // Shares, 0 to 1
    float nonTanksHit = 0.0f;    // of non-tanks hit at least once in a kill
    float tanksHit = 0.0f;
    float killsSeen = 0.0f;      // of kills where it hit any non-tank
    float wide = 0.0f;           // of the raid it hits at once
    bool soak = false;           // players are meant to stand in it

    // Hits a minute on a non-tank, by phase
    struct Rate {
        float middle = 0.0f;
        float high = 0.0f;       // the upper quarter starts here
        float highest = 0.0f;    // and the upper tenth here
    };
    std::unordered_map<int, Rate> perMinute;
};

// The enemy cast or effect a phase starts with
struct PhaseStart {
    int phase = 0;
    MarkKind on = MarkKind::Cast;
    uint32_t spellId = 0;
    int32_t shiftMs = 0;         // from the event to the start of the phase
    bool firstOnly = false;      // only its first time in the pull starts the phase
};

// Where a phase of a raid note starts. Notes count phases their own way, and
// from a slightly other moment, so this stands next to `PhaseStart` and leaves
// the app's own phases as they are.
struct NotePhase {
    float number = 0.0f;         // 0: every time starts the next one
    MarkKind on = MarkKind::Cast;
    uint32_t spellId = 0;
    int32_t shiftMs = 0;
    int time = 1;                // which time in the pull it is
};

struct EncounterNorm {
    int kills = 0;               // how many kills it was measured on
    int lengthSec = 0;           // of the middle one
    bool phasesRepeat = false;   // then a later phase isn't further
    struct Stage {
        int number = 1;          // as raiders count them: intermissions apart
        bool intermission = false;
    };
    std::unordered_map<int, Stage> stages;   // by phase
    std::vector<PhaseStart> phases;
    std::vector<NotePhase> notePhases;       // empty: the note counts from the pull, or nobody has looked
    bool noteSinglePhase = false;            // the first
    std::unordered_map<uint32_t, SpellNorm> spells;
};

struct PhaseSpan {
    int phase = 1;
    int32_t startMs = 0;
    int32_t endMs = 0;
};

class EncounterNorms {
public:
    // False when the file is missing or unreadable; nothing is known then
    bool load(const std::string& path);

    // By the combat log's encounter id and difficulty. A difficulty nobody
    // was measured on gives another one's; null when the boss isn't known.
    const EncounterNorm* find(uint32_t encounterId, uint32_t difficulty) const;

private:
    std::unordered_map<uint32_t, std::unordered_map<uint32_t, EncounterNorm>> encounters_;
};

// A pull's phases in time order, the first from its start: one phase when the
// norm names no others. A phase can come back.
std::vector<PhaseSpan> phasesOf(const PullFacts& pull, const EncounterNorm* norm);

}  // namespace progress
