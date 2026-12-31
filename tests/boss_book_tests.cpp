// What the planner offers to add: every raid boss of the season has its abilities, stage by stage.
#include <catch2/catch_test_macros.hpp>
#include "Core/Plan/NewPlan.h"
#include "Core/SpellNameDatabase.h"
#include "Planner/BossBook.h"

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <set>
#include <string>

using planner::BossBook;

TEST_CASE("every raid boss of the season has abilities to add", "[fight-plan][boss-book]") {
    SpellNameDatabase::instance().setDataDirectory(SPELL_NAMES_DIR);
    spell_facts::Store facts;
    REQUIRE(facts.load(std::string(HASTE_BUFFS_DIR) + "/enemy_spell_facts.json"));
    const bool list = std::getenv("AWL_LIST_BOOK") != nullptr;
    for (const fight_plan::RaidBoss& boss : fight_plan::raidBosses()) {
        const BossBook book = BossBook::read(HASTE_BUFFS_DIR, boss.encounter, 16, facts);
        INFO("encounter " << boss.encounter);
        REQUIRE_FALSE(book.stages.empty());
        size_t entries = 0;
        double before = 0;
        std::set<std::string> names;
        for (const BossBook::Stage& stage : book.stages) {
            entries += stage.entries.size();
            CHECK((stage.phase == 0 || stage.phase > before));
            before = (std::max)(before, stage.phase);
            names.insert(stage.name);
            std::set<uint32_t> spells;
            if (list) std::cout << boss.encounter << " [" << stage.phase << "] " << stage.name << "\n";
            for (const BossBook::Entry& entry : stage.entries) {
                CHECK(spells.insert(entry.ability.spell).second);
                CHECK_FALSE(entry.ability.name.empty());
                CHECK_FALSE(entry.ability.name.starts_with("Spell 1"));
                CHECK(entry.ability.players >= 1);
                CHECK(entry.ability.shows >= 1);
                if (list) {
                    std::cout << "    " << entry.ability.spell << " " << entry.ability.name << " needs " << static_cast<int>(entry.ability.needs) << "x" << entry.ability.players
                              << " cast " << entry.ability.seconds << " shows " << entry.ability.shows << " r " << entry.ability.radius << (entry.ability.fromCaster ? " from caster" : "")
                              << (entry.mythicOnly ? " mythic" : "") << (entry.textOnly ? " text" : "") << "\n";
                }
            }
        }
        CHECK(entries >= 4);
        CHECK(names.size() == book.stages.size());
        CHECK(book.stageCalled("no such stage") == 0);
        CHECK(book.stageCalled(book.stages.back().name) == book.stages.size() - 1);
        // Fewer on an easier difficulty, never others
        const BossBook normal = BossBook::read(HASTE_BUFFS_DIR, boss.encounter, 14, facts);
        size_t fewer = 0;
        for (const BossBook::Stage& stage : normal.stages) fewer += stage.entries.size();
        CHECK(fewer <= entries);
    }
    CHECK(BossBook::read(HASTE_BUFFS_DIR, 1, 16).stages.empty());
    CHECK(BossBook::read("no such folder", 3541, 16).stages.empty());
}

TEST_CASE("the book says what a cast does, on the plan's difficulty", "[fight-plan][boss-book]") {
    SpellNameDatabase::instance().setDataDirectory(SPELL_NAMES_DIR);
    spell_facts::Store facts;
    REQUIRE(facts.load(std::string(HASTE_BUFFS_DIR) + "/enemy_spell_facts.json"));
    const BossBook mythic = BossBook::read(HASTE_BUFFS_DIR, 3540, 16, facts), normal = BossBook::read(HASTE_BUFFS_DIR, 3540, 14, facts);
    const BossBook::Words* sling = mythic.wordsFor(1308551, "");
    REQUIRE(sling);
    CHECK(sling->name == "Crystalline Sling");
    CHECK(mythic.wordsFor(1308555, "") == sling);          // as a log has it
    CHECK(mythic.wordsFor(1308553, "") == sling);          // its debuff
    CHECK(mythic.wordsFor(1, "Crystalline Sling") == sling);
    CHECK(mythic.wordsFor(1, "") == nullptr);
    const auto impact = [](const BossBook& book) { return book.wordsFor(0, "Crystalline Impact")->does; };
    CHECK(impact(mythic).contains("inflicts 529K Fire"));
    CHECK(impact(normal).contains("inflicts 206K Fire"));
    for (const fight_plan::RaidBoss& boss : fight_plan::raidBosses()) {
        const BossBook book = BossBook::read(HASTE_BUFFS_DIR, boss.encounter, 16, facts);
        for (const BossBook::Words& words : book.words) {
            INFO(words.name << ": " << words.does);
            CHECK_FALSE(words.does.contains("K/"));
            if (std::getenv("AWL_LIST_BOOK")) std::cout << boss.encounter << " " << words.spell << " " << words.name << ": art for " << words.seconds << " s\n";
        }
    }
}
