#include "AbilityPreview/CreatureLooks.h"
#include <algorithm>
#include <cstdio>
#include <fstream>

namespace ability_preview {

namespace {

// The plain models' footprint (tools/model-extractor/bake_season_models.py). They
// are squashed to 3 in height, which would show on a textured one.
constexpr float kFootprint = 2.6f, kTallest = 4.0f;

}  // namespace

float plainSize(const Model& model) {
    float low[2] = {0, 0}, high[3] = {0, 0, 0};            // it stands at 0
    for (uint32_t i = 0; i < model.vertexCount; ++i) {
        const float* p = model.vertices[i].position;
        for (int k = 0; k < 2; ++k) low[k] = std::min(low[k], p[k]);
        for (int k = 0; k < 3; ++k) high[k] = std::max(high[k], p[k]);
    }
    const float footprint = std::max({high[0] - low[0], high[1] - low[1], 0.01f});
    return std::min(kFootprint / footprint, kTallest / std::max(high[2], 0.01f));
}

bool ServerScales::load(const std::string& path) {
    std::ifstream file(path);
    std::string line;
    if (!std::getline(file, line)) return false;    // the column names
    scales_.clear();
    while (std::getline(file, line)) {
        uint32_t display = 0;
        float scale = 1.0f;
        if (sscanf_s(line.c_str(), "%*u,%*f,%*f,%u,%f", &display, &scale) == 2 && scale > 0.0f && scale != 1.0f) {
            scales_.try_emplace(display, scale);
        }
    }
    return true;
}

float ServerScales::of(uint32_t display) const {
    const auto it = scales_.find(display);
    return it == scales_.end() ? 1.0f : it->second;
}

const ServerScales& serverScales() {
    static const ServerScales shipped = [] {
        ServerScales s;
        s.load("data/creature_sizes.csv");
        return s;
    }();
    return shipped;
}

CreatureLooks::CreatureLooks(const PreviewPack& pack, const std::vector<std::pair<uint32_t, uint32_t>>& files) {
    for (const auto& [id, file] : files) {
        for (const Caster& c : pack.casters()) {
            if (c.model == id) looks_.emplace_back("model_" + std::to_string(file), &c);
        }
    }
}

const Caster* CreatureLooks::find(std::string_view plainModel, std::string_view name) const {
    // Two creatures can share a model in other colours; then the name decides, as
    // far as it matches. The replay puts a number after some.
    const Caster* best = nullptr;
    size_t matched = 0;
    for (const auto& [model, creature] : looks_) {
        if (model != plainModel) continue;
        const size_t same = name.starts_with(creature->name) ? creature->name.size() : 0;
        if (best && same <= matched) continue;
        best = creature;
        matched = same;
    }
    if (best) return best;
    // The plain model can be the flat portrait of the Adventure Guide, as the
    // Containment Apparatus's is. Its name still finds it, in English.
    const std::string_view plainName = name.substr(0, name.rfind(" ("));
    for (const auto& [model, creature] : looks_) {
        if (creature->name == plainName) return creature;
    }
    return nullptr;
}

}  // namespace ability_preview
