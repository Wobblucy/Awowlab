#pragma once
#include "Core/Plan/PlanCharacters.h"
#include "Database/Encounter/BossAbilityRoles.h"
#include "Database/Encounter/SpellFacts.h"

#include <cstdint>
#include <string>

namespace fight_plan {

// Who a cast needs, as far as the game's data says
enum class Needs : uint8_t {
    Unknown,                         // it doesn't say: one person, and the planner adds the others
    Players,                         // the game picks this many
    Soak,                            // somebody has to stand in it
    Tank,
    Nobody,                          // it hits everyone, or only does something to the boss
    Floor                            // it lands somewhere
};

struct BossAbility {
    uint32_t spell = 0;
    std::string name;
    Needs needs = Needs::Unknown;
    int players = 1;
    double seconds = 0;              // the cast's own
    double shows = 2;
    double radius = 0;
    double width = 0;                // of the line it goes in; 0: it doesn't
    double arc = 0;                  // degrees, of the cone
    bool fromCaster = false;
    bool onTheSpot = false;          // the boss stands still for it, and what it does goes out from there
    bool forEveryone = false;        // it hits everyone, and the Adventure Guide points it out: where they stand may matter
    std::optional<Character> by;     // who casts it, when that isn't the boss as it always is
    std::vector<Character> brings;
};

// Any of the sources may have nothing on it
BossAbility abilityFrom(uint32_t spell, std::string name, const spell_facts::Spell* facts, const boss_roles::JournalHint* guide, int difficulty);

// The jobs it needs, for a cast that is there already
void addNeeds(FightPlan& plan, const std::string& cast, const BossAbility& ability);
bool needsSomebody(const BossAbility& ability);   // whether the game's data says so

// A cast of it, with its jobs, by whoever does it and with everybody it brings; the cast's id
// The one of that name that was put in last; null when there is none
const Cast* lastLike(const FightPlan& plan, const std::string& name);
bool landsOnFloor(const Cast& cast);
// A spell that is in the plan already comes as it was set up the last time, but for who has it and where it goes
std::string addCast(FightPlan& plan, const BossAbility& ability, double t);

}  // namespace fight_plan
