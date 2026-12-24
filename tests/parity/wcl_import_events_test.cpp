#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <string>
#include <unordered_set>
#include <vector>

#include "Adapter/WclToAwowAdapter.h"
#include "WarcraftLogsSession.h"
#include "StringInterner.h"

// What an imported fight hands the map rules has to be what a local log of the
// same pull would: hard casts with their start, instants without one, and each
// spawn of an add kept apart. These pin that with small hand-written pages, and
// against the cached reports where the shape of real replies matters.
namespace {

// Report metadata for the hand-written pages: one player, one boss, one add
// that the fight spawns more than once.
constexpr const char* kMetadata = R"({
    "report_code": "TEST",
    "fights": [{"id": 1, "name": "Test", "startTime": 1000, "endTime": 100000}],
    "actors": [
        {"id": 1, "name": "Tank", "type": "Player", "subType": "Warrior"},
        {"id": 2, "name": "Boss", "type": "NPC", "subType": "Boss", "gameID": 5000},
        {"id": 3, "name": "Venom Leech", "type": "NPC", "subType": "NPC", "gameID": 5001}
    ]
})";

struct Import {
    warcraftlogs::WclToAwowAdapter adapter;
    warcraftlogs::WclReportMetadata metadata;

    Import() { metadata = adapter.parseReportMetadata(std::string(kMetadata)); }

    // Each string is one page; the fight is closed after the last.
    ExtractedData load(const std::vector<std::string>& pages) {
        adapter.resetFightState();
        std::vector<ExtractedData> converted;
        for (const auto& page : pages) {
            converted.push_back(adapter.convertEvents(page, metadata, 1000));
        }
        ExtractedData merged = warcraftlogs::WclToAwowAdapter::mergePages(converted);
        adapter.finishFight(metadata, merged);
        return merged;
    }

    std::string guid(int32_t actorId) const { return metadata.actorIdToGuid.at(actorId); }
};

std::vector<SpellCastEvent> castsOf(const ExtractedData& data, uint32_t spellId) {
    std::vector<SpellCastEvent> out;
    for (const auto& c : data.spellCastEvents) {
        if (c.spell_id == spellId) out.push_back(c);
    }
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) {
        return a.start_timestamp_ms < b.start_timestamp_ms;
    });
    return out;
}

// A cached Mythic+ run whose adds come in numbered spawns, loaded once for
// every case that reads it. Null when the cache does not have it.
const ExtractedData* cachedDungeonRun() {
    namespace fs = std::filesystem;
    static const ExtractedData* loaded = [] () -> const ExtractedData* {
        const fs::path root = WCL_CACHE_DIR;
        const std::string code = "Xa9djWv2qDnzNLm3";
        const int32_t fightId = 6;
        if (!fs::exists(root / code / ("fight" + std::to_string(fightId)) / "page1.json")) return nullptr;

        warcraftlogs::WarcraftLogsSession session;
        session.setCacheEnabled(true, root.string());
        if (!session.initialize(code) || !session.fetchReport()) return nullptr;
        static ExtractedData data = session.loadFight(fightId);
        return &data;
    }();
    return loaded;
}

} // namespace

TEST_CASE("an instant cast has no start of its own and a hard cast keeps its start",
          "[wcl][adapter][cast]") {
    Import import;
    const ExtractedData data = import.load({R"([
        {"timestamp": 2000, "type": "cast", "sourceID": 2, "targetID": 1, "abilityGameID": 100},
        {"timestamp": 3000, "type": "begincast", "sourceID": 2, "targetID": -1, "abilityGameID": 200},
        {"timestamp": 5500, "type": "cast", "sourceID": 2, "targetID": 1, "abilityGameID": 200}
    ])"});

    const auto instant = castsOf(data, 100);
    REQUIRE(instant.size() == 1);
    CHECK(instant[0].is_instant());
    CHECK(instant[0].start_timestamp_ms == 1000);

    const auto hard = castsOf(data, 200);
    REQUIRE(hard.size() == 1);
    CHECK_FALSE(hard[0].is_instant());
    CHECK_FALSE(hard[0].cancelled);
    CHECK(hard[0].start_timestamp_ms == 2000);
    CHECK(hard[0].end_timestamp_ms == 4500);
}

TEST_CASE("a cast that begins on one page and lands on the next is one hard cast",
          "[wcl][adapter][cast]") {
    // A raid fight is forty pages, so this happens about forty times a pull.
    // Each page used to start with no casts in progress: the begincast became
    // a cancelled cast ending at 0 and the cast an instant.
    Import import;
    const ExtractedData data = import.load({
        R"([{"timestamp": 9000, "type": "begincast", "sourceID": 2, "targetID": -1, "abilityGameID": 300}])",
        R"([{"timestamp": 11000, "type": "cast", "sourceID": 2, "targetID": -1, "abilityGameID": 300}])"});

    const auto casts = castsOf(data, 300);
    REQUIRE(casts.size() == 1);
    CHECK_FALSE(casts[0].cancelled);
    CHECK(casts[0].start_timestamp_ms == 8000);
    CHECK(casts[0].end_timestamp_ms == 10000);
}

TEST_CASE("two spawns of an add casting the same spell are two casts",
          "[wcl][adapter][cast]") {
    Import import;
    const ExtractedData data = import.load({R"([
        {"timestamp": 2000, "type": "begincast", "sourceID": 3, "sourceInstance": 1, "targetID": -1, "abilityGameID": 400},
        {"timestamp": 2500, "type": "begincast", "sourceID": 3, "sourceInstance": 2, "targetID": -1, "abilityGameID": 400},
        {"timestamp": 4000, "type": "cast", "sourceID": 3, "sourceInstance": 1, "targetID": 1, "abilityGameID": 400},
        {"timestamp": 4500, "type": "cast", "sourceID": 3, "sourceInstance": 2, "targetID": 1, "abilityGameID": 400}
    ])"});

    const auto casts = castsOf(data, 400);
    REQUIRE(casts.size() == 2);
    CHECK(casts[0].actor_guid == import.guid(3) + "-1");
    CHECK(casts[0].start_timestamp_ms == 1000);
    CHECK(casts[0].end_timestamp_ms == 3000);
    CHECK(casts[1].actor_guid == import.guid(3) + "-2");
    CHECK(casts[1].start_timestamp_ms == 1500);
    CHECK(casts[1].end_timestamp_ms == 3500);
    CHECK_FALSE(casts[0].cancelled);
    CHECK_FALSE(casts[1].cancelled);
}

TEST_CASE("a cast given up ends where the local parser would end it", "[wcl][adapter][cast]") {
    Import import;
    const ExtractedData data = import.load({R"([
        {"timestamp": 2000, "type": "begincast", "sourceID": 2, "targetID": -1, "abilityGameID": 500},
        {"timestamp": 2600, "type": "cast", "sourceID": 2, "targetID": 1, "abilityGameID": 100},
        {"timestamp": 3000, "type": "begincast", "sourceID": 2, "targetID": -1, "abilityGameID": 600},
        {"timestamp": 7000, "type": "damage", "sourceID": 1, "targetID": 2, "abilityGameID": 1, "amount": 10}
    ])"});

    // An off-GCD cast of something else does not end the cast in progress;
    // the next begincast does, there and then
    const auto first = castsOf(data, 500);
    REQUIRE(first.size() == 1);
    CHECK(first[0].cancelled);
    CHECK(first[0].start_timestamp_ms == 1000);
    CHECK(first[0].end_timestamp_ms == 2000);

    // One still going when the fight ends stops with the last event, not at 0
    const auto last = castsOf(data, 600);
    REQUIRE(last.size() == 1);
    CHECK(last[0].cancelled);
    CHECK(last[0].start_timestamp_ms == 2000);
    CHECK(last[0].end_timestamp_ms == 6000);
}

TEST_CASE("damage keeps the spawn of the add that dealt or took it", "[wcl][adapter][instance]") {
    Import import;
    const ExtractedData data = import.load({R"([
        {"timestamp": 2000, "type": "damage", "sourceID": 3, "sourceInstance": 12, "targetID": 1,
         "abilityGameID": 700, "hitType": 1, "amount": 50, "resourceActor": 1, "x": 100, "y": 200,
         "hitPoints": 10, "maxHitPoints": 10},
        {"timestamp": 2100, "type": "damage", "sourceID": 1, "targetID": 3, "targetInstance": 12,
         "abilityGameID": 1, "hitType": 1, "amount": 70},
        {"timestamp": 2200, "type": "heal", "sourceID": 3, "sourceInstance": 4, "targetID": 3,
         "targetInstance": 4, "abilityGameID": 800, "amount": 5},
        {"timestamp": 2300, "type": "damage", "sourceID": 3, "sourceInstance": 12, "targetID": 1,
         "abilityGameID": 1, "hitType": 7, "amount": 0}
    ])"});

    const std::string leech12 = import.guid(3) + "-12";
    const std::string leech4 = import.guid(3) + "-4";

    REQUIRE(data.combatEvents.size() == 3);
    CHECK(guidInterner().lookup(data.combatEvents[0].source_guid_id) == leech12);
    CHECK(guidInterner().lookup(data.combatEvents[0].target_guid_id) == import.guid(1));
    CHECK(guidInterner().lookup(data.combatEvents[1].target_guid_id) == leech12);
    CHECK(guidInterner().lookup(data.combatEvents[2].source_guid_id) == leech4);
    CHECK(guidInterner().lookup(data.combatEvents[2].target_guid_id) == leech4);

    // The same GUID the add's position is filed under
    REQUIRE_FALSE(data.actorEvents.empty());
    CHECK(data.actorEvents[0].source_guid == leech12);
    CHECK(data.actorEvents[0].source_actor == "Venom Leech (12)");

    REQUIRE(data.missedEvents.size() == 1);
    CHECK(data.missedEvents[0].source_guid == leech12);
    CHECK(data.missedEvents[0].source_name == "Venom Leech (12)");
}

TEST_CASE("cached fights: hostile damage and positions name the same units",
          "[wcl][cache][instance]") {
    const ExtractedData* cached = cachedDungeonRun();
    if (!cached) {
        WARN("cached fight not present; skipping");
        return;
    }
    const ExtractedData& data = *cached;

    std::unordered_set<std::string_view> placed;
    for (const auto& e : data.actorEvents) placed.insert(e.source_guid);

    size_t hostile = 0, spawned = 0, unplaced = 0;
    for (const auto& c : data.combatEvents) {
        const auto src = guidInterner().lookup(c.source_guid_id);
        if (!src.starts_with("Creature-")) continue;
        ++hostile;
        // "Creature-0-0-0-0-<actor>-<spawn>" has six dashes
        if (std::count(src.begin(), src.end(), '-') == 6) ++spawned;
        if (!placed.contains(src)) ++unplaced;
    }
    INFO("hostile hits " << hostile << ", from numbered spawns " << spawned
         << ", from units with no positions " << unplaced);
    REQUIRE(hostile > 0);
    CHECK(spawned > 0);
    // A unit can deal damage without carrying a position on any event; that
    // is rare, where a lost spawn number made it most of the add damage
    CHECK(unplaced * 20 < hostile);
}

TEST_CASE("cached whole fights hold the enemy side without a hostility argument",
          "[wcl][cache][hostility]") {
    // The fight query uses the default view, Friendlies. These are the enemy
    // events map rules read, found in a reply to that query.
    const ExtractedData* cached = cachedDungeonRun();
    if (!cached) {
        WARN("cached fight not present; skipping");
        return;
    }
    const ExtractedData& data = *cached;

    size_t enemyCasts = 0, enemyHardCasts = 0, enemyOnPlayer = 0, enemyAuraOnEnemy = 0;
    for (const auto& c : data.spellCastEvents) {
        if (!c.actor_guid.starts_with("Creature-")) continue;
        ++enemyCasts;
        if (!c.is_instant()) ++enemyHardCasts;
    }
    for (const auto& c : data.combatEvents) {
        if (guidInterner().lookup(c.source_guid_id).starts_with("Creature-") &&
            guidInterner().lookup(c.target_guid_id).starts_with("Player-")) ++enemyOnPlayer;
    }
    for (const auto& a : data.auraEvents) {
        if (a.source_guid.starts_with("Creature-") && a.target_guid.starts_with("Creature-")) ++enemyAuraOnEnemy;
    }
    INFO("enemy casts " << enemyCasts << " (hard " << enemyHardCasts << "), enemy hits on players "
         << enemyOnPlayer << ", enemy auras on enemies " << enemyAuraOnEnemy);
    CHECK(enemyCasts > 0);
    CHECK(enemyHardCasts > 0);
    CHECK(enemyOnPlayer > 0);
    CHECK(enemyAuraOnEnemy > 0);
}

TEST_CASE("cached fights: imported bosses are known as bosses", "[wcl][cache][boss]") {
    // WarcraftLogs sends a boss as type NPC with subType Boss
    const ExtractedData* cached = cachedDungeonRun();
    if (!cached) {
        WARN("cached fight not present; skipping");
        return;
    }
    CHECK_FALSE(cached->bossNpcIds.empty());
}
