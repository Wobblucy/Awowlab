#include "AwlUI/Ledger.h"

#include "AwlUI/Components.h"
#include "AwlUI/Icons.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Widgets.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace awlui {

namespace T = theme;

namespace {

ImU32 U32(ImVec4 colour) {
    return ImGui::GetColorU32(colour);
}

// Rows don't nest; this is the one being drawn
RowState gRow;

float textY(const RowState& row, TextRole role) {
    return row.min.y + (row.max.y - row.min.y - LineHeight(role)) * 0.5f;
}

// A source tag whose right edge is at `cellRight`, or in its place while
// `hovered` the revert link for a user's value. True when the link is
// clicked (`clicked`: the line or row under it was).
bool sourceTag(ImDrawList* draw, float cellRight, float midY, const char* source, bool isUser,
               const char* revertLabel, bool hovered, bool clicked) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const bool offerRevert = isUser && revertLabel && revertLabel[0];
    if (offerRevert && hovered) {
        const float w = TextWidth(TextRole::Caption, revertLabel);
        const float x = cellRight - w;
        const float y = midY - LineHeight(TextRole::Caption) * 0.5f;
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        const bool overLink = mouse.x >= x - 4.0f * s && mouse.x < cellRight + 4.0f * s;
        TextAt(ImVec2(x, y), TextRole::Caption, revertLabel, 0.0f, overLink ? T::TextPrimary : T::TextSecondary);
        if (overLink) {
            const float under = y + LineHeight(TextRole::Caption);
            draw->AddLine(ImVec2(x, under), ImVec2(cellRight, under), U32(T::TextPrimary));
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        }
        return clicked && overLink;
    }
    if (!source || !source[0]) return false;
    const float w = TextWidth(TextRole::Caption, source) + 8.0f * s;
    const float h = LineHeight(TextRole::Caption) + 4.0f * s;
    const ImVec2 tagMin(cellRight - w, midY - h * 0.5f);
    if (isUser) draw->AddRectFilled(tagMin, ImVec2(cellRight, tagMin.y + h), U32(T::Surface3), T::RadiusControl * s);
    TextAt(ImVec2(tagMin.x + 4.0f * s, tagMin.y + 2.0f * s), TextRole::Caption, source, 0.0f,
           isUser ? T::TextPrimary : T::TextMuted);
    return false;
}

}  // namespace

RowState BeginRow(const char* id, float width, float height, bool cursor) {
    const float s = ImGui::GetIO().FontGlobalScale;
    ImGui::PushID(id);
    RowState row;
    row.min = ImGui::GetCursorScreenPos();
    row.max = ImVec2(row.min.x + width, row.min.y + height);
    // Buttons drawn in the row afterwards take their own clicks
    ImGui::SetNextItemAllowOverlap();
    row.clicked = ImGui::InvisibleButton("##row", ImVec2(std::max(width, 1.0f), std::max(height, 1.0f)));
    row.hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenOverlappedByItem);
    row.visible = ImGui::IsItemVisible();
    row.cursor = cursor;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (row.hovered || cursor) draw->AddRectFilled(row.min, row.max, U32(RowHover()));
    if (cursor) {
        draw->AddRectFilled(row.min, ImVec2(row.min.x + 2.0f * s, row.max.y), U32(T::Accent));
    }
    gRow = row;
    return row;
}

void EndRow() {
    ImGui::GetWindowDrawList()->AddLine(ImVec2(gRow.min.x, gRow.max.y - 0.5f), ImVec2(gRow.max.x, gRow.max.y - 0.5f),
                                        U32(T::Divider));
    ImGui::SetCursorScreenPos(ImVec2(gRow.min.x, gRow.max.y));
    ImGui::Dummy(ImVec2(gRow.max.x - gRow.min.x, 0.0f));
    ImGui::PopID();
}

void CellText(const RowState& row, float x, float maxWidth, TextRole role, const char* text) {
    if (!text || !*text) return;
    TextAt(ImVec2(row.min.x + x, textY(row, role)), role, text, maxWidth);
}

void CellText(const RowState& row, float x, float maxWidth, TextRole role, const char* text, ImVec4 colour) {
    if (!text || !*text) return;
    TextAt(ImVec2(row.min.x + x, textY(row, role)), role, text, maxWidth, colour);
}

void CellFigure(const RowState& row, float right, const char* text, ImVec4 colour) {
    if (!text || !*text) return;
    const float w = TextWidth(TextRole::Number, text);
    TextAt(ImVec2(row.min.x + right - w, textY(row, TextRole::Number)), TextRole::Number, text, 0.0f, colour);
}

bool CellCheck(const RowState& row, const char* id, float x, bool value, const char* tooltip, bool enabled) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const float hit = 24.0f * s;
    const float box = T::CheckboxBox * s;
    const float midY = (row.min.y + row.max.y) * 0.5f;
    const ImVec2 back = ImGui::GetCursorScreenPos();
    const ImVec2 hitMin(row.min.x + x - hit * 0.5f, midY - hit * 0.5f);
    ImGui::SetCursorScreenPos(hitMin);
    ImGui::BeginDisabled(!enabled);
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(hit, hit), ImGuiButtonFlags_EnableNav);
    ImGui::EndDisabled();
    const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
    detail::CheckBox(ImVec2(row.min.x + x - box * 0.5f, midY - box * 0.5f), value, hovered && enabled, enabled);
    if (detail::ItemShowsFocus()) {
        detail::FocusRing(ImVec2(row.min.x + x - box * 0.5f, midY - box * 0.5f),
                          ImVec2(row.min.x + x + box * 0.5f, midY + box * 0.5f), 3.0f * s);
    }
    if (tooltip && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_ForTooltip)) {
        ShowTooltip(tooltip);
    }
    ImGui::SetCursorScreenPos(back);
    return pressed && enabled;
}

bool CellSource(const RowState& row, float right, const char* source, bool isUser, const char* revertLabel) {
    const float midY = (row.min.y + row.max.y) * 0.5f;
    bool reverted = sourceTag(ImGui::GetWindowDrawList(), row.min.x + right, midY, source, isUser, revertLabel,
                              row.hovered || row.cursor, row.clicked);
    if (isUser && revertLabel && row.cursor && KeyPressed(ImGuiKey_Backspace, false)) reverted = true;
    return reverted;
}

float CellSourceWidth(const char* source, const char* revertLabel) {
    const float s = ImGui::GetIO().FontGlobalScale;
    float w = source && source[0] ? TextWidth(TextRole::Caption, source) + 8.0f * s : 0.0f;
    if (revertLabel && revertLabel[0]) w = std::max(w, TextWidth(TextRole::Caption, revertLabel));
    return w;
}

void CellIcon(const RowState& row, float x, ImTextureID icon, float size) {
    if (!icon) return;
    const float s = ImGui::GetIO().FontGlobalScale;
    const float midY = (row.min.y + row.max.y) * 0.5f;
    const ImVec2 a(row.min.x + x, midY - size * 0.5f);
    const ImVec2 b(a.x + size, a.y + size);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddImageRounded(icon, a, b, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 2.0f * s);
    draw->AddRect(a, b, IM_COL32(0, 0, 0, 115), 2.0f * s);
}

void DeltaBar(ImVec2 min, ImVec2 max, double delta, double scaleMax, bool higherIsBetter) {
    const float s = ImGui::GetIO().FontGlobalScale;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float midX = std::floor((min.x + max.x) * 0.5f);
    const float midY = (min.y + max.y) * 0.5f;
    draw->AddRectFilled(ImVec2(midX, midY - 7.0f * s), ImVec2(midX + 1.0f, midY + 7.0f * s), U32(T::BorderStrong));
    if (delta == 0.0 || scaleMax <= 0.0) return;
    const float half = (max.x - min.x) * 0.5f - 2.0f * s;
    const float length = std::max(half * static_cast<float>(std::min(std::abs(delta) / scaleMax, 1.0)), 2.0f * s);
    const bool better = (delta > 0.0) == higherIsBetter;
    if (better) {
        draw->AddRectFilled(ImVec2(midX + 2.0f * s, midY - 4.0f * s), ImVec2(midX + 2.0f * s + length, midY + 4.0f * s),
                            U32(T::DeltaBetter), 1.0f * s);
    } else {
        draw->AddRectFilled(ImVec2(midX - 1.0f * s - length, midY - 4.0f * s), ImVec2(midX - 1.0f * s, midY + 4.0f * s),
                            U32(T::DeltaWorse), 1.0f * s);
    }
}

namespace {

struct Inset {
    ImVec2 min;
    float width = 0.0f;
};
Inset gInset;

}  // namespace

void BeginInset(const char* id, float width) {
    ImGui::PushID(id);
    gInset.min = ImGui::GetCursorScreenPos();
    gInset.width = width;
    // The fill goes behind once the height is known
    ImGui::GetWindowDrawList()->ChannelsSplit(2);
    ImGui::GetWindowDrawList()->ChannelsSetCurrent(1);
}

void EndInset() {
    const float s = ImGui::GetIO().FontGlobalScale;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float bottom = ImGui::GetCursorScreenPos().y;
    draw->ChannelsSetCurrent(0);
    draw->AddRectFilled(gInset.min, ImVec2(gInset.min.x + gInset.width, bottom), U32(T::Surface1));
    draw->AddRectFilled(gInset.min, ImVec2(gInset.min.x + 2.0f * s, bottom), U32(T::BorderStrong));
    draw->ChannelsMerge();
    ImGui::PopID();
}

float IconRunWidth(int count, float size) {
    const float s = ImGui::GetIO().FontGlobalScale;
    return count <= 0 ? 0.0f : count * size + (count - 1) * 3.0f * s;
}

void IconRun(ImVec2 pos, const ImTextureID* icons, int count, float maxWidth, float size) {
    if (count <= 0) return;
    const float s = ImGui::GetIO().FontGlobalScale;
    float iconSize = size;
    float step = size + 3.0f * s;
    if (IconRunWidth(count, iconSize) > maxWidth) {
        iconSize = std::min(size, 12.0f * s);
        step = iconSize + 3.0f * s;
        if (count > 1 && IconRunWidth(count, iconSize) > maxWidth) {
            // Overlap rather than leave any out
            step = std::max((maxWidth - iconSize) / static_cast<float>(count - 1), 2.0f * s);
        }
    }
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float top = pos.y - iconSize * 0.5f;
    for (int i = 0; i < count; ++i) {
        const ImVec2 a(pos.x + step * static_cast<float>(i), top);
        const ImVec2 b(a.x + iconSize, a.y + iconSize);
        if (icons[i]) {
            draw->AddImageRounded(icons[i], a, b, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 2.0f * s);
        } else {
            draw->AddRectFilled(a, b, U32(T::Surface3), 2.0f * s);
        }
        draw->AddRect(a, b, IM_COL32(0, 0, 0, 115), 2.0f * s);
    }
}

void ColumnLabels(const ColumnLabel* labels, int count, float width, float height) {
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const float y = min.y + (height - LineHeight(TextRole::Caption)) * 0.5f;
    for (int i = 0; i < count; ++i) {
        if (!labels[i].text) continue;
        const float w = TextWidth(TextRole::Caption, labels[i].text);
        const float x = labels[i].right ? min.x + labels[i].x - w : min.x + labels[i].x;
        TextAt(ImVec2(x, y), TextRole::Caption, labels[i].text);
    }
    ImGui::GetWindowDrawList()->AddLine(ImVec2(min.x, min.y + height - 0.5f), ImVec2(min.x + width, min.y + height - 0.5f),
                                        U32(T::BorderSubtle));
    ImGui::Dummy(ImVec2(width, height));
}

CheckLineResult CheckLine(const char* id, bool fine, const char* title, const char* detail, const char* figure,
                          const char* fixLabel, bool twoLines, float width, float height) {
    const float s = ImGui::GetIO().FontGlobalScale;
    CheckLineResult result;
    const RowState row = BeginRow(id, width, height);
    result.hovered = row.hovered;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (!fine) {
        ImVec4 tint = T::Warn;
        tint.w = 0.012f;
        draw->AddRectFilled(row.min, row.max, U32(tint));
        draw->AddRectFilled(row.min, ImVec2(row.min.x + 2.0f * s, row.max.y), U32(T::Warn));
    }
    const float lineH = LineHeight(TextRole::Subheading);
    const float firstY = twoLines ? row.min.y + 5.0f * s : row.min.y + (height - lineH) * 0.5f;
    if (fine) {
        const float mark = 12.0f * s;
        icons::Check(draw, ImVec2(row.min.x + 8.0f * s, firstY + (lineH - mark) * 0.5f), mark, U32(T::Success));
    } else {
        TextAt(ImVec2(row.min.x + 11.0f * s, firstY), TextRole::Subheading, "!", 0.0f, T::Warn);
    }

    // The figure, then the link, from the right
    float right = row.max.x - 12.0f * s;
    if (figure && *figure) {
        const float w = TextWidth(TextRole::Number, figure);
        TextAt(ImVec2(right - w, firstY + (lineH - LineHeight(TextRole::Number)) * 0.5f), TextRole::Number, figure, 0.0f,
               fine ? T::TextSecondary : T::Warn);
        right -= w + 16.0f * s;
    }
    float linkLeft = right;
    if (fixLabel && *fixLabel) {
        const float linkW = ButtonWidth(fixLabel, ButtonSize::Sm, false, false, ButtonVariant::Link);
        linkLeft = right - linkW;
        // A link is as tall as its text
        const float textH = LineHeight(TextRole::Body);
        const float linkY = twoLines ? row.max.y - 5.0f * s - textH : row.min.y + (height - textH) * 0.5f;
        ImGui::SetCursorScreenPos(ImVec2(linkLeft, linkY));
        result.fixClicked = Button(fixLabel, ButtonVariant::Link, ButtonSize::Sm);
        linkLeft -= 12.0f * s;
    }

    const float titleX = row.min.x + 28.0f * s;
    TextAt(ImVec2(titleX, firstY), TextRole::Subheading, title, (twoLines ? right : linkLeft) - titleX);
    if (detail && *detail) {
        const ImVec4 colour = fine ? T::TextMuted : T::Warn;
        if (twoLines) {
            const float y = row.max.y - 5.0f * s - LineHeight(TextRole::Caption) - 1.0f * s;
            TextAt(ImVec2(titleX, y), TextRole::Caption, detail, linkLeft - titleX, colour);
        } else {
            const float x = titleX + 192.0f * s;
            TextAt(ImVec2(x, row.min.y + (height - LineHeight(TextRole::Caption)) * 0.5f), TextRole::Caption, detail,
                   linkLeft - x, colour);
        }
        if (row.hovered && TextWidth(TextRole::Caption, detail) > linkLeft - titleX) ShowTooltip(detail);
    }
    EndRow();
    return result;
}

// --- Meter lines ----------------------------------------------------------------

namespace {

constexpr int kMaxLineFigures = 8;

// The right edge of each figure column, from the line's left edge
void lineFigureRights(const FigureColumn* columns, int count, float width, float* rights) {
    const float s = ImGui::GetIO().FontGlobalScale;
    float right = width - FigureInset * s;
    for (int i = count - 1; i >= 0; --i) {
        rights[i] = right;
        right -= columns[i].width + FigureGap * s;
    }
}

// Where a line's check box starts: after the indent and the disclosure
float lineCheckX(const LedgerLineSpec& line) {
    const float s = ImGui::GetIO().FontGlobalScale;
    return line.indent + (line.disclosure ? 20.0f * s : 0.0f) + (line.checked ? 6.0f * s : 0.0f);
}

// Where the line's own content starts: after the rank column when there
// is one, else just inside the edge
float lineContentX(const LedgerLineSpec& line) {
    const float s = ImGui::GetIO().FontGlobalScale;
    return lineCheckX(line) + (line.checked ? (T::CheckboxBox + 8.0f) * s : 0.0f) +
           (line.rank > 0 ? 24.0f : 4.0f) * s;
}

// The tag cell left of the figures: wide enough for the tag and the revert
// link, so the figures don't move when one gives way to the other
float lineTagWidth(const LedgerLineSpec& line) {
    if (!line.source || !line.source[0]) return 0.0f;
    const float s = ImGui::GetIO().FontGlobalScale;
    float w = TextWidth(TextRole::Caption, line.source) + 8.0f * s;
    if (line.sourceIsUser && line.revertLabel) w = std::max(w, TextWidth(TextRole::Caption, line.revertLabel));
    return w;
}

float lineIconX(const LedgerLineSpec& line) {
    const float s = ImGui::GetIO().FontGlobalScale;
    // A meter line's icon sits on its bar; a breakdown line's in its own column
    return lineContentX(line) + (line.barFraction >= 0.0f ? 4.0f : 6.0f) * s;
}

}  // namespace

float LedgerTextX(const LedgerLineSpec& line) {
    const float s = ImGui::GetIO().FontGlobalScale;
    if (line.icon) return lineIconX(line) + line.iconSize * s + (line.barFraction >= 0.0f ? 6.0f : 10.0f) * s;
    return lineContentX(line) + 8.0f * s;
}

LedgerLineResult LedgerLine(const char* id, const LedgerLineSpec& line, const FigureColumn* columns, int count,
                            float width, float height) {
    const float s = ImGui::GetIO().FontGlobalScale;
    ImGui::PushID(id);
    LedgerLineResult result;
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const ImVec2 max(min.x + width, min.y + height);
    result.min = min;
    result.max = max;
    result.clicked = ImGui::InvisibleButton("##line", ImVec2(std::max(width, 1.0f), std::max(height, 1.0f)));
    const bool hovered = ImGui::IsItemHovered();
    result.hovered = hovered;
    result.tooltip = ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip);
    result.rightClicked = ContextMenuOnItem();
    result.doubleClicked = hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
    const bool pressed = ImGui::IsItemActive();
    ImDrawList* draw = ImGui::GetWindowDrawList();

    // The row's state first; the bar draws over it
    if (pressed) {
        draw->AddRectFilled(min, max, U32(T::Surface3));
    } else if (hovered || line.held || line.cursor) {
        draw->AddRectFilled(min, max, U32(RowHover()));
    }

    const float midY = min.y + height * 0.5f;
    const float contentX = min.x + lineContentX(line);
    if (line.disclosure) {
        const float size = 12.0f * s;
        const float x = min.x + line.indent + 4.0f * s;
        const ImU32 colour = U32(hovered ? T::TextPrimary : T::TextMuted);
        if (line.open) icons::ChevronDown(draw, ImVec2(x, midY - size * 0.5f), size, colour);
        else icons::ChevronRight(draw, ImVec2(x, midY - size * 0.5f), size, colour);
        result.disclosureClicked = result.clicked && ImGui::GetIO().MousePos.x < x + size + 4.0f * s;
    }
    if (line.checked) {
        // A click on the box (with a little room round it) is the check's, not the line's
        const float box = T::CheckboxBox * s;
        const ImVec2 boxMin(min.x + lineCheckX(line), midY - box * 0.5f);
        const float mouseX = ImGui::GetIO().MousePos.x;
        const bool overBox = hovered && mouseX >= boxMin.x - 4.0f * s && mouseX < boxMin.x + box + 4.0f * s;
        detail::CheckBox(boxMin, *line.checked, overBox, true, line.checkMixed);
        if (result.clicked && overBox) {
            result.checkToggled = true;
            result.clicked = false;
        }
        if (line.cursor && RowKeyPressed(ImGuiKey_Space)) result.checkToggled = true;
    }
    if (line.rank > 0) {
        char rank[8];
        std::snprintf(rank, sizeof(rank), "%d", line.rank);
        TextAt(ImVec2(min.x + lineContentX(line) - 6.0f * s - TextWidth(TextRole::NumberSmall, rank),
                      midY - LineHeight(TextRole::NumberSmall) * 0.5f),
               TextRole::NumberSmall, rank, 0.0f, T::TextMuted);
    }

    const float iconSize = line.iconSize * s;
    const float iconX = min.x + lineIconX(line);
    if (line.barFraction >= 0.0f) {
        const float barLeft = line.icon ? iconX + iconSize + 2.0f * s : contentX;
        const float length = (max.x - barLeft) * std::clamp(line.barFraction, 0.0f, 1.0f);
        if (length >= 1.0f) {
            draw->AddRectFilled(ImVec2(barLeft, min.y + 2.0f * s), ImVec2(barLeft + length, max.y - 2.0f * s),
                                line.barColour, 2.0f * s);
        }
    }
    if (line.cursor) draw->AddRectFilled(min, ImVec2(min.x + 2.0f * s, max.y), U32(T::Accent));
    if (line.icon) {
        const ImVec2 a(iconX, midY - iconSize * 0.5f);
        const ImVec2 b(iconX + iconSize, midY + iconSize * 0.5f);
        draw->AddImageRounded(line.icon, a, b, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 2.0f * s);
        draw->AddRect(a, b, IM_COL32(0, 0, 0, 115), 2.0f * s);
    }

    float rights[kMaxLineFigures];
    count = std::min(count, kMaxLineFigures);
    lineFigureRights(columns, count, width, rights);
    const float textX = min.x + LedgerTextX(line);
    float textRight = (count > 0 ? min.x + rights[0] - columns[0].width : max.x - FigureInset * s) - 12.0f * s;
    const float tagW = lineTagWidth(line);
    if (tagW > 0.0f) {
        // The tag cell sits left of the figures; the revert link takes its
        // place while the line is hovered
        const float cellRight = textRight;
        const float cellLeft = cellRight - tagW;
        textRight = cellLeft - 8.0f * s;
        const bool offerRevert = line.sourceIsUser && line.revertLabel;
        if (sourceTag(draw, cellRight, midY, line.source, line.sourceIsUser, line.revertLabel, hovered,
                      result.clicked)) {
            result.revertClicked = true;
            result.clicked = false;
        }
        if (offerRevert && line.cursor && KeyPressed(ImGuiKey_Backspace, false)) result.revertClicked = true;
    }
    if (line.text) {
        const float room = std::max(textRight - textX, 1.0f);
        const float textW = TextWidth(TextRole::Body, line.text);
        const bool cut = textW > room;
        const float textTop = midY - LineHeight(TextRole::Body) * 0.5f;
        TextAt(ImVec2(textX, textTop), TextRole::Body, line.text, room);
        float after = textX + std::min(textW, room) + 8.0f * s;
        if (!cut && line.detail && line.detail[0] && after + TextWidth(TextRole::Body, line.detail) <= textRight) {
            TextAt(ImVec2(after, textTop), TextRole::Body, line.detail, 0.0f, T::TextMuted);
            after += TextWidth(TextRole::Body, line.detail) + 8.0f * s;
        }
        if (!cut && line.tag && line.tag[0] && after + TextWidth(TextRole::Caption, line.tag) <= textRight) {
            TextAt(ImVec2(after, midY - LineHeight(TextRole::Caption) * 0.5f), TextRole::Caption, line.tag, 0.0f,
                   T::TextMuted);
        }
        if (cut && hovered && !line.ownTooltip) ShowTooltip(line.tooltipText ? line.tooltipText : line.text);
    }
    for (int i = 0; i < count; ++i) {
        const char* figure = line.figures ? line.figures[i] : nullptr;
        if (!figure || !figure[0]) continue;
        const bool small = line.smallFigures && line.smallFigures[i];
        const TextRole role = small ? TextRole::NumberSmall : TextRole::Number;
        const ImVec4 colour = line.figureColours ? line.figureColours[i] : small ? T::TextSecondary : T::TextPrimary;
        TextAt(ImVec2(min.x + rights[i] - TextWidth(role, figure), midY - LineHeight(role) * 0.5f), role, figure, 0.0f,
               colour);
    }
    if (line.footFraction >= 0.0f) {
        // Under the name's room, so it never runs under the figures
        const float length = std::max(textRight - textX, 0.0f) * std::clamp(line.footFraction, 0.0f, 1.0f);
        if (length >= 1.0f) {
            draw->AddRectFilled(ImVec2(textX, max.y - 3.0f * s), ImVec2(textX + length, max.y - 1.0f * s),
                                line.footColour);
        }
    }
    draw->AddLine(ImVec2(min.x, max.y - 0.5f), ImVec2(max.x, max.y - 0.5f), U32(T::Divider));
    ImGui::SetCursorScreenPos(ImVec2(min.x, max.y));
    ImGui::Dummy(ImVec2(width, 0.0f));
    ImGui::PopID();
    return result;
}

void FigureLabels(const char* nameLabel, float nameX, const FigureColumn* columns, int count, float width,
                  float height) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const float y = min.y + (height - LineHeight(TextRole::Caption)) * 0.5f;
    if (nameLabel) TextAt(ImVec2(min.x + nameX, y), TextRole::Caption, nameLabel, 0.0f, T::TextMuted);
    float rights[kMaxLineFigures];
    count = std::min(count, kMaxLineFigures);
    lineFigureRights(columns, count, width, rights);
    for (int i = 0; i < count; ++i) {
        const char* label = columns[i].label;
        if (!label) continue;
        // A label too wide for its column is cut; FitFigureColumns makes that rare
        const float room = std::max(columns[i].width, 90.0f * s);
        const float w = std::min(TextWidth(TextRole::Caption, label), room);
        TextAt(ImVec2(min.x + rights[i] - w, y), TextRole::Caption, label, room, T::TextMuted);
    }
    ImGui::GetWindowDrawList()->AddLine(ImVec2(min.x, min.y + height - 0.5f),
                                        ImVec2(min.x + width, min.y + height - 0.5f), U32(T::BorderSubtle));
    ImGui::Dummy(ImVec2(width, height));
}

void FitFigureColumns(FigureColumn* columns, int count, const char* const sampleFigures[]) {
    for (int i = 0; i < count; ++i) {
        if (columns[i].label) {
            columns[i].width = std::max(columns[i].width, TextWidth(TextRole::Caption, columns[i].label));
        }
        if (sampleFigures && sampleFigures[i]) {
            columns[i].width = std::max(columns[i].width, TextWidth(TextRole::Number, sampleFigures[i]));
        }
    }
}

float LedgerFooterHeight() {
    return 30.0f * ImGui::GetIO().FontGlobalScale;
}

void LedgerFooter(const char* caption, const char* total, const char* rate, const char* span, float width) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const float height = LedgerFooterHeight();
    const ImVec2 min = ImGui::GetCursorScreenPos();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddLine(ImVec2(min.x, min.y + 0.5f), ImVec2(min.x + width, min.y + 0.5f), U32(T::BorderSubtle));
    const float midY = min.y + height * 0.5f;
    float x = min.x + 4.0f * s;
    const auto put = [&](TextRole role, const char* text, ImVec4 colour) {
        if (!text || !text[0]) return;
        TextAt(ImVec2(x, midY - LineHeight(role) * 0.5f), role, text, 0.0f, colour);
        x += TextWidth(role, text) + 8.0f * s;
    };
    put(TextRole::Caption, caption, T::TextMuted);
    put(TextRole::Number, total, T::TextPrimary);
    put(TextRole::NumberSmall, rate, T::TextSecondary);
    if (span && span[0]) {
        const float w = TextWidth(TextRole::NumberSmall, span);
        TextAt(ImVec2(min.x + width - FigureInset * s - w, midY - LineHeight(TextRole::NumberSmall) * 0.5f),
               TextRole::NumberSmall, span, 0.0f, T::TextMuted);
    }
    ImGui::Dummy(ImVec2(width, height));
}

float NoteLineHeight() {
    return 26.0f * ImGui::GetIO().FontGlobalScale;
}

bool NoteLine(const char* id, const char* caption, const char* text, bool textMono, const char* linkLabel,
              float width) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const float height = NoteLineHeight();
    ImGui::PushID(id);
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const ImVec2 max(min.x + width, min.y + height);
    ImGui::GetWindowDrawList()->AddRectFilled(min, max, U32(T::Surface2), 4.0f * s);
    const float midY = min.y + height * 0.5f;

    // The link at the right first, so the text knows where to stop
    bool clicked = false;
    float right = max.x - 10.0f * s;
    if (linkLabel && linkLabel[0]) {
        const float w = ButtonWidth(linkLabel, ButtonSize::Sm, false, false, ButtonVariant::Link);
        right -= w;
        ImGui::SetCursorScreenPos(ImVec2(right, midY - LineHeight(TextRole::Body) * 0.5f));
        clicked = Button(linkLabel, ButtonVariant::Link, ButtonSize::Sm);
        right -= 12.0f * s;
    }
    float x = min.x + 10.0f * s;
    if (caption && caption[0]) {
        TextAt(ImVec2(x, midY - LineHeight(TextRole::Caption) * 0.5f), TextRole::Caption, caption, 0.0f, T::TextMuted);
        x += TextWidth(TextRole::Caption, caption) + 8.0f * s;
    }
    if (text && text[0]) {
        const TextRole role = textMono ? TextRole::Number : TextRole::Body;
        TextAt(ImVec2(x, midY - LineHeight(role) * 0.5f), role, text, std::max(right - x, 1.0f),
               textMono ? T::TextPrimary : T::TextSecondary);
    }
    ImGui::SetCursorScreenPos(ImVec2(min.x, max.y));
    ImGui::Dummy(ImVec2(width, 0.0f));
    ImGui::PopID();
    return clicked;
}

bool EmptyNote(const char* id, const char* headline, const char* hint, const char* linkLabel, ImVec2 min,
               ImVec2 max) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const float gap = 6.0f * s;
    const bool hasHeadline = headline && headline[0];
    const bool hasHint = hint && hint[0];
    const bool hasLink = linkLabel && linkLabel[0];
    float height = 0.0f;
    if (hasHeadline) height += LineHeight(TextRole::Label);
    if (hasHint) height += (height > 0.0f ? gap : 0.0f) + LineHeight(TextRole::Body);
    if (hasLink) height += (height > 0.0f ? gap * 2.0f : 0.0f) + LineHeight(TextRole::Body);
    const float width = max.x - min.x;
    const float centreX = (min.x + max.x) * 0.5f;
    float y = std::floor(min.y + (max.y - min.y - height) * 0.5f);
    const auto centred = [&](TextRole role, const char* text, ImVec4 colour) {
        const float w = std::min(TextWidth(role, text), width);
        TextAt(ImVec2(std::floor(centreX - w * 0.5f), y), role, text, width, colour);
        y += LineHeight(role) + gap;
    };
    if (hasHeadline) centred(TextRole::Label, headline, T::TextSecondary);
    if (hasHint) centred(TextRole::Body, hint, T::TextMuted);
    bool clicked = false;
    if (hasLink) {
        ImGui::PushID(id);
        y += gap;
        const float w = ButtonWidth(linkLabel, ButtonSize::Sm, false, false, ButtonVariant::Link);
        ImGui::SetCursorScreenPos(ImVec2(std::floor(centreX - w * 0.5f), y));
        clicked = Button(linkLabel, ButtonVariant::Link, ButtonSize::Sm);
        ImGui::PopID();
    }
    return clicked;
}

// --- Breakdown lines ------------------------------------------------------------

float StatCellsHeight() {
    return 44.0f * ImGui::GetIO().FontGlobalScale;
}

void StatCells(const StatCell* cells, int count, float width) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const float height = StatCellsHeight();
    const ImVec2 min = ImGui::GetCursorScreenPos();
    if (count <= 0) {
        ImGui::Dummy(ImVec2(width, height));
        return;
    }
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float cellW = width / static_cast<float>(count);
    const float captionH = LineHeight(TextRole::Caption);
    const float valueH = LineHeight(TextRole::Number);
    const float top = min.y + (height - captionH - 4.0f * s - valueH) * 0.5f;
    for (int i = 0; i < count; ++i) {
        const float x = min.x + cellW * static_cast<float>(i);
        const float pad = i == 0 ? 0.0f : 12.0f * s;
        const float room = cellW - pad - 8.0f * s;
        if (i > 0) {
            const float lineX = std::floor(x) + 0.5f;
            draw->AddLine(ImVec2(lineX, min.y + 6.0f * s), ImVec2(lineX, min.y + height - 6.0f * s), U32(T::Divider));
        }
        if (cells[i].label) TextAt(ImVec2(x + pad, top), TextRole::Caption, cells[i].label, room, T::TextMuted);
        if (cells[i].value) {
            TextAt(ImVec2(x + pad, top + captionH + 4.0f * s), TextRole::Number, cells[i].value, room, T::TextPrimary);
        }
    }
    ImGui::Dummy(ImVec2(width, height));
}

bool LedgerGroup(const char* id, const char* label, int count, const char* const figures[],
                 const FigureColumn* columns, int figureCount, float width, float height, bool* open) {
    const float s = ImGui::GetIO().FontGlobalScale;
    ImGui::PushID(id);
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const ImVec2 max(min.x + width, min.y + height);
    const bool clicked = ImGui::InvisibleButton("##group", ImVec2(std::max(width, 1.0f), std::max(height, 1.0f)));
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(min, max, U32(hovered ? T::Surface2 : T::Surface0));
    const float midY = min.y + height * 0.5f;

    float x = min.x + 6.0f * s;
    if (open) {
        const float chevron = 10.0f * s;
        const ImU32 colour = U32(hovered ? T::TextPrimary : T::TextMuted);
        if (*open) icons::ChevronDown(draw, ImVec2(x, midY - chevron * 0.5f), chevron, colour);
        else icons::ChevronRight(draw, ImVec2(x, midY - chevron * 0.5f), chevron, colour);
        x += chevron + 6.0f * s;
    }
    const char* name = label ? label : "";
    TextAt(ImVec2(x, midY - LineHeight(TextRole::Caption) * 0.5f), TextRole::Caption, name, 0.0f,
           hovered ? T::TextPrimary : T::TextSecondary);
    x += TextWidth(TextRole::Caption, name) + 6.0f * s;
    if (count >= 0) {
        char number[16];
        std::snprintf(number, sizeof(number), "%d", count);
        TextAt(ImVec2(x, midY - LineHeight(TextRole::NumberSmall) * 0.5f), TextRole::NumberSmall, number, 0.0f,
               T::TextMuted);
    }

    float rights[kMaxLineFigures];
    figureCount = std::min(figureCount, kMaxLineFigures);
    lineFigureRights(columns, figureCount, width, rights);
    for (int i = 0; i < figureCount; ++i) {
        const char* figure = figures ? figures[i] : nullptr;
        if (!figure || !figure[0]) continue;
        const TextRole role = i == 0 ? TextRole::Number : TextRole::NumberSmall;
        TextAt(ImVec2(min.x + rights[i] - TextWidth(role, figure), midY - LineHeight(role) * 0.5f), role, figure, 0.0f,
               i == 0 ? T::TextSecondary : T::TextMuted);
    }
    if (clicked && open) *open = !*open;
    ImGui::SetCursorScreenPos(ImVec2(min.x, max.y));
    ImGui::Dummy(ImVec2(width, 0.0f));
    ImGui::PopID();
    return clicked;
}

ShareStripResult ShareStrip(const char* id, const SharePart* parts, int count, float width) {
    const float s = ImGui::GetIO().FontGlobalScale;
    ShareStripResult result;
    ImGui::PushID(id);
    const ImVec2 start = ImGui::GetCursorScreenPos();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    double total = 0.0;
    for (int i = 0; i < count; ++i) total += std::max(parts[i].amount, 0.0);
    if (total <= 0.0) {
        ImGui::PopID();
        return result;
    }

    // Which part the mouse is on last frame decides the fades this frame
    ImGuiStorage* storage = ImGui::GetStateStorage();
    const ImGuiID hoverKey = ImGui::GetID("##hovered");
    const int lifted = storage->GetInt(hoverKey, -1);
    const auto shown = [&](int i) {
        ImVec4 colour = parts[i].colour;
        if (lifted >= 0 && lifted != i) colour.w *= 0.35f;
        return colour;
    };

    // The bar: one piece per part, 2px apart
    const float barH = 6.0f * s;
    const float gap = 2.0f * s;
    int shownParts = 0;
    for (int i = 0; i < count; ++i) shownParts += parts[i].amount > 0.0 ? 1 : 0;
    const float room = width - gap * static_cast<float>(std::max(shownParts - 1, 0));
    float x = start.x;
    int hovered = -1;
    for (int i = 0; i < count; ++i) {
        if (parts[i].amount <= 0.0) continue;
        const float w = std::max(room * static_cast<float>(parts[i].amount / total), 2.0f * s);
        const ImVec2 a(x, start.y);
        const ImVec2 b(std::min(x + w, start.x + width), start.y + barH);
        draw->AddRectFilled(a, b, U32(shown(i)), 2.0f * s);
        ImGui::SetCursorScreenPos(ImVec2(a.x, a.y - 3.0f * s));
        ImGui::PushID(i);
        if (ImGui::InvisibleButton("##part", ImVec2(std::max(b.x - a.x, 1.0f), barH + 6.0f * s))) result.clicked = i;
        if (ImGui::IsItemHovered()) hovered = i;
        ImGui::PopID();
        x = b.x + gap;
    }

    // The legend under it: a square, the name and its share, wrapping
    const float lineH = 22.0f * s;
    const float square = 8.0f * s;
    float lx = start.x;
    float ly = start.y + barH + 6.0f * s;
    for (int i = 0; i < count; ++i) {
        if (parts[i].amount <= 0.0) continue;
        char share[16];
        std::snprintf(share, sizeof(share), "%.0f%%", parts[i].amount / total * 100.0);
        const char* label = parts[i].label ? parts[i].label : "";
        const bool on = lifted == i;
        const TextRole nameRole = on ? TextRole::Label : TextRole::Body;
        const float itemW = square + 6.0f * s + TextWidth(nameRole, label) + 6.0f * s +
                            TextWidth(TextRole::NumberSmall, share);
        if (lx > start.x && lx + itemW > start.x + width) {
            lx = start.x;
            ly += lineH;
        }
        const float midY = ly + lineH * 0.5f;
        ImGui::SetCursorScreenPos(ImVec2(lx, ly));
        ImGui::PushID(i + 1000);
        if (ImGui::InvisibleButton("##legend", ImVec2(itemW, lineH))) result.clicked = i;
        if (ImGui::IsItemHovered()) hovered = i;
        ImGui::PopID();
        const ImVec4 colour = shown(i);
        draw->AddRectFilled(ImVec2(lx, midY - square * 0.5f), ImVec2(lx + square, midY + square * 0.5f), U32(colour),
                            2.0f * s);
        float tx = lx + square + 6.0f * s;
        const ImVec4 nameColour = on ? T::TextPrimary : (lifted >= 0 ? T::TextMuted : T::TextSecondary);
        TextAt(ImVec2(tx, midY - LineHeight(nameRole) * 0.5f), nameRole, label, 0.0f, nameColour);
        tx += TextWidth(nameRole, label) + 6.0f * s;
        TextAt(ImVec2(tx, midY - LineHeight(TextRole::NumberSmall) * 0.5f), TextRole::NumberSmall, share, 0.0f,
               T::TextMuted);
        lx += itemW + 16.0f * s;
    }
    storage->SetInt(hoverKey, hovered);
    result.hovered = hovered;
    ImGui::SetCursorScreenPos(ImVec2(start.x, ly + lineH));
    ImGui::Dummy(ImVec2(width, 0.0f));
    ImGui::PopID();
    return result;
}

}  // namespace awlui
