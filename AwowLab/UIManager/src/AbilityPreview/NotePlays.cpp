#include "AbilityPreview/NotePlays.h"
#include <algorithm>
#include <cmath>
#include <functional>
#include <optional>
#include <ranges>
#include <unordered_map>

namespace ability_preview {

namespace {

constexpr int32_t kTogether = 500;               // ms; items this close begin as one
constexpr int32_t kLongestMs = 10 * 60 * 1000;   // for a note that stays all pull
constexpr float kFacingUnits = 10000.0f;         // CachedAnnotationEvent::anchorFacing per radian
constexpr float kRadians = 3.14159265358979f / 180.0f;

bool loops(const TimelineItem& i) {
    return std::ranges::any_of(i.play, [](const PlaySegment& s) { return s.loop; });
}

bool onCaster(const AutoAnnotationTrigger& note) {
    return note.anchor == TriggerAnchor::Caster || note.anchor == TriggerAnchor::CasterFacing;
}

bool joinsUnits(const AutoAnnotationTrigger& note) {
    return note.anchor == TriggerAnchor::SourceToTarget || note.timing == TriggerTiming::Fixate ||
           note.timing == TriggerTiming::Tether;
}

// The part of an ability a note's spell stands for
struct Part {
    Ability ability;
    int32_t event = 0;       // when the note's event happens in it
    int32_t holdEnd = 0;     // when what stays until the note goes stops staying
    bool holds = false;
};

bool isFacing(const AutoAnnotationTrigger& note) {
    return note.anchor == TriggerAnchor::CasterFacing || note.anchor == TriggerAnchor::TargetFacing;
}

// How far in front of its unit the note's shape goes
float reachOf(const AutoAnnotationTrigger& note) {
    return note.shape == AnnotationShape::Rectangle ? note.dimensions[1] : note.dimensions[0];
}

bool showsAt(const TimelineItem& i, const AutoAnnotationTrigger& note, bool caster, bool target) {
    if (isBeam(i.model)) return isFacing(note) || (caster && target);
    switch (i.on) {
        case TimelineItem::On::Caster: return caster;
        case TimelineItem::On::Target: return target;
        default: return caster && target;
    }
}

// The ability a cast belongs to. The game often casts another spell of the same name than the one its guide has.
const Ability* abilityOf(const PreviewPack& pack, uint32_t spell, const std::string& name) {
    const auto& all = pack.abilities();
    const auto has = [&](const TimelineItem& i) { return i.spell == spell; };
    for (const auto& fits : {std::function<bool(const Ability&)>([&](const Ability& a) { return a.spell == spell; }),
                             std::function<bool(const Ability&)>([&](const Ability& a) { return a.moves == spell; }),
                             std::function<bool(const Ability&)>([&](const Ability& a) { return std::ranges::any_of(a.items, has); }),
                             std::function<bool(const Ability&)>([&](const Ability& a) { return !name.empty() && a.name == name; })}) {
        const auto it = std::ranges::find_if(all, [&](const Ability& a) { return !a.items.empty() && fits(a); });
        if (it != all.end()) return &*it;
    }
    return nullptr;
}

// One half of an ability, for a note that asks for it
std::optional<Part> halfFor(const PreviewPack& pack, const AutoAnnotationTrigger& note, bool caster) {
    const Ability* ability = abilityOf(pack, note.spell_id, note.effectName);
    if (!ability) return std::nullopt;
    Part part{*ability};
    std::vector<TimelineItem>& items = part.ability.items;
    const auto isCast = [&](const TimelineItem& i) { return i.spell == note.spell_id || i.spell == ability->spell; };
    const auto atCaster = [](const TimelineItem& i) { return i.on == TimelineItem::On::Caster; };

    // When the cast ends in it. What its other spells do begins at 0 there, as if each came on its own.
    int32_t castEnd = ability->castMs;
    if (castEnd == 0) {
        int32_t lets = INT32_MAX;
        for (const TimelineItem& i : items) {
            if (atCaster(i) && isCast(i) && i.start > 0) lets = std::min(lets, i.start);
        }
        if (lets != INT32_MAX) castEnd = lets;
    }
    const bool nothingAtCaster = std::ranges::none_of(items, atCaster);

    std::erase_if(items, [&](const TimelineItem& i) {
        if (!pack.model(i.model)) return true;
        if (note.effectHalf == EffectHalf::Boss) return !atCaster(i) || isBeam(i.model);
        if (note.effectHalf == EffectHalf::Landing) return atCaster(i) ? !(isBeam(i.model) && caster) : i.on == TimelineItem::On::Missile && !caster;
        return i.on == TimelineItem::On::Missile || (!atCaster(i) && !nothingAtCaster && !isCast(i));
    });
    if (items.empty()) return std::nullopt;

    if (note.effectHalf == EffectHalf::Landing) {
        // A debuff is there as long as somebody has it; what else the ability does to them comes as it goes off
        const auto isNote = [&](const TimelineItem& i) { return i.spell == note.spell_id; };
        if (note.timing == TriggerTiming::DuringDebuff && std::ranges::any_of(items, isNote)) {
            std::erase_if(items, [&](const TimelineItem& i) { return i.spell == ability->spell && !isNote(i); });
            part.event = std::ranges::min(items | std::views::filter(isNote), {}, &TimelineItem::start).start;
            part.holds = true;
            for (const TimelineItem& i : items) {
                if (isNote(i)) part.holdEnd = std::max(part.holdEnd, i.end);
            }
            for (TimelineItem& i : items) {
                if (isNote(i)) continue;
                i.end += part.holdEnd - i.start;
                i.start = part.holdEnd;
                part.ability.lengthMs = std::max(part.ability.lengthMs, i.end);
            }
            return part;
        }
        part.event = std::ranges::min(items, {}, &TimelineItem::start).start;
        // What was on the target before the cast was done came with the cast: what stays from then on is what lands
        if (part.event < castEnd) {
            const auto stays = [&](const TimelineItem& i) { return i.start >= castEnd && i.start <= castEnd + kTogether && loops(i); };
            if (const auto i = std::ranges::find_if(items, stays); i != items.end()) part.event = i->start;
        }
        part.holdEnd = part.event;
        for (const TimelineItem& i : items) {
            if (i.start < part.event || i.start > part.event + kTogether || !loops(i)) continue;
            part.holds = true;
            part.holdEnd = std::max(part.holdEnd, i.end);
        }
        return part;
    }
    for (TimelineItem& i : items) {
        if (!isCast(i) && i.start < castEnd) {
            i.start += castEnd;
            i.end += castEnd;
            part.ability.lengthMs = std::max(part.ability.lengthMs, i.end);
        }
        if (atCaster(i)) continue;
        i.on = TimelineItem::On::Caster;
        i.attachment = -1;
    }
    part.event = note.timing == TriggerTiming::OnCastStart ? 0 : castEnd;
    return part;
}

std::optional<Part> partFor(const PreviewPack& pack, const AutoAnnotationTrigger& note, bool caster, bool target) {
    if (note.spell_id == 0 || note.isNegation) return std::nullopt;
    if (note.effectHalf != EffectHalf::Any) return halfFor(pack, note, caster);
    const auto& all = pack.abilities();
    Part part;
    const auto own = std::ranges::find_if(all, [&](const Ability& a) { return a.spell == note.spell_id && !a.items.empty(); });
    if (own != all.end()) {
        part.ability = *own;
    } else {
        // A debuff or hit another ability brings: only its own items
        const auto has = [&](const TimelineItem& i) { return i.spell == note.spell_id; };
        const auto within = std::ranges::find_if(all, [&](const Ability& a) { return std::ranges::any_of(a.items, has); });
        if (within == all.end()) return std::nullopt;
        part.ability = *within;
        std::erase_if(part.ability.items, [&](const TimelineItem& i) { return !has(i); });
    }
    std::vector<TimelineItem>& items = part.ability.items;

    // The cast is over when the spell first shows on, or flies to, its target
    int32_t first = INT32_MAX, landed = INT32_MAX;
    for (const TimelineItem& i : items) {
        first = std::min(first, i.start);
        if (i.on != TimelineItem::On::Caster) landed = std::min(landed, i.start);
    }
    const int32_t castMs = own != all.end() ? part.ability.castMs : first;
    const int32_t castEnd = landed != INT32_MAX ? landed : castMs;

    std::erase_if(items, [&](const TimelineItem& i) { return !showsAt(i, note, caster, target) || !pack.model(i.model); });
    if (items.empty()) return std::nullopt;

    part.holdEnd = castEnd;
    for (const TimelineItem& i : items) {
        if (i.start < castEnd || i.start > castEnd + kTogether || !loops(i)) continue;
        part.holds = true;
        part.holdEnd = std::max(part.holdEnd, i.end);
    }

    switch (note.timing) {
        case TriggerTiming::OnCastStart:
            // The whole ability, at its own pace
            part.event = 0;
            part.holds = false;
            break;
        case TriggerTiming::DuringCast:
            part.event = 0;
            // The wind-up alone, as long as this cast took
            if (castMs > 0) {
                std::erase_if(items, [&](const TimelineItem& i) { return i.start >= castMs; });
                if (items.empty()) return std::nullopt;
                part.holds = true;
                part.holdEnd = castMs;
            }
            break;
        case TriggerTiming::OnCastSuccess:
            part.event = castMs;
            break;
        case TriggerTiming::OnDebuffEnd:
        case TriggerTiming::OnBuffEnd:
            // Only what comes after
            if (part.holds) {
                std::erase_if(items, [&](const TimelineItem& i) { return i.start < part.holdEnd - kTogether; });
                if (items.empty()) return std::nullopt;
            }
            part.event = part.holdEnd;
            part.holds = false;
            break;
        default:
            part.event = castEnd;
    }
    return part;
}

// Makes what the note holds last as long as the note, and moves what follows
Ability fitted(const Part& part, int32_t noteMs) {
    Ability a = part.ability;
    if (!part.holds) return a;
    const int32_t by = std::max(noteMs, 0) - (part.holdEnd - part.event);
    for (TimelineItem& i : a.items) {
        if (i.start >= part.holdEnd) {
            i.start += by;
            i.end += by;
        } else if (i.end >= part.holdEnd) {
            i.end = std::max(i.start, i.end + by);
        } else {
            i.end = std::max(i.start, std::min(i.end, part.holdEnd + by));
        }
    }
    a.lengthMs = std::max(a.lengthMs + by, 0);
    return a;
}

void whereabouts(const AutoAnnotationTrigger& note, const CachedAnnotationEvent& e, bool& caster, bool& target) {
    caster = onCaster(note) || e.hasSourcePosition;
    target = !onCaster(note);
}

Place placeOf(const AutoAnnotationTrigger& note, const CachedAnnotationEvent& e, float x, float y, double ms) {
    Place p;
    p.ms = ms;
    const Vec3 at{x, y, 0.0f};
    if (onCaster(note)) {
        p.caster = at;
    } else {
        p.target = at;
        if (e.hasSourcePosition) {
            p.caster = {e.sourceX, e.sourceY, 0.0f};
            p.casterYaw = std::atan2(p.target[1] - p.caster[1], p.target[0] - p.caster[0]);
            if (note.effectHalf == EffectHalf::Landing) p.targetYaw = p.casterYaw;
        }
    }
    if (e.hasFacing && isFacing(note)) {
        const float yaw = static_cast<float>(e.anchorFacing) / kFacingUnits + note.motion.facingOffset_deg * kRadians;
        (onCaster(note) ? p.casterYaw : p.targetYaw) = yaw;
        // The unit at the other end isn't known: where the shape ends stands in for it
        const float reach = reachOf(note);
        (onCaster(note) ? p.target : p.caster) = {x + std::cos(yaw) * reach, y + std::sin(yaw) * reach, 0.0f};
    }
    return p;
}

}  // namespace

bool NotePlay::operator==(const NotePlay& other) const {
    return startMs == other.startMs && endMs == other.endMs && stage == other.stage && ability->items == other.ability->items;
}

bool canPlay(const PreviewPack& pack, const AutoAnnotationTrigger& note) {
    const bool caster = onCaster(note) || joinsUnits(note);
    return partFor(pack, note, caster, !onCaster(note)).has_value();
}

std::vector<NotePlay> notePlays(const PreviewPack& pack, const std::vector<AutoAnnotationTrigger>& notes,
                                const std::vector<CachedAnnotationEvent>& events) {
    std::vector<NotePlay> plays;
    for (const AutoAnnotationTrigger& note : notes) {
        if (!note.enabled || note.drawAs == NoteDrawAs::Shape) continue;

        // A followed unit's samples are one showing; anything else is one each
        std::vector<std::vector<const CachedAnnotationEvent*>> showings;
        std::unordered_map<uint64_t, size_t> chains;
        for (const CachedAnnotationEvent& e : events) {
            if (e.triggerId != note.id) continue;
            if (e.sampleChainId != 0) {
                const auto [at, added] = chains.try_emplace(e.sampleChainId, showings.size());
                if (!added) {
                    showings[at->second].push_back(&e);
                    continue;
                }
            }
            showings.push_back({&e});
        }

        for (auto& samples : showings) {
            std::ranges::sort(samples, {}, &CachedAnnotationEvent::timestamp_ms);
            const CachedAnnotationEvent& first = *samples.front();
            const CachedAnnotationEvent& last = *samples.back();
            bool caster = false, target = false;
            whereabouts(note, first, caster, target);
            const std::optional<Part> part = partFor(pack, note, caster, target);
            if (!part) continue;

            // One note's warning time shows the shape early; the effect stays on the real event
            const int32_t begins = first.eventTimestamp_ms;
            int64_t ends = last.isDuringDebuffSample ? int64_t{last.eventTimestamp_ms} + last.sampleDurationMs
                           : note.durationType == AnnotationDuration::Encounter
                               ? int64_t{begins} + kLongestMs
                               : int64_t{last.timestamp_ms} + note.durationMs;
            ends = std::min<int64_t>(ends, last.negatedAt_ms);

            NotePlay play;
            const int32_t noteMs = static_cast<int32_t>(std::clamp<int64_t>(ends - begins, 0, kLongestMs));
            play.ability = std::make_shared<const Ability>(fitted(*part, noteMs));
            play.startMs = begins - part->event;
            play.endMs = play.startMs + play.ability->lengthMs;
            play.stage.hasCaster = caster;
            play.stage.hasTarget = target;
            play.stage.facesFarEnd = isFacing(note) && first.hasFacing && !(caster && target);
            play.stage.turnsWithCaster = note.effectHalf == EffectHalf::Alone && note.anchor == TriggerAnchor::CasterFacing;
            for (const CachedAnnotationEvent* e : samples) {
                play.stage.places.push_back(placeOf(note, *e, e->worldX, e->worldY, e->eventTimestamp_ms - play.startMs));
            }
            plays.push_back(std::move(play));
        }
    }
    std::ranges::stable_sort(plays, {}, &NotePlay::startMs);
    return plays;
}

}  // namespace ability_preview
