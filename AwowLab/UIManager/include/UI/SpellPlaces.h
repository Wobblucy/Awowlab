#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "Core/Benchmark/SpellClassification.h"

// Where a player's spells show: Raid cooldowns, the selected player's
// cooldowns and recent casts for casts; raid frames, nameplates and the buff
// and debuff panels for auras.
//
// A spell shows where its role (from the classification store) says, so no
// list starts empty. What the user changes is kept as a difference from
// that: places turned on that the role leaves off, and places turned off
// that the role turns on. A later change of role still reaches every place
// the user left alone.
namespace spell_places {

enum class Place : uint8_t { RaidCds, Cooldowns, Recent, RaidFrames, Nameplates, Buffs, Debuffs };

constexpr uint8_t bit(Place place) {
    return static_cast<uint8_t>(1u << static_cast<uint8_t>(place));
}
constexpr uint8_t kCastPlaces = bit(Place::RaidCds) | bit(Place::Cooldowns) | bit(Place::Recent);
constexpr uint8_t kAuraPlaces = bit(Place::RaidFrames) | bit(Place::Nameplates) | bit(Place::Buffs) |
                                bit(Place::Debuffs);

// The Raid cooldowns tab a cast's role feeds; None for rotation roles,
// which can't show there
enum class RaidCdGroup : uint8_t { None, Major, Minor, Utility };
RaidCdGroup groupOf(benchmark::CastRole role);

// Who put a debuff on a player, for its default places
enum class DebuffSource : uint8_t { Boss, Trash, Player };

uint8_t defaultPlaces(benchmark::CastRole role);
uint8_t defaultPlaces(benchmark::AuraRole role);
uint8_t defaultDebuffPlaces(DebuffSource source);

// The user's difference for one spell
struct Override {
    uint8_t on = 0;
    uint8_t off = 0;
    bool empty() const { return on == 0 && off == 0; }
};

// What a spell shows in, from its role's default and the user's difference
constexpr uint8_t resolve(uint8_t roleDefault, Override change) {
    return static_cast<uint8_t>((roleDefault | change.on) & ~change.off);
}

class SpellPlaces {
public:
    static SpellPlaces& instance();

    Override overrideFor(uint16_t specId, uint32_t spellId) const;
    uint8_t places(uint16_t specId, uint32_t spellId, uint8_t roleDefault) const {
        return resolve(roleDefault, overrideFor(specId, spellId));
    }
    bool shows(uint16_t specId, uint32_t spellId, Place place, uint8_t roleDefault) const {
        return (places(specId, spellId, roleDefault) & bit(place)) != 0;
    }
    // The user changed where it shows, within `mask`'s places: what it shows
    // in differs from what the role alone gives
    bool isYours(uint16_t specId, uint32_t spellId, uint8_t roleDefault, uint8_t mask = 0xFF) const;

    // Turns one place on or off. Stored as the smallest difference from the
    // role's default, so putting a place back to the role's value is no
    // longer a difference.
    void setPlace(uint16_t specId, uint32_t spellId, Place place, bool on, uint8_t roleDefault);
    // Forgets the user's difference within `mask`'s places
    void useRole(uint16_t specId, uint32_t spellId, uint8_t mask = 0xFF);
    // The same for every spell of a spec; returns how many changed
    int useRolesForAll(uint16_t specId, uint8_t mask = 0xFF);

    // Every difference kept for a spec (null when none)
    const std::unordered_map<uint32_t, Override>* overridesFor(uint16_t specId) const;
    // Every difference kept, across all specs
    int changeCount() const {
        size_t count = 0;
        for (const auto& [spec, spells] : specs_) count += spells.size();
        return static_cast<int>(count);
    }
    // Specs with at least one difference that turns `place` on
    std::vector<uint16_t> specsTurningOn(Place place) const;

    // Play Along's "ignore" is Recent turned off, whatever the role says
    bool recentHidden(uint16_t specId, uint32_t spellId) const {
        return (overrideFor(specId, spellId).off & bit(Place::Recent)) != 0;
    }
    void setRecentHidden(uint16_t specId, uint32_t spellId, bool hidden);

    // Goes up on every change, so lists built from these can tell when to rebuild
    uint32_t version() const { return version_; }

    // Stored as JSON in the settings. Reading also takes the older spell
    // display settings, which kept whole lists of places per spell: each
    // becomes a difference that gives the same places as before.
    std::string toJson() const;
    bool fromJson(const std::string& json);
    void clear();

    // Settings: the new key, else the old spell display settings once (the
    // old key is removed after)
    void loadFromSettings();
    void saveToSettings();

private:
    void touch() { ++version_; }
    bool readOldFormat(const std::string& json);

    std::unordered_map<uint16_t, std::unordered_map<uint32_t, Override>> specs_;
    uint32_t version_ = 1;
};

}  // namespace spell_places
