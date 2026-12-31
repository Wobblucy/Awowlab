#include "FileAssociation.h"

#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>  // For SHChangeNotify
#endif

namespace awow {
namespace FileAssociation {

// The files AwowLab opens, each a type of its own in the registry
struct FileType {
    const wchar_t* extension;
    const wchar_t* id;
    const wchar_t* description;
};
static constexpr FileType FILE_TYPES[] = {
    {L".awsnap", L"AwowLab.Snapshot", L"AwowLab Combat Snapshot"},
    {L".awplan", L"AwowLab.Plan", L"AwowLab Fight Plan"},
};
static std::wstring keyOf(const wchar_t* name) { return std::wstring(L"Software\\Classes\\") + name; }

#ifdef _WIN32

std::string getExecutablePath() {
    char path[MAX_PATH];
    DWORD len = GetModuleFileNameA(NULL, path, MAX_PATH);
    if (len > 0 && len < MAX_PATH) {
        return std::string(path);
    }
    return "";
}

static std::wstring getExecutablePathW() {
    wchar_t path[MAX_PATH];
    DWORD len = GetModuleFileNameW(NULL, path, MAX_PATH);
    if (len > 0 && len < MAX_PATH) {
        return std::wstring(path);
    }
    return L"";
}

static bool setRegistryStringValue(HKEY hRootKey, const wchar_t* keyPath, const wchar_t* valueName, const std::wstring& value) {
    HKEY hKey;
    LONG result = RegCreateKeyExW(
        hRootKey,
        keyPath,
        0,
        nullptr,
        REG_OPTION_NON_VOLATILE,
        KEY_WRITE,
        nullptr,
        &hKey,
        nullptr
    );

    if (result != ERROR_SUCCESS) {
        return false;
    }

    result = RegSetValueExW(
        hKey,
        valueName,
        0,
        REG_SZ,
        reinterpret_cast<const BYTE*>(value.c_str()),
        static_cast<DWORD>((value.length() + 1) * sizeof(wchar_t))
    );

    RegCloseKey(hKey);
    return result == ERROR_SUCCESS;
}

static bool getRegistryStringValue(HKEY hRootKey, const wchar_t* keyPath, const wchar_t* valueName, std::wstring& value) {
    HKEY hKey;
    LONG result = RegOpenKeyExW(
        hRootKey,
        keyPath,
        0,
        KEY_READ,
        &hKey
    );

    if (result != ERROR_SUCCESS) {
        return false;
    }

    wchar_t buffer[MAX_PATH * 2];
    DWORD bufferSize = sizeof(buffer);
    DWORD dataType;

    result = RegQueryValueExW(
        hKey,
        valueName,
        nullptr,
        &dataType,
        reinterpret_cast<BYTE*>(buffer),
        &bufferSize
    );

    RegCloseKey(hKey);

    if (result != ERROR_SUCCESS || dataType != REG_SZ) {
        return false;
    }

    value = buffer;
    return true;
}

static void deleteRegistryKey(HKEY hRootKey, const wchar_t* keyPath) {
    RegDeleteTreeW(hRootKey, keyPath);
}

static bool isRegistered(const FileType& type, const std::wstring& exePath) {
    std::wstring progId, command;
    return getRegistryStringValue(HKEY_CURRENT_USER, keyOf(type.extension).c_str(), nullptr, progId) && progId == type.id &&
           getRegistryStringValue(HKEY_CURRENT_USER, (keyOf(type.id) + L"\\shell\\open\\command").c_str(), nullptr, command) &&
           command.find(exePath) != std::wstring::npos;
}

bool isRegistered() {
    const std::wstring exePath = getExecutablePathW();
    if (exePath.empty()) return false;
    for (const FileType& type : FILE_TYPES) {
        if (!isRegistered(type, exePath)) return false;
    }
    return true;
}

bool registerAssociation() {
    const std::wstring exePath = getExecutablePathW();
    if (exePath.empty()) return false;
    for (const FileType& type : FILE_TYPES) {
        const std::wstring id = keyOf(type.id);
        if (!setRegistryStringValue(HKEY_CURRENT_USER, keyOf(type.extension).c_str(), nullptr, type.id) ||
            !setRegistryStringValue(HKEY_CURRENT_USER, id.c_str(), nullptr, type.description) ||
            !setRegistryStringValue(HKEY_CURRENT_USER, (id + L"\\DefaultIcon").c_str(), nullptr, exePath + L",0") ||
            !setRegistryStringValue(HKEY_CURRENT_USER, (id + L"\\shell\\open\\command").c_str(), nullptr, L"\"" + exePath + L"\" \"%1\"")) {
            return false;
        }
    }

    // Notify shell of association change
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return true;
}

bool unregisterAssociation() {
    for (const FileType& type : FILE_TYPES) {
        deleteRegistryKey(HKEY_CURRENT_USER, keyOf(type.id).c_str());
        deleteRegistryKey(HKEY_CURRENT_USER, keyOf(type.extension).c_str());
    }
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return true;
}

#else

// Non-Windows stubs
std::string getExecutablePath() {
    return "";
}

bool isRegistered() {
    return true;  // Pretend registered on non-Windows
}

bool registerAssociation() {
    return true;  // No-op on non-Windows
}

bool unregisterAssociation() {
    return true;  // No-op on non-Windows
}

#endif

} // namespace FileAssociation
} // namespace awow
