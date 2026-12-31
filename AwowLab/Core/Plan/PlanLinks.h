#pragma once
#include "Core/Plan/FightPlan.h"

#include <cstddef>
#include <span>
#include <string>
#include <vector>

// People a boss links to each other, who have to stand so that no two of their lines cross. The game links them in a
// ring: each to the next, and the last to the first.
namespace fight_plan {

class PlanSheet;

constexpr double kLinksLast = 8;         // seconds, when the plan doesn't say

struct Crossing {
    size_t a = 0, b = 0;                 // lines, each named after whom it starts from
    Spot at;
};

// How many lines so many people have
size_t linesOf(size_t people);
// Where the lines of a ring cross. Two that end at the same person don't.
std::vector<Crossing> crossingsOf(std::span<const Spot> ring);

// The linked people of a cast, one ring for each name its jobs have
struct Ring {
    std::vector<size_t> jobs;            // of PlanSheet::jobs, in the order they are linked
    double from = 0;                     // when the lines come,
    double due = 0;                      // when nothing should cross any more,
    double until = 0;                    // and until when they are drawn
};
std::vector<Ring> ringsOf(const FightPlan& plan, const PlanSheet& sheet);

// Where they are at that moment, whoever they will be
std::vector<Spot> spotsOf(const FightPlan& plan, const PlanSheet& sheet, const Ring& ring, double seconds);

}  // namespace fight_plan
