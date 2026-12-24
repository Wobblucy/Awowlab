#pragma once

#include <imgui.h>
#include <functional>

// Images the UI draws (art, illustrations), by file path. awlui keeps one
// texture per path for the life of the app; the renderer supplies the code
// that actually turns a file into a texture, since awlui knows only ImGui.
namespace awlui {

// Turns a file into a texture, or returns a null id when it can't. Paths are
// relative to the executable's folder.
using ImageLoader = std::function<ImTextureID(const char* path)>;

// Set once by the renderer at startup, before any panel asks for an image
void SetImageLoader(ImageLoader loader);

// The texture for `path`, loaded the first time it is asked for. A file that
// failed to load is not tried again. Null when there is no loader or no file.
ImTextureID Image(const char* path);

// Forgets every texture and the loader, for the renderer to call before it
// frees them at shutdown
void ClearImages();

}  // namespace awlui
