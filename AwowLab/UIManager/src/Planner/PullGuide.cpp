#include "Planner/PullGuide.h"
#include "Core/LocalizationManager.h"
#include "Core/PhaseResolver.h"
#include "Core/PhaseSettings.h"
#include "Core/Plan/NewPlan.h"
#include "Core/Progress/EncounterNorms.h"
#include "Core/SpellNameDatabase.h"
#include "Core/Utils/FileNameUtils.h"
#include "Database/Encounter/BossAbilityRoles.h"
#include "Database/Encounter/BossSpellList.h"
#include "Core/StringInterner.h"
#include "Database/EventTypes.h"
#include "Planner/BossBook.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <unordered_set>
#include <utility>

namespace planner {

namespace {

using fight_plan::PullInfo;

// The rules somebody made for the replay's phases
std::vector<PullInfo::Stage> ownStages(const ExtractedData& pull, uint32_t encounter, double seconds) {
    const auto* rules = PhaseSettings::instance().rulesFor(encounter);
    if (!rules || rules->empty()) return {};
    phase::RuleInputs inputs;
    inputs.pullEnd_ms = static_cast<int32_t>(std::lround(seconds * 1000));
    inputs.firstCastTime = [&](uint32_t spell) {
        std::optional<int32_t> first;
        for (const SpellCastEvent& cast : pull.spellCastEvents) {
            if (cast.spell_id != spell || cast.cancelled) continue;
            const int32_t at = cast.start_timestamp_ms > 0 ? cast.start_timestamp_ms : cast.end_timestamp_ms;
            if (!first || at < *first) first = at;
        }
        return first;
    };
    inputs.firstEmoteTime = [&](std::string_view text) -> std::optional<int32_t> {
        const auto emote = std::ranges::find(pull.emoteEvents, text, &EmoteEvent::text);
        return emote == pull.emoteEvents.end() ? std::nullopt : std::optional(emote->timestamp_ms);
    };
    std::vector<PullInfo::Stage> stages;
    for (const phase::ResolvedPhase& one : phase::resolvePhases(*rules, inputs)) stages.push_back({one.start_ms / 1000.0, one.label, 0});
    return stages;
}

// How the progress report tells them apart
void addSigns(const std::filesystem::path& data, uint32_t encounter, uint16_t difficulty, const BossBook& book, PullInfo& info) {
    progress::EncounterNorms norms;
    norms.load(awow::files::utf8FromPath(data / "encounter_norms.json"));
    const progress::EncounterNorm* norm = norms.find(encounter, difficulty);
    if (!norm || norm->phases.empty()) return;
    const auto stageOf = [&](int phase) {
        const auto known = norm->stages.find(phase);
        const progress::EncounterNorm::Stage stage = known == norm->stages.end() ? progress::EncounterNorm::Stage{phase, false} : known->second;
        PullInfo::Stage made;
        made.name = LF(stage.intermission ? "progress.intermission" : "planner.stage_fmt", stage.number);
        made.phase = stage.number + (stage.intermission ? 0.5 : 0.0);
        const auto called = std::ranges::find(book.stages, made.phase, &BossBook::Stage::phase);
        if (called != book.stages.end() && !called->name.empty()) made.name = called->name;
        return made;
    };
    info.first = stageOf(1);
    for (const progress::PhaseStart& start : norm->phases) {
        using On = PullInfo::Sign::On;
        On on = On::Cast;
        switch (start.on) {
            case progress::MarkKind::CastStart: on = On::CastStart; break;
            case progress::MarkKind::Cast: break;
            case progress::MarkKind::Gained: on = On::Gained; break;
            case progress::MarkKind::Lost: on = On::Lost; break;
        }
        info.signs.push_back({on, start.spellId, start.shiftMs / 1000.0, start.firstOnly, stageOf(start.phase)});
    }
}

// The abilities each stage of the Boss Previews has for itself
void addChapters(const BossBook& book, PullInfo& info) {
    for (const BossBook::Stage& stage : book.stages) {
        if (stage.phase <= 0) continue;
        PullInfo::Chapter chapter{stage.name, stage.phase, {}};
        for (const BossBook::Entry& entry : stage.entries) {
            const bool shared = std::ranges::any_of(book.stages, [&](const BossBook::Stage& other) {
                return &other != &stage && std::ranges::any_of(other.entries, [&](const BossBook::Entry& e) { return e.ability.name == entry.ability.name; });
            });
            if (!shared) chapter.only.insert(entry.ability.name);
        }
        info.chapters.push_back(std::move(chapter));
    }
}

}  // namespace

PullInfo guideTo(const std::filesystem::path& data, const ExtractedData& pull, uint32_t encounter, uint16_t difficulty, double seconds, std::string boss,
                 const spell_facts::Store& facts) {
    PullInfo info;
    info.encounter = encounter;
    info.boss = std::move(boss);
    info.difficulty = difficulty;
    info.seconds = seconds;
    const auto raid = std::ranges::find(fight_plan::raidBosses(), encounter, &fight_plan::RaidBoss::encounter);
    if (raid != fight_plan::raidBosses().end()) {
        info.npc = raid->npc;
        info.middle = fight_plan::Spot{raid->middleX, raid->middleY};
    }

    std::unordered_set<uint32_t> spells;
    const std::unordered_set<std::string_view> hostile = pull.hostileActorGuids();
    for (const SpellCastEvent& cast : pull.spellCastEvents) {
        if (hostile.contains(cast.actor_guid)) spells.insert(cast.spell_id);
    }
    for (const AuraEvent& aura : pull.auraEvents) {
        if (!aura.source_guid.starts_with("Player-")) spells.insert(aura.spell_id);
    }
    // What a cast does when it lands often is a spell of its own
    for (const CombatEvent& hit : pull.combatEvents) {
        if (hostile.contains(guidInterner().lookup(hit.source_guid_id))) spells.insert(hit.spell_id);
    }
    SpellNameDatabase::instance().loadSpellIds(spells);

    const auto hints = std::make_shared<boss_roles::JournalHints>();
    for (const std::string& file : boss_spells::hintFiles(awow::files::utf8FromPath(data))) {
        for (const auto& [spell, hint] : boss_roles::loadJournalHints(file)) hints->emplace(spell, hint);
    }
    info.ability = [hints, difficulty, &pull, &facts](uint32_t spell) {
        const SpellNameDatabase& names = SpellNameDatabase::instance();
        std::string name;
        if (names.hasSpellName(spell)) name = names.getSpellName(spell);
        else if (const auto known = pull.spellNameMap.find(spell); known != pull.spellNameMap.end()) name = known->second;
        const auto hint = hints->find(spell);
        return fight_plan::abilityFrom(spell, std::move(name), facts.find(spell), hint == hints->end() ? nullptr : &hint->second, difficulty);
    };
    info.soak = [hints](uint32_t spell) {
        const auto hint = hints->find(spell);
        if (hint == hints->end()) return PullInfo::Soak::Unknown;
        if (hint->second.role == boss_roles::BossRole::Soak) return PullInfo::Soak::Yes;
        return hint->second.role != boss_roles::BossRole::None || hint->second.other ? PullInfo::Soak::No : PullInfo::Soak::Unknown;
    };

    info.set = ownStages(pull, encounter, seconds);
    const BossBook book = BossBook::read(data, encounter, difficulty, facts);
    addSigns(data, encounter, difficulty, book, info);
    addChapters(book, info);
    return info;
}

}  // namespace planner
