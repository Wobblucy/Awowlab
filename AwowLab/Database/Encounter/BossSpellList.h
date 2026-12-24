#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

// Every spell of a boss fight, for Map notes to list whether or not a rule
// draws it: the Adventure Guide's abilities, the spells each leads to (its
// debuff, its hit), and whatever else the pull's enemies did.
namespace boss_spells {

// What the game data says a spell does. Script: its effects are left to a
// server script, so the log may show it as another spell.
enum class SpellKind : uint8_t { Unknown = 0, Buff, Debuff, Raid, Tank, Target, Script };

struct BossSpell {
    uint32_t spellId = 0;
    uint32_t parentId = 0;        // the guide's ability that leads to it; 0 for the ability itself
    uint32_t drawnById = 0;       // the shipped rule for it is on this spell instead
    std::string caster;
    SpellKind kind = SpellKind::Unknown;
    bool wholeRaid = false;
    bool logged = true;           // false: the game keeps it out of the combat log
    bool inGuide = false;
    // How the pull shows it
    bool cast = false;
    bool debuff = false;
    bool hit = false;
    bool buff = false;

    bool seen() const { return cast || debuff || hit || buff; }
};

// By the encounter id the combat log uses
using GuideSpells = std::unordered_map<uint32_t, std::vector<BossSpell>>;

// Reads "abilities" from boss_spell_hints_<version>.json. Empty when the file
// is missing or from before it had them.
GuideSpells loadGuideSpells(const std::string& path);

// Every season's boss_spell_hints_<version>.json in the folder, the newest
// first: a release covers the season being played and the one coming up
std::vector<std::string> hintFiles(const std::string& dataDir);

// The guide's spells in its order, marked with what the pull shows of each,
// then the pull's own that the guide doesn't have. `seen` holds one entry per
// enemy and spell; a spell several enemies use is listed once.
std::vector<BossSpell> listSpells(const std::vector<BossSpell>& guide, const std::vector<BossSpell>& seen);

}  // namespace boss_spells
