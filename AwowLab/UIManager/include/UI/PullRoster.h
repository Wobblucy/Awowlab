#pragma once

#include <imgui.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

class ActorColorGenerator;
class DeathDatabase;
class SpellCastDatabase;

// The players of the loaded pull, sorted tanks, healers, damage, then by
// name, so lists built from it never move while the replay plays
namespace pull_roster {

enum class Role : uint8_t { Tank, Healer, Damage };

struct Player {
    std::string guid;
    std::string name;        // without the realm
    uint16_t specId = 0;
    Role role = Role::Damage;
    ImVec4 colour;           // the class colour, made light enough to read
};

struct Roster {
    std::vector<Player> players;   // with a known spec
    int unknownSpecs = 0;          // players whose spec isn't in the log
};

// Built once per pull (keyed by the cast database), from the colour
// generator's specs and the log's names
const Roster& rosterFor(const SpellCastDatabase* casts, const ActorColorGenerator* colours,
                        const std::unordered_map<std::string_view, std::string_view>* names);
// The pull is going away: the next one's database can land at the same address
void forgetRoster();

Role roleOf(uint16_t specId);
// "Guardian Druid"
std::string specLabel(uint16_t specId);

// When the player last died at or before `nowMs` and hasn't cast since, or -1
int32_t deadSince(const DeathDatabase* deaths, const SpellCastDatabase* casts, const std::string& guid,
                  int32_t nowMs);

}  // namespace pull_roster
