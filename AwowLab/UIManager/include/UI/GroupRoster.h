#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

struct IndexedPlayer;

// The columns a group's players are shown in. Multi-spec is a player the
// report lists by class only, because they played more than one spec in it.
enum class RosterColumn : uint8_t { Tank, Healer, Melee, Ranged, MultiSpec, Count };

// Each column's players as their class colours (packed like IM_COL32),
// grouped so a class's players sit together
using Roster = std::array<std::vector<uint32_t>, static_cast<size_t>(RosterColumn::Count)>;

// A class's colour from its WarcraftLogs name ("DemonHunter"); grey for a
// name that isn't a class
uint32_t classColour(const std::string& className);

// The same from a spec id
uint32_t specColour(uint16_t specId);

// A spec's class in WarcraftLogs spelling ("DemonHunter"); empty when unknown
std::string specClassName(uint16_t specId);

// A pull's group from the fight index, each player in their role's column
Roster buildRoster(const std::vector<IndexedPlayer>& players);

// The same in four lines: tanks, healers, melee and ranged, with the
// multi-spec players on the shorter of the last two
using GroupLines = std::array<std::vector<uint32_t>, 4>;
// `multiSpec` (may be null) gets how many those were
GroupLines groupLines(const std::vector<IndexedPlayer>& players, int* multiSpec = nullptr);
