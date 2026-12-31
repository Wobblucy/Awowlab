#include "AwlUI/Widgets.h"
#include "AwlUI/Icons.h"
#include "AwlUI/Components.h"
#include "AwlUI/Layout.h"
#include <imgui_internal.h>
#if AWOWLAB_UI_CAPTURE
#include "Core/ImGuiItemLog.h"
#endif

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace awlui {

namespace T = theme;

namespace {

// Pressed when the mouse goes down on it, as the IsItemClicked checks these
// widgets used before were, or from the keyboard with Enter or Space
constexpr ImGuiButtonFlags kPressOnClickOrKey =
    static_cast<ImGuiButtonFlags>(ImGuiButtonFlags_PressedOnClick) | static_cast<ImGuiButtonFlags>(ImGuiButtonFlags_EnableNav);

// Through the style alpha, so ImGui::BeginDisabled dims awlui widgets too
ImU32 U32(ImVec4 c) { return ImGui::GetColorU32(c); }

// Without the style alpha, for widgets that have their own disabled look
ImU32 Exact(ImVec4 c) { return ImGui::ColorConvertFloat4ToU32(c); }

// Inside BeginDisabled, for the item about to be submitted
bool itemDisabled() {
    return (ImGui::GetCurrentContext()->CurrentItemFlags & ImGuiItemFlags_Disabled) != 0;
}

// Button measures grow with the text size, as the pages placing them expect
float textScale() {
    return ImGui::GetIO().FontGlobalScale;
}

// Height for a size preset. An explicit size passed to Button overrides it.
float sizePresetHeight(ButtonSize sz) {
    switch (sz) {
        case ButtonSize::Sm: return 22.0f * textScale();
        case ButtonSize::Lg: return T::ControlHeightLg * textScale();   // 48
        case ButtonSize::Md:
        default:             return T::ControlHeight * textScale();   // 28
    }
}

float sizePresetPadX(ButtonSize sz) {
    switch (sz) {
        case ButtonSize::Sm: return (T::SpaceS + 2.0f) * textScale();   // 10
        case ButtonSize::Lg: return T::ButtonPadXLg * textScale();     // 20
        case ButtonSize::Md:
        default:             return T::ButtonPadX * textScale();       // 14
    }
}

struct ButtonPalette {
    ImVec4 fill;
    ImVec4 text;
    ImVec4 border;   // alpha 0 = no border
};

// ImGui::BeginDisabled at the call site blocks clicks, and every variant
// then takes its disabled palette (see disabledPalette).
ButtonPalette buttonPalette(ButtonVariant v, bool hovered, bool active) {
    ButtonPalette p{};
    switch (v) {
        case ButtonVariant::Primary:
            p.fill   = active ? T::AccentActive : (hovered ? T::AccentHover : T::Accent);
            p.text   = T::OnAccent;
            p.border = ImVec4(0, 0, 0, 0);
            break;
        case ButtonVariant::Link:
            p.fill   = ImVec4(0, 0, 0, 0);
            p.text   = (hovered || active) ? T::TextPrimary : T::TextSecondary;
            p.border = ImVec4(0, 0, 0, 0);
            break;
        case ButtonVariant::Secondary:
            p.fill   = active ? T::Surface3 : (hovered ? T::Surface3 : T::Surface2);
            p.text   = T::TextPrimary;
            p.border = T::BorderSubtle;
            break;
        case ButtonVariant::Ghost:
            // No fill when idle; a translucent Surface2 on hover.
            if (active)       p.fill = T::Surface3;
            else if (hovered) p.fill = ImVec4(T::Surface2.x, T::Surface2.y, T::Surface2.z, 0.60f);
            else              p.fill = ImVec4(0, 0, 0, 0);
            p.text   = hovered ? T::TextPrimary : T::TextSecondary;
            p.border = ImVec4(0, 0, 0, 0);
            break;
        case ButtonVariant::Danger:
            p.fill   = active
                ? ImVec4(T::Danger.x * 1.10f, T::Danger.y * 1.10f, T::Danger.z * 1.10f, 1.00f)
                : (hovered
                    ? ImVec4(T::Danger.x * 1.05f, T::Danger.y * 1.05f, T::Danger.z * 1.05f, 1.00f)
                    : T::Danger);
            p.text   = T::TextPrimary;
            p.border = ImVec4(0, 0, 0, 0);
            break;
    }
    return p;
}

// A disabled button says it is unavailable with colour rather than by
// fading, so it still reads as a button. Primary and Danger go grey like
// Secondary: amber marks only an action that can be taken now.
ButtonPalette disabledPalette(ButtonVariant v) {
    ButtonPalette p{};
    p.text = T::TextDisabled;
    if (v == ButtonVariant::Secondary || v == ButtonVariant::Primary || v == ButtonVariant::Danger) {
        p.fill = T::DisabledFill;
        p.border = T::BorderSubtle;
    }
    return p;
}

// Keyboard focus outline matching the theme's NavHighlight, so custom
// widgets show the same focus signal as built-in ones.
void drawFocusOutline(ImDrawList* draw, ImVec2 min, ImVec2 max, float radius) {
    draw->AddRect(min, max, U32(T::Accent), radius, 0, 2.0f);
}

// Fill and border shared by Button and IconButton.
void drawButtonFrame(ImDrawList* draw, ImVec2 min, ImVec2 max, const ButtonPalette& pal,
                     float radius = T::RadiusControl, bool exact = false) {
    auto colour = [exact](ImVec4 c) { return exact ? Exact(c) : U32(c); };
    if (pal.fill.w > 0.0f) {
        draw->AddRectFilled(min, max, colour(pal.fill), radius);
    }
    if (pal.border.w > 0.0f) {
        draw->AddRect(min, max, colour(pal.border), radius, 0, T::BorderThin);
    }
}

ImFont* sizePresetFont(ButtonSize sz) {
    return sz == ButtonSize::Lg ? T::fonts().heading : nullptr;
}

// Icon square and the gap after it, per size
float iconSize(ButtonSize sz) {
    return (sz == ButtonSize::Lg ? 20.0f : 16.0f) * textScale();
}

float iconGap(ButtonSize sz) {
    return (sz == ButtonSize::Lg ? 10.0f : 8.0f) * textScale();
}

constexpr float kChevronSize = 14.0f;
constexpr float kChevronGap = 6.0f;

// Small filled triangle pointing down (open, or a dropdown) or right (closed).
void drawChevron(ImDrawList* draw, ImVec2 centre, float size, bool pointsDown, ImU32 colour) {
    if (pointsDown) {
        draw->AddTriangleFilled(
            ImVec2(centre.x - size, centre.y - size * 0.5f),
            ImVec2(centre.x + size, centre.y - size * 0.5f),
            ImVec2(centre.x,        centre.y + size * 0.75f),
            colour);
    } else {
        draw->AddTriangleFilled(
            ImVec2(centre.x - size * 0.5f,  centre.y - size),
            ImVec2(centre.x - size * 0.5f,  centre.y + size),
            ImVec2(centre.x + size * 0.75f, centre.y),
            colour);
    }
}

// The visible part of a label, following ImGui's convention that everything
// from "##" onwards is the id, not text. "Icon Size##strip" draws "Icon Size";
// "##raid_icon_size" draws nothing. The slice is not null-terminated at the
// split, so callers pass `end` to AddText and CalcTextSize.
struct LabelText {
    const char* begin;
    const char* end;      // nullptr means "to the null terminator"
    bool visible;
};

LabelText visibleLabel(const char* label) {
    if (!label || !*label) return {"", nullptr, false};
    const char* hash = std::strstr(label, "##");
    if (!hash) return {label, nullptr, true};
    return {label, hash, hash != label};
}

}  // namespace

bool Button(const char* label, ButtonVariant variant, ButtonSize sizePreset, ImVec2 size) {
    return Button(label, variant, sizePreset, size, nullptr, false);
}

namespace {

constexpr float kShortcutGap = 8.0f;

float shortcutWidth(const char* shortcut) {
    return shortcut && shortcut[0] ? kShortcutGap * textScale() + TextWidth(TextRole::NumberSmall, shortcut) : 0.0f;
}

}  // namespace

float ButtonWidth(const char* label, ButtonSize sizePreset, bool hasIcon, bool trailingChevron,
                  ButtonVariant variant, const char* shortcut) {
    ImFont* font = sizePresetFont(sizePreset);
    if (font) ImGui::PushFont(font);
    const float labelW = ImGui::CalcTextSize(label, nullptr, true).x;
    if (font) ImGui::PopFont();
    const float padX = variant == ButtonVariant::Link ? 0.0f : sizePresetPadX(sizePreset);
    float w = labelW + padX * 2.0f;
    if (hasIcon) w += iconSize(sizePreset) + iconGap(sizePreset);
    if (trailingChevron) w += (kChevronGap + kChevronSize) * textScale();
    return w + shortcutWidth(shortcut);
}

bool Button(const char* label, ButtonVariant variant, ButtonSize sizePreset, ImVec2 size,
            IconFn leading, bool trailingChevron, const char* shortcut) {
    const bool isLink = variant == ButtonVariant::Link;
    ImFont* font = sizePresetFont(sizePreset);
    if (font) ImGui::PushFont(font);

    const LabelText lt = visibleLabel(label);
    const ImVec2 labelSize = lt.visible ? ImGui::CalcTextSize(lt.begin, lt.end) : ImVec2(0, 0);
    const float icon = leading ? iconSize(sizePreset) : 0.0f;
    const float iconPad = leading && lt.visible ? iconGap(sizePreset) : 0.0f;
    const float chevron = trailingChevron ? kChevronSize * textScale() : 0.0f;
    const float chevronPad = trailingChevron ? kChevronGap * textScale() : 0.0f;
    const float keyW = shortcutWidth(shortcut);
    const float contentW = icon + iconPad + labelSize.x + chevronPad + chevron + keyW;

    // A link is as tall as its text; the other variants have a minimum height
    const float padX = isLink ? 0.0f : sizePresetPadX(sizePreset);
    const float minH = isLink ? 0.0f : sizePresetHeight(sizePreset);
    const float w = size.x > 0 ? size.x : contentW + padX * 2.0f;
    const float h = size.y > 0 ? size.y
                               : std::max(minH, labelSize.y + (isLink ? 0.0f : 8.0f * textScale()));
    const float radius = sizePreset == ButtonSize::Lg ? T::RadiusLarge : T::RadiusControl;

    const bool disabled = itemDisabled();
    const ImVec2 rectMin = ImGui::GetCursorScreenPos();
    const ImVec2 rectMax = ImVec2(rectMin.x + w, rectMin.y + h);

    const bool clicked = ImGui::InvisibleButton(label, ImVec2(w, h), kPressOnClickOrKey);

    const bool hovered = ImGui::IsItemHovered();
    const bool held    = ImGui::IsItemActive();
    const bool focused = detail::ItemShowsFocus();

    if (hovered && isLink && !disabled) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    }

    const ButtonPalette pal = disabled ? disabledPalette(variant) : buttonPalette(variant, hovered, held);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    drawButtonFrame(draw, rectMin, rectMax, pal, radius, disabled);
    const ImU32 textColour = disabled ? Exact(pal.text) : U32(pal.text);

    // Content centred as one block: icon, label, chevron
    float x = rectMin.x + (w - contentW) * 0.5f;
    const float midY = rectMin.y + h * 0.5f;
    if (leading) {
        leading(draw, ImVec2(x, midY - icon * 0.5f), icon, textColour);
        x += icon + iconPad;
    }
    if (lt.visible) {
        const ImVec2 textPos(x, midY - labelSize.y * 0.5f);
        draw->AddText(textPos, textColour, lt.begin, lt.end);
        if (isLink && (hovered || held) && !disabled) {
            // 2px under the baseline
            const ImFont* f = ImGui::GetFont();
            const float baseline = textPos.y + f->Ascent * (ImGui::GetFontSize() / f->FontSize);
            draw->AddLine(ImVec2(x, baseline + 2.0f), ImVec2(x + labelSize.x, baseline + 2.0f),
                          textColour, 1.0f);
        }
        x += labelSize.x + chevronPad;
    }
    if (trailingChevron) {
        icons::ChevronDown(draw, ImVec2(x, midY - chevron * 0.5f), chevron, textColour);
        x += chevron;
    }
    if (font) ImGui::PopFont();
    if (keyW > 0.0f) {
        // The key in the label's colour, faded
        ImVec4 keyColour = ImGui::ColorConvertU32ToFloat4(textColour);
        keyColour.w *= 0.65f;
        TextAt(ImVec2(x + kShortcutGap * textScale(), midY - LineHeight(TextRole::NumberSmall) * 0.5f), TextRole::NumberSmall,
               shortcut, 0.0f, keyColour);
    }

    if (focused) {
        if (isLink) {
            detail::FocusRing(ImVec2(rectMin.x - 2.0f, rectMin.y - 2.0f),
                              ImVec2(rectMax.x + 2.0f, rectMax.y + 2.0f), 4.0f);
        } else {
            detail::FocusRing(rectMin, rectMax, radius);
        }
    }

    return clicked;
}

int ButtonPair(const char* labelA, bool enabledA, const char* labelB, bool enabledB, float width) {
    const float gap = T::SpaceS;
    const float half = (width - gap) * 0.5f;
    const float limit = half - 24.0f;
    const bool stacked = ImGui::CalcTextSize(labelA, nullptr, true).x > limit ||
                         ImGui::CalcTextSize(labelB, nullptr, true).x > limit;
    const ImVec2 dims(stacked ? width : half, 0.0f);

    int clicked = -1;
    ImGui::BeginDisabled(!enabledA);
    if (Button(labelA, ButtonVariant::Secondary, ButtonSize::Md, dims)) clicked = 0;
    ImGui::EndDisabled();
    if (!stacked) {
        ImGui::SameLine(0.0f, gap);
    } else {
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() - ImGui::GetStyle().ItemSpacing.y + gap);
    }
    ImGui::BeginDisabled(!enabledB);
    if (Button(labelB, ButtonVariant::Secondary, ButtonSize::Md, dims)) clicked = 1;
    ImGui::EndDisabled();
    return clicked;
}

float StatusItemWidth(const char* label, const char* state, const char* figure) {
    const float s = ImGui::GetIO().FontGlobalScale;
    float w = TextWidth(TextRole::Caption, label) + 6.0f * s + TextWidth(TextRole::Caption, state);
    if (figure && figure[0]) w += 10.0f * s + TextWidth(TextRole::NumberSmall, figure);
    return w + 12.0f * s;   // 6 either side for the hover fill
}

bool StatusItem(const char* id, const char* label, const char* state, ImVec4 stateColour, const char* figure,
                ImVec2 pos) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const float w = StatusItemWidth(label, state, figure);
    const float h = 22.0f * s;
    const ImVec2 min(pos.x, pos.y - h * 0.5f);
    ImGui::SetCursorScreenPos(min);
    const bool clicked = ImGui::InvisibleButton(id, ImVec2(w, h), ImGuiButtonFlags_EnableNav);
#if AWOWLAB_UI_CAPTURE
    imgui_item_log::labelLastItem(label);
#endif
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (hovered) {
        draw->AddRectFilled(min, ImVec2(min.x + w, min.y + h), U32(T::Surface2), T::RadiusControl * s);
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    }
    if (detail::ItemShowsFocus()) detail::FocusRing(min, ImVec2(min.x + w, min.y + h), T::RadiusControl * s);
    float x = min.x + 6.0f * s;
    const float y = pos.y - LineHeight(TextRole::Caption) * 0.5f;
    TextAt(ImVec2(x, y), TextRole::Caption, label, 0.0f, T::TextMuted);
    x += TextWidth(TextRole::Caption, label) + 6.0f * s;
    TextAt(ImVec2(x, y), TextRole::Caption, state, 0.0f, stateColour);
    x += TextWidth(TextRole::Caption, state);
    if (figure && figure[0]) {
        x += 10.0f * s;
        TextAt(ImVec2(x, pos.y - LineHeight(TextRole::NumberSmall) * 0.5f), TextRole::NumberSmall, figure, 0.0f,
               T::TextMuted);
    }
    return clicked;
}

float KeycapWidth(const char* text) {
    if (T::fonts().medium) ImGui::PushFont(T::fonts().medium);
    const float width = ImGui::CalcTextSize(text).x + 12.0f;
    if (T::fonts().medium) ImGui::PopFont();
    return width;
}

void Keycap(const char* text) {
    if (T::fonts().medium) ImGui::PushFont(T::fonts().medium);
    const ImVec2 textSize = ImGui::CalcTextSize(text);
    const ImVec2 pad(6.0f, 2.0f);
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const ImVec2 max(min.x + textSize.x + pad.x * 2.0f, min.y + textSize.y + pad.y * 2.0f);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(min, max, U32(T::Surface2), 4.0f);
    draw->AddRect(min, max, U32(T::BorderStrong), 4.0f, 0, T::BorderThin);
    draw->AddText(ImVec2(min.x + pad.x, min.y + pad.y), U32(T::TextSecondary), text);
    ImGui::Dummy(ImVec2(max.x - min.x, max.y - min.y));
    if (T::fonts().medium) ImGui::PopFont();
}

namespace {

constexpr float kExternalArrow = 10.0f;
constexpr float kExternalGap = 4.0f;

}  // namespace

float ExternalLinkWidth(const char* label) {
    return ButtonWidth(label, ButtonSize::Md, false, false, ButtonVariant::Link) + kExternalGap +
           kExternalArrow;
}

bool ExternalLink(const char* label, const char* tooltip) {
    const bool clicked = Button(label, ButtonVariant::Link);
    const bool hovered = ImGui::IsItemHovered();
    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();
    icons::External(ImGui::GetWindowDrawList(),
                    ImVec2(max.x + kExternalGap, (min.y + max.y - kExternalArrow) * 0.5f), kExternalArrow,
                    U32(hovered ? T::TextPrimary : T::TextSecondary));
    if (tooltip && *tooltip && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
        ImGui::SetTooltip("%s", tooltip);
    }
    return clicked;
}

namespace detail {

bool ItemShowsFocus() {
    return ImGui::IsItemFocused() && ImGui::GetCurrentContext()->NavCursorVisible;
}

void FocusRing(ImVec2 min, ImVec2 max, float radius) {
    constexpr float kOffset = 3.0f;
    ImGui::GetWindowDrawList()->AddRect(ImVec2(min.x - kOffset, min.y - kOffset),
                                        ImVec2(max.x + kOffset, max.y + kOffset),
                                        U32(T::Accent), radius + kOffset, 0, 2.0f);
}

void ClaimKeys(const ImGuiKey* keys, int count) {
    if (!ImGui::IsItemFocused()) return;
    const ImGuiID id = ImGui::GetItemID();
    for (int i = 0; i < count; ++i) ImGui::SetKeyOwner(keys[i], id);
}

void CheckBox(ImVec2 min, bool on, bool hovered, bool enabled, bool mixed) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const float box = T::CheckboxBox * s;
    const ImVec2 max(min.x + box, min.y + box);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float radius = 3.0f * s;
    if (on) {
        draw->AddRectFilled(min, max, U32(enabled ? (hovered ? T::TextPrimary : T::ControlOn) : T::TextDisabled), radius);
        if (mixed) {
            const ImVec2 centre((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f);
            draw->AddRectFilled(ImVec2(centre.x - 4.0f * s, centre.y - 1.0f * s),
                                ImVec2(centre.x + 4.0f * s, centre.y + 1.0f * s), U32(T::Surface0));
            return;
        }
        icons::Check(draw, ImVec2(min.x + 1.0f * s, min.y + 1.0f * s), box - 2.0f * s, U32(T::Surface0));
    } else {
        draw->AddRectFilled(min, max, U32(hovered ? T::Surface3 : T::Surface2), radius);
        draw->AddRect(min, max, U32(enabled ? T::BorderStrong : T::BorderSubtle), radius, 0, T::BorderThin);
    }
}

}  // namespace detail

bool IconButton(const char* id, const char* glyph, ButtonVariant variant) {
    const float side = T::ControlHeight * textScale();
    const ImVec2 cursorScreen = ImGui::GetCursorScreenPos();
    const ImVec2 rectMin = cursorScreen;
    const ImVec2 rectMax = ImVec2(cursorScreen.x + side, cursorScreen.y + side);

    const bool clicked = ImGui::InvisibleButton(id, ImVec2(side, side), kPressOnClickOrKey);

    const bool hovered = ImGui::IsItemHovered();
    const bool held    = ImGui::IsItemActive();
    const bool focused = detail::ItemShowsFocus();

    const ButtonPalette pal = buttonPalette(variant, hovered, held);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    drawButtonFrame(draw, rectMin, rectMax, pal);

    const ImVec2 glyphSize = ImGui::CalcTextSize(glyph);
    const ImVec2 textPos = ImVec2(
        rectMin.x + (side - glyphSize.x) * 0.5f,
        rectMin.y + (side - glyphSize.y) * 0.5f);
    draw->AddText(textPos, U32(pal.text), glyph);

    if (focused) {
        drawFocusOutline(draw, rectMin, rectMax, T::RadiusControl);
    }

    return clicked;
}

bool Checkbox(const char* label, bool* v) {
    if (!v) return false;

    const float s = Scale();
    const float box = T::CheckboxBox * s;
    const float labelPad = T::SpaceS * s;
    // An id-only label ("##enable") draws nothing, so the row is just the box
    // with no padding that would still take clicks.
    const LabelText lt = visibleLabel(label);
    const bool hasText = lt.visible;
    const ImVec2 labelSize = hasText ? ImGui::CalcTextSize(lt.begin, lt.end)
                                     : ImVec2(0, 0);
    const float rowHeight = std::max(box, labelSize.y);
    const float rowWidth = box + (hasText ? labelPad + labelSize.x : 0.0f);

    const ImVec2 rowMin = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton(label, ImVec2(rowWidth, rowHeight), kPressOnClickOrKey);
    const bool hovered = ImGui::IsItemHovered();
    const bool focused = detail::ItemShowsFocus();

    bool changed = false;
    if (clicked) {
        *v = !*v;
        changed = true;
    }

    ImDrawList* draw = ImGui::GetWindowDrawList();

    const ImVec2 boxMin = ImVec2(rowMin.x, rowMin.y + (rowHeight - box) * 0.5f);
    const ImVec2 boxMax = ImVec2(boxMin.x + box, boxMin.y + box);
    const float r = 4.0f * s;

    ImVec4 boxFill = *v ? T::ControlOn : (hovered ? T::Surface3 : T::Surface2);
    draw->AddRectFilled(boxMin, boxMax, U32(boxFill), r);
    if (!*v) {
        draw->AddRect(boxMin, boxMax, U32(T::BorderStrong), r, 0, T::BorderThin);
    }

    if (*v) {
        // The tick is drawn for a 16 px box and grows with it
        const float k = box / 16.0f;
        const float x0 = boxMin.x + 3.5f * k, y0 = boxMin.y + 8.0f * k;
        const float x1 = boxMin.x + 7.0f * k, y1 = boxMin.y + 11.5f * k;
        const float x2 = boxMin.x + 12.5f * k, y2 = boxMin.y + 4.5f * k;
        const ImVec2 pts[3] = { ImVec2(x0, y0), ImVec2(x1, y1), ImVec2(x2, y2) };
        draw->AddPolyline(pts, 3, U32(T::Surface0), 0, 2.0f * s);
    }

    if (hasText) {
        const ImVec2 textPos = ImVec2(
            rowMin.x + box + labelPad,
            rowMin.y + (rowHeight - labelSize.y) * 0.5f);
        draw->AddText(textPos, U32(T::TextPrimary), lt.begin, lt.end);
    }

    if (focused) {
        const ImVec2 rowMax = ImVec2(rowMin.x + rowWidth + 2.0f, rowMin.y + rowHeight);
        drawFocusOutline(draw, ImVec2(rowMin.x - 2.0f, rowMin.y - 1.0f), rowMax, r);
    }

    return changed;
}

// Pill-shaped switch.
bool TransportButton(const char* id, Transport kind, bool primary, bool enabled, const char* tooltip) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const bool wide = kind == Transport::Play || kind == Transport::Pause;
    const ImVec2 size((wide ? 40.0f : 28.0f) * s, 28.0f * s);
    ImGui::BeginDisabled(!enabled);
    const bool pressed = ImGui::InvisibleButton(id, size, ImGuiButtonFlags_EnableNav);
    ImGui::EndDisabled();
    const bool hovered = enabled && ImGui::IsItemHovered();
    const bool held = enabled && ImGui::IsItemActive();
    const ImVec2 a = ImGui::GetItemRectMin();
    const ImVec2 b = ImGui::GetItemRectMax();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    ImVec4 fill(0.0f, 0.0f, 0.0f, 0.0f);
    ImVec4 glyph = enabled ? (hovered ? T::TextPrimary : T::TextSecondary) : T::TextDisabled;
    if (primary && enabled) {
        fill = held ? T::AccentActive : hovered ? T::AccentHover : T::Accent;
        glyph = T::OnAccent;
    } else if (wide) {
        fill = held || hovered ? T::Surface3 : T::Surface2;
        glyph = enabled ? T::TextPrimary : T::TextDisabled;
    } else if (hovered) {
        fill = held ? T::Surface3 : T::Surface2;
    }
    if (fill.w > 0.0f) draw->AddRectFilled(a, b, U32(fill), T::RadiusControl);
    if (wide && !primary) draw->AddRect(a, b, U32(T::BorderSubtle), T::RadiusControl);
    const ImVec2 c((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
    const ImU32 col = U32(glyph);
    const float t = 5.0f * s;
    switch (kind) {
        case Transport::Play:
            draw->AddTriangleFilled(ImVec2(c.x - t * 0.8f, c.y - t * 1.2f), ImVec2(c.x - t * 0.8f, c.y + t * 1.2f),
                                    ImVec2(c.x + t * 1.2f, c.y), col);
            break;
        case Transport::Pause:
            draw->AddRectFilled(ImVec2(c.x - 5.0f * s, c.y - 7.0f * s), ImVec2(c.x - 1.0f * s, c.y + 7.0f * s), col);
            draw->AddRectFilled(ImVec2(c.x + 1.0f * s, c.y - 7.0f * s), ImVec2(c.x + 5.0f * s, c.y + 7.0f * s), col);
            break;
        case Transport::Back:
            draw->AddTriangleFilled(ImVec2(c.x, c.y - t), ImVec2(c.x, c.y + t), ImVec2(c.x - t, c.y), col);
            draw->AddTriangleFilled(ImVec2(c.x + t, c.y - t), ImVec2(c.x + t, c.y + t), ImVec2(c.x, c.y), col);
            break;
        case Transport::Forward:
            draw->AddTriangleFilled(ImVec2(c.x, c.y - t), ImVec2(c.x, c.y + t), ImVec2(c.x + t, c.y), col);
            draw->AddTriangleFilled(ImVec2(c.x - t, c.y - t), ImVec2(c.x - t, c.y + t), ImVec2(c.x, c.y), col);
            break;
    }
    if (enabled && detail::ItemShowsFocus()) detail::FocusRing(a, b, T::RadiusControl);
    if (tooltip && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ShowTooltip(tooltip);
    return pressed && enabled;
}

float ChipToggleWidth(const char* label, const char* key) {
    const float s = ImGui::GetIO().FontGlobalScale;
    float w = 10.0f * s + 10.0f * s + 6.0f * s + ImGui::CalcTextSize(label).x + 10.0f * s;
    if (key && key[0]) w += 6.0f * s + KeycapWidth(key);
    return w;
}

bool ChipToggle(const char* label, const char* key, bool* value, const char* tooltip) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const float w = ChipToggleWidth(label, key);
    const float h = 26.0f * s;
    ImGui::PushID(label);
    const bool pressed = ImGui::InvisibleButton("##chip", ImVec2(w, h), ImGuiButtonFlags_EnableNav);
    ImGui::PopID();
    if (pressed && value) *value = !*value;
    const bool on = value && *value;
    const bool hovered = ImGui::IsItemHovered();
    const bool focused = detail::ItemShowsFocus();
    const ImVec2 a = ImGui::GetItemRectMin();
    const ImVec2 b = ImGui::GetItemRectMax();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (on) draw->AddRectFilled(a, b, U32(T::Surface3), T::RadiusControl);
    else if (hovered) draw->AddRectFilled(a, b, U32(T::Surface2), T::RadiusControl);
    const float midY = (a.y + b.y) * 0.5f;
    float x = a.x + 10.0f * s;
    const float box = 10.0f * s;
    if (on) {
        icons::Check(draw, ImVec2(x - 1.0f * s, midY - 6.0f * s), 12.0f * s, U32(T::TextPrimary));
    } else {
        draw->AddRect(ImVec2(x, midY - box * 0.5f), ImVec2(x + box, midY + box * 0.5f), U32(T::TextMuted), 2.0f * s);
    }
    x += box + 6.0f * s;
    draw->AddText(ImVec2(x, midY - ImGui::GetFontSize() * 0.5f), U32(on ? T::TextPrimary : T::TextSecondary), label);
    x += ImGui::CalcTextSize(label).x + 6.0f * s;
    if (key && key[0]) {
        const ImVec2 back = ImGui::GetCursorScreenPos();
        ImGui::SetCursorScreenPos(ImVec2(x, midY - (ImGui::GetFontSize() + 4.0f) * 0.5f));
        Keycap(key);
        ImGui::SetCursorScreenPos(back);
    }
    if (focused) detail::FocusRing(a, b, T::RadiusControl);
    if (tooltip && hovered) ShowTooltip(tooltip);
    return pressed;
}

float ToggleWidth(const char* label) {
    return (32.0f + T::SpaceS) * Scale() + ImGui::CalcTextSize(label, nullptr, true).x;
}

bool Toggle(const char* label, bool* v) {
    if (!v) return false;

    const float s = Scale();
    const float trackW = 32.0f * s;
    const float trackH = 18.0f * s;
    const float knob   = 14.0f * s;
    const float labelPad = T::SpaceS * s;
    const ImVec2 labelSize = ImGui::CalcTextSize(label, nullptr, true);
    const float rowHeight = std::max(trackH, labelSize.y);
    const float rowWidth = trackW + labelPad + labelSize.x;

    const ImVec2 rowMin = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton(label, ImVec2(rowWidth, rowHeight), kPressOnClickOrKey);
    const bool hovered = ImGui::IsItemHovered();
    const bool focused = detail::ItemShowsFocus();

    bool changed = false;
    if (clicked) {
        *v = !*v;
        changed = true;
    }

    ImDrawList* draw = ImGui::GetWindowDrawList();

    const ImVec2 trackMin = ImVec2(rowMin.x, rowMin.y + (rowHeight - trackH) * 0.5f);
    const ImVec2 trackMax = ImVec2(trackMin.x + trackW, trackMin.y + trackH);
    const float trackR = trackH * 0.5f;

    ImVec4 trackColor;
    if (*v) trackColor = hovered ? T::TextPrimary : T::ControlOn;
    else    trackColor = hovered ? T::Surface3     : T::Surface2;
    draw->AddRectFilled(trackMin, trackMax, U32(trackColor), trackR);

    const float knobPad = (trackH - knob) * 0.5f;
    const float knobX = *v
        ? trackMax.x - knobPad - knob
        : trackMin.x + knobPad;
    const ImVec2 knobCenter = ImVec2(knobX + knob * 0.5f,
                                      trackMin.y + trackH * 0.5f);
    const ImU32 knobColor = *v ? U32(T::Surface0) : U32(T::TextSecondary);
    draw->AddCircleFilled(knobCenter, knob * 0.5f, knobColor);

    // The label up to any "##", as ImGui's own widgets show it; a label
    // that is all id draws no text (a form row's toggle, named by its row)
    const ImVec2 textPos = ImVec2(
        rowMin.x + trackW + labelPad,
        rowMin.y + (rowHeight - labelSize.y) * 0.5f);
    draw->AddText(textPos, U32(T::TextPrimary), label, ImGui::FindRenderedTextEnd(label));

    if (focused) {
        const ImVec2 outMin = ImVec2(rowMin.x - 2.0f, rowMin.y - 1.0f);
        const ImVec2 outMax = ImVec2(rowMin.x + rowWidth + 2.0f, rowMin.y + rowHeight + 1.0f);
        drawFocusOutline(draw, outMin, outMax, trackR);
    }

    return changed;
}

namespace {

// Slider track and grab shared by the float and int sliders. Updates
// *value_normalized (0..1) from drag input and returns true when it changed.
bool sliderCore(const char* id,
                float* value_normalized,
                ImVec2 size,
                bool* out_focused) {
    if (!value_normalized) return false;

    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton(id, size);
    const bool hovered = ImGui::IsItemHovered();
    const bool held    = ImGui::IsItemActive();
    if (out_focused) *out_focused = detail::ItemShowsFocus();

    bool changed = false;
    if (held) {
        const float mx = ImGui::GetIO().MousePos.x;
        float t = (mx - pos.x) / size.x;
        t = std::clamp(t, 0.0f, 1.0f);
        if (t != *value_normalized) {
            *value_normalized = t;
            changed = true;
        }
    }

    ImDrawList* draw = ImGui::GetWindowDrawList();

    const float trackH = 4.0f;
    const float trackY = pos.y + (size.y - trackH) * 0.5f;
    const ImVec2 trackMin = ImVec2(pos.x, trackY);
    const ImVec2 trackMax = ImVec2(pos.x + size.x, trackY + trackH);
    draw->AddRectFilled(trackMin, trackMax, U32(T::Surface2), trackH * 0.5f);

    const float grabX = pos.x + size.x * (*value_normalized);
    draw->AddRectFilled(trackMin, ImVec2(grabX, trackMax.y),
                        U32(T::ControlOn), trackH * 0.5f);

    const float grabR = (hovered || held) ? 8.0f : 7.0f;
    const ImVec2 grabCenter = ImVec2(grabX, pos.y + size.y * 0.5f);
    draw->AddCircleFilled(grabCenter, grabR, U32(T::TextPrimary));
    draw->AddCircle(grabCenter, grabR, U32(T::BorderStrong), 0, 1.5f);

    return changed;
}

}  // namespace

bool SliderFloat(const char* label, float* v, float lo, float hi, const char* fmt) {
    if (!v) return false;

    // Label and value on the top row, slider below.
    ImGui::PushID(label);

    // %.*s rather than %s: the drawable part is a slice of `label`, not its
    // own string, so it has no terminator at the split.
    const LabelText lt = visibleLabel(label);
    const int labelLen = lt.visible
        ? static_cast<int>((lt.end ? lt.end : label + std::strlen(label)) - lt.begin)
        : 0;
    ImGui::TextColored(T::TextSecondary, "%.*s", labelLen, lt.begin);
    ImGui::SameLine();

    char valueBuf[64];
    std::snprintf(valueBuf, sizeof(valueBuf), fmt, *v);
    ImVec2 valueSize = ImGui::CalcTextSize(valueBuf);
    float avail = ImGui::GetContentRegionAvail().x;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, avail - valueSize.x));
    ImGui::TextUnformatted(valueBuf);

    const float sliderH = 20.0f;
    const float span = std::max(1e-6f, hi - lo);
    float normalized = std::clamp((*v - lo) / span, 0.0f, 1.0f);
    bool focused = false;
    bool changed = sliderCore("##slider",
        &normalized,
        ImVec2(ImGui::GetContentRegionAvail().x, sliderH),
        &focused);
    if (changed) {
        *v = lo + normalized * span;
    }

    if (focused) {
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImVec2 pos = ImGui::GetItemRectMin();
        const ImVec2 posMax = ImGui::GetItemRectMax();
        drawFocusOutline(draw,
            ImVec2(pos.x - 2.0f, pos.y - 2.0f),
            ImVec2(posMax.x + 2.0f, posMax.y + 2.0f),
            4.0f);
    }

    ImGui::PopID();
    return changed;
}

bool SliderInt(const char* label, int* v, int lo, int hi, const char* fmt) {
    if (!v) return false;
    // Format the int with the caller's spec (e.g. "%d%%") up front and pass
    // the result to SliderFloat as its format, so it prints the int as-is.
    char overlay[32];
    std::snprintf(overlay, sizeof(overlay), fmt ? fmt : "%d", *v);
    float fv = static_cast<float>(*v);
    bool changed = SliderFloat(label, &fv,
                               static_cast<float>(lo),
                               static_cast<float>(hi), overlay);
    if (changed) {
        *v = static_cast<int>(fv + (fv >= 0.0f ? 0.5f : -0.5f));
    }
    return changed;
}

// The ledger's controls are squarer than the rest
namespace {
constexpr float kRadiusTight = 4.0f;
}

// --- Menus ---------------------------------------------------------------------

namespace {
constexpr float kMenuPad = 4.0f;
constexpr float kMenuItemHeight = 28.0f;
constexpr int kMenuStyleVars = 5;
constexpr int kMenuStyleColours = 6;

// While a context menu (or one of its submenus) is being drawn: its rows
// indent under the subject, and choosing one closes the whole menu
struct ContextMenuDrawing {
    int depth = 0;
    int rootLevel = -1;   // the open-popup level of the outermost menu
};
ContextMenuDrawing gContextDrawing;

// Where each open context menu was asked to appear
struct ContextMenuAnchor {
    ImGuiID id = 0;
    ImVec2 at;
    bool upward = false;
    bool byKeys = false;   // opened with Shift+F10 or the Menu key: show the keys' focus
};
ContextMenuAnchor gContextAnchors[8];
int gContextAnchorNext = 0;

// The area context menus keep inside, and the frame it was last set
ImVec2 gPopupBoundsMin;
ImVec2 gPopupBoundsMax;
int gPopupBoundsFrame = -10;

// The last frame a glyph cell had keyboard focus, so Left moves between
// cells there instead of closing the submenu
int gGlyphCellFocusFrame = -10;
// The menu window whose first glyph cell took the keys' first focus, and when
ImGuiID gGlyphDefaultWindow = 0;
int gGlyphDefaultFrame = -10;

bool inContextMenu() {
    return gContextDrawing.depth > 0;
}

// Where labels start inside the menu's padding: under the subject in a
// context menu, at the edge in the others
float menuLabelX(float s) {
    return (inContextMenu() ? 30.0f : 8.0f) * s;
}

void closeContextMenus() {
    if (gContextDrawing.rootLevel >= 0) ImGui::ClosePopupToLevel(gContextDrawing.rootLevel, true);
}

ImGuiID contextMenuId(const char* id) {
    return ImHashStr(id);
}

void pushMenuStyle() {
    const float s = ImGui::GetIO().FontGlobalScale;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(kMenuPad * s, kMenuPad * s));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, kRadiusTight * s);
    ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_SelectableTextAlign, ImVec2(0.0f, 0.5f));
    ImGui::PushStyleColor(ImGuiCol_PopupBg, T::Surface2);
    ImGui::PushStyleColor(ImGuiCol_Border, T::BorderStrong);
    ImGui::PushStyleColor(ImGuiCol_Header, T::Surface3);
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, T::Surface3);
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, T::Surface3);
    // Menu rows draw their own keyboard focus: the hover band and an amber edge
    ImGui::PushStyleColor(ImGuiCol_NavCursor, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
}

void popMenuStyle() {
    ImGui::PopStyleColor(kMenuStyleColours);
    ImGui::PopStyleVar(kMenuStyleVars);
}

bool beginMenu(const char* id, float minWidth = 180.0f) {
    const float s = ImGui::GetIO().FontGlobalScale;
    ImGui::SetNextWindowSizeConstraints(ImVec2(minWidth * s, 0.0f), ImVec2(T::MenuMaxWidth * s, FLT_MAX));
    pushMenuStyle();
    if (ImGui::BeginPopup(id)) return true;
    popMenuStyle();
    return false;
}

// The focus look of a menu row reached with the keys
void menuRowFocus(ImVec2 min, ImVec2 max) {
    if (!detail::ItemShowsFocus()) return;
    const float s = ImGui::GetIO().FontGlobalScale;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(min, max, U32(T::Surface3), 2.0f * s);
    draw->AddRectFilled(min, ImVec2(min.x + 2.0f * s, max.y), U32(T::Accent));
}

// A tooltip whose top-left is at `pos`, for names shown under a menu
void tooltipAt(ImVec2 pos, const char* text) {
    ImGui::SetNextWindowPos(pos);
    ShowTooltip(text);
}

// The keyboard focus ring of a glyph cell or a confirm button
void cellFocusRing(ImVec2 min, ImVec2 max) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const float out = 2.0f * s;
    ImGui::GetWindowDrawList()->AddRect(ImVec2(min.x - out, min.y - out), ImVec2(max.x + out, max.y + out),
                                        U32(T::Accent), 6.0f * s, 0, 2.0f * s);
}
}  // namespace

bool BeginMenuPopup(const char* id, MenuAlign align) {
    return BeginMenuPopup(id, ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), align);
}

bool BeginMenuPopup(const char* id, ImVec2 anchorMin, ImVec2 anchorMax, MenuAlign align) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const bool right = align == MenuAlign::Right;
    ImGui::SetNextWindowPos(ImVec2(right ? anchorMax.x : anchorMin.x, anchorMax.y + 4.0f * s), ImGuiCond_Appearing,
                            ImVec2(right ? 1.0f : 0.0f, 0.0f));
    return beginMenu(id);
}

bool BeginMenuPopupAbove(const char* id, ImVec2 anchorMin, ImVec2 anchorMax, MenuAlign align) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const bool right = align == MenuAlign::Right;
    ImGui::SetNextWindowPos(ImVec2(right ? anchorMax.x : anchorMin.x, anchorMin.y - 4.0f * s), ImGuiCond_Appearing,
                            ImVec2(right ? 1.0f : 0.0f, 1.0f));
    return beginMenu(id);
}

void EndMenuPopup() {
    ImGui::EndPopup();
    popMenuStyle();
}

bool MenuItem(const char* label, const char* shortcut, bool enabled, const char* tooltip, MenuItemStyle style,
              bool checked, const ImVec4* colour) {
    MenuItemSpec item;
    item.label = label;
    item.shortcut = shortcut;
    item.enabled = enabled;
    item.tooltip = tooltip;
    item.style = style;
    item.checked = checked;
    item.colour = colour;
    return MenuItem(item);
}

bool MenuItem(const MenuItemSpec& item) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const float height = kMenuItemHeight * s;
    const char* text = item.label ? item.label : "";
    const bool context = inContextMenu();
    // Outside a context menu a glyph takes a column of its own before the label
    const bool glyphColumn = item.glyph && !context;
    const float labelX = menuLabelX(s) + (glyphColumn ? 24.0f * s : 0.0f);
    const bool showReason = !item.enabled && item.reason && item.reason[0];
    const float labelW = TextWidth(TextRole::Body, text);
    const float keyW = item.shortcut ? TextWidth(TextRole::NumberSmall, item.shortcut) : 0.0f;
    const float figureW = item.figure ? TextWidth(TextRole::NumberSmall, item.figure) : 0.0f;
    const float reasonW = showReason ? std::min(TextWidth(TextRole::Caption, item.reason), 120.0f * s) : 0.0f;
    const bool checkAtRight = item.checked && !context;
    float rightW = 0.0f;
    if (item.shortcut) rightW += keyW + 16.0f * s;
    if (item.figure) rightW += figureW + 12.0f * s;
    if (showReason) rightW += reasonW + 16.0f * s;
    if (checkAtRight || item.style == MenuItemStyle::External) rightW += 20.0f * s;
    // The width the menu should be for this item, so it sizes to its longest
    ImGui::Dummy(ImVec2(labelX + labelW + 16.0f * s + rightW, 0.0f));

    ImGui::PushID(text);
    ImGuiSelectableFlags flags = item.enabled ? ImGuiSelectableFlags_None : ImGuiSelectableFlags_Disabled;
    if (context || item.keepOpen) flags |= ImGuiSelectableFlags_NoAutoClosePopups;
    const bool clicked = ImGui::Selectable("##item", false, flags, ImVec2(0.0f, height));
#if AWOWLAB_UI_CAPTURE
    imgui_item_log::labelLastItem(text);
#endif
    const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();
    const float midY = (min.y + max.y) * 0.5f;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    menuRowFocus(min, max);

    ImVec4 textColour = T::TextPrimary;
    if (!item.enabled) textColour = T::TextDisabled;
    else if (item.style == MenuItemStyle::Danger) textColour = T::Danger;
    else if (item.colour) textColour = *item.colour;

    if (context && item.checked) {
        const float check = 12.0f * s;
        icons::Check(draw, ImVec2(min.x + 15.0f * s - check * 0.5f, midY - check * 0.5f), check,
                     U32(item.enabled ? T::TextPrimary : T::TextDisabled));
    } else if (item.glyph) {
        const float glyph = 16.0f * s;
        const float centreX = context ? min.x + 15.0f * s : min.x + 8.0f * s + glyph * 0.5f;
        const ImU32 colour = !item.enabled ? U32(T::TextDisabled)
                                           : (item.glyphColour != 0 ? item.glyphColour : U32(T::TextSecondary));
        item.glyph(draw, ImVec2(centreX, midY), glyph, item.glyphKind, colour);
    }

    float right = max.x - 8.0f * s;
    if (checkAtRight) {
        const float check = 12.0f * s;
        icons::Check(draw, ImVec2(right - check, midY - check * 0.5f), check, U32(T::TextSecondary));
        right -= check + 8.0f * s;
    } else if (item.style == MenuItemStyle::External) {
        const float arrow = 12.0f * s;
        icons::External(draw, ImVec2(right - arrow, midY - arrow * 0.5f), arrow, U32(T::TextMuted));
        right -= arrow + 8.0f * s;
    }
    if (item.shortcut) {
        TextAt(ImVec2(right - keyW, midY - LineHeight(TextRole::NumberSmall) * 0.5f), TextRole::NumberSmall,
               item.shortcut, 0.0f, item.enabled ? T::TextMuted : T::TextDisabled);
        right -= keyW + 12.0f * s;
    }
    if (item.figure) {
        TextAt(ImVec2(right - figureW, midY - LineHeight(TextRole::NumberSmall) * 0.5f), TextRole::NumberSmall,
               item.figure, 0.0f, item.enabled ? T::TextMuted : T::TextDisabled);
        right -= figureW + 12.0f * s;
    }
    if (showReason) {
        TextAt(ImVec2(right - reasonW, midY - LineHeight(TextRole::Caption) * 0.5f), TextRole::Caption, item.reason,
               reasonW + 1.0f, T::TextDisabled);
        right -= reasonW + 12.0f * s;
    }
    const float room = std::max(right - (min.x + labelX), 1.0f);
    TextAt(ImVec2(min.x + labelX, midY - LineHeight(TextRole::Body) * 0.5f), TextRole::Body, text, room, textColour);

    if (hovered) {
        if (item.tooltip && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayNormal)) {
            ShowTooltip(item.tooltip);
        } else if (labelW > room && !item.tooltip) {
            ShowTooltip(text);
        }
    }
    ImGui::PopID();
    const bool chosen = clicked && item.enabled;
    if (chosen && context && !item.keepOpen) closeContextMenus();
    return chosen;
}

// --- Combos ----------------------------------------------------------------------

namespace {

constexpr float kComboIcon = 16.0f;
constexpr float kComboIconGap = 8.0f;
constexpr float kComboChevron = 14.0f;
constexpr float kComboChevronGap = 6.0f;

float comboChrome(bool icon) {
    const float s = ImGui::GetIO().FontGlobalScale;
    return (T::ButtonPadX * 2.0f + kComboChevronGap + kComboChevron + (icon ? kComboIcon + kComboIconGap : 0.0f)) * s;
}

// The first letter of a label, lower-cased, for jumping to it by a key
char firstLetter(const char* label) {
    if (!label || !label[0]) return 0;
    const char c = label[0];
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

}  // namespace

// Any item draws a glyph: the closed combo keeps room for one
static bool comboHasGlyphs(const ComboItem* items, int count) {
    for (int i = 0; i < count; ++i) {
        if (items[i].glyph && !items[i].caption) return true;
    }
    return false;
}

float ComboWidth(const ComboItem* items, int count, const ComboSpec& spec) {
    if (spec.width > 0.0f) return spec.width;
    float widest = 0.0f;
    for (int i = 0; i < count; ++i) {
        if (!items[i].caption) widest = std::max(widest, TextWidth(TextRole::Body, items[i].label ? items[i].label : ""));
    }
    return widest + comboChrome(spec.leading != nullptr || comboHasGlyphs(items, count));
}

bool Combo(const char* id, int* current, const ComboItem* items, int count, const ComboSpec& spec) {
    if (!current || !items || count <= 0) return false;
    const float s = ImGui::GetIO().FontGlobalScale;
    ImGui::PushID(id);
    const int cur = (*current >= 0 && *current < count && !items[*current].caption) ? *current : -1;
    const char* label = cur >= 0 && items[cur].label ? items[cur].label : "";
    const float w = ComboWidth(items, count, spec);
    const float h = T::ControlHeight * s;
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const ImVec2 max(min.x + w, min.y + h);

    const bool disabled = itemDisabled();
    if (ImGui::InvisibleButton("##combo", ImVec2(w, h), ImGuiButtonFlags_EnableNav)) ImGui::OpenPopup("##combo_list");
#if AWOWLAB_UI_CAPTURE
    // Logged by its own name when it has one shown beside it, else by its choice
    const LabelText named = visibleLabel(id);
    imgui_item_log::labelLastItem(named.visible ? std::string(named.begin, named.end ? named.end : named.begin +
                                                              std::strlen(named.begin)).c_str()
                                                : label);
#endif
    const bool open = ImGui::IsPopupOpen("##combo_list");
    const bool hovered = ImGui::IsItemHovered();
    const bool held = ImGui::IsItemActive();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ButtonPalette pal = disabled ? disabledPalette(ButtonVariant::Secondary)
                                       : buttonPalette(ButtonVariant::Secondary, hovered || open, held);
    drawButtonFrame(draw, min, max, pal, T::RadiusControl * s, disabled);
    const ImVec4 textColour = disabled ? T::TextDisabled : (cur >= 0 && items[cur].colour ? *items[cur].colour
                                                                                          : T::TextPrimary);
    const float midY = (min.y + max.y) * 0.5f;
    float x = min.x + T::ButtonPadX * s;
    if (spec.leading) {
        const float icon = kComboIcon * s;
        spec.leading(draw, ImVec2(x, midY - icon * 0.5f), icon, disabled ? Exact(textColour) : U32(pal.text));
        x += icon + kComboIconGap * s;
    } else if (comboHasGlyphs(items, count)) {
        // The current item's drawing; the room stays when it has none
        const float icon = kComboIcon * s;
        if (cur >= 0 && items[cur].glyph) {
            const ImU32 colour = disabled ? Exact(T::TextDisabled)
                                          : (items[cur].glyphColour != 0 ? items[cur].glyphColour : U32(pal.text));
            items[cur].glyph(draw, ImVec2(x + icon * 0.5f, midY), icon, items[cur].glyphKind, colour);
        }
        x += icon + kComboIconGap * s;
    }
    const float chevron = kComboChevron * s;
    const float chevronX = max.x - T::ButtonPadX * s - chevron;
    TextAt(ImVec2(x, midY - LineHeight(TextRole::Body) * 0.5f), TextRole::Body, label,
           std::max(chevronX - kComboChevronGap * s - x, 1.0f), textColour);
    icons::ChevronDown(draw, ImVec2(chevronX, midY - chevron * 0.5f), chevron,
                       disabled ? Exact(T::TextDisabled) : U32(pal.text));
    if (detail::ItemShowsFocus()) detail::FocusRing(min, max, T::RadiusControl * s);
    if (!open) {
        const char* tip = cur >= 0 && items[cur].detail ? items[cur].detail : spec.tooltip;
        if (tip && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) ShowTooltip(tip);
    }

    bool changed = false;
    const bool right = spec.align == MenuAlign::Right;
    ImGui::SetNextWindowPos(ImVec2(right ? max.x : min.x, max.y + 4.0f * s), ImGuiCond_Appearing,
                            ImVec2(right ? 1.0f : 0.0f, 0.0f));
    if (beginMenu("##combo_list", std::max(w / s, 180.0f))) {
        ImGuiStorage* storage = ImGui::GetStateStorage();
        const ImGuiID focusKey = ImGui::GetID("##combo_focus");
        const int focused = storage->GetInt(focusKey, cur);
        // A letter jumps to the next item starting with it
        int jumpTo = -1;
        const ImGuiIO& io = ImGui::GetIO();
        if (io.InputQueueCharacters.Size > 0) {
            const ImWchar typed = io.InputQueueCharacters[0];
            if (typed < 128) {
                const char letter = firstLetter(std::string(1, static_cast<char>(typed)).c_str());
                for (int step = 1; step <= count && jumpTo < 0; ++step) {
                    const int i = ((focused < 0 ? -1 : focused) + step + count) % count;
                    if (!items[i].caption && items[i].enabled && firstLetter(items[i].label) == letter) jumpTo = i;
                }
            }
        }
        for (int i = 0; i < count; ++i) {
            const ComboItem& item = items[i];
            ImGui::PushID(i);
            if (item.caption) {
                MenuCaption(item.label ? item.label : "");
                ImGui::PopID();
                continue;
            }
            if (i == jumpTo) {
                ImGui::SetKeyboardFocusHere();
                ImGui::SetNavCursorVisible(true);
            }
            MenuItemSpec row;
            row.label = item.label;
            row.tooltip = item.detail;
            row.enabled = item.enabled;
            row.reason = item.reason;
            row.checked = i == cur;
            row.colour = item.colour;
            row.glyph = item.glyph;
            row.glyphKind = item.glyphKind;
            row.glyphColour = item.glyphColour;
            if (MenuItem(row) && i != cur) {
                *current = i;
                changed = true;
            }
            if (ImGui::IsItemFocused()) storage->SetInt(focusKey, i);
            if (i == cur) ImGui::SetItemDefaultFocus();
            ImGui::PopID();
        }
        EndMenuPopup();
    }
    ImGui::PopID();
    return changed;
}

bool Combo(const char* label, int* current, const char* const items[], int count) {
    if (!current || !items || count <= 0) return false;
    const float s = ImGui::GetIO().FontGlobalScale;
    std::vector<ComboItem> list(static_cast<size_t>(count));
    for (int i = 0; i < count; ++i) list[static_cast<size_t>(i)].label = items[i] ? items[i] : "";
    ComboSpec spec;
    spec.width = std::max(ComboWidth(list.data(), count), 120.0f * s);
    const bool changed = Combo(label, current, list.data(), count, spec);
    // A visible label, if any, sits to the right
    const LabelText lt = visibleLabel(label);
    if (lt.visible) {
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Text, T::TextSecondary);
        ImGui::TextUnformatted(lt.begin, lt.end);
        ImGui::PopStyleColor();
    }
    return changed;
}

bool Combo(const char* id, int* current, const char* const items[], int count, IconFn leading) {
    if (!current || !items || count <= 0) return false;
    std::vector<ComboItem> list(static_cast<size_t>(count));
    for (int i = 0; i < count; ++i) list[static_cast<size_t>(i)].label = items[i] ? items[i] : "";
    const int cur = std::clamp(*current, 0, count - 1);
    // As wide as a button holding the current item, as it always was, so
    // rows laid out from its width still line up
    ComboSpec spec;
    spec.leading = leading;
    spec.align = MenuAlign::Right;
    spec.width = ButtonWidth(items[cur] ? items[cur] : "", ButtonSize::Md, leading != nullptr, true);
    return Combo(id, current, list.data(), count, spec);
}

void MenuSeparator() {
    const float s = ImGui::GetIO().FontGlobalScale;
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const float y = pos.y + 4.0f * s;
    ImGui::GetWindowDrawList()->AddLine(ImVec2(pos.x, y + 0.5f), ImVec2(pos.x + width, y + 0.5f), U32(T::Divider));
    ImGui::Dummy(ImVec2(0.0f, 9.0f * s));
}

void MenuCaption(const char* text) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const float height = 24.0f * s;
    TextAt(ImVec2(pos.x + 8.0f * s, pos.y + (height - LineHeight(TextRole::Caption)) * 0.5f), TextRole::Caption, text);
    ImGui::Dummy(ImVec2(16.0f * s + TextWidth(TextRole::Caption, text), height));
}

void MenuCaption(const char* text, const ImVec4* colour, const char* figure) {
    if (!colour && !figure) {
        MenuCaption(text);
        return;
    }
    const float s = ImGui::GetIO().FontGlobalScale;
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const float height = 24.0f * s;
    const char* shown = text ? text : "";
    const float figureW = figure ? TextWidth(TextRole::NumberSmall, figure) + 16.0f * s : 0.0f;
    const float right = pos.x + ImGui::GetContentRegionAvail().x;
    // The width asked for, so a long figure pushes the menu wider
    ImGui::Dummy(ImVec2(16.0f * s + TextWidth(TextRole::Caption, shown) + figureW, height));
    const float textY = pos.y + (height - LineHeight(TextRole::Caption)) * 0.5f;
    if (colour) {
        TextAt(ImVec2(pos.x + 8.0f * s, textY), TextRole::Caption, shown, 0.0f, *colour);
    } else {
        TextAt(ImVec2(pos.x + 8.0f * s, textY), TextRole::Caption, shown);
    }
    if (figure) {
        const float w = TextWidth(TextRole::NumberSmall, figure);
        TextAt(ImVec2(right - 8.0f * s - w, pos.y + (height - LineHeight(TextRole::NumberSmall)) * 0.5f),
               TextRole::NumberSmall, figure, 0.0f, T::TextMuted);
    }
}

void MenuSubject(const MenuSubjectSpec& subject) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const float height = 26.0f * s;
    const char* name = subject.name ? subject.name : "";
    const TextRole figureRole = subject.figureMono ? TextRole::NumberSmall : TextRole::Caption;
    const float glyph = 16.0f * s;
    const float textX = subject.glyph ? 32.0f * s : 8.0f * s;
    const float nameW = TextWidth(TextRole::Subheading, name);
    const float figureW = subject.figure ? TextWidth(figureRole, subject.figure) : 0.0f;
    // The width asked for, so a long name or figure pushes the menu wider
    ImGui::Dummy(ImVec2(textX + nameW + (subject.figure ? 20.0f * s + figureW : 0.0f) + 8.0f * s, height));
    const float right = pos.x + std::max(ImGui::GetContentRegionAvail().x, ImGui::GetItemRectSize().x);
    const float midY = pos.y + height * 0.5f;
    if (subject.glyph) {
        subject.glyph(ImGui::GetWindowDrawList(), ImVec2(pos.x + 8.0f * s + glyph * 0.5f, midY), glyph,
                      subject.glyphKind, U32(T::TextSecondary));
    }
    float nameRoom = right - 8.0f * s - (pos.x + textX);
    if (subject.figure) {
        TextAt(ImVec2(right - 8.0f * s - figureW, midY - LineHeight(figureRole) * 0.5f), figureRole, subject.figure,
               0.0f, T::TextMuted);
        nameRoom -= figureW + 12.0f * s;
    }
    TextAt(ImVec2(pos.x + textX, midY - LineHeight(TextRole::Subheading) * 0.5f), TextRole::Subheading, name,
           std::max(nameRoom, 1.0f), subject.colour ? *subject.colour : T::TextPrimary);
}

bool MenuRadio(const char* label, bool selected, const char* figure, bool enabled) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const float height = kMenuItemHeight * s;
    const char* text = label ? label : "";
    const bool context = inContextMenu();
    const float ringX = (context ? 9.0f : 8.0f) * s;
    const float textX = (context ? 30.0f : 30.0f) * s;
    const float figureW = figure ? TextWidth(TextRole::NumberSmall, figure) + 24.0f * s : 0.0f;
    ImGui::Dummy(ImVec2(textX + TextWidth(TextRole::Body, text) + 16.0f * s + figureW, 0.0f));

    ImGui::PushID(text);
    ImGuiSelectableFlags flags = enabled ? ImGuiSelectableFlags_None : ImGuiSelectableFlags_Disabled;
    if (context) flags |= ImGuiSelectableFlags_NoAutoClosePopups;
    const bool clicked = ImGui::Selectable("##radio", false, flags, ImVec2(0.0f, height));
#if AWOWLAB_UI_CAPTURE
    imgui_item_log::labelLastItem(text);
#endif
    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();
    const float midY = (min.y + max.y) * 0.5f;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    menuRowFocus(min, max);
    const ImVec4 textColour = enabled ? T::TextPrimary : T::TextDisabled;
    const float radius = 6.0f * s;
    const ImVec2 centre(min.x + ringX + radius, midY);
    if (enabled) {
        draw->AddCircle(centre, radius, U32(selected ? T::TextPrimary : T::TextSecondary), 0, 1.4f * s);
        if (selected) draw->AddCircleFilled(centre, radius * 0.5f, U32(T::TextPrimary));
    }
    TextAt(ImVec2(min.x + textX, midY - LineHeight(TextRole::Body) * 0.5f), TextRole::Body, text,
           std::max(max.x - min.x - textX - figureW, 1.0f), textColour);
    if (figure) {
        const float w = TextWidth(TextRole::NumberSmall, figure);
        TextAt(ImVec2(max.x - 8.0f * s - w, midY - LineHeight(TextRole::NumberSmall) * 0.5f), TextRole::NumberSmall,
               figure, 0.0f, T::TextMuted);
    }
    ImGui::PopID();
    const bool chosen = clicked && enabled;
    if (chosen && context) closeContextMenus();
    return chosen;
}

bool BeginSubMenu(const char* label, bool enabled) {
    return BeginSubMenu(label, enabled, nullptr);
}

bool BeginSubMenu(const char* label, bool enabled, const char* figure) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const float height = kMenuItemHeight * s;
    const char* text = label ? label : "";
    const bool context = inContextMenu();
    const float labelX = menuLabelX(s);
    const float chevron = (context ? 8.0f : 12.0f) * s;
    const float figureW = figure ? TextWidth(TextRole::NumberSmall, figure) + 12.0f * s : 0.0f;
    ImGui::Dummy(ImVec2(labelX + TextWidth(TextRole::Body, text) + 24.0f * s + chevron + figureW, 0.0f));

    ImGui::PushID(text);
    const ImGuiID popupId = ImGui::GetID("##submenu");
    const bool wasOpen = ImGui::IsPopupOpen(popupId, ImGuiPopupFlags_None);
    ImGuiSelectableFlags flags = ImGuiSelectableFlags_NoAutoClosePopups;
    if (!enabled) flags |= ImGuiSelectableFlags_Disabled;
    const bool clicked = ImGui::Selectable("##sub", wasOpen, flags, ImVec2(0.0f, height));
#if AWOWLAB_UI_CAPTURE
    imgui_item_log::labelLastItem(text);
#endif
    const bool hovered = ImGui::IsItemHovered();
    // Hovering opens it after a short dwell, so passing over it on the way
    // to the row below doesn't flash it open
    const bool dwelt = ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_NoSharedDelay);
    const bool keyOpen = ImGui::IsItemFocused() && ImGui::IsKeyPressed(ImGuiKey_RightArrow, false);
    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();
    const float midY = (min.y + max.y) * 0.5f;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    menuRowFocus(min, max);
    float right = max.x - (context ? 12.0f : 8.0f) * s - chevron;
    icons::ChevronRight(draw, ImVec2(right, midY - chevron * 0.5f), chevron,
                        U32(!enabled ? T::TextDisabled : hovered || wasOpen ? T::TextPrimary : T::TextSecondary));
    if (figure) {
        const float w = TextWidth(TextRole::NumberSmall, figure);
        right -= 8.0f * s + w;
        TextAt(ImVec2(right, midY - LineHeight(TextRole::NumberSmall) * 0.5f), TextRole::NumberSmall, figure, 0.0f,
               T::TextMuted);
    }
    TextAt(ImVec2(min.x + labelX, midY - LineHeight(TextRole::Body) * 0.5f), TextRole::Body, text,
           std::max(right - 8.0f * s - (min.x + labelX), 1.0f), enabled ? T::TextPrimary : T::TextDisabled);

    // Hovering it opens it; hovering another entry of this menu closes it
    if (enabled && (dwelt || clicked || keyOpen) && !wasOpen) ImGui::OpenPopup("##submenu");
    if (wasOpen && !hovered && ImGui::IsWindowHovered()) {
        ImGui::ClosePopupToLevel(ImGui::GetCurrentContext()->BeginPopupStack.Size, false);
    }
    if (!beginMenu("##submenu", context ? 160.0f : 180.0f)) {
        ImGui::PopID();
        return false;
    }
    // Left goes back to the menu it came from, unless it is moving along a
    // row of glyph cells
    if (ImGui::IsWindowFocused() && ImGui::IsKeyPressed(ImGuiKey_LeftArrow, false) &&
        gGlyphCellFocusFrame < ImGui::GetFrameCount() - 1) {
        ImGui::CloseCurrentPopup();
    }
    // Beside the entry, flipped or moved to stay inside the main window, or
    // for a context menu inside its bounds (clear of the band)
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImVec2 boundsMin = viewport->WorkPos;
    ImVec2 boundsMax(viewport->WorkPos.x + viewport->WorkSize.x, viewport->WorkPos.y + viewport->WorkSize.y);
    if (context && gPopupBoundsFrame >= ImGui::GetFrameCount() - 1) {
        boundsMin = gPopupBoundsMin;
        boundsMax = gPopupBoundsMax;
    }
    const ImVec2 size = ImGui::GetWindowSize();
    const float pad = kMenuPad * s;
    ImVec2 pos(max.x + pad, min.y - pad);
    if (pos.x + size.x > boundsMax.x) pos.x = min.x - pad - size.x;
    pos.y = std::min(pos.y, boundsMax.y - size.y);
    pos.y = std::max(pos.y, boundsMin.y);
    ImGui::SetWindowPos(pos);
    return true;
}

void EndSubMenu() {
    EndMenuPopup();
    ImGui::PopID();
}

// --- Context menus ---------------------------------------------------------------

namespace {
// The right button came up near where it went down, this frame
bool rightClickReleasedInPlace() {
    const ImGuiIO& io = ImGui::GetIO();
    if (!io.MouseReleased[ImGuiMouseButton_Right]) return false;
    const float s = io.FontGlobalScale;
    const ImVec2 from = io.MouseClickedPos[ImGuiMouseButton_Right];
    const float dx = io.MousePos.x - from.x;
    const float dy = io.MousePos.y - from.y;
    return dx * dx + dy * dy < 16.0f * s * s;
}

bool pointIn(ImVec2 p, ImVec2 min, ImVec2 max) {
    return p.x >= min.x && p.y >= min.y && p.x < max.x && p.y < max.y;
}
}  // namespace

bool ContextMenuOnItem() {
    if (!rightClickReleasedInPlace()) return false;
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) return false;
    return pointIn(ImGui::GetIO().MouseClickedPos[ImGuiMouseButton_Right], ImGui::GetItemRectMin(),
                   ImGui::GetItemRectMax());
}

bool ContextMenuOnRect(ImVec2 min, ImVec2 max) {
    if (!rightClickReleasedInPlace()) return false;
    const ImGuiIO& io = ImGui::GetIO();
    if (!pointIn(io.MousePos, min, max) || !pointIn(io.MouseClickedPos[ImGuiMouseButton_Right], min, max)) {
        return false;
    }
    return ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
}

void OpenContextMenu(const char* id, ImVec2 at, bool upward) {
    const ImGuiID popupId = contextMenuId(id);
    ContextMenuAnchor* slot = nullptr;
    for (ContextMenuAnchor& anchor : gContextAnchors) {
        if (anchor.id == popupId) slot = &anchor;
    }
    if (!slot) {
        slot = &gContextAnchors[gContextAnchorNext];
        gContextAnchorNext = (gContextAnchorNext + 1) % static_cast<int>(std::size(gContextAnchors));
    }
    slot->id = popupId;
    slot->at = at;
    slot->upward = upward;
    const ImGuiIO& io = ImGui::GetIO();
    slot->byKeys = !io.MouseReleased[ImGuiMouseButton_Right] && !io.MouseReleased[ImGuiMouseButton_Left] &&
                   !io.MouseClicked[ImGuiMouseButton_Right];
    ImGui::OpenPopup(popupId, ImGuiPopupFlags_None);
}

bool BeginContextMenu(const char* id) {
    const ImGuiID popupId = contextMenuId(id);
    if (!ImGui::IsPopupOpen(popupId, ImGuiPopupFlags_None)) return false;
    const float s = ImGui::GetIO().FontGlobalScale;
    ImGui::SetNextWindowSizeConstraints(ImVec2(T::MenuMinWidth * s, 0.0f), ImVec2(T::MenuMaxWidth * s, FLT_MAX));
    pushMenuStyle();
    if (!ImGui::BeginPopupEx(popupId, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar |
                                          ImGuiWindowFlags_NoSavedSettings)) {
        popMenuStyle();
        return false;
    }
    ImVec2 at = ImGui::GetIO().MousePos;
    bool upward = false;
    bool byKeys = false;
    for (const ContextMenuAnchor& anchor : gContextAnchors) {
        if (anchor.id == popupId) {
            at = anchor.at;
            upward = anchor.upward;
            byKeys = anchor.byKeys;
        }
    }
    // A menu opened with the mouse starts without the keys' focus showing;
    // one opened with the keys shows it on its first row
    if (ImGui::IsWindowAppearing()) ImGui::SetNavCursorVisible(byKeys);
    ImVec2 boundsMin;
    ImVec2 boundsMax;
    if (gPopupBoundsFrame >= ImGui::GetFrameCount() - 1) {
        boundsMin = gPopupBoundsMin;
        boundsMax = gPopupBoundsMax;
    } else {
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        boundsMin = viewport->WorkPos;
        boundsMax = ImVec2(viewport->WorkPos.x + viewport->WorkSize.x, viewport->WorkPos.y + viewport->WorkSize.y);
    }
    const ImVec2 size = ImGui::GetWindowSize();
    const float offset = 2.0f * s;
    ImVec2 pos(at.x + offset, upward ? at.y - offset - size.y : at.y + offset);
    if (pos.x + size.x > boundsMax.x - 8.0f * s) pos.x = at.x - offset - size.x;
    if (!upward && pos.y + size.y > boundsMax.y) pos.y = at.y - offset - size.y;
    pos.x = std::max(pos.x, boundsMin.x);
    pos.y = std::max(pos.y, boundsMin.y);
    ImGui::SetWindowPos(pos);
    if (gContextDrawing.depth == 0) {
        gContextDrawing.rootLevel = ImGui::GetCurrentContext()->BeginPopupStack.Size - 1;
    }
    ++gContextDrawing.depth;
    return true;
}

void EndContextMenu() {
    EndMenuPopup();
    if (--gContextDrawing.depth <= 0) {
        gContextDrawing.depth = 0;
        gContextDrawing.rootLevel = -1;
    }
}

bool ContextMenuHeld(const char* id) {
    return ImGui::IsPopupOpen(contextMenuId(id), ImGuiPopupFlags_None);
}

void CloseContextMenu(const char* id) {
    const ImGuiID popupId = contextMenuId(id);
    ImGuiContext& g = *ImGui::GetCurrentContext();
    for (int i = 0; i < g.OpenPopupStack.Size; ++i) {
        if (g.OpenPopupStack[i].PopupId == popupId) {
            ImGui::ClosePopupToLevel(i, false);
            return;
        }
    }
}

void SetPopupBounds(ImVec2 min, ImVec2 max) {
    gPopupBoundsMin = min;
    gPopupBoundsMax = max;
    gPopupBoundsFrame = ImGui::GetFrameCount();
}

namespace {

constexpr float kGlyphGap = 4.0f;

// Where a row of glyph cells is drawn: in a menu (cells on the menu's own
// fill, the name under the menu) or on a page (each cell on Surface2, the
// name under the row)
struct GlyphCells {
    float cell = 0.0f;
    float rowHeight = 0.0f;   // the cells are centred in it
    float inset = 0.0f;       // from the left edge to the first cell
    bool inMenu = false;
    int current = -1;
    const bool* enabled = nullptr;
    int perLine = 0;          // cells on a line before the next starts; 0: one line
    bool disabled = false;    // every cell greyed and out of the tab order
};

// What the last page glyph row wrote under itself, for tests
int gGlyphNamed = -1;
bool gGlyphNamedChosen = false;

struct GlyphCellsResult {
    int clicked = -1;
    int shown = -1;       // hovered or focused, whose name shows
    int keyed = -1;       // the cell the keys moved the choice to
    ImVec2 shownMin;
};

bool glyphUsable(const bool* enabled, int i) {
    return !enabled || enabled[i];
}

GlyphCellsResult glyphCells(const char* id, GlyphFn draw, int count,
                            [[maybe_unused]] const char* const names[], const GlyphCells& layout) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const float cell = layout.cell;
    const float gap = kGlyphGap * s;
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const int perLine = layout.perLine > 0 ? std::min(layout.perLine, count) : count;
    const int lines = (count + perLine - 1) / perLine;
    const auto usable = [&](int i) { return !layout.disabled && glyphUsable(layout.enabled, i); };
    GlyphCellsResult result;
    ImGui::PushID(id);

    // Which cell has the keys, before drawing, so a key can move the choice
    // and the focus with it in the same frame
    int focusedCell = -1;
    ImGuiContext& g = *ImGui::GetCurrentContext();
    if (!layout.inMenu && g.NavWindow == ImGui::GetCurrentWindow()) {
        for (int i = 0; i < count; ++i) {
            ImGui::PushID(i);
            if (ImGui::GetID("##cell") == g.NavId) focusedCell = i;
            ImGui::PopID();
        }
    }
    int moveTo = -1;
    if (focusedCell >= 0) {
        const auto step = [&](int from, int dir) {
            for (int i = from + dir; i >= 0 && i < count; i += dir) {
                if (usable(i)) return i;
            }
            return from;
        };
        // A line up or down: the cell above or below, else the nearest usable one past it
        const auto lineStep = [&](int from, int dir) {
            const int to = from + dir * perLine;
            if (to < 0 || to >= count) return from;
            if (usable(to)) return to;
            const int next = step(to, dir > 0 ? 1 : -1);
            return next != to ? next : from;
        };
        int target = -1;
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) target = step(focusedCell, -1);
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) target = step(focusedCell, 1);
        if (lines > 1 && ImGui::IsKeyPressed(ImGuiKey_UpArrow)) target = lineStep(focusedCell, -1);
        if (lines > 1 && ImGui::IsKeyPressed(ImGuiKey_DownArrow)) target = lineStep(focusedCell, 1);
        if (ImGui::IsKeyPressed(ImGuiKey_Home, false)) target = step(-1, 1);
        if (ImGui::IsKeyPressed(ImGuiKey_End, false)) target = step(count, -1);
        if (target >= 0 && target < count) {
            moveTo = target;
            result.keyed = target;
        }
    }

    ImDrawList* list = ImGui::GetWindowDrawList();
    for (int i = 0; i < count; ++i) {
        const int column = i % perLine;
        const int line = i / perLine;
        const ImVec2 min(start.x + layout.inset + static_cast<float>(column) * (cell + gap),
                         start.y + static_cast<float>(line) * (layout.rowHeight + gap) + (layout.rowHeight - cell) * 0.5f);
        const ImVec2 max(min.x + cell, min.y + cell);
        const bool cellUsable = usable(i);
        ImGui::SetCursorScreenPos(min);
        ImGui::PushID(i);
        if (i == moveTo) ImGui::SetKeyboardFocusHere();
        ImGui::BeginDisabled(!cellUsable);
        if (ImGui::InvisibleButton("##cell", ImVec2(cell, cell), ImGuiButtonFlags_EnableNav) && cellUsable) {
            result.clicked = i;
        }
        ImGui::EndDisabled();
        // The keys start on the first cell of a menu's first glyph row
        if (layout.inMenu && i == 0 && ImGui::IsWindowAppearing()) {
            const ImGuiID window = ImGui::GetCurrentWindow()->ID;
            if (gGlyphDefaultWindow != window || gGlyphDefaultFrame != ImGui::GetFrameCount()) {
                ImGui::SetItemDefaultFocus();
                gGlyphDefaultWindow = window;
                gGlyphDefaultFrame = ImGui::GetFrameCount();
            }
        }
#if AWOWLAB_UI_CAPTURE
        if (names) imgui_item_log::labelLastItem(names[i]);
#endif
        const bool hovered = cellUsable && ImGui::IsItemHovered();
        const bool focused = detail::ItemShowsFocus();
        if (i == focusedCell) {
            // Left/Right move the choice here, not the focus to another item
            for (ImGuiKey key : {ImGuiKey_LeftArrow, ImGuiKey_RightArrow, ImGuiKey_Home, ImGuiKey_End}) {
                ImGui::SetKeyOwner(key, ImGui::GetItemID());
            }
        }
        if (layout.inMenu && focused) gGlyphCellFocusFrame = ImGui::GetFrameCount();
        if (!layout.inMenu) list->AddRectFilled(min, max, U32(hovered ? T::Surface3 : T::Surface2), 4.0f * s);
        else if (hovered) list->AddRectFilled(min, max, U32(T::Surface3), 4.0f * s);
        if (i == layout.current) list->AddRect(min, max, U32(T::TextPrimary), 4.0f * s, 0, 1.5f * s);
        if (focused) cellFocusRing(min, max);
        if (draw) {
            const ImVec4 colour = !cellUsable ? T::TextDisabled
                                : (hovered || focused || (!layout.inMenu && i == layout.current)) ? T::TextPrimary
                                : T::TextSecondary;
            draw(list, ImVec2((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f), cell * 18.0f / T::GlyphCell, i,
                 U32(colour));
        }
        if ((hovered || focused) && (result.shown < 0 || hovered)) {
            result.shown = i;
            result.shownMin = min;
        }
        ImGui::PopID();
    }
    const float cellsW = static_cast<float>(perLine) * cell + static_cast<float>(std::max(perLine - 1, 0)) * gap;
    ImGui::SetCursorScreenPos(start);
    ImGui::Dummy(ImVec2(layout.inset * 2.0f + cellsW,
                        static_cast<float>(lines) * layout.rowHeight + static_cast<float>(lines - 1) * gap));
    ImGui::PopID();
    return result;
}

}  // namespace

int MenuGlyphRow(const char* id, GlyphFn draw, int count, const char* const names[], int current) {
    const float s = ImGui::GetIO().FontGlobalScale;
    GlyphCells layout;
    layout.cell = T::GlyphCell * s;
    layout.rowHeight = 36.0f * s;
    layout.inset = 4.0f * s;
    layout.inMenu = true;
    layout.current = current;
    const float menuBottom = ImGui::GetWindowPos().y + ImGui::GetWindowSize().y;
    const GlyphCellsResult result = glyphCells(id, draw, count, names, layout);
    // The name under the menu, lined up with the cell, so it never covers
    // the row below
    if (result.shown >= 0 && names && names[result.shown]) {
        tooltipAt(ImVec2(result.shownMin.x, menuBottom + 4.0f * s), names[result.shown]);
    }
    if (result.clicked >= 0 && inContextMenu()) closeContextMenus();
    return result.clicked;
}

float GlyphRowWidth(int count, float cell) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const float side = (cell > 0.0f ? cell : T::GlyphCell) * s;
    return static_cast<float>(count) * side + static_cast<float>(std::max(count - 1, 0)) * kGlyphGap * s;
}

float GlyphRowHeight(float cell) {
    const float s = ImGui::GetIO().FontGlobalScale;
    return (cell > 0.0f ? cell : T::GlyphCell) * s + 4.0f * s + LineHeight(TextRole::Caption);
}

bool GlyphRow(const char* id, GlyphFn draw, int count, const char* const names[], int* current, float cell,
              const bool* enabled) {
    GlyphRowSpec spec;
    spec.cell = cell;
    spec.enabled = enabled;
    return GlyphRow(id, draw, count, names, current, spec);
}

int GlyphRowPerLine(const GlyphRowSpec& spec, int count) {
    if (count <= 0) return 1;
    if (spec.wrapWidth <= 0.0f) return count;
    const float s = ImGui::GetIO().FontGlobalScale;
    const float side = (spec.cell > 0.0f ? spec.cell : T::GlyphCell) * s;
    const float gap = kGlyphGap * s;
    const int fit = static_cast<int>(std::floor((spec.wrapWidth + gap + 0.5f) / (side + gap)));
    return std::clamp(fit, 1, count);
}

float GlyphRowHeight(const GlyphRowSpec& spec, int count) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const float side = (spec.cell > 0.0f ? spec.cell : T::GlyphCell) * s;
    const int perLine = GlyphRowPerLine(spec, count);
    const int lines = std::max(1, (count + perLine - 1) / perLine);
    const float cells = static_cast<float>(lines) * side + static_cast<float>(lines - 1) * kGlyphGap * s;
    return spec.showNames ? cells + 4.0f * s + LineHeight(TextRole::Caption) : cells;
}

bool GlyphRow(const char* id, GlyphFn draw, int count, const char* const names[], int* current,
              const GlyphRowSpec& spec) {
    if (!current || count <= 0) return false;
    const float s = ImGui::GetIO().FontGlobalScale;
    GlyphCells layout;
    layout.cell = (spec.cell > 0.0f ? spec.cell : T::GlyphCell) * s;
    layout.rowHeight = layout.cell;
    layout.current = *current;
    layout.enabled = spec.enabled;
    layout.perLine = GlyphRowPerLine(spec, count);
    layout.disabled = spec.disabled;
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const GlyphCellsResult result = glyphCells(id, draw, count, names, layout);
    const int perLine = layout.perLine;
    const int lines = (count + perLine - 1) / perLine;
    const float rowW = GlyphRowWidth(perLine, spec.cell);
    const float height = GlyphRowHeight(spec, count);

    // The name of the cell under the mouse or the keys under the row, else
    // the chosen one's when asked; kept inside the row's width
    gGlyphNamed = -1;
    gGlyphNamedChosen = false;
    if (spec.showNames && names) {
        int named = result.shown;
        float atX = result.shownMin.x;
        ImVec4 colour = T::TextSecondary;
        if (named < 0 && spec.nameCurrent && *current >= 0 && *current < count) {
            named = *current;
            atX = start.x + static_cast<float>(named % perLine) * (layout.cell + kGlyphGap * s);
            colour = spec.disabled ? T::TextDisabled : T::TextMuted;
            gGlyphNamedChosen = true;
        }
        if (named >= 0 && names[named]) {
            const float nameY = start.y + static_cast<float>(lines) * layout.cell +
                                static_cast<float>(lines - 1) * kGlyphGap * s + 4.0f * s;
            const float textW = TextWidth(TextRole::Caption, names[named]);
            const float x = std::max(start.x, std::min(atX, start.x + rowW - textW));
            TextAt(ImVec2(x, nameY), TextRole::Caption, names[named], 0.0f, colour);
            gGlyphNamed = named;
        }
    }
    ImGui::SetCursorScreenPos(start);
    ImGui::Dummy(ImVec2(rowW, height));
    if (spec.disabled) return false;
    const int picked = result.keyed >= 0 ? result.keyed : result.clicked;
    if (picked < 0 || picked == *current) return false;
    *current = picked;
    return true;
}

namespace detail {

int GlyphRowNamed(bool* chosenOnly) {
    if (chosenOnly) *chosenOnly = gGlyphNamedChosen;
    return gGlyphNamed;
}

}  // namespace detail

void MarkerGlyphFn(ImDrawList* draw, ImVec2 centre, float size, int kind, ImU32) {
    icons::MarkerGlyph(draw, centre, size, static_cast<T::MarkerKind>(kind));
}

void ShapeGlyphFn(ImDrawList* draw, ImVec2 centre, float size, int kind, ImU32 colour) {
    icons::ShapeGlyph(draw, centre, size * 20.0f / 18.0f, static_cast<icons::ShapeKind>(kind), colour);
}

void ActorShapeGlyphFn(ImDrawList* draw, ImVec2 centre, float size, int kind, ImU32 colour) {
    icons::ActorShapeGlyph(draw, centre, size, kind, colour);
}

void HeldOutline(ImVec2 min, ImVec2 max, float outset) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const float o = outset * s;
    ImGui::GetWindowDrawList()->AddRect(ImVec2(min.x - o, min.y - o), ImVec2(max.x + o, max.y + o),
                                        U32(T::TextPrimary), 3.0f * s, 0, 1.5f * s);
}

void HeldRing(ImVec2 centre, float radius) {
    const float s = ImGui::GetIO().FontGlobalScale;
    ImGui::GetForegroundDrawList()->AddCircle(centre, radius * s, Exact(T::TextPrimary), 0, 1.5f * s);
}

void SpotMark(ImVec2 centre) {
    const float s = ImGui::GetIO().FontGlobalScale;
    ImDrawList* draw = ImGui::GetForegroundDrawList();
    draw->AddCircle(centre, 9.0f * s, Exact(ImVec4(0.0f, 0.0f, 0.0f, 0.55f)), 0, 3.5f * s);
    draw->AddCircle(centre, 9.0f * s, Exact(T::TextPrimary), 0, 1.5f * s);
    draw->AddCircleFilled(centre, 2.0f * s, Exact(T::TextPrimary));
}

ConfirmResult MenuConfirm(const char* id, const char* message, const char* confirmLabel, const char* cancelLabel) {
    const float width = std::max(ImGui::GetContentRegionAvail().x, 1.0f);
    const ConfirmResult answer = InlineConfirm(id, message, confirmLabel, cancelLabel, width, 0.0f);
    if (answer == ConfirmResult::Confirmed && inContextMenu()) closeContextMenus();
    return answer;
}

namespace {

constexpr float kMenuButtonHeight = 26.0f;
constexpr float kMenuButtonPad = 8.0f;
constexpr float kMenuButtonChevron = 12.0f;
constexpr float kMenuButtonChevronGap = 6.0f;

float menuButtonChrome() {
    return kMenuButtonPad * 2.0f + kMenuButtonChevronGap + kMenuButtonChevron;
}

}  // namespace

float MenuButtonWidth(const char* label, TextRole role, float maxWidth) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const float chrome = menuButtonChrome() * s;
    const float labelW = std::min(TextWidth(role, label ? label : ""), std::max(maxWidth - chrome, 1.0f));
    return labelW + chrome;
}

bool MenuButton(const char* id, const char* label, TextRole role, float maxWidth) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const char* text = label ? label : "";
    const float chrome = menuButtonChrome() * s;
    const float room = std::max(maxWidth - chrome, 1.0f);
    const float textW = TextWidth(role, text);
    const bool cut = textW > room;
    const ImVec2 size(std::min(textW, room) + chrome, kMenuButtonHeight * s);
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const ImVec2 max(min.x + size.x, min.y + size.y);

    if (ImGui::InvisibleButton(id, size, ImGuiButtonFlags_EnableNav)) ImGui::OpenPopup(id);
#if AWOWLAB_UI_CAPTURE
    imgui_item_log::labelLastItem(text);
#endif
    const bool open = ImGui::IsPopupOpen(id);
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (open) {
        draw->AddRectFilled(min, max, U32(T::Surface3), kRadiusTight * s);
    } else if (hovered) {
        draw->AddRectFilled(min, max, U32(T::Surface2), kRadiusTight * s);
    }
    const bool strong = role == TextRole::Label;
    const ImVec4 colour = strong || hovered || open ? T::TextPrimary : T::TextSecondary;
    const float midY = (min.y + max.y) * 0.5f;
    const float x = min.x + kMenuButtonPad * s;
    TextAt(ImVec2(x, midY - LineHeight(role) * 0.5f), role, text, room, colour);
    const float chevron = kMenuButtonChevron * s;
    icons::ChevronDown(draw, ImVec2(x + std::min(textW, room) + kMenuButtonChevronGap * s, midY - chevron * 0.5f),
                       chevron, U32(colour));
    if (cut && hovered && !open) ShowTooltip(text);
    if (detail::ItemShowsFocus()) detail::FocusRing(min, max, kRadiusTight * s);
    return open;
}

bool IconButton(const char* id, IconFn icon, const char* tooltip, bool active) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const float side = T::ControlHeight * s;
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const ImVec2 max(min.x + side, min.y + side);
    const bool clicked = ImGui::InvisibleButton(id, ImVec2(side, side), ImGuiButtonFlags_EnableNav);
    const bool disabled = itemDisabled();
    const bool hovered = ImGui::IsItemHovered() && !disabled;
    const bool held = ImGui::IsItemActive();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (active || held) {
        draw->AddRectFilled(min, max, U32(T::Surface3), kRadiusTight * s);
    } else if (hovered) {
        draw->AddRectFilled(min, max, U32(T::Surface2), kRadiusTight * s);
    }
    const float glyph = 16.0f * s;
    const ImVec4 colour = disabled ? T::TextDisabled : (hovered || active ? T::TextPrimary : T::TextSecondary);
    if (icon) icon(draw, ImVec2(min.x + (side - glyph) * 0.5f, min.y + (side - glyph) * 0.5f), glyph, Exact(colour));
    if (tooltip && !active && !disabled) ItemTooltip(tooltip);
    if (detail::ItemShowsFocus()) detail::FocusRing(min, max, kRadiusTight * s);
    return clicked && !disabled;
}

bool CopyButton(const char* id, const char* tooltip, const char* copiedTooltip, bool enabled) {
    constexpr float kShowCheckSeconds = 2.0f;
    const float s = ImGui::GetIO().FontGlobalScale;
    const float side = T::ControlHeight * s;
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const ImVec2 max(min.x + side, min.y + side);
    if (!enabled) ImGui::BeginDisabled();
    const bool clicked = ImGui::InvisibleButton(id, ImVec2(side, side), ImGuiButtonFlags_EnableNav);
    if (!enabled) ImGui::EndDisabled();
    const ImGuiID key = ImGui::GetItemID();
    ImGuiStorage* storage = ImGui::GetStateStorage();
    const float now = static_cast<float>(ImGui::GetTime());
    if (clicked && enabled) storage->SetFloat(key, now);
    const float copiedAt = storage->GetFloat(key, -1000.0f);
    const bool copied = enabled && now - copiedAt < kShowCheckSeconds;
    if (copied) KeepAnimating();
    const bool hovered = enabled && ImGui::IsItemHovered();
    const bool held = enabled && ImGui::IsItemActive();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (held) {
        draw->AddRectFilled(min, max, U32(T::Surface3), kRadiusTight * s);
    } else if (hovered) {
        draw->AddRectFilled(min, max, U32(T::Surface2), kRadiusTight * s);
    }
    const float glyph = 16.0f * s;
    const ImVec2 at(min.x + (side - glyph) * 0.5f, min.y + (side - glyph) * 0.5f);
    if (copied) {
        icons::Check(draw, at, glyph, Exact(T::Success));
    } else {
        icons::Copy(draw, at, glyph, Exact(!enabled ? T::TextDisabled : hovered ? T::TextPrimary : T::TextSecondary));
    }
    if (hovered) ShowTooltip(copied && copiedTooltip ? copiedTooltip : tooltip);
    if (enabled && detail::ItemShowsFocus()) detail::FocusRing(min, max, kRadiusTight * s);
    return clicked && enabled;
}


namespace {

// The list a filter control opens under itself: "any" first, then the
// items, the current one ticked. Items may carry their own colours.
bool filterPopup(const char* anyLabel, int* current, const char* const items[], int count, const bool* enabled,
                 const ImVec4* itemColours) {
    bool changed = false;
    if (BeginMenuPopup("##filter_popup", MenuAlign::Left)) {
        for (int i = anyLabel ? -1 : 0; i < count; ++i) {
            const char* item = i < 0 ? anyLabel : (items[i] ? items[i] : "");
            const bool usable = i < 0 || !enabled || enabled[i];
            const bool selected = i == *current;
            ImGui::PushID(i);
            const ImVec4* colour = usable && i >= 0 && itemColours ? &itemColours[i] : nullptr;
            if (MenuItem(item, nullptr, usable, nullptr, MenuItemStyle::Normal, selected, colour) && !selected) {
                *current = i;
                changed = true;
            }
            if (selected) ImGui::SetItemDefaultFocus();
            ImGui::PopID();
        }
        EndMenuPopup();
    }
    return changed;
}

}  // namespace

bool TextMenu(const char* id, const char* placeholder, const char* anyLabel, int* current,
              const char* const items[], int count, const bool* enabled, const ImVec4* itemColours) {
    if (!current || !items) return false;
    if (*current >= count) *current = -1;

    ImGui::PushID(id);
    const float s = ImGui::GetIO().FontGlobalScale;
    const bool set = *current >= 0;
    const char* label = set && items[*current] ? items[*current] : (placeholder ? placeholder : "");
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const ImVec2 size(TextMenuWidth(label), T::ControlHeight * s);
    const ImVec2 max(min.x + size.x, min.y + size.y);

    if (ImGui::InvisibleButton("##text_menu", size, ImGuiButtonFlags_EnableNav)) ImGui::OpenPopup("##filter_popup");
#if AWOWLAB_UI_CAPTURE
    imgui_item_log::labelLastItem(label);
#endif
    const bool open = ImGui::IsPopupOpen("##filter_popup");
    const bool hovered = ImGui::IsItemHovered();

    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (hovered || open) draw->AddRectFilled(min, max, U32(T::Surface2), kRadiusTight * s);
    ImVec4 colour = set ? T::TextPrimary : T::TextSecondary;
    if (set && itemColours) colour = itemColours[*current];
    if (hovered && !set) colour = T::TextPrimary;
    const float midY = (min.y + max.y) * 0.5f;
    const ImVec2 textSize = ImGui::CalcTextSize(label);
    draw->AddText(ImVec2(min.x + 10.0f * s, midY - textSize.y * 0.5f), U32(colour), label);
    const float chevron = 14.0f * s;
    icons::ChevronDown(draw, ImVec2(max.x - 6.0f * s - chevron, midY - chevron * 0.5f), chevron,
                       U32(set ? T::TextPrimary : T::TextMuted));
    if (detail::ItemShowsFocus()) detail::FocusRing(min, max, kRadiusTight * s);

    const bool changed = filterPopup(anyLabel, current, items, count, enabled, itemColours);
    ImGui::PopID();
    return changed;
}

float TextMenuWidth(const char* label) {
    const float s = ImGui::GetIO().FontGlobalScale;
    return ImGui::CalcTextSize(label ? label : "").x + (10.0f + 8.0f + 14.0f + 6.0f) * s;
}

bool CountTabs(const char* id, const char* const labels[], const char* const counts[], int count, int* active,
               const bool* enabled, float ruleWidth) {
    if (!labels || !active || count <= 0) return false;
    ImGui::PushID(id);
    const float s = ImGui::GetIO().FontGlobalScale;
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const float height = CountTabsHeight();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (ruleWidth > 0.0f) {
        draw->AddLine(ImVec2(start.x, start.y + height - 0.5f), ImVec2(start.x + ruleWidth, start.y + height - 0.5f),
                      U32(T::BorderSubtle));
    }
    float x = start.x;
    bool changed = false;
    for (int i = 0; i < count; ++i) {
        const char* label = labels[i] ? labels[i] : "";
        const char* number = counts ? counts[i] : nullptr;
        const float labelW = TextWidth(TextRole::Subheading, label);
        const float numberW = number ? 6.0f * s + TextWidth(TextRole::NumberSmall, number) : 0.0f;
        const ImVec2 min(x, start.y);
        const ImVec2 size(labelW + numberW, height);
        const bool usable = !enabled || enabled[i];
        const bool on = *active == i;

        ImGui::PushID(i);
        ImGui::SetCursorScreenPos(min);
        ImGui::BeginDisabled(!usable);
        if (ImGui::InvisibleButton("##tab", size, ImGuiButtonFlags_EnableNav) && !on) {
            *active = i;
            changed = true;
        }
        ImGui::EndDisabled();
#if AWOWLAB_UI_CAPTURE
        imgui_item_log::labelLastItem(label);
#endif
        const bool hovered = usable && ImGui::IsItemHovered();
        const ImVec4 colour = !usable ? T::TextDisabled : (on || hovered) ? T::TextPrimary : T::TextSecondary;
        const float textY = min.y + (height - LineHeight(TextRole::Subheading)) * 0.5f;
        TextAt(ImVec2(min.x, textY), TextRole::Subheading, label, 0.0f, colour);
        if (number) {
            TextAt(ImVec2(min.x + labelW + 6.0f * s, min.y + (height - LineHeight(TextRole::NumberSmall)) * 0.5f),
                   TextRole::NumberSmall, number);
        }
        // The open tab's line sits on the rule under the row
        if (on) {
            draw->AddRectFilled(ImVec2(min.x, min.y + height - 2.0f * s), ImVec2(min.x + size.x, min.y + height),
                                U32(T::ControlOn));
        }
        if (detail::ItemShowsFocus()) {
            detail::FocusRing(min, ImVec2(min.x + size.x, min.y + height), kRadiusTight * s);
        }
        ImGui::PopID();
        x += size.x + 24.0f * s;
    }
    ImGui::SetCursorScreenPos(start);
    ImGui::Dummy(ImVec2(x - 24.0f * s - start.x, height));
    ImGui::PopID();
    return changed;
}

float CountTabsHeight() {
    return T::ControlHeight * ImGui::GetIO().FontGlobalScale + 8.0f * ImGui::GetIO().FontGlobalScale;
}

float CountTabsWidth(const char* const labels[], const char* const counts[], int count) {
    const float s = ImGui::GetIO().FontGlobalScale;
    float width = 0.0f;
    for (int i = 0; i < count; ++i) {
        width += TextWidth(TextRole::Subheading, labels[i] ? labels[i] : "");
        if (counts && counts[i]) width += 6.0f * s + TextWidth(TextRole::NumberSmall, counts[i]);
    }
    return width + 24.0f * s * static_cast<float>(std::max(count - 1, 0));
}

bool SearchField(const char* id, char* buf, size_t size, const char* hint, float width) {
    const float s = ImGui::GetIO().FontGlobalScale;
    ImGui::PushID(id);
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const float height = T::ControlHeight * s;
    ImGui::PushStyleColor(ImGuiCol_FrameBg, T::Surface0);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, T::Surface0);
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, T::Surface0);
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, T::TextMuted);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, kRadiusTight * s);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10.0f * s, (height - ImGui::GetTextLineHeight()) * 0.5f));
    ImGui::SetNextItemWidth(width);
    const bool changed = ImGui::InputTextWithHint("##search", hint, buf, size);
    const bool active = ImGui::IsItemActive();
    const bool hovered = ImGui::IsItemHovered();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(4);
#if AWOWLAB_UI_CAPTURE
    imgui_item_log::labelLastItem(hint);
#endif
    ImGui::GetWindowDrawList()->AddRect(min, ImVec2(min.x + width, min.y + height),
                                        U32(active ? T::TextMuted : (hovered ? T::TextMuted : T::BorderStrong)),
                                        kRadiusTight * s);
    ImGui::PopID();
    return changed;
}

bool PasteField(const char* id, char* buf, size_t size, const char* hint, float width) {
    const float s = ImGui::GetIO().FontGlobalScale;
    ImGui::PushID(id);
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const float height = T::ControlHeight * s;
    const ImVec2 max(min.x + width, min.y + height);
    ImDrawList* draw = ImGui::GetWindowDrawList();

    // A well cut into the bar, a link icon at its left
    ImGui::PushStyleColor(ImGuiCol_FrameBg, T::Surface0);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, T::Surface0);
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, T::Surface0);
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, T::TextMuted);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, kRadiusTight * s);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
    const float iconSize = 16.0f * s;
    const float textX = 34.0f * s;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                        ImVec2(textX, (height - ImGui::GetTextLineHeight()) * 0.5f));
    ImGui::SetNextItemWidth(width);
    const bool entered = ImGui::InputTextWithHint("##paste", hint, buf, size, ImGuiInputTextFlags_EnterReturnsTrue);
    const bool active = ImGui::IsItemActive();
    const bool edited = ImGui::IsItemEdited();
    const bool hovered = ImGui::IsItemHovered();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(4);
#if AWOWLAB_UI_CAPTURE
    imgui_item_log::labelLastItem(hint);
#endif
    // A link longer than the field scrolls; it goes behind the icon's place
    draw->AddRectFilled(min, ImVec2(min.x + textX - 2.0f * s, max.y), U32(T::Surface0), kRadiusTight * s,
                        ImDrawFlags_RoundCornersLeft);
    draw->AddRect(min, max, U32(active ? T::Accent : (hovered ? T::TextMuted : T::BorderStrong)), kRadiusTight * s);
    icons::Link(draw, ImVec2(min.x + 10.0f * s, min.y + (height - iconSize) * 0.5f), iconSize, U32(T::TextMuted));

    // A whole link pasted in counts as entered; typing waits for Enter
    const bool pasted = edited && ImGui::GetIO().KeyCtrl && ImGui::IsKeyDown(ImGuiKey_V);
    ImGui::PopID();
    return (entered || pasted) && buf[0] != '\0';
}

float WordTag(ImVec2 leftMiddle, const char* text) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const auto [x, midY] = leftMiddle;
    const float w = TextWidth(TextRole::Caption, text) + 12.0f * s, h = LineHeight(TextRole::Caption) + 4.0f * s;
    ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(x, midY - h * 0.5f), ImVec2(x + w, midY + h * 0.5f),
                                              U32(ImVec4(T::Accent.x, T::Accent.y, T::Accent.z, 0.16f)), kRadiusTight * s);
    TextAt(ImVec2(x + 6.0f * s, midY - LineHeight(TextRole::Caption) * 0.5f), TextRole::Caption, text, 0.0f, T::Accent);
    return w;
}

bool ActionRow(const char* id, const char* label, float width, bool enabled, const char* tooltip, bool selected,
               const char* figure, const char* tag) {
    const float s = ImGui::GetIO().FontGlobalScale;
    ImGui::PushID(id);
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const float height = 32.0f * s;
    const ImVec2 max(min.x + width, min.y + height);
    ImGui::BeginDisabled(!enabled);
    const bool clicked = ImGui::InvisibleButton("##action", ImVec2(width, height), ImGuiButtonFlags_EnableNav);
    ImGui::EndDisabled();
#if AWOWLAB_UI_CAPTURE
    imgui_item_log::labelLastItem(label);
#endif
    const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
    const bool held = ImGui::IsItemActive();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (selected) {
        draw->AddRectFilled(ImVec2(min.x - 8.0f * s, min.y), ImVec2(max.x + 8.0f * s, max.y), U32(T::Surface2));
        draw->AddRectFilled(ImVec2(min.x - 8.0f * s, min.y), ImVec2(min.x - 6.0f * s, max.y), U32(T::Accent));
    } else if (enabled && (hovered || held)) {
        // The band reaches past the column a little, like a menu's
        draw->AddRectFilled(ImVec2(min.x - 8.0f * s, min.y), ImVec2(max.x + 8.0f * s, max.y),
                            U32(held ? T::Surface2 : T::Surface1));
    }
    const float midY = min.y + height * 0.5f;
    TextAt(ImVec2(min.x, midY - LineHeight(TextRole::Body) * 0.5f), TextRole::Body, label, width - 20.0f * s,
           enabled ? T::TextPrimary : T::TextDisabled);
    if (tag && tag[0]) {
        WordTag(ImVec2(min.x + (std::min)(TextWidth(TextRole::Body, label), width - 20.0f * s) + 8.0f * s, midY), tag);
    }
    const float chevron = 14.0f * s;
    icons::ChevronRight(draw, ImVec2(max.x - chevron, midY - chevron * 0.5f), chevron, U32(T::TextMuted));
    if (figure && figure[0]) {
        const float w = TextWidth(TextRole::Number, figure);
        TextAt(ImVec2(max.x - chevron - 6.0f * s - w, midY - LineHeight(TextRole::Number) * 0.5f), TextRole::Number,
               figure, 0.0f, enabled ? T::TextSecondary : T::TextDisabled);
    }
    if (detail::ItemShowsFocus()) detail::FocusRing(min, max, kRadiusTight * s);
    if (tooltip && hovered) ItemTooltip(tooltip);
    ImGui::PopID();
    return clicked && enabled;
}

void MiniTableHeader(const MiniTableColumn* columns, int count, float height) {
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const float y = pos.y + (height - LineHeight(TextRole::Caption)) * 0.5f;
    float width = 0.0f;
    for (int i = 0; i < count; ++i) {
        const float w = TextWidth(TextRole::Caption, columns[i].label);
        TextAt(ImVec2(pos.x + columns[i].right - w, y), TextRole::Caption, columns[i].label);
        width = std::max(width, columns[i].right);
    }
    ImGui::Dummy(ImVec2(width, height));
}

void MiniTableRow(const char* label, const char* const values[], const MiniTableColumn* columns, int count,
                  bool active, float height) {
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    TextAt(ImVec2(pos.x, pos.y + (height - LineHeight(TextRole::Body)) * 0.5f), TextRole::Body, label, 0.0f,
           active ? T::TextSecondary : T::TextDisabled);
    const float y = pos.y + (height - LineHeight(TextRole::Number)) * 0.5f;
    float width = 0.0f;
    for (int i = 0; i < count; ++i) {
        const char* value = values[i] ? values[i] : "";
        const float w = TextWidth(TextRole::Number, value);
        TextAt(ImVec2(pos.x + columns[i].right - w, y), TextRole::Number, value, 0.0f,
               active ? T::TextPrimary : T::TextDisabled);
        width = std::max(width, columns[i].right);
    }
    ImGui::Dummy(ImVec2(width, height));
}

void Sparkline(ImVec2 min, ImVec2 max, const float* values, int count, float top, ImVec4 colour, float guide) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(min, max, U32(T::InsetFill), 4.0f * ImGui::GetIO().FontGlobalScale);
    if (top <= 0.0f) return;
    const float height = max.y - min.y;
    const auto yOf = [&](float value) { return max.y - std::clamp(value / top, 0.0f, 1.0f) * height; };
    if (guide > 0.0f && guide < top) {
        draw->AddLine(ImVec2(min.x, yOf(guide)), ImVec2(max.x, yOf(guide)), U32(T::BorderStrong));
    }
    if (count < 2) return;
    const float step = (max.x - min.x) / static_cast<float>(count - 1);
    ImVec2 previous(min.x, yOf(values[0]));
    for (int i = 1; i < count; ++i) {
        const ImVec2 point(min.x + step * static_cast<float>(i), yOf(values[i]));
        draw->AddLine(previous, point, U32(colour), 1.0f);
        previous = point;
    }
}

bool PickBar(const char* purpose, const char* instruction, const char* cancelLabel, float width, float height) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const ImVec2 max(min.x + width, min.y + height);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(min, max, U32(T::Surface1));
    draw->AddRectFilled(min, ImVec2(min.x + 2.0f * s, max.y), U32(T::Accent));

    const float midY = min.y + height * 0.5f;
    float x = min.x + 12.0f * s;
    TextAt(ImVec2(x, midY - LineHeight(TextRole::Subheading) * 0.5f), TextRole::Subheading, purpose);
    x += TextWidth(TextRole::Subheading, purpose) + 8.0f * s;

    // Cancel at the right, with the key that does the same before it
    const float cancelW = ButtonWidth(cancelLabel, ButtonSize::Md, false, false, ButtonVariant::Ghost);
    const float cancelX = max.x - 8.0f * s - cancelW;
    ImGui::SetCursorScreenPos(ImVec2(cancelX, midY - T::ControlHeight * s * 0.5f));
    const bool cancelled = Button(cancelLabel, ButtonVariant::Ghost);
    const float keyH = LineHeight(TextRole::Subheading) + 4.0f;
    const float keyW = TextWidth(TextRole::NumberSmall, "Esc") + 10.0f * s;
    ImGui::SetCursorScreenPos(ImVec2(cancelX - 4.0f * s - keyW, midY - keyH * 0.5f));
    Keycap("Esc");

    TextAt(ImVec2(x, midY - LineHeight(TextRole::Secondary) * 0.5f), TextRole::Secondary, instruction,
           cancelX - keyW - 16.0f * s - x);
    ImGui::SetCursorScreenPos(ImVec2(min.x, max.y));
    return cancelled;
}

void SectionCaption(const char* label, const char* state, ImVec4 stateColour, float width) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const float height = LineHeight(TextRole::Caption);
    TextAt(pos, TextRole::Caption, label);
    float ruleRight = pos.x + width;
    if (state && state[0]) {
        const float w = TextWidth(TextRole::Caption, state);
        TextAt(ImVec2(pos.x + width - w, pos.y), TextRole::Caption, state, 0.0f, stateColour);
        ruleRight -= w + 10.0f * s;
    }
    const float ruleLeft = pos.x + TextWidth(TextRole::Caption, label) + 10.0f * s;
    if (ruleRight > ruleLeft) {
        const float midY = pos.y + height * 0.5f;
        ImGui::GetWindowDrawList()->AddLine(ImVec2(ruleLeft, midY), ImVec2(ruleRight, midY), U32(T::Divider));
    }
    ImGui::Dummy(ImVec2(width, height));
}

void FormSection(const char* label, float width) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const float textH = LineHeight(TextRole::Heading);
    TextAt(pos, TextRole::Heading, label);
    const float ruleY = pos.y + textH + 8.0f * s;
    ImGui::GetWindowDrawList()->AddLine(ImVec2(pos.x, ruleY), ImVec2(pos.x + width, ruleY), U32(T::BorderSubtle));
    ImGui::Dummy(ImVec2(width, ruleY - pos.y + 1.0f));
}

bool TabBar(const char* id, int* current, const char* const items[], int count) {
    if (!current || !items || count <= 0) return false;

    ImGui::PushID(id);

    const float h = T::TabHeight;
    const float availWidth = ImGui::GetContentRegionAvail().x;
    const float segW = availWidth / static_cast<float>(count);

    const ImVec2 stripMin = ImGui::GetCursorScreenPos();

    // Reserve the strip with a Dummy rather than an InvisibleButton. A button
    // covering the whole strip would be registered first and take every click
    // from the per-segment buttons below.
    ImGui::Dummy(ImVec2(availWidth, h));
    ImGui::SetCursorScreenPos(stripMin);

    ImDrawList* draw = ImGui::GetWindowDrawList();
    bool changed = false;

    for (int i = 0; i < count; ++i) {
        ImGui::PushID(i);
        const ImVec2 segMin = ImVec2(stripMin.x + segW * i, stripMin.y);
        const ImVec2 segMax = ImVec2(segMin.x + segW, segMin.y + h);
        const bool isActive = (i == *current);

        ImGui::SetCursorScreenPos(segMin);
        const bool clicked = ImGui::InvisibleButton("##seg", ImVec2(segW, h), kPressOnClickOrKey);
#if AWOWLAB_UI_CAPTURE
        imgui_item_log::labelLastItem(items[i]);
#endif
        const bool hovered = ImGui::IsItemHovered();
        const bool focused = detail::ItemShowsFocus();

        if (clicked && !isActive) {
            *current = i;
            changed = true;
        }

        ImVec4 fill;
        if (isActive)      fill = T::Surface2;
        else if (hovered)  fill = T::Surface3;
        else               fill = T::Surface1;
        draw->AddRectFilled(segMin, segMax, U32(fill));

        if (isActive) {
            const float ulH = 2.0f;
            draw->AddRectFilled(
                ImVec2(segMin.x, segMax.y - ulH),
                segMax,
                U32(T::ControlOn));
        }

        const char* item = items[i] ? items[i] : "";
        const ImVec2 lsz = ImGui::CalcTextSize(item);
        const ImU32 textCol = isActive ? U32(T::TextPrimary) : U32(T::TextSecondary);
        const ImVec2 textPos = ImVec2(
            segMin.x + (segW - lsz.x) * 0.5f,
            segMin.y + (h - lsz.y) * 0.5f);
        draw->AddText(textPos, textCol, item);
        if (focused) detail::FocusRing(segMin, segMax, 0.0f);

        ImGui::PopID();
    }

    ImGui::SetCursorScreenPos(ImVec2(stripMin.x, stripMin.y + h));

    ImGui::PopID();
    return changed;
}

// Open state lives in ImGui's window state storage, keyed under the
// section's label, the same way the built-in CollapsingHeader stores it.
bool BeginSection(const char* label, bool defaultOpen) {
    ImGui::PushID(label);
    ImGuiStorage* storage = ImGui::GetStateStorage();
    ImGuiID stateId = ImGui::GetID("##section_open");
    bool open = storage->GetBool(stateId, defaultOpen);

    const float h = T::SectionHeaderHeight;
    const float availWidth = ImGui::GetContentRegionAvail().x;
    const ImVec2 rowMin = ImGui::GetCursorScreenPos();
    const ImVec2 rowMax = ImVec2(rowMin.x + availWidth, rowMin.y + h);

    const bool clicked = ImGui::InvisibleButton("##hdr", ImVec2(availWidth, h), kPressOnClickOrKey);
#if AWOWLAB_UI_CAPTURE
    imgui_item_log::labelLastItem(label);
#endif
    const bool hovered = ImGui::IsItemHovered();
    const bool focused = detail::ItemShowsFocus();

    if (clicked) {
        open = !open;
    }
    // Stored every frame, so EndSection sees this frame's state even for a
    // section that starts closed and has never been clicked
    storage->SetBool(stateId, open);

    ImDrawList* draw = ImGui::GetWindowDrawList();

    if (hovered) {
        ImVec4 fill = ImVec4(T::Surface2.x, T::Surface2.y, T::Surface2.z, 0.50f);
        draw->AddRectFilled(rowMin, rowMax, U32(fill));
    }

    const float chevPad = T::SpaceM;
    const ImVec2 chevCenter = ImVec2(rowMin.x + chevPad + 6.0f,
                                      rowMin.y + h * 0.5f);
    const float chevSize = 4.0f;
    drawChevron(draw, chevCenter, chevSize, open, U32(T::TextSecondary));

    if (theme::gFontMedium) ImGui::PushFont(theme::gFontMedium);
    const ImVec2 labelSize = ImGui::CalcTextSize(label);
    const ImVec2 textPos = ImVec2(
        rowMin.x + chevPad + 6.0f + chevSize + 8.0f,
        rowMin.y + (h - labelSize.y) * 0.5f);
    draw->AddText(textPos, U32(T::TextPrimary), label);
    if (theme::gFontMedium) ImGui::PopFont();

    draw->AddLine(
        ImVec2(rowMin.x, rowMax.y - 1.0f),
        ImVec2(rowMax.x, rowMax.y - 1.0f),
        U32(T::BorderSubtle),
        T::BorderThin);

    if (focused) {
        drawFocusOutline(draw, rowMin, rowMax, 0.0f);
    }

    if (open) {
        ImGui::Dummy(ImVec2(0.0f, T::SpaceXS));
        ImGui::Indent(chevPad);
    }

    return open;
}

void EndSection() {
    // BeginSection only indents when open, so read the same stored state
    // (still inside its PushID scope) to decide whether to unindent.
    ImGuiStorage* storage = ImGui::GetStateStorage();
    ImGuiID stateId = ImGui::GetID("##section_open");
    bool wasOpen = storage->GetBool(stateId, true);
    if (wasOpen) {
        ImGui::Unindent(T::SpaceM);
    }
    ImGui::Dummy(ImVec2(0.0f, T::SpaceS));
    ImGui::PopID();
}

void TextNumber(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    if (theme::gFontMono) ImGui::PushFont(theme::gFontMono);
    ImGui::TextV(fmt, args);
    if (theme::gFontMono) ImGui::PopFont();
    va_end(args);
}

void Spinner(const char* label, float radius) {
    const ImVec2 cursor = ImGui::GetCursorScreenPos();
    const float ringDiameter = radius * 2.0f;
    const float labelWidth = label && label[0]
        ? ImGui::CalcTextSize(label).x
        : 0.0f;
    const float gap = label && label[0] ? T::SpaceS : 0.0f;
    const float totalWidth = ringDiameter + gap + labelWidth;
    const float lineHeight = std::max(ringDiameter, ImGui::GetTextLineHeight());

    ImDrawList* draw = ImGui::GetWindowDrawList();

    // Driven by ImGui's clock, so it keeps turning while the parse thread
    // holds the ActorMap lock. A 3/4 arc over a faint full ring.
    const float t = static_cast<float>(ImGui::GetTime());
    KeepAnimating();
    constexpr int kSegments = 32;
    const ImVec2 center(cursor.x + radius, cursor.y + lineHeight * 0.5f);

    draw->AddCircle(center, radius,
                    U32(ImVec4(T::AccentSubtle.x, T::AccentSubtle.y,
                               T::AccentSubtle.z, 0.35f)),
                    kSegments, 2.0f);

    constexpr float kTurn = 6.28318f;
    const float phase = t * kTurn;  // One turn per second
    constexpr float kArcLen = 0.75f * kTurn;
    constexpr int kArcPoints = 24;
    draw->PathClear();
    for (int i = 0; i <= kArcPoints; ++i) {
        const float a = phase + (kArcLen * i / static_cast<float>(kArcPoints));
        draw->PathLineTo(ImVec2(center.x + std::cos(a) * radius,
                                center.y + std::sin(a) * radius));
    }
    draw->PathStroke(U32(T::Accent), 0, 2.0f);

    if (label && label[0]) {
        const ImVec2 textPos(cursor.x + ringDiameter + gap,
                             center.y - ImGui::GetTextLineHeight() * 0.5f);
        draw->AddText(textPos, U32(T::TextSecondary), label);
    }

    ImGui::Dummy(ImVec2(totalWidth, lineHeight));
}

bool EmptyState(const char* id,
                const char* glyph,
                const char* headline,
                const char* hint,
                const char* actionLabel) {
    ImGui::PushID(id);

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImDrawList* draw = ImGui::GetWindowDrawList();

    ImFont* font = ImGui::GetFont();
    const float glyphFontSize = ImGui::GetFontSize() * 2.4f;
    const ImVec2 glyphDim = font->CalcTextSizeA(glyphFontSize, 3.402823e38f, 0.0f, glyph);
    const ImVec2 headDim = ImGui::CalcTextSize(headline);
    const ImVec2 hintDim = hint ? ImGui::CalcTextSize(hint) : ImVec2(0, 0);

    float stackHeight = glyphDim.y + T::SpaceM + headDim.y;
    if (hint) stackHeight += T::SpaceS + hintDim.y;
    if (actionLabel) stackHeight += T::SpaceL + T::ControlHeight * textScale();

    // Slightly above centre in tall panels, a small top pad in short ones.
    const float topPad = std::max(T::SpaceL, (avail.y - stackHeight) * 0.4f);
    const float centerX = origin.x + avail.x * 0.5f;
    float y = origin.y + topPad;

    draw->AddText(font, glyphFontSize,
                  ImVec2(centerX - glyphDim.x * 0.5f, y),
                  U32(T::TextMuted), glyph);
    y += glyphDim.y + T::SpaceM;

    draw->AddText(ImVec2(centerX - headDim.x * 0.5f, y),
                  U32(T::TextSecondary), headline);
    y += headDim.y;

    if (hint) {
        y += T::SpaceS;
        draw->AddText(ImVec2(centerX - hintDim.x * 0.5f, y),
                      U32(T::TextMuted), hint);
        y += hintDim.y;
    }

    bool clicked = false;
    if (actionLabel) {
        y += T::SpaceL;
        const float buttonWidth = ButtonWidth(actionLabel);
        ImGui::SetCursorScreenPos(ImVec2(centerX - buttonWidth * 0.5f, y));
        clicked = Button(actionLabel, ButtonVariant::Secondary);
        y += T::ControlHeight * textScale();
    }

    ImGui::SetCursorScreenPos(origin);
    ImGui::Dummy(ImVec2(avail.x, (y - origin.y) + T::SpaceL));

    ImGui::PopID();
    return clicked;
}

}  // namespace awlui
