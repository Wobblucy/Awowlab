#pragma once

#include "AnnotationLooks.h"
#include "AutoAnnotationTypes.h"
#include "Encounter/BossSpellList.h"

namespace map_notes {

// Small enough to mark a unit without reading as an area someone measured
inline constexpr float kMarkerYards = 4.0f;
inline constexpr float kRaidMarkerYards = 10.0f;
inline constexpr int32_t kMarkerMs = 4000;

// The rule a listed spell starts as when it is ticked. The pull decides the
// event where it shows the spell, the game data where it doesn't: an aura is
// drawn on whoever has it while it lasts, a hit on whom it hits, and what
// reaches the whole raid on its caster.
inline AutoAnnotationTrigger ruleForSpell(const boss_spells::BossSpell& spell) {
    using boss_spells::SpellKind;
    AutoAnnotationTrigger rule;
    rule.category = TriggerCategory::Spell;
    rule.spell_id = spell.spellId;
    rule.creature_name = spell.caster;
    rule.shape = AnnotationShape::Circle;
    rule.dimensions = {kMarkerYards, 0.5f, 0.0f, 0.0f};
    rule.durationType = AnnotationDuration::Timed;
    rule.durationMs = kMarkerMs;

    const bool seen = spell.seen();
    if (seen ? spell.debuff : spell.kind == SpellKind::Debuff) {
        rule.timing = TriggerTiming::DuringDebuff;
        rule.anchor = TriggerAnchor::Target;
        rule.color = lookFill(Look::Spread);
    } else if (seen ? spell.buff && !spell.cast : spell.kind == SpellKind::Buff) {
        rule.timing = TriggerTiming::DuringBuff;
        rule.anchor = TriggerAnchor::Target;
        rule.color = lookFill(Look::Beam);
    } else {
        const bool raid = spell.wholeRaid || spell.kind == SpellKind::Raid;
        rule.timing = seen && !spell.cast ? TriggerTiming::OnDamage : TriggerTiming::OnCastSuccess;
        rule.anchor = raid || spell.kind == SpellKind::Script ? TriggerAnchor::Caster : TriggerAnchor::Target;
        rule.color = lookFill(raid ? Look::Pool : Look::Frontal);
        if (raid) rule.dimensions[0] = kRaidMarkerYards;
    }
    if (const auto look = lookOf(rule)) rule.look = lookId(*look);
    return rule;
}

}  // namespace map_notes
