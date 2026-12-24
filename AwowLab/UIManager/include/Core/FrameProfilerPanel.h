#pragma once

#include <cstdint>
#include <functional>

namespace perf {

// Ctrl+Shift+P toggles the panel; call once a frame, after ImGui's new frame
void handleToggleKey();

// Draws the panel when it is on. Raw ImGui: a developer tool, not a screen.
void renderPanel();

// Where the panel reads GPU memory from (bytes, 0 when the driver can't say)
void setGpuMemorySource(std::function<uint64_t()> source);

}  // namespace perf
