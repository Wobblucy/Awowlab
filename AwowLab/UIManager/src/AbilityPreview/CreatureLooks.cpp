#include "AbilityPreview/CreatureLooks.h"
#include "AbilityPreview/EffectScene.h"
#include <algorithm>
#include <cstdio>
#include <fstream>

namespace ability_preview {

bool ServerScales::load(const std::string& path) {
    std::ifstream file(path);
    std::string line;
    if (!std::getline(file, line)) return false;    // the column names
    scales_.clear();
    looks_.clear();
    while (std::getline(file, line)) {
        Look look;
        float scale = 1.0f;
        if (sscanf_s(line.c_str(), "%u,%*f,%f,%u,%f", &look.npc, &look.height, &look.display, &scale) != 4 || scale <= 0.0f) continue;
        looks_.push_back(look);
        if (scale != 1.0f) scales_.try_emplace(look.display, scale);
    }
    return true;
}

float ServerScales::of(uint32_t display) const {
    const auto it = scales_.find(display);
    return it == scales_.end() ? 1.0f : it->second;
}

std::optional<ServerScales::Look> ServerScales::look(uint32_t npc, uint32_t display) const {
    const auto it = std::ranges::find_if(looks_, [&](const Look& one) { return display ? one.display == display : one.npc == npc; });
    return it == looks_.end() ? std::nullopt : std::optional(*it);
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
            if (c.model == id && !c.standsIn) looks_.emplace_back("model_" + std::to_string(file), &c);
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
    // Some have no plain model, or the flat portrait of the Adventure Guide for one, as
    // the Containment Apparatus has. Their name still finds them, in English.
    const std::string_view plainName = name.substr(0, name.rfind(" ("));
    for (const auto& [model, creature] : looks_) {
        if (creature->name == plainName) return creature;
    }
    return nullptr;
}

}  // namespace ability_preview
