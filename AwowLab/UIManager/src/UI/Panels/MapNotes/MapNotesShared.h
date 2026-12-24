#pragma once

// Pieces the Map notes files share: the looks' names, glyphs and colours,
// and how a suggestion's evidence and sizes read.

#include "AnnotationLooks.h"
#include "AnnotationTypes.h"
#include "AwlUI/Icons.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Widgets.h"
#include "Core/LocalizationManager.h"
#include "Encounter/BossAbilityRoles.h"
#include "TriggerSentence.h"

#include <imgui.h>

#include <string>

namespace map_notes_ui {

inline int lookShapeKind(map_notes::Look look) {
    switch (look) {
        case map_notes::Look::Frontal: return static_cast<int>(awlui::icons::ShapeKind::Cone);
        case map_notes::Look::Beam:
        case map_notes::Look::Tether: return static_cast<int>(awlui::icons::ShapeKind::Line);
        default: return static_cast<int>(awlui::icons::ShapeKind::Circle);
    }
}

inline ImU32 lookColour(map_notes::Look look) {
    const map_notes::LookColour c = map_notes::kLookColours[static_cast<int>(look)];
    return IM_COL32(c.r, c.g, c.b, 255);
}

inline std::string lookNameKey(map_notes::Look look) {
    return std::string("mapnotes.look.") + map_notes::lookId(look);
}

inline std::string lookDetailKey(map_notes::Look look) {
    return lookNameKey(look) + "_detail";
}

// The look a role is drawn as
inline map_notes::Look lookForRole(boss_roles::BossRole role) {
    switch (role) {
        case boss_roles::BossRole::Spread: return map_notes::Look::Spread;
        case boss_roles::BossRole::Frontal: return map_notes::Look::Frontal;
        case boss_roles::BossRole::Pool: return map_notes::Look::Pool;
        default: return map_notes::Look::Soak;
    }
}

// The sizes a suggestion measured, for its look
inline map_notes::LookSizes sizesOf(const boss_roles::BossAbility& ability) {
    map_notes::LookSizes sizes;
    sizes.radius = ability.radius;
    sizes.length = ability.length;
    sizes.angle = ability.angle;
    sizes.durationMs = ability.durationMs;
    return sizes;
}

// "circle 8 yd · 6 s": what a look would draw, as its menu row's figure
inline std::string lookFigure(map_notes::Look look, const map_notes::LookSizes& in) {
    map_notes::LookSizes sizes = map_notes::defaultSizes(look);
    if (in.radius > 0.0f) sizes.radius = in.radius;
    if (in.length > 0.0f) sizes.length = in.length;
    if (in.angle > 0.0f) sizes.angle = in.angle;
    if (in.durationMs > 0) sizes.durationMs = in.durationMs;
    const char* dot = " \xC2\xB7 ";
    std::string text;
    switch (look) {
        case map_notes::Look::Soak:
        case map_notes::Look::Spread:
        case map_notes::Look::Pool:
            text = std::string(L("mapnotes.figure.circle")) + " " + map_notes::yardsText(sizes.radius);
            break;
        case map_notes::Look::Frontal:
            text = std::string(L("mapnotes.figure.cone")) + " " + map_notes::yardsText(sizes.length);
            break;
        case map_notes::Look::Beam:
        case map_notes::Look::Tether:
            text = L("mapnotes.figure.line");
            break;
        case map_notes::Look::Count:
            break;
    }
    if (look != map_notes::Look::Spread && look != map_notes::Look::Tether && sizes.durationMs > 0) {
        text += dot + map_notes::secondsText(sizes.durationMs);
    }
    return text;
}

// "Hit 5 players standing together, 13 times"
inline std::string evidenceText(const boss_roles::BossAbility& ability) {
    // "From the Adventure Guide: 25 yd, 60 degrees"
    if (ability.fromJournal) {
        if (ability.role == boss_roles::BossRole::Frontal) {
            return LF("mapnotes.evidence.journal_cone_fmt", static_cast<int>(ability.length),
                      static_cast<int>(ability.angle));
        }
        return LF("mapnotes.evidence.journal_fmt", static_cast<int>(ability.radius));
    }
    switch (ability.role) {
        case boss_roles::BossRole::Soak:
            return LF("mapnotes.evidence.soak_fmt", ability.players, ability.matched);
        case boss_roles::BossRole::Spread:
            return LF("mapnotes.evidence.spread_fmt", ability.players, ability.matched);
        case boss_roles::BossRole::Frontal: {
            const std::string caster = ability.casterName.empty() ? std::string(L("mapnotes.who.its_caster"))
                                                                  : ability.casterName;
            return LF("mapnotes.evidence.frontal_fmt", ability.players, caster.c_str(), ability.matched);
        }
        case boss_roles::BossRole::Pool:
            return LF("mapnotes.evidence.pool_fmt", ability.matched);
        default:
            return {};
    }
}

inline const char* shapeNameKey(AnnotationShape shape) {
    switch (shape) {
        case AnnotationShape::Rectangle: return "common.rectangle";
        case AnnotationShape::Cone: return "common.cone";
        case AnnotationShape::Line: return "mapnotes.name.line";
        case AnnotationShape::Star: return "common.star";
        case AnnotationShape::Donut: return "mapnotes.name.ring";
        case AnnotationShape::Circle:
        default: return "common.circle";
    }
}

inline const char* markerNameKey(WorldMarkerType type) {
    switch (type) {
        case WorldMarkerType::Star: return "ctx.marker.star";
        case WorldMarkerType::Circle: return "ctx.marker.circle";
        case WorldMarkerType::Diamond: return "ctx.marker.diamond";
        case WorldMarkerType::Triangle: return "ctx.marker.triangle";
        case WorldMarkerType::Moon: return "ctx.marker.moon";
        case WorldMarkerType::Square: return "ctx.marker.square";
        case WorldMarkerType::Cross: return "ctx.marker.cross";
        case WorldMarkerType::Skull: return "ctx.marker.skull";
        default: return "ctx.marker.star";
    }
}

// The seven colours offered for a note, then the looks' own
inline constexpr ImVec4 kNoteColours[] = {
    ImVec4(0.90f, 0.25f, 0.22f, 0.5f),  // red
    ImVec4(0.92f, 0.51f, 0.20f, 0.5f),  // orange
    ImVec4(1.00f, 0.80f, 0.31f, 0.5f),  // yellow
    ImVec4(0.35f, 0.80f, 0.40f, 0.5f),  // green
    ImVec4(0.27f, 0.59f, 1.00f, 0.5f),  // blue
    ImVec4(0.71f, 0.43f, 1.00f, 0.5f),  // purple
    ImVec4(0.95f, 0.95f, 0.95f, 0.5f),  // white
};
inline constexpr const char* kNoteColourKeys[] = {"mapnotes.colour.red",    "mapnotes.colour.orange",
                                                  "mapnotes.colour.yellow", "mapnotes.colour.green",
                                                  "mapnotes.colour.blue",   "mapnotes.colour.purple",
                                                  "mapnotes.colour.white"};
inline constexpr int kNoteColourCount = 7;

inline ImVec4 toColour(const std::array<float, 4>& c) {
    return ImVec4(c[0], c[1], c[2], c[3]);
}
inline std::array<float, 4> fromColour(ImVec4 c) {
    return {c.x, c.y, c.z, c.w};
}

}  // namespace map_notes_ui
