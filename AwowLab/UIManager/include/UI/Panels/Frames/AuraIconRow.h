#pragma once
#include "UI/Panels/IconTextOverlay.h"
#include "UI/SpellIconLoader.h"
#include "UI/SpellContextMenu.h"
#include "Core/SpellNameDatabase.h"
#include "Database/AuraDatabase.h"
#include "AwlUI/Components.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Text.h"
#include "Core/LocalizationManager.h"
#include <imgui.h>
#include <vector>

namespace icon_overlay {

struct AuraIconStyle {
    ImU32 border;
    ImU32 glow;
    ImU32 missingIconFill;
    // Treated as a hostile spell in the right-click menu (debuffs can be boss abilities)
    bool hostile;
};

inline void drawAuraIcon(const AuraInstance& aura, uint32_t currentTimeMs, SpellIconLoader* loader,
                         float size, const AuraIconStyle& style) {
    uint32_t spellId = aura.spell_id;
    ImDrawList* drawList = awlui::DrawList();
    ImVec2 iconMin = awlui::Cursor();
    ImVec2 iconMax(iconMin.x + size, iconMin.y + size);

    awlui::PushId(static_cast<int>(spellId));
    awlui::HitArea("##aura_icon", ImVec2(size, size));
    bool hovered = awlui::LastItemHovered();
    SpellIconLoader::checkWowheadLookup(spellId);
    SpellContextMenu::checkAndShow(spellId, SPELL_NAME(spellId), 0, style.hostile);
    awlui::PopId();

    drawList->AddRect(
        ImVec2(iconMin.x - 1, iconMin.y - 1),
        ImVec2(iconMax.x + 1, iconMax.y + 1),
        style.glow, 2.0f, 0, 2.0f);

    ImTextureID texture = loader ? loader->getSpellIcon(spellId) : ImTextureID{};
    if (texture) {
        drawList->AddImage(texture, iconMin, iconMax);
    } else {
        drawList->AddRectFilled(iconMin, iconMax, style.missingIconFill, 4.0f);
    }

    drawList->AddRect(iconMin, iconMax, style.border, 2.0f, 0, 2.0f);

    uint32_t remainingMs = auraRemainingMs(aura.removed_at_ms, currentTimeMs);
    if (remainingMs > 0) {
        drawCountdown(drawList, iconMin, size, remainingMs);
    }
    drawStackCount(drawList, iconMax, aura.getStackCountAt(static_cast<int32_t>(currentTimeMs)));

    if (hovered && awlui::BeginRichTooltipNow()) {
        awlui::TextIn(awlui::TextRole::Body, awlui::theme::TextPrimary, SPELL_NAME(spellId));
        awlui::Text(awlui::TextRole::Disabled, L("format.spell_id"), spellId);
        awlui::EndRichTooltip();
    }
}

// Icons laid out left to right, wrapping when the next one would not fit.
// Shows a dash when there is nothing to draw.
inline void drawAuraIconRow(const std::vector<const AuraInstance*>& auras, uint32_t currentTimeMs,
                            SpellIconLoader* loader, float iconSize, float iconSpacing,
                            const AuraIconStyle& style) {
    if (auras.empty()) {
        awlui::Text(awlui::TextRole::Disabled, "-");
        return;
    }

    float windowWidth = awlui::Available().x;
    float cursorX = 0.0f;
    for (const AuraInstance* aura : auras) {
        if (cursorX > 0 && (cursorX + iconSize) > windowWidth) {
            cursorX = 0.0f;
        } else if (cursorX > 0) {
            awlui::SameLineGap(iconSpacing);
        }
        cursorX += iconSize + iconSpacing;

        drawAuraIcon(*aura, currentTimeMs, loader, iconSize, style);
    }
}

} // namespace icon_overlay
