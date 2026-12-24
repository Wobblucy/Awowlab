#include "UI/SpellPlacesModel.h"

#include "Database/SpellCastDatabase.h"

#include <algorithm>

namespace spell_places {

using benchmark::AuraRole;
using benchmark::CastRole;
using benchmark::ClassificationStore;

CastRole castRoleOf(uint16_t specId, uint32_t spellId) {
    if (spellId == benchmark::kMeleeSpellId || spellId == 0) return CastRole::Melee;
    const auto* spec = ClassificationStore::instance().find(specId);
    const auto* spell = spec ? spec->findSpell(spellId) : nullptr;
    return spell ? spell->role : CastRole::Unclassified;
}

AuraRole auraRoleOf(uint16_t specId, uint32_t spellId) {
    const auto* spec = ClassificationStore::instance().find(specId);
    const auto* aura = spec ? spec->findAura(spellId) : nullptr;
    return aura ? aura->role : AuraRole::Unclassified;
}

RaidCdGroup raidCdGroupOf(uint16_t specId, uint32_t spellId) {
    if (!castShows(specId, spellId, Place::RaidCds)) return RaidCdGroup::None;
    const RaidCdGroup group = groupOf(castRoleOf(specId, spellId));
    // Turned on by hand under a role that has no tab (carried over from the
    // old settings, which had the major list only)
    return group == RaidCdGroup::None ? RaidCdGroup::Major : group;
}

void sortCooldowns(uint16_t specId, std::vector<uint32_t>& spells, const std::unordered_map<uint32_t, int>& casts) {
    const auto rank = [specId](uint32_t spellId) {
        switch (castRoleOf(specId, spellId)) {
            case CastRole::MajorCooldown: return 0;
            case CastRole::MinorCooldown: return 1;
            case CastRole::Trinket: return 2;
            case CastRole::Defensive: return 3;
            case CastRole::Utility: return 4;
            default: return 5;
        }
    };
    const auto count = [&casts](uint32_t spellId) {
        const auto it = casts.find(spellId);
        return it == casts.end() ? 0 : it->second;
    };
    std::stable_sort(spells.begin(), spells.end(), [&](uint32_t a, uint32_t b) {
        const int ra = rank(a);
        const int rb = rank(b);
        if (ra != rb) return ra < rb;
        const int ca = count(a);
        const int cb = count(b);
        if (ca != cb) return ca > cb;
        return a < b;
    });
}

PlacesCache& PlacesCache::instance() {
    static PlacesCache cache;
    return cache;
}

uint64_t PlacesCache::version() const {
    return (uint64_t{SpellPlaces::instance().version()} << 32) | ClassificationStore::instance().version();
}

void PlacesCache::checkVersion() {
    const uint64_t now = version();
    if (now == builtFor_) return;
    builtFor_ = now;
    castLists_.clear();
    auraSets_.clear();
}

void PlacesCache::setPull(const SpellCastDatabase* casts) {
    if (casts == pull_) return;
    pull_ = casts;
    castsBy_.clear();
    castLists_.clear();
    if (!casts) return;
    for (const auto& [guid, list] : casts->getAllActorCasts()) {
        auto& counts = castsBy_[guid];
        for (const auto& cast : list) {
            if (cast.cancelled || cast.spell_id == 0 || cast.spell_id == benchmark::kMeleeSpellId) continue;
            ++counts[cast.spell_id];
        }
    }
}

const std::unordered_map<uint32_t, int>& PlacesCache::castsBy(const std::string& guid) {
    static const std::unordered_map<uint32_t, int> kNone;
    const auto it = castsBy_.find(guid);
    return it == castsBy_.end() ? kNone : it->second;
}

const std::vector<uint32_t>& PlacesCache::castSpellsIn(const std::string& guid, uint16_t specId, Place place) {
    checkVersion();
    std::string key = guid;
    key.push_back(static_cast<char>('0' + static_cast<int>(place)));
    const auto found = castLists_.find(key);
    if (found != castLists_.end()) return found->second;

    std::vector<uint32_t> spells;
    std::unordered_set<uint32_t> seen;
    const auto& casts = castsBy(guid);
    const auto consider = [&](uint32_t spellId) {
        if (!seen.insert(spellId).second) return;
        const bool shown = place == Place::RaidCds ? raidCdGroupOf(specId, spellId) != RaidCdGroup::None
                                                   : castShows(specId, spellId, place);
        if (shown) spells.push_back(spellId);
    };
    for (const auto& [spellId, count] : casts) consider(spellId);
    if (const auto* changes = SpellPlaces::instance().overridesFor(specId)) {
        for (const auto& [spellId, change] : *changes) {
            if (change.on & bit(place)) consider(spellId);
        }
    }
    sortCooldowns(specId, spells, casts);
    return castLists_.emplace(std::move(key), std::move(spells)).first->second;
}

const std::unordered_set<uint32_t>& PlacesCache::aurasIn(uint16_t specId, Place place) {
    checkVersion();
    const uint32_t key = (uint32_t{specId} << 8) | static_cast<uint32_t>(place);
    const auto found = auraSets_.find(key);
    if (found != auraSets_.end()) return found->second;

    std::unordered_set<uint32_t> auras;
    const auto& places = SpellPlaces::instance();
    if (specId == 0) {
        for (uint16_t spec : places.specsTurningOn(place)) {
            for (const auto& [spellId, change] : *places.overridesFor(spec)) {
                if (change.on & bit(place)) auras.insert(spellId);
            }
        }
    } else {
        if (const auto* spec = ClassificationStore::instance().find(specId)) {
            for (const auto& [spellId, aura] : spec->auras) {
                if (auraShows(specId, spellId, place)) auras.insert(spellId);
            }
        }
        if (const auto* changes = places.overridesFor(specId)) {
            for (const auto& [spellId, change] : *changes) {
                if (auraShows(specId, spellId, place)) auras.insert(spellId);
            }
        }
    }
    return auraSets_.emplace(key, std::move(auras)).first->second;
}

}  // namespace spell_places
