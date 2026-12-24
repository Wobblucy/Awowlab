#include "Geometry/PackFile.h"
#include <filesystem>
#include <fstream>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace pack_file {

std::shared_ptr<const uint8_t> open(const std::string& path, size_t& size) {
    size = 0;
#ifdef _WIN32
    HANDLE file = CreateFileW(std::filesystem::path(path).wstring().c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        LARGE_INTEGER bytes{};
        HANDLE mapping = nullptr;
        if (GetFileSizeEx(file, &bytes) && bytes.QuadPart >= 16) {
            mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
        }
        CloseHandle(file);
        if (mapping) {
            void* view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
            CloseHandle(mapping);  // the view keeps the mapping alive
            if (view) {
                size = static_cast<size_t>(bytes.QuadPart);
                return std::shared_ptr<const uint8_t>(static_cast<const uint8_t*>(view),
                                                      [](const uint8_t* p) { UnmapViewOfFile(p); });
            }
        }
    }
#endif
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in.is_open()) return nullptr;
    const std::streamsize fileSize = in.tellg();
    if (fileSize < 16) return nullptr;
    auto blob = std::make_shared<std::vector<uint8_t>>(static_cast<size_t>(fileSize));
    in.seekg(0);
    if (!in.read(reinterpret_cast<char*>(blob->data()), fileSize)) return nullptr;
    size = blob->size();
    return std::shared_ptr<const uint8_t>(blob, blob->data());
}

}  // namespace pack_file
