#pragma once

#include <string>
#include <filesystem>
#include <vector>

namespace awow {

// User files override the shipped defaults:
//   user:    {basePath}/{filename}
//   default: {basePath}/defaults/{filename}
// e.g. resolve("triggers", "Sikran.json") gives triggers/Sikran.json when it
// exists, otherwise triggers/defaults/Sikran.json.
class AssetResolver {
public:
    // filename may include subdirectories. When neither file exists the user
    // path is returned, so errors name the place a user file would go.
    static std::string resolve(const std::string& basePath, const std::string& filename);

    // For files that ship in data.zip rather than on the assets release:
    // {basePath}/{filename}, otherwise data/{basePath}/{filename}
    static std::string resolveShipped(const std::string& basePath, const std::string& filename);

    // Every shipped file of a kind, in a fixed order: data/{basePath}/*{extension}
    static std::vector<std::string> shippedFiles(const std::string& basePath, const std::string& extension);

    // Where saves go. A file saved under a garbled name by a version before
    // 2.0.0 (see adoptOldName) is given its right one first.
    static std::string getUserPath(const std::string& basePath, const std::string& filename);

    static std::string getDefaultsPath(const std::string& basePath, const std::string& filename);

    static bool hasUserOverride(const std::string& basePath, const std::string& filename);

    static bool hasDefault(const std::string& basePath, const std::string& filename);

    // Replaces / \ : * ? " < > | with '_'
    static std::string sanitizeFilename(const std::string& name);

    // Creates the parent directory of filePath if needed
    static bool ensureDirectoryExists(const std::string& filePath);
};

} // namespace awow
