#pragma once

#include "Core/Progress/ProgressReport.h"
#include "Core/Progress/RaidNote.h"

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// A raid note held against the pulls: for every cooldown it gives someone,
// how close to its time they used it. Judged like the mistakes in the report:
// older pulls fade, and only what luck is unlikely to explain is claimed.
//
// The plan changes over a season. Every note is kept with its date, and a pull
// is held to the one it was played with. When a note was pasted later than it
// was first used, the pulls tell: from where they fit it better than the one
// before. A line that nobody followed until then may only just have been added,
// so it counts from the first time it was, or from when it was pasted.
namespace progress {

constexpr int32_t kFullCreditMs = 1500;    // this much before or after is on time
constexpr int32_t kHalfCreditMs = 4000;    // from there it falls evenly, to half here, and beyond there is none
constexpr int32_t kOffTimeMs = 30000;  // up to here it is early or late, beyond it wasn't for this

constexpr float creditFor(int32_t offMs) {
    const int32_t off = offMs < 0 ? -offMs : offMs;
    if (off <= kFullCreditMs) return 1.0f;
    return off > kHalfCreditMs ? 0.0f : 1.0f - 0.5f * static_cast<float>(off - kFullCreditMs) / static_cast<float>(kHalfCreditMs - kFullCreditMs);
}

enum class Press : uint8_t { OnTime, Early, Late, None };

// A pull without full credit
struct Miss {
    Press press = Press::None;
    int32_t offMs = 0;                 // from when it was due, below 0 before it
};

// One cooldown of one player at one moment of the fight
struct Assignment {
    float phase = 1.0f;                // as the note counts them
    int32_t atMs = 0;                  // into that phase
    uint32_t spellId = 0;
    uint32_t bossSpellId = 0;          // what it is for, 0 when the note doesn't say
    int player = 0;                    // index into ProgressReport::players

    int due = 0;                       // pulls that got to it with them alive
    int dead = 0;                      // and with them dead by then, which isn't counted against it
    int onTime = 0, early = 0, late = 0, none = 0;
    bool neverCast = false;            // in no pull at all: maybe another spell than they play
    bool tooOften = false;             // cast all the time, so being on time means nothing
    bool notYet = false;               // never near this time, in pulls from before the note was pasted
    int since = -1;                    // the first pull it counts in, when earlier ones got there; into ProgressReport::pulls
    std::optional<int32_t> wasAtMs;    // when it was due in the note before, if it has been moved
    int movedIn = -1;                  // the first pull with it moved, -1 when there is none yet
    std::optional<int32_t> usuallyMs;  // from when it is due to when they press it, the middle one

    Course course;                     // of the credit lost
    bool standsOut = false;            // for certain far more than the raid's other cooldowns
    std::vector<float> byNight;        // the share of credit lost, -1 for a night without it
    std::vector<Moment> missed;        // when it was due, where it wasn't on time, the newest first
    std::vector<Miss> how;             // for each of `missed`

    bool judged() const { return due > 0 && !neverCast && !tooOften && !notYet; }
};

struct Assignments {
    std::vector<Assignment> list;      // by phase, then time
    int cooldowns = 0;                 // lines with a spell
    int texts = 0;                     // lines with only a text: nothing in a log to hold them against
    int groups = 0;                    // lines for a raid group, which a log doesn't have
    int unplaced = 0;                  // lines in a phase that isn't known
    std::vector<std::string> strangers;    // names in none of the pulls
    int notes = 0;                     // with the ones before
    int since = -1;                    // the first pull played with this one, -1 when there is none yet
};

// Where a note's phases start in a pull, the first at 0, in time order
using NoteStarts = std::vector<std::pair<float, int32_t>>;

// For each pull. How a boss's phases are counted comes from the norm. Where
// that doesn't know, the note tells it: the boss casts its lines are for show
// which moment they count from. Phases that stay unknown are left out.
std::vector<NoteStarts> placePhases(const RaidNote& note, const std::vector<const PullFacts*>& pulls, const EncounterNorm* norm);

// A plan nobody wrote down: the raid's big cooldowns that are used at the same
// moment in most pulls that get there, as a note. Lately counts for more.
RaidNote habitsOf(const std::vector<PullFacts>& pulls, const EncounterNorm* norm, const ProgressReport& report);

// `pulls` are those `report` was built from; `notes` are the raid's for this
// boss, the oldest first. The list is the last one's. What can be claimed is
// added to the report's findings; without `claims` it only counts, for habits.
Assignments judge(const std::vector<DatedNote>& notes, const std::vector<PullFacts>& pulls, const EncounterNorm* norm, ProgressReport& report,
                  bool claims = true);
// One note that all pulls were played with
Assignments judge(const RaidNote& note, const std::vector<PullFacts>& pulls, const EncounterNorm* norm, ProgressReport& report,
                  bool claims = true);

}  // namespace progress
