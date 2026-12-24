#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <unordered_set>

#include <rapidjson/document.h>

#include "WarcraftLogsSession.h"
#include "AutoAnnotationTriggerManager.h"
#include "Database/AuraDatabase.h"
#include "Database/CombatDatabase.h"
#include "Database/DeathDatabase.h"
#include "Database/EventDatabase.h"
#include "Database/OutputWriter.h"
#include "Database/SpellCastDatabase.h"
#include "Parser/Include/Actor/ActorMap.h"
#include "StringInterner.h"

// Runs the shipped map rules over every cached fight that has a rule file of
// its own and prints how often each kind of rule fired, next to how often the
// raw report says it should have. Hidden ([.]): it loads whole raid fights,
// which takes a while in a debug build, and it measures rather than checks.
//
//   parity_tests.exe "[mapnotes-survey]"
//
// Each "cast success" rule is also tried as a "cast start" rule. The expected
// count for those is the report's begincast events of that spell, which is
// what a local log has SPELL_CAST_START lines for.
namespace {

namespace fs = std::filesystem;

std::string readAll(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

struct RawCounts {
    std::map<uint32_t, size_t> casts;
    std::map<uint32_t, size_t> begincasts;
};

RawCounts countRaw(const fs::path& fightDir) {
    RawCounts counts;
    for (int page = 1;; ++page) {
        const fs::path file = fightDir / ("page" + std::to_string(page) + ".json");
        if (!fs::exists(file)) break;
        rapidjson::Document doc;
        const std::string text = readAll(file);
        doc.Parse(text.c_str());
        if (!doc.IsArray()) break;
        for (const auto& e : doc.GetArray()) {
            if (!e.HasMember("type") || !e["type"].IsString() || !e.HasMember("abilityGameID")) continue;
            const std::string type = e["type"].GetString();
            const auto spell = static_cast<uint32_t>(e["abilityGameID"].GetInt64());
            if (type == "cast") ++counts.casts[spell];
            else if (type == "begincast") ++counts.begincasts[spell];
        }
    }
    return counts;
}

} // namespace

TEST_CASE("shipped map rules on cached fights", "[.][wcl][mapnotes-survey]") {
    const fs::path root = WCL_CACHE_DIR;
    const fs::path rules = TRIGGERS_DIR;
    if (!fs::exists(root) || !fs::exists(rules)) {
        WARN("no wcl_cache or trigger folder; skipping");
        return;
    }

    size_t totalFired[2] = {0, 0};     // cast success, cast start
    size_t totalExpected[2] = {0, 0};
    size_t startOnInstant = 0;

    for (const auto& report : fs::directory_iterator(root)) {
        if (!report.is_directory() || !fs::exists(report.path() / "report_meta.json")) continue;
        const std::string code = report.path().filename().string();

        warcraftlogs::WarcraftLogsSession session;
        session.setCacheEnabled(true, root.string());
        if (!session.initialize(code) || !session.fetchReport()) continue;

        for (const auto& fight : session.getFights()) {
            const fs::path ruleFile = rules / (fight.name + ".json");
            if (!fs::exists(ruleFile) || !session.isFightCached(fight.id)) continue;

            AutoAnnotationTriggerManager manager;
            REQUIRE(manager.loadFromJson(readAll(ruleFile)));

            // Every cast-success rule again as a cast-start rule, ids kept apart
            std::vector<AutoAnnotationTrigger> triggers = manager.getTriggers();
            std::map<uint64_t, AutoAnnotationTrigger> byId;
            uint64_t nextId = 100000;
            for (const auto& t : manager.getTriggers()) {
                if (t.timing != TriggerTiming::OnCastSuccess) continue;
                AutoAnnotationTrigger start = t;
                start.id = nextId++;
                start.timing = TriggerTiming::OnCastStart;
                triggers.push_back(start);
            }
            for (const auto& t : triggers) byId[t.id] = t;
            manager.clearTriggers();
            REQUIRE(manager.deserializeTriggersFromJson(
                AutoAnnotationTriggerManager::serializeTriggersToJson(triggers, nullptr)));

            ExtractedData data = session.loadFight(fight.id);

            EventDatabase eventDb;
            eventDb.loadEvents(data.actorEvents);
            SpellCastDatabase castDb;
            castDb.loadSpellCasts(data.spellCastEvents);
            auto summonOwners = OutputWriter::buildSummonPetToOwnerMap(data);
            ActorMap actorMap = OutputWriter::buildActorMap(data);
            CombatDatabase combatDb;
            combatDb.loadFromActorMap(&actorMap, &summonOwners);
            DeathDatabase deathDb;
            deathDb.loadEvents(data.deathEvents, data.resurrectEvents, &eventDb);

            // Hostile damage whose source has a position track under the same GUID
            std::unordered_set<std::string_view> tracked;
            for (const auto& e : data.actorEvents) tracked.insert(e.source_guid);
            size_t hostileHits = 0, hostileHitsPlaced = 0;
            for (const auto& c : data.combatEvents) {
                if (c.event_type != CombatEventType::DamageDealt) continue;
                const auto src = guidInterner().lookup(c.source_guid_id);
                if (!src.starts_with("Creature-")) continue;
                ++hostileHits;
                if (tracked.contains(src)) ++hostileHitsPlaced;
            }

            // Instant casts of the spells the cast-start rules watch
            std::set<uint32_t> watched;
            for (const auto& t : triggers) {
                if (t.timing == TriggerTiming::OnCastStart) watched.insert(t.spell_id);
            }
            size_t instants = 0;
            for (const auto& c : data.spellCastEvents) {
                if (watched.contains(c.spell_id) && !c.cancelled &&
                    c.start_timestamp_ms == c.end_timestamp_ms) ++instants;
            }

            AuraDatabase auraDb;
            auraDb.loadFromEvents(std::move(data.auraEvents), data.firstSeenTimestamps);

            manager.buildCache(&castDb, &combatDb, &auraDb, &eventDb, &deathDb);

            std::map<std::string, size_t> fired;
            size_t fireCast[2] = {0, 0};
            for (const auto& e : manager.getCachedEvents()) {
                const auto& t = byId[e.triggerId];
                ++fired[std::string(triggerTimingToString(t.timing))];
                if (t.timing == TriggerTiming::OnCastSuccess) ++fireCast[0];
                if (t.timing == TriggerTiming::OnCastStart) ++fireCast[1];
            }

            const RawCounts raw = countRaw(report.path() / ("fight" + std::to_string(fight.id)));
            size_t expect[2] = {0, 0};
            for (const auto& t : triggers) {
                if (t.timing == TriggerTiming::OnCastSuccess) {
                    if (auto it = raw.casts.find(t.spell_id); it != raw.casts.end()) expect[0] += it->second;
                } else if (t.timing == TriggerTiming::OnCastStart) {
                    if (auto it = raw.begincasts.find(t.spell_id); it != raw.begincasts.end()) expect[1] += it->second;
                }
            }

            std::cout << code << " fight" << fight.id << " " << fight.name << "\n";
            for (const auto& [timing, n] : fired) std::cout << "    " << timing << ": " << n << "\n";
            std::cout << "    cast success fired " << fireCast[0] << " of " << expect[0] << " casts in the report\n"
                      << "    cast start fired " << fireCast[1] << " of " << expect[1] << " begincasts in the report"
                      << " (" << instants << " instant casts of those spells)\n"
                      << "    hostile hits with a position track: " << hostileHitsPlaced << " of " << hostileHits << "\n";

            totalFired[0] += fireCast[0];
            totalFired[1] += fireCast[1];
            totalExpected[0] += expect[0];
            totalExpected[1] += expect[1];
            startOnInstant += instants;
        }
    }

    std::cout << "all fights: cast success " << totalFired[0] << " / " << totalExpected[0]
              << ", cast start " << totalFired[1] << " / " << totalExpected[1]
              << " (" << startOnInstant << " instant casts of watched spells)\n";
}
