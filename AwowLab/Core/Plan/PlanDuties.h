#pragma once
#include "Core/Plan/PlanSheet.h"

#include <optional>
#include <string>
#include <vector>

// The plan as one player reads it: only the steps they have something to do in, in words.
namespace fight_plan {

struct Duty {
    size_t step = 0;                 // of PlanSheet::steps
    double at = 0;                   // when they have to be there, or when it happens
    double leaves = 0;               // when they set off for it; the same when they don't
    std::vector<size_t> jobs;        // of PlanSheet::jobs: theirs, and for a tank also where an enemy is held
    std::vector<size_t> maybe;       // the first of each kind that the game may pick them for
    std::vector<size_t> moves;       // of FightPlan::moves, without a job
    std::optional<WorldMarker::Is> beside;   // the world marker they go to
};

// By time. A step that has a note is in it for everybody.
std::vector<Duty> dutiesOf(const FightPlan& plan, const PlanSheet& sheet, size_t player);

// "Soak 2", "If it picks you, take one of the 4 spots", "Move with Ranged"
std::vector<std::string> wordsFor(const FightPlan& plan, const PlanSheet& sheet, const Duty& duty, size_t player);

// The plan in stretches of up to `most` seconds for a film each: every stage by itself, a long one cut before a cast
std::vector<std::pair<double, double>> clipsOf(const FightPlan& plan, const PlanSheet& sheet, double most);

// "Debuff x4 - Ranged": who a step is for, in one line
std::string saysOf(const FightPlan& plan, const PlanSheet& sheet, const Step& step);

}  // namespace fight_plan
