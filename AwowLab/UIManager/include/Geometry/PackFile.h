#pragma once
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

// What the app's binary packs (.awmp, .awap) share: the mapped file and a
// bounds-checked way to read it.
namespace pack_file {

// The whole file, mapped, so only the pages used are ever read. Falls back to
// reading it into memory. Null if it can't be opened or holds under 16 bytes.
std::shared_ptr<const uint8_t> open(const std::string& path, size_t& size);

// Little bounds-checked cursor over the bytes.
struct Cursor {
    const uint8_t* p;
    size_t size;
    size_t off = 0;

    bool read(void* out, size_t n) {
        if (off > size || n > size - off) return false;
        if (n > 0) std::memcpy(out, p + off, n);
        off += n;
        return true;
    }

    template <typename T>
    bool readT(T& out) { return read(&out, sizeof(T)); }

    bool readString(std::string& out, size_t n) {
        if (off > size || n > size - off) return false;
        out.assign(reinterpret_cast<const char*>(p + off), n);
        off += n;
        return true;
    }

    // The size is checked before anything is allocated for it
    template <typename T>
    bool readVector(std::vector<T>& out, size_t count) {
        if (off > size || count > (size - off) / sizeof(T)) return false;
        out.resize(count);
        return read(out.data(), count * sizeof(T));
    }
};

}  // namespace pack_file
