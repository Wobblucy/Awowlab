#pragma once

#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif

// Text and paths are UTF-8 since 2.0.0 (utf8.manifest). Before, paths were kept
// in the code page of the PC, and letters outside ASCII don't read the same.
namespace awow::oldcodepage {

#ifdef _WIN32
// `text` as Windows read it before. Empty when it can't be read that way.
inline std::wstring read(const std::string& text) {
    // Asked of the system: the app's own code page is UTF-8 now
    DWORD codePage = 0;
    GetLocaleInfoEx(LOCALE_NAME_SYSTEM_DEFAULT, LOCALE_IDEFAULTANSICODEPAGE | LOCALE_RETURN_NUMBER,
                    reinterpret_cast<LPWSTR>(&codePage), sizeof(codePage) / sizeof(wchar_t));
    const int size = static_cast<int>(text.size());
    std::wstring wide(text.size(), L'\0');
    const int length = MultiByteToWideChar(codePage, MB_ERR_INVALID_CHARS, text.data(), size, wide.data(), size);
    wide.resize(length > 0 ? static_cast<size_t>(length) : 0);
    return wide;
}
#endif

// A path from a file an older version may have written, as UTF-8. One that is
// already comes back unchanged.
inline std::string toUtf8(std::string text) {
#ifdef _WIN32
    const int size = static_cast<int>(text.size());
    if (text.empty() || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), size, nullptr, 0) > 0) return text;
    const std::wstring wide = read(text);
    const int wideSize = static_cast<int>(wide.size());
    std::string utf8(static_cast<size_t>(WideCharToMultiByte(CP_UTF8, 0, wide.data(), wideSize, nullptr, 0, nullptr, nullptr)), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), wideSize, utf8.data(), static_cast<int>(utf8.size()), nullptr, nullptr);
    return utf8;
#else
    return text;
#endif
}

}  // namespace awow::oldcodepage
