#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "UI/SpellPlaces.h"

class SpellCastDatabase;

// SpellPlaces read together with the roles in the classification store:
// what the panels ask when they decide which spells to show.
namespace spell_places {

benchmark::CastRole castRoleOf(uint16_t specId, uint32_t spellId);
benchmark::AuraRole auraRoleOf(uint16_t specId, uint32_t spellId);
inline uint8_t castDefault(uint16_t specId, uint32_t spellId) {
    return defaultPlaces(castRoleOf(specId, spellId));
}
inline uint8_t auraDefault(uint16_t specId, uint32_t spellId) {
    return defaultPlaces(auraRoleOf(specId, spellId));
}
inline bool castShows(uint16_t specId, uint32_t spellId, Place place) {
    return SpellPlaces::instance().shows(specId, spellId, place, castDefault(specId, spellId));
}
inline bool auraShows(uint16_t specId, uint32_t spellId, Place place) {
    return SpellPlaces::instance().shows(specId, spellId, place, auraDefault(specId, spellId));
}
inline bool debuffShows(uint16_t specId, uint32_t spellId, Place place, DebuffSource source) {
    return SpellPlaces::instance().shows(specId, spellId, place, defaultDebuffPlaces(source));
}
// The Raid cooldowns tab a spell shows under, or None when it doesn't show there
RaidCdGroup raidCdGroupOf(uint16_t specId, uint32_t spellId);

// Sorts cooldown spells the way the panels list them: Major, Minor,
// Defensive, Utility, then by how often they were cast
void sortCooldowns(uint16_t specId, std::vector<uint32_t>& spells,
                   const std::unordered_map<uint32_t, int>& casts);

// Lists that change only when a role or a place does, built once per
// change. Kept for the pull's cast database.
class PlacesCache {
public:
    static PlacesCache& instance();

    // What each player cast this pull, and how often
    void setPull(const SpellCastDatabase* casts);
    const std::unordered_map<uint32_t, int>& castsBy(const std::string& guid);

    // A player's spells shown in a cast place (Raid CDs, Cooldowns), in the
    // panels' order. A spell the user turned on shows even when it wasn't cast.
    const std::vector<uint32_t>& castSpellsIn(const std::string& guid, uint16_t specId, Place place);
    // A spec's auras shown in an aura place (Raid frames, Nameplates); for
    // spec 0 (enemies), those any spec turned on by hand
    const std::unordered_set<uint32_t>& aurasIn(uint16_t specId, Place place);

    // Both versions together, for callers that cache what they draw
    uint64_t version() const;

private:
    void checkVersion();

    const SpellCastDatabase* pull_ = nullptr;
    uint64_t builtFor_ = 0;
    std::unordered_map<std::string, std::unordered_map<uint32_t, int>> castsBy_;
    std::unordered_map<std::string, std::vector<uint32_t>> castLists_;
    std::unordered_map<uint32_t, std::unordered_set<uint32_t>> auraSets_;
};

}  // namespace spell_places
