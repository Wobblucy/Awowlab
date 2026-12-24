#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "AwlUI/Widgets.h"

class AuraDatabase;
class SpellCastDatabase;
class SpellIconLoader;

// A player's cooldowns drawn as spell icons in their state now: ready,
// cooling with a wedge and a short countdown, active while their buff is up,
// plain for a dead player. Shared by Raid cooldowns and Selected player.
namespace cooldown_icons {

void build(const std::string& guid, const std::vector<uint32_t>& spells, const SpellCastDatabase* casts,
           const AuraDatabase* auras, SpellIconLoader* icons, int32_t nowMs, float size, bool dead,
           std::vector<awlui::SpellIconSpec>& out);

// The tooltip's state line for one of them: "Ready · used once, at 0:48",
// "Ready in 1:12 · last used at 1:28", "Up for 4 more seconds"
struct Use {
    int count = 0;           // casts up to now
    int32_t lastMs = -1;     // log time of the last, or -1
};
Use usesOf(const std::string& guid, uint32_t spellId, const SpellCastDatabase* casts, int32_t nowMs);
std::string stateLine(const awlui::SpellIconSpec& icon, const Use& use, int32_t pullStartMs);

}  // namespace cooldown_icons
