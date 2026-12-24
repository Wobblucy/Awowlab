#include "UI/Panels/Cooldowns/CooldownIcons.h"

#include "AwlUI/Format.h"
#include "Core/LocalizationManager.h"
#include "Core/SpellStateComputer.h"
#include "Database/SpellCastDatabase.h"
#include "UI/SpellIconLoader.h"

#include <algorithm>

namespace cooldown_icons {

void build(const std::string& guid, const std::vector<uint32_t>& spells, const SpellCastDatabase* casts,
           const AuraDatabase* auras, SpellIconLoader* icons, int32_t nowMs, float size, bool dead,
           std::vector<awlui::SpellIconSpec>& out) {
    out.clear();
    out.reserve(spells.size());
    const std::vector<SpellStateResult> states =
        SpellStateComputer::computeSpellStates(guid, spells, casts, auras, static_cast<uint32_t>(std::max(nowMs, 0)));
    for (size_t i = 0; i < spells.size(); ++i) {
        awlui::SpellIconSpec icon;
        icon.texture = icons ? icons->getSpellIcon(spells[i]) : ImTextureID{};
        icon.size = size;
        icon.shortCountdown = true;
        const SpellStateResult& state = states[i];
        if (dead) {
            icon.state = awlui::SpellIconState::Plain;
            icon.dimmed = true;
        } else if (state.state == SpellState::Active) {
            icon.state = awlui::SpellIconState::Active;
            icon.remainingMs = static_cast<int32_t>(state.remainingMs);
        } else if (state.state == SpellState::OnCooldown) {
            icon.state = awlui::SpellIconState::Cooling;
            icon.remainingMs = static_cast<int32_t>(state.remainingMs);
            const SpellCastEvent* last = casts ? casts->getLastCastForSpell(guid, spells[i], nowMs) : nullptr;
            if (last && last->cooldown_ms > 0) {
                icon.coolFraction = std::clamp(static_cast<float>(state.remainingMs) /
                                                   static_cast<float>(last->cooldown_ms), 0.0f, 1.0f);
            }
        } else {
            icon.state = awlui::SpellIconState::Ready;
        }
        out.push_back(icon);
    }
}

Use usesOf(const std::string& guid, uint32_t spellId, const SpellCastDatabase* casts, int32_t nowMs) {
    Use use;
    if (!casts) return use;
    const auto& all = casts->getAllActorCasts();
    const auto it = all.find(guid);
    if (it == all.end()) return use;
    for (const auto& cast : it->second) {
        if (cast.spell_id != spellId || cast.cancelled || cast.end_timestamp_ms > nowMs) continue;
        ++use.count;
        use.lastMs = cast.end_timestamp_ms;
    }
    return use;
}

std::string stateLine(const awlui::SpellIconSpec& icon, const Use& use, int32_t pullStartMs) {
    const std::string last = use.lastMs >= 0 ? awlui::format::formatDuration(use.lastMs - pullStartMs) : std::string();
    switch (icon.state) {
        case awlui::SpellIconState::Active:
            if (icon.remainingMs <= 0) return L("aura.status_active");   // the log never says until when
            return LF("raidcd.tip_active_fmt", std::max(1, (icon.remainingMs + 999) / 1000));
        case awlui::SpellIconState::Cooling:
            return LF("raidcd.tip_cooling_fmt", awlui::format::formatDuration(icon.remainingMs).c_str(), last.c_str());
        default:
            if (use.count == 0) return L("raidcd.tip_ready_unused");
            if (use.count == 1) return LF("raidcd.tip_ready_once_fmt", last.c_str());
            return LF("raidcd.tip_ready_used_fmt", use.count, last.c_str());
    }
}

}  // namespace cooldown_icons
