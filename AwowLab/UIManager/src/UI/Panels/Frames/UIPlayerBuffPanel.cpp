#include "UI/Panels/Frames/UIPlayerBuffPanel.h"
#include "Core/ReplayLayout.h"
#include "UI/Panels/Frames/AuraIconRow.h"
#include "UI/SpellPlacesModel.h"
#include "Color/ActorColorGenerator.h"
#include "Core/LocalizationManager.h"
#include "AwlUI/Text.h"
#include <imgui.h>

UIPlayerBuffPanel::UIPlayerBuffPanel() = default;

void UIPlayerBuffPanel::render(
    const AuraDatabase* auraDb,
    SpellIconLoader* iconLoader,
    const ActorColorGenerator* colorGen,
    const std::string& targetGuid,
    uint32_t currentTimeMs
) {
    if (!visible_) return;


    if (!replay::ReplayLayout::instance().beginPanel("buffs", L("common.player_buffs"), &visible_).shown) {
        replay::ReplayLayout::instance().endPanel();
        return;
    }

    if (targetGuid.empty() || !auraDb) {
        awlui::Muted(L("aura.no_target"));
        replay::ReplayLayout::instance().endPanel();
        return;
    }

    uint16_t specId = colorGen ? colorGen->getSpecId(targetGuid) : 0;

    std::vector<const AuraInstance*> buffs;
    for (const auto* aura : auraDb->getActiveAurasOnTarget(targetGuid, currentTimeMs)) {
        if (aura->aura_type != AuraType::BUFF) continue;
        if (specId != 0 && !spell_places::auraShows(specId, aura->spell_id, spell_places::Place::Buffs)) continue;
        buffs.push_back(aura);
    }

    // Buffs are the player's own casts, so they aren't offered as hostile
    constexpr icon_overlay::AuraIconStyle style{
        IM_COL32(0, 200, 0, 255),    // border
        IM_COL32(0, 255, 0, 100),    // glow
        IM_COL32(60, 120, 60, 255),  // missing icon
        false,
    };
    icon_overlay::drawAuraIconRow(buffs, currentTimeMs, iconLoader, iconSize_ * awlui::Scale(),
                                  iconSpacing_ * awlui::Scale(), style);

    replay::ReplayLayout::instance().endPanel();
}
