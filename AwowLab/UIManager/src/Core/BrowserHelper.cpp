#include "Core/BrowserHelper.h"
#include <string>

#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#endif

void BrowserHelper::openUrl(const std::string& url) {
#ifdef _WIN32
    ShellExecuteA(nullptr, "open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#endif
}

void BrowserHelper::openFile(const std::string& path) {
#ifdef _WIN32
    const int length = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
    if (length <= 0) return;
    std::wstring wide(static_cast<size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, wide.data(), length);
    ShellExecuteW(nullptr, L"open", wide.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#else
    (void)path;
#endif
}

void BrowserHelper::showInFolder(const std::string& path) {
#ifdef _WIN32
    // Explorer's /select takes the path in quotes; paths may hold any
    // character, so it goes through as UTF-16
    const std::string argument = "/select,\"" + path + "\"";
    const int length = MultiByteToWideChar(CP_UTF8, 0, argument.c_str(), -1, nullptr, 0);
    if (length <= 0) return;
    std::wstring wide(static_cast<size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, argument.c_str(), -1, wide.data(), length);
    ShellExecuteW(nullptr, L"open", L"explorer.exe", wide.c_str(), nullptr, SW_SHOWNORMAL);
#else
    (void)path;
#endif
}

void BrowserHelper::openWowheadSpell(uint32_t spellId) {
    std::string url = "https://www.wowhead.com/spell=" + std::to_string(spellId);
    openUrl(url);
}
