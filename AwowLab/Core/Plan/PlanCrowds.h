#pragma once
#include "Core/Plan/FightPlan.h"

#include <cstddef>
#include <vector>

// Who stands together when something lands, for bosses that count: a big enough group makes one thing, people on their own
// another, and any other number is wrong.
namespace fight_plan {

class PlanSheet;

bool allows(const Crowd& crowd, size_t people);

// Everybody at a cast, or the people a debuff of it is on
struct CrowdCheck {
    size_t cast = 0;                     // of PlanSheet::casts
    std::vector<size_t> jobs;            // of PlanSheet::jobs, the debuffs of a kind; none: it is about everybody
    const Crowd* crowd = nullptr;
    double from = 0;
    double due = 0;                      // when it counts,
    double until = 0;                    // and until when it is shown
};
std::vector<CrowdCheck> crowdChecks(const FightPlan& plan, const PlanSheet& sheet);

struct Huddle {
    std::vector<size_t> people;          // players
    Spot middle;
    double radius = 0;                   // to the one furthest out
    bool right = true;
};
// How they stand at that moment, or stood when it counted. For a debuff only the groups somebody with it is in.
std::vector<Huddle> huddlesOf(const FightPlan& plan, const PlanSheet& sheet, const CrowdCheck& check, double seconds);

}  // namespace fight_plan
