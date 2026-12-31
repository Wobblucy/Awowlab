// Built into the imgui library itself: with IMGUI_ENABLE_TEST_ENGINE defined,
// imgui.cpp calls these hooks, so every program linking imgui needs them.

#if AWOWLAB_UI_CAPTURE

#include "../../include/Core/ImGuiItemLog.h"
#include <imgui_internal.h>
#include <unordered_map>

namespace imgui_item_log {
namespace {

std::vector<Item>& itemList() {
    static std::vector<Item> list;
    return list;
}

// Labels reported before their item was added (tab items do this)
std::unordered_map<ImGuiID, std::string>& earlyLabels() {
    static std::unordered_map<ImGuiID, std::string> labels;
    return labels;
}

// Gives the most recent item with this id its label; false if there is none
bool setLabel(ImGuiID id, const char* label) {
    auto& list = itemList();
    for (auto it = list.rbegin(); it != list.rend(); ++it) {
        if (it->id == id) {
            it->label = label;
            return true;
        }
    }
    return false;
}

}  // namespace

void setRecording(bool recording) {
    if (ImGuiContext* ctx = ImGui::GetCurrentContext()) {
        ctx->TestEngineHookItems = recording;
    }
}

void clear() {
    itemList().clear();
    earlyLabels().clear();
}

const std::vector<Item>& items() {
    return itemList();
}

void labelLastItem(const char* label) {
    ImGuiContext* ctx = ImGui::GetCurrentContext();
    if (!ctx || !ctx->TestEngineHookItems || !label) {
        return;
    }
    setLabel(ctx->LastItemData.ID, label);
}

}  // namespace imgui_item_log

void ImGuiTestEngineHook_ItemAdd(ImGuiContext* ctx, ImGuiID id, const ImRect& bb,
                                 const ImGuiLastItemData*) {
    ImGuiWindow* window = ctx->CurrentWindow;
    imgui_item_log::Item item;
    item.id = id;
    item.min = bb.Min;
    item.max = bb.Max;
    if (window) {
        item.window = window->Name;
        // A row that is half cut off can't be clicked for sure
        const ImVec2 middle = bb.GetCenter();
        const float half = bb.GetHeight() < 100.0f ? bb.GetHeight() * 0.35f : 0.0f;
        item.visible = window->ClipRect.Contains(ImVec2(middle.x, middle.y - half)) && window->ClipRect.Contains(ImVec2(middle.x, middle.y + half));
        if (!window->IDStack.empty()) {
            item.idSeed = window->IDStack.back();
        }
    }

    auto& early = imgui_item_log::earlyLabels();
    if (auto it = early.find(id); it != early.end()) {
        item.label = std::move(it->second);
        early.erase(it);
    }
    imgui_item_log::itemList().push_back(std::move(item));
}

void ImGuiTestEngineHook_ItemInfo(ImGuiContext*, ImGuiID id, const char* label,
                                  ImGuiItemStatusFlags) {
    if (!label) {
        return;
    }
    if (!imgui_item_log::setLabel(id, label)) {
        imgui_item_log::earlyLabels()[id] = label;
    }
}

void ImGuiTestEngineHook_Log(ImGuiContext*, const char*, ...) {
}

const char* ImGuiTestEngine_FindItemDebugLabel(ImGuiContext*, ImGuiID) {
    return nullptr;
}

#endif
