#pragma once
#include "AbilityPreview/PreviewPack.h"
#include <cstdint>
#include <string>
#include <string_view>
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

// What to scale a creature by to take about the room its plain model does. At
// their size in the game, bosses hide the raid they are fighting.
float plainSize(const Model& model);

}  // namespace ability_preview
