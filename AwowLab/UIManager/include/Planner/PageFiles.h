#pragma once
#include "Core/Plan/FightPlan.h"

#include <optional>
#include <string>

class SpellIconLoader;

namespace planner {

// The plan as a web page with this PC's floor pictures and icons in it; empty when the app's page file is missing
std::string pageOf(const fight_plan::FightPlan& plan, const SpellIconLoader* icons, std::optional<size_t> stage);

}  // namespace planner
