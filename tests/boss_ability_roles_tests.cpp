// What each boss ability did to the group, read from a pull: the
// suggestions for map notes come from these roles, so a raid-wide or tank
// ability must never come out as something to draw.
#include <catch2/catch_test_macros.hpp>

#include "Encounter/BossAbilityRoles.h"
#include "Encounter/BossSpellList.h"
#include "BossSpellRule.h"
#include "EventTypes.h"
#include "OutputWriter.h"
#include "Core/StringInterner.h"
#include "Encounter/EncounterScanner.h"
#include "Txttokenizer/Txttokenizer.h"

#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

namespace {

using boss_roles::BossRole;

const char* kBoss = "Creature-0-1-2-3-90001-0000AAAA";

// A small pull built by hand: players, the boss, and what it did
struct Pull {
    ExtractedData data;
    std::vector<std::string> players;

    explicit Pull(int count, int tanks = 1) {
        for (int i = 0; i < count; ++i) {
            const std::string guid = "Player-1-" + std::to_string(1000 + i);
            players.push_back(guid);
            CombatantInfoEvent info;
            info.player_guid = guid;
            info.spec_id = i < tanks ? 73 : 62;
            data.combatantInfoEvents.push_back(info);
        }
        data.hostileGuids.insert(kBoss);
        data.guidToNameMap[kBoss] = "Ssyrath";
    }

    void hit(int player, int32_t t, uint32_t spellId, bool periodic = false) {
        CombatEvent event{};
        event.source_guid_id = guidInterner().intern(kBoss);
        event.target_guid_id = guidInterner().intern(players[static_cast<size_t>(player)]);
        event.timestamp_ms = t;
        event.spell_id = spellId;
        event.amount = 1000;
        event.effective_amount = 1000;
        event.flags = periodic ? CombatEventFlags::Periodic : 0;
        event.event_type = CombatEventType::DamageDealt;
        data.combatEvents.push_back(event);
    }

    void stand(const std::string& guid, int32_t t, float x, float y, float facingRadians = 0.0f) {
        ActorEvent actor;
        actor.source_guid = guidInterner().lookup(guidInterner().intern(guid));
        actor.timestamp_ms = t;
        actor.x_loc = x;
        actor.y_loc = y;
        actor.facing_radians = static_cast<uint16_t>(facingRadians * 10000.0f);
        data.actorEvents.push_back(actor);
    }

    void debuff(int player, int32_t from, int32_t to, uint32_t spellId) {
        AuraEvent on;
        on.target_guid = players[static_cast<size_t>(player)];
        on.source_guid = kBoss;
        on.spell_id = spellId;
        on.aura_type = AuraType::DEBUFF;
        on.timestamp_ms = from;
        on.event_type = AuraEventType::Applied;
        on.stacks = 1;
        data.auraEvents.push_back(on);
        AuraEvent off = on;
        off.timestamp_ms = to;
        off.event_type = AuraEventType::Removed;
        data.auraEvents.push_back(off);
    }
};

}  // namespace

TEST_CASE("players hit standing together make a soak, sized from where they stood", "[boss_roles]") {
    Pull pull(10);
    for (int cast = 0; cast < 3; ++cast) {
        const int32_t t = 10000 + cast * 30000;
        // Five players within a few yards of each other
        for (int p = 1; p <= 5; ++p) {
            pull.stand(pull.players[static_cast<size_t>(p)], t, 100.0f + static_cast<float>(p), 50.0f);
            pull.hit(p, t + p * 20, 7001);
        }
        // The rest elsewhere, not hit
        for (int p = 6; p < 10; ++p) pull.stand(pull.players[static_cast<size_t>(p)], t, 160.0f, 90.0f);
        pull.stand(kBoss, t, 130.0f, 40.0f);
    }
    const auto roles = boss_roles::classify(pull.data);
    const auto* soak = roles.find(7001);
    REQUIRE(soak);
    CHECK(soak->role == BossRole::Soak);
    CHECK(soak->players == 5);
    CHECK(soak->matched == 3);
    CHECK(soak->radius >= 4.0f);
    CHECK(soak->radius <= 12.0f);
    CHECK(soak->casterName == "Ssyrath");
    CHECK(boss_roles::drawsOnMap(soak->role));
}

TEST_CASE("a debuff on several players at once is a spread", "[boss_roles]") {
    Pull pull(10);
    for (int cast = 0; cast < 4; ++cast) {
        const int32_t t = 5000 + cast * 25000;
        for (int p = 2; p < 5; ++p) pull.debuff(p, t + p * 50, t + 6000, 7002);
    }
    const auto roles = boss_roles::classify(pull.data);
    const auto* spread = roles.find(7002);
    REQUIRE(spread);
    CHECK(spread->role == BossRole::Spread);
    CHECK(spread->players == 3);
    CHECK(spread->matched == 4);
}

TEST_CASE("a hit on players in front of the caster is a frontal", "[boss_roles]") {
    Pull pull(10);
    for (int cast = 0; cast < 2; ++cast) {
        const int32_t t = 20000 + cast * 40000;
        // The boss faces east (0 radians); two players east of it, apart
        pull.stand(kBoss, t, 0.0f, 0.0f, 0.0f);
        pull.stand(pull.players[3], t, 20.0f, 4.0f);
        pull.stand(pull.players[4], t, 25.0f, -20.0f);
        pull.hit(3, t, 7003);
        pull.hit(4, t + 10, 7003);
    }
    const auto roles = boss_roles::classify(pull.data);
    const auto* frontal = roles.find(7003);
    REQUIRE(frontal);
    CHECK(frontal->role == BossRole::Frontal);
    CHECK(frontal->length >= 30.0f);
    CHECK(std::fmod(frontal->length, 5.0f) == 0.0f);
    // The widest hit is 39 degrees off the facing: a 90 degree cone
    CHECK(frontal->angle == 90.0f);
}

TEST_CASE("an ability that hits everyone is raid-wide and never drawn", "[boss_roles]") {
    Pull pull(10);
    for (int cast = 0; cast < 3; ++cast) {
        const int32_t t = 15000 + cast * 45000;
        for (int p = 0; p < 10; ++p) {
            pull.stand(pull.players[static_cast<size_t>(p)], t, static_cast<float>(p), 0.0f);
            pull.hit(p, t + p * 10, 7004);
        }
    }
    const auto roles = boss_roles::classify(pull.data);
    const auto* wide = roles.find(7004);
    REQUIRE(wide);
    // Everyone stands within a few yards here too: raid-wide wins over soak
    CHECK(wide->role == BossRole::RaidWide);
    CHECK_FALSE(boss_roles::drawsOnMap(wide->role));
}

TEST_CASE("an ability on the tank is never drawn", "[boss_roles]") {
    Pull pull(10, 2);
    for (int cast = 0; cast < 5; ++cast) pull.hit(cast % 2, 3000 + cast * 9000, 7005);
    const auto roles = boss_roles::classify(pull.data);
    const auto* tank = roles.find(7005);
    REQUIRE(tank);
    CHECK(tank->role == BossRole::Tank);
    CHECK_FALSE(boss_roles::drawsOnMap(tank->role));
}

TEST_CASE("ticks on players who don't carry the debuff are a pool", "[boss_roles]") {
    Pull pull(10);
    for (int tick = 0; tick < 8; ++tick) pull.hit(4 + tick % 2, 30000 + tick * 1000, 7006, true);
    // A dot that is on the player is not a pool
    pull.debuff(6, 50000, 60000, 7007);
    for (int tick = 0; tick < 8; ++tick) pull.hit(6, 50500 + tick * 1000, 7007, true);
    const auto roles = boss_roles::classify(pull.data);
    const auto* pool = roles.find(7006);
    REQUIRE(pool);
    CHECK(pool->role == BossRole::Pool);
    CHECK(pool->durationMs >= 5000);
    const auto* dot = roles.find(7007);
    REQUIRE(dot);
    CHECK(dot->role != BossRole::Pool);
}

TEST_CASE("a pull without positions makes no soak or frontal", "[boss_roles]") {
    Pull pull(10);
    for (int cast = 0; cast < 3; ++cast) {
        for (int p = 1; p <= 4; ++p) pull.hit(p, 10000 + cast * 30000 + p, 7008);
    }
    const auto roles = boss_roles::classify(pull.data);
    CHECK_FALSE(roles.hasPositions);
    const auto* ability = roles.find(7008);
    REQUIRE(ability);
    CHECK(ability->role == BossRole::None);
}

// --- Real pulls ------------------------------------------------------------------

namespace {

const char* kArchive = R"(C:\Program Files (x86)\World of Warcraft\_retail_\Logs\warcraftlogsarchive\)";

// One pull of a real log, read through a mapping (the raid logs are over a
// gigabyte). Empty when the log isn't on this machine.
struct RealPull {
    std::string buffer;
    ExtractedData data;
    std::string name;
    bool loaded = false;

    RealPull(const std::string& file, size_t encounter) {
        const std::string path = std::string(kArchive) + file;
        if (!std::filesystem::exists(path)) return;
        HANDLE handle = CreateFileA(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle == INVALID_HANDLE_VALUE) return;
        LARGE_INTEGER size{};
        GetFileSizeEx(handle, &size);
        HANDLE mapping = CreateFileMappingA(handle, nullptr, PAGE_READONLY, 0, 0, nullptr);
        const char* view = mapping ? static_cast<const char*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0)) : nullptr;
        if (view) {
            const auto segments = EncounterScanner::scanForEncountersLightweight(view, static_cast<size_t>(size.QuadPart));
            if (encounter < segments.size()) {
                const EncounterSegment& segment = segments[encounter];
                name = segment.encounterName;
                buffer.assign(view + segment.startByteOffset, segment.endByteOffset - segment.startByteOffset);
                loaded = true;
            }
            UnmapViewOfFile(view);
        }
        if (mapping) CloseHandle(mapping);
        CloseHandle(handle);
        if (!loaded) return;
        tokenized_segment tokenizer;
        auto lines = tokenizer.tokenize(buffer.data(), buffer.size());
        data = OutputWriter::extractAllEvents(lines);
    }
};

void printRoles(const RealPull& pull, const boss_roles::PullRoles& roles) {
    static const char* names[] = {"none", "raid-wide", "tank", "spread", "soak", "frontal", "pool"};
    std::cout << pull.name << " positions=" << roles.hasPositions << "\n";
    for (const auto& a : roles.abilities) {
        const auto spell = pull.data.spellNameMap.find(a.spellId);
        std::cout << "  " << a.spellId << " " << (spell != pull.data.spellNameMap.end() ? spell->second : "?") << " ("
                  << a.casterName << ") " << names[static_cast<int>(a.role)] << " occ=" << a.occasions
                  << " matched=" << a.matched << " players=" << a.players << " r=" << a.radius << " len=" << a.length
                  << " angle=" << a.angle << " dur=" << a.durationMs << "\n";
    }
}

}  // namespace

// Prints every ability's role for a pull named by AWOWLAB_ROLES_LOG and
// AWOWLAB_ROLES_ENCOUNTER, for checking the tests below against a log
TEST_CASE("print the roles of a pull", "[.boss_roles_print]") {
    const char* file = std::getenv("AWOWLAB_ROLES_LOG");
    const char* encounter = std::getenv("AWOWLAB_ROLES_ENCOUNTER");
    if (!file || !encounter) return;
    RealPull pull(file, static_cast<size_t>(std::atoi(encounter)));
    REQUIRE(pull.loaded);
    printRoles(pull, boss_roles::classify(pull.data));
}

// The owner's own pulls, read only. Each test skips when its log isn't here.
TEST_CASE("Heroic Twin Fangs: the tank hit and the spread debuff", "[boss_roles][reallog]") {
    RealPull pull("Archive-WoWCombatLog-102326_213454.txt", 6);
    if (!pull.loaded) SKIP("log not on this machine");
    REQUIRE(pull.name == "The Twin Fangs");
    const auto roles = boss_roles::classify(pull.data);
    CHECK(roles.hasPositions);
    const auto* deluge = roles.find(1289237);   // Caustic Deluge
    REQUIRE(deluge);
    CHECK(deluge->role == BossRole::Tank);
    const auto* debuff = roles.find(1310096);
    REQUIRE(debuff);
    CHECK(debuff->role == BossRole::Spread);
    CHECK(debuff->players >= 2);
}

TEST_CASE("Mythic Coiled Altar: a soak, and raid-wide and tank hits never drawn", "[boss_roles][reallog]") {
    RealPull pull("Archive-WoWCombatLog-102226_213056.txt", 18);
    if (!pull.loaded) SKIP("log not on this machine");
    REQUIRE(pull.name == "The Coiled Altar");
    const auto roles = boss_roles::classify(pull.data);
    const auto* erasure = roles.find(1287722);   // Spirit Erasure
    REQUIRE(erasure);
    CHECK(erasure->role == BossRole::Soak);
    CHECK(erasure->radius >= 4.0f);
    CHECK(erasure->radius <= 12.0f);
    const auto* rupture = roles.find(1299838);   // Venom Rupture, on everyone at once
    REQUIRE(rupture);
    CHECK(rupture->role == BossRole::RaidWide);
    CHECK_FALSE(boss_roles::drawsOnMap(rupture->role));
    const auto* sever = roles.find(1312630);     // Soul Sever
    REQUIRE(sever);
    CHECK(sever->role == BossRole::Tank);
    CHECK_FALSE(boss_roles::drawsOnMap(sever->role));
}

TEST_CASE("A key: what hits the whole group is never drawn", "[boss_roles][reallog]") {
    RealPull pull("Archive-WoWCombatLog-101926_190319.txt", 3);
    if (!pull.loaded) SKIP("log not on this machine");
    const auto roles = boss_roles::classify(pull.data);
    const auto* claws = roles.find(1306338);     // Ravenous Claws
    REQUIRE(claws);
    CHECK(claws->role == BossRole::Tank);
    const auto* shot = roles.find(1297876);      // Triple Shot
    REQUIRE(shot);
    CHECK(shot->role == BossRole::RaidWide);
    for (const auto& ability : roles.abilities) {
        if (ability.role == BossRole::RaidWide || ability.role == BossRole::Tank) {
            CHECK_FALSE(boss_roles::drawsOnMap(ability.role));
        }
    }
}

TEST_CASE("every spell of the guide and the pull is listed once", "[boss_spells]") {
    const std::filesystem::path file = std::filesystem::temp_directory_path() / "awowlab_guide_spells_test.json";
    {
        std::ofstream out(file, std::ios::binary);
        out << R"({"spells":{},"abilities":{"77":[
            {"spell":100,"caster":"Boss","kind":"script","drawnBy":103},
            {"spell":101,"caster":"Boss","kind":"debuff","of":100},
            {"spell":102,"caster":"Boss","kind":"target","raid":true,"logged":false}]}})";
    }
    const boss_spells::GuideSpells guide = boss_spells::loadGuideSpells(file.string());
    std::filesystem::remove(file);
    REQUIRE(guide.count(77) == 1);
    REQUIRE(guide.at(77).size() == 3);
    CHECK(guide.at(77)[0].kind == boss_spells::SpellKind::Script);
    CHECK(guide.at(77)[0].drawnById == 103);
    CHECK(guide.at(77)[1].parentId == 100);
    CHECK(guide.at(77)[2].wholeRaid);
    CHECK_FALSE(guide.at(77)[2].logged);

    boss_spells::BossSpell debuff;
    debuff.spellId = 101;
    debuff.caster = "Add";
    debuff.debuff = true;
    boss_spells::BossSpell hit = debuff;
    hit.debuff = false;
    hit.hit = true;
    boss_spells::BossSpell other;
    other.spellId = 900;
    other.caster = "Add";
    other.cast = true;
    const auto list = boss_spells::listSpells(guide.at(77), {debuff, hit, other});
    REQUIRE(list.size() == 4);
    CHECK_FALSE(list[0].seen());
    CHECK(list[1].debuff);
    CHECK(list[1].hit);
    CHECK(list[1].caster == "Boss");   // the guide's name for it stays
    CHECK(list[3].spellId == 900);
    CHECK_FALSE(list[3].inGuide);

    CHECK(boss_spells::loadGuideSpells("no such file.json").empty());
}

TEST_CASE("each season's boss abilities are found, the newest first", "[boss_spells]") {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "awowlab_hint_files_test";
    std::filesystem::create_directories(dir);
    for (const char* name : {"boss_spell_hints_12.1.json", "boss_spell_hints_12.2.json", "season_encounters.json"}) {
        std::ofstream(dir / name) << "{}";
    }
    const std::vector<std::string> files = boss_spells::hintFiles(dir.string());
    std::filesystem::remove_all(dir);
    REQUIRE(files.size() == 2);
    CHECK(files[0].ends_with("boss_spell_hints_12.2.json"));
    CHECK(files[1].ends_with("boss_spell_hints_12.1.json"));
    CHECK(boss_spells::hintFiles("no such folder").empty());
}

TEST_CASE("a listed spell starts as a rule on the event that shows it", "[boss_spells]") {
    using boss_spells::SpellKind;
    boss_spells::BossSpell spell;
    spell.spellId = 5;
    spell.caster = "Boss";
    const auto timing = [&spell] { return map_notes::ruleForSpell(spell).timing; };

    // Not in the pull: by what the game data says
    spell.kind = SpellKind::Debuff;
    CHECK(timing() == TriggerTiming::DuringDebuff);
    spell.kind = SpellKind::Buff;
    CHECK(timing() == TriggerTiming::DuringBuff);
    spell.kind = SpellKind::Target;
    CHECK(timing() == TriggerTiming::OnCastSuccess);
    CHECK(map_notes::ruleForSpell(spell).anchor == TriggerAnchor::Target);
    spell.wholeRaid = true;
    CHECK(map_notes::ruleForSpell(spell).anchor == TriggerAnchor::Caster);

    // The pull's own events win
    spell.kind = SpellKind::Script;
    spell.debuff = true;
    CHECK(timing() == TriggerTiming::DuringDebuff);
    spell.debuff = false;
    spell.hit = true;
    CHECK(timing() == TriggerTiming::OnDamage);
    spell.cast = true;
    CHECK(timing() == TriggerTiming::OnCastSuccess);
    CHECK(map_notes::ruleForSpell(spell).spell_id == 5);
    CHECK(map_notes::ruleForSpell(spell).creature_name == "Boss");
}

TEST_CASE("the Adventure Guide's role and size win where it draws on the map", "[boss_roles][journal]") {
    const std::filesystem::path file = std::filesystem::temp_directory_path() / "awowlab_journal_hints_test.json";
    {
        std::ofstream out(file, std::ios::binary);
        out << R"({"version":"12.1","spells":{
            "100":{"role":"soak","yards":9.0,"drawnBy":101},
            "200":{"role":"frontal","yards":25.0,"angle":60.0},
            "300":{"role":"raid"}}})";
    }
    const boss_roles::JournalHints hints = boss_roles::loadJournalHints(file.string());
    std::filesystem::remove(file);
    REQUIRE(hints.count(100) == 1);
    REQUIRE(hints.count(101) == 1);   // the spell the log shows for it

    boss_roles::PullRoles roles;
    boss_roles::BossAbility seenAs101;
    seenAs101.spellId = 101;
    seenAs101.role = boss_roles::BossRole::Spread;
    seenAs101.radius = 5.0f;
    boss_roles::BossAbility frontal;
    frontal.spellId = 200;
    boss_roles::BossAbility raidWide;
    raidWide.spellId = 300;
    raidWide.role = boss_roles::BossRole::Soak;   // the log's reading stands: the journal draws nothing
    roles.abilities = {seenAs101, frontal, raidWide};

    boss_roles::applyJournal(roles, hints);
    CHECK(roles.abilities[0].role == boss_roles::BossRole::Soak);
    CHECK(roles.abilities[0].radius == 9.0f);
    CHECK(roles.abilities[0].fromJournal);
    CHECK(roles.abilities[1].role == boss_roles::BossRole::Frontal);
    CHECK(roles.abilities[1].length == 25.0f);
    CHECK(roles.abilities[1].angle == 60.0f);
    CHECK(roles.abilities[2].role == boss_roles::BossRole::Soak);
    CHECK_FALSE(roles.abilities[2].fromJournal);

    CHECK(boss_roles::loadJournalHints("no such file.json").empty());
}
