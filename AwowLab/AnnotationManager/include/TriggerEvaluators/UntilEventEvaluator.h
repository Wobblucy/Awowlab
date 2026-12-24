#pragma once

#include "TriggerEvaluators/TriggerEvaluatorCommon.h"

#include <string>
#include <vector>

class SpellCastDatabase;
class CombatDatabase;
class AuraDatabase;
class EventDatabase;

namespace trigger_eval {

// One time a rule's "until" event happened: when, where and to whom
struct LaterEvent {
    int32_t time_ms = 0;
    float x = 0.0f;
    float y = 0.0f;
    bool hasPosition = false;
    std::string unit;
};

// Every time the rule's until spell did its event in the pull, by time
std::vector<LaterEvent> findLaterEvents(
    const AutoAnnotationTrigger& trigger,
    const SpellCastDatabase* spellCasts,
    const CombatDatabase* combat,
    const AuraDatabase* auras,
    const EventDatabase* eventDb
);

// Each later event takes away one of the rule's notes that is showing when
// it happens: the nearest within the rule's radius, the oldest drawn for the
// same unit, or the oldest of all. For the oldest of all, events closer
// together than kSameMomentMs are one event. A note it takes away is cut
// short there (negatedAt_ms).
inline constexpr int32_t kSameMomentMs = 1000;

void endNotesOn(
    const AutoAnnotationTrigger& trigger,
    const std::vector<LaterEvent>& events,
    std::vector<CachedAnnotationEvent>& cached
);

// The two above for every rule that ends on an event
void endNotesOnLaterEvents(
    const std::vector<AutoAnnotationTrigger>& triggers,
    std::vector<CachedAnnotationEvent>& cached,
    const SpellCastDatabase* spellCasts,
    const CombatDatabase* combat,
    const AuraDatabase* auras,
    const EventDatabase* eventDb
);

} // namespace trigger_eval
