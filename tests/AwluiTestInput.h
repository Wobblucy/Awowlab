#pragma once

#include <imgui.h>

#include <cstring>
#include <functional>
#include <string>

#if AWOWLAB_UI_CAPTURE
#include "Core/ImGuiItemLog.h"
#endif

// Driving awlui pieces in tests: frames on a context with no renderer, with
// keys and the mouse queued before each frame. ImGui spreads a press and its
// release over two frames, so a test taps a key every other frame.
//
// Debug builds log every item drawn; there a test can find an item by its
// label and click it the way a user would.
namespace awlui_test {

// Runs `frames` frames in a host window 800 x 600 at the top-left of a
// 1280 x 720 display. `feed` queues the frame's input before it starts (the
// items logged by the frame before are still there to look up); `draw`
// draws inside the host window.
inline void runFrames(const std::function<void(int frame, ImGuiIO& io)>& feed, const std::function<void(int)>& draw,
                      int frames) {
    ImGuiContext* context = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1280.0f, 720.0f);
    io.DeltaTime = 1.0f / 60.0f;
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    unsigned char* pixels = nullptr;
    int width = 0;
    int height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
#if AWOWLAB_UI_CAPTURE
    imgui_item_log::setRecording(true);
#endif
    io.AddMousePosEvent(1000.0f, 700.0f);

    for (int frame = 0; frame < frames; ++frame) {
        if (feed) feed(frame, io);
#if AWOWLAB_UI_CAPTURE
        imgui_item_log::clear();
#endif
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(800, 600));
        ImGui::Begin("host");
        draw(frame);
        ImGui::End();
        ImGui::Render();
    }
#if AWOWLAB_UI_CAPTURE
    imgui_item_log::setRecording(false);
    imgui_item_log::clear();
#endif
    ImGui::DestroyContext(context);
}

// A key pressed and let go, with Shift or Ctrl held for it when asked
inline void tapKey(ImGuiIO& io, ImGuiKey key, bool shift = false, bool ctrl = false) {
    if (shift) io.AddKeyEvent(ImGuiMod_Shift, true);
    if (ctrl) io.AddKeyEvent(ImGuiMod_Ctrl, true);
    io.AddKeyEvent(key, true);
    io.AddKeyEvent(key, false);
    if (ctrl) io.AddKeyEvent(ImGuiMod_Ctrl, false);
    if (shift) io.AddKeyEvent(ImGuiMod_Shift, false);
}

// A left click at a point: pressed this frame, let go the next
inline void clickAt(ImGuiIO& io, ImVec2 pos) {
    io.AddMousePosEvent(pos.x, pos.y);
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
}

inline void typeText(ImGuiIO& io, const char* text) {
    io.AddInputCharactersUTF8(text);
}

#if AWOWLAB_UI_CAPTURE
// The middle of the last item logged with this label (the part before "##"
// matching), from the frame drawn before; false when there was none
inline bool findItem(const char* label, ImVec2* centre, ImVec2* min = nullptr, ImVec2* max = nullptr) {
    bool found = false;
    for (const imgui_item_log::Item& item : imgui_item_log::items()) {
        const size_t hash = item.label.find("##");
        const std::string shown = hash == std::string::npos ? item.label : item.label.substr(0, hash);
        if (shown != label && item.label != label) continue;
        if (centre) *centre = ImVec2((item.min.x + item.max.x) * 0.5f, (item.min.y + item.max.y) * 0.5f);
        if (min) *min = item.min;
        if (max) *max = item.max;
        found = true;
    }
    return found;
}

// Moves the mouse over the item logged with this label. A user's mouse is
// over a thing a frame or more before they press it, and items that let
// others draw over them (rows, cells) only take the mouse that way.
inline bool pointItem(ImGuiIO& io, const char* label) {
    ImVec2 centre;
    if (!findItem(label, &centre)) return false;
    io.AddMousePosEvent(centre.x, centre.y);
    return true;
}

// Clicks the item logged with this label; false when there was none
inline bool clickItem(ImGuiIO& io, const char* label) {
    ImVec2 centre;
    if (!findItem(label, &centre)) return false;
    clickAt(io, centre);
    return true;
}
#endif

}  // namespace awlui_test
