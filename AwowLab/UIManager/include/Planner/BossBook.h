#pragma once
#include "Core/Plan/PlanSpells.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace planner {

// What a boss can cast, for the planner to pick from: stage by stage as the Boss Previews have it, or without those as
// the Adventure Guide lists it. Comes with AwowLab, so it is there without the game's art.
struct BossBook {
    struct Entry {
        fight_plan::BossAbility ability;
        bool mythicOnly = false;
        bool textOnly = false;           // the previews have nothing to show for it
    };
    struct Stage {
        std::string name;                // may be empty, or a heading such as an enemy's name
        double phase = 0;                // as FightStage has it; 0: only a heading
        std::vector<Entry> entries;
    };
    // What the guide says an ability does, in English like the previews
    struct Words {
        uint32_t spell = 0;
        std::string name, does;          // damage only for this difficulty
        double seconds = 0;              // from the cast's beginning to the end of its art; 0: none
        std::vector<uint32_t> parts;     // other spells that belong to it, such as the one a log has for it
        struct Look {
            uint32_t spell = 0;
            std::string name;
        };
        std::vector<Look> looks;         // pieces of it that can be shown by themselves: where it lands, what it leaves
    };
    uint32_t encounter = 0;
    int difficulty = 0;
    std::vector<Stage> stages;           // none when nothing is known of the boss
    std::vector<Words> words;
    std::vector<fight_plan::Character> characters;   // who can be in the fight, the boss first

    // `data` is the folder of that name beside the app; names are in the language of the spell names
    static BossBook read(const std::filesystem::path& data, uint32_t encounter, int difficulty,
                         const spell_facts::Store& facts = spell_facts::store());

    // By its own spell, by one that belongs to it, or by `name`; null when nothing is known
    const Words* wordsFor(uint32_t spell, const std::string& name) const;
    const Entry* entryFor(uint32_t spell, const std::string& name) const;   // the same way
    size_t stageCalled(const std::string& name) const;   // the first when there is none by that name
};

}  // namespace planner
