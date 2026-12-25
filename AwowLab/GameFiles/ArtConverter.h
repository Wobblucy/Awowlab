#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <span>
#include <vector>

// Turns the game's models (.m2) and textures (.blp) into what a preview pack
// (.awap) holds. The C++ twin of tools/ability-preview/prototype/export_scene.py
// and pack_preview.py; the layout is in AbilityPreview/PreviewPack.h.
namespace game_files {

using FileReader = std::function<bool(uint32_t file, std::vector<uint8_t>& out)>;

struct ConvertedModel {
    std::vector<uint8_t> data, vertices, indices;
    std::vector<uint32_t> textures;       // 0 left out
};

struct ModelRequest {
    uint32_t file = 0;
    // An effect keeps these animations, by place in the file. A creature is
    // frozen at the start of its first one instead.
    std::vector<uint16_t> sequences;
    bool posed = false;
    // Of its display, for a creature or an effect that looks like one
    std::array<uint32_t, 4> skins{};
};

// False when a file is missing or isn't laid out as expected.
bool convertModel(const ModelRequest& request, const FileReader& read, ConvertedModel& out);

struct ConvertedTexture {
    uint16_t width = 0, height = 0;
    uint8_t mips = 0, format = 0;         // format as in ability_preview::TextureFormat
    std::vector<uint8_t> data;
};

// The mips no larger than `largest`, as they are in the file. Only the block
// compressed kinds, which is what all effects and creatures use.
bool convertTexture(std::span<const uint8_t> blp, uint32_t largest, ConvertedTexture& out);

}  // namespace game_files
