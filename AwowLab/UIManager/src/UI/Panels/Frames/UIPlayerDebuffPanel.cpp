#include "UI/Panels/Frames/UIPlayerDebuffPanel.h"
#include "Core/ReplayLayout.h"
#include "UI/Panels/Frames/AuraIconRow.h"
#include "UI/SpellPlacesModel.h"
#include "Color/ActorColorGenerator.h"
#include "Core/LocalizationManager.h"
#include "AwlUI/Text.h"
#include <imgui.h>

UIPlayerDebuffPanel::UIPlayerDebuffPanel() = default;

void UIPlayerDebuffPanel::render(
    const AuraDatabase* auraDb,
    SpellIconLoader* iconLoader,
    const ActorColorGenerator* colorGen,
    const std::string& targetGuid,
    uint32_t currentTimeMs
) {
    if (!visible_) return;


    if (!replay::ReplayLayout::instance().beginPanel("debuffs", L("common.player_debuffs"), &visible_).shown) {
        replay::ReplayLayout::instance().endPanel();
        return;
    }

    if (targetGuid.empty() || !auraDb) {
        awlui::Muted(L("aura.no_target"));
        replay::ReplayLayout::instance().endPanel();
        return;
    }

    uint16_t specId = colorGen ? colorGen->getSpecId(targetGuid) : 0;

    std::vector<const AuraInstance*> debuffs;
    for (const auto* aura : auraDb->getActiveAurasOnTarget(targetGuid, currentTimeMs)) {
        if (aura->aura_type != AuraType::DEBUFF) continue;
        // Every debuff shows here unless the user turned it off
        if (specId != 0 && (spell_places::SpellPlaces::instance().overrideFor(specId, aura->spell_id).off &
                            spell_places::bit(spell_places::Place::Debuffs))) {
            continue;
        }
        debuffs.push_back(aura);
    }

    // Debuffs can be boss abilities, so the spell menu treats them as hostile
    constexpr icon_overlay::AuraIconStyle style{
        IM_COL32(200, 50, 50, 255),   // border
        IM_COL32(255, 50, 50, 100),   // glow
        IM_COL32(120, 60, 60, 255),   // missing icon
        true,
    };
    icon_overlay::drawAuraIconRow(debuffs, currentTimeMs, iconLoader, iconSize_ * awlui::Scale(),
                                  iconSpacing_ * awlui::Scale(), style);

    replay::ReplayLayout::instance().endPanel();
}
