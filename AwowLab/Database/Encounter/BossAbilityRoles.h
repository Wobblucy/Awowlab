#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

struct ExtractedData;

// What each enemy ability did to the group in one pull, read from the log:
// hit the whole raid, hit the tank, went on several players at once
// (spread), hit players standing together (soak), hit players in front of
// its caster (frontal), or kept ticking on players where it landed (pool).
// The map-note suggestions come from this. Raid-wide and tank abilities are
// told apart only so they are never suggested for the map.
namespace boss_roles {

enum class BossRole : uint8_t { None = 0, RaidWide, Tank, Spread, Soak, Frontal, Pool };

// Whether a role makes a note worth drawing on the map
inline bool drawsOnMap(BossRole role) {
    return role == BossRole::Spread || role == BossRole::Soak || role == BossRole::Frontal || role == BossRole::Pool;
}

struct BossAbility {
    uint32_t npcId = 0;            // the caster's creature id
    uint32_t spellId = 0;
    std::string casterName;
    BossRole role = BossRole::None;
    int occasions = 0;             // how many times it happened in the pull
    int matched = 0;               // of those, how many showed the role
    int players = 0;               // players it typically reached at once
    // Sizes measured from the log, for the look it suggests
    float radius = 0.0f;           // Soak, Spread, Pool (yards)
    float length = 0.0f;           // Frontal (yards)
    float angle = 0.0f;            // Frontal (degrees)
    int32_t durationMs = 0;        // Pool
    int32_t firstMs = 0;           // its first time in the pull
    bool fromJournal = false;      // role and size from the Adventure Guide, not measured
};

struct PullRoles {
    std::vector<BossAbility> abilities;   // the most frequent first
    bool hasPositions = false;            // the log has positions (advanced logging on)

    // The ability by spell id, any caster; null when it wasn't seen
    const BossAbility* find(uint32_t spellId) const;
};

// Tank specs, from their spec ids (Blood, Vengeance, Guardian, Brewmaster,
// Protection paladin and warrior)
bool isTankSpec(uint16_t specId);

// One pass over the pull's enemy damage and auras on players. Positions are
// looked up only at the times an ability hit.
PullRoles classify(const ExtractedData& data);

// What the Adventure Guide says an ability does, from the game data
// (tools/spell-data-generator/build_boss_rules.py writes the file)
struct JournalHint {
    BossRole role = BossRole::None;
    float yards = 0.0f;       // a circle's radius, or a frontal's length
    float angle = 0.0f;       // a frontal's width in degrees
    int32_t durationMs = 0;   // a pool's
    bool other = false;       // it names a role the map has no drawing for, such as dodging it
};
using JournalHints = std::unordered_map<uint32_t, JournalHint>;

// Keyed by the journal's spell and by the spell the log shows for it. Empty
// when the file is missing or unreadable.
JournalHints loadJournalHints(const std::string& path);

// Where the journal names a role that draws on the map, its role and size
// win; the pull's measurements stand for everything else
void applyJournal(PullRoles& roles, const JournalHints& hints);

}  // namespace boss_roles
