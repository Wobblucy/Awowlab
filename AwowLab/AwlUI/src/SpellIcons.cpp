#include "AwlUI/Colour.h"
#include "AwlUI/Components.h"
#include "AwlUI/Format.h"
#include "AwlUI/Icons.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Text.h"
#include "AwlUI/Widgets.h"

#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

// Spell icons in the states the cooldown and aura panels show, and the unit
// cells of raid frames and enemy grids that carry them.
namespace awlui {

namespace T = theme;

namespace {

ImU32 iconColour(ImVec4 colour) {
    return ImGui::GetColorU32(colour);
}

// Small figures in white with a 1 px dark outline, readable over any icon art
void outlinedFigure(ImVec2 pos, const char* text) {
    const float s = Scale();
    const ImVec4 outline(0.0f, 0.0f, 0.0f, 1.0f);
    const float d = 1.0f * s;
    const ImVec2 offsets[] = {ImVec2(-d, -d), ImVec2(d, -d), ImVec2(-d, d), ImVec2(d, d),
                              ImVec2(-d, 0.0f), ImVec2(d, 0.0f), ImVec2(0.0f, -d), ImVec2(0.0f, d)};
    for (const ImVec2& offset : offsets) {
        TextAt(ImVec2(pos.x + offset.x, pos.y + offset.y), TextRole::NumberSmall, text, 0.0f, outline);
    }
    TextAt(pos, TextRole::NumberSmall, text, 0.0f, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
}

// The part still to cool as a dark wedge from 12 o'clock clockwise, clipped
// to the icon: the sweep every player reads as a cooldown
void coolingWedge(ImDrawList* draw, ImVec2 min, ImVec2 max, float fraction, float alpha) {
    if (fraction <= 0.0f) return;
    ImVec4 shade = T::Surface0;
    shade.w = 0.65f * alpha;
    const ImU32 colour = iconColour(shade);
    if (fraction >= 1.0f) {
        draw->AddRectFilled(min, max, colour, 2.0f * Scale());
        return;
    }
    const ImVec2 centre((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f);
    // Past the corners, so the clip gives the square's edge
    const float radius = (max.x - min.x) * 0.75f;
    const int steps = std::max(2, static_cast<int>(std::ceil(32.0f * fraction)));
    const float start = -IM_PI * 0.5f;
    const float sweep = 2.0f * IM_PI * fraction;
    draw->PushClipRect(min, max, true);
    ImVec2 last(centre.x + std::cos(start) * radius, centre.y + std::sin(start) * radius);
    for (int i = 1; i <= steps; ++i) {
        const float angle = start + sweep * static_cast<float>(i) / static_cast<float>(steps);
        const ImVec2 next(centre.x + std::cos(angle) * radius, centre.y + std::sin(angle) * radius);
        draw->AddTriangleFilled(centre, last, next, colour);
        last = next;
    }
    draw->PopClipRect();
}

void drawSpellIcon(ImVec2 min, float size, const SpellIconSpec& icon) {
    const float s = Scale();
    const ImVec2 max(min.x + size, min.y + size);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float alpha = icon.dimmed ? 0.4f : 1.0f;
    const float rounding = 2.0f * s;
    const bool wedge = icon.state == SpellIconState::Cooling && icon.coolFraction >= 0.0f;
    if (icon.texture) {
        const float shade = icon.state == SpellIconState::Cooling && !wedge ? 0.4f : 1.0f;
        draw->AddImageRounded(icon.texture, min, max, ImVec2(0, 0), ImVec2(1, 1),
                              iconColour(ImVec4(shade, shade, shade, alpha)), rounding);
    } else {
        ImVec4 fill = T::Surface3;
        fill.w *= alpha;
        draw->AddRectFilled(min, max, iconColour(fill), rounding);
    }
    if (wedge) coolingWedge(draw, min, max, std::clamp(icon.coolFraction, 0.0f, 1.0f), alpha);
    // The edge says the state; a caller's edge (a debuff's type) wins
    if (icon.edge) {
        ImVec4 edge = *icon.edge;
        edge.w *= alpha;
        draw->AddRect(min, max, iconColour(edge), rounding, 0, 1.5f * s);
    } else {
        switch (icon.state) {
            case SpellIconState::Ready: {
                ImVec4 edge = T::TextPrimary;
                edge.w = 0.6f * alpha;
                draw->AddRect(min, max, iconColour(edge), rounding, 0, 1.5f * s);
                break;
            }
            case SpellIconState::Active: {
                ImVec4 glow = T::Success;
                glow.w = 0.35f * alpha;
                draw->AddRect(ImVec2(min.x - 1.5f * s, min.y - 1.5f * s), ImVec2(max.x + 1.5f * s, max.y + 1.5f * s),
                              iconColour(glow), rounding + 1.5f * s, 0, 2.0f * s);
                ImVec4 edge = T::Success;
                edge.w *= alpha;
                draw->AddRect(min, max, iconColour(edge), rounding, 0, 1.5f * s);
                break;
            }
            case SpellIconState::Plain:
            case SpellIconState::Cooling:
            default:
                draw->AddRect(min, max, IM_COL32(0, 0, 0, static_cast<int>(115 * alpha)), rounding);
                break;
        }
    }
    if (icon.remainingMs > 0) {
        const std::string text = icon.shortCountdown ? format::formatCountdownShort(icon.remainingMs)
                                                     : format::formatCountdown(icon.remainingMs);
        const float w = TextWidth(TextRole::NumberSmall, text.c_str());
        const float h = LineHeight(TextRole::NumberSmall);
        outlinedFigure(ImVec2(min.x + (size - w) * 0.5f, min.y + (size - h) * 0.5f), text.c_str());
    }
    if (icon.stacks >= 2) {
        char text[12];
        std::snprintf(text, sizeof(text), "%d", icon.stacks);
        const float w = TextWidth(TextRole::NumberSmall, text);
        const float h = LineHeight(TextRole::NumberSmall);
        outlinedFigure(ImVec2(max.x - w - 2.0f * s, max.y - h - 1.0f * s), text);
    }
}

SpellIconResult spellIconItem(const char* id, ImVec2 topLeft, const SpellIconSpec& icon, bool keepCursor) {
    const float s = Scale();
    const float size = std::max(icon.size * s, 1.0f);
    SpellIconResult result;
    result.min = topLeft;
    result.max = ImVec2(topLeft.x + size, topLeft.y + size);
    const ImVec2 back = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos(topLeft);
    result.clicked = ImGui::InvisibleButton(id, ImVec2(size, size));
    result.hovered = ImGui::IsItemHovered();
    result.tooltip = ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip);
    drawSpellIcon(topLeft, size, icon);
    if (keepCursor) ImGui::SetCursorScreenPos(back);
    return result;
}

}  // namespace

SpellIconResult SpellIcon(const char* id, const SpellIconSpec& icon) {
    return spellIconItem(id, ImGui::GetCursorScreenPos(), icon, false);
}

SpellIconResult SpellIconAt(const char* id, ImVec2 topLeft, const SpellIconSpec& icon) {
    return spellIconItem(id, topLeft, icon, true);
}

int SpellIconGrid(const char* id, const SpellIconSpec* icons, int count, float width, float gap, float* height) {
    const float s = Scale();
    const ImVec2 start = ImGui::GetCursorScreenPos();
    ImGui::PushID(id);
    int hovered = -1;
    float x = start.x;
    float y = start.y;
    float rowH = 0.0f;
    for (int i = 0; i < count; ++i) {
        const float size = icons[i].size * s;
        if (x > start.x && x + size > start.x + width + 0.5f) {
            x = start.x;
            y += rowH + gap;
            rowH = 0.0f;
        }
        ImGui::PushID(i);
        if (SpellIconAt("##icon", ImVec2(x, y), icons[i]).hovered) hovered = i;
        ImGui::PopID();
        rowH = std::max(rowH, size);
        x += size + gap;
    }
    ImGui::PopID();
    const float taken = count > 0 ? y + rowH - start.y : 0.0f;
    if (height) *height = taken;
    ImGui::SetCursorScreenPos(start);
    ImGui::Dummy(ImVec2(width, taken));
    return hovered;
}

// --- Unit cells ----------------------------------------------------------------

namespace {

// How light a health bar may be under the unit's name
constexpr float kMaxBarLight = 0.7f;

}  // namespace

UnitCellResult UnitCell(const char* id, ImVec2 size, const UnitCellSpec& unit) {
    const float s = Scale();
    UnitCellResult result;
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const ImVec2 max(min.x + size.x, min.y + size.y);
    result.min = min;
    result.max = max;
    ImGui::PushID(id);
    ImGui::SetNextItemAllowOverlap();
    result.clicked = ImGui::InvisibleButton("##cell", ImVec2(std::max(size.x, 1.0f), std::max(size.y, 1.0f)),
                                            ImGuiButtonFlags_EnableNav);
    result.hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenOverlappedByItem);
    result.tooltip = ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenOverlappedByItem);
    const bool showFocus = detail::ItemShowsFocus();

    const ImGuiStyle& style = ImGui::GetStyle();
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, style.Alpha * (unit.faded ? 0.4f : 1.0f));
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float radius = 4.0f * s;
    const float pad = 4.0f * s;
    draw->AddRectFilled(min, max, iconColour(result.hovered ? T::Surface2 : T::Surface1), radius);
    draw->AddRect(min, max, iconColour(T::BorderSubtle), radius);

    // The health bar, the absorb past it, and the name on it
    const float barH = std::min(std::max(18.0f * s, size.y * 0.55f), size.y - pad * 2.0f);
    const ImVec2 barMin(min.x + pad, min.y + pad);
    const ImVec2 barMax(max.x - pad, barMin.y + barH);
    const float barW = barMax.x - barMin.x;
    const float health = unit.dead ? 0.0f : std::clamp(unit.health, 0.0f, 1.0f);
    // The name is white: a Priest's white and a Rogue's yellow are toned down
    // enough to carry it
    const float light = 0.2126f * unit.colour.x + 0.7152f * unit.colour.y + 0.0722f * unit.colour.z;
    const float tone = light > kMaxBarLight ? kMaxBarLight / light : 1.0f;
    const ImVec4 fill(unit.colour.x * tone, unit.colour.y * tone, unit.colour.z * tone, unit.colour.w);
    if (unit.dead) {
        draw->AddRectFilled(barMin, barMax, iconColour(T::Surface3), 2.0f * s);
    } else {
        ImVec4 empty = ImGui::ColorConvertU32ToFloat4(MeterBarColour(unit.colour));
        draw->AddRectFilled(barMin, barMax, iconColour(empty), 2.0f * s);
        if (health > 0.0f) {
            draw->AddRectFilled(barMin, ImVec2(barMin.x + barW * health, barMax.y), iconColour(fill), 2.0f * s);
        }
        const float absorb = std::clamp(unit.absorb, 0.0f, 1.0f - health);
        if (absorb > 0.0f) {
            const ImVec2 a(barMin.x + barW * health, barMin.y);
            const ImVec2 b(a.x + barW * absorb, barMax.y);
            draw->AddRectFilled(a, b, iconColour(ImVec4(1.0f, 1.0f, 1.0f, 0.18f)));
            draw->PushClipRect(a, b, true);
            const ImU32 line = iconColour(ImVec4(1.0f, 1.0f, 1.0f, 0.45f));
            for (float x = a.x - barH; x < b.x; x += 4.0f * s) {
                draw->AddLine(ImVec2(x, b.y), ImVec2(x + barH, a.y), line, 1.0f * s);
            }
            draw->PopClipRect();
        }
    }
    if (unit.dead) {
        const float cross = 14.0f * s;
        icons::Close(draw, ImVec2(barMax.x - cross - 2.0f * s, (barMin.y + barMax.y - cross) * 0.5f), cross,
                     iconColour(T::Danger));
    }
    if (unit.name) {
        const float room = barW - 8.0f * s - (unit.dead ? 18.0f * s : 0.0f);
        const float nameW = std::min(TextWidth(TextRole::Label, unit.name), room);
        const ImVec2 at(barMin.x + std::max((room - nameW) * 0.5f, 0.0f) + 4.0f * s,
                        (barMin.y + barMax.y - LineHeight(TextRole::Label)) * 0.5f);
        const ImVec4 edge(0.0f, 0.0f, 0.0f, 0.75f);
        TextAt(ImVec2(at.x + 1.0f * s, at.y + 1.0f * s), TextRole::Label, unit.name, room, edge);
        // On a light bar it needs an edge all the way round
        if (!unit.dead && light > 0.6f) {
            for (const ImVec2 side : {ImVec2(-1.0f, -1.0f), ImVec2(1.0f, -1.0f), ImVec2(-1.0f, 1.0f)}) {
                TextAt(ImVec2(at.x + side.x * s, at.y + side.y * s), TextRole::Label, unit.name, room, edge);
            }
        }
        TextAt(at, TextRole::Label, unit.name, room, unit.dead ? T::TextSecondary : T::TextPrimary);
    }

    // Under the bar: a line of icons, or the power bar
    const float underTop = barMax.y + 2.0f * s;
    const float underH = max.y - pad - underTop;
    if (unit.icons && unit.iconCount > 0 && underH >= 8.0f * s) {
        float x = barMin.x;
        for (int i = 0; i < unit.iconCount; ++i) {
            SpellIconSpec icon = unit.icons[i];
            icon.size = std::min(icon.size, underH / s);
            const float side = icon.size * s;
            if (x + side > barMax.x + 0.5f) break;
            ImGui::PushID(i);
            if (SpellIconAt("##aura", ImVec2(x, underTop), icon).hovered) result.iconHovered = i;
            ImGui::PopID();
            x += side + 2.0f * s;
        }
    } else if (unit.power >= 0.0f && underH >= 2.0f * s) {
        const float powerH = std::min(4.0f * s, underH);
        const ImVec2 a(barMin.x, underTop);
        const ImVec2 b(barMax.x, underTop + powerH);
        draw->AddRectFilled(a, b, iconColour(T::Surface3), 1.0f * s);
        const float power = unit.dead ? 0.0f : std::clamp(unit.power, 0.0f, 1.0f);
        if (power > 0.0f) {
            draw->AddRectFilled(a, ImVec2(a.x + (b.x - a.x) * power, b.y), iconColour(unit.powerColour), 1.0f * s);
        }
    }
    ImGui::PopStyleVar();

    if (unit.selected) draw->AddRect(min, max, iconColour(T::Accent), radius, 0, 2.0f * s);
    if (unit.held) HeldOutline(min, max);
    if (showFocus) detail::FocusRing(min, max, radius);
    ImGui::PopID();
    return result;
}

}  // namespace awlui
