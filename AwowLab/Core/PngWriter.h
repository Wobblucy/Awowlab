#pragma once

#if AWOWLAB_UI_CAPTURE

#include <cstdint>
#include <filesystem>

namespace awow {

// Writes an 8-bit RGB PNG from RGBA pixels, top row first. The alpha channel
// is dropped. Only what the UI capture mode needs: no palettes, no filters
// beyond "none", one IDAT chunk.
bool writePng(const std::filesystem::path& path, const uint8_t* rgba,
              uint32_t width, uint32_t height);

}  // namespace awow

#endif
