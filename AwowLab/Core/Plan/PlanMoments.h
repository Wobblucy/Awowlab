#pragma once
#include "Core/Plan/FightPlan.h"

#include <set>
#include <string>
#include <string_view>
#include <vector>

// What the files that change plans share
namespace fight_plan {

template <typename Fn>
void eachMoment(FightPlan& plan, Fn fn) {
    const auto maybe = [&](std::optional<Moment>& moment) {
        if (moment) fn(*moment);
    };
    for (Cast& cast : plan.casts) fn(cast.at);
    for (FightStage& stage : plan.stages) fn(stage.at);
    for (Enemy& enemy : plan.enemies) {
        fn(enemy.from);
        maybe(enemy.until);
        for (auto& [at, percent] : enemy.health) fn(at);
        for (EnemyBody& body : enemy.bodies) fn(body.from);
    }
    for (Mark& mark : plan.marks) fn(mark.at);
    for (Move& move : plan.moves) {
        fn(move.at);
        maybe(move.until);
    }
    for (Death& death : plan.deaths) {
        fn(death.at);
        maybe(death.back);
    }
    for (WorldMarker& marker : plan.markers) {
        fn(marker.at);
        maybe(marker.until);
    }
}

// Not a name of anybody or anything in the plan
bool isTaken(const FightPlan& plan, std::string_view id);
Spot turned(Spot spot, double degrees);          // clockwise around the middle
std::string newId(const FightPlan& plan, const std::string& prefix);   // "cast3"
// Nobody and nothing has these names any more, and what was only for them goes too
void forget(FightPlan& plan, std::vector<std::string> gone);
// For a new key frame, so the order its people arrive in is its own
uint32_t nextNumber(const FightPlan& plan);

}  // namespace fight_plan
