#pragma once

// Where a unit's nameplate goes: the name right above its marker, the health
// bar above the name, auras above the bar. Stacked from the marker up, so
// neither large text nor a close camera puts the name over the icon.
struct NameplateLayout {
    static constexpr float kBarHeight = 6.0f;

    float nameTop = 0.0f;
    float barTop = 0.0f;
    float aurasBottom = 0.0f;

    // `centreY` is the marker's middle and `markerRadius` how far it reaches
    // up from there, both in pixels, as is the name's height
    static constexpr NameplateLayout above(float centreY, float markerRadius, float nameHeight) {
        constexpr float kGap = 2.0f;
        constexpr float kAuraGap = 8.0f;   // room for the icons' borders
        NameplateLayout layout;
        layout.nameTop = centreY - markerRadius - kGap - nameHeight;
        layout.barTop = layout.nameTop - kGap - kBarHeight;
        layout.aurasBottom = layout.barTop - kAuraGap;
        return layout;
    }
};
