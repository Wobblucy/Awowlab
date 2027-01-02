#pragma once
#include "../EventExtractorContext.h"
#include "Parser/Parser_Dispel.h"
#include <optional>
#include <vector>

namespace awow::extract {

// Handle SPELL_DISPEL, SPELL_INTERRUPT, SPELL_STOLEN, SPELL_DISPEL_FAILED events
// Returns true if the event was handled and should be skipped in main loop.
// at is the time to note, for a caller with its own clock (the overlay).
inline bool extractDispelInterruptEvent(
    std::string_view eventType,
    const std::vector<std::string_view>& tokens,
    std::vector<DispelInterruptEvent>& events,
    const std::function<void(uint32_t, std::string_view)>& registerSpellName,
    const std::function<void(std::string_view, std::string_view)>& registerGuidName,
    std::optional<int32_t> at = std::nullopt
) {
    using Kind = DispelInterruptEvent::EventType;

    // What all four lines have
    const auto common = [&](const auto& data, Kind kind) {
        registerGuidName(data.source_guid, data.source_name);
        registerGuidName(data.dest_guid, data.dest_name);
        registerSpellName(data.spell.spell_id, data.spell.spell_name);

        DispelInterruptEvent event;
        event.source_guid = std::string(data.source_guid);
        event.source_name = std::string(data.source_name);
        event.target_guid = std::string(data.dest_guid);
        event.target_name = std::string(data.dest_name);
        event.timestamp_ms = at.value_or(data.timestamp_ms);
        event.spell_id = data.spell.spell_id;
        event.spell_name = std::string(data.spell.spell_name);
        event.event_type = kind;
        event.aura_type = AuraType::Unknown;
        return event;
    };
    // The aura that was removed, or the cast that was stopped
    const auto hit = [&](DispelInterruptEvent& event, const auto& data) {
        registerSpellName(data.extra_spell_id, data.extra_spell_name);
        event.extra_spell_id = data.extra_spell_id;
        event.extra_spell_name = std::string(data.extra_spell_name);
        event.extra_spell_school = data.extra_spell_school;
    };

    if (eventType == "SPELL_DISPEL") {
        if (tokens.size() >= parser::EventParser<parser::SpellDispelTag>::expected_token_count()) {
            const auto data = parser::EventParser<parser::SpellDispelTag>::parse_and_return(tokens);
            auto event = common(data, Kind::Dispel);
            hit(event, data);
            event.aura_type = data.aura_type;
            events.push_back(std::move(event));
        }
        return true;
    }
    if (eventType == "SPELL_INTERRUPT") {
        if (tokens.size() >= parser::EventParser<parser::SpellInterruptTag>::expected_token_count()) {
            const auto data = parser::EventParser<parser::SpellInterruptTag>::parse_and_return(tokens);
            auto event = common(data, Kind::Interrupt);
            hit(event, data);
            events.push_back(std::move(event));
        }
        return true;
    }
    if (eventType == "SPELL_STOLEN") {
        if (tokens.size() >= parser::EventParser<parser::SpellStolenTag>::expected_token_count()) {
            const auto data = parser::EventParser<parser::SpellStolenTag>::parse_and_return(tokens);
            auto event = common(data, Kind::Stolen);
            hit(event, data);
            event.aura_type = data.aura_type;
            events.push_back(std::move(event));
        }
        return true;
    }
    if (eventType == "SPELL_DISPEL_FAILED") {
        if (tokens.size() >= parser::EventParser<parser::SpellDispelFailedTag>::expected_token_count()) {
            const auto data = parser::EventParser<parser::SpellDispelFailedTag>::parse_and_return(tokens);
            events.push_back(common(data, Kind::DispelFailed));
        }
        return true;
    }
    return false;
}

} // namespace awow::extract
