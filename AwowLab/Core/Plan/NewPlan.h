#pragma once
#include "Core/Plan/PlanSheet.h"

#include <functional>
#include <span>
#include <string>

namespace fight_plan {

// A raid boss somebody can start a plan for from nothing
struct RaidBoss {
    uint32_t encounter;
    const char* name;                // in English, as the Adventure Guide has it
    uint32_t npc;                    // which finds its model
    double middleX;                  // of its arena, as FightPlan has it
    double middleY;
};
std::span<const RaidBoss> raidBosses();      // of the season, in the order the raid has them

struct NewPlan {
    RaidBoss boss{};
    std::string bossName;
    std::string stage;               // empty for a boss without stages
    double phase = 0;
    uint16_t difficulty = 16;
    int tanks = 2;
    int healers = 4;
    int melee = 6;
    int ranged = 8;
    // What somebody is called until they get a name: the first tank, the second mage
    std::function<std::string(Role role, uint16_t spec, int number)> nameOf;
};

// A minute with the boss in the middle of the room and everybody around it, and nothing going on yet
FightPlan startEmpty(const NewPlan& wanted);

// The boss's casts, stages and adds, and who each cast needs, out of a plan that has nobody in it. Those come with the app,
// one for each boss and difficulty that was seen in a log: see tools/planner/make_timeline.py. The plan begins with the
// stage it has by now. `nameOf`: what a spell is called here; empty when that isn't known.
void addTimeline(FightPlan& plan, const FightPlan& timeline, const std::function<std::string(uint32_t spell)>& nameOf);

}  // namespace fight_plan
