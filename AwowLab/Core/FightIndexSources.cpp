#include "Core/FightIndexSources.h"
#include "Database/EventTypes.h"
#include "Parser/Include/Parser/SpecializationColors.h"
#include "warcraftlogs_manager/include/Models/Report.h"

#include <rapidjson/document.h>

#include <algorithm>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

std::vector<IndexedPull> indexedPullsFromReport(const warcraftlogs::Report& report) {
    std::unordered_map<int32_t, const warcraftlogs::Actor*> actorsById;
    for (const auto& actor : report.actors) actorsById[actor.id] = &actor;

    // The report's first player names a group whose pull doesn't list them
    std::string reportLead;
    for (const auto& actor : report.actors) {
        if (actor.type == warcraftlogs::ActorType::Player) {
            reportLead = actor.name;
            break;
        }
    }

    std::vector<IndexedPull> pulls;
    for (const warcraftlogs::Fight& fight : report.fights) {
        IndexedPull pull;
        pull.fightId = fight.id;
        pull.startMs = static_cast<int32_t>(fight.startTime);
        pull.startedAtMs = report.startTime > 0 ? report.startTime + fight.startTime : 0;
        pull.durationMs = static_cast<int32_t>(fight.duration());
        pull.encounterId = static_cast<uint32_t>(std::max(0, fight.encounterID));
        pull.name = fight.name;
        pull.difficulty = static_cast<uint32_t>(std::max(0, fight.difficulty));
        pull.keystone = static_cast<uint32_t>(std::max(0, fight.keystoneLevel));
        pull.kill = fight.kill;

        // The actor's icon names its spec ("Priest-Holy"), or only the class
        // when they played more than one in the report
        for (int32_t id : fight.friendlyPlayers) {
            const auto found = actorsById.find(id);
            if (found == actorsById.end() || found->second->type != warcraftlogs::ActorType::Player) continue;
            const warcraftlogs::Actor& actor = *found->second;
            IndexedPlayer player;
            player.className = actor.subType;
            const size_t dash = actor.icon.find('-');
            if (dash != std::string::npos) {
                player.specId = parser::specIdFromNames(actor.subType, actor.icon.substr(dash + 1));
            }
            if (pull.lead.empty()) pull.lead = actor.name;
            pull.players.push_back(std::move(player));
        }
        if (pull.lead.empty()) pull.lead = reportLead;
        pulls.push_back(std::move(pull));
    }
    return pulls;
}

std::vector<IndexedPlayer> indexedPlayersFromEventsPage(const std::string& pageJson) {
    std::vector<IndexedPlayer> players;
    rapidjson::Document doc;
    if (doc.Parse(pageJson.c_str()).HasParseError()) return players;
    // A page is the events array, or an object holding it as "data"
    const rapidjson::Value* events = &doc;
    if (doc.IsObject() && doc.HasMember("data") && doc["data"].IsArray()) events = &doc["data"];
    if (!events->IsArray()) return players;

    std::unordered_set<int64_t> seen;
    for (const auto& event : events->GetArray()) {
        if (!event.IsObject()) continue;
        const auto type = event.FindMember("type");
        if (type == event.MemberEnd() || !type->value.IsString() ||
            std::string_view(type->value.GetString()) != "combatantinfo") {
            continue;
        }
        const auto spec = event.FindMember("specID");
        const auto source = event.FindMember("sourceID");
        if (spec == event.MemberEnd() || !spec->value.IsUint() || source == event.MemberEnd() ||
            !source->value.IsInt64() || !seen.insert(source->value.GetInt64()).second) {
            continue;
        }
        IndexedPlayer player;
        player.specId = static_cast<uint16_t>(spec->value.GetUint());
        player.className = parser::wclClassName(player.specId);
        if (!player.className.empty()) players.push_back(std::move(player));
    }
    return players;
}

std::vector<IndexedPlayer> indexedPlayersFromCombatants(const std::vector<CombatantInfoEvent>& combatants) {
    std::vector<IndexedPlayer> players;
    players.reserve(combatants.size());
    // A player can appear twice when the pull's info is logged again
    std::unordered_set<std::string> seen;
    for (const CombatantInfoEvent& combatant : combatants) {
        if (combatant.spec_id == 0 || !seen.insert(combatant.player_guid).second) continue;
        IndexedPlayer player;
        player.specId = combatant.spec_id;
        player.className = parser::wclClassName(combatant.spec_id);
        players.push_back(std::move(player));
    }
    return players;
}
