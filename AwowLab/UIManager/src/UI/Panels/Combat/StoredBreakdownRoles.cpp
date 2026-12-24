#include "UI/Panels/Combat/StoredBreakdownRoles.h"

#include "Core/Benchmark/ClassificationSuggester.h"
#include "Core/Benchmark/ProfileExtractor.h"
#include "Database/EventTypes.h"
#include "Parser/SpecializationColors.h"
#include "Core/SpellNameDatabase.h"

#include <algorithm>

void StoredBreakdownRoles::setPull(const ExtractedData* data) {
    if (data == data_) return;
    data_ = data;
    suggested_.clear();
}

void StoredBreakdownRoles::prepare(const std::string& guid, uint16_t specId,
                                   std::unordered_set<uint32_t>& castSpells) {
    castSpells.clear();
    if (!data_) return;
    int32_t pullEnd = 0;
    for (const auto& cast : data_->spellCastEvents) {
        pullEnd = std::max(pullEnd, cast.end_timestamp_ms);
        if (cast.actor_guid == guid && !cast.cancelled) castSpells.insert(cast.spell_id);
    }
    if (specId == 0 || !suggested_.insert(guid).second) return;
    suggestFor(guid, specId, pullEnd);
}

void StoredBreakdownRoles::prepareAll(const std::vector<std::pair<std::string, uint16_t>>& players) {
    if (!data_) return;
    int32_t pullEnd = 0;
    for (const auto& cast : data_->spellCastEvents) pullEnd = std::max(pullEnd, cast.end_timestamp_ms);
    benchmark::ClassificationStore::BatchGuard batch(benchmark::ClassificationStore::instance());
    for (const auto& [guid, specId] : players) {
        if (specId == 0 || !suggested_.insert(guid).second) continue;
        suggestFor(guid, specId, pullEnd);
    }
}

void StoredBreakdownRoles::suggestFor(const std::string& guid, uint16_t specId, int32_t pullEnd) {
    // Suggestions for what this player cast; rulings already made are kept
    auto& store = benchmark::ClassificationStore::instance();
    std::unordered_set<uint32_t> ignored;
    if (const auto* existing = store.find(specId)) {
        for (uint32_t id : existing->ignoredSpellIds()) ignored.insert(id);
    }
    const std::string specName = parser::getSpecName(specId);
    benchmark::SuggesterInput input =
        benchmark::buildSuggesterInput(*data_, guid, specId, specName, pullEnd, ignored);
    input.fallbackName = [](uint32_t id) {
        return SpellNameDatabase::instance().hasSpellName(id) ? std::string(SPELL_NAME(id)) : std::string();
    };
    benchmark::SpecClassification suggested = benchmark::suggestClassifications(input);
    suggested.specId = specId;
    suggested.specName = specName;
    store.mergeSuggestions(suggested);
}

BreakdownRoles::Role StoredBreakdownRoles::roleOf(uint16_t specId, uint32_t spellId) const {
    Role role;
    const auto* spec = benchmark::ClassificationStore::instance().find(specId);
    const auto* spell = spec ? spec->findSpell(spellId) : nullptr;
    if (!spell) return role;
    role.role = spell->role;
    role.suggested = spell->suggestedRole;
    role.ruled = spell->confirmed;
    role.changed = spell->confirmed && spell->role != spell->suggestedRole;
    return role;
}

void StoredBreakdownRoles::setRole(uint16_t specId, uint32_t spellId, const std::string& spellName,
                                   benchmark::CastRole role) {
    benchmark::ClassificationStore::instance().ruleSpell(specId, parser::getSpecName(specId), spellId, spellName,
                                                         role);
}

void StoredBreakdownRoles::useSuggested(uint16_t specId, uint32_t spellId) {
    benchmark::ClassificationStore::instance().useSuggestion(specId, spellId);
}
