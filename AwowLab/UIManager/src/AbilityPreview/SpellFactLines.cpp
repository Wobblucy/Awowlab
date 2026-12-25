#include "AbilityPreview/SpellFactLines.h"

#include "AwlUI/Components.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Text.h"
#include "AwlUI/Theme.h"
#include "Core/LocalizationManager.h"
#include "Core/SpellNameDatabase.h"
#include "Core/UnifiedSettings.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>

namespace spell_facts {

namespace {

namespace T = awlui::theme;

// A cap this high is the game's way of saying there is none
constexpr int kMostStacks = 60;
constexpr size_t kMostThen = 8;
constexpr float kLabelGap = 16.0f;

class Parts {
public:
    void add(const std::string& part) {
        if (!part.empty()) list_.push_back(part);
    }
    bool empty() const { return list_.empty(); }
    // Those that aren't in `other`
    Parts without(const Parts& other) const {
        Parts out;
        for (const std::string& part : list_) {
            if (std::find(other.list_.begin(), other.list_.end(), part) == other.list_.end()) out.add(part);
        }
        return out;
    }
    void append(const Parts& other) { list_.insert(list_.end(), other.list_.begin(), other.list_.end()); }
    std::string text() const {
        std::string out;
        for (const std::string& part : list_) out += (out.empty() ? "" : " \xC2\xB7 ") + part;
        return out;
    }

private:
    std::vector<std::string> list_;
};

// "8", "2.5"
std::string plain(float value) {
    char text[32];
    std::snprintf(text, sizeof(text), std::abs(value - std::round(value)) < 0.05f ? "%.0f" : "%.1f", value);
    return text;
}

std::string seconds(int32_t ms) { return plain(static_cast<float>(ms) / 1000.0f); }

std::string percent(float value) { return (value > 0.0f ? "+" : "") + plain(value) + "%"; }

std::string with(const char* key, const std::string& value) { return LF(key, value.c_str()); }

std::string dispelText(const Facts& facts) {
    if (facts.has(Flag::OnEnemies)) {
        if (facts.dispel == Dispel::Magic) return L("facts.purge");
        if (facts.dispel == Dispel::Enrage) return L("facts.soothe");
        return {};
    }
    switch (facts.dispel) {
        case Dispel::Magic: return L("facts.dispel_magic");
        case Dispel::Curse: return L("facts.dispel_curse");
        case Dispel::Disease: return L("facts.dispel_disease");
        case Dispel::Poison: return L("facts.dispel_poison");
        case Dispel::Enrage: return L("facts.soothe");
        case Dispel::Bleed: return L("facts.bleed");
        default: return {};
    }
}

std::string schoolText(uint8_t school) {
    constexpr const char* kKeys[] = {"facts.school_physical", "facts.school_holy", "facts.school_fire",
                                     "facts.school_nature", "facts.school_frost", "facts.school_shadow",
                                     "facts.school_arcane"};
    if (school == 106) return L("facts.school_cosmic");
    std::string text;
    int count = 0;
    for (size_t i = 0; i < std::size(kKeys); ++i) {
        if (!(school >> i & 1)) continue;
        if (count++) text += "/";
        text += L(kKeys[i]);
    }
    return count > 3 ? L("facts.school_chaos") : text;
}

Parts answers(const Spell& spell, const Facts& facts) {
    Parts out;
    if (facts.has(Flag::Interruptible) || spell.marked(Mark::Interruptible)) out.add(L("preview.mark_interrupt"));
    if (facts.has(Flag::RecastsAtOnce)) out.add(L("facts.recasts_at_once"));
    out.add(dispelText(facts));
    if (facts.has(Flag::Dodge)) out.add(L(facts.has(Flag::Parry) ? "facts.dodge_parry" : "facts.dodge"));
    else if (facts.has(Flag::Parry)) out.add(L("facts.parry"));
    if (facts.has(Flag::Block)) out.add(L("facts.block"));
    if (facts.has(Flag::Reflectable)) out.add(L("facts.reflect"));
    if (facts.has(Flag::ReflectProtects)) out.add(L("facts.reflect_protects"));
    if (facts.has(Flag::NeedsSight)) out.add(L("facts.needs_sight"));
    if (facts.has(Flag::ImmunityRemoves)) out.add(L("facts.immunity_removes"));
    if (facts.has(Flag::DispelsAllStacks)) out.add(L("facts.dispels_all"));
    if (facts.has(Flag::Area)) out.add(L("facts.area"));
    return out;
}

Parts does(const Facts& facts) {
    constexpr const char* kKeys[] = {
        "preview.fact_mind_control", "preview.fact_absorbs_healing", "preview.fact_stuns", "preview.fact_silences",
        "facts.pacifies", "facts.disorients", "facts.disarms", "preview.fact_roots", "preview.fact_fears",
        "preview.fact_slows", "preview.fact_knocks_back", "preview.fact_pulls_in", "facts.interrupts",
        "preview.fact_kills", "facts.shares_damage", "facts.charges", "facts.summons", "preview.fact_shields_caster"};
    static_assert(std::size(kKeys) == static_cast<size_t>(Effect::Count));
    Parts out;
    const auto share = [&out](const char* key, float value) {
        if (value > 0.0f) out.add(with(key, plain(value) + "%"));
    };
    share("facts.max_health_fmt", facts.maxHealthHit);
    share("facts.max_health_tick_fmt", facts.maxHealthTick);
    for (size_t i = 0; i < std::size(kKeys); ++i) {
        if (!facts.does(static_cast<Effect>(i))) continue;
        if (static_cast<Effect>(i) == Effect::Slows && facts.slow < 0.0f) share("facts.slows_fmt", -facts.slow);
        else out.add(L(kKeys[i]));
    }
    const auto change = [&out](const char* key, float value) {
        if (value != 0.0f) out.add(with(key, percent(value)));
    };
    change("facts.player_taken_fmt", facts.playerTaken);
    change("facts.player_dealt_fmt", facts.playerDealt);
    change("facts.player_healed_fmt", facts.playerHealed);
    change("facts.player_healing_fmt", facts.playerHealing);
    change("facts.player_haste_fmt", facts.playerHaste);
    change("facts.player_health_fmt", facts.playerHealth);
    change("facts.enemy_taken_fmt", facts.enemyTaken);
    change("facts.enemy_dealt_fmt", facts.enemyDealt);
    change("facts.enemy_haste_fmt", facts.enemyHaste);
    share("facts.self_heal_fmt", facts.selfHeal);
    return out;
}

Parts limits(const Facts& facts) {
    constexpr std::pair<Flag, const char*> kKeys[] = {
        {Flag::UnbreakableChannel, "facts.unbreakable_channel"},
        {Flag::IgnoresImmunity, "facts.ignores_immunity"},
        {Flag::IgnoresReductions, "facts.ignores_reductions"},
        {Flag::IgnoresAbsorbs, "facts.ignores_absorbs"},
        {Flag::IgnoresCasterDebuffs, "facts.ignores_caster_debuffs"},
        {Flag::IgnoresFeign, "facts.ignores_feign"},
        {Flag::IgnoresSight, "facts.ignores_sight"},
        {Flag::StaysThroughDeath, "facts.through_death"},
        {Flag::CannotSteal, "facts.cannot_steal"},
        {Flag::PlayersOnly, "facts.players_only"},
        {Flag::CasterLocked, "facts.caster_locked"},
        {Flag::CasterImmune, "facts.caster_immune"},
        {Flag::CasterUninterruptible, "facts.caster_uninterruptible"},
        {Flag::CountsAsTick, "facts.counts_as_tick"},
        {Flag::NoIcon, "facts.no_icon"},
        {Flag::BossAura, "facts.boss_aura"},
        {Flag::Private, "facts.private"},
        {Flag::NotLogged, "facts.not_logged"},
    };
    Parts out;
    for (const auto& [flag, key] : kKeys) {
        if (facts.has(flag)) out.add(L(key));
    }
    return out;
}

Parts numbers(const Facts& facts) {
    Parts out;
    out.add(schoolText(facts.school));
    if (facts.castMs > 0) out.add(with("facts.cast_fmt", seconds(facts.castMs)));
    if (facts.has(Flag::Channel)) out.add(L("facts.channel"));
    if (facts.delayMs > 0) out.add(with("facts.delay_fmt", seconds(facts.delayMs)));
    if (facts.speed > 0.0f) out.add(with("facts.speed_fmt", plain(facts.speed)));
    if (facts.durationMs > 0) out.add(with("facts.lasts_fmt", seconds(facts.durationMs)));
    if (facts.tickMs > 0) {
        out.add(with(facts.has(Flag::TicksAtOnce) ? "facts.ticks_at_once_fmt" : "facts.ticks_fmt", seconds(facts.tickMs)));
    }
    if (facts.stacks > 1 && facts.stacks <= kMostStacks) out.add(LF("facts.stacks_fmt", facts.stacks));
    if (facts.has(Flag::SeparateStacks)) out.add(L("facts.separate_stacks"));
    if (facts.radius > 0.0f) out.add(with("facts.radius_fmt", plain(facts.radius)));
    if (facts.cone > 0.0f) out.add(with("facts.cone_fmt", plain(facts.cone)));
    if (facts.width > 0.0f) out.add(with("facts.width_fmt", plain(facts.width)));
    if (facts.targets == 1) out.add(L("facts.one_target"));
    if (facts.targets > 1) out.add(LF("facts.targets_fmt", facts.targets));
    if (facts.jumps > 1) out.add(LF("facts.jumps_fmt", facts.jumps));
    if (facts.range > 0.0f) out.add(with("facts.range_fmt", plain(facts.range)));
    return out;
}

std::string nameOf(uint32_t spellId) {
    const char* name = SPELL_NAME(spellId);
    return name && name[0] ? name : std::to_string(spellId);
}

struct Sections {
    Parts answers, does, limits, numbers;
};

Sections sectionsOf(const Spell& spell, const Facts& facts) {
    return {spell_facts::answers(spell, facts), spell_facts::does(facts), limits(facts), numbers(facts)};
}

// What a difficulty has that the rest don't, difficulties that say the same together
void addDifferences(std::vector<Line>& out, const Spell& spell, const std::string& before) {
    constexpr std::pair<int, const char*> kNames[] = {
        {17, "common.lfr"}, {14, "difficulty.normal"}, {15, "difficulty.heroic"}, {16, "difficulty.mythic"},
        {1, "difficulty.normal"}, {2, "difficulty.heroic"}, {23, "difficulty.mythic"}, {8, "common.mythic_plus"}};
    const Sections base = sectionsOf(spell, spell.base);
    std::vector<Line> found;
    for (const auto& [id, key] : kNames) {
        const auto row = std::find_if(spell.byDifficulty.begin(), spell.byDifficulty.end(),
                                      [id](const auto& entry) { return entry.first == id; });
        if (row == spell.byDifficulty.end()) continue;
        const Sections here = sectionsOf(spell, row->second);
        Parts news = here.answers.without(base.answers);
        news.append(here.does.without(base.does));
        news.append(here.limits.without(base.limits));
        news.append(here.numbers.without(base.numbers));
        if (news.empty()) continue;
        const std::string text = before + news.text();
        const auto same = std::find_if(found.begin(), found.end(), [&](const Line& line) { return line.text == text; });
        if (same != found.end()) same->label += std::string(", ") + L(key);
        else found.push_back({LineKind::Difficulty, L(key), text});
    }
    out.insert(out.end(), found.begin(), found.end());
}

}  // namespace

std::string aimText(const Aims& aims) {
    Parts out;
    if (aims.tank) out.add(L("preview.aim_tank"));
    if (aims.players == 1) out.add(L("preview.aim_one"));
    if (aims.players > 1) out.add(LF("preview.aim_some_fmt", aims.players));
    if (aims.everyone) out.add(L("preview.aim_everyone"));
    if (aims.within > 0.0f) out.add(with("preview.aim_within_fmt", plain(aims.within)));
    if (aims.cone > 0.0f) out.add(with("preview.aim_cone_fmt", plain(aims.cone)));
    if (aims.line > 0.0f) out.add(with("preview.aim_line_fmt", plain(aims.line)));
    return out.text();
}

std::vector<Line> lines(const Store& facts, uint32_t spellId) {
    // Names are read for the ids a pull has; the preview has no pull. Once: a
    // language change reads them again by itself.
    static bool named = false;
    if (!named) {
        named = true;
        SpellNameDatabase::instance().loadSpellIds(facts.followUps());
    }

    std::vector<Line> out;
    const Spell* spell = facts.find(spellId);
    if (!spell) return out;
    const auto add = [&out](LineKind kind, const char* label, const Parts& parts) {
        if (!parts.empty()) out.push_back({kind, L(label), parts.text()});
    };
    const Sections own = sectionsOf(*spell, spell->base);
    add(LineKind::Answer, "facts.label_answers", own.answers);
    add(LineKind::Does, "facts.label_does", own.does);
    add(LineKind::Limit, "facts.label_limits", own.limits);
    add(LineKind::Number, "facts.label_numbers", own.numbers);
    addDifferences(out, *spell, {});

    // What it sets off, where that has something to say of its own
    size_t shown = 0;
    for (uint32_t id : spell->then) {
        const Spell* next = facts.find(id);
        if (!next || shown >= kMostThen) continue;
        const Sections after = sectionsOf(*next, next->base);
        if (after.answers.empty() && after.does.empty() && after.limits.empty()) continue;
        Parts parts = after.answers;
        parts.append(after.does);
        parts.append(after.limits);
        parts.append(after.numbers);
        const std::string name = nameOf(id) + ": ";
        const std::string text = name + parts.text();
        // Several of a cast's helper spells can say the same, one for each side
        if (std::any_of(out.begin(), out.end(), [&](const Line& line) { return line.text == text; })) continue;
        out.push_back({LineKind::Then, L("facts.label_then"), text});
        addDifferences(out, *next, name);
        ++shown;
    }
    return out;
}

void drawLines(const std::vector<Line>& lines) {
    using awlui::TextRole;
    float width = 0.0f;
    for (const Line& line : lines) width = std::max(width, awlui::TextWidth(TextRole::Body, line.label.c_str()));
    width += kLabelGap * awlui::Scale();
    for (const Line& line : lines) {
        awlui::TextIn(TextRole::Body, T::TextMuted, line.label.c_str());
        awlui::SameLineAt(width);
        awlui::TextIn(TextRole::Body, line.kind == LineKind::Answer ? T::Success : T::TextPrimary, line.text.c_str(), true);
    }
}

bool advancedShown() { return SettingsCache::instance().get().advancedSpellDetails; }

void setAdvancedShown(bool shown) {
    auto& cache = SettingsCache::instance();
    if (cache.get().advancedSpellDetails == shown) return;
    cache.get().advancedSpellDetails = shown;
    cache.markDirty();
}

}  // namespace spell_facts
