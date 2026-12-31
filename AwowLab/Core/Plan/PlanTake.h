#pragma once
#include "Core/Plan/PlanEdit.h"

#include <optional>
#include <vector>

// Several people on one plan: each works on a copy, and one of them takes over what the others planned, step by step.
namespace fight_plan {

// The players and the boss are called in `theirs` what they are called here. Copies without names call them something else, and
// so does a plan somebody made on their own. Whoever isn't in the plan here is nobody afterwards.
void sameIds(FightPlan& theirs, const FightPlan& plan);

struct TheirStep {
    size_t step = 0;                 // of their PlanSheet::steps
    std::optional<size_t> mine;      // the same one here; none: only they have it
    bool wanted = false;             // nobody has planned it here yet, or looked at what a log had for it
};

// What they planned otherwise, by time. A step they have nothing for isn't in it, and neither is when the boss does something:
// that stays as it is here.
std::vector<TheirStep> theirSteps(const FightPlan& plan, const PlanSheet& sheet, const FightPlan& theirs, const PlanSheet& their);

// These steps become as they have them: who does what, where, and what is said about it. A group that isn't there yet comes along.
void takeSteps(FightPlan& plan, const PlanSheet& sheet, const FightPlan& theirs, const PlanSheet& their, const std::vector<TheirStep>& steps);

}  // namespace fight_plan
