#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include "WarcraftLogsSession.h"
#include "Storage/ResponseCache.h"
#include "UnifiedSettings.h"
#include "SpellNameDatabase.h"
#include "Utils/ExecutablePath.h"
#include "Core/Benchmark/ClassificationSuggester.h"
#include "Core/Benchmark/ProfileExtractor.h"
#include "Database/EventTypes.h"
#include "Parser/SpecializationColors.h"

namespace fs = std::filesystem;
using namespace benchmark;

namespace {

const char* roleName(CastRole role) {
    switch (role) {
        case CastRole::Filler:          return "Filler";
        case CastRole::ProcConsumer:    return "Proc consumer";
        case CastRole::ResourceSpender: return "Spender";
        case CastRole::MajorCooldown:   return "Major CD";
        case CastRole::MinorCooldown:   return "Minor CD";
        case CastRole::Defensive:       return "Defensive";
        case CastRole::Utility:         return "Utility";
        case CastRole::Ignored:         return "Ignored";
        case CastRole::Trinket:         return "Trinket";
        case CastRole::Cantrip:         return "Cantrip";
        case CastRole::Melee:           return "Melee";
        default:                        return "?";
    }
}

std::string hintText(const SuggesterInput& input, uint32_t spellId) {
    const auto it = input.classSpells.find(spellId);
    if (it == input.classSpells.end()) return "-";
    std::string text = it->second.taught ? "taught" : "not taught";
    if (it->second.defensive) text += " def";
    if (it->second.essential) text += " ess";
    if (it->second.utility) text += " util";
    if (it->second.raid) text += " raid";
    if (it->second.charges) text += " charges";
    return text;
}

} // namespace

// What the role suggestions say for one player of each spec in the cached
// fights, written to role_survey.txt for reading. Reads the cache only: a
// fight that isn't cached is skipped, never fetched.
TEST_CASE("role suggestions across the specs in the cache", "[wcl][roles-survey]") {
    if (!std::getenv("AWL_ROLE_SURVEY")) { WARN("AWL_ROLE_SURVEY not set; skipping"); return; }
    // Another cache folder, to look at one fight
    const char* otherCache = std::getenv("AWL_ROLE_SURVEY_CACHE");
    const fs::path cacheDir = otherCache ? fs::path(otherCache) : fs::path(WCL_CACHE_DIR);
    if (!fs::exists(cacheDir)) { WARN("no wcl_cache at " << cacheDir.string()); return; }

    SettingsCache::instance().initialize();
    auto& spellDb = SpellNameDatabase::instance();
    spellDb.setDataDirectory(SPELL_NAMES_DIR);

    // The suggester reads the game data next to the running program
    const fs::path dataOut = fs::path(awow::getExecutableDirectory()) / "data";
    fs::create_directories(dataOut);
    for (const char* name :
         {"class_spells_12.1.bin", "spell_data_12.1.bin", "class_spells_12.2.bin", "spell_data_12.2.bin"}) {
        fs::copy_file(fs::path(HERO_TALENTS_DIR) / name, dataOut / name, fs::copy_options::overwrite_existing);
    }

    const char* otherOut = std::getenv("AWL_ROLE_SURVEY_OUT");
    std::ofstream out(otherOut ? fs::path(otherOut) : fs::path(PACKAGE_OUT_DIR) / "role_survey.txt");
    std::map<uint16_t, int> specsDone;
    const warcraftlogs::ResponseCache cache(cacheDir);

    for (const auto& report : fs::directory_iterator(cacheDir)) {
        const std::string code = report.path().filename().string();
        if (!report.is_directory() || code == "rankings" || code[0] == '_' || !cache.hasCachedReport(code)) continue;
        for (const auto& fightDir : fs::directory_iterator(report.path())) {
            const std::string folder = fightDir.path().filename().string();
            if (!fightDir.is_directory() || folder.rfind("fight", 0) != 0) continue;
            const int32_t fightId = std::atoi(folder.c_str() + 5);
            if (!cache.hasCachedFightEvents(code, fightId)) continue;

            warcraftlogs::WarcraftLogsSession session;
            session.setCacheEnabled(true, cacheDir.string());
            if (!session.initialize(code) || !session.fetchReport() || !session.isFightCached(fightId)) continue;
            ExtractedData data = session.loadFight(fightId);
            if (data.spellCastEvents.empty()) continue;
            spellDb.loadSpellIds(data.collectAllSpellIds());

            int32_t pullEnd = 0;
            for (const auto& cast : data.spellCastEvents) pullEnd = std::max(pullEnd, cast.end_timestamp_ms);

            for (const auto& info : data.combatantInfoEvents) {
                if (info.spec_id == 0 || specsDone[info.spec_id] > 0) continue;
                const std::string specName = parser::getSpecName(info.spec_id);
                SuggesterInput input =
                    buildSuggesterInput(data, info.player_guid, info.spec_id, specName, pullEnd);
                if (input.casts.size() < 20) continue;
                // As the app does: names the log left out come from the game's list
                input.fallbackName = [&spellDb](uint32_t id) {
                    return spellDb.hasSpellName(id) ? std::string(spellDb.getSpellName(id)) : std::string();
                };
                ++specsDone[info.spec_id];
                const SpecClassification spec = suggestClassifications(input);

                std::string who = info.player_guid;
                if (const auto it = data.guidToNameMap.find(info.player_guid); it != data.guidToNameMap.end()) {
                    who = it->second;
                }
                out << "== " << specName << " (" << info.spec_id << ") " << who << ", report " << code
                    << " fight " << fightId << ", " << (pullEnd / 1000) << "s\n";
                std::vector<const SpellClass*> spells;
                for (const auto& [id, spell] : spec.spells) spells.push_back(&spell);
                std::sort(spells.begin(), spells.end(),
                          [](const SpellClass* a, const SpellClass* b) { return a->observedCasts > b->observedCasts; });
                for (const SpellClass* spell : spells) {
                    const char* name = spellDb.hasSpellName(spell->spellId) ? spellDb.getSpellName(spell->spellId) : "?";
                    out << "  " << name << " (" << spell->spellId << ")  casts " << spell->observedCasts << "  "
                        << roleName(spell->role) << "  basis " << static_cast<int>(spell->basis) << "  ["
                        << hintText(input, spell->spellId) << "]  cd "
                        << (input.cooldownMs.count(spell->spellId) ? input.cooldownMs.at(spell->spellId) / 1000 : -1)
                        << "s\n";
                }
                // Each major cooldown: its cooldown in the game data and the buffs
                // that could be its window, by id or by name
                for (const SpellClass* spell : spells) {
                    if (spell->role != CastRole::MajorCooldown) continue;
                    const auto cd = input.cooldownMs.find(spell->spellId);
                    out << "  WINDOW " << spell->name << " (" << spell->spellId << ") cd "
                        << (cd == input.cooldownMs.end() ? -1 : cd->second / 1000) << "s:";
                    for (const auto& [id, aura] : spec.auras) {
                        if (id == spell->spellId || aura.name == spell->name) {
                            out << " " << id << "=" << static_cast<int>(aura.role);
                        }
                    }
                    out << "\n";
                }
                // The buffs that show over the unit in the scene
                for (const auto& [id, aura] : spec.auras) {
                    if (aura.role != AuraRole::MajorCooldown) continue;
                    const char* name = spellDb.hasSpellName(id) ? spellDb.getSpellName(id) : "?";
                    out << "  NAMEPLATE BUFF " << name << " (" << id << ")  applied " << aura.applications << "\n";
                }
                out << "\n";
            }
        }
    }
    UNSCOPED_INFO(specsDone.size() << " specs surveyed");
    CHECK_FALSE(specsDone.empty());
}
