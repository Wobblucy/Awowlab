#include "Encounter/BossAbilityRoles.h"

#include "EventTypes.h"
#include "Core/StringInterner.h"

#include <rapidjson/document.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <sstream>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace boss_roles {

namespace {

// Hits closer than this to the first of them are one occasion
constexpr int32_t kBurstMs = 500;
// A debuff that goes on several players this close together went out at once
constexpr int32_t kSpreadWindowMs = 300;
constexpr int32_t kSpreadLastsMs = 2000;
// A soak's players all stand this close to where they meet
constexpr float kSoakReach = 12.0f;
// A frontal's players all stand this far either side of the caster's facing
constexpr float kFrontalHalfAngle = 60.0f;
// Ticks on players with no aura of the spell on them: something on the ground
constexpr int kPoolTicks = 5;
constexpr int32_t kPoolGapMs = 3000;
// A position this far from the time asked about is too old to use
constexpr int32_t kPositionReachMs = 1500;
// Each role needs at least this many occasions, and at least this share of
// all of them: an ability that only now and then looks like a soak isn't one
constexpr int kMinOccasions = 2;
constexpr int kMinShareDivisor = 3;

bool enoughOf(int matched, int occasions) {
    return matched >= kMinOccasions && matched * kMinShareDivisor >= occasions;
}

constexpr float kPi = 3.14159265f;

struct Sample {
    int32_t t = 0;
    float x = 0.0f;
    float y = 0.0f;
    uint16_t facing = 0;
};
using Tracks = std::unordered_map<std::string_view, std::vector<Sample>>;

bool positionAt(const Tracks& tracks, std::string_view guid, int32_t t, Sample* out) {
    const auto it = tracks.find(guid);
    if (it == tracks.end() || it->second.empty()) return false;
    const std::vector<Sample>& samples = it->second;
    const auto after = std::lower_bound(samples.begin(), samples.end(), t,
                                        [](const Sample& s, int32_t at) { return s.t < at; });
    const Sample* best = nullptr;
    if (after != samples.end()) best = &*after;
    if (after != samples.begin()) {
        const Sample& before = *(after - 1);
        if (!best || t - before.t <= best->t - t) best = &before;
    }
    if (!best || std::abs(best->t - t) > kPositionReachMs) return false;
    *out = *best;
    return true;
}

struct Hit {
    int32_t t = 0;
    std::string_view target;
    std::string_view source;
    bool periodic = false;
};

struct Applied {
    int32_t t = 0;
    std::string_view target;
    int32_t lastsMs = -1;   // -1: never removed in the pull
};

struct Ability {
    uint32_t npcId = 0;
    uint32_t spellId = 0;
    std::string_view caster;   // a guid, for the name
    std::vector<Hit> hits;
    std::vector<Applied> applied;
    int32_t firstMs = INT32_MAX;
};

uint64_t keyOf(uint32_t npcId, uint32_t spellId) {
    return (static_cast<uint64_t>(npcId) << 32) | spellId;
}

int median(std::vector<int> values) {
    if (values.empty()) return 0;
    std::sort(values.begin(), values.end());
    return values[values.size() / 2];
}

float percentile90(std::vector<float> values) {
    if (values.empty()) return 0.0f;
    std::sort(values.begin(), values.end());
    const size_t at = std::min(values.size() - 1, static_cast<size_t>(std::ceil(0.9 * values.size())) - 1);
    return values[at];
}

// One occasion of an ability: its hits within kBurstMs of the first
struct Burst {
    int32_t t = 0;
    std::string_view source;
    std::vector<std::string_view> targets;   // each once
};

std::vector<Burst> burstsOf(const std::vector<Hit>& hits) {
    std::vector<Burst> bursts;
    for (const Hit& hit : hits) {
        if (hit.periodic) continue;
        if (bursts.empty() || hit.t - bursts.back().t > kBurstMs) {
            Burst burst;
            burst.t = hit.t;
            burst.source = hit.source;
            bursts.push_back(burst);
        }
        auto& targets = bursts.back().targets;
        if (std::find(targets.begin(), targets.end(), hit.target) == targets.end()) targets.push_back(hit.target);
    }
    return bursts;
}

// A debuff's spells on each player, as the times it was on them
using AuraSpans = std::unordered_map<uint64_t, std::vector<std::pair<int32_t, int32_t>>>;

uint64_t auraKey(uint32_t spellId, std::string_view target) {
    return std::hash<std::string_view>{}(target) * 1000003ull ^ spellId;
}

bool hadAura(const AuraSpans& spans, uint32_t spellId, std::string_view target, int32_t t) {
    const auto it = spans.find(auraKey(spellId, target));
    if (it == spans.end()) return false;
    for (const auto& [from, to] : it->second) {
        if (t >= from && t <= to) return true;
    }
    return false;
}

}  // namespace

bool isTankSpec(uint16_t specId) {
    switch (specId) {
        case 250:   // Blood
        case 581:   // Vengeance
        case 104:   // Guardian
        case 268:   // Brewmaster
        case 66:    // Protection paladin
        case 73:    // Protection warrior
            return true;
        default:
            return false;
    }
}

const BossAbility* PullRoles::find(uint32_t spellId) const {
    for (const BossAbility& ability : abilities) {
        if (ability.spellId == spellId) return &ability;
    }
    return nullptr;
}

PullRoles classify(const ExtractedData& data) {
    PullRoles result;

    // The group: everyone with a spec, and who tanks
    std::unordered_set<std::string_view> players;
    std::unordered_set<std::string_view> tanks;
    for (const CombatantInfoEvent& info : data.combatantInfoEvents) {
        if (info.player_guid.empty()) continue;
        players.insert(info.player_guid);
        if (isTankSpec(info.spec_id)) tanks.insert(info.player_guid);
    }
    const bool knowsGroup = !players.empty();

    // Players alive at a time, from their deaths and resurrections
    std::vector<int32_t> deaths;
    std::vector<int32_t> rises;
    for (const DeathEvent& death : data.deathEvents) {
        if (death.actor_type == ActorType::Player) deaths.push_back(death.timestamp_ms);
    }
    for (const ResurrectEvent& rise : data.resurrectEvents) {
        if (rise.actor_guid.starts_with("Player-")) rises.push_back(rise.timestamp_ms);
    }
    std::sort(deaths.begin(), deaths.end());
    std::sort(rises.begin(), rises.end());

    // Where everyone was: players, and the enemies that cast at them
    Tracks tracks;
    for (const ActorEvent& actor : data.actorEvents) {
        tracks[actor.source_guid].push_back({actor.timestamp_ms, actor.x_loc, actor.y_loc, actor.facing_radians});
    }
    for (auto& [guid, samples] : tracks) {
        std::sort(samples.begin(), samples.end(), [](const Sample& a, const Sample& b) { return a.t < b.t; });
    }
    result.hasPositions = !tracks.empty();

    const std::unordered_set<std::string_view> hostile = data.hostileActorGuids();
    // The log's own reaction flags say who fought the group; without them
    // (an old file) any creature counts
    const auto isEnemy = [&hostile](std::string_view guid) {
        if (guid.empty() || guid.starts_with("Player-") || guid.starts_with("Pet-")) return false;
        if (!hostile.empty()) return hostile.count(guid) > 0;
        return guid.starts_with("Creature-") || guid.starts_with("Vehicle-");
    };

    std::unordered_map<uint64_t, Ability> abilities;
    const auto abilityFor = [&](std::string_view source, uint32_t spellId) -> Ability* {
        const uint32_t npcId = data.npcIdOf(source);
        if (npcId == 0) return nullptr;
        Ability& ability = abilities[keyOf(npcId, spellId)];
        if (ability.spellId == 0) {
            ability.npcId = npcId;
            ability.spellId = spellId;
            ability.caster = source;
        }
        return &ability;
    };

    // Enemy damage on players
    std::unordered_map<uint32_t, bool> enemyIds;
    for (const CombatEvent& event : data.combatEvents) {
        if (event.event_type != CombatEventType::DamageDealt || event.spell_id == 0 || event.owner_guid_id != 0) continue;
        const std::string_view target = guidInterner().lookup(event.target_guid_id);
        if (!target.starts_with("Player-")) continue;
        const auto known = enemyIds.find(event.source_guid_id);
        bool enemy = false;
        if (known != enemyIds.end()) {
            enemy = known->second;
        } else {
            enemy = isEnemy(guidInterner().lookup(event.source_guid_id));
            enemyIds.emplace(event.source_guid_id, enemy);
        }
        if (!enemy) continue;
        const std::string_view source = guidInterner().lookup(event.source_guid_id);
        Ability* ability = abilityFor(source, event.spell_id);
        if (!ability) continue;
        if (!knowsGroup) players.insert(target);
        ability->hits.push_back({event.timestamp_ms, target, source,
                                 (event.flags & CombatEventFlags::Periodic) != 0});
        ability->firstMs = std::min(ability->firstMs, event.timestamp_ms);
    }

    // Enemy debuffs on players, and how long each stayed
    AuraSpans spans;
    std::unordered_map<uint64_t, int32_t> openSince;
    for (const AuraEvent& aura : data.auraEvents) {
        if (!aura.target_guid.starts_with("Player-")) continue;
        const uint64_t key = auraKey(aura.spell_id, aura.target_guid);
        if (aura.event_type == AuraEventType::Applied) {
            openSince[key] = aura.timestamp_ms;
            if (aura.aura_type != AuraType::DEBUFF || !isEnemy(aura.source_guid)) continue;
            Ability* ability = abilityFor(aura.source_guid, aura.spell_id);
            if (!ability) continue;
            ability->applied.push_back({aura.timestamp_ms, aura.target_guid, -1});
            ability->firstMs = std::min(ability->firstMs, aura.timestamp_ms);
        } else if (aura.event_type == AuraEventType::Removed) {
            const auto open = openSince.find(key);
            const int32_t from = open != openSince.end() ? open->second : aura.timestamp_ms;
            spans[key].push_back({from, aura.timestamp_ms});
            if (open != openSince.end()) openSince.erase(open);
        }
    }
    // Auras still on at the end run to the end
    for (const auto& [key, from] : openSince) spans[key].push_back({from, INT32_MAX});
    for (auto& [key, ability] : abilities) {
        for (Applied& applied : ability.applied) {
            const auto it = spans.find(auraKey(ability.spellId, applied.target));
            if (it == spans.end()) continue;
            for (const auto& [from, to] : it->second) {
                if (from <= applied.t && to >= applied.t && to != INT32_MAX) {
                    applied.lastsMs = to - applied.t;
                    break;
                }
            }
        }
    }

    const auto aliveAt = [&](int32_t t) {
        const int dead = static_cast<int>(std::upper_bound(deaths.begin(), deaths.end(), t) - deaths.begin());
        const int risen = static_cast<int>(std::upper_bound(rises.begin(), rises.end(), t) - rises.begin());
        return std::max(1, static_cast<int>(players.size()) - dead + risen);
    };

    for (auto& [key, ability] : abilities) {
        std::sort(ability.hits.begin(), ability.hits.end(), [](const Hit& a, const Hit& b) { return a.t < b.t; });
        std::sort(ability.applied.begin(), ability.applied.end(),
                  [](const Applied& a, const Applied& b) { return a.t < b.t; });
        const std::vector<Burst> bursts = burstsOf(ability.hits);

        BossAbility out;
        out.npcId = ability.npcId;
        out.spellId = ability.spellId;
        out.firstMs = ability.firstMs;
        if (const auto name = data.guidToNameMap.find(std::string(ability.caster)); name != data.guidToNameMap.end()) {
            out.casterName = name->second;
        }
        out.occasions = static_cast<int>(bursts.size());

        // Raid-wide: most occasions reach nearly everyone alive
        {
            int wide = 0;
            std::vector<int> reach;
            for (const Burst& burst : bursts) {
                if (static_cast<float>(burst.targets.size()) >= 0.7f * static_cast<float>(aliveAt(burst.t)) &&
                    burst.targets.size() >= 2) {
                    ++wide;
                    reach.push_back(static_cast<int>(burst.targets.size()));
                }
            }
            if (wide >= kMinOccasions && wide * 2 >= static_cast<int>(bursts.size())) {
                out.role = BossRole::RaidWide;
                out.matched = wide;
                out.players = median(reach);
                result.abilities.push_back(out);
                continue;
            }
        }

        // Tank: nearly every hit lands on a tank
        if (!tanks.empty() && out.occasions >= kMinOccasions) {
            int onTank = 0;
            for (const Hit& hit : ability.hits) onTank += tanks.count(hit.target) ? 1 : 0;
            if (!ability.hits.empty() &&
                static_cast<float>(onTank) >= 0.8f * static_cast<float>(ability.hits.size())) {
                out.role = BossRole::Tank;
                out.matched = out.occasions;
                out.players = 1;
                result.abilities.push_back(out);
                continue;
            }
        }

        // Spread: the debuff goes on several players at once and stays a
        // while. On nearly everyone at once it is raid-wide instead.
        {
            int matched = 0;
            int everyone = 0;
            std::vector<int> reach;
            size_t i = 0;
            int occasions = 0;
            while (i < ability.applied.size()) {
                const int32_t start = ability.applied[i].t;
                std::vector<std::string_view> targets;
                std::vector<int32_t> lasts;
                while (i < ability.applied.size() && ability.applied[i].t - start <= kSpreadWindowMs) {
                    if (std::find(targets.begin(), targets.end(), ability.applied[i].target) == targets.end()) {
                        targets.push_back(ability.applied[i].target);
                        lasts.push_back(ability.applied[i].lastsMs);
                    }
                    ++i;
                }
                ++occasions;
                std::sort(lasts.begin(), lasts.end());
                const int32_t typical = lasts.empty() ? 0 : lasts[lasts.size() / 2];
                if (targets.size() >= 2 &&
                    static_cast<float>(targets.size()) >= 0.7f * static_cast<float>(aliveAt(start))) {
                    ++everyone;
                } else if (targets.size() >= 2 && (typical >= kSpreadLastsMs || typical < 0)) {
                    ++matched;
                    reach.push_back(static_cast<int>(targets.size()));
                }
            }
            if (everyone >= kMinOccasions && everyone * 2 >= occasions) {
                out.role = BossRole::RaidWide;
                out.occasions = std::max(out.occasions, occasions);
                out.matched = everyone;
                result.abilities.push_back(out);
                continue;
            }
            if (enoughOf(matched, occasions)) {
                out.role = BossRole::Spread;
                out.occasions = std::max(out.occasions, occasions);
                out.matched = matched;
                out.players = median(reach);
                out.radius = 6.0f;
                result.abilities.push_back(out);
                continue;
            }
        }

        // Soak and frontal need where everyone stood
        if (result.hasPositions) {
            int soaks = 0;
            std::vector<int> soakReach;
            std::vector<float> soakDistances;
            int frontals = 0;
            std::vector<int> frontalReach;
            float farthest = 0.0f;
            float widest = 0.0f;
            for (const Burst& burst : bursts) {
                std::vector<Sample> spots;
                for (std::string_view target : burst.targets) {
                    Sample at;
                    if (positionAt(tracks, target, burst.t, &at)) spots.push_back(at);
                }
                if (spots.size() < 2) continue;
                // Standing together
                if (spots.size() >= 3) {
                    float cx = 0.0f;
                    float cy = 0.0f;
                    for (const Sample& spot : spots) {
                        cx += spot.x;
                        cy += spot.y;
                    }
                    cx /= static_cast<float>(spots.size());
                    cy /= static_cast<float>(spots.size());
                    std::vector<float> distances;
                    bool together = true;
                    for (const Sample& spot : spots) {
                        const float d = std::hypot(spot.x - cx, spot.y - cy);
                        distances.push_back(d);
                        together = together && d <= kSoakReach;
                    }
                    if (together) {
                        ++soaks;
                        soakReach.push_back(static_cast<int>(burst.targets.size()));
                        soakDistances.insert(soakDistances.end(), distances.begin(), distances.end());
                        continue;
                    }
                }
                // In front of the caster
                Sample caster;
                if (!positionAt(tracks, burst.source, burst.t, &caster)) continue;
                const float facing = static_cast<float>(caster.facing) / 10000.0f;
                bool inFront = true;
                float burstFarthest = 0.0f;
                float burstWidest = 0.0f;
                for (const Sample& spot : spots) {
                    const float dx = spot.x - caster.x;
                    const float dy = spot.y - caster.y;
                    const float distance = std::hypot(dx, dy);
                    if (distance < 1.0f) continue;   // standing on the caster: any facing
                    float off = std::atan2(dy, dx) - facing;
                    while (off > kPi) off -= 2.0f * kPi;
                    while (off < -kPi) off += 2.0f * kPi;
                    const float offDegrees = std::fabs(off) * 180.0f / kPi;
                    inFront = inFront && offDegrees <= kFrontalHalfAngle;
                    burstFarthest = std::max(burstFarthest, distance);
                    burstWidest = std::max(burstWidest, offDegrees);
                }
                if (inFront) {
                    ++frontals;
                    frontalReach.push_back(static_cast<int>(burst.targets.size()));
                    farthest = std::max(farthest, burstFarthest);
                    widest = std::max(widest, burstWidest);
                }
            }
            const int occasions = static_cast<int>(bursts.size());
            if (enoughOf(soaks, occasions) && soaks >= frontals) {
                out.role = BossRole::Soak;
                out.matched = soaks;
                out.players = median(soakReach);
                out.radius = std::clamp(std::ceil(percentile90(soakDistances)), 4.0f, 12.0f);
                result.abilities.push_back(out);
                continue;
            }
            if (enoughOf(frontals, occasions)) {
                out.role = BossRole::Frontal;
                out.matched = frontals;
                out.players = median(frontalReach);
                out.length = std::max(5.0f, std::ceil((farthest + 2.0f) / 5.0f) * 5.0f);
                const float width = widest * 2.0f;
                out.angle = width <= 60.0f ? 60.0f : (width <= 90.0f ? 90.0f : 120.0f);
                result.abilities.push_back(out);
                continue;
            }
        }

        // Pool: ticks on players who don't carry it, so it is on the ground
        {
            std::vector<int32_t> ticks;
            for (const Hit& hit : ability.hits) {
                if (!hit.periodic) continue;
                if (hadAura(spans, ability.spellId, hit.target, hit.t)) continue;
                ticks.push_back(hit.t);
            }
            if (static_cast<int>(ticks.size()) >= kPoolTicks) {
                std::vector<int> lengths;
                int32_t from = ticks.front();
                int32_t last = ticks.front();
                int pools = 0;
                for (size_t i = 1; i <= ticks.size(); ++i) {
                    if (i == ticks.size() || ticks[i] - last > kPoolGapMs) {
                        lengths.push_back(last - from);
                        ++pools;
                        if (i < ticks.size()) from = ticks[i];
                    }
                    if (i < ticks.size()) last = ticks[i];
                }
                out.role = BossRole::Pool;
                out.occasions = std::max(out.occasions, pools);
                out.matched = static_cast<int>(ticks.size());
                out.radius = 10.0f;
                out.durationMs = std::clamp(median(lengths), 5000, 60000);
                result.abilities.push_back(out);
                continue;
            }
        }

        if (out.occasions > 0 || !ability.applied.empty()) result.abilities.push_back(out);
    }

    std::sort(result.abilities.begin(), result.abilities.end(), [](const BossAbility& a, const BossAbility& b) {
        if (a.occasions != b.occasions) return a.occasions > b.occasions;
        return a.spellId < b.spellId;
    });
    return result;
}

namespace {

BossRole journalRole(const std::string& role) {
    if (role == "soak") return BossRole::Soak;
    if (role == "spread") return BossRole::Spread;
    if (role == "frontal") return BossRole::Frontal;
    if (role == "pool") return BossRole::Pool;
    if (role == "raid") return BossRole::RaidWide;
    if (role == "tank") return BossRole::Tank;
    return BossRole::None;
}

}  // namespace

JournalHints loadJournalHints(const std::string& path) {
    JournalHints hints;
    std::ifstream file(path, std::ios::binary);
    if (!file) return hints;
    std::stringstream text;
    text << file.rdbuf();
    rapidjson::Document doc;
    if (doc.Parse(text.str().c_str()).HasParseError() || !doc.IsObject()) return hints;
    const auto spells = doc.FindMember("spells");
    if (spells == doc.MemberEnd() || !spells->value.IsObject()) return hints;

    for (auto it = spells->value.MemberBegin(); it != spells->value.MemberEnd(); ++it) {
        const rapidjson::Value& entry = it->value;
        if (!entry.IsObject() || !entry.HasMember("role") || !entry["role"].IsString()) continue;
        JournalHint hint;
        const std::string role = entry["role"].GetString();
        hint.role = journalRole(role);
        hint.other = hint.role == BossRole::None && !role.empty() && role != "unknown";
        if (entry.HasMember("yards") && entry["yards"].IsNumber()) hint.yards = entry["yards"].GetFloat();
        if (entry.HasMember("angle") && entry["angle"].IsNumber()) hint.angle = entry["angle"].GetFloat();
        if (entry.HasMember("durationMs") && entry["durationMs"].IsInt()) hint.durationMs = entry["durationMs"].GetInt();

        const uint32_t spellId = static_cast<uint32_t>(std::strtoul(it->name.GetString(), nullptr, 10));
        if (spellId != 0) hints[spellId] = hint;
        // The log may show the ability as another spell; that one maps here too
        if (entry.HasMember("drawnBy") && entry["drawnBy"].IsUint() && entry["drawnBy"].GetUint() != spellId) {
            hints.emplace(entry["drawnBy"].GetUint(), hint);
        }
    }
    return hints;
}

void applyJournal(PullRoles& roles, const JournalHints& hints) {
    for (BossAbility& ability : roles.abilities) {
        const auto found = hints.find(ability.spellId);
        if (found == hints.end() || !drawsOnMap(found->second.role)) continue;
        const JournalHint& hint = found->second;
        ability.role = hint.role;
        ability.fromJournal = true;
        if (hint.yards <= 0.0f) continue;
        if (hint.role == BossRole::Frontal) {
            ability.length = hint.yards;
            if (hint.angle > 0.0f) ability.angle = hint.angle;
        } else {
            ability.radius = hint.yards;
        }
        if (hint.role == BossRole::Pool && hint.durationMs > 0) ability.durationMs = hint.durationMs;
    }
}

}  // namespace boss_roles
