#pragma once
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace awow {

// Which spells a class or spec puts on its bars, from the game's own tables
// (tools/spell-data-generator/build_class_spells.py). A class spell a player
// casts that isn't taught fired on its own: a proc, or an effect riding
// another spell. Each spell also carries Blizzard's defensive groupings.
class ClassSpellTable {
public:
    // How a spell got into the table
    enum class Source : uint8_t {
        SkillLine = 1,   // a class skill line
        Spec = 2,        // a spec ability, or the base spell one replaces
        Talent = 3,      // a class or hero talent
        Override = 4,    // put on a button by a taught spell (Final Verdict)
        FamilyOnly = 5,  // the class's spell, but not taught: it fires on its own
    };

    // Flags
    static constexpr uint8_t kDefensive = 1;          // spell label 930
    static constexpr uint8_t kPersonalDefensive = 2;  // spell label 1284
    static constexpr uint8_t kImmunity = 4;           // makes the caster immune to a school
    // The spec's Cooldown Manager lists: Essential is the damage kit,
    // Utility everything else a player presses
    static constexpr uint8_t kEssential = 8;
    static constexpr uint8_t kUtility = 16;
    // A cooldown the raid plans around once its cooldown is long: a healer's
    // big ones, Anti-Magic Zone, Rallying Cry, Bloodlust
    static constexpr uint8_t kRaid = 32;

    struct Entry {
        uint32_t spellId = 0;
        uint8_t classId = 0;
        Source source = Source::SkillLine;
        uint16_t specId = 0;   // 0: the whole class
        uint8_t flags = 0;
    };

    // [count: u32] then count records of
    // [spell_id: u32][class_id: u8][source: u8][spec_id: u16][flags: u8][pad: 3]
    bool loadFromBinary(const std::string& path);
    bool empty() const { return entries_.empty(); }

    // The spell's entry for this spec, else the whole class's; null when the
    // spell isn't a class spell
    const Entry* find(uint32_t spellId, uint16_t specId) const;

    // Whether a player of `specId` puts the spell on a bar
    bool isTaught(uint32_t spellId, uint16_t specId) const;

    // The class a spec belongs to, from the spec's own records; 0 if unknown
    uint8_t classOfSpec(uint16_t specId) const;

    // Every spell of the spec's class listed for the spec or the whole class,
    // each once, by id
    std::vector<uint32_t> spellsOfSpec(uint16_t specId) const;

private:
    std::vector<Entry> entries_;   // sorted by spell id
    std::unordered_map<uint16_t, uint8_t> specClass_;
};

} // namespace awow
