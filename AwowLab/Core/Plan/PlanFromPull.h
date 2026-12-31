#pragma once
#include "Core/Plan/FightPlan.h"
#include "Core/Plan/PlanSpells.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <vector>

struct ExtractedData;

// A first plan from a pull somebody had: the raid as it was, the boss's casts at their times, and what each of them brought
// (see Does) with the spot where somebody was for it. All of it comes from what the log says, by the same rules for every
// boss. What it can't say is left out.
namespace fight_plan {

// What the app knows about the fight and the log doesn't say
struct PullInfo {
    uint32_t encounter = 0;
    std::string boss;                // its name
    uint32_t npc = 0;                // the boss's; 0: not known
    uint16_t difficulty = 16;
    double seconds = 0;
    std::optional<Spot> middle;      // of the arena, in the game's own coordinates: x and y
    // What a spell is called and asks for, and whether it means standing together in it. Never null.
    std::function<BossAbility(uint32_t spell)> ability;
    enum class Soak : uint8_t { Unknown, Yes, No };
    std::function<Soak(uint32_t spell)> soak;

    // Where the stages begin, from the first of these that isn't empty. As somebody set them for this boss:
    struct Stage {
        double at = 0;
        std::string name;
        double phase = 0;            // as FightStage has it
    };
    std::vector<Stage> set;
    // With something an enemy casts, gains or loses:
    struct Sign {
        enum class On : uint8_t { CastStart, Cast, Gained, Lost };
        On on = On::Cast;
        uint32_t spell = 0;
        double plus = 0;             // seconds from that to the stage
        bool firstOnly = false;
        Stage stage;                 // without its moment
    };
    Stage first;                     // the one before any sign
    std::vector<Sign> signs;
    // Or with the first thing only that stage has:
    struct Chapter {
        std::string name;
        double phase = 0;
        std::set<std::string> only;  // names of spells
    };
    std::vector<Chapter> chapters;   // in the order the boss has them
};

// As much of a pull as a plan needs. Seconds from the pull, yards from the middle.
struct PullSketch {
    struct Point {
        double t = 0;
        Spot at;
    };
    using Track = std::vector<Point>;
    struct Person {
        std::string guid;
        std::string name;
        uint16_t spec = 0;
        Track track;
        std::vector<std::pair<double, double>> dead;     // from when until when
    };
    // An enemy that is in the plan: the bosses, and the big adds
    struct Unit {
        std::string name;
        uint32_t npc = 0;
        bool boss = false;
        Track track;
        double from = 0;
        std::optional<double> until; // when it died
        std::optional<size_t> after; // of `casts`: the boss's cast that brings it
        std::optional<Spot> held;    // where somebody held it
    };
    // Something a cast brought, and who had it
    struct Task {
        Does does = Does::Other;
        std::string name;
        std::optional<size_t> person;    // of `people`
        std::optional<size_t> unit;      // of `units`; neither: everyone
        std::vector<std::string> pool;   // the game picked them, out of these groups
        uint32_t debuff = 0;
        double lasts = 0;            // seconds of it
        double by = 0;               // seconds after the cast begins, when they had to be there,
        double until = 0;            // and when it was over
        std::optional<Spot> spot;    // where they were then; none: the log doesn't say
        double size = 0;             // yards from `spot`, for a place many share
        double thrown = 0;           // yards, for a knock: away from `unit`, or from `spot`
    };
    struct Cast {
        size_t by = 0;               // of `units`
        double at = 0;
        double seconds = 0;
        BossAbility ability;
        uint32_t nth = 0;            // of its spell, in its stage
        std::vector<Task> tasks;     // those of a kind in the order of their numbers
    };

    uint32_t encounter = 0;
    std::string boss;
    uint16_t difficulty = 16;
    double seconds = 0;
    uint16_t map = 0;
    double middleX = 0;
    double middleY = 0;
    std::vector<Person> people;      // tanks, healers, melee, ranged
    std::vector<Unit> units;         // the boss first
    std::vector<Cast> casts;         // by time
    std::vector<PullInfo::Stage> stages;     // by time; the first from the start, when there are any
    struct Room {
        double at = 0;
        uint16_t map = 0;            // of the game
    };
    std::vector<Room> rooms;         // by time, that the raid went on to; `map` is the first
    // When most of the raid was thrown somewhere at once. Where anybody was then says nothing about where to stand.
    struct Thrown {
        double from = 0, until = 0;
    };
    std::vector<Thrown> thrown;
    bool places = false;             // the log says where people were
};

PullSketch sketchOf(const ExtractedData& data, const PullInfo& info);

// The plan of a pull, or of a stretch of it, which then begins at 0. A stretch may go from one stage into the next. Everybody starts where they were, comes to each
// spot for it and goes back. Those key frames are marked as rough.
FightPlan planFrom(const PullSketch& sketch, double from, double until, std::string name);

// Where it was at that moment, in a straight line between what the log says; none when that is too long ago
std::optional<Spot> whereWas(const PullSketch::Track& track, double t);

}  // namespace fight_plan
