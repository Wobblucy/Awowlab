#pragma once
#include "Core/Plan/PlanFromPull.h"

#include <cstddef>
#include <optional>
#include <string_view>
#include <vector>

// A pull somebody had, held against a plan: who had each job, and whether they were where the plan wants them. The plan is
// the only rule there is. What the log doesn't say is said to be unknown, never a mistake.
namespace fight_plan {

// Whether both are names of the same character: in any case, with or without the realm
bool isCalled(std::string_view name, std::string_view other);

class PlanSheet;

constexpr double kCloseEnough = 6;       // yards, when a key frame doesn't say
constexpr double kOnTime = 0.5;          // seconds late that nobody would call late
constexpr double kLate = 4;              // seconds after which somebody who comes didn't come for it

struct Verdict {
    enum class Is : uint8_t {
        There,
        Late,                            // by `late` seconds
        Away,                            // `away` yards from where they should be
        Dead,
        Unknown                          // the log doesn't say where they were
    };
    Is is = Is::Unknown;
    size_t job = 0;                      // of PlanSheet::jobs
    size_t cast = 0;                     // of PullSketch::casts
    size_t person = 0;                   // of PullSketch::people
    double at = 0;                       // when they had to be there, seconds into the pull
    Spot planned;                        // in the plan's yards, as `was` is
    std::optional<Spot> was;
    double away = 0;
    double late = 0;

    bool steppedIn = false;              // for somebody who couldn't

    bool missed() const { return is == Is::Late || is == Is::Away; }
};

struct PlanCheck {
    std::vector<Verdict> verdicts;       // by time
    std::vector<size_t> skipped;         // of FightPlan::casts: the pull got further without it. What comes after it in the
                                         // stage may be held against the wrong one.
};

// Which cast of the pull each of the plan's is: the same spell, as often into the same stage
std::vector<std::optional<size_t>> matchCasts(const FightPlan& plan, const PullSketch& sketch);
PlanCheck checkPull(const FightPlan& plan, const PlanSheet& sheet, const PullSketch& sketch);

// What somebody missed in more than one pull: all the times the plan has them do the same thing for the same spell
struct Habit {
    struct Miss {
        size_t pull = 0;
        Verdict verdict;
    };
    std::string person;                  // the name in the pulls
    uint16_t spec = 0;
    std::vector<Miss> misses;            // by pull, then time
    size_t missedIn = 0;                 // pulls
    size_t judgedIn = 0;                 // pulls that got to it, with them alive and the log saying where they were
    size_t job = 0;                      // of PlanSheet::jobs: the one they missed most
};
struct NightCheck {
    std::vector<Habit> habits;           // whoever missed something in the most pulls first
    size_t elsewhere = 0;                // casts that most of the raid did somewhere else than the plan: nobody's own miss
};
// Pulls of one boss
NightCheck checkNight(const FightPlan& plan, const PlanSheet& sheet, const std::vector<PullSketch>& pulls);
// A place in the pull in the plan's yards: they may count from different middles
Spot inPlan(const FightPlan& plan, const PullSketch& sketch, Spot spot);

}  // namespace fight_plan
