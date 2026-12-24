#pragma once

#include "Core/Benchmark/SpellClassification.h"

// The localisation key for each spell and aura role, shared by every screen
// that names a role
namespace benchmark_ui {

const char* castRoleKey(benchmark::CastRole role);
const char* auraRoleKey(benchmark::AuraRole role);

}  // namespace benchmark_ui
