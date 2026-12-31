#include "Core/Tools/ToolsFolder.h"

#include "Core/UnifiedSettings.h"

#include <filesystem>

#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#endif

namespace awow {

std::string toolsFolder() {
    const std::string& saved = SettingsCache::instance().get().toolsFolder;
    if (!saved.empty()) return saved;
    std::string folder;
#ifdef _WIN32
    wchar_t* documents = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &documents))) {
        const std::u8string utf8 = (std::filesystem::path(documents) / "AwowLab").u8string();
        folder.assign(utf8.begin(), utf8.end());
    }
    CoTaskMemFree(documents);
#endif
    return folder;
}

std::string downloadsFolder() {
    std::string folder;
#ifdef _WIN32
    wchar_t* downloads = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads, 0, nullptr, &downloads))) {
        const std::u8string utf8 = std::filesystem::path(downloads).u8string();
        folder.assign(utf8.begin(), utf8.end());
    }
    CoTaskMemFree(downloads);
#endif
    return folder;
}

std::string settingsBackupFolder() {
    std::string folder;
#ifdef _WIN32
    wchar_t* documents = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &documents))) {
        const std::filesystem::path path = std::filesystem::path(documents) / "AwowLab" / "Settings";
        std::error_code ec;
        std::filesystem::create_directories(path, ec);
        const std::u8string utf8 = path.u8string();
        folder.assign(utf8.begin(), utf8.end());
    }
    CoTaskMemFree(documents);
#endif
    return folder;
}

std::string snapshotsFolder() {
    std::string folder;
#ifdef _WIN32
    wchar_t* documents = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &documents))) {
        const std::filesystem::path path = std::filesystem::path(documents) / "AwowLab" / "Snapshots";
        std::error_code ec;
        std::filesystem::create_directories(path, ec);
        const std::u8string utf8 = path.u8string();
        folder.assign(utf8.begin(), utf8.end());
    }
    CoTaskMemFree(documents);
#endif
    return folder;
}

}  // namespace awow
