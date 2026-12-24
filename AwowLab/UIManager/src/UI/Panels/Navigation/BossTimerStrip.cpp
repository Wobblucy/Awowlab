#include "UI/Panels/Navigation/BossTimerStrip.h"
#include "UI/BossTimerSettings.h"
#include "Playback/PlaybackController.h"
#include "Database/SpellCastDatabase.h"
#include "Color/ActorColorGenerator.h"
#include "Core/CurrentEncounter.h"
#include "Core/MobWeightSettings.h"
#include <algorithm>
#include <unordered_map>

BossTimerStrip::BossTimerStrip() = default;
BossTimerStrip::~BossTimerStrip() = default;

void BossTimerStrip::setHostileCreatureSpells(const std::vector<HostileCreatureSpells>&) {
    castsDirty_ = true;
    groupsDirty_ = true;
}

void BossTimerStrip::setDatabases(const SpellCastDatabase* spellCastDb, const AuraDatabase*, const CombatDatabase*,
                                  const ActorColorGenerator* colorGenerator) {
    spellCastDb_ = spellCastDb;
    colorGenerator_ = colorGenerator;
    castsDirty_ = true;
    groupsDirty_ = true;
}

const std::vector<BossTimerStrip::Cast>& BossTimerStrip::casts() {
    if (castsDirty_) collectCasts();
    return casts_;
}

const std::vector<EnemyCasts>& BossTimerStrip::enemies() {
    if (castsDirty_) collectCasts();
    return enemies_;
}

const std::vector<BossTimerEventGroup>& BossTimerStrip::groups() {
    if (castsDirty_) collectCasts();
    if (settings_ && settings_->groupingWindowMs != groupedWithin_) groupsDirty_ = true;
    if (groupsDirty_) groupShownCasts();
    return eventGroups_;
}

void BossTimerStrip::collectCasts() {
    castsDirty_ = false;
    groupsDirty_ = true;
    casts_.clear();
    enemies_.clear();
    names_.clear();
    minTime_ = playback_ ? playback_->getMinTime() : 0;
    if (!colorGenerator_ || !spellCastDb_) return;

    const auto& actorFlags = colorGenerator_->getActorFlags();
    const auto& encounter = CurrentEncounter::instance();
    struct Pending {
        int32_t ms;
        uint32_t spellId;
        uint32_t npcId;
        bool isBoss;
        size_t name;
    };
    std::vector<Pending> pending;
    std::unordered_map<uint32_t, size_t> enemyOf;
    std::unordered_map<uint32_t, std::unordered_map<uint32_t, int>> spellCounts;
    for (const auto& [guid, list] : spellCastDb_->getAllActorCasts()) {
        const auto flags = actorFlags.find(std::string_view(guid));
        if (flags == actorFlags.end()) continue;
        if (!flags->second.isHostile() && !flags->second.isNeutral()) continue;
        const uint32_t guidNpcId = MobWeightSettings::npcIdFromGuid(guid);
        const bool isBoss = encounter.isBossNpc(guidNpcId);
        const uint32_t npcId = encounter.creatureId(guidNpcId);   // choices are kept by creature
        const std::string_view actorName = colorGenerator_->getActorName(guid);
        const size_t name = names_.size();
        names_.emplace_back(actorName.empty() ? guid : std::string(actorName));
        for (const auto& cast : list) {
            if (cast.cancelled || cast.spell_id <= 1) continue;
            pending.push_back({cast.end_timestamp_ms, cast.spell_id, npcId, isBoss, name});
            ++spellCounts[npcId][cast.spell_id];
            auto [it, added] = enemyOf.try_emplace(npcId, enemies_.size());
            if (added) {
                EnemyCasts enemy;
                enemy.npcId = npcId;
                enemy.name = MobWeightSettings::nameWithoutSpawn(names_[name]);
                enemy.isBoss = isBoss;
                enemy.firstSeenMs = cast.end_timestamp_ms;
                enemies_.push_back(std::move(enemy));
            } else {
                enemies_[it->second].firstSeenMs = std::min(enemies_[it->second].firstSeenMs, cast.end_timestamp_ms);
            }
        }
    }
    std::stable_sort(pending.begin(), pending.end(), [](const Pending& a, const Pending& b) { return a.ms < b.ms; });
    casts_.reserve(pending.size());
    for (const Pending& p : pending) casts_.push_back({p.ms, p.spellId, p.npcId, p.isBoss, &names_[p.name]});

    for (EnemyCasts& enemy : enemies_) {
        for (const auto& [spellId, count] : spellCounts[enemy.npcId]) enemy.spells.push_back({spellId, count});
        std::sort(enemy.spells.begin(), enemy.spells.end(), [](const EnemyCasts::Spell& a, const EnemyCasts::Spell& b) {
            return a.casts != b.casts ? a.casts > b.casts : a.spellId < b.spellId;
        });
    }
    // Bosses first, each group in the order first seen
    std::stable_sort(enemies_.begin(), enemies_.end(), [](const EnemyCasts& a, const EnemyCasts& b) {
        if (a.isBoss != b.isBoss) return a.isBoss;
        return a.firstSeenMs < b.firstSeenMs;
    });
}

void BossTimerStrip::groupShownCasts() {
    groupsDirty_ = false;
    eventGroups_.clear();
    if (!settings_) return;
    groupedWithin_ = settings_->groupingWindowMs;
    const int32_t window = static_cast<int32_t>(settings_->groupingWindowMs);

    // Casts of one spell by one enemy within the window share a group
    std::unordered_map<uint64_t, size_t> open;
    for (const Cast& cast : casts_) {
        if (!settings_->casts.isShown(cast.npcId, cast.spellId, cast.isBoss)) continue;
        const uint64_t key = BossCastFilter::keyOf(cast.npcId, cast.spellId);
        const auto it = open.find(key);
        if (it != open.end() && cast.ms <= eventGroups_[it->second].timestamp_ms + window) {
            BossTimerEventGroup& group = eventGroups_[it->second];
            ++group.count;
            group.groupedTimestamps.push_back(cast.ms);
            continue;
        }
        BossTimerEventGroup group;
        group.timestamp_ms = cast.ms;
        group.spell_id = cast.spellId;
        group.npc_id = cast.npcId;
        group.source_name = *cast.sourceName;
        group.groupedTimestamps.push_back(cast.ms);
        open[key] = eventGroups_.size();
        eventGroups_.push_back(std::move(group));
    }
}
