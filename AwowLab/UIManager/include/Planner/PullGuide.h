#pragma once
#include "Core/Plan/PlanFromPull.h"
#include "Database/Encounter/SpellFacts.h"

#include <cstdint>
#include <filesystem>
#include <string>

namespace planner {

// Everything AwowLab knows about a boss that helps to read a pull of it: what its spells are for, where its arena's
// middle is, and how to tell its stages apart, first by what the user has set for it. `data` is the folder of that name
// beside the app; `boss` is its name for the plan.
fight_plan::PullInfo guideTo(const std::filesystem::path& data, const ExtractedData& pull, uint32_t encounter, uint16_t difficulty,
                             double seconds, std::string boss, const spell_facts::Store& facts = spell_facts::store());

}  // namespace planner
