#pragma once
#include <cstdint>

// Output of ActorPositionInterpolator, passed to AnnotationManager::updatePositions()
struct InterpolatedPosition {
    float x;
    float y;
    float facing;                // Radians, 0 to 2*pi
    bool hasPosition;
    bool hasFacing;              // True if facing data is valid
    int32_t lastEventTimestamp;  // Negative = before encounter start
    float scaleOverride = 1.0f;  // Per-actor scale multiplier (Play Along's clone and player: 1.3)
    float opacity = 1.0f;        // Per-actor opacity, 0 to 1
    float speed = 0.0f;          // Over the ground, in yards per second
    bool orientedShape = false;  // Drawn as a cone turned to the actor's facing, whatever its
                                 // appearance (Play Along's clone and player)
};
