// UIMeterPanel_Views.cpp
// Each view's figures: when they go stale, the window they cover, and the
// query behind each one. The ledger (UIMeterPanel_Ledger.cpp) draws them.

#include "UI/Panels/Combat/UIMeterPanel.h"
#include "AwlUI/Layout.h"
#include "Color/ActorColorGenerator.h"
#include "Core/UIUtils.h"
#include "DeathDatabase.h"
#include <algorithm>
#include <cstdio>

namespace {

// Playback moving further than this between frames counts as a scrub
// and forces the cached stats to refresh straight away
constexpr uint32_t SCRUB_JUMP_MS = 500;

int64_t sumEffectiveAmount(const std::vector<ActorCombatStats>& stats) {
    int64_t total = 0;
    for (const auto& s : stats) {
        total += s.effective_amount;
    }
    return total;
}

// The rows are cut after the enemies are taken out. Cut before, a pull with
// many adds leaves players off the meter.
constexpr size_t kEverybody = SIZE_MAX;

} // namespace


bool UIMeterPanel::statsCacheStale(MeterViewType view, uint32_t currentTime_ms) const {
    uint32_t now_ms = static_cast<uint32_t>(awlui::Now() * 1000.0);
    bool timeScrubbed = (currentTime_ms > lastPlaybackTime_ms_ + SCRUB_JUMP_MS) ||
                        (lastPlaybackTime_ms_ > currentTime_ms + SCRUB_JUMP_MS);
    bool filterChanged = (filterStartTime_ms_ != cachedFilterStartTime_ms_)
                      || (filterEndTime_ms_ != cachedFilterEndTime_ms_);
    return figuresDropped_
        || cachedViewType_ != view
        || timeScrubbed
        || config_.time_mode != cachedTimeMode_
        || filterChanged
        || (now_ms - lastRefreshTime_ms_ >= REFRESH_INTERVAL_MS);
}

ui::TimeWindow UIMeterPanel::queryWindow(uint32_t currentTime_ms, int32_t dbMin_ms, int32_t dbMax_ms) const {
    // The segment/phase filter overrides the database's own bounds when set
    int32_t start = (filterStartTime_ms_ > 0) ? filterStartTime_ms_ : dbMin_ms;
    int32_t end = (filterEndTime_ms_ > 0) ? filterEndTime_ms_ : dbMax_ms;
    bool useFullEncounter = (config_.time_mode == MeterTimeMode::FullEncounter);
    return ui::calculateTimeWindow(currentTime_ms, static_cast<uint32_t>(start),
                                   static_cast<uint32_t>(end), useFullEncounter);
}

ui::TimeWindow UIMeterPanel::beginStatsRefresh(uint32_t currentTime_ms, int32_t dbMin_ms, int32_t dbMax_ms) {
    cachedFilterStartTime_ms_ = filterStartTime_ms_;
    cachedFilterEndTime_ms_ = filterEndTime_ms_;
    return queryWindow(currentTime_ms, dbMin_ms, dbMax_ms);
}

void UIMeterPanel::finishStatsRefresh(MeterViewType view, const ui::TimeWindow& window, uint32_t currentTime_ms) {
    cachedDuration_ms_ = window.duration_ms;
    cachedWindowStart_ms_ = window.startTime;
    cachedWindowEnd_ms_ = window.endTime;
    figuresDropped_ = false;
    cachedViewType_ = view;
    cachedTimeMode_ = config_.time_mode;

    lastRefreshTime_ms_ = static_cast<uint32_t>(awlui::Now() * 1000.0);
    lastPlaybackTime_ms_ = currentTime_ms;
}

namespace {

bool isCombatView(MeterViewType view) {
    switch (view) {
        case MeterViewType::DamageDealt:
        case MeterViewType::HealingDone:
        case MeterViewType::DamageTaken:
        case MeterViewType::DamageTakenByAbility:
        case MeterViewType::DamageTakenBy:
        case MeterViewType::Overhealing:
        case MeterViewType::HealingTaken:
        case MeterViewType::FriendlyFire:
        case MeterViewType::EnemyDamage:
        case MeterViewType::EnemyHealing:
            return true;
        default:
            return false;
    }
}

}  // namespace

bool UIMeterPanel::refreshCombatStats(MeterViewType view, const CombatDatabase* combatDb,
                                      const std::shared_ptr<ActorColorGenerator>& colorGen,
                                      uint32_t currentTime_ms) {
    if (!combatDb || combatDb->empty() || !isCombatView(view)) return false;
    if (view == MeterViewType::DamageTakenBy && selectedTargetGuid_.empty()) return false;
    if (!statsCacheStale(view, currentTime_ms)) return false;

    ui::TimeWindow window = beginStatsRefresh(currentTime_ms,
        combatDb->getMinTimestamp(), combatDb->getMaxTimestamp());

    switch (view) {
        case MeterViewType::DamageDealt:
        case MeterViewType::HealingDone: {
            spellGroupSettings_.loadFromSettings();
            const auto& blacklist = spellGroupSettings_.getBlacklistedSpells();
            const std::unordered_set<uint32_t>* blacklistPtr = blacklist.empty() ? nullptr : &blacklist;
            const CombatMetricType metric = view == MeterViewType::HealingDone ? CombatMetricType::HealingDone
                                                                               : CombatMetricType::DamageDealt;
            cachedCombatStats_ = combatDb->getRankedByActorWithPets(
                metric, window.startTime, window.endTime, kEverybody, false, blacklistPtr);
            cachedCombatStats_ = ui::filterFriendlyActors(std::move(cachedCombatStats_), colorGen, 40);
            break;
        }
        case MeterViewType::DamageTaken:
        case MeterViewType::DamageTakenByAbility: {
            // The by-spell view needs each player's source abilities
            const bool bySpell = view == MeterViewType::DamageTakenByAbility;
            cachedCombatStats_ = combatDb->getRankedByDamageTakenWithPets(
                window.startTime, window.endTime, kEverybody, bySpell);
            // Friendly players only. A pet's damage taken is its own, not
            // the player's, so it is not merged into the owner.
            cachedCombatStats_ = ui::filterFriendlyActors(std::move(cachedCombatStats_), colorGen, 40);
            cachedSpellsTaken_.clear();
            if (bySpell) {
                std::unordered_map<uint32_t, size_t> at;
                for (const auto& actor : cachedCombatStats_) {
                    for (const auto& spell : actor.spell_breakdown) {
                        auto [it, added] = at.try_emplace(spell.spell_id, cachedSpellsTaken_.size());
                        if (added) cachedSpellsTaken_.push_back({spell.spell_id, 0, 0});
                        cachedSpellsTaken_[it->second].amount += spell.effective_amount;
                        cachedSpellsTaken_[it->second].hits += spell.hit_count;
                    }
                }
                std::sort(cachedSpellsTaken_.begin(), cachedSpellsTaken_.end(),
                          [](const SpellTaken& a, const SpellTaken& b) { return a.amount > b.amount; });
            }
            break;
        }
        case MeterViewType::DamageTakenBy:
            cachedCombatStats_ = combatDb->getDamageDoneToTargetGroup(
                selectedTargetGuid_, selectedTargetNpcId_, window.startTime, window.endTime, kEverybody);
            break;
        case MeterViewType::Overhealing: {
            // effective_amount holds the overheal for this query
            cachedCombatStats_ = combatDb->getRankedByOverhealing(window.startTime, window.endTime, kEverybody);
            cachedCombatStats_ = ui::filterFriendlyActors(std::move(cachedCombatStats_), colorGen, 40);
            // What each healer cast in all, for the share that was wasted
            cachedRawHealing_.clear();
            for (const auto& healer : combatDb->getRankedByActorWithPets(
                     CombatMetricType::HealingDone, window.startTime, window.endTime, kEverybody, false)) {
                cachedRawHealing_[healer.actor_guid] = healer.total_amount;
            }
            break;
        }
        case MeterViewType::HealingTaken:
            cachedCombatStats_ = combatDb->getRankedByHealingTaken(window.startTime, window.endTime, kEverybody);
            cachedCombatStats_ = ui::filterFriendlyActors(std::move(cachedCombatStats_), colorGen, 40);
            break;
        case MeterViewType::FriendlyFire:
            cachedCombatStats_ = combatDb->getRankedByFriendlyFire(window.startTime, window.endTime, kEverybody);
            break;
        case MeterViewType::EnemyDamage:
            cachedCombatStats_ = combatDb->getRankedByEnemyDamage(window.startTime, window.endTime, 40);
            break;
        case MeterViewType::EnemyHealing:
            cachedCombatStats_ = combatDb->getRankedByEnemyHealing(window.startTime, window.endTime, 40);
            break;
        default:
            break;
    }
    cachedGrandTotal_ = sumEffectiveAmount(cachedCombatStats_);
    finishStatsRefresh(view, window, currentTime_ms);
    return true;
}

bool UIMeterPanel::refreshEnemyTypes(const CombatDatabase* combatDb,
                                     const std::shared_ptr<ActorColorGenerator>& colorGen,
                                     uint32_t currentTime_ms) {
    if (!combatDb || combatDb->empty()) return false;
    if (!statsCacheStale(MeterViewType::DamageTakenBy, currentTime_ms)) return false;
    ui::TimeWindow window = beginStatsRefresh(currentTime_ms,
        combatDb->getMinTimestamp(), combatDb->getMaxTimestamp());

    // Every enemy that took damage, one row per enemy type (npc id), with
    // the spawn that took the most standing for the type
    cachedEnemyTypes_.clear();
    std::unordered_map<uint32_t, size_t> byNpc;
    for (const auto& taken : combatDb->getRankedByDamageTakenWithPets(window.startTime, window.endTime, kEverybody)) {
        if (taken.actor_guid.starts_with("Player-") || ui::isActorFriendly(taken.actor_guid, colorGen)) continue;
        const uint32_t npcId = MobWeightSettings::npcIdFromGuid(taken.actor_guid);
        size_t index = cachedEnemyTypes_.size();
        if (npcId != 0) {
            auto [it, added] = byNpc.try_emplace(npcId, index);
            if (!added) index = it->second;
        }
        if (index == cachedEnemyTypes_.size()) cachedEnemyTypes_.push_back({taken.actor_guid, npcId, 0, 0});
        cachedEnemyTypes_[index].amount += taken.effective_amount;
        cachedEnemyTypes_[index].spawns += 1;
    }
    std::sort(cachedEnemyTypes_.begin(), cachedEnemyTypes_.end(),
              [](const EnemyType& a, const EnemyType& b) { return a.amount > b.amount; });
    cachedGrandTotal_ = 0;
    for (const auto& type : cachedEnemyTypes_) cachedGrandTotal_ += type.amount;
    // The players' cache would read as this view's once a target is picked
    cachedCombatStats_.clear();
    finishStatsRefresh(MeterViewType::DamageTakenBy, window, currentTime_ms);
    return true;
}

bool UIMeterPanel::refreshDispelStats(MeterViewType view, const DispelDatabase* dispelDb, uint32_t currentTime_ms) {
    if (!dispelDb || dispelDb->empty()) return false;
    if (!statsCacheStale(view, currentTime_ms)) return false;
    ui::TimeWindow window = beginStatsRefresh(currentTime_ms,
        dispelDb->getMinTimestamp(), dispelDb->getMaxTimestamp());
    const auto filter = view == MeterViewType::Interrupts ? DispelDatabase::FilterType::InterruptsOnly
                                                          : DispelDatabase::FilterType::DispelsOnly;
    cachedDispelStats_ = dispelDb->getRankedByActor(window.startTime, window.endTime, 40, true, filter);
    cachedDispelTotal_ = 0;
    for (const auto& s : cachedDispelStats_) {
        cachedDispelTotal_ += s.total_count;
    }
    finishStatsRefresh(view, window, currentTime_ms);
    return true;
}

bool UIMeterPanel::refreshCCBreakStats(const AuraDatabase* auraDb, uint32_t currentTime_ms) {
    if (!auraDb || !auraDb->hasCCBreaks()) return false;
    if (!statsCacheStale(MeterViewType::CCBreaks, currentTime_ms)) return false;
    ui::TimeWindow window = beginStatsRefresh(currentTime_ms,
        auraDb->getMinTimestamp(), auraDb->getMaxTimestamp());
    cachedCCBreakStats_ = auraDb->getRankedByCCBreaks(window.startTime, window.endTime, 40);
    cachedCCBreakTotal_ = 0;
    for (const auto& s : cachedCCBreakStats_) {
        cachedCCBreakTotal_ += s.break_count;
    }
    finishStatsRefresh(MeterViewType::CCBreaks, window, currentTime_ms);
    return true;
}

bool UIMeterPanel::refreshDeathStats(const DeathDatabase* deathDb, uint32_t currentTime_ms) {
    if (!deathDb) return false;
    if (!statsCacheStale(MeterViewType::Deaths, currentTime_ms)) return false;
    ui::TimeWindow window = beginStatsRefresh(currentTime_ms,
        deathDb->getMinTimestamp(), deathDb->getMaxTimestamp());
    cachedDeathActorGuids_.clear();
    cachedDeathTimes_.clear();
    for (const auto* death : deathDb->getPlayerDeathsInRange(window.startTime, window.endTime)) {
        cachedDeathActorGuids_.push_back(death->actor_guid);
        cachedDeathTimes_.push_back(death->timestamp_ms);
    }
    cachedDeathTotal_ = static_cast<uint32_t>(cachedDeathActorGuids_.size());
    finishStatsRefresh(MeterViewType::Deaths, window, currentTime_ms);
    return true;
}

bool UIMeterPanel::refreshAvoidanceStats(const AvoidanceDatabase* avoidanceDb,
                                         const std::shared_ptr<ActorColorGenerator>& colorGen,
                                         uint32_t currentTime_ms) {
    if (!avoidanceDb || avoidanceDb->empty()) return false;
    if (!statsCacheStale(MeterViewType::Avoidance, currentTime_ms)) return false;
    ui::TimeWindow window = beginStatsRefresh(currentTime_ms,
        avoidanceDb->getMinTimestamp(), avoidanceDb->getMaxTimestamp());
    // Players only: enemies and friendly NPCs dodge too
    cachedAvoidanceStats_ = ui::keepFriendlyPlayers(
        avoidanceDb->getRankedByTarget(window.startTime, window.endTime, kEverybody, true), colorGen, 40);
    cachedAvoidanceTotal_ = 0;
    cachedAvoidanceAmount_ = 0;
    for (const auto& s : cachedAvoidanceStats_) {
        cachedAvoidanceTotal_ += s.total_count;
        cachedAvoidanceAmount_ += s.total_amount;
    }
    finishStatsRefresh(MeterViewType::Avoidance, window, currentTime_ms);
    return true;
}

bool UIMeterPanel::refreshAbsorbStats(const AbsorbDatabase* absorbDb, uint32_t currentTime_ms) {
    if (!absorbDb || absorbDb->empty()) return false;
    if (!statsCacheStale(MeterViewType::Absorbs, currentTime_ms)) return false;
    ui::TimeWindow window = beginStatsRefresh(currentTime_ms,
        absorbDb->getMinTimestamp(), absorbDb->getMaxTimestamp());
    cachedAbsorbStats_ = absorbDb->getRankedByAbsorber(window.startTime, window.endTime, 40, true);
    cachedAbsorbTotal_ = 0;
    for (const auto& s : cachedAbsorbStats_) {
        cachedAbsorbTotal_ += s.total_absorbed;
    }
    finishStatsRefresh(MeterViewType::Absorbs, window, currentTime_ms);
    return true;
}
