#pragma once

#include <imgui.h>

// awlui colours are meant as final screen values. On an sRGB swapchain the
// GPU treats what ImGui writes as linear and encodes it again, which lifts
// every UI colour (near-black comes out mid-grey). Converting the vertex
// colours to linear just before the draw data goes to the GPU undoes that.
// Textures are uploaded as sRGB already and need nothing.
namespace awlui {

// Call between ImGui::Render() and the backend's RenderDrawData, only when
// the target is an sRGB format. Alpha is left as it is.
void ConvertDrawDataToLinear(ImDrawData* drawData);

// The colour an opaque `colour` ends up as on screen after that round trip.
// Eight bits hold few dark linear steps, so near-black moves by a shade or
// two. For matching something ImGui doesn't draw, like the title bar.
ImU32 ColourOnScreen(ImVec4 colour);

// A meter bar's fill: `colour` mixed into the panel body (Surface1) at
// MeterBarMix, opaque. Worked out here rather than drawn with alpha, so
// blending in linear light can't lift it, and names on it stay readable.
inline constexpr float MeterBarMix = 0.30f;
ImU32 MeterBarColour(ImVec4 colour);

}  // namespace awlui
