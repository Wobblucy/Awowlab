#include "AssetResolver.h"
#include "Core/Utils/OldCodePage.h"
#include <algorithm>

namespace awow {

namespace {

// Names with letters outside ASCII are UTF-8, and so is this app since 2.0.0
// (utf8.manifest). Before, Windows read them in the PC's own code page, so
// "W\xC3\xA4chter.json" was saved as "W\xC3\x83\xC2\xA4chter.json".
void adoptOldName(const std::filesystem::path& path, const std::string& filename) {
#ifdef _WIN32
    if (std::all_of(filename.begin(), filename.end(), [](unsigned char c) { return c < 0x80; })) return;
    std::error_code ec;
    if (std::filesystem::exists(path, ec)) return;
    const std::wstring old = oldcodepage::read(filename);
    if (old.empty()) return;
    const std::filesystem::path garbled = path.parent_path() / old;
    if (garbled != path && std::filesystem::exists(garbled, ec)) std::filesystem::rename(garbled, path, ec);
#else
    (void)path;
    (void)filename;
#endif
}

}  // namespace

std::string AssetResolver::resolve(const std::string& basePath, const std::string& filename) {
    std::string userPath = getUserPath(basePath, filename);
    if (std::filesystem::exists(userPath)) {
        return userPath;
    }

    std::string defaultPath = getDefaultsPath(basePath, filename);
    if (std::filesystem::exists(defaultPath)) {
        return defaultPath;
    }

    return userPath;
}

std::string AssetResolver::resolveShipped(const std::string& basePath, const std::string& filename) {
    std::string userPath = getUserPath(basePath, filename);
    if (std::filesystem::exists(userPath)) {
        return userPath;
    }

    std::string shippedPath = (std::filesystem::path("data") / basePath / filename).string();
    if (std::filesystem::exists(shippedPath)) {
        return shippedPath;
    }

    return userPath;
}

std::vector<std::string> AssetResolver::shippedFiles(const std::string& basePath, const std::string& extension) {
    std::vector<std::string> files;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(std::filesystem::path("data") / basePath, ec)) {
        if (entry.path().extension() == extension) files.push_back(entry.path().string());
    }
    std::sort(files.begin(), files.end());
    return files;
}

std::string AssetResolver::getUserPath(const std::string& basePath, const std::string& filename) {
    const std::filesystem::path path = std::filesystem::path(basePath) / filename;
    adoptOldName(path, filename);
    return path.string();
}

std::string AssetResolver::getDefaultsPath(const std::string& basePath, const std::string& filename) {
    std::filesystem::path base(basePath);
    std::filesystem::path file(filename);
    return (base / "defaults" / file).string();
}

bool AssetResolver::hasUserOverride(const std::string& basePath, const std::string& filename) {
    return std::filesystem::exists(getUserPath(basePath, filename));
}

bool AssetResolver::hasDefault(const std::string& basePath, const std::string& filename) {
    return std::filesystem::exists(getDefaultsPath(basePath, filename));
}

std::string AssetResolver::sanitizeFilename(const std::string& name) {
    std::string sanitized = name;
    const std::string illegalChars = "/\\:*?\"<>|";

    for (char& c : sanitized) {
        if (illegalChars.find(c) != std::string::npos) {
            c = '_';
        }
    }

    return sanitized;
}

bool AssetResolver::ensureDirectoryExists(const std::string& filePath) {
    std::filesystem::path dir = std::filesystem::path(filePath).parent_path();
    if (dir.empty()) {
        return true;
    }
    if (std::filesystem::exists(dir)) {
        return true;
    }
    std::error_code ec;
    return std::filesystem::create_directories(dir, ec);
}

} // namespace awow
