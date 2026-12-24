#include "AwlUI/FightRow.h"
#include "AwlUI/Components.h"
#include "AwlUI/Icons.h"
#include "AwlUI/Text.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Widgets.h"

#include <imgui_internal.h>
#if AWOWLAB_UI_CAPTURE
#include "Core/ImGuiItemLog.h"
#endif

#include <algorithm>
#include <cstdio>

namespace awlui {

namespace T = theme;

namespace {

float scale() {
    return ImGui::GetIO().FontGlobalScale;
}

// Bars and the gaps between them
float barPitch() { return 8.0f * scale(); }
float barWidth() { return 6.0f * scale(); }

}  // namespace

int PullStripCapacity(float width) {
    return std::max(0, static_cast<int>((width + barPitch() - barWidth()) / barPitch()));
}

int PullStrip(ImVec2 pos, const PullMark* pulls, int count, float width, float height, int highlighted) {
    if (!pulls || count <= 0 || width <= 0.0f) return -1;
    const float s = scale();
    ImDrawList* draw = ImGui::GetWindowDrawList();

    // Every pull gets a bar: when they don't fit at full size the bars get
    // thinner, then lose their gaps, down to a pixel each
    float pitch = barPitch();
    float bar = barWidth();
    if (count > PullStripCapacity(width)) {
        pitch = width / static_cast<float>(count);
        bar = pitch >= 3.0f ? pitch * 0.75f : std::max(pitch, 1.0f);
    }

    int32_t longest = 1;
    for (int i = 0; i < count; ++i) longest = std::max(longest, pulls[i].durationMs);

    const float band = std::min(22.0f * s, height - 8.0f * s);
    const float bottom = pos.y + height * 0.5f + band * 0.5f;
    const float stripLeft = pos.x + width - ((count - 1) * pitch + bar);

    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const bool mouseInRow = mouse.y >= pos.y && mouse.y < pos.y + height;
    int underMouse = -1;
    for (int i = 0; i < count; ++i) {
        const float x = stripLeft + i * pitch;
        // The whole pitch and the row's height take the click, not just the bar
        const float reach = std::min(1.0f * s, (pitch - bar) * 0.5f);
        if (mouseInRow && mouse.x >= x - reach && mouse.x < x + bar + reach) {
            underMouse = i;
        }
    }

    for (int i = 0; i < count; ++i) {
        const float x = stripLeft + i * pitch;
        const float h = std::max(4.0f * s, band * static_cast<float>(pulls[i].durationMs) / longest);
        const ImVec2 min(x, bottom - h);
        const ImVec2 max(x + bar, bottom);
        const bool lit = i == underMouse || i == highlighted;
        ImVec4 colour = pulls[i].kill ? T::PullKill : T::PullWipe;
        if (lit && !pulls[i].kill) colour = T::TextSecondary;
        const float rounding = bar >= 3.0f ? 1.0f * s : 0.0f;
        if (pulls[i].ready) {
            draw->AddRectFilled(min, max, ImGui::GetColorU32(colour), rounding);
        } else if (bar >= 3.0f) {
            // Not downloaded yet: the outline of the bar it will be
            draw->AddRect(min, max, ImGui::GetColorU32(colour), rounding, 0, 1.0f * s);
        } else {
            // Too thin for an outline: a faint bar
            colour.w *= 0.35f;
            draw->AddRectFilled(min, max, ImGui::GetColorU32(colour));
        }
        if (lit) {
            const float out = 2.0f * s;
            draw->AddRect(ImVec2(min.x - out, min.y - out), ImVec2(max.x + out, max.y + out),
                          ImGui::GetColorU32(T::TextPrimary), 2.0f * s, 0, 1.0f);
        }
    }
    return underMouse;
}

FightRowLayout LayoutFightRow(float width, const FightRowColumns& columns) {
    const float s = scale();
    FightRowLayout at;
    // From the right edge: played, length, result, strip, count, group
    float x = width - 12.0f * s;
    at.timeRight = x;
    x -= columns.time + 20.0f * s;
    at.durationRight = x;
    if (columns.duration > 0.0f) x -= columns.duration + 24.0f * s;
    if (columns.result > 0.0f) {
        at.result = x - columns.result;
        x = at.result - 24.0f * s;
    } else {
        at.result = x;
    }
    at.stripRight = x;
    if (columns.strip > 0.0f) x -= columns.strip + 8.0f * s;
    at.countRight = x;
    if (columns.count > 0.0f) x -= columns.count + 24.0f * s;
    at.group = x - columns.group;
    if (columns.group > 0.0f) x = at.group - 24.0f * s;
    at.badge = 12.0f * s;
    at.name = at.badge + columns.badge;
    at.nameRight = x;
    return at;
}

FightRowResult FightRow(const char* id, const FightRowData& row, float width, float height,
                        const FightRowColumns& columns, const char* replayLabel,
                        bool showMenu) {
    FightRowResult result;
    const float s = scale();
    ImGui::PushID(id);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const ImVec2 max(min.x + width, min.y + height);
    const float midY = min.y + height * 0.5f;
    const FightRowLayout at = LayoutFightRow(width, columns);

    // The row is one button; the actions drawn over it take the mouse first
    ImGui::SetNextItemAllowOverlap();
    const bool clicked = ImGui::InvisibleButton(id, ImVec2(width, height), ImGuiButtonFlags_EnableNav);
    const bool held = ImGui::IsItemActive();
    const bool focused = ImGui::IsItemFocused();
    const bool showFocus = detail::ItemShowsFocus();
    // Not while the keyboard is in use, as for ImGui's own items
    const bool rowHovered = !ImGui::GetCurrentContext()->NavHighlightItemUnderNav && ImGui::IsMouseHoveringRect(min, max) &&
                            ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    if (rowHovered && !row.missing && !row.inert) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

    // Keyboard: Left and Right walk the bars, Shift+F10 is the menu
    ImGuiStorage* storage = ImGui::GetStateStorage();
    const ImGuiID walkKey = ImGui::GetID("##walk");
    int walked = focused ? storage->GetInt(walkKey, -1) : -1;
    if (focused && row.pullCount > 0) {
        // Left and Right stay on the row rather than moving to the next item
        constexpr ImGuiKey kWalkKeys[] = {ImGuiKey_LeftArrow, ImGuiKey_RightArrow};
        detail::ClaimKeys(kWalkKeys, 2);
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) walked = walked < 0 ? row.pullCount - 1 : std::max(0, walked - 1);
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) walked = walked < 0 ? row.pullCount - 1 : std::min(row.pullCount - 1, walked + 1);
        storage->SetInt(walkKey, walked);
        if (showMenu && ImGui::IsKeyPressed(ImGuiKey_F10) && ImGui::GetIO().KeyShift) {
            // From the keyboard the menu opens under the row's right end
            result.action = FightRowAction::Menu;
            result.menuMin = ImVec2(min.x + width - 12.0f * s, min.y);
            result.menuMax = ImVec2(min.x + width - 12.0f * s, min.y + height);
        }
    } else if (!focused) {
        storage->SetInt(walkKey, -1);
    }

    // A flat band across the row while it is hovered or focused; keyboard
    // focus adds an accent edge on the left, the way a selected line is
    // marked in a log
    const bool lit = (rowHovered || showFocus) && !row.inert;
    if (lit) {
        draw->AddRectFilled(min, max, ImGui::GetColorU32(held ? T::Surface2 : T::Surface1));
    }
    if (showFocus) {
        draw->AddRectFilled(min, ImVec2(min.x + 2.0f * s, max.y), ImGui::GetColorU32(T::Accent));
    }
    draw->AddLine(ImVec2(min.x, max.y - 0.5f), ImVec2(max.x, max.y - 0.5f), ImGui::GetColorU32(T::Divider));

    // Difficulty, then the name with its source after it. The source gives
    // way first when the column is short.
    const float lineH = LineHeight(TextRole::Subheading);
    const float textY = midY - lineH * 0.5f;
    TextAt(ImVec2(min.x + at.badge, textY), TextRole::Subheading, row.badge, columns.badge,
           row.missing ? T::TextDisabled : row.badgeColour);
    const float nameX = min.x + at.name;
    const float nameRoom = std::max(at.nameRight - at.name, 0.0f);
    const float sourceX = nameX + TextWidth(row.nameIsWhen ? TextRole::Body : TextRole::Subheading, row.name) +
                          10.0f * s;
    const float sourceRoom = min.x + at.nameRight - sourceX;
    if (row.nameIsWhen) {
        TextAt(ImVec2(nameX, midY - LineHeight(TextRole::Body) * 0.5f), TextRole::Body, row.name, nameRoom,
               row.missing ? T::TextDisabled : T::TextSecondary);
    } else {
        TextAt(ImVec2(nameX, textY), TextRole::Subheading, row.name, nameRoom,
               row.missing ? T::TextDisabled : T::TextPrimary);
    }
    if (row.source && row.source[0] && sourceRoom > 40.0f * s) {
        TextAt(ImVec2(sourceX, midY - LineHeight(TextRole::Muted) * 0.5f), TextRole::Muted, row.source, sourceRoom,
               row.missing ? T::Warn : T::TextMuted);
    }

    // The group, tanks and healers first; a dash where it isn't known
    if (columns.group > 0.0f) {
        const float groupX = min.x + at.group;
        const float groupTop = midY - ColourMarksHeight(2, columns.groupSmall) * 0.5f;
        if (!row.group.empty()) {
            DrawGroupMarks(ImVec2(groupX, groupTop), row.group, columns.groupLeft, columns.groupSmall);
        } else {
            static constexpr char kDash[] = "\xE2\x80\x93";
            TextAt(ImVec2(groupX + columns.groupLeft + GroupMarksGap(), midY - LineHeight(TextRole::Body) * 0.5f),
                   TextRole::Body, kDash, 0.0f, T::TextDisabled);
        }
        const ImVec2 mouse = ImGui::GetMousePos();
        result.groupHovered = rowHovered && mouse.x >= groupX - 4.0f * s && mouse.x <= groupX + columns.group + 4.0f * s;
    }

    // Pull count, then a bar per pull
    if (columns.count > 0.0f && row.count) {
        const float w = TextWidth(TextRole::Number, row.count);
        TextAt(ImVec2(min.x + at.countRight - w, midY - LineHeight(TextRole::Number) * 0.5f), TextRole::Number,
               row.count);
    }
    int barUnderMouse = -1;
    if (columns.strip > 0.0f) {
        barUnderMouse = PullStrip(ImVec2(min.x + at.stripRight - columns.strip, min.y), row.pulls, row.pullCount,
                                  columns.strip, height, walked);
        if (!rowHovered) barUnderMouse = -1;
    }

    float actionsLeft = max.x;
    if (lit) {
        // Replay, Play Along and the menu take the place of the last columns.
        // A row whose source is gone keeps only the menu.
        const float side = T::ControlHeight * s;
        const float moreX = showMenu ? max.x - 12.0f * s - side : max.x - 12.0f * s + 8.0f * s;
        const float replayW = ButtonWidth(replayLabel);
        const float replayX = moreX - 8.0f * s - replayW;
        actionsLeft = row.missing ? (showMenu ? moreX : max.x) : replayX;
        const float buttonY = midY - side * 0.5f;
        if (!row.missing) {
            ImGui::SetCursorScreenPos(ImVec2(replayX, buttonY));
            if (Button(replayLabel)) result.action = FightRowAction::Replay;
        }
        if (showMenu) {
            ImGui::SetCursorScreenPos(ImVec2(moreX, buttonY));
            if (Button("##more", ButtonVariant::Ghost, ButtonSize::Md, ImVec2(side, side), icons::More)) {
                result.action = FightRowAction::Menu;
                result.menuMin = ImGui::GetItemRectMin();
                result.menuMax = ImGui::GetItemRectMax();
            }
        }
    } else {
        // Result, length and when. With no room for the word, the length
        // takes its colour.
        const ImVec4 resultColour = row.success ? T::Success : T::TextMuted;
        if (columns.result > 0.0f) {
            TextAt(ImVec2(min.x + at.result, midY - LineHeight(TextRole::Body) * 0.5f), TextRole::Body, row.result,
                   columns.result, resultColour);
        }
        if (columns.duration > 0.0f) {
            const float w = TextWidth(TextRole::Number, row.duration);
            const ImVec4 colour = columns.result > 0.0f ? T::TextSecondary
                                                         : (row.success ? T::Success : T::TextSecondary);
            TextAt(ImVec2(min.x + at.durationRight - w, midY - LineHeight(TextRole::Number) * 0.5f), TextRole::Number,
                   row.duration, 0.0f, colour);
        }
        const float timeW = TextWidth(TextRole::Number, row.time);
        TextAt(ImVec2(min.x + at.timeRight - timeW, midY - LineHeight(TextRole::Number) * 0.5f), TextRole::Number,
               row.time, 0.0f, T::TextMuted);
    }

    // A faded row: the page colour over it, and its edge mark on top
    if (row.dimmed) {
        draw->AddRectFilled(min, max, ImGui::GetColorU32(T::scrim(0.6f)));
    }
    if (row.edge.w > 0.0f) {
        draw->AddRectFilled(min, ImVec2(min.x + 2.0f * s, max.y), ImGui::GetColorU32(row.edge));
    }

    // Clicks on the row itself: a bar opens that pull, anywhere else the
    // caller's choice
    const bool overActions = ImGui::GetIO().MousePos.x >= actionsLeft;
    if (barUnderMouse >= 0 && overActions) barUnderMouse = -1;
    result.hoveredPull = barUnderMouse >= 0 ? barUnderMouse : walked;
    result.bodyHovered = rowHovered && barUnderMouse < 0 && !overActions;
    if (!result.bodyHovered) result.groupHovered = false;
    // A tooltip about the row only after the mouse has rested on it
    const ImGuiID restKey = ImGui::GetID("##rest");
    const float now = static_cast<float>(ImGui::GetTime());
    if (!result.bodyHovered) {
        storage->SetFloat(restKey, -1.0f);
    } else {
        float since = storage->GetFloat(restKey, -1.0f);
        if (since < 0.0f) {
            since = now;
            storage->SetFloat(restKey, since);
        }
        result.bodyTooltip = now - since >= 0.5f;
    }
    if (clicked && !row.missing && !row.inert && result.action == FightRowAction::None) {
        const int pull = barUnderMouse >= 0 ? barUnderMouse : (ImGui::IsMouseReleased(0) ? -1 : walked);
        if (pull >= 0) {
            result.action = FightRowAction::OpenPull;
            result.pull = pull;
        } else {
            result.action = FightRowAction::Open;
        }
    }

    ImGui::SetCursorScreenPos(min);
    ImGui::Dummy(ImVec2(width, height));
    ImGui::PopID();
    return result;
}

void FightRowHeader(const FightRowColumns& columns, const FightRowLabels& labels, float width, float height) {
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const FightRowLayout at = LayoutFightRow(width, columns);
    const float y = min.y + (height - LineHeight(TextRole::Caption)) * 0.5f;
    const auto left = [&](float x, const char* text) {
        if (text) TextAt(ImVec2(min.x + x, y), TextRole::Caption, text);
    };
    const auto right = [&](float x, const char* text) {
        if (text) TextAt(ImVec2(min.x + x - TextWidth(TextRole::Caption, text), y), TextRole::Caption, text);
    };
    left(at.name, labels.fight);
    if (columns.group > 0.0f) left(at.group, labels.group);
    if (columns.count > 0.0f) right(at.countRight, labels.pulls);
    if (columns.result > 0.0f) left(at.result, labels.result);
    if (columns.duration > 0.0f) right(at.durationRight, labels.length);
    right(at.timeRight, labels.played);
    ImGui::GetWindowDrawList()->AddLine(ImVec2(min.x, min.y + height - 0.5f),
                                        ImVec2(min.x + width, min.y + height - 0.5f),
                                        ImGui::GetColorU32(T::BorderSubtle));
    ImGui::Dummy(ImVec2(width, height));
}

bool GroupHeader(const char* id, const char* name, const char* summary, const FightRowColumns& columns,
                 float width, float height, bool expanded) {
    const float s = scale();
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const FightRowLayout at = LayoutFightRow(width, columns);
    const float midY = pos.y + height * 0.5f;

    const bool clicked = ImGui::InvisibleButton(id, ImVec2(width, height), ImGuiButtonFlags_EnableNav);
#if AWOWLAB_UI_CAPTURE
    imgui_item_log::labelLastItem(name);
#endif
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (ImGui::IsItemHovered()) {
        draw->AddRectFilled(pos, ImVec2(pos.x + width, pos.y + height), ImGui::GetColorU32(T::Surface1));
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    }
    if (detail::ItemShowsFocus()) {
        draw->AddRectFilled(pos, ImVec2(pos.x + 2.0f * s, pos.y + height), ImGui::GetColorU32(T::Accent));
    }
    const float chevron = 14.0f * s;
    const ImVec2 chevronAt(pos.x + at.badge, midY - chevron * 0.5f);
    if (expanded) {
        icons::ChevronDown(draw, chevronAt, chevron, ImGui::GetColorU32(T::TextSecondary));
    } else {
        icons::ChevronRight(draw, chevronAt, chevron, ImGui::GetColorU32(T::TextMuted));
    }
    const float nameX = pos.x + at.name;
    TextAt(ImVec2(nameX, midY - LineHeight(TextRole::Subheading) * 0.5f), TextRole::Subheading, name,
           at.nameRight - at.name);
    float ruleRight = pos.x + at.timeRight;
    if (summary && summary[0]) {
        ruleRight -= TextWidth(TextRole::NumberSmall, summary);
        TextAt(ImVec2(ruleRight, midY - LineHeight(TextRole::NumberSmall) * 0.5f), TextRole::NumberSmall, summary);
        ruleRight -= 12.0f * s;
    }
    const float ruleLeft = nameX + TextWidth(TextRole::Subheading, name) + 12.0f * s;
    if (ruleRight > ruleLeft) {
        draw->AddLine(ImVec2(ruleLeft, midY), ImVec2(ruleRight, midY), ImGui::GetColorU32(T::Divider));
    }
    // A collapsed heading is ruled underneath, like a row
    if (!expanded) {
        draw->AddLine(ImVec2(pos.x, pos.y + height - 0.5f), ImVec2(pos.x + width, pos.y + height - 0.5f),
                      ImGui::GetColorU32(T::Divider));
    }
    ImGui::SetCursorScreenPos(ImVec2(pos.x, pos.y + height));
    return clicked;
}

void ListDayHeader(const char* text, const char* summary, float height) {
    const float s = scale();
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const float labelX = pos.x + 12.0f * s;
    TextAt(ImVec2(labelX, pos.y + (height - LineHeight(TextRole::Caption)) * 0.5f), TextRole::Caption, text, 0.0f,
           T::TextSecondary);
    float ruleRight = pos.x + width - 12.0f * s;
    if (summary && summary[0]) {
        ruleRight -= TextWidth(TextRole::NumberSmall, summary);
        TextAt(ImVec2(ruleRight, pos.y + (height - LineHeight(TextRole::NumberSmall)) * 0.5f), TextRole::NumberSmall,
               summary);
        ruleRight -= 12.0f * s;
    }
    const float ruleLeft = labelX + TextWidth(TextRole::Caption, text) + 12.0f * s;
    if (ruleRight > ruleLeft) {
        const float midY = pos.y + height * 0.5f;
        ImGui::GetWindowDrawList()->AddLine(ImVec2(ruleLeft, midY), ImVec2(ruleRight, midY),
                                            ImGui::GetColorU32(T::Divider));
    }
    ImGui::Dummy(ImVec2(width, height));
}

}  // namespace awlui
