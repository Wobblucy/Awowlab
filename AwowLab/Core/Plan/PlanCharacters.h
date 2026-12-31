#pragma once
#include "Core/Plan/PlanEdit.h"

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// Who else is in a fight besides the raid and its boss: old bosses, friends and adds, that a cast brings or somebody puts
// there, with how they look, when they come and go, their health and the effects they have on them
namespace fight_plan {

struct Character {
    enum class Is : uint8_t { Enemy, Boss, Friend };
    std::string name;
    uint32_t body = 0;               // as in EnemyBody; 0: nothing is known of how they look
    Is is = Is::Enemy;
    bool theBoss = false;            // the fight's own, maybe in another shape
    uint32_t art = 0;                // what is drawn for one who has no body: a spell's effect, called
    std::string artName;
    int count = 1;                   // that come at once
    double lasts = 0;                // seconds until they leave; 0: they stay for the stage, and who fights the raid dies in it
    bool dies = true;

    bool operator==(const Character&) const = default;
};

bool isOf(const Enemy& enemy, const Character& who);   // one of them, or who looked like them when they came
bool isThereAt(const FightPlan& plan, const Enemy& enemy, double t);
// There for one cast, which it does itself, as a copy of the boss is
bool isForItsCast(const FightPlan& plan, const Enemy& enemy);
// The boss of the fight that is there then, or else the first; null without one
const Enemy* bossAt(const FightPlan& plan, double t);

// Somebody comes in, as many as there are of them, until the stage is over. Without a spot each stands beside the boss
// where nobody else does. Their ids.
Names bringIn(FightPlan& plan, const Character& who, const Moment& from, std::optional<Spot> at = {});
// Whoever of them does something from `t` on for so long: one who is there and has nothing else to do, or a new one
std::string whoDoes(FightPlan& plan, const Character& who, double t, double seconds);
void removeEnemy(FightPlan& plan, const std::string& id);   // with their casts; not the last boss
bool canRemove(const FightPlan& plan, const std::string& id);

Character::Is kindOf(const Enemy& enemy);
void setKind(FightPlan& plan, const std::string& id, Character::Is is);   // there is always a boss
void setComes(FightPlan& plan, const std::string& id, Moment from);
void setLeaves(FightPlan& plan, const std::string& id, std::optional<Moment> until);   // as healthy as they are then
// Or dead by then: their health goes down in a straight line from when they come. With points in between it is through those.
void setDeadBy(FightPlan& plan, const std::string& id, Moment until);
bool diesInIt(const FightPlan& plan, const Enemy& enemy);

// Percent, in a straight line from one point to the next
double healthOn(const std::vector<std::pair<double, double>>& line, double t);
double healthAt(const FightPlan& plan, const Enemy& enemy, double t);
void setHealth(FightPlan& plan, const std::string& id, double t, double percent);
std::optional<size_t> healthPointAt(const FightPlan& plan, const Enemy& enemy, double t);   // of Enemy::health

// An effect on somebody that no cast of the plan brings; which of FightPlan::marks
size_t putEffect(FightPlan& plan, const Names& who, uint32_t spell, const std::string& name, double t, double seconds);
std::vector<size_t> effectsOn(const FightPlan& plan, const Names& who, double t);

// Cast at an enemy or a friend, and no longer when it is already; or at one more spot on the floor, besides those it goes to already
void aimAtEnemy(FightPlan& plan, const std::string& cast, const std::string& enemy);
void aimAtFloorToo(FightPlan& plan, const std::string& cast, Spot spot);

}  // namespace fight_plan
