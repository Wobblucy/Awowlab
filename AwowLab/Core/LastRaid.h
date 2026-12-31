#pragma once
#include "Core/Benchmark/LivePullBridge.h"

#include <cstdint>
#include <filesystem>
#include <vector>

namespace awow {

// Who was in the latest raid pull of the newest combat log in this folder that has one, by name; empty when there is none.
// Reads the log from its end, and only so much of it as that takes.
std::vector<benchmark::RosterEntry> lastRaidIn(const std::filesystem::path& logs);

// The newest combat log in this folder with a raid pull of this boss in it, or of any with 0; empty when there is none
std::filesystem::path lastLogWith(const std::filesystem::path& logs, uint32_t encounter);

}  // namespace awow
