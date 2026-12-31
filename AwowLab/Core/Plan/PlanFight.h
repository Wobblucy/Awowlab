#pragma once
#include "Core/Plan/FightPlan.h"
#include "Database/EventTypes.h"

#include <deque>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace fight_plan {

// How the people of a key frame got there
struct Walk {
    double leaves = 0;               // when the first of them sets off
    double there = 0;                // when the last of them has arrived
    bool late = false;               // it said "there by" and somebody couldn't make it
    int latecomers = 0;              // how many of them
};

// Somebody follows a key frame from one moment on
struct Told {
    double from = 0;
    double until = 0;
    size_t move = 0;                 // of FightPlan::moves
    bool ends = false;               // the key frame has an end
    bool back = false;               // and sends them back then
    double due = 0;                  // the key frame's own moment
};

// Which of somebody's key frames counts, of a list by when they begin: one whose end is still to come before the others,
// then the one with the latest moment, of two at once the one with an end. Those that are over count too, for people stay
// where they were left.
template <class List, class AsTold>
auto countsAt(const List& list, double t, AsTold asTold) -> decltype(list.data()) {
    decltype(list.data()) best = nullptr;
    bool bestHolds = false;
    std::pair<double, bool> latest;
    for (const auto& one : list) {
        const Told told = asTold(one);
        if (told.from > t) break;
        const bool holds = told.ends && t < told.until;
        if (!holds && (told.ends ? told.back : t >= told.until)) continue;
        if (best && (holds != bestHolds ? bestHolds : !holds && std::pair(told.due, told.ends) < latest)) continue;
        best = &one;
        bestHolds = holds;
        latest = {told.due, told.ends};
    }
    return best;
}

// EnemyBody, for the replay
struct ChosenBody {
    int32_t fromMs = 0;
    uint32_t body = 0;
    float size = 1;
};

// A plan acted out: the same data a log gives, so the replay, the boss's effects and Play Along take it as any pull
struct PlannedFight {
    std::unique_ptr<std::deque<std::string>> names;  // what the string views in `data` point into
    std::unique_ptr<ExtractedData> data;
    std::string notes;                               // the rules that draw what the plan shows, as a trigger file's text
    std::vector<Walk> walks;                         // of the plan's key frames, in its order
    std::map<std::string, std::string_view, std::less<>> guids;   // of its players and enemies, by their ids in it
    std::unordered_map<std::string, std::vector<ChosenBody>> bodies;   // of enemies who have some, by guid
    std::map<std::string, std::vector<Told>, std::less<>> told;   // what each of them follows, by its beginning
    std::map<std::string, std::vector<std::pair<double, double>>, std::less<>> rests;   // from when until when no key frame
                                                     // has a player anywhere, and they do what FightPlan::between says
};

// For a plan that readPlan accepted
PlannedFight playPlan(const FightPlan& plan);

// Where one of the `people` of a key frame stands, from its middle
Spot placeIn(const Move& move, size_t one, size_t people);

// The same number from 0 to 1 for the same text, on every PC
double chanceOf(std::string_view text);

}  // namespace fight_plan
