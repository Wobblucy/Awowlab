#pragma once
#include <vector>
#include <algorithm>
#include "OutputWriter.h"
#include "Core/StringInterner.h"

// EventDatabase keeps position events sorted by timestamp in one vector and
// answers range queries with a binary search. Events are stored as
// ActorEventCompact (28 bytes) and expanded to ActorEvent during iteration.
// Events with the same timestamp keep the order they were loaded in.
class EventDatabase {
private:
    std::vector<ActorEventCompact> events_;  // Sorted by timestamp_ms (negative = before encounter)
    int32_t min_timestamp_ = 0;
    int32_t max_timestamp_ = 0;

    // Convert full ActorEvent to compact form for storage
    static ActorEventCompact toCompact(const ActorEvent& event) {
        ActorEventCompact compact{};
        compact.guid_id = guidInterner().intern(event.source_guid);
        compact.name_id = actorNameInterner().intern(event.source_actor);
        compact.timestamp_ms = event.timestamp_ms;
        compact.x_loc = event.x_loc;
        compact.y_loc = event.y_loc;
        compact.map_id = event.map_id;
        compact.actor_type = static_cast<uint8_t>(event.actor_type);
        compact.flags_affiliation = static_cast<uint8_t>(event.flags.affiliation) & 0x3;
        compact.flags_reaction = static_cast<uint8_t>(event.flags.reaction) & 0x3;
        compact.flags_controller = static_cast<uint8_t>(event.flags.controller) & 0x1;
        compact.flags_unit_type = static_cast<uint8_t>(event.flags.unitType) & 0x7;
        compact.padding = 0;
        compact.facing_radians = event.facing_radians;
        return compact;
    }

    // Expand compact event to full ActorEvent for callbacks (zero-copy)
    static ActorEvent fromCompact(const ActorEventCompact& compact) {
        ActorEvent event{};
        event.source_guid = guidInterner().lookup(compact.guid_id);       // string_view, no allocation
        event.source_actor = actorNameInterner().lookup(compact.name_id); // string_view, no allocation
        event.timestamp_ms = compact.timestamp_ms;
        event.x_loc = compact.x_loc;
        event.y_loc = compact.y_loc;
        event.map_id = compact.map_id;
        event.actor_type = static_cast<ActorType>(compact.actor_type);
        event.flags.affiliation = static_cast<UnitAffiliation>(compact.flags_affiliation);
        event.flags.reaction = static_cast<UnitReaction>(compact.flags_reaction);
        event.flags.controller = static_cast<UnitController>(compact.flags_controller);
        event.flags.unitType = static_cast<UnitType>(compact.flags_unit_type);
        event.facing_radians = compact.facing_radians;
        return event;
    }

public:
    // Load events from a vector (one-time initialization)
    void loadEvents(const std::vector<ActorEvent>& events) {
        events_.clear();

        if (events.empty()) {
            min_timestamp_ = 0;
            max_timestamp_ = 0;
            return;
        }

        // One vector rather than a tree: a tree node costs three pointers
        // and a heap block per event, several times the event itself
        events_.reserve(events.size());
        for (const auto& event : events) {
            events_.push_back(toCompact(event));
        }
        std::stable_sort(events_.begin(), events_.end(),
            [](const ActorEventCompact& a, const ActorEventCompact& b) {
                return a.timestamp_ms < b.timestamp_ms;
            });

        min_timestamp_ = events_.front().timestamp_ms;
        max_timestamp_ = events_.back().timestamp_ms;
    }

    // Iteration over events in a time window (expands to full ActorEvent)
    // Callback signature: void(const ActorEvent&)
    template<typename Func>
    void forEachEventInWindow(int32_t center_time_ms, int32_t window_ms, Func&& callback) const {
        if (events_.empty()) {
            return;
        }

        // Calculate time range (signed arithmetic handles negative timestamps naturally)
        int32_t start_time = center_time_ms - window_ms;
        int32_t end_time = center_time_ms + window_ms;

        // Binary search for [start_time, end_time]
        auto start_it = std::lower_bound(events_.begin(), events_.end(), start_time,
            [](const ActorEventCompact& e, int32_t t) { return e.timestamp_ms < t; });
        auto end_it = std::upper_bound(start_it, events_.end(), end_time,
            [](int32_t t, const ActorEventCompact& e) { return t < e.timestamp_ms; });

        // Expand compact events to full ActorEvent for callback
        for (auto it = start_it; it != end_it; ++it) {
            callback(fromCompact(*it));
        }
    }

    // Iteration over all events (expands to full ActorEvent)
    // Callback signature: void(const ActorEvent&)
    template<typename Func>
    void forEachEvent(Func&& callback) const {
        for (const auto& event : events_) {
            callback(fromCompact(event));
        }
    }

    // Get timestamp range (can be negative for pre-encounter events)
    int32_t getMinTimestamp() const { return min_timestamp_; }
    int32_t getMaxTimestamp() const { return max_timestamp_; }
    size_t size() const { return events_.size(); }
    bool empty() const { return events_.empty(); }

    // Get mapId from the first event with valid map_id (useful when MAP_CHANGE events don't fire)
    uint16_t getFirstMapId() const {
        for (const auto& event : events_) {
            if (event.map_id != 0) {
                return event.map_id;
            }
        }
        return 0;
    }

    // Get position from the first event (useful for fallback grid centering)
    float getFirstX() const {
        if (events_.empty()) return 0.0f;
        return events_.front().x_loc;
    }

    float getFirstY() const {
        if (events_.empty()) return 0.0f;
        return events_.front().y_loc;
    }
};
