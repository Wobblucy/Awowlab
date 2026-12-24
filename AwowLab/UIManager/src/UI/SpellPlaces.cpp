#include "UI/SpellPlaces.h"
#include "Core/UnifiedSettings.h"
#include "Core/ErrorLogger.h"

#include <rapidjson/document.h>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>

#include <algorithm>
#include <charconv>
#include <cstring>

namespace spell_places {

namespace {

using benchmark::AuraRole;
using benchmark::CastRole;

// Version 6: differences from the role. 4 and 5 were the spell display
// settings, whole lists of places per spell.
constexpr int kJsonVersion = 6;

bool parseIdKey(const char* text, uint32_t& out) {
    const char* end = text + std::strlen(text);
    auto [ptr, ec] = std::from_chars(text, end, out);
    return ec == std::errc() && ptr != text;
}

// The old settings' place bits, in their order
uint8_t fromOldMask(uint32_t mask) {
    uint8_t places = 0;
    if (mask & (1u << 0)) places |= bit(Place::RaidCds);
    if (mask & (1u << 1)) places |= bit(Place::RaidFrames);
    if (mask & (1u << 2)) places |= bit(Place::Cooldowns);
    if (mask & (1u << 3)) places |= bit(Place::Recent);
    if (mask & (1u << 4)) places |= bit(Place::Nameplates);
    if (mask & (1u << 5)) places |= bit(Place::Buffs);
    if (mask & (1u << 6)) places |= bit(Place::Debuffs);
    return places;
}

template <typename Fn>
void forEachSpec(const rapidjson::Value& doc, const char* section, Fn&& fn) {
    if (!doc.HasMember(section) || !doc[section].IsObject()) return;
    for (auto it = doc[section].MemberBegin(); it != doc[section].MemberEnd(); ++it) {
        uint32_t spec = 0;
        if (!parseIdKey(it->name.GetString(), spec) || spec == 0 || spec > 0xFFFF) continue;
        fn(static_cast<uint16_t>(spec), it->value);
    }
}

}  // namespace

RaidCdGroup groupOf(CastRole role) {
    switch (role) {
        case CastRole::MajorCooldown: return RaidCdGroup::Major;
        case CastRole::MinorCooldown:
        case CastRole::Trinket: return RaidCdGroup::Minor;
        case CastRole::Defensive:
        case CastRole::Utility: return RaidCdGroup::Utility;
        default: return RaidCdGroup::None;
    }
}

uint8_t defaultPlaces(CastRole role) {
    switch (role) {
        case CastRole::MajorCooldown:
        case CastRole::MinorCooldown:
        case CastRole::Trinket:
        case CastRole::Defensive:
        case CastRole::Utility:
            return kCastPlaces;
        case CastRole::Melee:
        case CastRole::Ignored:
            return 0;
        default:
            // Rotation, and spells nobody has classified yet
            return bit(Place::Recent);
    }
}

uint8_t defaultPlaces(AuraRole role) {
    switch (role) {
        // Above units in the scene only the buffs that are a cooldown window
        // themselves; every cooldown buff there buries the names
        case AuraRole::MajorCooldown:
            return bit(Place::RaidFrames) | bit(Place::Nameplates) | bit(Place::Buffs);
        case AuraRole::CooldownBuff:
            return bit(Place::RaidFrames) | bit(Place::Buffs);
        case AuraRole::Channel:
        case AuraRole::Unimportant:
            return 0;
        default:
            return bit(Place::Buffs);
    }
}

uint8_t defaultDebuffPlaces(DebuffSource source) {
    switch (source) {
        case DebuffSource::Boss: return bit(Place::RaidFrames) | bit(Place::Debuffs);
        default: return bit(Place::Debuffs);
    }
}

SpellPlaces& SpellPlaces::instance() {
    // Read from the settings on first use, as the old settings were
    static SpellPlaces places = [] {
        SpellPlaces loaded;
        loaded.loadFromSettings();
        return loaded;
    }();
    return places;
}

Override SpellPlaces::overrideFor(uint16_t specId, uint32_t spellId) const {
    const auto spec = specs_.find(specId);
    if (spec == specs_.end()) return {};
    const auto spell = spec->second.find(spellId);
    return spell == spec->second.end() ? Override{} : spell->second;
}

bool SpellPlaces::isYours(uint16_t specId, uint32_t spellId, uint8_t roleDefault, uint8_t mask) const {
    const uint8_t shown = places(specId, spellId, roleDefault);
    return ((shown ^ roleDefault) & mask) != 0;
}

void SpellPlaces::setPlace(uint16_t specId, uint32_t spellId, Place place, bool on, uint8_t roleDefault) {
    if (specId == 0 || spellId == 0) return;
    auto& spec = specs_[specId];
    Override change = spec.count(spellId) ? spec[spellId] : Override{};
    const uint8_t b = bit(place);
    const bool byRole = (roleDefault & b) != 0;
    change.on = static_cast<uint8_t>(change.on & ~b);
    change.off = static_cast<uint8_t>(change.off & ~b);
    if (on && !byRole) change.on |= b;
    if (!on && byRole) change.off |= b;
    if (change.empty()) {
        spec.erase(spellId);
        if (spec.empty()) specs_.erase(specId);
    } else {
        spec[spellId] = change;
    }
    touch();
}

void SpellPlaces::useRole(uint16_t specId, uint32_t spellId, uint8_t mask) {
    const auto spec = specs_.find(specId);
    if (spec == specs_.end()) return;
    const auto spell = spec->second.find(spellId);
    if (spell == spec->second.end()) return;
    spell->second.on = static_cast<uint8_t>(spell->second.on & ~mask);
    spell->second.off = static_cast<uint8_t>(spell->second.off & ~mask);
    if (spell->second.empty()) spec->second.erase(spell);
    if (spec->second.empty()) specs_.erase(spec);
    touch();
}

int SpellPlaces::useRolesForAll(uint16_t specId, uint8_t mask) {
    const auto spec = specs_.find(specId);
    if (spec == specs_.end()) return 0;
    int changed = 0;
    for (auto it = spec->second.begin(); it != spec->second.end();) {
        Override& change = it->second;
        if ((change.on | change.off) & mask) ++changed;
        change.on = static_cast<uint8_t>(change.on & ~mask);
        change.off = static_cast<uint8_t>(change.off & ~mask);
        it = change.empty() ? spec->second.erase(it) : std::next(it);
    }
    if (spec->second.empty()) specs_.erase(spec);
    if (changed) touch();
    return changed;
}

const std::unordered_map<uint32_t, Override>* SpellPlaces::overridesFor(uint16_t specId) const {
    const auto spec = specs_.find(specId);
    return spec == specs_.end() ? nullptr : &spec->second;
}

std::vector<uint16_t> SpellPlaces::specsTurningOn(Place place) const {
    std::vector<uint16_t> specs;
    for (const auto& [specId, spells] : specs_) {
        for (const auto& [spellId, change] : spells) {
            if (change.on & bit(place)) {
                specs.push_back(specId);
                break;
            }
        }
    }
    return specs;
}

void SpellPlaces::setRecentHidden(uint16_t specId, uint32_t spellId, bool hidden) {
    if (specId == 0 || spellId == 0) return;
    auto& spec = specs_[specId];
    Override change = spec.count(spellId) ? spec[spellId] : Override{};
    const uint8_t b = bit(Place::Recent);
    change.on = static_cast<uint8_t>(change.on & ~b);
    change.off = hidden ? static_cast<uint8_t>(change.off | b) : static_cast<uint8_t>(change.off & ~b);
    if (change.empty()) {
        spec.erase(spellId);
        if (spec.empty()) specs_.erase(specId);
    } else {
        spec[spellId] = change;
    }
    touch();
}

void SpellPlaces::clear() {
    specs_.clear();
    touch();
}

std::string SpellPlaces::toJson() const {
    rapidjson::Document doc;
    doc.SetObject();
    auto& alloc = doc.GetAllocator();
    doc.AddMember("version", kJsonVersion, alloc);
    rapidjson::Value specsObj(rapidjson::kObjectType);
    // Sorted, so the file only changes where a choice did
    std::vector<uint16_t> specIds;
    for (const auto& [specId, spells] : specs_) specIds.push_back(specId);
    std::sort(specIds.begin(), specIds.end());
    for (uint16_t specId : specIds) {
        const auto& spells = specs_.at(specId);
        std::vector<uint32_t> spellIds;
        for (const auto& [spellId, change] : spells) spellIds.push_back(spellId);
        std::sort(spellIds.begin(), spellIds.end());
        rapidjson::Value spellsObj(rapidjson::kObjectType);
        for (uint32_t spellId : spellIds) {
            const Override& change = spells.at(spellId);
            rapidjson::Value entry(rapidjson::kObjectType);
            entry.AddMember("on", change.on, alloc);
            entry.AddMember("off", change.off, alloc);
            const std::string key = std::to_string(spellId);
            spellsObj.AddMember(rapidjson::Value(key.c_str(), alloc), entry, alloc);
        }
        const std::string key = std::to_string(specId);
        specsObj.AddMember(rapidjson::Value(key.c_str(), alloc), spellsObj, alloc);
    }
    doc.AddMember("places", specsObj, alloc);
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
    doc.Accept(writer);
    return buffer.GetString();
}

bool SpellPlaces::fromJson(const std::string& json) {
    specs_.clear();
    touch();
    if (json.empty()) return true;
    rapidjson::Document doc;
    doc.Parse(json.c_str());
    if (doc.HasParseError() || !doc.IsObject()) {
        AWOW_LOG_INFO("SETTINGS", "Spell places settings could not be read; every spell follows its role");
        return false;
    }
    const int version = doc.HasMember("version") && doc["version"].IsInt() ? doc["version"].GetInt() : 1;
    if (version < kJsonVersion) return readOldFormat(json);

    forEachSpec(doc, "places", [this](uint16_t specId, const rapidjson::Value& spells) {
        if (!spells.IsObject()) return;
        for (auto it = spells.MemberBegin(); it != spells.MemberEnd(); ++it) {
            uint32_t spellId = 0;
            if (!parseIdKey(it->name.GetString(), spellId) || spellId == 0 || !it->value.IsObject()) continue;
            Override change;
            if (it->value.HasMember("on") && it->value["on"].IsUint()) {
                change.on = static_cast<uint8_t>(it->value["on"].GetUint());
            }
            if (it->value.HasMember("off") && it->value["off"].IsUint()) {
                change.off = static_cast<uint8_t>(it->value["off"].GetUint());
            }
            if (!change.empty()) specs_[specId][spellId] = change;
        }
    });
    return true;
}

bool SpellPlaces::readOldFormat(const std::string& json) {
    rapidjson::Document doc;
    doc.Parse(json.c_str());
    const int version = doc.HasMember("version") && doc["version"].IsInt() ? doc["version"].GetInt() : 1;
    // Before version 4 the lists were kept by class name; they were never
    // carried over then either
    if (version < 4) return true;

    // A spell the user had listed shows exactly where it did: the places it
    // had turn on, and the cast places it didn't have turn off. Spells they
    // never listed follow their role.
    forEachSpec(doc, "specs", [this](uint16_t specId, const rapidjson::Value& spells) {
        if (!spells.IsObject()) return;
        for (auto it = spells.MemberBegin(); it != spells.MemberEnd(); ++it) {
            uint32_t spellId = 0;
            if (!parseIdKey(it->name.GetString(), spellId) || spellId == 0 || !it->value.IsUint()) continue;
            const uint8_t had = fromOldMask(it->value.GetUint());
            if (had == 0) continue;
            Override& change = specs_[specId][spellId];
            change.on |= had;
            change.off |= static_cast<uint8_t>(kCastPlaces & ~had);
        }
    });
    // Auras the user listed for raid frames or nameplates. The buff and
    // debuff panels showed everything that wasn't left out, so only their
    // exclusions carry over.
    constexpr uint8_t kListedAuraPlaces = bit(Place::RaidFrames) | bit(Place::Nameplates);
    forEachSpec(doc, "auras", [this](uint16_t specId, const rapidjson::Value& auras) {
        if (!auras.IsObject()) return;
        for (auto it = auras.MemberBegin(); it != auras.MemberEnd(); ++it) {
            uint32_t spellId = 0;
            if (!parseIdKey(it->name.GetString(), spellId) || spellId == 0 || !it->value.IsObject()) continue;
            if (!it->value.HasMember("loc") || !it->value["loc"].IsUint()) continue;
            const uint8_t had = static_cast<uint8_t>(fromOldMask(it->value["loc"].GetUint()) & kListedAuraPlaces);
            if (had == 0) continue;
            Override& change = specs_[specId][spellId];
            change.on = static_cast<uint8_t>((change.on & ~kListedAuraPlaces) | had);
            change.off = static_cast<uint8_t>((change.off & ~kListedAuraPlaces) | (kListedAuraPlaces & ~had));
        }
    });
    const auto exclusions = [this, &doc](const char* section, Place place) {
        forEachSpec(doc, section, [this, place](uint16_t specId, const rapidjson::Value& ids) {
            if (!ids.IsArray()) return;
            for (const auto& id : ids.GetArray()) {
                if (!id.IsUint() || id.GetUint() == 0) continue;
                Override& change = specs_[specId][id.GetUint()];
                change.on = static_cast<uint8_t>(change.on & ~bit(place));
                change.off |= bit(place);
            }
        });
    };
    exclusions("gcdExclusions", Place::Recent);
    exclusions("buffExclusions", Place::Buffs);
    exclusions("debuffExclusions", Place::Debuffs);
    return true;
}

void SpellPlaces::loadFromSettings() {
    auto& cache = SettingsCache::instance();
    auto& settings = cache.get();
    if (!settings.spellPlacesJson.empty()) {
        fromJson(settings.spellPlacesJson);
        return;
    }
    if (!settings.spellAssignmentJson.empty()) {
        // Carried over once; the old key goes
        fromJson(settings.spellAssignmentJson);
        settings.spellPlacesJson = toJson();
        settings.spellAssignmentJson.clear();
        cache.markDirty();
        return;
    }
    clear();
}

void SpellPlaces::saveToSettings() {
    auto& cache = SettingsCache::instance();
    cache.get().spellPlacesJson = toJson();
    cache.markDirty();
}

}  // namespace spell_places
