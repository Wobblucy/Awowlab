#include "Planner/PageFiles.h"

#include "AwlUI/Theme.h"
#include "Core/Plan/PlanPage.h"
#include "Core/Utils/ExecutablePath.h"
#include "Planner/PlanMarks.h"
#include "UI/EncounterTextureManager.h"
#include "UI/SpellIconLoader.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>

namespace planner {

namespace {

std::string bytesOf(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

}  // namespace

std::string pageOf(const fight_plan::FightPlan& plan, const SpellIconLoader* icons, std::optional<size_t> stage) {
    const std::filesystem::path here = awow::getExecutableDirectoryPath(), maps = here / "PNG" / "EncounterMaps";
    fight_plan::PageArt art;
    // Somebody's own picture of a room comes before the app's
    for (const std::filesystem::path& folder : {maps, maps / "defaults"}) {
        std::error_code none;
        for (const auto& entry : std::filesystem::directory_iterator(folder, none)) {
            const auto about = EncounterTextureManager::parseEncounterFilename(entry.path().filename().string());
            if (!about || about->encounterId != plan.encounter || art.floors.contains(about->room)) continue;
            const bool used = about->room == 1 || std::ranges::contains(plan.stages, about->room, &fight_plan::FightStage::room);
            // Its x and y are the picture's own, see EncounterTextureManager::calculateEncounterBounds
            if (used) art.floors[about->room] = {bytesOf(entry.path()), -about->centerY, about->centerX, about->scale};
        }
    }
    art.icon = [&](uint32_t spell) {
        return icons && icons->hasIconMapping(spell) ? bytesOf(here / "PNG" / "Spell Icons" / icons->getSpellIconFilename(spell)) : std::string();
    };
    art.colour = [](uint16_t spec) {
        const ImVec4 colour = nameColour(spec);
        const auto part = [](float value) { return static_cast<uint32_t>(std::lround(value * 255)); };
        return part(colour.x) << 16 | part(colour.y) << 8 | part(colour.z);
    };
    return fight_plan::pageFor(plan, bytesOf(here / "data" / "plan_page.html"), art, stage);
}

}  // namespace planner
