#pragma once

#include <cstdint>
#include <string>
#include <unordered_set>

#include "Core/Benchmark/SpellClassification.h"

// Where the breakdown's By role grouping gets each spell's role. The replay
// hands it one backed by the classification store, so a role changed in the
// breakdown is the one the benchmark uses, and the other way round. The
// overlay has none and shows the plain list.
class BreakdownRoles {
public:
    virtual ~BreakdownRoles() = default;

    // Called when the breakdown opens on a player. Fills the spells they
    // cast in this pull (what tells a proc from a pressed spell), and may make
    // role suggestions for their spec from it.
    virtual void prepare(const std::string& guid, uint16_t specId, std::unordered_set<uint32_t>& castSpells) = 0;

    struct Role {
        benchmark::CastRole role = benchmark::CastRole::Unclassified;
        benchmark::CastRole suggested = benchmark::CastRole::Unclassified;
        bool ruled = false;     // the user ruled on it
        bool changed = false;   // and differently from the suggestion
    };
    virtual Role roleOf(uint16_t specId, uint32_t spellId) const = 0;

    // The user picked a role from the spell's menu
    virtual void setRole(uint16_t specId, uint32_t spellId, const std::string& spellName,
                         benchmark::CastRole role) = 0;
    // The user took their ruling back
    virtual void useSuggested(uint16_t specId, uint32_t spellId) = 0;
};
