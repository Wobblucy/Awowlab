#if AWOWLAB_UI_CAPTURE

#include "PngWriter.h"
#include <zlib.h>
#include <fstream>
#include <string_view>
#include <vector>

namespace awow {
namespace {

void appendBigEndian(std::vector<uint8_t>& out, uint32_t value) {
    out.push_back(static_cast<uint8_t>(value >> 24));
    out.push_back(static_cast<uint8_t>(value >> 16));
    out.push_back(static_cast<uint8_t>(value >> 8));
    out.push_back(static_cast<uint8_t>(value));
}

// Length, type, data, then a CRC over type and data
void appendChunk(std::vector<uint8_t>& out, std::string_view type,
                 const uint8_t* data, size_t size) {
    appendBigEndian(out, static_cast<uint32_t>(size));
    const size_t typeStart = out.size();
    out.insert(out.end(), type.begin(), type.end());
    out.insert(out.end(), data, data + size);
    const uLong crc = crc32(0L, out.data() + typeStart, static_cast<uInt>(out.size() - typeStart));
    appendBigEndian(out, static_cast<uint32_t>(crc));
}

}  // namespace

bool writePng(const std::filesystem::path& path, const uint8_t* rgba,
              uint32_t width, uint32_t height) {
    if (!rgba || width == 0 || height == 0) {
        return false;
    }

    // Each row starts with its filter type, 0 for none
    const size_t rowBytes = static_cast<size_t>(width) * 3;
    std::vector<uint8_t> raw((rowBytes + 1) * height);
    for (uint32_t y = 0; y < height; ++y) {
        uint8_t* row = raw.data() + y * (rowBytes + 1);
        row[0] = 0;
        const uint8_t* src = rgba + static_cast<size_t>(y) * width * 4;
        for (uint32_t x = 0; x < width; ++x) {
            row[1 + x * 3] = src[x * 4];
            row[2 + x * 3] = src[x * 4 + 1];
            row[3 + x * 3] = src[x * 4 + 2];
        }
    }

    uLongf compressedSize = compressBound(static_cast<uLong>(raw.size()));
    std::vector<uint8_t> compressed(compressedSize);
    if (compress2(compressed.data(), &compressedSize, raw.data(),
                  static_cast<uLong>(raw.size()), Z_BEST_SPEED) != Z_OK) {
        return false;
    }

    std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};

    std::vector<uint8_t> header;
    appendBigEndian(header, width);
    appendBigEndian(header, height);
    header.push_back(8);  // bit depth
    header.push_back(2);  // colour type: RGB
    header.push_back(0);  // deflate
    header.push_back(0);  // adaptive filtering
    header.push_back(0);  // no interlace
    appendChunk(png, "IHDR", header.data(), header.size());
    appendChunk(png, "IDAT", compressed.data(), compressedSize);
    appendChunk(png, "IEND", nullptr, 0);

    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) {
        return false;
    }
    file.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
    return static_cast<bool>(file);
}

}  // namespace awow

#endif
