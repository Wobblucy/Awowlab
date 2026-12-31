#include "Planner/BossBook.h"
#include "AbilityPreview/PreviewPack.h"
#include "Core/SpellNameDatabase.h"
#include "Core/Utils/FileNameUtils.h"
#include "Database/Encounter/BossAbilityRoles.h"
#include "Database/Encounter/BossSpellList.h"
#include "Database/Encounter/SpellFacts.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <optional>
#include <regex>
#include <set>
#include <unordered_set>
#include <utility>

namespace planner {

namespace {

// The bit PreviewPack has for the combat log's difficulty id
ability_preview::Difficulty previewDifficulty(int difficulty) {
    using ability_preview::Difficulty;
    switch (difficulty) {
        case 17: return Difficulty::RaidFinder;
        case 14: return Difficulty::Normal;
        case 15: return Difficulty::Heroic;
        default: return Difficulty::Mythic;
    }
}

// "156K/206K/394K/529K" is one number for each difficulty
std::string onlyFor(const std::string& text, ability_preview::Difficulty difficulty) {
    static const std::regex four(R"(([\d.,]+[KMB%]?)/([\d.,]+[KMB%]?)/([\d.,]+[KMB%]?)/(\d[\d.,]*[KMB%]?))");
    return std::regex_replace(text, four, "$" + std::to_string(static_cast<int>(difficulty) + 1));
}

using fight_plan::Character;

// On the raid's side, when no spell of the boss's brings them
constexpr const char* kFriends[] = {"Alleria Windrunner", "High Exarch Turalyon", "Arator"};

// What a spell's own words say and the game's lists of who does what leave out
struct Extra {
    uint32_t encounter;
    uint32_t brings;                 // the spell that does
    const char* name;                // empty: the boss's
    int count;
    double lasts;
    bool likeBoss;
    uint32_t art;                    // as in Character
    const char* artName;
    std::vector<uint32_t> casts;     // that they do
};
const std::vector<Extra>& extras() {
    static const std::vector<Extra> all{
        {3547, 1315516, "Eye of Midnight", 2, 0, false, 1332381, "Eyes of Midnight", {1332490, 1332589, 1321384, 1335398}},
        {3547, 1315507, "Projection of Xal'atath", 4, 15, true, 0, "", {1321531}},
    };
    return all;
}

// Everybody the previews know, with what they cast and who brings them
class Cast {
public:
    Cast(const ability_preview::PreviewPack& pack, uint32_t encounter) : pack_(pack) {
        for (const ability_preview::Caster& one : pack.casters()) {
            Character made{.name = one.name};
            if (one.standsIn) made.body = 0;      // the boss's own, for want of theirs
            else if (ability_preview::isCreature(one.model)) made.body = one.model - ability_preview::kCreature;
            made.theBoss = one.name == pack.casters().front().name;
            if (made.theBoss) made.is = Character::Is::Boss;
            if (made.theBoss && &one == &pack.casters().front()) made.body = 0;      // as it always looks
            all_.push_back(std::move(made));
        }
        // One with a heading of its own is brought by the ability of that name
        for (const ability_preview::Phase& phase : pack.phases()) {
            for (const ability_preview::PhaseEntry& entry : phase.entries) {
                if (entry.group.empty() || entry.caster >= all_.size() || all_[entry.caster].theBoss || entry.ability >= pack.abilities().size()) continue;
                for (const ability_preview::Ability& ability : pack.abilities()) {
                    if (ability.name != entry.group || pack.casters()[entry.caster].standsIn) continue;
                    all_[entry.caster].is = Character::Is::Boss;
                    brought_.emplace_back(ability.spell, entry.caster);
                }
            }
        }
        for (const ability_preview::Ability& ability : pack.abilities()) {
            if (ability.adds.empty() || std::ranges::contains(brought_, ability.spell, &std::pair<uint32_t, size_t>::first)) continue;
            for (size_t i = 0; i < all_.size(); ++i) {
                if (!all_[i].theBoss && !isBrought(i) && named(ability.adds, all_[i].name) && !friendly(i)) brought_.emplace_back(ability.spell, i);
            }
        }
        for (size_t i = 0; i < all_.size(); ++i) {
            if (friendly(i)) all_[i].is = Character::Is::Friend;
        }
        const uint32_t looks = pack.casters().empty() || !ability_preview::isCreature(pack.casters().front().model) ? 0 : pack.casters().front().model - ability_preview::kCreature;
        for (const Extra& extra : extras()) {
            if (extra.encounter != encounter) continue;
            extra_.push_back({&extra, Character{.name = extra.name, .body = extra.likeBoss ? looks : 0, .art = extra.art, .artName = extra.artName, .count = extra.count, .lasts = extra.lasts, .dies = false}});
        }
    }

    // Nothing for what the boss does as it always is
    std::optional<Character> doer(uint32_t spell, uint8_t caster) const {
        for (const auto& [extra, who] : extra_) {
            if (std::ranges::contains(extra->casts, spell)) return who;
        }
        // Whoever only calls the others is nobody the fight has
        if (caster == 0 || caster >= all_.size() || (pack_.casters()[caster].standsIn && !brings(spell).empty())) return std::nullopt;
        return all_[caster];
    }
    std::vector<Character> brings(uint32_t spell) const {
        std::vector<Character> who;
        for (const auto& [by, one] : brought_) {
            if (by == spell && !std::ranges::contains(who, all_[one])) who.push_back(all_[one]);
        }
        for (const auto& [extra, one] : extra_) {
            if (extra->brings == spell) who.push_back(one);
        }
        return who;
    }
    std::vector<Character> everybody() const {
        std::vector<Character> list;
        const auto add = [&](Character one) {
            one.count = 1;
            one.lasts = 0;
            one.dies = true;
            if (!std::ranges::contains(list, one)) list.push_back(std::move(one));
        };
        for (const Character& one : all_) add(one);
        for (const auto& [extra, one] : extra_) add(one);
        return list;
    }

private:
    bool isBrought(size_t i) const { return std::ranges::contains(brought_, i, &std::pair<uint32_t, size_t>::second); }
    bool friendly(size_t i) const { return std::ranges::contains(kFriends, all_[i].name) && !isBrought(i); }
    // In "Gemellus, Gemellus Minoris"
    static bool named(const std::string& list, const std::string& name) {
        for (size_t at = 0; (at = list.find(name, at)) != std::string::npos; at += name.size()) {
            const size_t end = at + name.size();
            if ((at == 0 || list[at - 1] == ' ') && (end == list.size() || list[end] == ',')) return true;
        }
        return false;
    }

    const ability_preview::PreviewPack& pack_;
    std::vector<Character> all_;                                  // as in PreviewPack::casters
    std::vector<std::pair<uint32_t, size_t>> brought_;            // the spell, and whom of `all_`
    std::vector<std::pair<const Extra*, Character>> extra_;
};

}  // namespace

BossBook BossBook::read(const std::filesystem::path& data, uint32_t encounter, int difficulty, const spell_facts::Store& facts) {
    BossBook book;
    book.encounter = encounter;
    book.difficulty = difficulty;
    std::unordered_set<uint32_t> spells;
    std::set<uint32_t> drawn;            // with art of its own inside another ability

    ability_preview::PreviewPack pack;
    if (pack.loadWords(data / "encounter_previews" / (std::to_string(encounter) + ".awrc"))) {
        const auto now = previewDifficulty(difficulty);
        const Cast cast(pack, encounter);
        book.characters = cast.everybody();
        for (const ability_preview::Ability& ability : pack.abilities()) {
            // One without a text is a piece of another, made for plans to cast by itself
            if (ability.spell == 0 || ability.description.empty()) continue;
            Words& one = book.words.emplace_back(Words{ability.spell, ability.name, onlyFor(ability.description, now), ability.lengthMs / 1000.0, {}});
            if (ability.moves != 0) one.parts.push_back(ability.moves);
            for (const ability_preview::TimelineItem& item : ability.items) {
                if (item.spell != 0 && !std::ranges::contains(one.parts, item.spell)) one.parts.push_back(item.spell);
            }
        }
        for (Words& whole : book.words) {
            const auto add = [&](uint32_t spell, const std::string& name) {
                if (spell == 0 || spell == whole.spell || std::ranges::contains(whole.looks, spell, &Words::Look::spell)) return;
                whole.looks.push_back({spell, name});
                spells.insert(spell);
            };
            for (const ability_preview::Ability& ability : pack.abilities()) {
                if (ability.spell == 0 || ability.items.empty()) continue;
                // Another by the same name, or a piece made to be cast by itself
                if (ability.spell != whole.spell) {
                    if (ability.name == whole.name) add(ability.spell, ability.name);
                    continue;
                }
                for (const ability_preview::TimelineItem& item : ability.items) add(item.spell, whole.name);
            }
        }
        for (const ability_preview::Ability& ability : pack.abilities()) {
            for (const ability_preview::TimelineItem& item : ability.items) {
                if (item.spell != 0 && item.spell != ability.spell) drawn.insert(item.spell);
            }
        }
        spells.insert(drawn.begin(), drawn.end());
        double phase = 0;
        for (const ability_preview::Phase& from : pack.phases()) {
            const auto before = std::ranges::find(book.stages, from.name, &Stage::name);
            Stage made{from.name, 0, {}};
            Stage& stage = before == book.stages.end() ? made : *before;
            // As raid notes count them: an intermission is the half after the stage before it
            if (from.name.starts_with("Stage ")) made.phase = phase = std::floor(phase) + 1;
            if (from.name.starts_with("Intermission")) made.phase = phase = std::floor(phase) + 0.5;
            for (const ability_preview::PhaseEntry& entry : from.entries) {
                if ((entry.difficulties >> static_cast<int>(now) & 1) == 0 || entry.ability >= pack.abilities().size()) continue;
                const ability_preview::Ability& ability = pack.abilities()[entry.ability];
                if (ability.spell == 0 || std::ranges::contains(stage.entries, ability.spell, [](const Entry& e) { return e.ability.spell; })) continue;
                Entry one;
                one.ability.spell = ability.spell;
                one.ability.name = ability.name;
                one.ability.seconds = ability.castMs / 1000.0;
                one.ability.by = cast.doer(ability.spell, entry.caster);
                one.ability.brings = cast.brings(ability.spell);
                one.mythicOnly = entry.startsAt(ability_preview::Difficulty::Mythic);
                one.textOnly = ability.confidence == ability_preview::Confidence::NothingToShow;
                stage.entries.push_back(std::move(one));
                spells.insert(ability.spell);
            }
            if (before == book.stages.end() && !made.entries.empty()) book.stages.push_back(std::move(made));
        }
    }

    const std::vector<std::string> hintFiles = boss_spells::hintFiles(awow::files::utf8FromPath(data));
    if (book.stages.empty()) {
        for (const std::string& file : hintFiles) {
            const auto guide = boss_spells::loadGuideSpells(file);
            const auto boss = guide.find(encounter);
            if (boss == guide.end()) continue;
            Stage all;
            for (const boss_spells::BossSpell& spell : boss->second) {
                if (spell.parentId != 0 || !spells.insert(spell.spellId).second) continue;
                all.entries.push_back({{.spell = spell.spellId}, false, false});
            }
            if (!all.entries.empty()) book.stages.push_back(std::move(all));
            break;
        }
    }

    boss_roles::JournalHints hints;
    for (const std::string& file : hintFiles) {
        for (const auto& [spell, hint] : boss_roles::loadJournalHints(file)) hints.emplace(spell, hint);
    }
    SpellNameDatabase& names = SpellNameDatabase::instance();
    names.loadSpellIds(spells);
    for (Words& whole : book.words) {
        for (Words::Look& look : whole.looks) {
            if (names.hasSpellName(look.spell)) look.name = names.getSpellName(look.spell);
        }
        // One of the same name that another ability shows, such as the cones of her copies
        const std::string called = names.hasSpellName(whole.spell) ? names.getSpellName(whole.spell) : whole.name;
        for (const uint32_t spell : drawn) {
            if (spell == whole.spell || !names.hasSpellName(spell) || names.getSpellName(spell) != called) continue;
            if (!std::ranges::contains(whole.looks, spell, &Words::Look::spell)) whole.looks.push_back({spell, called});
        }
    }
    for (Stage& stage : book.stages) {
        for (Entry& entry : stage.entries) {
            const uint32_t spell = entry.ability.spell;
            const auto hint = hints.find(spell);
            const double seconds = entry.ability.seconds;
            auto by = std::move(entry.ability.by);
            auto brings = std::move(entry.ability.brings);
            std::string name = names.hasSpellName(spell) || entry.ability.name.empty() ? names.getSpellName(spell) : entry.ability.name;
            entry.ability = fight_plan::abilityFrom(spell, std::move(name), facts.find(spell), hint == hints.end() ? nullptr : &hint->second, difficulty);
            entry.ability.by = std::move(by);
            entry.ability.brings = std::move(brings);
            // The previews' own cast time is the one they were filmed with
            if (seconds > 0) entry.ability.seconds = std::round(seconds * 10) / 10;
        }
    }
    return book;
}

const BossBook::Words* BossBook::wordsFor(uint32_t spell, const std::string& name) const {
    auto it = std::ranges::find(words, spell, &Words::spell);
    if (it == words.end()) it = std::ranges::find_if(words, [&](const Words& w) { return std::ranges::contains(w.parts, spell); });
    if (it == words.end() && !name.empty()) it = std::ranges::find(words, name, &Words::name);
    return it == words.end() ? nullptr : &*it;
}

const BossBook::Entry* BossBook::entryFor(uint32_t spell, const std::string& name) const {
    const Words* its = wordsFor(spell, name);
    const Entry* found = nullptr;
    for (const Stage& stage : stages) {
        for (const Entry& entry : stage.entries) {
            if (entry.ability.spell == spell) return &entry;
            if (!found && its && entry.ability.spell == its->spell) found = &entry;
        }
    }
    return found;
}

size_t BossBook::stageCalled(const std::string& name) const {
    const auto it = std::ranges::find(stages, name, &Stage::name);
    return it == stages.end() ? 0 : static_cast<size_t>(it - stages.begin());
}

}  // namespace planner
