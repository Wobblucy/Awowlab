#pragma once

#include "Core/Progress/EncounterNorms.h"
#include "Core/Progress/ProgressTrend.h"
#include "Core/Progress/PullFacts.h"

#include <cstdint>
#include <string>
#include <vector>

// The progress report card: every pull of one boss put together, to show who
// keeps making the same mistake. What counts as a mistake comes from how
// often a spell hits players in kills (EncounterNorms); without that, only
// the group's own pulls can say. Older pulls fade (ProgressTrend), so someone
// who learned it is left alone, however bad the first night was, and what the
// report claims (`findings`) is only what luck is unlikely to explain.
namespace progress {

struct ReportOptions {
    int32_t shortestMs = 60000;      // a pull shorter than this was called off
    // Nothing counts after this many deaths: the pull is lost and people stop
    // trying. 0 takes a fifth of the group, 4 in Mythic.
    int lostAfterDeaths = 0;
    int firstDeaths = 2;             // how many deaths of a pull count as early
};

enum class MechanicKind : uint8_t {
    Mistake,      // hits hardly anyone in a kill
    TooLong,      // everyone gets some; this is about getting much more
};

// Where to look in the replay
struct Moment {
    uint16_t pull = 0;               // index into ProgressReport::pulls
    int32_t atMs = 0;
};

struct Mechanic {
    MechanicKind kind = MechanicKind::Mistake;
    std::vector<uint32_t> spells;    // several ids with one name are one mechanic
    std::string name;                // in the log's language
    int pulls = 0;                   // in how many pulls it happened to anyone
    // A share of pulls (0 to 1) for a mistake, hits a minute for TooLong:
    float usual = 0.0f;              // in kills, by other guilds
    float ours = 0.0f;               // the middle one of this raid, tanks apart
    float high = 0.0f;               // TooLong: only the upper tenth in kills get more
    float assigned = 0.0f;           // the share of hits, tanks apart, that were someone's job and aren't in the players' figures

    // Kills can't tell whose job it was, so next to those figures they say nothing
    bool likeKills() const { return assigned < 0.1f; }
};

struct Cell {
    // Mistake: the pulls it happened in. TooLong: the pulls with more than
    // the upper tenth's share.
    int pulls = 0;
    float perMinute = 0.0f;          // TooLong: over all pulls
    Course course;                   // over the pulls that got to it
    bool standsOut = false;          // for certain far more than the others and than in kills
    bool theirJob = false;           // tanks, for what hits tanks in kills: not counted
    int assigned = 0;                // hits at a moment they are hit at in nearly every pull: left out of all of this
    // By night: a share of the pulls that got to it for a mistake, hits a
    // minute for TooLong; -1 for a night without any
    std::vector<float> byNight;
    std::vector<Moment> moments;     // the first of each pull, the newest first
};

struct KillerCount {
    uint32_t spellId = 0;
    std::string name;                // in the log's language, empty when it doesn't say
    int count = 0;
};

struct PlayerRow {
    std::string guid;
    std::string name;                // without the realm
    uint16_t specId = 0;             // the one they played most
    int pulls = 0;
    float minutes = 0.0f;            // alive, while pulls still counted
    bool tank = false;
    int earlyDeaths = 0;             // among the first to die
    Course early;
    bool earlyStandsOut = false;
    std::vector<int> earlyByNight;   // -1 for a night they weren't there
    std::vector<int> pullsByNight;
    std::vector<KillerCount> killers;    // of the early deaths, the most often first
    std::vector<Moment> deathMoments;    // the newest first
    std::vector<Cell> cells;         // one for each of ProgressReport::mechanics
};

struct PullLine {
    size_t source = 0;               // index into what `build` was given
    int64_t startedAtMs = 0;
    int32_t durationMs = 0;
    int32_t countedMs = 0;           // when it was lost, or its end
    int night = 0;
    bool kill = false;
    int phase = 1;                   // the one it ended in
    EncounterNorm::Stage stage;      // the same, as raiders count them
    float healthPercent = 100.0f;    // the boss's, at the end
};

struct NightLine {
    int64_t startedAtMs = 0;
    int pulls = 0;
    int best = 0;                    // index into ProgressReport::pulls
};

enum class FindingKind : uint8_t {
    PlayerNeedsHelp,
    PlayerLearned,
};

// What the pulls say for certain
struct Finding {
    static constexpr int kEarlyDeaths = -1;
    FindingKind kind = FindingKind::PlayerNeedsHelp;
    int mechanic = 0;                // of ProgressReport::mechanics, or kEarlyDeaths
    int player = 0;
    double luck = 0.0;               // how likely luck alone would do it
    int assignment = -1;             // of Assignments::list, for a cooldown the raid's note gives them; `mechanic` says nothing then
};

struct ProgressReport {
    bool measured = false;           // kills of this boss are known to compare with
    std::vector<PullLine> pulls;     // the oldest first
    std::vector<NightLine> nights;
    std::vector<Mechanic> mechanics; // mistakes, then too long, the most telling first
    std::vector<PlayerRow> players;  // who stands out in the most columns first, then by early deaths of late
    std::vector<Finding> findings;   // by kind, the most certain first
    int tooShort = 0;                // pulls left out
    int self = -1;                   // the player who wrote the newest log, among `players`
};

// `pulls` in any order; the same pull from two logs counts once
ProgressReport build(const std::vector<PullFacts>& pulls, const EncounterNorm* norm, const ReportOptions& options = {});

// Whether `a` went further than `b`: a kill, then the later phase, then the
// boss's health, then the time
// `phasesRepeat`: the fight goes back and forth, so only health tells
bool wentFurther(const PullLine& a, const PullLine& b, bool phasesRepeat = false);

}  // namespace progress
