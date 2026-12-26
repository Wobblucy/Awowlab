#include "TriggerEvaluators/TriggerEvaluatorCommon.h"
#include "Database/EventDatabase.h"
#include <algorithm>
#include <cmath>
#include <functional>
#include <unordered_map>

namespace trigger_eval {

uint64_t makeEventKey(uint64_t triggerId, int32_t timestamp_ms, const std::string& targetGuid) {
    // The full GUID keeps separate instances of the same creature apart.
    uint64_t hash = triggerId;
    hash ^= static_cast<uint64_t>(timestamp_ms) << 16;
    hash ^= std::hash<std::string>{}(targetGuid);
    return hash;
}

bool findPositionAtTime(const EventDatabase* eventDb, const std::string& actorGuid,
                        int32_t timestamp_ms, float& outX, float& outY,
                        uint16_t* outFacing) {
    if (!eventDb) return false;

    // Latest position at or before the timestamp, within 5s. If there is none before,
    // fall back to the earliest one after.
    float bestX = 0, bestY = 0;
    uint16_t bestFacing = 0;
    int32_t bestTime = INT32_MIN;
    bool found = false;

    eventDb->forEachEventInWindow(timestamp_ms, 5000, [&](const ActorEvent& event) {
        if (event.source_guid != actorGuid) return;

        if (event.timestamp_ms <= timestamp_ms) {
            if (event.timestamp_ms > bestTime) {
                bestTime = event.timestamp_ms;
                bestX = event.x_loc;
                bestY = event.y_loc;
                bestFacing = event.facing_radians;
                found = true;
            }
        } else if (!found) {
            if (bestTime == INT32_MIN || event.timestamp_ms < bestTime) {
                bestTime = event.timestamp_ms;
                bestX = event.x_loc;
                bestY = event.y_loc;
                bestFacing = event.facing_radians;
                found = true;
            }
        }
    });

    if (found) {
        outX = bestX;
        outY = bestY;
        if (outFacing) {
            *outFacing = bestFacing;
        }
    }
    return found;
}

void fanOutCopies(const std::vector<AutoAnnotationTrigger>& triggers, std::vector<CachedAnnotationEvent>& events) {
    std::unordered_map<uint64_t, const AutoAnnotationTrigger*> fanned;
    for (const auto& trigger : triggers) {
        if (trigger.fansOut()) fanned.emplace(trigger.id, &trigger);
    }
    if (fanned.empty()) return;

    constexpr float kFacingUnits = 10000.0f;
    constexpr float kFullTurn = 6.28318531f;
    std::vector<CachedAnnotationEvent> out;
    out.reserve(events.size());
    for (auto& event : events) {
        const auto it = fanned.find(event.triggerId);
        if (it == fanned.end()) {
            out.push_back(std::move(event));
            continue;
        }
        const AutoAnnotationTrigger& trigger = *it->second;
        const int copies = std::min(trigger.copies, AutoAnnotationTrigger::kMaxCopies);
        for (int i = 0; i < copies; ++i) {
            const float turn = (static_cast<float>(i) - static_cast<float>(copies - 1) * 0.5f) *
                               trigger.copiesApart_deg * kAnnotationDegToRad;
            CachedAnnotationEvent copy = event;
            copy.besideAnother = i != (copies - 1) / 2;
            if (copy.hasFacing) {
                float facing = std::fmod(static_cast<float>(event.anchorFacing) / kFacingUnits + turn, kFullTurn);
                if (facing < 0.0f) facing += kFullTurn;
                copy.anchorFacing = static_cast<uint16_t>(std::lround(facing * kFacingUnits));
            }
            if (copy.hasProjectileEnd && trigger.motion.endMode == ProjectileEndMode::InFacingDirection) {
                const float x = event.projectileEndX - event.worldX;
                const float y = event.projectileEndY - event.worldY;
                copy.projectileEndX = event.worldX + x * std::cos(turn) - y * std::sin(turn);
                copy.projectileEndY = event.worldY + x * std::sin(turn) + y * std::cos(turn);
            }
            // The samples of one aura are one drawing; each copy is its own
            if (copy.sampleChainId != 0) copy.sampleChainId += static_cast<uint64_t>(i) * 0x9E3779B97F4A7C15ull;
            out.push_back(std::move(copy));
        }
    }
    events = std::move(out);
}

std::string stripInstanceSuffix(std::string_view name) {
    if (name.size() < 4) return std::string(name);

    size_t parenClose = name.rfind(')');
    if (parenClose != name.size() - 1) return std::string(name);

    size_t parenOpen = name.rfind('(');
    if (parenOpen == std::string_view::npos || parenOpen < 2) return std::string(name);

    if (name[parenOpen - 1] != ' ') return std::string(name);

    std::string_view between = name.substr(parenOpen + 1, parenClose - parenOpen - 1);
    if (between.empty()) return std::string(name);
    for (char c : between) {
        if (c < '0' || c > '9') return std::string(name);
    }

    return std::string(name.substr(0, parenOpen - 1));
}

} // namespace trigger_eval
