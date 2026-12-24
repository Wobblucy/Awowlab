#include "AwlUI/Colour.h"
#include "AwlUI/Theme.h"

#include <array>
#include <cmath>
#include <cstdint>

namespace awlui {

namespace {

// sRGB byte -> linear byte, the inverse of what the swapchain applies
const std::array<uint8_t, 256>& toLinear() {
    static const std::array<uint8_t, 256> table = [] {
        std::array<uint8_t, 256> t{};
        for (int i = 0; i < 256; ++i) {
            const double c = i / 255.0;
            const double linear = c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
            t[i] = static_cast<uint8_t>(std::lround(linear * 255.0));
        }
        return t;
    }();
    return table;
}

}  // namespace

void ConvertDrawDataToLinear(ImDrawData* drawData) {
    if (!drawData) return;
    const auto& table = toLinear();
    for (int n = 0; n < drawData->CmdListsCount; ++n) {
        ImDrawList* list = drawData->CmdLists[n];
        for (ImDrawVert& vert : list->VtxBuffer) {
            const ImU32 col = vert.col;
            const ImU32 r = table[(col >> IM_COL32_R_SHIFT) & 0xFF];
            const ImU32 g = table[(col >> IM_COL32_G_SHIFT) & 0xFF];
            const ImU32 b = table[(col >> IM_COL32_B_SHIFT) & 0xFF];
            vert.col = (col & IM_COL32_A_MASK) | (r << IM_COL32_R_SHIFT) |
                       (g << IM_COL32_G_SHIFT) | (b << IM_COL32_B_SHIFT);
        }
    }
}

ImU32 ColourOnScreen(ImVec4 colour) {
    const ImU32 written = ImGui::ColorConvertFloat4ToU32(colour);
    const auto shown = [written](int shift) {
        const double linear = toLinear()[(written >> shift) & 0xFF] / 255.0;
        const double c = linear <= 0.0031308 ? linear * 12.92 : 1.055 * std::pow(linear, 1.0 / 2.4) - 0.055;
        return static_cast<int>(std::lround(c * 255.0));
    };
    return IM_COL32(shown(IM_COL32_R_SHIFT), shown(IM_COL32_G_SHIFT), shown(IM_COL32_B_SHIFT), 255);
}

ImU32 MeterBarColour(ImVec4 colour) {
    const ImVec4 base = theme::Surface1;
    const auto mix = [](float a, float b) { return a + (b - a) * MeterBarMix; };
    return ImGui::ColorConvertFloat4ToU32(
        ImVec4(mix(base.x, colour.x), mix(base.y, colour.y), mix(base.z, colour.z), 1.0f));
}

}  // namespace awlui
