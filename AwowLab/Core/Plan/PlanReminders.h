#pragma once
#include "Core/Plan/PlanSheet.h"

#include <string>

// The plan as a note for Northern Sky Raid Tools, which many raids have already and which says in the fight what somebody
// has to do. Format in Core/Progress/RaidNote.h.
namespace fight_plan {

struct Reminders {
    std::string text;                    // the whole note
    int lines = 0;                       // that say something to somebody
    int nameless = 0;                    // players who have something to do but no name the add-on could know
};

// What each player does by name, and the plan's own sentences for everybody. What the game picks somebody for is not in it,
// for nobody knows whom to tell. Times count from the pull: the add-on doesn't know the stages of a new raid.
Reminders remindersFor(const FightPlan& plan, const PlanSheet& sheet);

}  // namespace fight_plan
