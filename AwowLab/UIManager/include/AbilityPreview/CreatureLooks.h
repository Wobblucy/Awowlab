#pragma once
#include "AbilityPreview/PreviewPack.h"
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ability_preview {

// Finds an enemy of the replay among a pack's creatures. The pack knows those by
// their look, the replay by the model it would draw, "model_<file>".
class CreatureLooks {
public:
    CreatureLooks() = default;
    // `files` has the model file of each creature in the pack, by its id there.
    // The pack must outlive this.
    CreatureLooks(const PreviewPack& pack, const std::vector<std::pair<uint32_t, uint32_t>>& files);

    // Null when the pack hasn't got it
    const Caster* find(std::string_view plainModel, std::string_view name) const;

private:
    std::vector<std::pair<std::string, const Caster*>> looks_;
};

// The server makes some creatures bigger than the game's files say. A pack has the size
// from the files; this is the rest, by display, from data/creature_sizes.csv.
class ServerScales {
public:
    bool load(const std::string& path);
    float of(uint32_t display) const;              // 1 where none is known

    struct Look {
        uint32_t npc = 0;
        uint32_t display = 0;
        float height = 0;                          // yards, as it stands in the game
    };
    // Of this display, or when that is 0 of the creature with this number
    std::optional<Look> look(uint32_t npc, uint32_t display) const;

private:
    std::vector<Look> looks_;
    std::unordered_map<uint32_t, float> scales_;
};

// The shipped file, read at first use
const ServerScales& serverScales();

}  // namespace ability_preview
