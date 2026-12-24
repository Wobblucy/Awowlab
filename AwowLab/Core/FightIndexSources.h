#pragma once

#include "Core/FightIndex.h"
#include <vector>

struct CombatantInfoEvent;

namespace warcraftlogs {
struct Report;
}

// Turning what the app loads into fight index entries

// A cached report's fights, trash included, each with the players
// WarcraftLogs lists for it and the first of them as the group's lead. A
// player's spec comes from the report's summary, so one who changed spec
// within the report has none.
std::vector<IndexedPull> indexedPullsFromReport(const warcraftlogs::Report& report);

// The players of one parsed pull, from its combatant info: exact specs
std::vector<IndexedPlayer> indexedPlayersFromCombatants(const std::vector<CombatantInfoEvent>& combatants);

// The same from the first page of a fight's cached WarcraftLogs events,
// read directly: each player's combatantinfo event names their spec. For
// fights cached before the index, without converting the whole fight.
std::vector<IndexedPlayer> indexedPlayersFromEventsPage(const std::string& pageJson);
