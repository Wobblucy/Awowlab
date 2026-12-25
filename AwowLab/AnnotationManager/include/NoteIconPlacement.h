#pragma once

#include "AnnotationMotionTypes.h"
#include "AnnotationTypes.h"

#include <algorithm>
#include <cmath>
#include <utility>

// Where on the floor a note's spell icon goes: inside a cone or a beam, and at
// the near edge of a circle, so it doesn't cover the unit standing in it.
namespace map_notes {

// A circle as big as the room keeps its icon this near its middle (yards)
inline constexpr float kIconReach = 14.0f;

// `towardX`, `towardY`: the way to the viewer along the floor, length 1
inline std::pair<float, float> iconSpot(const Annotation& note, const MotionState& at, float towardX, float towardY) {
    switch (note.shape) {
        case AnnotationShape::Cone: {
            // From its tip, along the way it points
            const float length = note.dimensions[0];
            float x = at.posX;
            float y = at.posY;
            float rotation = at.rotation;
            if (note.hasSourcePosition) {
                rotation = -std::atan2(at.posX - note.sourceX, at.posY - note.sourceY);
                x = note.sourceX;
                y = note.sourceY;
            }
            const float out = std::min(length * 0.6f, kIconReach);
            return {x - std::sin(rotation) * out, y + std::cos(rotation) * out};
        }
        case AnnotationShape::Line:
        case AnnotationShape::Rectangle:
            if (note.hasSourcePosition) return {(note.sourceX + at.posX) * 0.5f, (note.sourceY + at.posY) * 0.5f};
            return {at.posX, at.posY};
        default: {
            const float out = std::min(note.dimensions[0], kIconReach);
            return {at.posX + towardX * out, at.posY + towardY * out};
        }
    }
}

}  // namespace map_notes
