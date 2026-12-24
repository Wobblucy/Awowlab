// What Map notes lists as the enemies' own spells.
#include <catch2/catch_test_macros.hpp>
#include "Color/ActorColorGenerator.h"
#include "Core/HostileSpellCollector.h"
#include "../AwowLab/Database/AuraDatabase.h"

#include <algorithm>
#include <string>
#include <vector>

TEST_CASE("A buff with no known source is an enemy's only on an enemy", "[hostile_spells]") {
    const std::string player = "Player-1";
    const std::string boss = "Creature-0-0-0-0-60";
    UnitFlags friendly = UnitFlags::parse("0x511");
    UnitFlags hostile = UnitFlags::parse("0x10a48");
    REQUIRE(hostile.isHostile());
    REQUIRE_FALSE(friendly.isHostile());

    ActorColorGenerator actors;
    actors.cacheActorInfo(player, ActorType{}, friendly);
    actors.cacheActorName(player, "Someone");
    actors.cacheActorInfo(boss, ActorType{}, hostile);
    actors.cacheActorName(boss, "The Boss");

    std::vector<AuraEvent> events;
    const auto buff = [&](const std::string& target, const std::string& source, uint32_t spell) {
        events.push_back({.target_guid = target, .source_guid = source, .spell_id = spell, .spell_name = "Buff",
                          .aura_type = AuraType::BUFF, .timestamp_ms = 1000,
                          .event_type = AuraEventType::Applied, .stacks = 1});
    };
    buff(player, "", 22812);                   // Barkskin in an old snapshot
    buff(boss, "", 500);                       // The boss's own, in the same
    buff(boss, boss, 501);
    buff(player, boss, 502);                   // Given to a player by the boss
    buff(player, "0000000000000000", 503);     // The room's, as logs write it
    buff(player, player, 504);
    AuraDatabase auras;
    auras.loadFromEvents(std::move(events), {});

    std::vector<uint32_t> found;
    for (const HostileCreatureSpells& enemy : HostileSpellCollector().collect(nullptr, &auras, nullptr, nullptr, &actors)) {
        found.insert(found.end(), enemy.buff_ids.begin(), enemy.buff_ids.end());
    }
    std::sort(found.begin(), found.end());
    CHECK(found == std::vector<uint32_t>{500, 501, 502, 503});
}
