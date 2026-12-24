#include "TriggerSentence.h"
#include "AwlUI/Format.h"
#include "Core/LocalizationManager.h"

#include <cmath>
#include <cstdio>

namespace map_notes {

namespace {

// The part of the key after "mapnotes.rule." for each event kind
const char* timingWord(TriggerTiming timing) {
    switch (timing) {
        case TriggerTiming::OnCastSuccess: return "casts";
        case TriggerTiming::OnCastStart: return "starts";
        case TriggerTiming::DuringCast: return "during_cast";
        case TriggerTiming::OnDamage: return "hits";
        case TriggerTiming::OnDamageTaken: return "takes";
        case TriggerTiming::OnDebuffApplied: return "puts_on_once";
        case TriggerTiming::DuringDebuff: return "puts_on";
        case TriggerTiming::OnDebuffEnd: return "ends";
        case TriggerTiming::Fixate: return "fixates";
        case TriggerTiming::Tether: return "tethers";
        case TriggerTiming::OnBuffApplied: return "gains_once";
        case TriggerTiming::DuringBuff: return "gains";
        case TriggerTiming::OnBuffEnd: return "loses";
        case TriggerTiming::ActorFollow: return "follow";
        case TriggerTiming::ActorTrail: return "trail";
        case TriggerTiming::ActorSpawn: return "appears";
        case TriggerTiming::ActorDeath: return "dies";
    }
    return "casts";
}

// Suggestions only come in a few kinds; the rest read as their rule
bool hasSuggestionTemplate(TriggerTiming timing) {
    return timing == TriggerTiming::OnCastSuccess || timing == TriggerTiming::OnDamage ||
           timing == TriggerTiming::DuringDebuff || timing == TriggerTiming::OnDamageTaken ||
           timing == TriggerTiming::Tether;
}

// One-shot events, whose note can wait for a later event to go
bool hasUntilTemplate(TriggerTiming timing) {
    switch (timing) {
        case TriggerTiming::OnCastSuccess:
        case TriggerTiming::OnCastStart:
        case TriggerTiming::OnDamage:
        case TriggerTiming::OnDamageTaken:
        case TriggerTiming::OnDebuffApplied:
        case TriggerTiming::OnDebuffEnd:
        case TriggerTiming::OnBuffApplied:
        case TriggerTiming::OnBuffEnd:
        case TriggerTiming::ActorSpawn:
        case TriggerTiming::ActorDeath:
            return true;
        default:
            return false;
    }
}

bool readsUntil(const AutoAnnotationTrigger& rule, bool suggestion) {
    return !suggestion && rule.endsOnEvent() && hasUntilTemplate(rule.timing);
}

const char* untilKeyOf(UntilEvent event, UntilMatch match) {
    if (match == UntilMatch::Oldest) {
        switch (event) {
            case UntilEvent::AuraApplied: return "mapnotes.until.aura_oldest";
            case UntilEvent::CastSuccess: return "mapnotes.until.cast_oldest";
            case UntilEvent::Hit:
            default: return "mapnotes.until.hit_oldest";
        }
    }
    const bool isNear = match == UntilMatch::Near;
    switch (event) {
        case UntilEvent::AuraApplied: return isNear ? "mapnotes.until.aura_near" : "mapnotes.until.aura_same";
        case UntilEvent::CastSuccess: return isNear ? "mapnotes.until.cast_near" : "mapnotes.until.cast_same";
        case UntilEvent::Hit:
        default: return isNear ? "mapnotes.until.hit_near" : "mapnotes.until.hit_same";
    }
}

const char* sizeKeyOf(AnnotationShape shape) {
    switch (shape) {
        case AnnotationShape::Donut: return "mapnotes.size.ring";
        case AnnotationShape::Cone: return "mapnotes.size.cone";
        case AnnotationShape::Rectangle: return "mapnotes.size.rect";
        case AnnotationShape::Line: return "mapnotes.size.line";
        case AnnotationShape::Star: return "mapnotes.size.star";
        case AnnotationShape::Circle:
        default: return "mapnotes.size.circle";
    }
}

std::string_view lookUpSlot(std::string_view name, void* user) {
    return slotValue(*static_cast<const SlotValues*>(user), name);
}

uint64_t mix(uint64_t h, uint64_t v) {
    h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
    return h;
}

uint64_t mixText(uint64_t h, std::string_view text) {
    for (const char c : text) h = mix(h, static_cast<unsigned char>(c));
    return mix(h, text.size());
}

uint64_t floatBits(float value) {
    return static_cast<uint64_t>(std::lround(value * 100.0f));
}

}  // namespace

const char* ruleTemplateKey(TriggerTiming timing, bool suggestion) {
    static std::string key;
    key = suggestion && hasSuggestionTemplate(timing) ? "mapnotes.suggest." : "mapnotes.rule.";
    key += timingWord(timing);
    return key.c_str();
}

std::string ruleTemplate(const AutoAnnotationTrigger& rule, bool suggestion) {
    std::string key = ruleTemplateKey(rule.timing, suggestion);
    if (readsUntil(rule, suggestion)) key += "_until";
    return awlui::format::ReplaceSlot(L(key.c_str()), "size", L(sizeKeyOf(rule.shape)));
}

std::string untilText(const AutoAnnotationTrigger& rule, std::string_view untilName) {
    const std::string name = untilName.empty() ? std::to_string(rule.untilSpellId) : std::string(untilName);
    return awlui::format::ReplaceSlot(L(untilKeyOf(rule.untilEvent, rule.untilMatch)), "spell", name);
}

std::string numberText(float value) {
    char text[32];
    const float rounded = std::round(value * 10.0f) / 10.0f;
    if (std::fabs(rounded - std::round(rounded)) < 0.05f) {
        std::snprintf(text, sizeof(text), "%d", static_cast<int>(std::lround(rounded)));
    } else {
        std::snprintf(text, sizeof(text), "%.1f", rounded);
    }
    return text;
}

std::string yardsText(float yards) {
    return LF("mapnotes.unit.yd_fmt", numberText(yards).c_str());
}

std::string secondsText(int32_t ms) {
    return LF("mapnotes.unit.s_fmt", numberText(static_cast<float>(ms) / 1000.0f).c_str());
}

std::string degreesText(float degrees) {
    return LF("mapnotes.unit.deg_fmt", numberText(degrees).c_str());
}

const char* sizeTemplateKey(AnnotationShape shape) {
    return sizeKeyOf(shape);
}

const char* shapePhraseKey(AnnotationShape shape) {
    switch (shape) {
        case AnnotationShape::Donut: return "mapnotes.shape.ring";
        case AnnotationShape::Cone: return "mapnotes.shape.cone";
        case AnnotationShape::Rectangle: return "mapnotes.shape.rect";
        case AnnotationShape::Line: return "mapnotes.shape.line";
        case AnnotationShape::Star: return "mapnotes.shape.star";
        case AnnotationShape::Circle:
        default: return "mapnotes.shape.circle";
    }
}

const char* placeKey(TriggerAnchor anchor) {
    switch (anchor) {
        case TriggerAnchor::Caster: return "mapnotes.place.caster";
        case TriggerAnchor::CasterFacing: return "mapnotes.place.caster_facing";
        case TriggerAnchor::TargetFacing: return "mapnotes.place.target_facing";
        case TriggerAnchor::SourceToTarget: return "mapnotes.place.source_to_target";
        case TriggerAnchor::Target:
        default: return "mapnotes.place.target";
    }
}

SlotValues slotValues(const AutoAnnotationTrigger& rule, std::string_view spellName, std::string_view untilName) {
    SlotValues values;
    if (rule.sourceFilter == SourceFilter::EnvironmentOnly) {
        values.who = L("mapnotes.who.environment");
    } else {
        values.who = rule.creature_name.empty() ? std::string(L("mapnotes.who.any")) : rule.creature_name;
    }
    values.spell = spellName.empty() ? std::to_string(rule.spell_id) : std::string(spellName);
    values.shape = L(shapePhraseKey(rule.shape));
    values.place = L(placeKey(rule.anchor));
    values.time = rule.durationType == AnnotationDuration::Encounter ? std::string(L("mapnotes.whole_pull_time"))
                                                                    : secondsText(rule.durationMs);
    values.actor = rule.actorNameFilter.empty() ? std::string(L("mapnotes.actor.any")) : rule.actorNameFilter;
    values.interval = secondsText(rule.trailIntervalMs);
    if (rule.endsOnEvent()) values.until = untilText(rule, untilName);
    const auto& d = rule.dimensions;
    switch (rule.shape) {
        case AnnotationShape::Donut:
            values.r = yardsText(d[0]);
            values.hollow = yardsText(d[1]);
            break;
        case AnnotationShape::Cone:
            values.len = yardsText(d[0]);
            values.angle = degreesText(d[1]);
            break;
        case AnnotationShape::Rectangle:
            values.w = yardsText(d[0]);
            values.len = yardsText(d[1]);
            break;
        case AnnotationShape::Line:
            values.len = yardsText(d[0]);
            values.w = yardsText(d[1]);
            break;
        case AnnotationShape::Star:
            values.r = yardsText(d[0]);
            values.points = std::to_string(rule.pointCount);
            break;
        case AnnotationShape::Circle:
        default:
            values.r = yardsText(d[0]);
            break;
    }
    return values;
}

std::string_view slotValue(const SlotValues& values, std::string_view name) {
    if (name == "who") return values.who;
    if (name == "spell") return values.spell;
    if (name == "shape") return values.shape;
    if (name == "place") return values.place;
    if (name == "time") return values.time;
    if (name == "actor") return values.actor;
    if (name == "interval") return values.interval;
    if (name == "r") return values.r;
    if (name == "hollow") return values.hollow;
    if (name == "len") return values.len;
    if (name == "angle") return values.angle;
    if (name == "w") return values.w;
    if (name == "points") return values.points;
    if (name == "until") return values.until;
    return {};
}

void RuleSentence::update(const AutoAnnotationTrigger& rule, std::string_view spellName, bool suggestion,
                          std::string_view untilName) {
    // What the words depend on, and the language (its strings move with it)
    uint64_t key = mix(0, static_cast<uint64_t>(rule.timing));
    key = mix(key, static_cast<uint64_t>(rule.anchor));
    key = mix(key, static_cast<uint64_t>(rule.shape));
    key = mix(key, static_cast<uint64_t>(rule.sourceFilter));
    key = mix(key, static_cast<uint64_t>(rule.durationType));
    key = mix(key, static_cast<uint64_t>(rule.durationMs));
    key = mix(key, static_cast<uint64_t>(rule.trailIntervalMs));
    key = mix(key, rule.pointCount);
    key = mix(key, rule.spell_id);
    for (const float d : rule.dimensions) key = mix(key, floatBits(d));
    key = mixText(key, rule.creature_name);
    key = mixText(key, rule.actorNameFilter);
    key = mixText(key, spellName);
    key = mix(key, rule.untilSpellId);
    key = mix(key, static_cast<uint64_t>(rule.untilEvent));
    key = mix(key, static_cast<uint64_t>(rule.untilMatch));
    key = mixText(key, untilName);
    key = mix(key, suggestion ? 1u : 2u);
    key = mix(key, static_cast<uint64_t>(LocalizationManager::instance().getLocale()));
    key = mixText(key, L(ruleTemplateKey(rule.timing, suggestion)));
    key = mix(key, readsUntil(rule, suggestion) ? 3u : 4u);
    if (key == key_ && count_ > 0) return;
    key_ = key;

    template_ = ruleTemplate(rule, suggestion);
    values_ = slotValues(rule, spellName, untilName);
    count_ = awlui::format::TemplateRuns(template_, lookUpSlot, &values_, runs_.data(), static_cast<int>(runs_.size()),
                                         buf_.data(), buf_.size());
    plain_.clear();
    for (int i = 0; i < count_; ++i) plain_.append(runs_[static_cast<size_t>(i)].text);
    layout_ = awlui::SentenceLayout{};
}

}  // namespace map_notes
