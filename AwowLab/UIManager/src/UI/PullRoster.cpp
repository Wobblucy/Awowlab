#include "UI/PullRoster.h"

#include "AwlUI/Format.h"
#include "AwlUI/Theme.h"
#include "Color/ActorColorGenerator.h"
#include "Database/DeathDatabase.h"
#include "Database/SpellCastDatabase.h"
#include "Parser/SpecializationColors.h"
#include "UI/ActorAppearanceSettings.h"

#include <algorithm>

namespace pull_roster {

Role roleOf(uint16_t specId) {
    switch (ActorAppearanceSettings::getRoleFromSpecId(specId)) {
        case ActorRole::Tank: return Role::Tank;
        case ActorRole::Healer: return Role::Healer;
        default: return Role::Damage;
    }
}

std::string specLabel(uint16_t specId) {
    const char* spec = parser::getSpecName(specId);
    const char* wowClass = parser::getWowClassName(parser::getClassFromSpecId(specId));
    std::string label = spec ? spec : "";
    if (wowClass && wowClass[0] && label.find(wowClass) == std::string::npos) label += std::string(" ") + wowClass;
    return label;
}

namespace {
Roster roster;
const SpellCastDatabase* builtFor = nullptr;
size_t builtCount = 0;
}  // namespace

void forgetRoster() {
    roster = Roster{};
    builtFor = nullptr;
    builtCount = 0;
}

const Roster& rosterFor(const SpellCastDatabase* casts, const ActorColorGenerator* colours,
                        const std::unordered_map<std::string_view, std::string_view>* names) {
    if (!colours || !names) return roster;
    // A pull's names can arrive after its casts; rebuild when they do
    if (casts == builtFor && names->size() == builtCount && !roster.players.empty()) return roster;
    builtFor = casts;
    builtCount = names->size();
    roster = Roster{};
    for (const auto& [guid, name] : *names) {
        if (!guid.starts_with("Player-")) continue;
        const uint16_t specId = colours->getSpecId(guid);
        if (specId == 0) {
            ++roster.unknownSpecs;
            continue;
        }
        Player player;
        player.guid = std::string(guid);
        player.name = awlui::format::playerName(std::string(name));
        player.specId = specId;
        player.role = roleOf(specId);
        const parser::ClassColor c = parser::getColorFromSpecId(specId);
        player.colour = awlui::theme::ClassTextColour(ImVec4(c.rf(), c.gf(), c.bf(), 1.0f));
        roster.players.push_back(std::move(player));
    }
    std::sort(roster.players.begin(), roster.players.end(), [](const Player& a, const Player& b) {
        if (a.role != b.role) return a.role < b.role;
        return a.name < b.name;
    });
    return roster;
}

int32_t deadSince(const DeathDatabase* deaths, const SpellCastDatabase* casts, const std::string& guid,
                  int32_t nowMs) {
    if (!deaths) return -1;
    int32_t died = -1;
    for (const DeathEvent* death : deaths->getPlayerDeaths()) {
        if (death->actor_guid == guid && death->timestamp_ms <= nowMs) died = std::max(died, death->timestamp_ms);
    }
    if (died < 0) return -1;
    // A cast after the death means they were brought back
    if (casts) {
        const auto& all = casts->getAllActorCasts();
        const auto it = all.find(guid);
        if (it != all.end()) {
            for (const auto& cast : it->second) {
                if (cast.end_timestamp_ms > died && cast.end_timestamp_ms <= nowMs) return -1;
            }
        }
    }
    return died;
}

}  // namespace pull_roster
