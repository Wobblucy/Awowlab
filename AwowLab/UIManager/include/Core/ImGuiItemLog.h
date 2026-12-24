#pragma once

#if AWOWLAB_UI_CAPTURE

#include <imgui.h>
#include <string>
#include <vector>

// Every item ImGui submitted during a frame, with its label and where it was
// drawn. The UI capture mode reads it to find a button or menu by its text
// and click it the way a user would.
//
// Fed by ImGui's test engine hooks (IMGUI_ENABLE_TEST_ENGINE), which this
// project implements itself in ImGuiItemLog.cpp; nothing is recorded until
// setRecording(true).
namespace imgui_item_log {

struct Item {
    ImGuiID id = 0;
    ImVec2 min;
    ImVec2 max;
    std::string window;  // Name of the window the item was submitted in
    std::string label;   // As passed to the widget, "##" suffix included
    bool visible = false;  // Inside its window's clip rect
    // Top of the ID stack when the item was added. Widgets that never report
    // their label (combos, for one) can still be matched by hashing a
    // candidate label with it and comparing against id.
    ImGuiID idSeed = 0;
};

void setRecording(bool recording);

// Starts a new frame's list. Call before the frame is built.
void clear();

const std::vector<Item>& items();

// Lets a widget that draws its own label on an unlabelled item, such as a
// tab strip segment, name the item it just submitted
void labelLastItem(const char* label);

}  // namespace imgui_item_log

#endif
