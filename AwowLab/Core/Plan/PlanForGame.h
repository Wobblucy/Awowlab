#pragma once
#include "Core/Plan/PlanCheck.h"

#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// A plan as a short text for the AwowLab addon, which reads it in the game: who does what, where and when. And what
// somebody missed, which only names the entry of the plan it is about, so both have to be of the same version. The other
// end of this is addon/AwowLab/Read.lua. addon/FORMAT.md says what is in it.
namespace fight_plan {

class PlanSheet;

constexpr size_t kMostGameText = 16000;      // characters: some 66 messages, which take the game about a minute

// The number the game's end finds a player by; the text has no names of players. Without the realm, in any case.
uint32_t gameNameOf(std::string_view name);

// What the game draws an enemy with, for the addon's view from behind a player
struct GameLook {
    uint32_t display = 0;                    // the game's number for how a creature looks
    double height = 0;                       // yards; 0: as big as its model is
};
// Of an enemy with this number, or of this look when the plan says one. Nothing when it isn't known: the addon leaves it out.
using GameLooks = std::function<std::optional<GameLook>(uint32_t npc, uint32_t body)>;

// How long it is, when that is more than kMostGameText
std::expected<std::string, size_t> planForGame(const FightPlan& plan, const PlanSheet& sheet, const GameLooks& looks = {});

struct GameMiss {
    std::string person;                      // the name in the pull
    uint16_t spec = 0;
    struct Time {
        Verdict verdict;
        size_t ago = 0;                      // pulls: 1 for the last one, 0 when nobody knows
    };
    std::vector<Time> times;                 // of one job, at least one. The game shows the first and has room for a few more
    size_t missedIn = 1;                     // pulls
    size_t judgedIn = 1;
};
// Those the text of the plan has no entry for are left out. Empty when none is left, or the plan itself is too long.
// With the same looks as the plan was written with.
std::string missesForGame(const FightPlan& plan, const PlanSheet& sheet, const std::vector<GameMiss>& misses, const GameLooks& looks = {});

}  // namespace fight_plan
