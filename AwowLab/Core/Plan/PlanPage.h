#pragma once
#include "Core/Plan/FightPlan.h"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>

// A plan as a web page in one file, for whoever only wants to look at it: it needs neither the app nor the internet.
namespace fight_plan {

struct PageArt {
    struct Floor {
        std::string png;                 // the file's bytes
        double x = 0, y = 0;             // the game's coordinates of its middle
        double high = 0;                 // yards from its upper to its lower edge
    };
    std::map<uint16_t, Floor> floors;    // by room, from 1
    std::function<std::string(uint32_t spell)> icon;     // a png's bytes; empty: there is none
    std::function<uint32_t(uint16_t spec)> colour;       // 0xRRGGBB
};

// `page` is AwowLab/data/plan_page.html, which gets the plan where it says so. Empty when it doesn't.
// With a `stage` it is only about that one, at the times it has in the fight.
std::string pageFor(const FightPlan& plan, const std::string& page, const PageArt& art, std::optional<size_t> stage = std::nullopt);

}  // namespace fight_plan
