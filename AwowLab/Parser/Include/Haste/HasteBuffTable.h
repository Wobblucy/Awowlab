#pragma once
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <unordered_map>

// Percentage haste buffs: Bloodlust, Icy Veins, Berserking and the like.
//
// The entries are not written here. They come from data/haste_buffs_{version}.json,
// which tools/db2_extractor/build_haste_buffs.py generates from the game's spell
// data, and Database/HasteBuffData.h loads that file into this table at startup.
// Haste rating procs are a separate, smaller table in HasteRatingBuffTable.h.
//
// Haste is kept as permille throughout: 300 = 30%.

namespace haste {

struct HasteBuffInfo {
    int32_t haste_permille = 0;  // Haste one stack grants
    int32_t max_stacks = 1;      // 1 for a buff that does not stack

    bool stacks() const { return max_stacks > 1; }
};

class HasteBuffTable {
public:
    static HasteBuffTable& instance() {
        static HasteBuffTable table;
        return table;
    }

    void add(uint32_t spell_id, HasteBuffInfo info) { buffs_[spell_id] = info; }
    void clear() { buffs_.clear(); }

    std::optional<HasteBuffInfo> find(uint32_t spell_id) const {
        auto it = buffs_.find(spell_id);
        if (it != buffs_.end()) {
            return it->second;
        }
        return std::nullopt;
    }

    size_t size() const { return buffs_.size(); }
    bool empty() const { return buffs_.empty(); }

private:
    std::unordered_map<uint32_t, HasteBuffInfo> buffs_;
};

// Look up a haste buff by spell ID
inline std::optional<HasteBuffInfo> getHasteBuff(uint32_t spell_id) {
    return HasteBuffTable::instance().find(spell_id);
}

// The haste cooldown a raid shares, whichever class or pet cast it
constexpr bool isRaidHaste(uint32_t spell_id) {
    switch (spell_id) {
        case 2825:    // Bloodlust
        case 32182:   // Heroism
        case 80353:   // Time Warp
        case 90355:   // Ancient Hysteria
        case 160452:  // Netherwinds
        case 264667:  // Primal Rage
        case 390386:  // Fury of the Aspects
        case 466904:  // Harrier's Cry
            return true;
        default:
            return false;
    }
}

// Haste from rating at level 90, in permille (300 = 30%).
//
// 44 rating is 1% (the game's gametables/combatratings.txt). Past 30% rating
// gives less and less, along the curve GlobalCurve names for haste (21024).
// Both change with a new level cap; docs/UPDATE-FLOW.md, step 3b, says how to
// read them again.
constexpr int32_t hasteRatingToPermille(int32_t haste_rating) {
    constexpr int32_t kRatingPerPercent = 44;
    struct Point { int32_t rated, given; };
    constexpr Point kCurve[] = {{0, 0}, {300, 300}, {400, 390}, {500, 470}, {600, 540},
                                {800, 660}, {1000, 760}, {2000, 1260}};
    const int32_t rated = haste_rating * 10 / kRatingPerPercent;
    if (rated <= 0) return 0;
    for (size_t i = 1; i < std::size(kCurve); ++i) {
        if (rated > kCurve[i].rated) continue;
        const Point from = kCurve[i - 1], to = kCurve[i];
        return from.given + (rated - from.rated) * (to.given - from.given) / (to.rated - from.rated);
    }
    return kCurve[std::size(kCurve) - 1].given;
}

// Multiplicative haste formula
// Haste stacks multiplicatively: new_haste = base * (1 + gain) + gain
// All values in permille (300 = 30%)
// Returns total haste in permille
constexpr int32_t addHasteMultiplicative(int32_t base_permille, int32_t gain_permille) {
    // Formula: new = base * (1 + gain/1000) + gain
    // = base + base*gain/1000 + gain
    // = base + gain + base*gain/1000
    return base_permille + gain_permille + (base_permille * gain_permille) / 1000;
}

// Remove haste buff (inverse of multiplicative addition)
// Returns new haste in permille after removing the buff
constexpr int32_t removeHasteMultiplicative(int32_t current_permille, int32_t buff_permille) {
    // Inverse of addHasteMultiplicative:
    // current = base + buff + base*buff/1000
    // current = base * (1 + buff/1000) + buff
    // base * (1 + buff/1000) = current - buff
    // base = (current - buff) * 1000 / (1000 + buff)
    return ((current_permille - buff_permille) * 1000) / (1000 + buff_permille);
}

} // namespace haste
