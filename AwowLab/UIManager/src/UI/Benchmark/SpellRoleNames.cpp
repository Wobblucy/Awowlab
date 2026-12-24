#include "UI/Benchmark/SpellRoleNames.h"

namespace benchmark_ui {

using benchmark::AuraRole;
using benchmark::CastRole;

const char* castRoleKey(CastRole role) {
    switch (role) {
        case CastRole::Filler:          return "classify.role.filler";
        case CastRole::ProcConsumer:    return "classify.role.proc";
        case CastRole::ResourceSpender: return "classify.role.spender";
        case CastRole::MajorCooldown:   return "classify.role.major";
        case CastRole::MinorCooldown:   return "classify.role.minor";
        case CastRole::Defensive:       return "classify.role.defensive";
        case CastRole::Utility:         return "common.utility";
        case CastRole::Trinket:         return "classify.role.trinket";
        case CastRole::Cantrip:         return "classify.role.cantrip";
        case CastRole::Melee:           return "common.auto_attack";
        case CastRole::Ignored:         return "classify.role.ignored";
        case CastRole::Unclassified:
        default:                        return "common.not_classified";
    }
}

const char* auraRoleKey(AuraRole role) {
    switch (role) {
        case AuraRole::Proc:          return "common.proc";
        case AuraRole::Maintenance:   return "classify.aura.maintenance";
        case AuraRole::CooldownBuff:  return "classify.aura.cdbuff";
        case AuraRole::MajorCooldown: return "classify.aura.major";
        case AuraRole::Channel:       return "classify.aura.channel";
        case AuraRole::Unimportant:   return "classify.aura.unimportant";
        case AuraRole::Unclassified:
        default:                      return "common.not_classified";
    }
}

}  // namespace benchmark_ui
