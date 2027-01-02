#pragma once

#include <string>
#include <functional>

namespace awow::updater {

// fileIndex is 0-based.
using ZipProgressCallback = std::function<void(const std::string& currentFile, int fileIndex, int totalFiles)>;

// Extracts ZIP archives with miniz.
class ZipExtractor {
public:
    static bool extract(const std::string& zipPath,
                        const std::string& destDir,
                        ZipProgressCallback progress = nullptr);

    // Puts what the archive holds in the folder's place. The old folder goes only
    // once all of it is unpacked, so a full disk leaves the app as it was.
    static bool replaceFolder(const std::string& zipPath,
                              const std::string& folder,
                              ZipProgressCallback progress = nullptr);

    static const std::string& getLastError();

private:
    static thread_local std::string lastError_;
};

} // namespace awow::updater
