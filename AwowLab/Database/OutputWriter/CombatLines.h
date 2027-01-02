#pragma once
#include "EventExtractorContext.h"
#include "Parser/Include/Structures/Records.h"
#include "Parser/Parser_Damage.h"
#include "Parser/Parser_Heal.h"
#include "Parser/Parser_Missed.h"
#include "Parser/Parser_Absorb.h"
#include "Parser/Parser_Support.h"

#include <string>
#include <string_view>
#include <vector>

namespace awow::extract {

// What the damage, healing, absorb and miss lines of a log turn into. The
// replay (OutputWriter) and the live overlay (LiveLogSession) both read them
// here, so a pull has the same numbers in both.
//
// Where a line's contents go: seven callables
template <class Positioned, class Unit, class Spell, class Combat, class Support, class Missed, class Absorbed>
struct CombatSink {
    Positioned positioned;  // (data) a line with an advanced block
    Unit unit;              // (guid, name) on a line without one
    Spell spell;            // (id, name)
    Combat combat;          // (CombatEvent&&)
    Support support;        // (CombatEvent&&, sourceGuid, isSwing) a share of
                            // sourceGuid's hit, credited to the supporter
    Missed missed;          // (MissedEvent&&)
    Absorbed absorbed;      // (AbsorbEvent&&)
};

// The table record of an event. The owner is left to the caller, since a pet's
// may only be known from its summon.
inline CombatRecord recordOf(const CombatEvent& event) {
    CombatRecord record{};
    record.timestamp_ms = event.timestamp_ms;
    record.spell_id = event.spell_id;
    record.amount = event.amount;
    record.effective_amount = event.effective_amount;
    record.absorbed = event.absorbed;
    record.blocked = event.blocked;
    record.resisted = event.resisted;
    record.target_guid_id = event.target_guid_id;
    record.owner_guid_id = event.owner_guid_id;
    record.flags = event.flags;
    record.spell_school = event.spell_school;
    record.event_type = event.event_type;
    return record;
}

// Takes a supporter's share off the hit it was part of, so the two add up to
// what was dealt. The hit is the newest one that isMine() accepts with the
// same target and school, swing for swing, at most 2 ms older. With no match
// the supporter is still credited.
template <class Hits, class IsMine>
void takeShareOffHit(Hits& hits, const CombatEvent& share, bool isSwing, IsMine isMine) {
    for (auto hit = hits.rbegin(); hit != hits.rend(); ++hit) {
        if (share.timestamp_ms - hit->timestamp_ms > 2) return;
        if (!isMine(*hit)) continue;
        if (hit->flags & CombatEventFlags::Support) continue;
        if (hit->target_guid_id != share.target_guid_id) continue;
        if (hit->spell_school != share.spell_school) continue;
        if (((hit->flags & CombatEventFlags::IsSwing) != 0) != isSwing) continue;
        hit->amount -= share.amount;
        hit->effective_amount -= share.effective_amount;
        return;
    }
}

template <class Data, class Sink>
void readDamage(const Data& data, uint8_t school, uint16_t flags, const Sink& sink) {
    auto event = createDamageCombatEvent(
        data.source_guid, data.dest_guid, data.advanced_info.owner_guid,
        data.timestamp_ms, data.spell.spell_id, data.amount, data.mitigated_amount,
        data.overkill, data.absorbed, data.blocked, data.resisted,
        school, data.critical);
    event.flags = flags;

    // Friendly fire (self-damage, Spirit Link, etc.) stays a damage record so
    // it still counts as damage taken by the target; damage-done queries skip
    // the flag. Same accounting as the Details! addon. Both sides must be
    // friendly - a target-only check would also catch every boss hit on a player.
    if (data.source_flags.isFriendly() && data.dest_flags.isFriendly()) {
        event.flags |= CombatEventFlags::FriendlyFire;
    }
    sink.positioned(data);
    sink.spell(data.spell.spell_id, data.spell.spell_name);
    sink.combat(std::move(event));
}

template <class Data, class Sink>
void readHeal(const Data& data, bool periodic, const Sink& sink) {
    auto event = createHealCombatEvent(
        data.source_guid, data.dest_guid, data.advanced_info.owner_guid,
        data.timestamp_ms, data.spell.spell_id, data.amount,
        data.absorbed, data.overhealing,
        static_cast<uint8_t>(data.spell.spell_school));
    event.flags = buildHealFlags(data.critical, data.overhealing, data.absorbed, periodic);
    sink.positioned(data);
    sink.spell(data.spell.spell_id, data.spell.spell_name);
    sink.combat(std::move(event));
}

// Support lines repeat a caster's hit with the part an Augmentation Evoker's
// buff added. Warcraft Logs never marks them periodic, and neither do we.
template <class Data, class Sink>
void readDamageSupport(const Data& data, uint8_t school, bool isSwing, const Sink& sink) {
    sink.positioned(data);
    sink.spell(data.spell.spell_id, data.spell.spell_name);
    if (data.supporter_guid.empty()) return;
    auto event = createDamageCombatEvent(
        data.supporter_guid, data.dest_guid, std::string_view{},
        data.timestamp_ms, data.spell.spell_id, data.amount, data.mitigated_amount,
        data.overkill, data.absorbed, data.blocked, data.resisted,
        school, data.critical);
    event.flags = buildDamageFlags(
        data.critical, data.overkill, data.absorbed, data.blocked, data.resisted,
        data.glancing, data.crushing, false, false, isSwing, true);
    sink.support(std::move(event), data.source_guid, isSwing);
}

template <class Data, class Sink>
void readHealSupport(const Data& data, const Sink& sink) {
    sink.positioned(data);
    sink.spell(data.spell.spell_id, data.spell.spell_name);
    if (data.supporter_guid.empty()) return;
    auto event = createHealCombatEvent(
        data.supporter_guid, data.dest_guid, std::string_view{},
        data.timestamp_ms, data.spell.spell_id, data.amount,
        data.absorbed, data.overhealing,
        static_cast<uint8_t>(data.spell.spell_school));
    event.flags = buildHealFlags(data.critical, data.overhealing, data.absorbed, false, true);
    sink.support(std::move(event), data.source_guid, false);
}

// A hit that did nothing. Only a full absorb makes a combat event: it counts
// as a hit for 0.
template <class Data, class Sink>
void readMiss(const Data& data, uint32_t spellId, std::string_view spellName, int64_t blocked,
              uint8_t school, uint16_t flags, const Sink& sink) {
    sink.unit(data.source_guid, data.source_name);
    sink.unit(data.dest_guid, data.dest_name);

    MissedEvent missed;
    missed.source_guid = std::string(data.source_guid);
    missed.source_name = std::string(data.source_name);
    missed.target_guid = std::string(data.dest_guid);
    missed.target_name = std::string(data.dest_name);
    missed.spell_id = spellId;
    missed.spell_name = std::string(spellName);
    missed.timestamp_ms = data.timestamp_ms;
    missed.miss_type = data.miss_type;
    missed.amount_missed = data.amount_missed;
    missed.blocked_amount = blocked;
    missed.is_offhand = data.is_off_hand;
    missed.is_critical = data.critical;
    missed.is_periodic = (flags & CombatEventFlags::Periodic) != 0;
    sink.missed(std::move(missed));

    if (data.miss_type != MissType::ABSORB) return;
    CombatEvent event;
    event.source_guid_id = guidInterner().intern(data.source_guid);
    event.target_guid_id = guidInterner().intern(data.dest_guid);
    event.timestamp_ms = data.timestamp_ms;
    event.spell_id = spellId;
    event.absorbed = data.amount_missed;
    event.spell_school = school;
    event.event_type = CombatEventType::DamageDealt;
    event.flags = flags | CombatEventFlags::Absorbed;
    if (data.critical) event.flags |= CombatEventFlags::Critical;
    sink.combat(std::move(event));
}

// A shield taking damage, which also counts as healing by whoever cast it
template <class Data, class Sink>
void readAbsorb(const Data& data, std::string_view supporter, uint16_t flags, const Sink& sink) {
    sink.unit(data.source_guid, data.source_name);
    sink.unit(data.dest_guid, data.dest_name);
    sink.unit(data.absorber_guid, data.absorber_name);
    sink.spell(data.spell.spell_id, data.spell.spell_name);
    sink.spell(data.absorb_spell_id, data.absorb_spell_name);

    AbsorbEvent absorb;
    absorb.source_guid = std::string(data.source_guid);
    absorb.source_name = std::string(data.source_name);
    absorb.target_guid = std::string(data.dest_guid);
    absorb.target_name = std::string(data.dest_name);
    absorb.absorber_guid = std::string(data.absorber_guid);
    absorb.absorber_name = std::string(data.absorber_name);
    absorb.source_spell_id = data.spell.spell_id;
    absorb.source_spell_name = std::string(data.spell.spell_name);
    absorb.absorb_spell_id = data.absorb_spell_id;
    absorb.absorb_spell_name = std::string(data.absorb_spell_name);
    absorb.timestamp_ms = data.timestamp_ms;
    absorb.absorbed_amount = data.amount;
    absorb.total_damage = 0;  // not on the line
    absorb.supporter_guid = std::string(supporter);
    sink.absorbed(std::move(absorb));

    auto event = createHealCombatEvent(
        data.absorber_guid, data.dest_guid, std::string_view{},
        data.timestamp_ms, data.absorb_spell_id, data.amount,
        0,  // this is the absorb, not a heal that was absorbed
        0, static_cast<uint8_t>(data.absorb_spell_school));
    event.flags = CombatEventFlags::IsAbsorb | flags;
    sink.combat(std::move(event));
}

// Hands one line to the sink. False if it is none of these events.
template <class Sink>
bool readCombatLine(std::string_view eventType, const std::vector<std::string_view>& tokens, const Sink& sink) {
    using namespace parser;

    // Calls use(data) with the parsed line, if it is long enough to be one
    const auto parsed = [&tokens]<class Tag>(Tag, auto use) {
        size_t least = 0;
        if constexpr (requires { EventParser<Tag>::minimum_token_count(); }) {
            least = EventParser<Tag>::minimum_token_count();
        } else {
            least = EventParser<Tag>::expected_token_count();
        }
        if (tokens.size() >= least) use(EventParser<Tag>::parse_and_return(tokens));
        return true;
    };
    const auto school = [](auto value) { return static_cast<uint8_t>(value); };

    if (eventType == "SPELL_DAMAGE" || eventType == "RANGE_DAMAGE") {
        return parsed(SpellDamageTag{}, [&](const auto& data) {
            readDamage(data, school(data.damage_school),
                       buildDamageFlags(data.critical, data.overkill, data.absorbed, data.blocked,
                                        data.resisted, data.glancing, data.crushing, data.is_off_hand),
                       sink);
        });
    }
    if (eventType == "SPELL_PERIODIC_DAMAGE") {
        return parsed(SpellPeriodicDamageTag{}, [&](const auto& data) {
            readDamage(data, school(data.damage_school),
                       buildDamageFlags(data.critical, data.overkill, data.absorbed, data.blocked,
                                        data.resisted, false, false, false, /*is_periodic=*/true),
                       sink);
        });
    }
    if (eventType == "SWING_DAMAGE_LANDED") {
        return parsed(SwingDamageLandedTag{}, [&](const auto& data) {
            readDamage(data, school(data.spell.spell_school),
                       buildDamageFlags(data.critical, data.overkill, data.absorbed, data.blocked,
                                        data.resisted, data.glancing, data.crushing, data.is_off_hand,
                                        false, /*is_swing=*/true),
                       sink);
        });
    }
    if (eventType == "DAMAGE_SPLIT") {
        return parsed(DamageSplitTag{}, [&](const auto& data) {
            readDamage(data, school(data.damage_school),
                       buildDamageFlags(data.critical, 0, data.absorbed, 0, 0, false, false, false),
                       sink);
        });
    }
    if (eventType == "SPELL_HEAL") {
        return parsed(SpellHealTag{}, [&](const auto& data) { readHeal(data, false, sink); });
    }
    if (eventType == "SPELL_PERIODIC_HEAL") {
        return parsed(SpellPeriodicHealTag{}, [&](const auto& data) { readHeal(data, true, sink); });
    }

    if (eventType == "SPELL_MISSED" || eventType == "SPELL_PERIODIC_MISSED" ||
        eventType == "RANGE_MISSED") {
        return parsed(SpellMissedTag{}, [&](const auto& data) {
            sink.spell(data.spell.spell_id, data.spell.spell_name);
            const uint16_t flags =
                eventType == "SPELL_PERIODIC_MISSED" ? CombatEventFlags::Periodic : uint16_t{0};
            readMiss(data, data.spell.spell_id, data.spell.spell_name, data.blocked_amount,
                     school(data.spell.spell_school), flags, sink);
        });
    }
    if (eventType == "SWING_MISSED") {
        return parsed(SwingMissedTag{}, [&](const auto& data) {
            uint16_t flags = CombatEventFlags::IsSwing;
            if (data.is_off_hand) flags |= CombatEventFlags::OffHand;
            // 1 is the id we give melee; the line has none
            readMiss(data, 1, "Melee", 0, school(SpellSchool::Physical), flags, sink);
        });
    }

    if (eventType == "SPELL_ABSORBED") {
        return parsed(SpellAbsorbedTag{}, [&](const auto& data) { readAbsorb(data, {}, 0, sink); });
    }
    if (eventType == "SPELL_ABSORBED_SUPPORT") {
        return parsed(SpellAbsorbedSupportTag{}, [&](const auto& data) {
            readAbsorb(data, data.supporter_guid, CombatEventFlags::Support, sink);
        });
    }

    if (eventType == "SPELL_DAMAGE_SUPPORT") {
        return parsed(SpellDamageSupportTag{}, [&](const auto& data) {
            readDamageSupport(data, school(data.damage_school), false, sink);
        });
    }
    if (eventType == "SPELL_PERIODIC_DAMAGE_SUPPORT") {
        return parsed(SpellPeriodicDamageSupportTag{}, [&](const auto& data) {
            readDamageSupport(data, school(data.damage_school), false, sink);
        });
    }
    if (eventType == "SWING_DAMAGE_LANDED_SUPPORT") {
        return parsed(SwingDamageLandedSupportTag{}, [&](const auto& data) {
            readDamageSupport(data, school(data.spell.spell_school), true, sink);
        });
    }
    if (eventType == "SPELL_HEAL_SUPPORT") {
        return parsed(SpellHealSupportTag{}, [&](const auto& data) { readHealSupport(data, sink); });
    }
    if (eventType == "SPELL_PERIODIC_HEAL_SUPPORT") {
        return parsed(SpellPeriodicHealSupportTag{}, [&](const auto& data) { readHealSupport(data, sink); });
    }
    return false;
}

} // namespace awow::extract
