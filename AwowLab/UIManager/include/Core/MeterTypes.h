#pragma once

#include <cstdint>
#include <string>

#include "imgui.h"
#include "Core/UIUtils.h"
#include "Database/CombatDatabase.h"
#include "UI/ISpellIconRenderer.h"

namespace ui {

// A meter row asked for its breakdown
struct BreakdownRequest {
    std::string actorGuid;
    ActorCombatStats stats;
    uint32_t duration_ms = 0;
};

// A spell's icon, or none when there is no icon loader (the overlay)
inline ImTextureID getSpellIconSafe(awow::ISpellIconRenderer* iconLoader, uint32_t spellId) {
    return iconLoader ? iconLoader->getSpellIcon(spellId) : ImTextureID{};
}

}  // namespace ui
