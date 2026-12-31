#include "AwlUI/Components.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Widgets.h"

#include <imgui_internal.h>
#if AWOWLAB_UI_CAPTURE
#include "Core/ImGuiItemLog.h"
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

namespace awlui {

namespace {

// Tooltips wrap at this many font sizes
constexpr float kTooltipWrapEms = 28.0f;

// Dialogs never cover more of the window than this
constexpr float kModalMaxFraction = 0.9f;

void pushTooltipStyle() {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(theme::SpaceM, theme::SpaceS));
    ImGui::PushStyleColor(ImGuiCol_PopupBg, theme::Surface2);
    ImGui::PushStyleColor(ImGuiCol_Border, theme::BorderStrong);
}

void popTooltipStyle() {
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar();
}

}  // namespace

// --- Tooltips ----------------------------------------------------------------

void ItemTooltip(const char* text) {
    if (!text || !*text) return;
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) return;
    pushTooltipStyle();
    if (ImGui::BeginTooltip()) {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * kTooltipWrapEms);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
    popTooltipStyle();
}

bool BeginRichTooltip() {
    if (!ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) return false;
    return BeginRichTooltipNow();
}

bool BeginRichTooltipNow() {
    pushTooltipStyle();
    if (!ImGui::BeginTooltip()) {
        popTooltipStyle();
        return false;
    }
    ImGui::PushTextWrapPos(ImGui::GetFontSize() * kTooltipWrapEms);
    return true;
}

bool BeginRichTooltipLeftOf(ImVec2 topRight, float width) {
    ImGui::SetNextWindowPos(topRight, ImGuiCond_Always, ImVec2(1.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(width, 0.0f), ImGuiCond_Always);
    pushTooltipStyle();
    if (!ImGui::BeginTooltip()) {
        popTooltipStyle();
        return false;
    }
    ImGui::PushTextWrapPos(0.0f);
    return true;
}

void EndRichTooltip() {
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
    popTooltipStyle();
}

void ShowTooltip(const char* text) {
    if (!text || !*text) return;
    pushTooltipStyle();
    if (ImGui::BeginTooltip()) {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * kTooltipWrapEms);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
    popTooltipStyle();
}

void HelpMarker(const char* text) {
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Text, theme::TextMuted);
    ImGui::TextUnformatted("(?)");
    ImGui::PopStyleColor();
    ItemTooltip(text);
}

// --- Layout ------------------------------------------------------------------

void Gap(float height) {
    ImGui::Dummy(ImVec2(0.0f, height));
}

void SameLineGap(float width) {
    ImGui::SameLine(0.0f, width);
}

bool BeginCard(const char* id, ImVec2 size) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, theme::Surface1);
    ImGui::PushStyleColor(ImGuiCol_Border, theme::BorderSubtle);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, theme::RadiusCard);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(theme::SpaceL, theme::SpaceM));
    ImGuiChildFlags childFlags = ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding;
    if (size.y <= 0.0f) childFlags |= ImGuiChildFlags_AutoResizeY;
    return ImGui::BeginChild(id, size, childFlags);
}

bool BeginCard(const char* id, ImVec2 size, CardStyle style, float padding) {
    const bool raised = style == CardStyle::Raised;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, raised ? theme::Surface1 : ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Border, raised ? theme::BorderSubtle : theme::BorderStrong);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, theme::RadiusCard);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(padding, padding));
    ImGuiChildFlags childFlags = ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding;
    if (size.y <= 0.0f) childFlags |= ImGuiChildFlags_AutoResizeY;
    return ImGui::BeginChild(id, size, childFlags, ImGuiWindowFlags_NoScrollbar);
}

void InfoStrip(IconFn icon, const char* text, float height) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const ImVec2 max(min.x + width, min.y + height);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(min, max, ImGui::GetColorU32(theme::Surface1), theme::RadiusCard);
    draw->AddRect(min, max, ImGui::GetColorU32(theme::BorderSubtle), theme::RadiusCard);
    const float iconSize = 20.0f * s;
    icon(draw, ImVec2(min.x + 20.0f * s, min.y + (height - iconSize) * 0.5f), iconSize,
         ImGui::GetColorU32(theme::TextMuted));
    const float textX = min.x + 52.0f * s;
    TextAt(ImVec2(textX, min.y + (height - LineHeight(TextRole::Muted)) * 0.5f), TextRole::Muted, text,
           max.x - textX - 20.0f * s);
    ImGui::Dummy(ImVec2(width, height));
}

void IconTitle(IconFn icon, const char* title, float height, bool enabled) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const float iconSize = 20.0f * s;
    icon(ImGui::GetWindowDrawList(), ImVec2(pos.x, pos.y + (height - iconSize) * 0.5f), iconSize,
         ImGui::GetColorU32(enabled ? theme::TextSecondary : theme::TextDisabled));
    const float indent = 28.0f * s;
    const float lineH = LineHeight(TextRole::Subheading);
    TextAt(ImVec2(pos.x + indent, pos.y + (height - lineH) * 0.5f), TextRole::Subheading, title,
           0.0f, enabled ? theme::TextPrimary : theme::TextDisabled);
    ImGui::Dummy(ImVec2(indent + TextWidth(TextRole::Subheading, title), height));
}

void Divider(float gap) {
    // From the bottom of the last item rather than past its spacing
    ImVec2 pos = ImGui::GetCursorScreenPos();
    pos.y -= ImGui::GetStyle().ItemSpacing.y;
    const float width = ImGui::GetContentRegionAvail().x;
    const float y = pos.y + gap;
    ImGui::GetWindowDrawList()->AddLine(ImVec2(pos.x, y), ImVec2(pos.x + width, y),
                                        ImGui::GetColorU32(theme::Divider), 1.0f);
    ImGui::SetCursorScreenPos(ImVec2(pos.x, y + 1.0f + gap));
}

void PointerNotch(ImVec2 tip, float height) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const float depth = 8.0f * s;
    // From one pixel inside the window's edge, so it covers the border there
    const ImVec2 top(tip.x - depth - 1.0f, tip.y - height * 0.5f);
    const ImVec2 bottom(tip.x - depth - 1.0f, tip.y + height * 0.5f);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->PushClipRectFullScreen();
    draw->AddTriangleFilled(top, tip, bottom, ImGui::GetColorU32(theme::Surface1));
    draw->AddLine(ImVec2(top.x + 1.0f, top.y), tip, ImGui::GetColorU32(theme::BorderStrong));
    draw->AddLine(tip, ImVec2(bottom.x + 1.0f, bottom.y), ImGui::GetColorU32(theme::BorderStrong));
    draw->PopClipRect();
}

void PopupBelowLastItem(bool alignRight) {
    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();
    ImGui::SetNextWindowPos(ImVec2(alignRight ? max.x : min.x, max.y + 4.0f), ImGuiCond_Appearing,
                            ImVec2(alignRight ? 1.0f : 0.0f, 0.0f));
}

bool BeginPanelPopup(const char* id, float width, float padding) {
    ImGui::SetNextWindowSize(ImVec2(width, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(padding, padding));
    const bool open = ImGui::BeginPopup(id);
    ImGui::PopStyleVar();
    return open;
}

bool BeginPanelPopup(const char* id, ImVec2 anchorMin, ImVec2 anchorMax, float width, float padding, float maxHeight,
                     MenuAlign align) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float above = anchorMin.y - viewport->WorkPos.y;
    const float below = viewport->WorkPos.y + viewport->WorkSize.y - anchorMax.y;
    const bool upward = above > below;
    const bool right = align == MenuAlign::Right;
    const float gap = (upward ? 8.0f : 4.0f) * s;
    // Never out of the window on either side
    const float x = right ? std::max(anchorMax.x, viewport->WorkPos.x + width + 8.0f * s) : std::min(anchorMin.x, viewport->WorkPos.x + viewport->WorkSize.x - width - 8.0f * s);
    const float y = upward ? anchorMin.y - gap : anchorMax.y + gap;
    ImGui::SetNextWindowPos(ImVec2(x, y), ImGuiCond_Always, ImVec2(right ? 1.0f : 0.0f, upward ? 1.0f : 0.0f));
    const float room = std::max(80.0f * s, (upward ? above : below) - gap - 8.0f * s);
    ImGui::SetNextWindowSizeConstraints(ImVec2(width, 0.0f), ImVec2(width, std::min(maxHeight, room)));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(padding, padding));
    const bool open = ImGui::BeginPopup(id, ImGuiWindowFlags_AlwaysAutoResize);
    ImGui::PopStyleVar();
    return open;
}

void EndPanelPopup() {
    ImGui::EndPopup();
}

namespace {

constexpr float kChipHeight = 26.0f;
constexpr float kChipGap = 6.0f;

float chipWidth(const char* name, float maxNameWidth) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const float nameW = std::min(TextWidth(TextRole::Body, name), maxNameWidth * s);
    return (10.0f + 6.0f + 6.0f + 12.0f) * s + nameW;
}

}  // namespace

float NameChipsHeight(const char* const names[], int count, float width, float maxNameWidth) {
    if (count <= 0) return 0.0f;
    const float s = ImGui::GetIO().FontGlobalScale;
    int lines = 1;
    float x = 0.0f;
    for (int i = 0; i < count; ++i) {
        const float w = chipWidth(names[i] ? names[i] : "", maxNameWidth);
        if (x > 0.0f && x + w > width + 0.5f) {
            ++lines;
            x = 0.0f;
        }
        x += w + kChipGap * s;
    }
    return static_cast<float>(lines) * kChipHeight * s + static_cast<float>(lines - 1) * kChipGap * s;
}

int NameChips(const char* id, const char* const names[], const ImVec4* colours, int count, float width,
              float maxNameWidth) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const float h = kChipHeight * s;
    const float gap = kChipGap * s;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    ImGui::PushID(id);
    int clicked = -1;
    float x = start.x;
    float y = start.y;
    for (int i = 0; i < count; ++i) {
        const char* name = names[i] ? names[i] : "";
        const float w = chipWidth(name, maxNameWidth);
        if (x > start.x && x + w > start.x + width + 0.5f) {
            x = start.x;
            y += h + gap;
        }
        const ImVec2 min(x, y);
        const ImVec2 max(x + w, y + h);
        ImGui::SetCursorScreenPos(min);
        ImGui::PushID(i);
        if (ImGui::InvisibleButton(name[0] ? name : "##chip", ImVec2(w, h), ImGuiButtonFlags_EnableNav)) clicked = i;
        const bool hovered = ImGui::IsItemHovered();
        const bool focused = detail::ItemShowsFocus();
        ImGui::PopID();
        const float radius = h * 0.5f;
        draw->AddRectFilled(min, max, ImGui::GetColorU32(hovered ? theme::Surface3 : theme::Surface2), radius);
        if (hovered) draw->AddRect(min, max, ImGui::GetColorU32(theme::TextSecondary), radius, 0, 1.0f * s);
        if (focused) detail::FocusRing(min, max, radius);
        const ImVec4 dot = colours ? colours[i] : theme::TextMuted;
        draw->AddCircleFilled(ImVec2(min.x + 13.0f * s, min.y + h * 0.5f), 3.0f * s, ImGui::GetColorU32(dot));
        TextAt(ImVec2(min.x + 22.0f * s, min.y + (h - LineHeight(TextRole::Body)) * 0.5f), TextRole::Body, name,
               maxNameWidth * s, hovered ? theme::TextPrimary : theme::TextSecondary);
        if (hovered && TextWidth(TextRole::Body, name) > maxNameWidth * s) ShowTooltip(name);
        x += w + gap;
    }
    ImGui::PopID();
    const float taken = count > 0 ? y + h - start.y : 0.0f;
    ImGui::SetCursorScreenPos(start);
    ImGui::Dummy(ImVec2(width, taken));
    return clicked;
}

void EndCard() {
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
}

void SectionHeading(const char* text) {
    Subheading(text);
    ImGui::PushStyleColor(ImGuiCol_Separator, theme::BorderStrong);
    ImGui::Separator();
    ImGui::PopStyleColor();
    Gap(theme::SpaceXS);
}

void BeginCentered(const char* id) {
    ImGui::PushID(id);
    const float width = ImGui::GetStateStorage()->GetFloat(ImGui::GetID("##awlui_centered"), 0.0f);
    const float avail = ImGui::GetContentRegionAvail().x;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, (avail - width) * 0.5f));
    ImGui::BeginGroup();
}

void EndCentered() {
    ImGui::EndGroup();
    ImGui::GetStateStorage()->SetFloat(ImGui::GetID("##awlui_centered"), ImGui::GetItemRectSize().x);
    ImGui::PopID();
}

// --- Dialogs -----------------------------------------------------------------

void OpenModal(const char* id) {
    // BeginModal labels the dialog "title###id", and ImGui hashes the "###"
    // with the id, so open it under the same name
    char name[256];
    std::snprintf(name, sizeof(name), "###%s", id);
    ImGui::OpenPopup(name);
}

bool BeginModal(const char* id, const char* title, ImVec2 preferredSize) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const ImVec2 maxSize(viewport->WorkSize.x * kModalMaxFraction,
                         viewport->WorkSize.y * kModalMaxFraction);

    ImGui::SetNextWindowPos(viewport->GetWorkCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (preferredSize.x > 0.0f && preferredSize.y > 0.0f) {
        ImGui::SetNextWindowSize(ImVec2(std::min(preferredSize.x, maxSize.x),
                                        std::min(preferredSize.y, maxSize.y)),
                                 ImGuiCond_Appearing);
    }
    ImGui::SetNextWindowSizeConstraints(ImVec2(0.0f, 0.0f), maxSize);

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(theme::SpaceXL, theme::SpaceL));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, theme::RadiusCard);
    ImGui::PushStyleColor(ImGuiCol_PopupBg, theme::Surface1);
    ImGui::PushStyleColor(ImGuiCol_ModalWindowDimBg, ImVec4(0.0f, 0.0f, 0.0f, 0.55f));

    // The title is the window's label; the id after ### keeps it stable
    // when the title is translated
    char label[256];
    std::snprintf(label, sizeof(label), "%s###%s", title ? title : "", id);
    const ImGuiWindowFlags flags = (preferredSize.x > 0.0f && preferredSize.y > 0.0f)
        ? ImGuiWindowFlags_None
        : ImGuiWindowFlags_AlwaysAutoResize;
    const bool open = ImGui::BeginPopupModal(label, nullptr, flags);

    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(2);

    if (open && ImGui::IsKeyPressed(ImGuiKey_Escape) && !ImGui::IsAnyItemActive()) {
        ImGui::CloseCurrentPopup();
    }
    return open;
}

void EndModal() {
    ImGui::EndPopup();
}

void CloseModal() {
    ImGui::CloseCurrentPopup();
}

ConfirmResult Confirm(const char* id,
                      const char* title,
                      const char* message,
                      const char* confirmLabel,
                      const char* cancelLabel,
                      bool destructive) {
    ConfirmResult result = ConfirmResult::None;
    if (!BeginModal(id, title)) return result;

    ImGui::PushTextWrapPos(ImGui::GetFontSize() * kTooltipWrapEms);
    ImGui::TextUnformatted(message);
    ImGui::PopTextWrapPos();
    Gap(theme::SpaceL);

    if (Button(confirmLabel, destructive ? ButtonVariant::Danger : ButtonVariant::Primary)) {
        result = ConfirmResult::Confirmed;
        CloseModal();
    }
    SameLineGap();
    if (Button(cancelLabel, ButtonVariant::Ghost)) {
        result = ConfirmResult::Cancelled;
        CloseModal();
    }
    EndModal();
    return result;
}

// --- Feedback ----------------------------------------------------------------

bool ProgressCard(const char* title, const char* message, float progress, const char* cancelLabel) {
    bool cancelled = false;
    if (BeginCard("##awlui_progress")) {
        Subheading(title);
        Gap(theme::SpaceXS);
        if (progress < 0.0f) {
            Spinner(message);
        } else {
            Muted(message);
            Gap(theme::SpaceXS);
            ImGui::PushStyleColor(ImGuiCol_PlotHistogram, theme::Accent);
            ImGui::PushStyleColor(ImGuiCol_FrameBg, theme::Surface2);
            ImGui::ProgressBar(std::clamp(progress, 0.0f, 1.0f), ImVec2(-1.0f, theme::SpaceS), "");
            ImGui::PopStyleColor(2);
        }
        if (cancelLabel) {
            Gap(theme::SpaceS);
            cancelled = Button(cancelLabel, ButtonVariant::Ghost, ButtonSize::Sm);
        }
    }
    EndCard();
    return cancelled;
}

bool Banner(Status status, const char* text, const char* dismissLabel) {
    bool dismissed = false;
    ImGui::PushID(text);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, statusTint(status));
    ImGui::PushStyleColor(ImGuiCol_Border, statusColour(status));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, theme::RadiusControl);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(theme::SpaceM, theme::SpaceS));
    if (ImGui::BeginChild("##awlui_banner", ImVec2(0.0f, 0.0f),
                          ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY |
                          ImGuiChildFlags_AlwaysUseWindowPadding)) {
        ImGui::PushTextWrapPos(dismissLabel ? ImGui::GetContentRegionAvail().x * 0.8f : 0.0f);
        TextStatus(status, "%s", text);
        ImGui::PopTextWrapPos();
        if (dismissLabel) {
            ImGui::SameLine(ImGui::GetContentRegionAvail().x * 0.8f + theme::SpaceM);
            dismissed = Button(dismissLabel, ButtonVariant::Ghost, ButtonSize::Sm);
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
    ImGui::PopID();
    return dismissed;
}

BannerResult Banner(Status status, const char* text, const char* actionLabel,
                    const char* dismissLabel, float width) {
    BannerResult result = BannerResult::None;
    const float s = ImGui::GetIO().FontGlobalScale;
    const float height = 40.0f * s;
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const ImVec2 max(min.x + width, min.y + height);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(min, max, ImGui::GetColorU32(statusTint(status)), theme::RadiusCard);
    // A bar of the status colour down the left edge
    draw->AddRectFilled(min, ImVec2(min.x + 3.0f, max.y), ImGui::GetColorU32(statusColour(status)),
                        theme::RadiusCard, ImDrawFlags_RoundCornersLeft);

    ImGui::PushID(text);
    // Buttons from the right edge inwards
    const float pad = theme::SpaceM;
    float right = max.x - pad;
    const float buttonY = min.y + (height - theme::ControlHeight * s) * 0.5f;
    if (dismissLabel) {
        right -= ButtonWidth(dismissLabel, ButtonSize::Md, false, false, ButtonVariant::Ghost);
        ImGui::SetCursorScreenPos(ImVec2(right, buttonY));
        if (Button(dismissLabel, ButtonVariant::Ghost)) result = BannerResult::Dismissed;
        right -= theme::SpaceS;
    }
    if (actionLabel) {
        right -= ButtonWidth(actionLabel);
        ImGui::SetCursorScreenPos(ImVec2(right, buttonY));
        if (Button(actionLabel, ButtonVariant::Secondary)) result = BannerResult::Action;
        right -= theme::SpaceS;
    }

    const float textX = min.x + 3.0f + pad;
    float kept = 0.0f;
    const char* cut = EllipsisCut(text, right - textX - pad, &kept);
    const float textY = min.y + (height - ImGui::GetTextLineHeight()) * 0.5f;
    const ImU32 colour = ImGui::GetColorU32(theme::TextPrimary);
    if (!cut) {
        draw->AddText(ImVec2(textX, textY), colour, text);
    } else {
        draw->AddText(ImVec2(textX, textY), colour, text, cut);
        draw->AddText(ImVec2(textX + ImGui::CalcTextSize(text, cut).x, textY), colour, "\xE2\x80\xA6");
    }
    ImGui::PopID();

    ImGui::SetCursorScreenPos(min);
    ImGui::Dummy(ImVec2(width, height));
    return result;
}

// --- Steps -------------------------------------------------------------------

namespace {

void drawStepMarker(ImDrawList* draw, ImVec2 min, float size, int number, StepState state) {
    const ImVec2 centre(min.x + size * 0.5f, min.y + size * 0.5f);
    if (state == StepState::Done) {
        ImVec4 fill = theme::Success;
        fill.w = 0.16f;
        draw->AddCircleFilled(centre, size * 0.5f, ImGui::GetColorU32(fill));
        const float inset = size * 0.15f;
        icons::Check(draw, ImVec2(min.x + inset, min.y + inset), size - inset * 2.0f,
                     ImGui::GetColorU32(theme::Success));
        return;
    }
    const bool locked = state == StepState::Locked;
    draw->AddCircleFilled(centre, size * 0.5f,
                          ImGui::GetColorU32(locked ? theme::Surface2 : theme::Surface3));
    char digits[8];
    std::snprintf(digits, sizeof(digits), "%d", number);
    const float w = TextWidth(TextRole::Subheading, digits);
    const float h = LineHeight(TextRole::Subheading);
    TextAt(ImVec2(centre.x - w * 0.5f, centre.y - h * 0.5f), TextRole::Subheading, digits, 0.0f,
           locked ? theme::TextDisabled : theme::TextPrimary);
}

}  // namespace

void StepMarker(int number, StepState state) {
    const float size = 20.0f * ImGui::GetIO().FontGlobalScale;
    drawStepMarker(ImGui::GetWindowDrawList(), ImGui::GetCursorScreenPos(), size, number, state);
    ImGui::Dummy(ImVec2(size, size));
}

void StepRow(int number, StepState state, const char* text, TextRole role, float width,
             float height, bool joinPrevious) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const float marker = 20.0f * s;
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const ImVec2 markerMin(pos.x, pos.y + (height - marker) * 0.5f);
    ImDrawList* draw = ImGui::GetWindowDrawList();

    // The previous step row's marker bottom, kept for this frame only
    ImGuiStorage* storage = ImGui::GetStateStorage();
    const ImGuiID bottomKey = ImGui::GetID("##awlui_step_bottom");
    const ImGuiID frameKey = ImGui::GetID("##awlui_step_frame");
    if (joinPrevious && storage->GetInt(frameKey, -1) == ImGui::GetFrameCount()) {
        const float x = markerMin.x + marker * 0.5f;
        draw->AddLine(ImVec2(x, storage->GetFloat(bottomKey) + 2.0f * s),
                      ImVec2(x, markerMin.y - 2.0f * s), ImGui::GetColorU32(theme::BorderStrong), 1.0f);
    }
    storage->SetFloat(bottomKey, markerMin.y + marker);
    storage->SetInt(frameKey, ImGui::GetFrameCount());

    drawStepMarker(draw, markerMin, marker, number, state);
    const float indent = 28.0f * s;
    const ImVec4 colour = state == StepState::Locked ? theme::TextDisabled
                        : role == TextRole::Subheading ? theme::TextPrimary
                        : role == TextRole::Secondary ? theme::TextSecondary
                        : theme::TextPrimary;
    TextAt(ImVec2(pos.x + indent, pos.y + (height - LineHeight(role)) * 0.5f), role, text,
           width - indent, colour);
    ImGui::Dummy(ImVec2(width, height));
}

void StatusNote(Status status, const char* text) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const float pad = 10.0f * s;
    const float width = ImGui::GetContentRegionAvail().x;
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const float wrap = width - pad * 2.0f;
    const float textH = ImGui::CalcTextSize(text, nullptr, false, wrap).y;
    const ImVec2 max(min.x + width, min.y + textH + pad * 2.0f);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(min, max, ImGui::GetColorU32(statusTint(status)), theme::RadiusControl);
    draw->AddRectFilled(min, ImVec2(min.x + 3.0f * s, max.y), ImGui::GetColorU32(statusColour(status)),
                        theme::RadiusControl, ImDrawFlags_RoundCornersLeft);
    draw->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(min.x + pad, min.y + pad),
                  ImGui::GetColorU32(statusColour(status)), text, nullptr, wrap);
    ImGui::Dummy(ImVec2(width, max.y - min.y));
}

namespace {

constexpr float kMark = 8.0f;
constexpr float kMarkGap = 3.0f;

// Draws the marks in rows from `pos`, the first row's marks centred on a
// text line; returns the width taken
float drawMarks(ImVec2 pos, const uint32_t* colours, int count, float maxWidth, int lines) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const float mark = kMark * s;
    const float pitch = mark + kMarkGap * s;
    lines = std::max(lines, 1);

    // Rows of equal length; when even then they don't fit, the last row
    // ends in "+N" for the rest
    const int fit = std::max(static_cast<int>((maxWidth + kMarkGap * s) / pitch), 1);
    int perLine = std::min((count + lines - 1) / lines, fit);
    int shown = std::min(count, perLine * lines);
    char more[16] = "";
    if (shown < count) {
        std::snprintf(more, sizeof(more), "+%d", count);
        const int room = static_cast<int>((ImGui::CalcTextSize(more).x + 4.0f * s) / pitch) + 1;
        shown = std::max(0, perLine * lines - room);
        std::snprintf(more, sizeof(more), "+%d", count - shown);
    }

    ImDrawList* draw = ImGui::GetWindowDrawList();
    for (int i = 0; i < shown; ++i) {
        const float x = pos.x + (i % perLine) * pitch;
        const float y = pos.y + (i / perLine) * pitch;
        draw->AddRectFilled(ImVec2(x, y), ImVec2(x + mark, y + mark), colours[i], 2.0f * s);
    }
    float width = std::min(shown, perLine) * pitch;
    if (more[0]) {
        const int last = shown / perLine;
        const float x = pos.x + (shown % perLine) * pitch;
        const float lineH = LineHeight(TextRole::Muted);
        TextAt(ImVec2(x + 1.0f * s, pos.y + last * pitch + (mark - lineH) * 0.5f), TextRole::Muted, more);
        width = std::max(width, x - pos.x + ImGui::CalcTextSize(more).x + 4.0f * s);
    }
    return width;
}

}  // namespace

namespace {

// Small marks: for narrow lists, so a whole raid still fits
constexpr float kMarkSmall = 6.0f;
constexpr float kMarkGapSmall = 2.0f;

float markSize(bool compact) { return (compact ? kMarkSmall : kMark) * ImGui::GetIO().FontGlobalScale; }
float markGap(bool compact) { return (compact ? kMarkGapSmall : kMarkGap) * ImGui::GetIO().FontGlobalScale; }

}  // namespace

float ColourMarksHeight(int lines, bool compact) {
    lines = std::max(lines, 1);
    return lines * markSize(compact) + (lines - 1) * markGap(compact);
}

float ColourMarksWidth(int count, bool compact) {
    return count > 0 ? count * markSize(compact) + (count - 1) * markGap(compact) : 0.0f;
}

float GroupMarksGap() {
    return 10.0f * ImGui::GetIO().FontGlobalScale;
}

void DrawGroupMarks(ImVec2 pos, const GroupMarks& group, float leftWidth, bool compact) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const float mark = markSize(compact);
    const float pitch = mark + markGap(compact);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    // One block: its two lines, every player drawn
    auto block = [&](float x, int topLine, int bottomLine) {
        for (int line : {topLine, bottomLine}) {
            if (!group.colours[line]) continue;
            const float y = pos.y + (line == bottomLine ? pitch : 0.0f);
            for (int i = 0; i < group.counts[line]; ++i) {
                const float mx = x + i * pitch;
                draw->AddRectFilled(ImVec2(mx, y), ImVec2(mx + mark, y + mark), group.colours[line][i],
                                    (compact ? 1.5f : 2.0f) * s);
            }
        }
    };
    block(pos.x, GroupMarks::Tank, GroupMarks::Healer);
    block(pos.x + leftWidth + GroupMarksGap(), GroupMarks::Melee, GroupMarks::Ranged);
}

void ColourMarks(const uint32_t* colours, int count, float maxWidth) {
    if (!colours || count <= 0) return;
    const float lineH = ImGui::GetTextLineHeight();
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const float width = drawMarks(ImVec2(pos.x, pos.y + (lineH - ColourMarksHeight(1)) * 0.5f), colours, count,
                                  maxWidth, 1);
    ImGui::Dummy(ImVec2(width, lineH));
}

// --- Disclosure --------------------------------------------------------------

namespace {

// Open disclosures, innermost last, so EndDisclosure finds its own state
struct OpenDisclosure {
    ImGuiID heightKey;
    float left;
    float width;
    float top;          // where the section starts on screen
    float shown;        // how much of it shows this frame
    ImVec2 contentMax;  // the window's content bounds before the section
    bool opening;
};
OpenDisclosure gDisclosures[8];
int gDisclosureDepth = 0;

}  // namespace

bool BeginDisclosure(const char* label, const char* summary, bool* open) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const float row = theme::ControlHeight * s;
    const float width = ImGui::GetContentRegionAvail().x;
    const ImVec2 start = ImGui::GetCursorScreenPos();
    ImDrawList* draw = ImGui::GetWindowDrawList();

    ImGui::PushID(label);
    if (ImGui::InvisibleButton(label, ImVec2(width, row), ImGuiButtonFlags_EnableNav)) {
        *open = !*open;
    }
    const bool hovered = ImGui::IsItemHovered();
    const bool held = ImGui::IsItemActive();
    const float bleed = 6.0f * s;
    const ImVec2 fillMin(start.x - bleed, start.y);
    const ImVec2 fillMax(start.x + width + bleed, start.y + row);
    if (hovered || held) {
        draw->AddRectFilled(fillMin, fillMax, ImGui::GetColorU32(held ? theme::Surface3 : theme::Surface2),
                            theme::RadiusControl);
    }
    if (detail::ItemShowsFocus()) {
        detail::FocusRing(fillMin, fillMax, theme::RadiusControl);
    }

    const float icon = 16.0f * s;
    const ImVec2 iconPos(start.x + 2.0f * s, start.y + (row - icon) * 0.5f);
    const ImU32 iconColour = ImGui::GetColorU32(theme::TextSecondary);
    if (*open) {
        icons::ChevronDown(draw, iconPos, icon, iconColour);
    } else {
        icons::ChevronRight(draw, iconPos, icon, iconColour);
    }
    const float titleX = start.x + 28.0f * s;
    TextAt(ImVec2(titleX, start.y + (row - LineHeight(TextRole::Subheading)) * 0.5f), TextRole::Subheading,
           label);
    if (summary && *summary) {
        const float summaryX = titleX + TextWidth(TextRole::Subheading, label) + 12.0f * s;
        TextAt(ImVec2(summaryX, start.y + (row - LineHeight(TextRole::Muted)) * 0.5f), TextRole::Muted,
               summary, start.x + width - summaryX);
    }

    // The section's height eases between 0 and what its contents took last
    // frame (about 150ms)
    ImGuiStorage* storage = ImGui::GetStateStorage();
    const ImGuiID heightKey = ImGui::GetID("##awlui_disclosure_height");
    const float contentHeight = storage->GetFloat(heightKey, 0.0f);
    const float target = *open ? contentHeight : 0.0f;
    float shown = Animate(ImGui::GetID("##awlui_disclosure_anim"), target, 20.0f);
    if (std::fabs(shown - target) < 0.5f) shown = target;
    if (!*open && shown <= 0.0f) {
        ImGui::PopID();
        return false;
    }

    // The contents are laid out in full, so they can be measured even where
    // they are hidden, and clipped to the part that shows. A child window
    // would skip its contents whenever it is scrolled out of sight.
    const float top = ImGui::GetCursorScreenPos().y;
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (gDisclosureDepth < static_cast<int>(sizeof(gDisclosures) / sizeof(gDisclosures[0]))) {
        gDisclosures[gDisclosureDepth] = {heightKey, start.x, width, top, shown, window->DC.CursorMaxPos,
                                          *open && shown < contentHeight};
    }
    ++gDisclosureDepth;
    ImGui::PushClipRect(ImVec2(start.x - bleed, top), ImVec2(start.x + width + bleed, top + shown), true);
    return true;
}

void EndDisclosure() {
    --gDisclosureDepth;
    const OpenDisclosure state = gDisclosures[gDisclosureDepth];
    const float contentHeight =
        ImGui::GetCursorScreenPos().y - ImGui::GetStyle().ItemSpacing.y - state.top;
    ImGui::PopClipRect();
    ImGui::GetStateStorage()->SetFloat(state.heightKey, std::max(contentHeight, 0.0f));

    // The window only grows by what shows, so a card around it eases too
    ImGui::GetCurrentWindow()->DC.CursorMaxPos = state.contentMax;
    ImGui::SetCursorScreenPos(ImVec2(state.left, state.top));
    ImGui::Dummy(ImVec2(state.width, state.shown));
    // While it opens, scroll whatever holds it so it stays in view
    // (with the padding below it, so a card around it shows its edge)
    if (state.opening) {
        ImGuiWindow* window = ImGui::GetCurrentWindow();
        ImRect rect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
        rect.Max.y += window->WindowPadding.y;
        ImGui::ScrollToRect(window, rect, ImGuiScrollFlags_KeepVisibleEdgeY);
    }
    ImGui::PopID();
}

void DisabledReason(const char* text) {
    Paragraph(TextRole::Muted, text, ImGui::GetContentRegionAvail().x,
              20.0f * ImGui::GetIO().FontGlobalScale);
}

// --- Art and fades -----------------------------------------------------------

namespace {

ImU32 withAlpha(ImVec4 colour, float alpha) {
    colour.w = alpha;
    return ImGui::GetColorU32(colour);
}

}  // namespace

void GradientV(ImDrawList* draw, ImVec2 min, ImVec2 max, ImVec4 colour,
               float a0, float aMid, float tMid, float a1) {
    const float midY = min.y + (max.y - min.y) * tMid;
    const ImU32 top = withAlpha(colour, a0);
    const ImU32 mid = withAlpha(colour, aMid);
    const ImU32 bottom = withAlpha(colour, a1);
    draw->AddRectFilledMultiColor(min, ImVec2(max.x, midY), top, top, mid, mid);
    draw->AddRectFilledMultiColor(ImVec2(min.x, midY), max, mid, mid, bottom, bottom);
}

// --- Tables ------------------------------------------------------------------

bool BeginDataTable(const char* id, const Column* columns, int count, ImVec2 size) {
    const ImGuiTableFlags flags = ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_RowBg |
                                  ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable |
                                  ImGuiTableFlags_Sortable | ImGuiTableFlags_SizingFixedFit;
    if (size.x == 0.0f && size.y == 0.0f) size = ImGui::GetContentRegionAvail();
    if (!ImGui::BeginTable(id, count, flags, size)) return false;

    for (int i = 0; i < count; ++i) {
        const Column& column = columns[i];
        ImGuiTableColumnFlags columnFlags = column.width > 0.0f
            ? ImGuiTableColumnFlags_WidthFixed
            : ImGuiTableColumnFlags_WidthStretch;
        if (!column.sortable) columnFlags |= ImGuiTableColumnFlags_NoSort;
        if (column.defaultSort) columnFlags |= ImGuiTableColumnFlags_DefaultSort;
        columnFlags |= column.descending ? ImGuiTableColumnFlags_PreferSortDescending
                                         : ImGuiTableColumnFlags_PreferSortAscending;
        ImGui::TableSetupColumn(column.label, columnFlags, column.width);
    }
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableHeadersRow();
    return true;
}

void EndDataTable() {
    ImGui::EndTable();
}

bool DataTableSortChanged(int* column, bool* ascending) {
    ImGuiTableSortSpecs* specs = ImGui::TableGetSortSpecs();
    if (!specs || !specs->SpecsDirty || specs->SpecsCount == 0) return false;
    if (column) *column = specs->Specs[0].ColumnIndex;
    if (ascending) *ascending = specs->Specs[0].SortDirection == ImGuiSortDirection_Ascending;
    specs->SpecsDirty = false;
    return true;
}

void DataTableEmptyRow(const char* text) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    Muted(text);
}

void TableHeadersWithIcons(const IconFn* icons, int count) {
    ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
    const float size = ImGui::GetTextLineHeight() + 2.0f * ImGui::GetIO().FontGlobalScale;
    for (int column = 0; column < count; ++column) {
        if (!ImGui::TableSetColumnIndex(column)) continue;
        const char* name = ImGui::TableGetColumnName(column);
        if (!icons || !icons[column]) {
            ImGui::TableHeader(name);
            continue;
        }
        // The header still takes clicks and hover across its width
        ImGui::PushID(column);
        ImGui::TableHeader("");
        ImGui::PopID();
        const bool hovered = ImGui::IsItemHovered();
        const ImVec2 min = ImGui::GetItemRectMin();
        const ImVec2 max = ImGui::GetItemRectMax();
        icons[column](ImGui::GetWindowDrawList(), ImVec2(min.x, (min.y + max.y - size) * 0.5f), size,
                      ImGui::GetColorU32(theme::TextPrimary));
        if (hovered) ShowTooltip(name);
    }
}

// --- In-place questions and references ---------------------------------------

namespace {
// Whether the question and both buttons fit on one line `width` wide
bool confirmFitsOneLine(const char* message, const char* confirmLabel, const char* cancelLabel, float width) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const float keepW = ButtonWidth(cancelLabel, ButtonSize::Md, false, false, ButtonVariant::Ghost);
    const float goW = ButtonWidth(confirmLabel, ButtonSize::Md, false, false, ButtonVariant::Danger);
    return 12.0f * s + TextWidth(TextRole::Body, message) + 16.0f * s + goW + 8.0f * s + keepW + 8.0f * s <= width;
}
}  // namespace

float InlineConfirmHeight(const char* message, const char* confirmLabel, const char* cancelLabel, float width) {
    const float s = ImGui::GetIO().FontGlobalScale;
    if (confirmFitsOneLine(message, confirmLabel, cancelLabel, width)) return 44.0f * s;
    // The question wraps over as many lines as it needs, the buttons under it
    const float text = WrappedHeight(TextRole::Body, message, width - 24.0f * s, LineHeight(TextRole::Body));
    return 8.0f * s + text + 8.0f * s + theme::ControlHeight * s + 6.0f * s;
}

ConfirmResult InlineConfirm(const char* id, const char* message, const char* confirmLabel, const char* cancelLabel,
                            float width, float height) {
    const float s = ImGui::GetIO().FontGlobalScale;
    ImGui::PushID(id);
    const bool oneLine = confirmFitsOneLine(message, confirmLabel, cancelLabel, width);
    // Never shorter than the question needs, so a stacked one never overlaps itself
    height = ImMax(height, InlineConfirmHeight(message, confirmLabel, cancelLabel, width));
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const ImVec2 max(min.x + width, min.y + height);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    ImVec4 tint = theme::Danger;
    tint.w = 0.12f;
    draw->AddRectFilled(min, max, ImGui::GetColorU32(tint));
    draw->AddRectFilled(min, ImVec2(min.x + 3.0f * s, max.y), ImGui::GetColorU32(theme::Danger));

    const float keepW = ButtonWidth(cancelLabel, ButtonSize::Md, false, false, ButtonVariant::Ghost);
    const float goW = ButtonWidth(confirmLabel, ButtonSize::Md, false, false, ButtonVariant::Danger);
    const float keepX = max.x - 8.0f * s - keepW;
    const float goX = keepX - 8.0f * s - goW;
    float buttonY = 0.0f;
    if (oneLine) {
        const float midY = min.y + height * 0.5f;
        buttonY = midY - theme::ControlHeight * s * 0.5f;
        TextAt(ImVec2(min.x + 12.0f * s, midY - LineHeight(TextRole::Body) * 0.5f), TextRole::Body, message,
               goX - 12.0f * s - (min.x + 12.0f * s), theme::TextPrimary);
    } else {
        // The question on its own line, the buttons right-aligned under it
        ImGui::SetCursorScreenPos(ImVec2(min.x + 12.0f * s, min.y + 8.0f * s));
        Paragraph(TextRole::Body, message, width - 24.0f * s, LineHeight(TextRole::Body), theme::TextPrimary);
        buttonY = max.y - 6.0f * s - theme::ControlHeight * s;
    }

    // Keep takes the keyboard when the question first shows, so Enter alone
    // never deletes anything. Asked for over its first few frames: a menu's
    // first frame is drawn hidden while it measures itself.
    ImGuiStorage* storage = ImGui::GetStateStorage();
    const ImGuiID seenId = ImGui::GetID("##last_frame");
    const ImGuiID shownId = ImGui::GetID("##frames_shown");
    const int frame = ImGui::GetFrameCount();
    int shown = storage->GetInt(seenId, -10) < frame - 1 ? 0 : storage->GetInt(shownId, 0);
    const bool firstFrame = shown < 3;
    storage->SetInt(seenId, frame);
    storage->SetInt(shownId, ++shown);

    ConfirmResult result = ConfirmResult::None;
    ImGui::SetCursorScreenPos(ImVec2(goX, buttonY));
    if (Button(confirmLabel, ButtonVariant::Danger)) result = ConfirmResult::Confirmed;
    ImGui::SetCursorScreenPos(ImVec2(keepX, buttonY));
    if (firstFrame) {
        ImGui::SetKeyboardFocusHere();
        ImGui::SetNavCursorVisible(true);
    }
    if (Button(cancelLabel, ButtonVariant::Ghost)) result = ConfirmResult::Cancelled;
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) result = ConfirmResult::Cancelled;

    ImGui::SetCursorScreenPos(ImVec2(min.x, max.y));
    ImGui::Dummy(ImVec2(width, 0.0f));
    ImGui::PopID();
    return result;
}

ReferenceLineResult ReferenceLine(const char* id, const char* name, ImU32 nameColour, const char* detail,
                                  const char* figure, const char* deleteTooltip, bool selected, float width,
                                  float height) {
    const float s = ImGui::GetIO().FontGlobalScale;
    ReferenceLineResult result;
    ImGui::PushID(id);
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const ImVec2 max(min.x + width, min.y + height);
    ImGui::SetNextItemAllowOverlap();
    result.clicked = ImGui::InvisibleButton("##line", ImVec2(width, height));
#if AWOWLAB_UI_CAPTURE
    imgui_item_log::labelLastItem(name);
#endif
    const bool hovered = ImGui::IsMouseHoveringRect(min, max) && ImGui::IsWindowHovered();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (selected) {
        draw->AddRectFilled(ImVec2(min.x - 8.0f * s, min.y), ImVec2(max.x + 8.0f * s, max.y),
                            ImGui::GetColorU32(theme::Surface2));
        draw->AddRectFilled(ImVec2(min.x - 8.0f * s, min.y), ImVec2(min.x - 6.0f * s, max.y),
                            ImGui::GetColorU32(theme::Accent));
    } else if (hovered) {
        draw->AddRectFilled(ImVec2(min.x - 8.0f * s, min.y), ImVec2(max.x + 8.0f * s, max.y),
                            ImGui::GetColorU32(theme::Surface1));
    }
    const float midY = min.y + height * 0.5f;
    TextAt(ImVec2(min.x, midY - LineHeight(TextRole::Subheading) * 0.5f), TextRole::Subheading, name, width,
           ImGui::ColorConvertU32ToFloat4(nameColour));
    const float detailX = min.x + TextWidth(TextRole::Subheading, name) + 8.0f * s;

    // At the right: the figure, or while hovered a button to delete it
    const float side = theme::ControlHeight * s;
    float right = max.x;
    if (hovered && deleteTooltip) {
        ImGui::SetCursorScreenPos(ImVec2(max.x - side, midY - side * 0.5f));
        const float cross = 10.0f * s;
        const bool pressed = ImGui::InvisibleButton("##delete", ImVec2(side, side));
        const ImVec2 c(max.x - side * 0.5f, midY);
        const ImU32 colour = ImGui::GetColorU32(ImGui::IsItemHovered() ? theme::TextPrimary : theme::TextMuted);
        draw->AddLine(ImVec2(c.x - cross * 0.5f, c.y - cross * 0.5f), ImVec2(c.x + cross * 0.5f, c.y + cross * 0.5f),
                      colour, 1.5f * s);
        draw->AddLine(ImVec2(c.x + cross * 0.5f, c.y - cross * 0.5f), ImVec2(c.x - cross * 0.5f, c.y + cross * 0.5f),
                      colour, 1.5f * s);
        if (ImGui::IsItemHovered()) ShowTooltip(deleteTooltip);
        if (pressed) {
            result.deleteClicked = true;
            result.clicked = false;
        }
        right -= side + 4.0f * s;
    } else if (figure && figure[0]) {
        const float w = TextWidth(TextRole::Number, figure);
        TextAt(ImVec2(max.x - w, midY - LineHeight(TextRole::Number) * 0.5f), TextRole::Number, figure, 0.0f,
               selected ? theme::TextSecondary : theme::TextMuted);
        right -= w + 8.0f * s;
    }
    if (detail && detail[0] && right > detailX) {
        TextAt(ImVec2(detailX, midY - LineHeight(TextRole::Muted) * 0.5f), TextRole::Muted, detail, right - detailX);
    }

    ImGui::SetCursorScreenPos(ImVec2(min.x, max.y));
    ImGui::Dummy(ImVec2(width, 0.0f));
    ImGui::PopID();
    return result;
}

// --- Strips under a bar ---------------------------------------------------------

void BarStrip(ImVec2 min, ImVec2 max, const ImVec4* edge) {
    const float s = ImGui::GetIO().FontGlobalScale;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(min, max, ImGui::GetColorU32(theme::Surface1));
    draw->AddLine(ImVec2(min.x, max.y - 0.5f), ImVec2(max.x, max.y - 0.5f), ImGui::GetColorU32(theme::BorderSubtle));
    if (edge) draw->AddRectFilled(min, ImVec2(min.x + 3.0f * s, max.y), ImGui::GetColorU32(*edge));
}

StripResult StripLine(const char* id, ImVec2 min, ImVec2 max, float margin, const StripContent& content) {
    const float s = ImGui::GetIO().FontGlobalScale;
    StripResult result;
    ImGui::PushID(id);
    const float midY = (min.y + max.y) * 0.5f;
    const float controlY = midY - theme::ControlHeight * s * 0.5f;

    // Buttons first, from the right, so the text knows where it must stop
    float right = max.x - margin;
    if (content.closeTooltip) {
        const float side = theme::ControlHeight * s;
        right -= side;
        ImGui::SetCursorScreenPos(ImVec2(right, controlY));
        if (ImGui::InvisibleButton("##close", ImVec2(side, side), ImGuiButtonFlags_EnableNav)) result.closed = true;
        const bool hovered = ImGui::IsItemHovered();
        ImDrawList* draw = ImGui::GetWindowDrawList();
        if (hovered) {
            draw->AddRectFilled(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), ImGui::GetColorU32(theme::Surface2),
                                theme::RadiusControl);
            ShowTooltip(content.closeTooltip);
        }
        if (detail::ItemShowsFocus()) {
            detail::FocusRing(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), theme::RadiusControl);
        }
        const float cross = 5.0f * s;
        const ImVec2 c(right + side * 0.5f, midY);
        const ImU32 colour = ImGui::GetColorU32(hovered ? theme::TextPrimary : theme::TextMuted);
        draw->AddLine(ImVec2(c.x - cross, c.y - cross), ImVec2(c.x + cross, c.y + cross), colour, 1.5f * s);
        draw->AddLine(ImVec2(c.x + cross, c.y - cross), ImVec2(c.x - cross, c.y + cross), colour, 1.5f * s);
        if (ImGui::IsKeyPressed(ImGuiKey_Escape) && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
            result.closed = true;
        }
        right -= 8.0f * s;
    }
    for (int i = content.buttonCount - 1; i >= 0; --i) {
        const StripButton& button = content.buttons[i];
        right -= StripButtonWidth(button);
        ImGui::SetCursorScreenPos(ImVec2(right, controlY));
        ImGui::PushID(i);
        if (StripButtonAt("##strip_button", button)) result.pressed = i;
        ImGui::PopID();
        right -= 8.0f * s;
    }
    const float textRight = right - 16.0f * s;

    float captionX = min.x + margin;
    if (content.captionIcon) {
        const float icon = 16.0f * s;
        content.captionIcon(ImGui::GetWindowDrawList(), ImVec2(captionX, midY - icon * 0.5f), icon,
                            ImGui::GetColorU32(content.captionIconColour));
        captionX += icon + 8.0f * s;
    }
    if (content.caption) {
        TextAt(ImVec2(captionX, midY - LineHeight(TextRole::Caption) * 0.5f), TextRole::Caption, content.caption,
               std::max(content.contentX - captionX - 12.0f * s, 1.0f), theme::TextMuted);
    }
    float x = std::max(content.contentX, min.x + margin);
    if (content.code) {
        const TextRole role = content.codeRole;
        // The code gives way only after the status has gone
        const float codeRoom = std::max(textRight - x, 1.0f);
        TextAt(ImVec2(x, midY - LineHeight(role) * 0.5f), role, content.code, codeRoom, theme::TextPrimary);
        x += std::min(TextWidth(role, content.code), codeRoom);
        if (content.codeDetail) {
            TextAt(ImVec2(x, midY - LineHeight(role) * 0.5f), role, content.codeDetail, 0.0f, theme::TextMuted);
            x += TextWidth(role, content.codeDetail);
        }
        x += 24.0f * s;
    }
    if (content.spinner) {
        const float radius = 7.0f * s;
        // Spinner centres itself on a line as tall as the text
        ImGui::SetCursorScreenPos(ImVec2(x, midY - std::max(radius * 2.0f, ImGui::GetTextLineHeight()) * 0.5f));
        Spinner(nullptr, radius);
        x += radius * 2.0f + 8.0f * s;
    }

    // What follows the status keeps its place; the status gives way first
    const float figureW = content.figure ? 12.0f * s + TextWidth(TextRole::NumberSmall, content.figure) : 0.0f;
    const float hintW = content.hint ? 12.0f * s + TextWidth(TextRole::Caption, content.hint) : 0.0f;
    if (content.status) {
        const float room = std::max(textRight - figureW - hintW - x, 1.0f);
        const float full = TextWidth(TextRole::Body, content.status);
        const float y = midY - LineHeight(TextRole::Body) * 0.5f;
        TextAt(ImVec2(x, y), TextRole::Body, content.status, room, content.statusColour);
        if (full > room && ImGui::IsMouseHoveringRect(ImVec2(x, min.y), ImVec2(x + room, max.y)) &&
            ImGui::IsWindowHovered()) {
            ShowTooltip(content.status);
        }
        x += std::min(full, room);
    }
    if (content.figure) {
        x += 12.0f * s;
        TextAt(ImVec2(x, midY - LineHeight(TextRole::NumberSmall) * 0.5f), TextRole::NumberSmall, content.figure, 0.0f,
               theme::TextMuted);
        x += TextWidth(TextRole::NumberSmall, content.figure);
    }
    if (content.hint) {
        x += 12.0f * s;
        const float w = TextWidth(TextRole::Caption, content.hint);
        const float h = LineHeight(TextRole::Caption);
        const float y = midY - h * 0.5f;
        TextAt(ImVec2(x, y), TextRole::Caption, content.hint, 0.0f, theme::TextSecondary);
        // A dotted underline says there is more on hover
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImU32 dots = ImGui::GetColorU32(theme::TextMuted);
        for (float dx = 0.0f; dx < w; dx += 3.0f * s) {
            draw->AddRectFilled(ImVec2(x + dx, y + h + 1.0f * s), ImVec2(x + dx + 1.0f * s, y + h + 2.0f * s), dots);
        }
        ImGui::SetCursorScreenPos(ImVec2(x, min.y));
        ImGui::InvisibleButton("##hint", ImVec2(w, max.y - min.y));
#if AWOWLAB_UI_CAPTURE
        imgui_item_log::labelLastItem(content.hint);
#endif
        result.hintHovered = ImGui::IsItemHovered();
    }

    ImGui::SetCursorScreenPos(min);
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
    ImGui::PopID();
    return result;
}

float BarCountChipWidth(const char* count) {
    const float s = ImGui::GetIO().FontGlobalScale;
    return 8.0f * s + 16.0f * s + 6.0f * s + TextWidth(TextRole::NumberSmall, count ? count : "") + 10.0f * s;
}

bool BarCountChip(const char* id, IconFn icon, ImVec4 iconColour, const char* count, const char* tooltip, float flash) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const char* shown = count ? count : "";
    const ImVec2 size(BarCountChipWidth(shown), theme::ControlHeight * s);
    const bool clicked = ImGui::InvisibleButton(id, size, ImGuiButtonFlags_EnableNav);
#if AWOWLAB_UI_CAPTURE
    imgui_item_log::labelLastItem(shown);
#endif
    const bool hovered = ImGui::IsItemHovered();
    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (ImGui::IsItemActive()) {
        draw->AddRectFilled(min, max, ImGui::GetColorU32(theme::Surface3), theme::RadiusControl * s);
    } else if (hovered) {
        draw->AddRectFilled(min, max, ImGui::GetColorU32(theme::Surface2), theme::RadiusControl * s);
    }
    if (flash > 0.0f) {
        ImVec4 fill = iconColour;
        fill.w = 0.25f * std::min(flash, 1.0f);
        draw->AddRectFilled(min, max, ImGui::GetColorU32(fill), theme::RadiusControl * s);
    }
    const float midY = (min.y + max.y) * 0.5f;
    const float iconSize = 16.0f * s;
    if (icon) icon(draw, ImVec2(min.x + 8.0f * s, midY - iconSize * 0.5f), iconSize, ImGui::GetColorU32(iconColour));
    TextAt(ImVec2(min.x + 8.0f * s + iconSize + 6.0f * s, midY - LineHeight(TextRole::NumberSmall) * 0.5f),
           TextRole::NumberSmall, shown, 0.0f, hovered ? theme::TextPrimary : theme::TextSecondary);
    if (detail::ItemShowsFocus()) detail::FocusRing(min, max, theme::RadiusControl * s);
    if (hovered && tooltip) ShowTooltip(tooltip);
    return clicked;
}

float LogLine(const char* time, const char* category, const char* message, float width) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const float column = 120.0f * s;
    const float pad = 10.0f * s;
    if (time) TextAt(ImVec2(min.x, min.y + pad), TextRole::NumberSmall, time, column - 8.0f * s, theme::TextMuted);
    if (category) {
        TextAt(ImVec2(min.x, min.y + pad + LineHeight(TextRole::NumberSmall) + 2.0f * s), TextRole::Caption, category,
               column - 8.0f * s, theme::TextMuted);
    }
    const float messageW = std::max(width - column, 40.0f * s);
    const float lineH = LineHeight(TextRole::Body) + 4.0f * s;
    ImGui::SetCursorScreenPos(ImVec2(min.x + column, min.y + pad));
    const float textH = Paragraph(TextRole::Body, message ? message : "", messageW, lineH);
    const float leftH = LineHeight(TextRole::NumberSmall) + 2.0f * s + LineHeight(TextRole::Caption);
    const float height = std::max(textH, leftH) + pad * 2.0f;
    ImGui::SetCursorScreenPos(ImVec2(min.x, min.y + height));
    ImGui::Dummy(ImVec2(width, 0.0f));
    return height;
}

// --- Task screens ------------------------------------------------------------------

float AppMark(float x, float midY, const char* appName) {
    const float s = ImGui::GetIO().FontGlobalScale;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    icons::Mark(draw, ImVec2(x + 9.0f * s, midY), 9.0f * s, ImGui::GetColorU32(theme::TextPrimary));
    TextAt(ImVec2(x + 26.0f * s, midY - LineHeight(TextRole::Subheading) * 0.5f), TextRole::Subheading, appName);
    x += 26.0f * s + TextWidth(TextRole::Subheading, appName) + 16.0f * s;
    draw->AddLine(ImVec2(x, midY - 10.0f * s), ImVec2(x, midY + 10.0f * s), ImGui::GetColorU32(theme::BorderStrong));
    return x + 16.0f * s;
}

// The app's mark, from `from` to the rule after it, leads home as the first
// crumb does; `tip` is that crumb's label
bool AppMarkHome(float from, float to, float midY, const char* tip) {
    const float s = ImGui::GetIO().FontGlobalScale;
    ImGui::SetCursorScreenPos(ImVec2(from, midY - 14.0f * s));
    const bool clicked = ImGui::InvisibleButton("##home_mark", ImVec2(std::max(1.0f, to - from - 32.0f * s), 28.0f * s),
                                                ImGuiButtonFlags_EnableNav);
    if (ImGui::IsItemHovered()) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (tip) ShowTooltip(tip);
    }
    if (detail::ItemShowsFocus()) {
        detail::FocusRing(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), theme::RadiusControl * s);
    }
    return clicked;
}

float CrumbTrail(float x, float midY, const Crumb* crumbs, int count, int clickable, int* clicked) {
    const float s = ImGui::GetIO().FontGlobalScale;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (clicked) *clicked = -1;
    const float chevron = 10.0f * s;
    for (int i = 0; i < count; ++i) {
        const Crumb& crumb = crumbs[i];
        if (!crumb.label) continue;
        const float w = TextWidth(TextRole::Body, crumb.label);
        const bool last = i == count - 1;
        ImVec4 colour = crumb.colour ? ImGui::ColorConvertU32ToFloat4(crumb.colour)
                                     : (last ? theme::TextPrimary : theme::TextSecondary);
        if (i < clickable) {
            ImGui::PushID(i);
            ImGui::SetCursorScreenPos(ImVec2(x, midY - 11.0f * s));
            if (ImGui::InvisibleButton("##crumb", ImVec2(w, 22.0f * s), ImGuiButtonFlags_EnableNav) && clicked) {
                *clicked = i;
            }
#if AWOWLAB_UI_CAPTURE
            imgui_item_log::labelLastItem(crumb.label);
#endif
            if (ImGui::IsItemHovered()) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                colour = theme::TextPrimary;
            }
            if (detail::ItemShowsFocus()) {
                detail::FocusRing(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), theme::RadiusControl * s);
            }
            ImGui::PopID();
        }
        TextAt(ImVec2(x, midY - LineHeight(TextRole::Body) * 0.5f), TextRole::Body, crumb.label, 0.0f, colour);
        x += w;
        if (!last) {
            x += 8.0f * s;
            icons::ChevronRight(draw, ImVec2(x, midY - chevron * 0.5f), chevron, ImGui::GetColorU32(theme::TextMuted));
            x += chevron + 8.0f * s;
        }
    }
    return x;
}

float SceneBarHeight() {
    return 40.0f * ImGui::GetIO().FontGlobalScale;
}

SceneBarFrame BeginSceneBar(const char* id, const char* appName, const Crumb* crumbs, int count, int clickable) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float height = SceneBarHeight();
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(ImVec2(viewport->WorkSize.x, height));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, theme::Surface1);
    ImGui::Begin(id, nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(3);
    const ImVec2 o = viewport->WorkPos;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddLine(ImVec2(o.x, o.y + height - 0.5f), ImVec2(o.x + viewport->WorkSize.x, o.y + height - 0.5f),
                  ImGui::GetColorU32(theme::BorderSubtle));
    SceneBarFrame frame;
    frame.margin = (viewport->WorkSize.x / s >= 1280.0f ? 32.0f : 24.0f) * s;
    frame.min = ImVec2(o.x + frame.margin, o.y);
    frame.max = ImVec2(o.x + viewport->WorkSize.x - frame.margin, o.y + height);
    const float midY = o.y + height * 0.5f;
    const float x = AppMark(frame.min.x, midY, appName);
    frame.trailEnd = CrumbTrail(x, midY, crumbs, count, clickable, &frame.crumbClicked);
    if (count > 0 && clickable > 0 && AppMarkHome(frame.min.x, x, midY, crumbs[0].label)) frame.crumbClicked = 0;
    return frame;
}

void EndSceneBar() {
    ImGui::End();
}

TaskFrame BeginTaskFrame(const char* id, const char* appName, const Crumb* crumbs, int crumbCount,
                         int clickableCrumbs, const char* escLabel, const KeyHint* keys, int keyCount) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, theme::Surface0);
    ImGui::Begin(id, nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar |
                     ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
    // Content is laid out with explicit gaps; popped in EndTaskFrame
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));

    // The same sizes as the home page, so moving between them nothing jumps
    const ImVec2 o = viewport->WorkPos;
    const float width = viewport->WorkSize.x;
    const float height = viewport->WorkSize.y;
    const bool shortWindow = height / s < 800.0f;
    const float bar = (shortWindow ? 48.0f : 52.0f) * s;
    const float footer = (shortWindow ? 28.0f : 32.0f) * s;
    TaskFrame frame;
    frame.margin = (width / s >= 1280.0f ? 32.0f : 24.0f) * s;
    frame.min = ImVec2(o.x, o.y + bar);
    frame.max = ImVec2(o.x + width, o.y + height - footer);

    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(o, ImVec2(o.x + width, o.y + bar), ImGui::GetColorU32(theme::Surface1));
    draw->AddLine(ImVec2(o.x, o.y + bar - 0.5f), ImVec2(o.x + width, o.y + bar - 0.5f),
                  ImGui::GetColorU32(theme::BorderSubtle));
    float midY = o.y + bar * 0.5f;
    float x = o.x + frame.margin;
    const float markFrom = x;
    x = AppMark(x, midY, appName);
    int clicked = -1;
    frame.trailEnd = ImVec2(CrumbTrail(x, midY, crumbs, crumbCount, clickableCrumbs, &clicked), midY);
    if (crumbCount > 0 && clickableCrumbs > 0 && AppMarkHome(markFrom, x, midY, crumbs[0].label)) clicked = 0;
    frame.crumbClicked = clicked;

    // The footer: Esc and what it does, then the screen's keys at the right
    const float top = o.y + height - footer;
    midY = top + footer * 0.5f;
    draw->AddRectFilled(ImVec2(o.x, top), ImVec2(o.x + width, o.y + height), ImGui::GetColorU32(theme::Surface1));
    draw->AddLine(ImVec2(o.x, top + 0.5f), ImVec2(o.x + width, top + 0.5f), ImGui::GetColorU32(theme::BorderSubtle));
    const float keyH = LineHeight(TextRole::Subheading) + 4.0f;
    ImGui::SetCursorScreenPos(ImVec2(o.x + frame.margin, midY - keyH * 0.5f));
    Keycap("Esc");
    TextAt(ImVec2(ImGui::GetItemRectMax().x + 8.0f * s, midY - LineHeight(TextRole::Caption) * 0.5f), TextRole::Caption,
           escLabel);
    KeyHintsRight(o.x + width - frame.margin, midY, keys, keyCount);
    ImGui::SetCursorScreenPos(frame.min);
    return frame;
}

void EndTaskFrame() {
    ImGui::PopStyleVar();
    ImGui::End();
}

float KeyHintsRight(float right, float midY, const KeyHint* keys, int count) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const float keyH = LineHeight(TextRole::Subheading) + 4.0f;
    for (int i = count - 1; i >= 0; --i) {
        const float labelW = TextWidth(TextRole::Caption, keys[i].label);
        right -= labelW;
        TextAt(ImVec2(right, midY - LineHeight(TextRole::Caption) * 0.5f), TextRole::Caption, keys[i].label);
        right -= 8.0f * s + KeycapWidth(keys[i].key);
        ImGui::SetCursorScreenPos(ImVec2(right, midY - keyH * 0.5f));
        Keycap(keys[i].key);
        if (i > 0) right -= 20.0f * s;
    }
    return right;
}

// --- Bands over the scene -------------------------------------------------------

BandFrame BeginBottomBand(const char* id, float height) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    return BeginBand(id, viewport->WorkPos.y + viewport->WorkSize.y - height, height);
}

void EndBand() {
    ImGui::End();
}

BandFrame BeginBand(const char* id, float top, float height) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const ImVec2 pos(viewport->WorkPos.x, top);
    ImGui::SetNextWindowPos(pos);
    ImGui::SetNextWindowSize(ImVec2(viewport->WorkSize.x, height));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, theme::Surface0);
    ImGui::Begin(id, nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(3);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddLine(ImVec2(pos.x, pos.y + 0.5f), ImVec2(pos.x + viewport->WorkSize.x, pos.y + 0.5f),
                  ImGui::GetColorU32(theme::BorderStrong));
    BandFrame frame;
    frame.margin = 32.0f * s;
    frame.min = ImVec2(pos.x + frame.margin, pos.y);
    frame.max = ImVec2(pos.x + viewport->WorkSize.x - frame.margin, pos.y + height);
    return frame;
}

void EndBottomBand() {
    ImGui::End();
}

void ResultReadout(ImVec2 min, float width, const char* title, ImVec4 colour, const char* detail, const char* when) {
    const float s = ImGui::GetIO().FontGlobalScale;
    float y = min.y;
    if (title) TextAt(ImVec2(min.x, y), TextRole::Subheading, title, width, colour);
    y += LineHeight(TextRole::Subheading) + 4.0f * s;
    if (detail) TextAt(ImVec2(min.x, y), TextRole::Body, detail, width, theme::TextSecondary);
    y += LineHeight(TextRole::Body) + 4.0f * s;
    if (when) TextAt(ImVec2(min.x, y), TextRole::Caption, when, width, theme::TextMuted);
}

void ScoreBlock(ImVec2 min, float width, const char* figure, const char* caption, const ScoreRow* rows, int rowCount,
                const char* counts) {
    const float s = ImGui::GetIO().FontGlobalScale;
    float y = min.y;
    if (figure) {
        TextAt(ImVec2(min.x, y), TextRole::Heading, figure);
        if (caption) {
            const float x = min.x + TextWidth(TextRole::Heading, figure) + 8.0f * s;
            TextAt(ImVec2(x, y + LineHeight(TextRole::Heading) - LineHeight(TextRole::Caption) - 2.0f * s),
                   TextRole::Caption, caption, 0.0f, theme::TextMuted);
        }
    }
    y += LineHeight(TextRole::Heading) + 6.0f * s;
    for (int i = 0; i < rowCount; ++i) {
        const float lineY = y + (LineHeight(TextRole::Number) - LineHeight(TextRole::Caption)) * 0.5f;
        TextAt(ImVec2(min.x, lineY), TextRole::Caption, rows[i].label, 0.0f, theme::TextMuted);
        float right = min.x + width;
        if (rows[i].note) {
            right -= TextWidth(TextRole::Caption, rows[i].note);
            TextAt(ImVec2(right, lineY), TextRole::Caption, rows[i].note, 0.0f, theme::TextMuted);
            right -= 8.0f * s;
        }
        if (rows[i].value) {
            right -= TextWidth(TextRole::Number, rows[i].value);
            TextAt(ImVec2(right, y), TextRole::Number, rows[i].value, 0.0f, theme::TextPrimary);
        }
        y += LineHeight(TextRole::Number) + 2.0f * s;
    }
    if (counts) TextAt(ImVec2(min.x, y + 2.0f * s), TextRole::Caption, counts, width, theme::TextMuted);
}

void CountdownDigit(ImVec2 centre, const char* digit, const char* below) {
    const float s = ImGui::GetIO().FontGlobalScale;
    ImDrawList* draw = ImGui::GetForegroundDrawList();
    ImFont* font = theme::fonts().display ? theme::fonts().display : ImGui::GetFont();
    const float size = 96.0f * s;
    const ImVec2 textSize = font->CalcTextSizeA(size, FLT_MAX, 0.0f, digit);
    const ImVec2 at(centre.x - textSize.x * 0.5f, centre.y - textSize.y * 0.5f);
    draw->AddText(font, size, ImVec2(at.x + 2.0f * s, at.y + 2.0f * s), IM_COL32(0, 0, 0, 153), digit);
    draw->AddText(font, size, at, ImGui::GetColorU32(theme::TextPrimary), digit);
    if (below && below[0]) {
        ImFont* body = theme::fonts().body ? theme::fonts().body : ImGui::GetFont();
        const float bodySize = body->FontSize * s;
        const ImVec2 belowSize = body->CalcTextSizeA(bodySize, FLT_MAX, 0.0f, below);
        draw->AddText(body, bodySize, ImVec2(centre.x - belowSize.x * 0.5f, at.y + textSize.y + 4.0f * s),
                      ImGui::GetColorU32(theme::TextSecondary), below);
    }
}

PlayerRowResult PlayerRow(const char* id, const char* name, const char* realm, ImU32 nameColour, const char* spec,
                          const char* tag, const char* actionLabel, bool cursor, float width, float height) {
    const float s = ImGui::GetIO().FontGlobalScale;
    PlayerRowResult result;
    ImGui::PushID(id);
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const ImVec2 max(min.x + width, min.y + height);
    ImGui::SetNextItemAllowOverlap();
    result.clicked = ImGui::InvisibleButton("##row", ImVec2(width, height));
#if AWOWLAB_UI_CAPTURE
    imgui_item_log::labelLastItem(name);
#endif
    result.hovered = ImGui::IsItemHovered();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (cursor || result.hovered) {
        draw->AddRectFilled(min, max, ImGui::GetColorU32(result.hovered ? theme::Surface2 : theme::Surface1));
    }
    if (cursor) draw->AddRectFilled(min, ImVec2(min.x + 2.0f * s, max.y), ImGui::GetColorU32(theme::Accent));
    if (result.hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

    const float midY = min.y + height * 0.5f;
    float x = min.x + 12.0f * s;
    // A square of the class colour, as the home rows' group marks are
    const float mark = 8.0f * s;
    draw->AddRectFilled(ImVec2(x, midY - mark * 0.5f), ImVec2(x + mark, midY + mark * 0.5f), nameColour, 1.0f * s);
    x += mark + 10.0f * s;
    TextAt(ImVec2(x, midY - LineHeight(TextRole::Subheading) * 0.5f), TextRole::Subheading, name, 0.0f,
           ImGui::ColorConvertU32ToFloat4(nameColour));
    x += TextWidth(TextRole::Subheading, name) + 8.0f * s;
    if (realm && realm[0]) {
        TextAt(ImVec2(x, midY - LineHeight(TextRole::Muted) * 0.5f), TextRole::Muted, realm);
        x += TextWidth(TextRole::Muted, realm) + 8.0f * s;
    }
    if (tag && tag[0]) {
        const float w = TextWidth(TextRole::Caption, tag) + 12.0f * s;
        const float h = LineHeight(TextRole::Caption) + 4.0f * s;
        draw->AddRectFilled(ImVec2(x, midY - h * 0.5f), ImVec2(x + w, midY + h * 0.5f),
                            ImGui::GetColorU32(theme::Surface3), 3.0f * s);
        TextAt(ImVec2(x + 6.0f * s, midY - LineHeight(TextRole::Caption) * 0.5f), TextRole::Caption, tag, 0.0f,
               theme::TextSecondary);
    }

    // The spec in its own column, and the action at the right end
    const float specX = min.x + width * 0.55f;
    float right = max.x - 8.0f * s;
    if ((cursor || result.hovered) && actionLabel) {
        const float w = ButtonWidth(actionLabel);
        right -= w;
        ImGui::SetCursorScreenPos(ImVec2(right, midY - theme::ControlHeight * s * 0.5f));
        if (Button(actionLabel)) result.clicked = true;
        right -= 12.0f * s;
    }
    if (spec && spec[0]) {
        TextAt(ImVec2(specX, midY - LineHeight(TextRole::Body) * 0.5f), TextRole::Body, spec,
               std::max(right - specX, 1.0f), theme::TextSecondary);
    }
    draw->AddLine(ImVec2(min.x, max.y - 0.5f), ImVec2(max.x, max.y - 0.5f), ImGui::GetColorU32(theme::Divider));
    ImGui::SetCursorScreenPos(ImVec2(min.x, max.y));
    ImGui::Dummy(ImVec2(width, 0.0f));
    ImGui::PopID();
    return result;
}

// --- Ledgers of figures -----------------------------------------------------------

namespace {

// The right edge of each figure column, from the table's left
void figureRights(const FigureColumn* columns, int count, float width, float* rights) {
    const float s = ImGui::GetIO().FontGlobalScale;
    float right = width - 12.0f * s;
    for (int i = count - 1; i >= 0; --i) {
        rights[i] = right;
        right -= columns[i].width + 16.0f * s;
    }
}

constexpr int kMaxFigures = 12;

}  // namespace

void VersusHeader(const char* nameLabel, const FigureColumn* columns, int count, float width, float height) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const float y = min.y + (height - LineHeight(TextRole::Caption)) * 0.5f;
    if (nameLabel) TextAt(ImVec2(min.x + 112.0f * s, y), TextRole::Caption, nameLabel, 0.0f, theme::TextMuted);
    float rights[kMaxFigures];
    count = std::min(count, kMaxFigures);
    figureRights(columns, count, width, rights);
    for (int i = 0; i < count; ++i) {
        if (!columns[i].label) continue;
        TextAt(ImVec2(min.x + rights[i] - TextWidth(TextRole::Caption, columns[i].label), y), TextRole::Caption,
               columns[i].label, 0.0f, theme::TextMuted);
    }
    ImGui::GetWindowDrawList()->AddLine(ImVec2(min.x, min.y + height - 0.5f),
                                        ImVec2(min.x + width, min.y + height - 0.5f),
                                        ImGui::GetColorU32(theme::BorderSubtle));
    ImGui::Dummy(ImVec2(width, height));
}

void VersusLine(const char* who, const char* name, ImU32 nameColour, const char* detail,
                const char* const figures[], ImVec4 figureColour, const FigureColumn* columns, int count,
                float width, float height) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const float midY = min.y + height * 0.5f;
    if (who) {
        TextAt(ImVec2(min.x + 12.0f * s, midY - LineHeight(TextRole::Caption) * 0.5f), TextRole::Caption, who, 100.0f * s,
               theme::TextMuted);
    }
    float x = min.x + 112.0f * s;
    if (name) {
        TextAt(ImVec2(x, midY - LineHeight(TextRole::Subheading) * 0.5f), TextRole::Subheading, name, 0.0f,
               ImGui::ColorConvertU32ToFloat4(nameColour));
        x += TextWidth(TextRole::Subheading, name) + 8.0f * s;
    }
    float rights[kMaxFigures];
    count = std::min(count, kMaxFigures);
    figureRights(columns, count, width, rights);
    if (detail && detail[0]) {
        const float room = (count > 0 ? min.x + rights[0] - columns[0].width : min.x + width) - 16.0f * s - x;
        if (room > 0.0f) {
            TextAt(ImVec2(x, midY - LineHeight(TextRole::Body) * 0.5f), TextRole::Body, detail, room, theme::TextMuted);
        }
    }
    for (int i = 0; i < count; ++i) {
        const char* figure = figures ? figures[i] : nullptr;
        if (!figure) continue;
        TextAt(ImVec2(min.x + rights[i] - TextWidth(TextRole::Number, figure), midY - LineHeight(TextRole::Number) * 0.5f),
               TextRole::Number, figure, 0.0f, figureColour);
    }
    ImGui::GetWindowDrawList()->AddLine(ImVec2(min.x, min.y + height - 0.5f),
                                        ImVec2(min.x + width, min.y + height - 0.5f),
                                        ImGui::GetColorU32(theme::Divider));
    ImGui::Dummy(ImVec2(width, height));
}

void PairBar(const char* label, double userValue, double referenceValue, const char* userText,
             const char* referenceText, ImVec4 userColour, bool userAhead, float width, double scaleMax) {
    const float s = ImGui::GetIO().FontGlobalScale;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const float labelWidth = 190.0f * s;
    const float barHeight = 11.0f * s;
    const float barGap = 3.0f * s;
    const float trackX = origin.x + labelWidth;
    const float trackWidth = std::max(width - labelWidth - 130.0f * s, 60.0f * s);

    TextAt(ImVec2(origin.x, origin.y + 2.0f * s), TextRole::Body, label, labelWidth - 8.0f * s);

    const double peak = scaleMax > 0.0 ? std::max(scaleMax, 1.0) : std::max({userValue, referenceValue, 1.0});
    const auto bar = [&](float y, double value, ImVec4 colour) {
        draw->AddRectFilled(ImVec2(trackX, y), ImVec2(trackX + trackWidth, y + barHeight),
                            ImGui::GetColorU32(theme::Surface2), 2.0f * s);
        const float w = trackWidth * static_cast<float>(std::clamp(value / peak, 0.0, 1.0));
        if (w > 0.0f) {
            draw->AddRectFilled(ImVec2(trackX, y), ImVec2(trackX + w, y + barHeight), ImGui::GetColorU32(colour),
                                2.0f * s);
        }
    };
    bar(origin.y, userValue, userColour);
    bar(origin.y + barHeight + barGap, referenceValue, theme::TextSecondary);

    const float textX = trackX + trackWidth + theme::SpaceS * s;
    TextAt(ImVec2(textX, origin.y - 1.0f * s), TextRole::Body, userText);
    TextAt(ImVec2(textX, origin.y + barHeight + 2.0f * s), TextRole::Secondary, referenceText);

    draw->AddRectFilled(ImVec2(origin.x - 4.0f * s, origin.y),
                        ImVec2(origin.x - 1.0f * s, origin.y + barHeight * 2.0f + barGap),
                        ImGui::GetColorU32(userAhead ? theme::Success : theme::Warn));
    ImGui::Dummy(ImVec2(width, barHeight * 2.0f + 14.0f * s));
}

PullDeltaResult PullDeltaStrip(ImVec2 pos, const PullDelta* pulls, int count, float height, float maxWidth,
                               float scalePercent, int shown, bool reading) {
    const float s = ImGui::GetIO().FontGlobalScale;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    PullDeltaResult result;
    const int slots = count + (reading ? 1 : 0);
    // 14px a pull, down to 6 before the oldest start to slide off
    float pitch = 14.0f * s;
    if (slots * pitch > maxWidth) pitch = std::max(6.0f * s, maxWidth / std::max(slots, 1));
    const float bar = pitch >= 10.0f * s ? 10.0f * s : pitch - 2.0f * s;
    const int fits = std::max(static_cast<int>(maxWidth / pitch), 1);
    const int first = std::max(slots - fits, 0);
    const float reach = height * 0.5f - 3.0f * s;
    const float midY = pos.y;
    const float width = std::min(slots, fits) * pitch;
    result.width = width;
    draw->AddLine(ImVec2(pos.x, midY), ImVec2(pos.x + width, midY), ImGui::GetColorU32(theme::BorderStrong));
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const bool clicked = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    for (int i = first; i < count; ++i) {
        const float x = pos.x + (i - first) * pitch + (pitch - bar) * 0.5f;
        const ImVec2 slotMin(pos.x + (i - first) * pitch, midY - height * 0.5f);
        const ImVec2 slotMax(slotMin.x + pitch, midY + height * 0.5f);
        const bool over = mouse.x >= slotMin.x && mouse.x < slotMax.x && mouse.y >= slotMin.y && mouse.y < slotMax.y &&
                          ImGui::IsWindowHovered();
        if (pulls[i].compared) {
            const float share = scalePercent > 0.0f ? std::min(std::abs(pulls[i].percent) / scalePercent, 1.0f) : 0.0f;
            const float length = std::max(reach * share, 2.0f * s);
            const bool ahead = pulls[i].percent >= 0.0f;
            const ImVec4 colour = ahead ? theme::DeltaBetter : theme::DeltaWorse;
            const ImVec2 a(x, ahead ? midY - length : midY + 1.0f);
            const ImVec2 b(x + bar, ahead ? midY : midY + 1.0f + length);
            draw->AddRectFilled(a, b, ImGui::GetColorU32(colour), 1.0f * s);
        } else {
            draw->AddRect(ImVec2(x, midY - 4.0f * s), ImVec2(x + bar, midY + 4.0f * s),
                          ImGui::GetColorU32(theme::TextDisabled), 1.0f * s);
        }
        if (i == shown || over) {
            draw->AddRect(ImVec2(slotMin.x + 1.0f, slotMin.y), ImVec2(slotMax.x - 1.0f, slotMax.y),
                          ImGui::GetColorU32(i == shown ? theme::TextPrimary : theme::TextMuted), 2.0f * s);
        }
        if (over) {
            result.hovered = i;
            if (clicked) result.clicked = i;
        }
    }
    if (reading) {
        // The pull being read, in the next slot
        const float cx = pos.x + (count - first) * pitch + pitch * 0.5f;
        const float r = 4.0f * s;
        const float t = static_cast<float>(ImGui::GetTime()) * 6.0f;
        draw->PathArcTo(ImVec2(cx, midY), r, t, t + 4.2f, 12);
        draw->PathStroke(ImGui::GetColorU32(theme::TextMuted), ImDrawFlags_None, 1.5f * s);
        KeepAnimating();
    }
    return result;
}

ImVec4 DeltaColour(double delta, bool higherIsBetter) {
    if (delta == 0.0) return theme::TextSecondary;
    return (delta > 0.0) == higherIsBetter ? theme::DeltaBetter : theme::DeltaWorse;
}

namespace {

constexpr float kSplitSquare = 8.0f;
constexpr float kSplitSquareGap = 6.0f;
constexpr float kSplitLegendGap = 20.0f;

}  // namespace

float SplitBarWidth(const char* caption, const SplitPart* parts, int count, float barWidth) {
    const float s = ImGui::GetIO().FontGlobalScale;
    float width = TextWidth(TextRole::Caption, caption) + 12.0f * s + barWidth + 16.0f * s;
    for (int i = 0; i < count; ++i) {
        width += (kSplitSquare + kSplitSquareGap) * s + TextWidth(TextRole::Secondary, parts[i].label);
        if (i + 1 < count) width += kSplitLegendGap * s;
    }
    return width;
}

void SplitBar(ImVec2 leftMid, const char* caption, const SplitPart* parts, int count, float barWidth) {
    const float s = ImGui::GetIO().FontGlobalScale;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float midY = leftMid.y;
    float x = leftMid.x;
    TextAt(ImVec2(x, midY - LineHeight(TextRole::Caption) * 0.5f), TextRole::Caption, caption, 0.0f,
           theme::TextMuted);
    x += TextWidth(TextRole::Caption, caption) + 12.0f * s;

    double total = 0.0;
    for (int i = 0; i < count; ++i) total += std::max(parts[i].amount, 0.0);
    float barX = x;
    for (int i = 0; i < count && total > 0.0; ++i) {
        const float w = barWidth * static_cast<float>(std::max(parts[i].amount, 0.0) / total);
        draw->AddRectFilled(ImVec2(barX, midY - 3.0f * s), ImVec2(barX + w, midY + 3.0f * s),
                            ImGui::GetColorU32(parts[i].colour));
        barX += w;
    }
    x += barWidth + 16.0f * s;

    const float square = kSplitSquare * s;
    for (int i = 0; i < count; ++i) {
        draw->AddRectFilled(ImVec2(x, midY - square * 0.5f), ImVec2(x + square, midY + square * 0.5f),
                            ImGui::GetColorU32(parts[i].colour));
        x += square + kSplitSquareGap * s;
        TextAt(ImVec2(x, midY - LineHeight(TextRole::Secondary) * 0.5f), TextRole::Secondary, parts[i].label);
        x += TextWidth(TextRole::Secondary, parts[i].label) + kSplitLegendGap * s;
    }
}

void VersusDifference(const char* label, const char* const values[], const char* const percents[],
                      const ImVec4 colours[], const FigureColumn* columns, int count, float width, float height) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const float midY = min.y + height * 0.5f;
    if (label) {
        TextAt(ImVec2(min.x + 12.0f * s, midY - LineHeight(TextRole::Caption) * 0.5f), TextRole::Caption, label, 0.0f,
               theme::TextSecondary);
    }
    float rights[kMaxFigures];
    count = std::min(count, kMaxFigures);
    figureRights(columns, count, width, rights);
    for (int i = 0; i < count; ++i) {
        float right = min.x + rights[i];
        ImVec4 colour = colours ? colours[i] : theme::TextSecondary;
        if (percents && percents[i] && percents[i][0]) {
            ImVec4 faded = colour;
            faded.w *= 0.75f;
            const float w = TextWidth(TextRole::NumberSmall, percents[i]);
            TextAt(ImVec2(right - w, midY - LineHeight(TextRole::NumberSmall) * 0.5f), TextRole::NumberSmall,
                   percents[i], 0.0f, faded);
            right -= w + 8.0f * s;
        }
        if (values && values[i]) {
            TextAt(ImVec2(right - TextWidth(TextRole::Number, values[i]), midY - LineHeight(TextRole::Number) * 0.5f),
                   TextRole::Number, values[i], 0.0f, colour);
        }
    }
    ImGui::GetWindowDrawList()->AddLine(ImVec2(min.x, min.y + height - 0.5f),
                                        ImVec2(min.x + width, min.y + height - 0.5f),
                                        ImGui::GetColorU32(theme::BorderSubtle));
    ImGui::Dummy(ImVec2(width, height));
}

LedgerLineResult LedgerLine(const char* id, ImTextureID icon, const char* text, const char* const figures[],
                            const ImVec4 colours[], const FigureColumn* columns, int count, float width, float height,
                            bool go, bool cursor) {
    const float s = ImGui::GetIO().FontGlobalScale;
    ImGui::PushID(id);
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const ImVec2 max(min.x + width, min.y + height);
    LedgerLineResult result;
    result.clicked = ImGui::InvisibleButton("##line", ImVec2(width, height));
    const bool hovered = ImGui::IsItemHovered();
    result.hovered = hovered;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (hovered || cursor) draw->AddRectFilled(min, max, ImGui::GetColorU32(RowHover()));
    if (cursor) draw->AddRectFilled(min, ImVec2(min.x + 2.0f * s, max.y), ImGui::GetColorU32(theme::Accent));
    // The chevron's column comes off the figures' width
    const float goW = go ? 24.0f * s : 0.0f;
    if (go) {
        const float size = 12.0f * s;
        icons::ChevronRight(draw, ImVec2(max.x - 6.0f * s - size, min.y + (height - size) * 0.5f), size,
                            ImGui::GetColorU32(hovered || cursor ? theme::TextPrimary : theme::TextDisabled));
    }
    width -= goW;
    const float midY = min.y + height * 0.5f;
    float x = min.x + 12.0f * s;
    const float iconSize = 20.0f * s;
    if (icon) {
        draw->AddImageRounded(icon, ImVec2(x, midY - iconSize * 0.5f), ImVec2(x + iconSize, midY + iconSize * 0.5f),
                              ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, 2.0f * s);
        draw->AddRect(ImVec2(x, midY - iconSize * 0.5f), ImVec2(x + iconSize, midY + iconSize * 0.5f),
                      IM_COL32(0, 0, 0, 115), 2.0f * s);
    }
    x += iconSize + 12.0f * s;

    float rights[kMaxFigures];
    count = std::min(count, kMaxFigures);
    figureRights(columns, count, width, rights);
    const float textRight = (count > 0 ? min.x + rights[0] - columns[0].width : max.x) - 24.0f * s;
    if (text) {
        const bool cut = TextWidth(TextRole::Body, text) > textRight - x;
        TextAt(ImVec2(x, midY - LineHeight(TextRole::Body) * 0.5f), TextRole::Body, text, std::max(textRight - x, 1.0f));
        if (cut && hovered) ShowTooltip(text);
    }
    for (int i = 0; i < count; ++i) {
        const char* figure = figures ? figures[i] : nullptr;
        if (!figure || !figure[0]) continue;
        TextAt(ImVec2(min.x + rights[i] - TextWidth(TextRole::Number, figure), midY - LineHeight(TextRole::Number) * 0.5f),
               TextRole::Number, figure, 0.0f, colours ? colours[i] : theme::TextPrimary);
    }
    draw->AddLine(ImVec2(min.x, max.y - 0.5f), ImVec2(max.x, max.y - 0.5f), ImGui::GetColorU32(theme::Divider));
    ImGui::SetCursorScreenPos(ImVec2(min.x, max.y));
    ImGui::Dummy(ImVec2(width + goW, 0.0f));
    ImGui::PopID();
    return result;
}

// --- Rulings --------------------------------------------------------------------

namespace {

// The x of each part of a ruling row, from its left edge. The decision
// (role, then confirm) comes straight after the spell; the reason and the
// figures that back it follow.
struct RulingColumnsX {
    float nameEnd = 0.0f;
    float why = 0.0f;
    float whyRight = 0.0f;
    float figureRights[kMaxFigures] = {};
    float role = 0.0f;
    float roleWidth = 0.0f;
    float state = 0.0f;
    float key = 0.0f;
    float keyWidth = 0.0f;
};

RulingColumnsX rulingColumns(const RulingLayout& layout, float width) {
    const float s = ImGui::GetIO().FontGlobalScale;
    RulingColumnsX x;
    const int count = std::min(layout.figureCount, kMaxFigures);
    const bool hasKey = layout.key > 0.0f;
    x.nameEnd = std::clamp(width * 0.26f, 260.0f * s, 380.0f * s);
    x.roleWidth = layout.role * s;
    x.keyWidth = layout.key * s;

    // Large text in a narrow window: the cells give up width before the
    // figures would run into them
    float over = x.nameEnd + x.roleWidth + layout.state * s + x.keyWidth + (hasKey ? 72.0f : 60.0f) * s - width;
    for (int i = 0; i < count; ++i) over += layout.figures[i].width + 16.0f * s;
    const auto giveUp = [&over](float& cell, float least) {
        const float cut = std::clamp(over, 0.0f, std::max(0.0f, cell - least));
        cell -= cut;
        over -= cut;
    };
    if (hasKey) giveUp(x.keyWidth, 120.0f * s);
    giveUp(x.roleWidth, 184.0f * s);
    giveUp(x.nameEnd, 200.0f * s);

    x.role = x.nameEnd + 16.0f * s;
    x.state = x.role + x.roleWidth + 12.0f * s;
    x.key = x.state + layout.state * s + 12.0f * s;
    x.why = (hasKey ? x.key + x.keyWidth : x.state + layout.state * s) + 32.0f * s;
    float right = width - 16.0f * s;
    for (int i = count - 1; i >= 0; --i) {
        x.figureRights[i] = right;
        right -= layout.figures[i].width + 16.0f * s;
    }
    x.whyRight = right - 8.0f * s;
    return x;
}

}  // namespace

void RulingHeader(const char* nameLabel, const char* whyLabel, const char* roleLabel, const RulingLayout& layout,
                  float width, float height, const char* keyLabel) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const RulingColumnsX x = rulingColumns(layout, width);
    const float y = min.y + (height - LineHeight(TextRole::Caption)) * 0.5f;
    TextAt(ImVec2(min.x + 44.0f * s, y), TextRole::Caption, nameLabel, 0.0f, theme::TextMuted);
    if (whyLabel && x.whyRight - x.why >= TextWidth(TextRole::Caption, whyLabel)) {
        TextAt(ImVec2(min.x + x.why, y), TextRole::Caption, whyLabel, 0.0f, theme::TextMuted);
    }
    for (int i = 0; i < std::min(layout.figureCount, kMaxFigures); ++i) {
        const char* label = layout.figures[i].label;
        if (label) TextAt(ImVec2(min.x + x.figureRights[i] - TextWidth(TextRole::Caption, label), y), TextRole::Caption,
                          label, 0.0f, theme::TextMuted);
    }
    TextAt(ImVec2(min.x + x.role + 8.0f * s, y), TextRole::Caption, roleLabel, 0.0f, theme::TextMuted);
    if (keyLabel && layout.key > 0.0f) {
        TextAt(ImVec2(min.x + x.key + 8.0f * s, y), TextRole::Caption, keyLabel, 0.0f, theme::TextMuted);
    }
    ImGui::GetWindowDrawList()->AddLine(ImVec2(min.x, min.y + height - 0.5f),
                                        ImVec2(min.x + width, min.y + height - 0.5f),
                                        ImGui::GetColorU32(theme::BorderSubtle));
    ImGui::Dummy(ImVec2(width, height));
}

RulingRowResult RulingRow(const char* id, ImTextureID icon, const char* name, const char* nameDetail, const char* why,
                          const char* const figures[], const RulingLayout& layout, const char* role,
                          const char* suggestedLabel, bool ruled, const char* confirmLabel, const char* ruledLabel,
                          bool cursor, float width, float height, const RulingKey* key) {
    const float s = ImGui::GetIO().FontGlobalScale;
    RulingRowResult result;
    ImGui::PushID(id);
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const ImVec2 max(min.x + width, min.y + height);
    const RulingColumnsX x = rulingColumns(layout, width);
    ImGui::SetNextItemAllowOverlap();
    ImGui::InvisibleButton("##row", ImVec2(width, height));
#if AWOWLAB_UI_CAPTURE
    imgui_item_log::labelLastItem(name);
#endif
    result.hovered = ImGui::IsItemHovered();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (cursor || result.hovered) draw->AddRectFilled(min, max, ImGui::GetColorU32(theme::Surface1));
    if (cursor) draw->AddRectFilled(min, ImVec2(min.x + 2.0f * s, max.y), ImGui::GetColorU32(theme::Accent));
    const float midY = min.y + height * 0.5f;

    const float iconSize = 20.0f * s;
    if (icon) {
        draw->AddImageRounded(icon, ImVec2(min.x + 12.0f * s, midY - iconSize * 0.5f),
                              ImVec2(min.x + 12.0f * s + iconSize, midY + iconSize * 0.5f), ImVec2(0, 0), ImVec2(1, 1),
                              IM_COL32_WHITE, 2.0f * s);
    }
    float nx = min.x + 44.0f * s;
    const float nameRoom = min.x + x.nameEnd - nx;
    TextAt(ImVec2(nx, midY - LineHeight(TextRole::Subheading) * 0.5f), TextRole::Subheading, name, nameRoom);
    nx += std::min(TextWidth(TextRole::Subheading, name), nameRoom) + 8.0f * s;
    if (nameDetail && nameDetail[0] && nx < min.x + x.nameEnd) {
        TextAt(ImVec2(nx, midY - LineHeight(TextRole::NumberSmall) * 0.5f), TextRole::NumberSmall, nameDetail,
               min.x + x.nameEnd - nx, theme::TextMuted);
    }
    if (why && why[0] && x.whyRight > x.why) {
        const float room = x.whyRight - x.why;
        TextAt(ImVec2(min.x + x.why, midY - LineHeight(TextRole::Body) * 0.5f), TextRole::Body, why, room,
               theme::TextMuted);
        if (result.hovered && TextWidth(TextRole::Body, why) > room &&
            ImGui::IsMouseHoveringRect(ImVec2(min.x + x.why, min.y), ImVec2(min.x + x.whyRight, max.y))) {
            ShowTooltip(why);
        }
    }
    for (int i = 0; i < std::min(layout.figureCount, kMaxFigures); ++i) {
        const char* figure = figures ? figures[i] : nullptr;
        if (!figure || !figure[0]) continue;
        TextAt(ImVec2(min.x + x.figureRights[i] - TextWidth(TextRole::Number, figure),
                      midY - LineHeight(TextRole::Number) * 0.5f),
               TextRole::Number, figure, 0.0f, theme::TextSecondary);
    }

    // The role, as a menu cell
    result.roleMin = ImVec2(min.x + x.role, midY - theme::ControlHeight * s * 0.5f);
    result.roleMax = ImVec2(result.roleMin.x + x.roleWidth, midY + theme::ControlHeight * s * 0.5f);
    ImGui::SetCursorScreenPos(result.roleMin);
    if (ImGui::InvisibleButton("##role", ImVec2(x.roleWidth, theme::ControlHeight * s))) result.roleClicked = true;
    if (ImGui::IsItemHovered()) {
        draw->AddRectFilled(result.roleMin, result.roleMax, ImGui::GetColorU32(theme::Surface2), 4.0f * s);
    }
    float rx = result.roleMin.x + 8.0f * s;
    const float roleEnd = result.roleMax.x - 26.0f * s;  // before the chevron
    TextAt(ImVec2(rx, midY - LineHeight(TextRole::Body) * 0.5f), TextRole::Body, role, roleEnd - rx,
           ruled ? theme::TextPrimary : theme::TextSecondary);
    rx += TextWidth(TextRole::Body, role) + 8.0f * s;
    if (!ruled && suggestedLabel && rx + TextWidth(TextRole::Caption, suggestedLabel) <= roleEnd) {
        TextAt(ImVec2(rx, midY - LineHeight(TextRole::Caption) * 0.5f), TextRole::Caption, suggestedLabel, 0.0f,
               theme::TextMuted);
    }
    const float chevron = 10.0f * s;
    icons::ChevronDown(draw, ImVec2(result.roleMax.x - 8.0f * s - chevron, midY - chevron * 0.5f), chevron,
                       ImGui::GetColorU32(theme::TextMuted));

    // The state
    if (ruled) {
        const float check = 12.0f * s;
        icons::Check(draw, ImVec2(min.x + x.state, midY - check * 0.5f), check, ImGui::GetColorU32(theme::Success));
        TextAt(ImVec2(min.x + x.state + check + 6.0f * s, midY - LineHeight(TextRole::Caption) * 0.5f),
               TextRole::Caption, ruledLabel, 0.0f, theme::Success);
    } else {
        ImGui::SetCursorScreenPos(ImVec2(min.x + x.state, midY - theme::ControlHeight * s * 0.5f));
        if (Button(confirmLabel)) result.confirmClicked = true;
    }

    // The key: keycaps when set, a box to click otherwise
    if (key && layout.key > 0.0f) {
        const float boxH = theme::ControlHeight * s;
        const ImVec2 keyMin(min.x + x.key, midY - boxH * 0.5f);
        const ImVec2 keyMax(keyMin.x + x.keyWidth, midY + boxH * 0.5f);
        ImGui::SetCursorScreenPos(keyMin);
        if (ImGui::InvisibleButton("##key", ImVec2(keyMax.x - keyMin.x, boxH))) result.keyClicked = true;
#if AWOWLAB_UI_CAPTURE
        if (key->text) imgui_item_log::labelLastItem(key->text);
#endif
        const bool hovered = ImGui::IsItemHovered();
        if (hovered) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            if (key->tooltip) ShowTooltip(key->tooltip);
        }
        const float radius = 4.0f * s;
        const float textY = midY - LineHeight(TextRole::Body) * 0.5f;
        switch (key->state) {
            case KeyCellState::Set: {
                if (hovered) draw->AddRectFilled(keyMin, keyMax, ImGui::GetColorU32(theme::Surface2), radius);
                float kx = keyMin.x + 8.0f * s;
                for (int i = 0; i < key->partCount; ++i) {
                    const float w = TextWidth(TextRole::Number, key->parts[i]) + 12.0f * s;
                    const float h = 24.0f * s;
                    const ImVec2 capMin(kx, midY - h * 0.5f);
                    const ImVec2 capMax(kx + w, midY + h * 0.5f);
                    draw->AddRectFilled(capMin, capMax, ImGui::GetColorU32(theme::Surface2), radius);
                    draw->AddRect(capMin, capMax, ImGui::GetColorU32(theme::BorderStrong), radius, 0, theme::BorderThin);
                    TextAt(ImVec2(kx + 6.0f * s, midY - LineHeight(TextRole::Number) * 0.5f), TextRole::Number,
                           key->parts[i], 0.0f, theme::TextPrimary);
                    kx += w + 4.0f * s;
                }
                break;
            }
            case KeyCellState::Wanted: {
                ImVec4 edge = theme::Warn;
                edge.w *= 0.4f;
                if (hovered) draw->AddRectFilled(keyMin, keyMax, ImGui::GetColorU32(theme::Surface2), radius);
                draw->AddRect(keyMin, keyMax, ImGui::GetColorU32(edge), radius, 0, theme::BorderThin);
                TextAt(ImVec2(keyMin.x + 10.0f * s, textY), TextRole::Body, key->text, 0.0f, theme::Warn);
                break;
            }
            case KeyCellState::Capturing:
            case KeyCellState::Refused: {
                draw->AddRectFilled(keyMin, keyMax, ImGui::GetColorU32(theme::Surface2), radius);
                draw->AddRect(keyMin, keyMax, ImGui::GetColorU32(theme::Accent), radius, 0, theme::BorderThin);
                TextAt(ImVec2(keyMin.x + 10.0f * s, textY), TextRole::Body, key->text, keyMax.x - keyMin.x - 20.0f * s,
                       key->state == KeyCellState::Refused ? theme::Warn : theme::TextPrimary);
                break;
            }
            case KeyCellState::Empty:
                if (hovered) {
                    draw->AddRectFilled(keyMin, keyMax, ImGui::GetColorU32(theme::Surface2), radius);
                    if (key->text) {
                        TextAt(ImVec2(keyMin.x + 10.0f * s, textY), TextRole::Body, key->text, 0.0f,
                               theme::TextSecondary);
                    }
                } else {
                    TextAt(ImVec2(keyMin.x + 10.0f * s, textY), TextRole::Body, "\xE2\x80\x93", 0.0f,
                           theme::TextMuted);
                }
                break;
        }
    }
    draw->AddLine(ImVec2(min.x, max.y - 0.5f), ImVec2(max.x, max.y - 0.5f), ImGui::GetColorU32(theme::Divider));
    ImGui::SetCursorScreenPos(ImVec2(min.x, max.y));
    ImGui::Dummy(ImVec2(width, 0.0f));
    ImGui::PopID();
    return result;
}

// --- Views in place of the list ----------------------------------------------

bool ViewBar(const char* backLabel, const char* title, const char* right, ImVec2 min, float width, float height) {
    const float s = ImGui::GetIO().FontGlobalScale;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float midY = min.y + height * 0.5f;
    ImGui::SetCursorScreenPos(ImVec2(min.x - 8.0f * s, midY - theme::ControlHeight * s * 0.5f));
    const bool back = Button(backLabel, ButtonVariant::Ghost, ButtonSize::Md, ImVec2(0, 0), icons::ChevronLeft);
    float x = ImGui::GetItemRectMax().x + 12.0f * s;
    draw->AddLine(ImVec2(x, midY - 8.0f * s), ImVec2(x, midY + 8.0f * s), ImGui::GetColorU32(theme::BorderStrong));
    x += 12.0f * s;
    if (title) {
        TextAt(ImVec2(x, midY - LineHeight(TextRole::Subheading) * 0.5f), TextRole::Subheading, title);
    }
    if (right && right[0]) {
        const float w = TextWidth(TextRole::Caption, right);
        TextAt(ImVec2(min.x + width - w, midY - LineHeight(TextRole::Caption) * 0.5f), TextRole::Caption, right, 0.0f,
               theme::TextMuted);
    }
    draw->AddLine(ImVec2(min.x, min.y + height - 0.5f), ImVec2(min.x + width, min.y + height - 0.5f),
                  ImGui::GetColorU32(theme::BorderSubtle));
    ImGui::SetCursorScreenPos(ImVec2(min.x, min.y + height));
    ImGui::Dummy(ImVec2(width, 0.0f));
    return back;
}

ImVec2 FormRow(const char* label, float labelWidth, float width, float height) {
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const float midY = min.y + height * 0.5f;
    TextAt(ImVec2(min.x, midY - LineHeight(TextRole::Body) * 0.5f), TextRole::Body, label, labelWidth,
           theme::TextSecondary);
    ImGui::GetWindowDrawList()->AddLine(ImVec2(min.x, min.y + height - 0.5f),
                                        ImVec2(min.x + width, min.y + height - 0.5f),
                                        ImGui::GetColorU32(theme::Divider));
    ImGui::Dummy(ImVec2(width, height));
    ImGui::SetCursorScreenPos(ImVec2(min.x, min.y + height));
    return ImVec2(min.x + labelWidth, midY);
}

// --- Run steps -------------------------------------------------------------------

void RunStep(int number, RunState state, const char* title, const char* detail, const char* figure,
             const char* time, float progress, float width, float height) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const ImVec2 min = ImGui::GetCursorScreenPos();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const bool waiting = state == RunState::Waiting;
    const float titleY = detail && detail[0] ? min.y + 10.0f * s
                                             : min.y + (height - LineHeight(TextRole::Subheading)) * 0.5f;
    const float markerY = titleY + LineHeight(TextRole::Subheading) * 0.5f;

    // The marker, centred in a 20px column
    const float markerX = min.x + 10.0f * s;
    switch (state) {
        case RunState::Waiting:
        case RunState::Running: {
            if (state == RunState::Running) {
                const float radius = 7.0f * s;
                ImGui::SetCursorScreenPos(ImVec2(markerX - radius,
                                                 markerY - std::max(radius * 2.0f, ImGui::GetTextLineHeight()) * 0.5f));
                Spinner(nullptr, radius);
            } else {
                char digits[8];
                std::snprintf(digits, sizeof(digits), "%d", number);
                const float w = TextWidth(TextRole::Number, digits);
                TextAt(ImVec2(markerX - w * 0.5f, markerY - LineHeight(TextRole::Number) * 0.5f), TextRole::Number,
                       digits, 0.0f, theme::TextDisabled);
            }
            break;
        }
        case RunState::Done: {
            const float size = 12.0f * s;
            icons::Check(draw, ImVec2(markerX - size * 0.5f, markerY - size * 0.5f), size,
                         ImGui::GetColorU32(theme::Success));
            break;
        }
        case RunState::Failed: {
            const float half = 4.5f * s;
            const ImU32 colour = ImGui::GetColorU32(theme::Danger);
            draw->AddLine(ImVec2(markerX - half, markerY - half), ImVec2(markerX + half, markerY + half), colour,
                          1.5f * s);
            draw->AddLine(ImVec2(markerX + half, markerY - half), ImVec2(markerX - half, markerY + half), colour,
                          1.5f * s);
            break;
        }
    }

    // The right end: the time, then the figure before it
    float right = min.x + width;
    if (time && time[0]) {
        const float w = TextWidth(TextRole::NumberSmall, time);
        TextAt(ImVec2(right - w, markerY - LineHeight(TextRole::NumberSmall) * 0.5f), TextRole::NumberSmall, time, 0.0f,
               theme::TextMuted);
        right -= w + 16.0f * s;
    }
    if (figure && figure[0]) {
        const float w = TextWidth(TextRole::Number, figure);
        TextAt(ImVec2(right - w, markerY - LineHeight(TextRole::Number) * 0.5f), TextRole::Number, figure, 0.0f,
               waiting ? theme::TextDisabled : theme::TextSecondary);
        right -= w + 16.0f * s;
    }

    const float textX = min.x + 32.0f * s;
    TextAt(ImVec2(textX, titleY), TextRole::Subheading, title, right - textX,
           waiting ? theme::TextMuted : theme::TextPrimary);
    if (detail && detail[0]) {
        TextAt(ImVec2(textX, titleY + LineHeight(TextRole::Subheading) + 2.0f * s), TextRole::Muted, detail,
               min.x + width - textX);
    }

    if (state == RunState::Running && progress >= 0.0f) {
        const float y = min.y + height - 2.0f * s;
        draw->AddRectFilled(ImVec2(textX, y), ImVec2(min.x + width, min.y + height), ImGui::GetColorU32(theme::Surface3));
        draw->AddRectFilled(ImVec2(textX, y),
                            ImVec2(textX + (min.x + width - textX) * std::clamp(progress, 0.0f, 1.0f), min.y + height),
                            ImGui::GetColorU32(theme::Accent));
    } else {
        draw->AddLine(ImVec2(min.x, min.y + height - 0.5f), ImVec2(min.x + width, min.y + height - 0.5f),
                      ImGui::GetColorU32(theme::Divider));
    }
    ImGui::SetCursorScreenPos(min);
    ImGui::Dummy(ImVec2(width, height));
    ImGui::SetCursorScreenPos(ImVec2(min.x, min.y + height));
}

// --- Loading -------------------------------------------------------------------

void LoadingPanel(const char* title, const char* message, float progress) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float width = std::min(420.0f * s, viewport->WorkSize.x - 48.0f * s);
    const float left = viewport->WorkPos.x + (viewport->WorkSize.x - width) * 0.5f;
    const float titleH = LineHeight(TextRole::Subheading);
    const float messageH = LineHeight(TextRole::Secondary);
    const float barH = 2.0f * s;
    const float height = titleH + 8.0f * s + messageH + 16.0f * s + barH;
    const float top = viewport->WorkPos.y + (viewport->WorkSize.y - height) * 0.5f;
    ImDrawList* draw = ImGui::GetForegroundDrawList();

    // Drawn over everything, with no window of its own, so it needs none of
    // the window state a page sets up
    const auto at = [&](ImVec2 pos, TextRole role, const char* text) {
        const ImVec4 colour = role == TextRole::Subheading ? theme::TextPrimary : theme::TextSecondary;
        ImFont* font = role == TextRole::Subheading && theme::fonts().medium ? theme::fonts().medium
                                                                               : ImGui::GetFont();
        draw->AddText(font, font->FontSize * s, pos, ImGui::GetColorU32(colour), text);
    };
    at(ImVec2(left, top), TextRole::Subheading, title ? title : "");
    at(ImVec2(left, top + titleH + 8.0f * s), TextRole::Secondary, message ? message : "");

    const float barY = top + titleH + 8.0f * s + messageH + 16.0f * s;
    draw->AddRectFilled(ImVec2(left, barY), ImVec2(left + width, barY + barH), ImGui::GetColorU32(theme::Surface2));
    if (progress >= 0.0f) {
        const float fill = width * std::clamp(progress, 0.0f, 1.0f);
        draw->AddRectFilled(ImVec2(left, barY), ImVec2(left + fill, barY + barH), ImGui::GetColorU32(theme::Accent));
    } else {
        // Not known how far along: a third of the bar sliding across
        const float segment = width / 3.0f;
        const float t = static_cast<float>(std::fmod(ImGui::GetTime() * 0.6, 1.0));
        const float x0 = left - segment + (width + segment) * t;
        draw->AddRectFilled(ImVec2(std::max(x0, left), barY), ImVec2(std::min(x0 + segment, left + width), barY + barH),
                            ImGui::GetColorU32(theme::Accent));
        KeepAnimating();
    }
}

// --- Setup check -------------------------------------------------------------

ImVec2 SetupStep(int number, const char* title, const char* detail, const char* code, bool detailMono,
                 SetupState state, const char* stateText, float width, float height, float actionWidth) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const ImVec2 min = ImGui::GetCursorScreenPos();
    ImDrawList* draw = ImGui::GetWindowDrawList();

    char digits[8];
    std::snprintf(digits, sizeof(digits), "%d", number);
    const float titleY = min.y + 12.0f * s;
    TextAt(ImVec2(min.x + 4.0f * s, titleY + (LineHeight(TextRole::Subheading) - LineHeight(TextRole::Number)) * 0.5f),
           TextRole::Number, digits, 0.0f, theme::TextMuted);
    const float textX = min.x + 32.0f * s;
    TextAt(ImVec2(textX, titleY), TextRole::Subheading, title);

    // The detail, with a code chip in place of %s when there is one
    const float detailY = min.y + 36.0f * s;
    const TextRole role = detailMono ? TextRole::Number : TextRole::Muted;
    const float right = min.x + width - (actionWidth > 0.0f ? actionWidth + 16.0f * s : 0.0f);
    const char* split = code ? std::strstr(detail, "%s") : nullptr;
    if (!split) {
        TextAt(ImVec2(textX, detailY), role, detail, right - textX - 120.0f * s);
    } else {
        const std::string before(detail, split);
        float x = textX;
        TextAt(ImVec2(x, detailY), role, before.c_str());
        x += TextWidth(role, before.c_str());
        const float pad = 5.0f * s;
        const float codeW = TextWidth(TextRole::Number, code);
        const float lineH = LineHeight(role);
        draw->AddRectFilled(ImVec2(x, detailY - 1.0f * s), ImVec2(x + codeW + 2.0f * pad, detailY + lineH + 1.0f * s),
                            ImGui::GetColorU32(theme::Surface2), 3.0f * s);
        TextAt(ImVec2(x + pad, detailY + (lineH - LineHeight(TextRole::Number)) * 0.5f), TextRole::Number, code, 0.0f,
               theme::TextPrimary);
        x += codeW + 2.0f * pad;
        TextAt(ImVec2(x, detailY), role, split + 2);
    }

    // Its state, at the right, before any action
    if (state != SetupState::None && stateText) {
        const ImVec4 colour = state == SetupState::Good ? theme::Success
                            : state == SetupState::Bad  ? theme::Warn
                                                        : theme::TextMuted;
        const float midY = min.y + height * 0.5f;
        float x = right - TextWidth(TextRole::Subheading, stateText);
        TextAt(ImVec2(x, midY - LineHeight(TextRole::Subheading) * 0.5f), TextRole::Subheading, stateText, 0.0f,
               colour);
        if (state == SetupState::Good) {
            const float check = 12.0f * s;
            x -= check + 6.0f * s;
            icons::Check(draw, ImVec2(x, midY - check * 0.5f), check, ImGui::GetColorU32(theme::Success));
        }
    }

    draw->AddLine(ImVec2(min.x, min.y + height - 0.5f), ImVec2(min.x + width, min.y + height - 0.5f),
                  ImGui::GetColorU32(theme::Divider));
    ImGui::Dummy(ImVec2(width, height));
    // The next step goes straight under this one, wherever the window's
    // own left edge is
    ImGui::SetCursorScreenPos(ImVec2(min.x, min.y + height));
    return ImVec2(min.x + width - actionWidth, min.y + (height - theme::ControlHeight * s) * 0.5f);
}

// --- Motion ------------------------------------------------------------------

namespace {

// The last frame on which something was still easing
int gLastMovingFrame = -1;

}  // namespace

float Animate(ImGuiID id, float target, float speed) {
    ImGuiStorage* storage = ImGui::GetStateStorage();
    float* value = storage->GetFloatRef(id, target);
    const float dt = ImGui::GetIO().DeltaTime;
    const float step = 1.0f - std::exp(-speed * dt);
    *value += (target - *value) * step;
    if (std::fabs(target - *value) < 0.001f) {
        *value = target;
    } else {
        gLastMovingFrame = ImGui::GetFrameCount();
    }
    return *value;
}

void KeepAnimating() {
    gLastMovingFrame = ImGui::GetFrameCount();
}

bool Animating() {
    return gLastMovingFrame >= ImGui::GetFrameCount() - 1;
}

}  // namespace awlui
