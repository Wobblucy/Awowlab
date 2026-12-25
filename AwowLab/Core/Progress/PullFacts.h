#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// What the progress report card needs to know about one pull: who was hit by
// what and when, who died to what, which cooldowns went out and how far the
// boss got. Read straight from the pull's part of a combat log, without
// building the replay's data, and small enough to keep for every pull of a
// season. All times are milliseconds into the pull.
namespace progress {

// Stand-ins for damage the log gives no spell id for
constexpr uint32_t kMeleeSpell = 1;
constexpr uint32_t kFallingSpell = 3;
constexpr uint32_t kEnvironmentSpell = 4;

// Hits of one spell on one player close together, at most kRunMs from the
// first to the last. A fully absorbed hit counts; a miss doesn't.
struct HitRun {
    int32_t startMs = 0;
    int32_t lastMs = 0;
    uint32_t hits = 0;
};
constexpr int32_t kRunMs = 5000;

struct SpellHits {
    uint32_t spellId = 0;
    std::vector<HitRun> runs;    // in time order
};

struct SpellCasts {
    uint32_t spellId = 0;
    std::vector<int32_t> atMs;   // in time order
};

struct PlayerFacts {
    std::string guid;
    std::string name;            // "Name-Realm", as the log has it
    uint16_t specId = 0;
    // From when to when they were alive; more than one after a resurrection
    std::vector<std::pair<int32_t, int32_t>> alive;
    std::vector<SpellHits> hits;     // from enemies and the surroundings
    // Only spells cast rarely enough to be a cooldown (see kCooldownGapMs)
    std::vector<SpellCasts> casts;
    std::vector<uint32_t> often;     // cast too often for that, lowest first

    bool aliveAt(int32_t ms) const;
};
// A spell cast more often than this on average isn't kept as a cooldown
constexpr int32_t kCooldownGapMs = 20000;

struct DeathFact {
    int32_t atMs = 0;
    uint16_t player = 0;         // index into PullFacts::players
    uint32_t spellId = 0;        // the killing blow, 0 when the log shows none
};

// An enemy spell that hit players
struct EnemySpell {
    uint32_t id = 0;
    std::string name;            // in the log's language
    uint32_t waves = 0;          // how many separate times it landed
    uint8_t widePercent = 0;     // how much of the living raid a wave usually hit
    bool raidToo = false;        // the raid hits enemies with it as well: a player under enemy control
};

// The first times an enemy cast something or gained or lost an effect.
// Phases are found from these.
enum class MarkKind : uint8_t { CastStart, Cast, Gained, Lost };
struct EnemyMark {
    MarkKind kind = MarkKind::Cast;
    uint32_t spellId = 0;
    std::vector<int32_t> atMs;   // the first kMarkTimes, in time order
};
constexpr size_t kMarkTimes = 6;

// An enemy with a lot of health, as last seen
struct EnemyUnit {
    uint32_t npcId = 0;
    int64_t maxHealth = 0;
    int64_t health = 0;
};

struct PullFacts {
    // Set by whoever reads the pull; the log's own text doesn't repeat them
    uint32_t encounterId = 0;
    uint32_t difficulty = 0;     // the game's numbering
    bool kill = false;

    int64_t startedAtMs = 0;     // the log's own clock, as if it were UTC
    int32_t durationMs = 0;
    int self = -1;                      // who wrote the log, among `players`; -1 when it doesn't say
    std::vector<PlayerFacts> players;
    std::vector<DeathFact> deaths;      // in time order
    std::vector<EnemySpell> spells;
    std::vector<EnemyMark> marks;
    std::vector<EnemyUnit> units;       // the most health first

    const EnemySpell* spell(uint32_t id) const;
};

// The clock a log line starts with, "10/15/2026 21:49:56.111-6", in
// milliseconds as if it were UTC; 0 when it doesn't start with one
int64_t clockOf(std::string_view line);

// `text` is the pull's lines, from after ENCOUNTER_START to before ENCOUNTER_END
PullFacts readPull(std::string_view text);

// For keeping on disk. `unpack` is false for anything `pack` of this version
// didn't write.
std::string pack(const PullFacts& facts);
bool unpack(std::string_view bytes, PullFacts& out);

}  // namespace progress
