#include "TriggerEvaluators/UntilEventEvaluator.h"
#include "Database/SpellCastDatabase.h"
#include "Database/CombatDatabase.h"
#include "Database/AuraDatabase.h"
#include "Database/EventDatabase.h"
#include "Core/StringInterner.h"

#include <algorithm>
#include <climits>

namespace trigger_eval {

namespace {

void addLaterEvent(std::vector<LaterEvent>& out, const EventDatabase* eventDb, std::string unit, int32_t time_ms) {
    LaterEvent event;
    event.time_ms = time_ms;
    event.hasPosition = findPositionAtTime(eventDb, unit, time_ms, event.x, event.y);
    event.unit = std::move(unit);
    out.push_back(std::move(event));
}

// When a once-drawn note stops showing by itself
int32_t untilHideTime(const CachedAnnotationEvent& note, const AutoAnnotationTrigger& trigger) {
    if (trigger.durationType == AnnotationDuration::Encounter) return INT32_MAX;
    return note.timestamp_ms + trigger.durationMs;
}

} // namespace

std::vector<LaterEvent> findLaterEvents(
    const AutoAnnotationTrigger& trigger,
    const SpellCastDatabase* spellCasts,
    const CombatDatabase* combat,
    const AuraDatabase* auras,
    const EventDatabase* eventDb
) {
    std::vector<LaterEvent> events;
    if (!trigger.endsOnEvent()) return events;
    const uint32_t spellId = trigger.untilSpellId;

    switch (trigger.untilEvent) {
        case UntilEvent::Hit:
            if (!combat) break;
            for (const auto& [targetGuidId, records] : combat->getDamageTakenIndex()) {
                const std::string_view victim = guidInterner().lookup(targetGuidId);
                if (!victim.starts_with("Player-")) continue;
                for (const CombatRecord* record : records) {
                    if (record->spell_id == spellId) addLaterEvent(events, eventDb, std::string(victim), record->timestamp_ms);
                }
            }
            break;
        case UntilEvent::AuraApplied:
            if (!auras) break;
            for (const auto& [targetGuid, instances] : auras->getAllTargetAuras()) {
                for (const auto& instance : instances) {
                    if (instance.spell_id == spellId) addLaterEvent(events, eventDb, targetGuid, instance.applied_at_ms);
                }
            }
            break;
        case UntilEvent::CastSuccess:
            if (!spellCasts) break;
            for (const auto& [casterGuid, casts] : spellCasts->getAllActorCasts()) {
                for (const auto& cast : casts) {
                    if (cast.spell_id == spellId && !cast.cancelled) addLaterEvent(events, eventDb, casterGuid, cast.end_timestamp_ms);
                }
            }
            break;
    }

    std::stable_sort(events.begin(), events.end(),
                     [](const LaterEvent& a, const LaterEvent& b) { return a.time_ms < b.time_ms; });
    return events;
}

void endNotesOn(
    const AutoAnnotationTrigger& trigger,
    const std::vector<LaterEvent>& events,
    std::vector<CachedAnnotationEvent>& cached
) {
    if (!trigger.endsOnEvent()) return;
    const float radiusSq = trigger.untilRadius * trigger.untilRadius;
    int32_t lastCounted = INT32_MIN;

    for (const LaterEvent& later : events) {
        if (trigger.untilMatch == UntilMatch::Near && !later.hasPosition) continue;
        if (trigger.untilMatch == UntilMatch::Oldest) {
            if (lastCounted != INT32_MIN && later.time_ms - lastCounted < kSameMomentMs) continue;
            lastCounted = later.time_ms;
        }

        CachedAnnotationEvent* best = nullptr;
        float bestDistSq = 0.0f;
        for (auto& note : cached) {
            if (note.triggerId != trigger.id || note.isDuringDebuffSample) continue;
            // Showing at that moment, and not drawn by the same moment's event
            if (note.eventTimestamp_ms >= later.time_ms) continue;
            if (later.time_ms >= untilHideTime(note, trigger) || later.time_ms >= note.negatedAt_ms) continue;

            if (trigger.untilMatch != UntilMatch::Near) {
                if (trigger.untilMatch == UntilMatch::SameUnit && note.targetGuid != later.unit) continue;
                if (!best || note.timestamp_ms < best->timestamp_ms) best = &note;
                continue;
            }
            const float dx = note.worldX - later.x;
            const float dy = note.worldY - later.y;
            const float distSq = dx * dx + dy * dy;
            if (distSq > radiusSq) continue;
            if (!best || distSq < bestDistSq) {
                best = &note;
                bestDistSq = distSq;
            }
        }
        if (best) best->negatedAt_ms = later.time_ms;
    }
}

void endNotesOnLaterEvents(
    const std::vector<AutoAnnotationTrigger>& triggers,
    std::vector<CachedAnnotationEvent>& cached,
    const SpellCastDatabase* spellCasts,
    const CombatDatabase* combat,
    const AuraDatabase* auras,
    const EventDatabase* eventDb
) {
    for (const auto& trigger : triggers) {
        if (!trigger.enabled || !trigger.endsOnEvent()) continue;
        endNotesOn(trigger, findLaterEvents(trigger, spellCasts, combat, auras, eventDb), cached);
    }
}

} // namespace trigger_eval
