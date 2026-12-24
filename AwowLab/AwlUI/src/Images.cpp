#include "AwlUI/Images.h"

#include <string>
#include <unordered_map>

namespace awlui {

namespace {

ImageLoader gLoader;
std::unordered_map<std::string, ImTextureID> gImages;

}  // namespace

void SetImageLoader(ImageLoader loader) {
    gLoader = std::move(loader);
}

ImTextureID Image(const char* path) {
    auto found = gImages.find(path);
    if (found != gImages.end()) {
        return found->second;
    }
    if (!gLoader) {
        return ImTextureID{};
    }
    // Stored even when null, so a missing file is looked for once
    const ImTextureID texture = gLoader(path);
    gImages.emplace(path, texture);
    return texture;
}

void ClearImages() {
    gImages.clear();
    gLoader = nullptr;
}

}  // namespace awlui
