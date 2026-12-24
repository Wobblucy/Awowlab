#pragma once

#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "UI/Panels/Combat/BreakdownRoles.h"

struct ExtractedData;

// The breakdown's roles from the classification store: the user's rulings
// first, then the suggester's. Opening a player makes suggestions for their
// spells from this pull, the same ones the Compare wizard and Play Along make.
class StoredBreakdownRoles : public BreakdownRoles {
public:
    // The pull the replay shows; may be null
    void setPull(const ExtractedData* data);

    void prepare(const std::string& guid, uint16_t specId, std::unordered_set<uint32_t>& castSpells) override;
    // Suggestions for every player of the pull at once (guid and spec), in
    // one batch so the store is written at most once. Players already done
    // for this pull are skipped.
    void prepareAll(const std::vector<std::pair<std::string, uint16_t>>& players);
    Role roleOf(uint16_t specId, uint32_t spellId) const override;
    void setRole(uint16_t specId, uint32_t spellId, const std::string& spellName,
                 benchmark::CastRole role) override;
    void useSuggested(uint16_t specId, uint32_t spellId) override;

private:
    void suggestFor(const std::string& guid, uint16_t specId, int32_t pullEnd);

    const ExtractedData* data_ = nullptr;
    // Players whose spells were already suggested for, in this pull
    std::unordered_set<std::string> suggested_;
};
