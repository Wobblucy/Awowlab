#pragma once

#include <imgui.h>

// AwlUI - AwowLab's thin custom widget layer over Dear ImGui.
//
// Design tokens (spacing, radii, colours, font handles) used by the awlui
// widgets. Change a value here and every custom widget picks it up.
//
// The amber accent is reserved for states that signal a primary action or
// focus:
//
//   - awlui::Button(Primary)          fills with Accent
//   - keyboard focus outline          NavHighlight (== Accent)
//   - the row the keys act on         2px Accent edge
//   - text selection highlight        TextSelectedBg (Accent, low alpha)
//   - plot data series                Accent gradient
//
// Form controls that are on draw in ControlOn, not the accent: a Settings
// page or a trigger form has dozens of them, and every one in amber would
// leave nothing for the one action that matters.
//
//   - Checkbox / Toggle "on" state    fill ControlOn
//   - Slider fill up to grab          ControlOn
//   - the open tab's underline        2px ControlOn
//
// Everything else (hover, secondary buttons, idle combos and tabs, section
// dividers) uses the neutral Surface* palette: Surface2 for hover, Surface3
// for pressed.
//
// The base ImGui theme in ImGuiManager.cpp uses the same tokens for the
// built-in widgets, so they match the custom ones.
namespace awlui { namespace theme {

inline constexpr float SpaceXS = 4.0f;
inline constexpr float SpaceS  = 8.0f;
inline constexpr float SpaceM  = 12.0f;
inline constexpr float SpaceL  = 16.0f;
inline constexpr float SpaceXL = 24.0f;

inline constexpr float RadiusCard    = 8.0f;
inline constexpr float RadiusControl = 6.0f;
inline constexpr float RadiusPill    = 999.0f;   // sentinel; widgets use height/2

inline constexpr float ControlHeight       = 28.0f;
inline constexpr float ButtonPadX          = 14.0f;
inline constexpr float SectionHeaderHeight = 32.0f;
inline constexpr float TabHeight           = 32.0f;
inline constexpr float CheckboxBox         = 16.0f;

inline constexpr float BorderThin = 1.0f;

// Large buttons, for the one or two actions a whole screen is about
inline constexpr float ControlHeightLg = 48.0f;
inline constexpr float ButtonPadXLg    = 20.0f;
inline constexpr float RadiusLarge     = 8.0f;

// Home page rows and the tools rail beside them
inline constexpr float RowHeight         = 64.0f;
inline constexpr float RowHeightCompact  = 56.0f;
inline constexpr float RailWidth         = 360.0f;
inline constexpr float RailWidthCompact  = 320.0f;

// Surface palette. Layered from page (0) to strongly-lifted (3).
inline constexpr ImVec4 Surface0 = ImVec4(0.055f, 0.058f, 0.065f, 1.00f);
inline constexpr ImVec4 Surface1 = ImVec4(0.085f, 0.090f, 0.100f, 1.00f);
inline constexpr ImVec4 Surface2 = ImVec4(0.115f, 0.122f, 0.135f, 1.00f);
inline constexpr ImVec4 Surface3 = ImVec4(0.155f, 0.163f, 0.180f, 1.00f);
// A block set into a tool window's body (Surface1), such as a list row
// opened into an editor: between Surface1 and Surface2
inline constexpr ImVec4 InsetFill = ImVec4(0.094f, 0.098f, 0.110f, 1.00f);

inline constexpr ImVec4 BorderSubtle = ImVec4(1.00f, 1.00f, 1.00f, 0.06f);
inline constexpr ImVec4 BorderStrong = ImVec4(1.00f, 1.00f, 1.00f, 0.10f);

// Lines between sections of one card
inline constexpr ImVec4 Divider = ImVec4(1.00f, 1.00f, 1.00f, 0.05f);

// Fill of a disabled Secondary button
inline constexpr ImVec4 DisabledFill = ImVec4(0.102f, 0.106f, 0.118f, 1.00f);

// The page colour at some opacity, for fading art into the page
inline constexpr ImVec4 scrim(float alpha) {
    return ImVec4(Surface0.x, Surface0.y, Surface0.z, alpha);
}

inline constexpr ImVec4 TextPrimary   = ImVec4(0.94f, 0.95f, 0.97f, 1.00f);
inline constexpr ImVec4 TextSecondary = ImVec4(0.65f, 0.68f, 0.73f, 1.00f);
inline constexpr ImVec4 TextMuted     = ImVec4(0.45f, 0.48f, 0.52f, 1.00f);
inline constexpr ImVec4 TextDisabled  = ImVec4(0.33f, 0.35f, 0.39f, 1.00f);

// A form control that is on: a ticked box, a switch, a slider's fill, the
// open tab. Neutral, so a page of settings stays calm (see the top of file).
inline constexpr ImVec4 ControlOn     = TextSecondary;

// Accent - reserved (see top-of-file rules).
inline constexpr ImVec4 Accent        = ImVec4(0.98f, 0.68f, 0.20f, 1.00f);
inline constexpr ImVec4 AccentHover   = ImVec4(1.00f, 0.75f, 0.28f, 1.00f);
inline constexpr ImVec4 AccentActive  = ImVec4(1.00f, 0.82f, 0.35f, 1.00f);
inline constexpr ImVec4 AccentSubtle  = ImVec4(0.98f, 0.68f, 0.20f, 0.14f);
// Labels and icons drawn on an Accent fill
inline constexpr ImVec4 OnAccent      = ImVec4(0.078f, 0.059f, 0.031f, 1.00f);

// Semantic - use for status / danger, not accent.
inline constexpr ImVec4 Success = ImVec4(0.35f, 0.80f, 0.55f, 1.00f);
// A comparison's two sides and which way a difference goes. A difference is a
// fact, not an error, so "worse" is its own warm colour rather than Danger,
// and the reference is a neutral slate beside the user's class colour.
inline constexpr ImVec4 DeltaBetter = Success;
inline constexpr ImVec4 DeltaWorse = ImVec4(0.93f, 0.47f, 0.42f, 1.00f);
inline constexpr ImVec4 RefSeries = ImVec4(0.55f, 0.58f, 0.65f, 1.00f);
// On a time track: every second phase's fill (opaque, a step above the
// page: blending happens in linear light, where a faint white reads far
// brighter than its alpha), the line at each phase boundary, and the line
// under the mouse
inline constexpr ImVec4 PhaseBand = ImVec4(0.066f, 0.069f, 0.077f, 1.00f);
inline constexpr ImVec4 PhaseLine = ImVec4(0.65f, 0.68f, 0.73f, 0.55f);
inline constexpr ImVec4 CursorLine = ImVec4(0.94f, 0.95f, 0.97f, 0.55f);
inline constexpr ImVec4 Warn    = ImVec4(0.95f, 0.75f, 0.30f, 1.00f);
inline constexpr ImVec4 Danger  = ImVec4(0.90f, 0.35f, 0.35f, 1.00f);
inline constexpr ImVec4 Info    = ImVec4(0.45f, 0.70f, 0.95f, 1.00f);

// A pull that killed the boss and one that didn't, wherever pulls are drawn
inline constexpr ImVec4 PullKill = Success;
inline constexpr ImVec4 PullWipe = TextDisabled;

// The game's eight raid markers, in their order on the marker bar
enum class MarkerKind : unsigned char { Star, Circle, Diamond, Triangle, Moon, Square, Cross, Skull, Count };

// Each marker's colour as the game draws it; the scene's markers and the
// menus' glyphs both read this one table
inline constexpr ImVec4 MarkerColour(MarkerKind kind) {
    switch (kind) {
        case MarkerKind::Star:     return ImVec4(1.00f, 0.82f, 0.00f, 1.00f);
        case MarkerKind::Circle:   return ImVec4(1.00f, 0.50f, 0.00f, 1.00f);
        case MarkerKind::Diamond:  return ImVec4(0.63f, 0.13f, 0.94f, 1.00f);
        case MarkerKind::Triangle: return ImVec4(0.00f, 1.00f, 0.00f, 1.00f);
        case MarkerKind::Moon:     return ImVec4(0.75f, 0.75f, 1.00f, 1.00f);
        case MarkerKind::Square:   return ImVec4(0.00f, 0.63f, 1.00f, 1.00f);
        case MarkerKind::Cross:    return ImVec4(1.00f, 0.25f, 0.25f, 1.00f);
        case MarkerKind::Skull:
        default:                   return ImVec4(1.00f, 1.00f, 1.00f, 1.00f);
    }
}

// The dark edge round a marker glyph, so yellow and white still read on a
// light menu
inline constexpr ImVec4 GlyphOutline = ImVec4(0.00f, 0.00f, 0.00f, 0.55f);

// A class colour made light enough to read as text on Surface2: lifted
// towards white until its luminance reaches 0.42 (Death Knight red and
// Warlock purple fall short otherwise). Colours already light enough come
// back as they are.
inline ImVec4 ClassTextColour(ImVec4 colour) {
    const auto luminance = [](const ImVec4& c) { return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z; };
    if (luminance(colour) >= 0.42f) return colour;
    ImVec4 lifted = colour;
    for (int step = 1; step <= 20 && luminance(lifted) < 0.42f; ++step) {
        const float t = static_cast<float>(step) * 0.05f;
        lifted = ImVec4(colour.x + (1.0f - colour.x) * t, colour.y + (1.0f - colour.y) * t,
                        colour.z + (1.0f - colour.z) * t, colour.w);
    }
    return lifted;
}

// Context menus: how narrow and how wide they get, and the cells of a glyph row
inline constexpr float MenuMinWidth = 220.0f;
inline constexpr float MenuMaxWidth = 360.0f;
inline constexpr float GlyphCell = 28.0f;

// Forms: the label column, a row's height (the larger for windows 1300 wide
// and up), a colour swatch, and the list side of a split pane
inline constexpr float FormLabelWidth  = 168.0f;
inline constexpr float FormRowHeight   = 36.0f;
inline constexpr float FormRowHeightLg = 40.0f;
inline constexpr float SwatchSize      = 20.0f;
inline constexpr float PaneListWidth   = 200.0f;

// Categorical series colours, for charts where each slice is a different
// category rather than a different amount. The reserved accent is left out so
// no slice looks highlighted. Hues vary, not just lightness, so adjacent
// slices stay distinguishable on a dark surface.
inline constexpr ImVec4 Series[] = {
    ImVec4(0.40f, 0.65f, 0.95f, 1.00f),   // blue
    ImVec4(0.45f, 0.80f, 0.60f, 1.00f),   // green
    ImVec4(0.85f, 0.50f, 0.75f, 1.00f),   // magenta
    ImVec4(0.55f, 0.75f, 0.35f, 1.00f),   // olive
    ImVec4(0.90f, 0.55f, 0.40f, 1.00f),   // coral
    ImVec4(0.60f, 0.55f, 0.90f, 1.00f),   // violet
    ImVec4(0.40f, 0.78f, 0.82f, 1.00f),   // teal
    ImVec4(0.55f, 0.58f, 0.65f, 1.00f),   // slate, for the folded remainder
};

inline constexpr int SeriesCount =
    static_cast<int>(sizeof(Series) / sizeof(Series[0]));

// The colour for slice n, wrapping if a chart somehow has more.
inline ImVec4 seriesColour(size_t index) {
    return Series[index % static_cast<size_t>(SeriesCount)];
}

// Content difficulty, easiest to hardest: LFR, Normal, Heroic, Mythic. Only
// ever data text, never a fill or a control, so it can't be mistaken for
// the accent.
inline constexpr ImVec4 Difficulty[] = {
    ImVec4(0.36f, 0.82f, 0.45f, 1.00f),   // green
    ImVec4(0.33f, 0.62f, 1.00f, 1.00f),   // blue
    ImVec4(1.00f, 0.56f, 0.20f, 1.00f),   // orange
    ImVec4(0.98f, 0.45f, 0.75f, 1.00f),   // pink
};

// A raid tier's colour: 0 LFR to 3 Mythic; anything else is plain text
inline ImVec4 difficultyColour(int tier) {
    return tier >= 0 && tier < 4 ? Difficulty[tier] : TextPrimary;
}

// Keystone levels run along the same four colours, +2 at the green end and
// +25 and up at the pink
inline constexpr int KeystoneTop = 25;
inline ImVec4 keystoneColour(int level) {
    const float t = level <= 2 ? 0.0f : level >= KeystoneTop ? 1.0f
                  : static_cast<float>(level - 2) / static_cast<float>(KeystoneTop - 2);
    const float at = t * 3.0f;
    const int i = at >= 3.0f ? 2 : static_cast<int>(at);
    const float f = at - static_cast<float>(i);
    // Blended by hue the short way round, so the colours between two stops
    // stay as bright as the stops instead of going grey
    float h0, s0, v0, h1, s1, v1;
    ImGui::ColorConvertRGBtoHSV(Difficulty[i].x, Difficulty[i].y, Difficulty[i].z, h0, s0, v0);
    ImGui::ColorConvertRGBtoHSV(Difficulty[i + 1].x, Difficulty[i + 1].y, Difficulty[i + 1].z, h1, s1, v1);
    float dh = h1 - h0;
    if (dh > 0.5f) dh -= 1.0f;
    if (dh < -0.5f) dh += 1.0f;
    float h = h0 + dh * f;
    if (h < 0.0f) h += 1.0f;
    if (h >= 1.0f) h -= 1.0f;
    ImVec4 out(0, 0, 0, 1.0f);
    ImGui::ColorConvertHSVtoRGB(h, s0 + (s1 - s0) * f, v0 + (v1 - v0) * f, out.x, out.y, out.z);
    return out;
}

// Type scale, in pixels before UI scaling
inline constexpr float FontSizeBody    = 16.0f;
inline constexpr float FontSizeHeading = 20.0f;
inline constexpr float FontSizeDisplay = 36.0f;
inline constexpr float FontSizeMono    = 15.0f;
inline constexpr float FontSizeCaption = 13.0f;   // column, day and section labels

// The fonts the text roles draw with. Any of them may be null when its file
// is missing; text then uses the current font.
struct FontSet {
    ImFont* body = nullptr;
    ImFont* medium = nullptr;    // labels and subheadings
    ImFont* heading = nullptr;   // medium weight at the heading size
    ImFont* display = nullptr;   // screen titles
    ImFont* mono = nullptr;      // numbers that line up in columns
    ImFont* caption = nullptr;   // medium weight at the caption size
    ImFont* monoSmall = nullptr; // mono at the caption size
};

const FontSet& fonts();
void setFonts(const FontSet& set);

// Lets every other font of a built atlas draw the Chinese, Japanese and
// Korean glyphs of its first one, scaled to its own size. They stay in the
// texture once; without this a name in a label or heading reads "???".
void ShareCjkGlyphs(ImFontAtlas& atlas);

// Older handles, kept in step with fonts(). Null when a font failed to
// load; PushFont(nullptr) keeps the default font.
inline ImFont* gFontMedium = nullptr;   // semibold body / section headers
inline ImFont* gFontMono   = nullptr;   // monospace for numeric spans

// Called at the end of ImGuiManager::initialize(), after the fonts are
// loaded, to store the Medium and Mono fonts.
void CaptureFonts(ImFont* medium, ImFont* mono);

}}  // namespace awlui::theme
