#pragma once

#include "AutoAnnotationTypes.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

// The named looks a map note can take: each a full set of what a rule
// draws (shape, where, when, size, colour), so one click on a boss cast
// makes a working rule. A rule whose settings no longer match one reads as
// "your own".
namespace map_notes {

enum class Look : uint8_t { Soak, Spread, Frontal, Pool, Beam, Tether, Count };
inline constexpr int kLookCount = static_cast<int>(Look::Count);

// The id kept in trigger files ("soak") and the end of its string keys
inline constexpr const char* kLookIds[kLookCount] = {"soak", "spread", "frontal", "pool", "beam", "tether"};

inline const char* lookId(Look look) {
    const int i = static_cast<int>(look);
    return i >= 0 && i < kLookCount ? kLookIds[i] : "";
}

inline std::optional<Look> lookFromId(std::string_view id) {
    for (int i = 0; i < kLookCount; ++i) {
        if (id == kLookIds[i]) return static_cast<Look>(i);
    }
    return std::nullopt;
}

// The colour each look is drawn in on the ground, RGB 0-255. Scene colours
// of the notes, not UI tokens; menus tint the look's glyph with them too.
struct LookColour {
    uint8_t r, g, b;
};
inline constexpr LookColour kLookColours[kLookCount] = {
    {70, 150, 255},   // Soak
    {180, 110, 255},  // Spread
    {235, 80, 70},    // Frontal
    {235, 130, 50},   // Pool
    {255, 205, 80},   // Beam
    {255, 205, 80},   // Tether
};
inline constexpr float kLookFillAlpha = 0.45f;

inline std::array<float, 4> lookFill(Look look) {
    const LookColour c = kLookColours[static_cast<int>(look)];
    return {c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, kLookFillAlpha};
}

// Sizes a look is drawn at; a suggestion fills them from the log
struct LookSizes {
    float radius = 0.0f;       // Soak, Spread, Pool
    float length = 0.0f;       // Frontal
    float angle = 0.0f;        // Frontal, degrees
    int32_t durationMs = 0;    // Soak, Frontal, Pool, Beam
};

// The sizes a look starts with
inline LookSizes defaultSizes(Look look) {
    LookSizes sizes;
    switch (look) {
        case Look::Soak: sizes.radius = 8.0f; sizes.durationMs = 6000; break;
        case Look::Spread: sizes.radius = 6.0f; break;
        case Look::Frontal: sizes.length = 30.0f; sizes.angle = 90.0f; sizes.durationMs = 3000; break;
        case Look::Pool: sizes.radius = 10.0f; sizes.durationMs = 20000; break;
        case Look::Beam: sizes.durationMs = 4000; break;
        case Look::Tether: break;
        case Look::Count: break;
    }
    return sizes;
}

// What a new shape starts at, the same sizes the old wizard gave it
inline std::array<float, 4> defaultDimensions(AnnotationShape shape) {
    switch (shape) {
        case AnnotationShape::Rectangle: return {5.0f, 20.0f, 0.5f, 0.0f};
        case AnnotationShape::Cone: return {30.0f, 90.0f, 0.5f, 0.0f};
        case AnnotationShape::Line: return {30.0f, 2.0f, 0.3f, 0.0f};
        case AnnotationShape::Star: return {15.0f, 1.5f, 0.3f, 0.0f};
        case AnnotationShape::Donut: return {15.0f, 8.0f, 0.5f, 0.0f};
        case AnnotationShape::Circle:
        default: return {10.0f, 0.5f, 0.0f, 0.0f};
    }
}

// Sets everything the look decides: when it draws, where, the shape, its
// size and colour. The ability, the caster and every setting outside the
// look (style, edges, offsets, lead time, stacks) are kept.
inline void applyLook(AutoAnnotationTrigger& rule, Look look, const LookSizes* sizesIn = nullptr) {
    const LookSizes defaults = defaultSizes(look);
    LookSizes sizes = sizesIn ? *sizesIn : defaults;
    if (sizes.radius <= 0.0f) sizes.radius = defaults.radius;
    if (sizes.length <= 0.0f) sizes.length = defaults.length;
    if (sizes.angle <= 0.0f) sizes.angle = defaults.angle;
    if (sizes.durationMs <= 0) sizes.durationMs = defaults.durationMs;
    rule.category = TriggerCategory::Spell;
    rule.color = lookFill(look);
    rule.durationType = AnnotationDuration::Timed;
    switch (look) {
        case Look::Soak:
            rule.timing = TriggerTiming::OnCastSuccess;
            rule.anchor = TriggerAnchor::Target;
            rule.shape = AnnotationShape::Circle;
            rule.dimensions = {sizes.radius, 0.5f, 0.0f, 0.0f};
            rule.durationMs = sizes.durationMs;
            break;
        case Look::Spread:
            rule.timing = TriggerTiming::DuringDebuff;
            rule.anchor = TriggerAnchor::Target;
            rule.shape = AnnotationShape::Circle;
            rule.dimensions = {sizes.radius, 0.5f, 0.0f, 0.0f};
            break;
        case Look::Frontal:
            rule.timing = TriggerTiming::OnCastSuccess;
            rule.anchor = TriggerAnchor::CasterFacing;
            rule.shape = AnnotationShape::Cone;
            rule.dimensions = {sizes.length, sizes.angle, 0.5f, 0.0f};
            rule.durationMs = sizes.durationMs;
            break;
        case Look::Pool:
            rule.timing = TriggerTiming::OnDamageTaken;
            rule.anchor = TriggerAnchor::Target;
            rule.shape = AnnotationShape::Circle;
            rule.dimensions = {sizes.radius, 0.5f, 0.0f, 0.0f};
            rule.durationMs = sizes.durationMs;
            break;
        case Look::Beam:
            rule.timing = TriggerTiming::OnCastSuccess;
            rule.anchor = TriggerAnchor::SourceToTarget;
            rule.shape = AnnotationShape::Line;
            rule.dimensions = {30.0f, 2.0f, 0.3f, 0.0f};
            rule.durationMs = sizes.durationMs;
            break;
        case Look::Tether:
            rule.timing = TriggerTiming::Tether;
            rule.anchor = TriggerAnchor::SourceToTarget;
            rule.shape = AnnotationShape::Line;
            rule.dimensions = {30.0f, 2.0f, 0.3f, 0.0f};
            break;
        case Look::Count:
            break;
    }
    rule.look = lookId(look);
}

// The look a rule's settings match, if any: the shape, where it is drawn
// and what kind of event draws it. Sizes and colours don't change the look.
inline std::optional<Look> lookOf(const AutoAnnotationTrigger& rule) {
    if (rule.category != TriggerCategory::Spell) return std::nullopt;
    const TriggerTiming t = rule.timing;
    const bool onCast = t == TriggerTiming::OnCastSuccess || t == TriggerTiming::OnCastStart ||
                        t == TriggerTiming::OnDamage;
    switch (rule.shape) {
        case AnnotationShape::Circle:
            if (t == TriggerTiming::DuringDebuff && rule.anchor == TriggerAnchor::Target) return Look::Spread;
            if (t == TriggerTiming::OnDamageTaken) return Look::Pool;
            if (onCast && rule.anchor == TriggerAnchor::Target && rule.durationType == AnnotationDuration::Timed) {
                return Look::Soak;
            }
            return std::nullopt;
        case AnnotationShape::Cone:
            if ((onCast || t == TriggerTiming::DuringCast) && rule.anchor == TriggerAnchor::CasterFacing) {
                return Look::Frontal;
            }
            return std::nullopt;
        case AnnotationShape::Line:
            if (t == TriggerTiming::Tether || t == TriggerTiming::Fixate) return Look::Tether;
            if (onCast && rule.anchor == TriggerAnchor::SourceToTarget) return Look::Beam;
            return std::nullopt;
        default:
            return std::nullopt;
    }
}

// --- Edits the rule editor makes ---------------------------------------------------

// Rotation is kept in radians and shown in degrees
inline float rotationDegrees(const AutoAnnotationTrigger& rule) {
    return rule.dimensions[3] * kAnnotationRadToDeg;
}
inline void setRotationDegrees(AutoAnnotationTrigger& rule, float degrees) {
    rule.dimensions[3] = degrees * kAnnotationDegToRad;
}

// Puts stack colours in the order getColorForStacks reads them (most stacks
// first), keeping at most the four there is room for
inline void setStackColours(AutoAnnotationTrigger& rule, const AutoAnnotationTrigger::StackColorThreshold* colours,
                            int count) {
    const int kept = std::clamp(count, 0, static_cast<int>(rule.stackColors.size()));
    rule.stackColorCount = static_cast<uint8_t>(kept);
    for (int i = 0; i < kept; ++i) rule.stackColors[static_cast<size_t>(i)] = colours[i];
    std::sort(rule.stackColors.begin(), rule.stackColors.begin() + kept,
              [](const auto& a, const auto& b) { return a.stackCount > b.stackCount; });
}

// A new shape keeps the rule's main size where it means the same thing
inline void changeShape(AutoAnnotationTrigger& rule, AnnotationShape shape) {
    if (rule.shape == shape) return;
    const float main = rule.dimensions[0];
    rule.shape = shape;
    rule.dimensions = defaultDimensions(shape);
    if (shape == AnnotationShape::Circle || shape == AnnotationShape::Donut || shape == AnnotationShape::Star) {
        rule.dimensions[0] = main;
        if (shape == AnnotationShape::Donut) rule.dimensions[1] = std::min(rule.dimensions[1], main * 0.6f);
    }
}

}  // namespace map_notes
