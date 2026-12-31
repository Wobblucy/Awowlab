#include <cmath>
#include <cfloat>
#include <string>
#include <vector>
#include <unordered_map>
#include <cstdio>
#include "AwlUI/Layout.h"

#include "AwlUI/Components.h"
#include "AwlUI/Icons.h"
#include "AwlUI/Text.h"
#include "AwlUI/Widgets.h"
#if AWOWLAB_UI_CAPTURE
#include "Core/ImGuiItemLog.h"
#endif
#include <imgui_internal.h>

#include <algorithm>

namespace awlui {

float Scale() {
    return ImGui::GetIO().FontGlobalScale;
}

namespace {
// ImGui works the text size out again only when a font is set
void setScale(float scale) {
    ImGui::GetIO().FontGlobalScale = scale;
    ImGui::PushFont(ImGui::GetFont());
    ImGui::PopFont();
}
}  // namespace

ScaleFor::ScaleFor(float scale) : was_(Scale()) { setScale(scale); }
ScaleFor::~ScaleFor() { setScale(was_); }

double Now() {
    return ImGui::GetTime();
}

float FrameSeconds() {
    return ImGui::GetIO().DeltaTime;
}

void BeginPage(const char* id, ImVec4 background) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar |
                                   ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBringToFrontOnFocus |
                                   ImGuiWindowFlags_NoNavFocus;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, background);
    ImGui::Begin(id, nullptr, flags);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
}

void EndPage() {
    ImGui::End();
}

ImVec2 PageOrigin() {
    return ImGui::GetMainViewport()->WorkPos;
}

ImVec2 PageSize() {
    return ImGui::GetMainViewport()->WorkSize;
}

ImVec2 Cursor() {
    return ImGui::GetCursorScreenPos();
}

void MoveTo(ImVec2 screenPos) {
    ImGui::SetCursorScreenPos(screenPos);
}

void MoveToInArea(ImVec2 pos) {
    ImGui::SetCursorPos(pos);
}

void SameLine() {
    ImGui::SameLine();
}

void NextItemWidth(float width) {
    ImGui::SetNextItemWidth(width);
}

void SameLineAt(float x) {
    ImGui::SameLine(x);
}

ImVec2 Available() {
    return ImGui::GetContentRegionAvail();
}

void Reserve(ImVec2 size) {
    ImGui::Dummy(size);
}

void NameLastItem([[maybe_unused]] const char* name) {
#if AWOWLAB_UI_CAPTURE
    imgui_item_log::labelLastItem(name);
#endif
}

bool HitArea(const char* id, ImVec2 size, [[maybe_unused]] const char* says) {
    const bool pressed = ImGui::InvisibleButton(id, ImVec2(std::max(size.x, 1.0f), std::max(size.y, 1.0f)));
#if AWOWLAB_UI_CAPTURE
    if (says) imgui_item_log::labelLastItem(says);
#endif
    return pressed;
}

ImVec2 LastItemMin() {
    return ImGui::GetItemRectMin();
}

ImVec2 LastItemMax() {
    return ImGui::GetItemRectMax();
}

bool LastItemHovered() {
    return ImGui::IsItemHovered();
}

ImVec2 MousePos() {
    return ImGui::GetMousePos();
}

ImVec2 DisplaySize() {
    return ImGui::GetIO().DisplaySize;
}

bool WindowFocused() {
    return ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
}

bool MouseIn(ImVec2 min, ImVec2 max) {
    return ImGui::IsMouseHoveringRect(min, max);
}

bool MouseClicked() {
    return ImGui::IsMouseClicked(ImGuiMouseButton_Left);
}

void FocusLastItem() {
    ImGui::SetItemDefaultFocus();
}

void FocusNext() {
    ImGui::SetKeyboardFocusHere();
}

bool JustOpened() {
    return ImGui::IsWindowAppearing();
}

void FocusNextPage() {
    ImGui::SetNextWindowFocus();
}

void PushId(const char* id) {
    ImGui::PushID(id);
}

void PushId(int id) {
    ImGui::PushID(id);
}

void PopId() {
    ImGui::PopID();
}

void BeginDisabled(bool disabled) {
    ImGui::BeginDisabled(disabled);
}

void EndDisabled() {
    ImGui::EndDisabled();
}

void PushSpacing(ImVec2 spacing) {
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, spacing);
}

void PopSpacing() {
    ImGui::PopStyleVar();
}

void PushWrapWidth(float width) {
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
}

void PopWrapWidth() {
    ImGui::PopTextWrapPos();
}

namespace {

struct FrameState {
    bool collapsed = false;
    ImVec2 expandedSize;      // the size to go back to when expanded
    bool resizeTo = false;    // set the size once on the next Begin
    float dragDistance = 0.0f;
};
std::unordered_map<ImGuiID, FrameState> gFrames;

// Whether the body child was begun, per open frame, for EndToolWindow
std::vector<bool> gFrameBodies;

ImVec2 gAreaMin(0.0f, 0.0f);
ImVec2 gAreaMax(0.0f, 0.0f);
bool gAreaSet = false;

}  // namespace

void SetToolWindowArea(ImVec2 min, ImVec2 max) {
    gAreaMin = min;
    gAreaMax = max;
    gAreaSet = true;
}

ImVec2 ToolWindowArea(ImVec2* max) {
    if (!gAreaSet) {
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        if (max) *max = ImVec2(viewport->WorkPos.x + viewport->WorkSize.x, viewport->WorkPos.y + viewport->WorkSize.y);
        return viewport->WorkPos;
    }
    if (max) *max = gAreaMax;
    return gAreaMin;
}

float ToolWindowTitleHeight() {
    return 32.0f * ImGui::GetIO().FontGlobalScale;
}

bool InToolWindowBody() {
    return !gFrameBodies.empty() && gFrameBodies.back();
}

ImVec4 RowHover() {
    return InToolWindowBody() ? theme::Surface2 : theme::Surface1;
}

bool ToolWindowCollapsed(const char* id) {
    const auto it = gFrames.find(ImGui::GetID(id));
    return it != gFrames.end() && it->second.collapsed;
}

void SetToolWindowCollapsed(const char* id, bool collapsed) {
    FrameState& state = gFrames[ImGui::GetID(id)];
    if (state.collapsed == collapsed) return;
    if (state.collapsed) state.resizeTo = true;
    state.collapsed = collapsed;
}

ToolWindowFrame BeginToolWindow(const ToolWindowSpec& spec) {
    const float s = ImGui::GetIO().FontGlobalScale;
    const float titleH = ToolWindowTitleHeight();
    const ImGuiID key = ImGui::GetID(spec.id);
    FrameState& state = gFrames[key];
    const bool fixed = spec.layout == ToolWindowLayout::Fixed;

    if (spec.focus) ImGui::SetNextWindowFocus();
    if (fixed) {
        const float height = state.collapsed ? titleH : spec.placeMax.y - spec.placeMin.y;
        ImGui::SetNextWindowPos(spec.placeMin, ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(spec.placeMax.x - spec.placeMin.x, height), ImGuiCond_Always);
    } else {
        ImGui::SetNextWindowPos(spec.placeMin, ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(spec.firstSize, ImGuiCond_FirstUseEver);
        if (state.collapsed) {
            ImGui::SetNextWindowSize(ImVec2(state.expandedSize.x, titleH), ImGuiCond_Always);
        } else if (state.resizeTo) {
            ImGui::SetNextWindowSize(state.expandedSize, ImGuiCond_Always);
            state.resizeTo = false;
        } else {
            ImGui::SetNextWindowSizeConstraints(spec.minSize, ImVec2(FLT_MAX, FLT_MAX));
        }
    }

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoMove |
                             ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    // A fixed frame's place comes from the layout; the saved one is Free's
    if (fixed) flags |= ImGuiWindowFlags_NoSavedSettings;
    if (fixed || state.collapsed) flags |= ImGuiWindowFlags_NoResize;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, theme::RadiusControl);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, theme::Surface1);
    ImGui::PushStyleColor(ImGuiCol_Border, theme::BorderStrong);
    ImGui::Begin(spec.id, nullptr, flags);
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(3);

    ImVec2 pos = ImGui::GetWindowPos();
    const ImVec2 size = ImGui::GetWindowSize();
    if (!state.collapsed && !fixed) state.expandedSize = size;
    const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    ImDrawList* draw = ImGui::GetWindowDrawList();

    // The title row
    draw->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + titleH),
                        ImGui::GetColorU32(focused ? theme::Surface3 : theme::Surface2), theme::RadiusControl,
                        state.collapsed ? ImDrawFlags_RoundCornersAll : ImDrawFlags_RoundCornersTop);
    if (!state.collapsed) {
        draw->AddLine(ImVec2(pos.x, pos.y + titleH - 0.5f), ImVec2(pos.x + size.x, pos.y + titleH - 0.5f),
                      ImGui::GetColorU32(theme::BorderSubtle));
    }
    const float button = 24.0f * s;
    const float buttonY = pos.y + (titleH - button) * 0.5f;
    float right = pos.x + size.x - 4.0f * s;
    const auto titleButton = [&](const char* id, IconFn icon) {
        right -= button;
        ImGui::SetCursorScreenPos(ImVec2(right, buttonY));
        const bool pressed = ImGui::InvisibleButton(id, ImVec2(button, button), ImGuiButtonFlags_EnableNav);
        const bool hovered = ImGui::IsItemHovered();
        if (hovered) {
            draw->AddRectFilled(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(),
                                ImGui::GetColorU32(focused ? theme::Surface1 : theme::Surface3), theme::RadiusControl);
        }
        if (detail::ItemShowsFocus()) {
            detail::FocusRing(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), theme::RadiusControl);
        }
        const float glyph = 16.0f * s;
        icon(draw, ImVec2(right + (button - glyph) * 0.5f, buttonY + (button - glyph) * 0.5f), glyph,
             ImGui::GetColorU32(hovered ? theme::TextPrimary : theme::TextMuted));
        right -= 4.0f * s;
        return pressed;
    };
    bool toggleCollapse = false;
    if (spec.open && titleButton("##close", icons::Close)) *spec.open = false;
    if (spec.collapsible && titleButton("##collapse", state.collapsed ? icons::ChevronDown : icons::ChevronUp)) {
        toggleCollapse = true;
    }

    // The rest of the row is the handle
    const float handleW = std::max(1.0f, right - pos.x);
    ImGui::SetCursorScreenPos(pos);
    ImGui::InvisibleButton("##title", ImVec2(handleW, titleH));
    const bool handleHeld = ImGui::IsItemActive();
    if (spec.collapsible && ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        toggleCollapse = true;
    }
    const float textW = handleW - 12.0f * s - 8.0f * s;
    TextAt(ImVec2(pos.x + 12.0f * s, pos.y + (titleH - LineHeight(TextRole::Label)) * 0.5f), TextRole::Label,
           spec.title ? spec.title : "", textW, focused ? theme::TextPrimary : theme::TextSecondary);
    if (handleHeld) {
        const ImVec2 delta = ImGui::GetIO().MouseDelta;
        state.dragDistance += std::fabs(delta.x) + std::fabs(delta.y);
        if (!fixed) {
            pos = ImVec2(pos.x + delta.x, pos.y + delta.y);
            ImGui::SetWindowPos(pos);
        } else if (state.dragDistance > 6.0f * s && spec.lockedTip) {
            ShowTooltip(spec.lockedTip);
        }
    } else {
        state.dragDistance = 0.0f;
    }
    if (toggleCollapse) {
        if (state.collapsed) state.resizeTo = true;
        state.collapsed = !state.collapsed;
    }

    // The whole title row stays inside the area, unless it is being dragged
    if (!fixed && !handleHeld) {
        ImVec2 areaMax;
        const ImVec2 areaMin = ToolWindowArea(&areaMax);
        ImVec2 clamped = pos;
        clamped.x = std::clamp(pos.x, areaMin.x, std::max(areaMin.x, areaMax.x - size.x));
        clamped.y = std::clamp(pos.y, areaMin.y, std::max(areaMin.y, areaMax.y - titleH));
        if (clamped.x != pos.x || clamped.y != pos.y) ImGui::SetWindowPos(clamped);
    }

    ToolWindowFrame frame;
    frame.collapsed = state.collapsed;
    if (state.collapsed) {
        gFrameBodies.push_back(false);
        return frame;
    }
    // The body: padded, and it scrolls when the panel is shorter than it
    const float pad = 12.0f * s;
    ImGui::SetCursorScreenPos(ImVec2(pos.x, pos.y + titleH));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad, pad));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
    ImGui::BeginChild("##body", ImVec2(size.x, std::max(1.0f, size.y - titleH)),
                      ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    gFrameBodies.push_back(true);
    frame.shown = true;
    frame.min = ImGui::GetCursorScreenPos();
    const ImVec2 room = ImGui::GetContentRegionAvail();
    frame.max = ImVec2(frame.min.x + room.x, frame.min.y + room.y);
    return frame;
}

bool BeginToolWindow(const char* title, bool* open, ImVec2 firstSize, bool focus, ImVec2* min, ImVec2* max,
                     const char* key) {
    char id[96];
    std::snprintf(id, sizeof(id), "###awl.%s", key ? key : title);
    ToolWindowSpec spec;
    spec.id = id;
    spec.title = title;
    spec.firstSize = firstSize;
    spec.minSize = ImVec2(200.0f * ImGui::GetIO().FontGlobalScale, 96.0f * ImGui::GetIO().FontGlobalScale);
    ImVec2 areaMax;
    const ImVec2 areaMin = ToolWindowArea(&areaMax);
    spec.placeMin = ImVec2(areaMin.x + (areaMax.x - areaMin.x - firstSize.x) * 0.5f,
                           areaMin.y + (areaMax.y - areaMin.y - firstSize.y) * 0.5f);
    spec.open = open;
    spec.collapsible = false;
    spec.focus = focus;
    const ToolWindowFrame frame = BeginToolWindow(spec);
    if (min) *min = frame.min;
    if (max) *max = frame.max;
    return frame.shown;
}

void EndToolWindow() {
    if (!gFrameBodies.empty()) {
        if (gFrameBodies.back()) ImGui::EndChild();
        gFrameBodies.pop_back();
    }
    ImGui::End();
}

void BeginSceneBox(const char* id, ImVec2 min, ImVec2 max, float rounding) {
    ImGui::SetNextWindowPos(min);
    ImGui::SetNextWindowSize(ImVec2(max.x - min.x, max.y - min.y));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, rounding);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, theme::Surface1);
    ImGui::PushStyleColor(ImGuiCol_Border, theme::BorderStrong);
    ImGui::Begin(id, nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(3);
}

void EndSceneBox() {
    ImGui::End();
}

ImVec2 ToolWindowSize() {
    return ImGui::GetWindowSize();
}

int UiScaleStepIndex(float scale) {
    for (int i = 0; i < kUiScaleStepCount; ++i) {
        if (std::fabs(kUiScaleSteps[i] - scale) < 0.01f) return i;
    }
    return -1;
}

float NearestUiScale(float scale) {
    float best = kUiScaleSteps[0];
    for (float step : kUiScaleSteps) {
        if (std::fabs(step - scale) < std::fabs(best - scale)) best = step;
    }
    return best;
}

void RequestUiScale(float scale) {
    ImGui::GetIO().FontGlobalScale = scale;
}

bool UiScaleTabs(const char* id) {
    char text[kUiScaleStepCount][8];
    const char* labels[kUiScaleStepCount];
    for (int i = 0; i < kUiScaleStepCount; ++i) {
        std::snprintf(text[i], sizeof(text[i]), "%d%%", static_cast<int>(kUiScaleSteps[i] * 100.0f + 0.5f));
        labels[i] = text[i];
    }
    int step = UiScaleStepIndex(ImGui::GetIO().FontGlobalScale);
    if (!CountTabs(id, labels, nullptr, kUiScaleStepCount, &step) || step < 0) return false;
    RequestUiScale(kUiScaleSteps[step]);
    return true;
}

void BeginArea(const char* id, ImVec2 size, ImVec2 padding, bool scrollbar) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, padding);
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoBackground;
    if (!scrollbar) flags |= ImGuiWindowFlags_NoScrollbar;
    // A child without a border ignores its padding unless asked
    const ImGuiChildFlags childFlags =
        padding.x > 0.0f || padding.y > 0.0f ? ImGuiChildFlags_AlwaysUseWindowPadding : ImGuiChildFlags_None;
    ImGui::BeginChild(id, ImVec2(std::max(size.x, 1.0f), std::max(size.y, 1.0f)), childFlags, flags);
    ImGui::PopStyleVar();
}

void EndArea() {
    ImGui::EndChild();
}

float AreaScroll() {
    return ImGui::GetScrollY();
}

void SetAreaScroll(float y) {
    ImGui::SetScrollY(y);
}

float AreaHeight() {
    return ImGui::GetWindowHeight();
}

void ScrollToCursor(float ratio) {
    ImGui::SetScrollHereY(ratio);
}

void ScrollIntoView(float top, float margin) {
    const float above = top - margin - ImGui::GetWindowPos().y;
    const float below = ImGui::GetCursorScreenPos().y + margin - (ImGui::GetWindowPos().y + ImGui::GetWindowHeight());
    const float by = above < 0 ? above : (std::min)((std::max)(below, 0.0f), above);
    if (by != 0) ImGui::SetScrollY((std::max)(ImGui::GetScrollY() + by, 0.0f));
}

void FadeAreaBottom(float height, ImVec4 colour) {
    if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY()) return;
    const ImVec2 pos = ImGui::GetWindowPos();
    const ImVec2 size = ImGui::GetWindowSize();
    GradientV(ImGui::GetWindowDrawList(), ImVec2(pos.x, pos.y + size.y - height), ImVec2(pos.x + size.x, pos.y + size.y),
              colour, 0.0f, 0.8f, 0.55f, 1.0f);
}

void OpenMenu(const char* id) {
    ImGui::OpenPopup(id);
}

ImGuiID IdOf(const char* name) {
    return ImHashStr(name);
}

void PlaceNextPopup(ImVec2 pos, ImVec2 pivot) {
    ImGui::SetNextWindowPos(pos, ImGuiCond_Appearing, pivot);
}

void CloseMenu() {
    ImGui::CloseCurrentPopup();
}

bool AnyMenuOpen() {
    return ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
}

bool MenuOpen(const char* id) {
    return ImGui::IsPopupOpen(id);
}

namespace {

// The last frame a key was being taken for a binding
int gCaptureFrame = -10;

bool capturingKey() {
    return ImGui::GetFrameCount() - gCaptureFrame <= 1;
}

// The last frame a menu was seen open
int gMenuFrame = -10;

// Esc closes a menu before the page is drawn, so the press still belongs to a
// menu that was open the frame before: on the home page it would quit the app.
bool menuHasKeys() {
    const int frame = ImGui::GetFrameCount();
    if (AnyMenuOpen() || frame < gMenuFrame) gMenuFrame = AnyMenuOpen() ? frame : -10;
    return frame - gMenuFrame <= 1;
}

// Keys a binding can use: letters, numbers, function keys, the editing and
// arrow keys, punctuation, the keypad and the side mouse buttons. Not Esc or
// Backspace (they cancel and clear), nor the modifiers on their own.
constexpr ImGuiKey kBindable[] = {
    ImGuiKey_A, ImGuiKey_B, ImGuiKey_C, ImGuiKey_D, ImGuiKey_E, ImGuiKey_F, ImGuiKey_G, ImGuiKey_H, ImGuiKey_I,
    ImGuiKey_J, ImGuiKey_K, ImGuiKey_L, ImGuiKey_M, ImGuiKey_N, ImGuiKey_O, ImGuiKey_P, ImGuiKey_Q, ImGuiKey_R,
    ImGuiKey_S, ImGuiKey_T, ImGuiKey_U, ImGuiKey_V, ImGuiKey_W, ImGuiKey_X, ImGuiKey_Y, ImGuiKey_Z,
    ImGuiKey_0, ImGuiKey_1, ImGuiKey_2, ImGuiKey_3, ImGuiKey_4, ImGuiKey_5, ImGuiKey_6, ImGuiKey_7, ImGuiKey_8,
    ImGuiKey_9,
    ImGuiKey_F1, ImGuiKey_F2, ImGuiKey_F3, ImGuiKey_F4, ImGuiKey_F5, ImGuiKey_F6, ImGuiKey_F7, ImGuiKey_F8,
    ImGuiKey_F9, ImGuiKey_F10, ImGuiKey_F11, ImGuiKey_F12,
    ImGuiKey_Space, ImGuiKey_Tab, ImGuiKey_Enter, ImGuiKey_Delete, ImGuiKey_Insert, ImGuiKey_Home, ImGuiKey_End,
    ImGuiKey_PageUp, ImGuiKey_PageDown,
    ImGuiKey_UpArrow, ImGuiKey_DownArrow, ImGuiKey_LeftArrow, ImGuiKey_RightArrow,
    ImGuiKey_Minus, ImGuiKey_Equal, ImGuiKey_LeftBracket, ImGuiKey_RightBracket, ImGuiKey_Backslash,
    ImGuiKey_Semicolon, ImGuiKey_Apostrophe, ImGuiKey_Comma, ImGuiKey_Period, ImGuiKey_Slash, ImGuiKey_GraveAccent,
    ImGuiKey_Keypad0, ImGuiKey_Keypad1, ImGuiKey_Keypad2, ImGuiKey_Keypad3, ImGuiKey_Keypad4, ImGuiKey_Keypad5,
    ImGuiKey_Keypad6, ImGuiKey_Keypad7, ImGuiKey_Keypad8, ImGuiKey_Keypad9, ImGuiKey_KeypadDecimal,
    ImGuiKey_KeypadDivide, ImGuiKey_KeypadMultiply, ImGuiKey_KeypadSubtract, ImGuiKey_KeypadAdd,
    ImGuiKey_KeypadEnter,
    ImGuiKey_MouseX1, ImGuiKey_MouseX2,
};

}  // namespace

std::string Clipboard() {
    const char* text = ImGui::GetClipboardText();
    return text ? text : "";
}

void SetClipboard(const char* text) {
    ImGui::SetClipboardText(text ? text : "");
}

bool KeysFree() {
    return !menuHasKeys() && !ImGui::IsAnyItemActive() && !ImGui::GetIO().WantTextInput && !capturingKey();
}

KeyCapture CaptureKey(CapturedKey* out, const ImGuiKey* refused, int refusedCount, ImGuiKey* which) {
    gCaptureFrame = ImGui::GetFrameCount();
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) return KeyCapture::Cancelled;
    if (ImGui::IsKeyPressed(ImGuiKey_Backspace, false)) return KeyCapture::Cleared;
    const ImGuiIO& io = ImGui::GetIO();
    for (ImGuiKey key : kBindable) {
        if (!ImGui::IsKeyPressed(key, false)) continue;
        for (int i = 0; i < refusedCount; ++i) {
            if (refused[i] == key) {
                if (which) *which = key;
                return KeyCapture::Refused;
            }
        }
        if (out) *out = {key, io.KeyCtrl, io.KeyShift, io.KeyAlt};
        return KeyCapture::Bound;
    }
    return KeyCapture::Waiting;
}

namespace {

// A page that reads an arrow key has its own cursor for it, so the arrow
// stays off ImGui's keyboard navigation while the page is reading it.
// Otherwise one press would move the page's cursor and the focus ring both.
void takeArrowFromNav(ImGuiKey key) {
    if (key != ImGuiKey_UpArrow && key != ImGuiKey_DownArrow && key != ImGuiKey_LeftArrow &&
        key != ImGuiKey_RightArrow) {
        return;
    }
    ImGui::SetKeyOwner(key, ImGui::GetID("##page_arrows"));
}

}  // namespace

bool KeyPressed(ImGuiKey key) {
    if (!KeysFree()) return false;
    takeArrowFromNav(key);
    // Held, Esc would step back again on the page behind, and quit on the last
    return ImGui::IsKeyPressed(key, key != ImGuiKey_Escape);
}

bool KeyPressed(ImGuiKey key, bool repeat) {
    if (!KeysFree()) return false;
    takeArrowFromNav(key);
    return ImGui::IsKeyPressed(key, repeat);
}

// While a control shows the keyboard focus ring, Enter presses that control
// and not the page
bool EnterPressed() {
    return KeysFree() && !ImGui::GetIO().NavVisible &&
           (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter));
}

bool ChordPressed(ImGuiKeyChord chord) {
    return !AnyMenuOpen() && !capturingKey() && ImGui::IsKeyChordPressed(chord);
}

bool GlobalShortcut(ImGuiKeyChord chord) {
    return !AnyMenuOpen() && !ImGui::IsAnyItemActive() && !capturingKey() &&
           ImGui::Shortcut(chord, ImGuiInputFlags_RouteGlobal);
}

bool CtrlHeld() {
    return ImGui::GetIO().KeyCtrl;
}

bool ShiftHeld() {
    return ImGui::GetIO().KeyShift;
}

bool MenuKeyPressed() {
    if (!KeysFree()) return false;
    return ImGui::IsKeyChordPressed(ImGuiMod_Shift | ImGuiKey_F10) || ImGui::IsKeyPressed(ImGuiKey_Menu, false);
}

bool MouseDown() {
    return ImGui::IsMouseDown(ImGuiMouseButton_Left);
}

bool LastItemActive() {
    return ImGui::IsItemActive();
}

ImVec2 MouseDragDelta() {
    if (!ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f)) return ImVec2(0.0f, 0.0f);
    return ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, 0.0f);
}

void SetMouseShape(MouseShape shape) {
    switch (shape) {
        case MouseShape::Move: ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll); break;
        case MouseShape::ResizeH: ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW); break;
        case MouseShape::ResizeV: ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS); break;
        case MouseShape::Text: ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput); break;
        case MouseShape::Hand: ImGui::SetMouseCursor(ImGuiMouseCursor_Hand); break;
        case MouseShape::Arrow:
        default: ImGui::SetMouseCursor(ImGuiMouseCursor_Arrow); break;
    }
}

bool BackgroundClicked() {
    return ImGui::IsMouseClicked(ImGuiMouseButton_Left) && ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) &&
           !ImGui::IsAnyItemHovered() && !ImGui::IsAnyItemActive();
}

namespace {
// The widths pushed, so each PopIndent takes off what its PushIndent added
std::vector<float> gIndents;
}  // namespace

void PushIndent(float width) {
    gIndents.push_back(width);
    ImGui::Indent(width);
}

void PopIndent() {
    if (gIndents.empty()) return;
    ImGui::Unindent(gIndents.back());
    gIndents.pop_back();
}

// --- Split panes ---------------------------------------------------------------

namespace {

constexpr float kSplitStackBelow = 480.0f;
constexpr float kSplitGrip = 6.0f;
constexpr float kSplitKeyStep = 16.0f;

struct SplitPane {
    ImGuiID id = 0;
    ImVec2 origin;
    ImVec2 size;
    float left = 0.0f;       // the list side's width, or its height when stacked
    float minLeft = 0.0f;
    float maxLeft = 0.0f;
    bool stacked = false;
    bool resizable = false;
    ImGuiWindow* leftWindow = nullptr;
    ImGuiWindow* rightWindow = nullptr;
};
std::vector<SplitPane> gSplits;
// Widths the user dragged to, and each pane's size this frame
std::unordered_map<ImGuiID, float> gSplitDragged;
std::unordered_map<ImGuiID, float> gSplitShown;

float splitGap() {
    return theme::SpaceS * Scale() * 2.0f + 1.0f;
}

}  // namespace

void BeginSplitPane(const char* id, float leftWidth, bool resizable, float minLeft, float minRight) {
    const float s = Scale();
    SplitPane pane;
    pane.id = ImGui::GetID(id);
    pane.origin = ImGui::GetCursorScreenPos();
    pane.size = ImGui::GetContentRegionAvail();
    pane.size.x = std::max(pane.size.x, 1.0f);
    pane.size.y = std::max(pane.size.y, 1.0f);
    pane.resizable = resizable;
    pane.stacked = pane.size.x < kSplitStackBelow * s;
    const float gap = splitGap();
    if (pane.stacked) {
        pane.left = std::max(std::floor(pane.size.y * 0.4f), 1.0f);
    } else {
        float wanted = leftWidth > 0.0f ? leftWidth : theme::PaneListWidth * s;
        const auto dragged = gSplitDragged.find(pane.id);
        if (resizable && dragged != gSplitDragged.end()) wanted = dragged->second;
        pane.minLeft = minLeft * s;
        pane.maxLeft = std::max(pane.size.x - minRight * s - gap, pane.minLeft);
        pane.left = std::clamp(wanted, pane.minLeft, pane.maxLeft);
    }
    gSplitShown[pane.id] = pane.left;
    ImGui::PushID(id);
    const ImVec2 leftSize = pane.stacked ? ImVec2(pane.size.x, pane.left) : ImVec2(pane.left, pane.size.y);
    BeginArea("##split_left", leftSize, ImVec2(0.0f, 0.0f), true);
    pane.leftWindow = ImGui::GetCurrentWindow();
    gSplits.push_back(pane);
}

void SplitPaneRight() {
    IM_ASSERT(!gSplits.empty());
    if (gSplits.empty()) return;
    EndArea();
    SplitPane& pane = gSplits.back();
    const float s = Scale();
    const float gap = splitGap();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImU32 rule = ImGui::GetColorU32(theme::BorderSubtle);
    if (pane.stacked) {
        const float y = pane.origin.y + pane.left + std::floor(gap * 0.5f);
        draw->AddLine(ImVec2(pane.origin.x, y + 0.5f), ImVec2(pane.origin.x + pane.size.x, y + 0.5f), rule);
        ImGui::SetCursorScreenPos(ImVec2(pane.origin.x, pane.origin.y + pane.left + gap));
        BeginArea("##split_right", ImVec2(pane.size.x, std::max(pane.size.y - pane.left - gap, 1.0f)),
                  ImVec2(0.0f, 0.0f), true);
    } else {
        float x = pane.origin.x + pane.left + std::floor(gap * 0.5f);
        if (pane.resizable) {
            const float grip = kSplitGrip * s;
            ImGui::SetCursorScreenPos(ImVec2(x - grip * 0.5f, pane.origin.y));
            ImGui::InvisibleButton("##split_rule", ImVec2(grip, pane.size.y));
            const bool active = ImGui::IsItemActive();
            if (active || ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            if (active) {
                const float wanted = ImGui::GetIO().MousePos.x - pane.origin.x - std::floor(gap * 0.5f);
                pane.left = std::clamp(wanted, pane.minLeft, pane.maxLeft);
                gSplitDragged[pane.id] = pane.left;
                gSplitShown[pane.id] = pane.left;
                x = pane.origin.x + pane.left + std::floor(gap * 0.5f);
            }
            if (active || ImGui::IsItemHovered()) {
                draw->AddLine(ImVec2(x + 0.5f, pane.origin.y), ImVec2(x + 0.5f, pane.origin.y + pane.size.y),
                              ImGui::GetColorU32(theme::BorderStrong), 2.0f * s);
            }
        }
        draw->AddLine(ImVec2(x + 0.5f, pane.origin.y), ImVec2(x + 0.5f, pane.origin.y + pane.size.y), rule);
        ImGui::SetCursorScreenPos(ImVec2(pane.origin.x + pane.left + gap, pane.origin.y));
        BeginArea("##split_right", ImVec2(std::max(pane.size.x - pane.left - gap, 1.0f), pane.size.y),
                  ImVec2(0.0f, 0.0f), true);
    }
    pane.rightWindow = ImGui::GetCurrentWindow();
}

void EndSplitPane() {
    IM_ASSERT(!gSplits.empty());
    if (gSplits.empty()) return;
    EndArea();
    SplitPane pane = gSplits.back();
    gSplits.pop_back();
    // Ctrl+Left/Right moves the rule while either side has the keys
    if (pane.resizable && !pane.stacked) {
        ImGuiWindow* nav = ImGui::GetCurrentContext()->NavWindow;
        const bool ours = nav && ((pane.leftWindow && ImGui::IsWindowChildOf(nav, pane.leftWindow, false)) ||
                                  (pane.rightWindow && ImGui::IsWindowChildOf(nav, pane.rightWindow, false)));
        if (ours && !ImGui::GetIO().WantTextInput) {
            const float step = kSplitKeyStep * Scale();
            float left = pane.left;
            if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_LeftArrow)) left -= step;
            if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_RightArrow)) left += step;
            left = std::clamp(left, pane.minLeft, pane.maxLeft);
            if (left != pane.left) {
                gSplitDragged[pane.id] = left;
                gSplitShown[pane.id] = left;
            }
        }
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos(pane.origin);
    ImGui::Dummy(pane.size);
}

float SplitPaneLeftSize(const char* id) {
    const auto shown = gSplitShown.find(ImGui::GetID(id));
    return shown == gSplitShown.end() ? 0.0f : shown->second;
}

void FillRect(ImVec2 min, ImVec2 max, ImVec4 colour, float rounding) {
    ImGui::GetWindowDrawList()->AddRectFilled(min, max, ImGui::GetColorU32(colour), rounding);
}

void StrokeRect(ImVec2 min, ImVec2 max, ImVec4 colour, float rounding, float thickness) {
    ImGui::GetWindowDrawList()->AddRect(min, max, ImGui::GetColorU32(colour), rounding, 0, thickness);
}

void Line(ImVec2 from, ImVec2 to, ImVec4 colour, float thickness) {
    ImGui::GetWindowDrawList()->AddLine(from, to, ImGui::GetColorU32(colour), thickness);
}

void DrawImage(ImTextureID texture, ImVec2 min, ImVec2 max, ImVec4 tint) {
    if (!texture) return;
    ImGui::GetWindowDrawList()->AddImage(texture, min, max, ImVec2(0, 0), ImVec2(1, 1), ImGui::GetColorU32(tint));
}

ImU32 ToU32(ImVec4 colour) {
    return ImGui::GetColorU32(colour);
}

void LineH(ImVec2 from, float width, ImVec4 colour) {
    ImGui::GetWindowDrawList()->AddLine(from, ImVec2(from.x + width, from.y), ImGui::GetColorU32(colour));
}

void LineV(ImVec2 from, float height, ImVec4 colour) {
    ImGui::GetWindowDrawList()->AddLine(from, ImVec2(from.x, from.y + height), ImGui::GetColorU32(colour));
}

void DrawGlyph(void (*draw)(ImDrawList*, ImVec2, float, int, ImU32), ImVec2 centre, float size, int kind, ImU32 colour) {
    if (draw) draw(ImGui::GetWindowDrawList(), centre, size, kind, colour);
}

void DrawIcon(IconFn icon, ImVec2 topLeft, float size, ImVec4 colour) {
    if (icon) icon(ImGui::GetWindowDrawList(), topLeft, size, ImGui::GetColorU32(colour));
}

ImVec4 ToColour(ImU32 colour) {
    return ImGui::ColorConvertU32ToFloat4(colour);
}
bool LastItemClicked() {
    return ImGui::IsItemClicked(ImGuiMouseButton_Left);
}

bool LastItemDragged() {
    return ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left);
}

bool AltHeld() {
    return ImGui::GetIO().KeyAlt;
}

namespace {
ImGuiMouseButton buttonOf(MouseButton button) {
    switch (button) {
        case MouseButton::Right: return ImGuiMouseButton_Right;
        case MouseButton::Middle: return ImGuiMouseButton_Middle;
        case MouseButton::Left:
        default: return ImGuiMouseButton_Left;
    }
}
}  // namespace

bool MouseClicked(MouseButton button) {
    return ImGui::GetIO().MouseClicked[buttonOf(button)];
}

bool MouseReleased(MouseButton button) {
    return ImGui::GetIO().MouseReleased[buttonOf(button)];
}

bool MouseDown(MouseButton button) {
    return ImGui::GetIO().MouseDown[buttonOf(button)];
}

ImVec2 MouseMoved() {
    return ImGui::GetIO().MouseDelta;
}

float MouseWheel() {
    return ImGui::GetIO().MouseWheel;
}

bool MouseOnUi() {
    return ImGui::GetIO().WantCaptureMouse;
}

bool MouseOverAnyWindow() {
    return ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow);
}

bool Typing() {
    return ImGui::GetIO().WantTextInput;
}

bool FocusRingShown() {
    return ImGui::GetIO().NavVisible;
}

namespace {

// The key a row took, and the frame it did
ImGuiKey gRowKey = ImGuiKey_None;
int gRowKeyFrame = -10;

}  // namespace

bool RowKeyPressed(ImGuiKey key) {
    if (!KeyPressed(key, false)) return false;
    gRowKey = key;
    gRowKeyFrame = ImGui::GetFrameCount();
    return true;
}

bool SceneKeyPressed(ImGuiKey key, bool repeat) {
    if (key == gRowKey && ImGui::GetFrameCount() == gRowKeyFrame) return false;
    return ImGui::IsKeyPressed(key, repeat);
}

bool SceneKeyHeld(ImGuiKey key) {
    return ImGui::IsKeyDown(key);
}

void KeepForScene(ImGuiKey key) {
    ImGui::SetKeyOwner(key, ImGui::GetID("##scene_keys"));
}

int FrameNumber() {
    return ImGui::GetFrameCount();
}

bool InputPending() {
    return !ImGui::GetCurrentContext()->InputEventsQueue.empty();
}

ImDrawList* DrawList() {
    return ImGui::GetWindowDrawList();
}

ImDrawList* SceneDrawList() {
    return ImGui::GetBackgroundDrawList();
}

ImFont* CurrentFont() {
    return ImGui::GetFont();
}

ImVec2 TextSize(const char* text) {
    return ImGui::CalcTextSize(text);
}

float TextLineHeight() {
    return ImGui::GetTextLineHeight();
}

ImVec2 FontAtlasSize() {
    const ImFontAtlas* atlas = ImGui::GetIO().Fonts;
    return ImVec2(static_cast<float>(atlas->TexWidth), static_cast<float>(atlas->TexHeight));
}

void ImageItem(ImTextureID texture, ImVec2 size) {
    ImGui::Image(texture, size);
}

void ForgetWindowPlace(const char* id) {
    ImGui::ClearWindowSettings(id);
    ImGui::MarkIniSettingsDirty();
}

}  // namespace awlui
