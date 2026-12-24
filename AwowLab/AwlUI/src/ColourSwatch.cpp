#include "AwlUI/Components.h"
#include "AwlUI/Fields.h"
#include "AwlUI/Format.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Text.h"
#include "AwlUI/Widgets.h"

#include <imgui_internal.h>
#if AWOWLAB_UI_CAPTURE
#include "Core/ImGuiItemLog.h"
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

// A colour as a swatch, and the panel that picks one: preset rows, saved
// slots, the picker and a hex field.
namespace awlui {

namespace T = theme;

namespace {

constexpr float kSwatchRadius = 4.0f;
constexpr float kPresetSwatch = 16.0f;
constexpr float kPresetGap = 4.0f;
constexpr float kPanelWidth = 260.0f;

ImU32 swatchColour(ImVec4 colour) {
    return ImGui::GetColorU32(colour);
}

// The hex field's text while it is typed in; one panel is open at a time
char gHexDraft[16];
ImGuiID gHexOwner = 0;

// Thin diagonal lines across a swatch, for a colour that is only the default
void hatch(ImDrawList* draw, ImVec2 min, ImVec2 max) {
    const float s = Scale();
    draw->PushClipRect(min, max, true);
    const float step = 4.0f * s;
    const ImU32 line = swatchColour(ImVec4(0.0f, 0.0f, 0.0f, 0.35f));
    for (float x = min.x - (max.y - min.y); x < max.x; x += step) {
        draw->AddLine(ImVec2(x, max.y), ImVec2(x + (max.y - min.y), min.y), line, 1.0f * s);
    }
    draw->PopClipRect();
}

// One preset or saved colour in the panel: true when clicked or taken with Enter
bool presetCell(const char* id, ImVec4 colour, bool empty, const char* tooltip, bool* rightClicked) {
    const float s = Scale();
    const float side = kPresetSwatch * s;
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const ImVec2 max(min.x + side, min.y + side);
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(side, side), ImGuiButtonFlags_EnableNav);
#if AWOWLAB_UI_CAPTURE
    if (tooltip) imgui_item_log::labelLastItem(tooltip);
#endif
    const bool hovered = ImGui::IsItemHovered();
    if (rightClicked) *rightClicked = hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (empty) {
        draw->AddRect(min, max, swatchColour(hovered ? T::TextSecondary : T::BorderStrong), 3.0f * s);
        const ImVec2 c((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f);
        const float arm = 3.0f * s;
        const ImU32 plus = swatchColour(hovered ? T::TextPrimary : T::TextMuted);
        draw->AddLine(ImVec2(c.x - arm, c.y), ImVec2(c.x + arm, c.y), plus, 1.0f * s);
        draw->AddLine(ImVec2(c.x, c.y - arm), ImVec2(c.x, c.y + arm), plus, 1.0f * s);
    } else {
        ImVec4 solid = colour;
        solid.w = 1.0f;
        draw->AddRectFilled(min, max, swatchColour(solid), 3.0f * s);
        draw->AddRect(min, max, swatchColour(hovered ? T::TextPrimary : T::BorderStrong), 3.0f * s, 0,
                      hovered ? 1.5f * s : 1.0f);
    }
    if (detail::ItemShowsFocus()) {
        ImGui::GetWindowDrawList()->AddRect(ImVec2(min.x - 2.0f * s, min.y - 2.0f * s),
                                            ImVec2(max.x + 2.0f * s, max.y + 2.0f * s), swatchColour(T::Accent),
                                            4.0f * s, 0, 2.0f * s);
    }
    if (tooltip && hovered) ShowTooltip(tooltip);
    return pressed && !empty;
}

// A row of cells that wraps at the panel's width; returns the one taken
int presetRow(const char* id, const ImVec4* colours, const char* const* names, int count, float width,
              ImVec4* slots, int slotCount, const char* slotTooltip, int* rightClickedSlot) {
    const float s = Scale();
    const float side = kPresetSwatch * s;
    const float gap = kPresetGap * s;
    const ImVec2 start = ImGui::GetCursorScreenPos();
    ImGui::PushID(id);
    int taken = -1;
    const int cells = slots ? slotCount : count;
    float x = start.x;
    float y = start.y;
    for (int i = 0; i < cells; ++i) {
        if (x > start.x && x + side > start.x + width) {
            x = start.x;
            y += side + gap;
        }
        ImGui::SetCursorScreenPos(ImVec2(x, y));
        ImGui::PushID(i);
        bool right = false;
        if (slots) {
            const bool empty = slots[i].w <= 0.0f;
            if (presetCell("##slot", slots[i], empty, empty ? slotTooltip : nullptr, &right)) taken = i;
            if (right && empty && rightClickedSlot) *rightClickedSlot = i;
        } else {
            if (presetCell("##preset", colours[i], false, names ? names[i] : nullptr, &right)) taken = i;
        }
        ImGui::PopID();
        x += side + gap;
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos(start);
    ImGui::Dummy(ImVec2(width, y + side - start.y));
    return taken;
}

}  // namespace

ColourSwatchResult ColourSwatch(const char* id, ImVec4* colour, const ColourSwatchSpec& spec) {
    ColourSwatchResult result;
    if (!colour) return result;
    const float s = Scale();
    const ImVec4 before = *colour;
    ImGui::PushID(id);
    const float side = T::SwatchSize * s;
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const ImVec2 max(min.x + side, min.y + side);

    bool pressed = false;
    if (spec.readOnly) {
        ImGui::Dummy(ImVec2(side, side));
    } else {
        pressed = ImGui::InvisibleButton("##swatch", ImVec2(side, side), ImGuiButtonFlags_EnableNav);
    }
    const std::string hex = format::colourHex(*colour);
#if AWOWLAB_UI_CAPTURE
    imgui_item_log::labelLastItem(spec.tooltip ? spec.tooltip : hex.c_str());
#endif
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const bool showDefault = spec.unset && spec.defaultColour;
    ImVec4 shown = showDefault ? *spec.defaultColour : *colour;
    if (!spec.alpha) shown.w = 1.0f;
    draw->AddRectFilled(min, max, swatchColour(shown), kSwatchRadius * s);
    if (showDefault) hatch(draw, min, max);
    draw->AddRect(min, max, swatchColour(hovered && !spec.readOnly ? T::TextSecondary : T::BorderStrong),
                  kSwatchRadius * s);
    if (!spec.readOnly && detail::ItemShowsFocus()) detail::FocusRing(min, max, kSwatchRadius * s);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip) && !ImGui::IsPopupOpen("##colour_panel")) {
        ShowTooltip(spec.tooltip ? spec.tooltip : hex.c_str());
    }

    // The colour as it was when the panel opened, for Esc
    ImGuiStorage* storage = ImGui::GetStateStorage();
    const ImGuiID openedKeys[4] = {ImGui::GetID("##opened_r"), ImGui::GetID("##opened_g"),
                                   ImGui::GetID("##opened_b"), ImGui::GetID("##opened_a")};
    const auto keepOpened = [&](ImVec4 c) {
        storage->SetFloat(openedKeys[0], c.x);
        storage->SetFloat(openedKeys[1], c.y);
        storage->SetFloat(openedKeys[2], c.z);
        storage->SetFloat(openedKeys[3], c.w);
    };
    if (pressed) {
        keepOpened(*colour);
        ImGui::OpenPopup("##colour_panel");
        gHexOwner = 0;
    }

    const float width = kPanelWidth * s;
    const float pad = T::SpaceS * s;
    // Under the swatch, or above it when the panel wouldn't fit below (a
    // swatch near the bottom of a window). The height is the panel's from
    // the last time it was open, or a fair guess the first time.
    const ImGuiID heightKey = ImGui::GetID("##panel_height");
    {
        const float panelH = storage->GetFloat(heightKey, 340.0f * s);
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        const float top = viewport->WorkPos.y;
        const float bottom = viewport->WorkPos.y + viewport->WorkSize.y;
        const bool upward = max.y + 4.0f * s + panelH > bottom && min.y - top > bottom - max.y;
        const float x = std::max(viewport->WorkPos.x,
                                 std::min(min.x, viewport->WorkPos.x + viewport->WorkSize.x - width));
        ImGui::SetNextWindowPos(ImVec2(x, upward ? min.y - 4.0f * s : max.y + 4.0f * s), ImGuiCond_Appearing,
                                ImVec2(0.0f, upward ? 1.0f : 0.0f));
    }
    ImGui::PushStyleColor(ImGuiCol_PopupBg, T::Surface2);
    ImGui::PushStyleColor(ImGuiCol_Border, T::BorderStrong);
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, kSwatchRadius * s);
    const bool panelOpen = BeginPanelPopup("##colour_panel", width, pad);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);
    if (panelOpen) {
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(pad, 6.0f * s));
        const float inner = width - pad * 2.0f;
        bool close = false;
        // Esc puts back the colour from before the panel opened
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            colour->x = storage->GetFloat(openedKeys[0], colour->x);
            colour->y = storage->GetFloat(openedKeys[1], colour->y);
            colour->z = storage->GetFloat(openedKeys[2], colour->z);
            colour->w = storage->GetFloat(openedKeys[3], colour->w);
            close = true;
        }
        bool firstFocus = ImGui::IsWindowAppearing();
        for (int row = 0; row < spec.presetCount && !close; ++row) {
            const ColourPreset& preset = spec.presets[row];
            if (preset.label) TextIn(TextRole::Caption, T::TextMuted, preset.label);
            if (firstFocus && preset.count > 0) {
                // The keys start on the first preset
                ImGui::SetKeyboardFocusHere();
                firstFocus = false;
            }
            char rowId[16];
            std::snprintf(rowId, sizeof(rowId), "##row%d", row);
            const int taken =
                presetRow(rowId, preset.colours, preset.names, preset.count, inner, nullptr, 0, nullptr, nullptr);
            if (taken >= 0) {
                const float alpha = colour->w;
                *colour = preset.colours[taken];
                if (!spec.alpha) colour->w = alpha;
                close = true;
            }
        }
        if (spec.saveSlots && spec.saveSlotCount > 0 && !close) {
            if (spec.saveLabel) TextIn(TextRole::Caption, T::TextMuted, spec.saveLabel);
            int saved = -1;
            const int taken = presetRow("##saved", nullptr, nullptr, 0, inner, spec.saveSlots, spec.saveSlotCount,
                                        spec.saveTooltip, &saved);
            if (saved >= 0) {
                spec.saveSlots[saved] = *colour;
                spec.saveSlots[saved].w = std::max(colour->w, 0.01f);
                result.savedSlot = saved;
            }
            if (taken >= 0) {
                const float alpha = colour->w;
                *colour = spec.saveSlots[taken];
                if (!spec.alpha) colour->w = alpha;
                close = true;
            }
        }
        if (!close) {
            // The picker itself, without its own inputs or previews
            Gap(2.0f * s);
            ImGuiColorEditFlags flags = ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoSidePreview |
                                        ImGuiColorEditFlags_NoSmallPreview | ImGuiColorEditFlags_NoLabel |
                                        ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_PickerHueBar;
            ImGui::SetNextItemWidth(std::min(inner, 210.0f * s));
            float rgba[4] = {colour->x, colour->y, colour->z, colour->w};
            if (spec.alpha) {
                flags |= ImGuiColorEditFlags_AlphaBar;
                if (ImGui::ColorPicker4("##picker", rgba, flags)) *colour = ImVec4(rgba[0], rgba[1], rgba[2], rgba[3]);
            } else {
                if (ImGui::ColorPicker3("##picker", rgba, flags)) {
                    colour->x = rgba[0];
                    colour->y = rgba[1];
                    colour->z = rgba[2];
                }
            }

            // "#rrggbb", red-edged while it isn't a colour; Enter keeps it and closes
            const ImGuiID hexId = ImGui::GetID("##hex");
            if (gHexOwner != hexId) std::snprintf(gHexDraft, sizeof(gHexDraft), "%s", format::colourHex(*colour).c_str());
            ImVec4 typed = *colour;
            const bool valid = format::parseColourHex(gHexDraft, &typed);
            const bool entered = InlineField("##hex", gHexDraft, sizeof(gHexDraft), "#rrggbb", 110.0f * s, true, !valid);
            if (ImGui::IsItemActive()) gHexOwner = hexId;
            if (ImGui::IsItemEdited() && format::parseColourHex(gHexDraft, &typed)) *colour = typed;
            if (ImGui::IsItemDeactivated()) gHexOwner = 0;
            if (entered && valid) close = true;
            if (spec.defaultColour && spec.defaultLabel) {
                const float linkW = ButtonWidth(spec.defaultLabel, ButtonSize::Md, false, false, ButtonVariant::Link);
                ImGui::SameLine(0.0f, 0.0f);
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(inner - 110.0f * s - linkW, pad));
                ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (26.0f * s - LineHeight(TextRole::Body)) * 0.5f);
                if (Button(spec.defaultLabel, ButtonVariant::Link)) {
                    *colour = *spec.defaultColour;
                    result.reset = true;
                    close = true;
                }
            }
        }
        if (close) {
            gHexOwner = 0;
            ImGui::CloseCurrentPopup();
        }
        ImGui::PopStyleVar();
        storage->SetFloat(heightKey, ImGui::GetWindowHeight());
        EndPanelPopup();
    }
    ImGui::PopID();
    result.changed = colour->x != before.x || colour->y != before.y || colour->z != before.z || colour->w != before.w;
    return result;
}

}  // namespace awlui
