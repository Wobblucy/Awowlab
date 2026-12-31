#pragma once
#include "Core/Plan/FightPlan.h"

#include <cstddef>
#include <vector>

// The part of the floor a cast hits, and who is there that shouldn't be: a line through whoever it is aimed at, a pool,
// a side of the room that isn't for everybody, or the one place that is safe.
namespace fight_plan {

class PlanSheet;

constexpr double kWholeRoom = 100;       // yards, for a line without a length

struct Area {
    size_t cast = 0;                     // of PlanSheet::casts
    size_t target = 0;                   // of its targets; of one in the middle of them the first
    Spot from, to;                       // the ends of a line; the middle of a circle, twice
    double width = 0;                    // of a line; 0: it is a circle
    double radius = 0;                   // of a cone: how far it reaches, `from` where it starts towards `to`
    double arc = 0;                      // degrees, of a cone
    bool safe = false;                   // it hits those who are not in it
    double since = -1;                   // seconds since it landed; less than 0: not yet
    bool landed() const { return since >= 0; }
    std::vector<size_t> hits;            // players, besides those it is aimed at and those it spares

    bool has(Spot spot) const;
};

bool hasArea(const Cast& cast);
bool sameArea(const Cast& a, const Cast& b);   // but for which way each of its lines goes, and where it moves
bool hasAreas(const FightPlan& plan);
// Those there are at this moment. One at people follows them until it lands, when the cast is over or its debuff goes off,
// and hits only then. One on the floor hits as long as it is there.
std::vector<Area> areasAt(const FightPlan& plan, const PlanSheet& sheet, double seconds);
// Everybody they hit in all that time; `cast` is of PlanSheet::casts
std::vector<size_t> hitBy(const FightPlan& plan, const PlanSheet& sheet, size_t cast);
// Those of them who aren't there for a job each go to the nearest spot that is clear, also of whatever else is on the
// floor then. Whether there was anybody to move.
bool moveClear(FightPlan& plan, const std::string& cast);

}  // namespace fight_plan
