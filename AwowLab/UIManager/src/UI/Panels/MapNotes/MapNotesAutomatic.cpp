// Map notes, Automatic: the rules that draw a boss ability's effects each
// time it happens, the log's suggestions over them, and the selected rule
// opened as a sentence of controls.
#include "UI/Panels/MapNotes/MapNotesPanel.h"
#include "MapNotesShared.h"

#include "AutoAnnotationTriggerManager.h"
#include "AwlUI/Components.h"
#include "AwlUI/Fields.h"
#include "AwlUI/Format.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Ledger.h"
#include "AwlUI/Text.h"
#include "AwlUI/Widgets.h"
#include "BossSpellRule.h"
#include "Core/CurrentEncounter.h"
#include "Core/LocalizationManager.h"
#include "Database/SpellCastDatabase.h"
#include "UI/Panels/Navigation/BossTimerStrip.h"
#include "UI/SpellIconLoader.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace {

namespace T = awlui::theme;
using awlui::TextRole;

constexpr float kCheckX = 10.0f;
constexpr float kIconX = 24.0f;
constexpr float kTextX = 50.0f;
constexpr float kCountWidth = 40.0f;
constexpr float kRowMin = 32.0f;
constexpr float kEditorPad = 10.0f;
constexpr float kNumberWidth = 76.0f;
constexpr double kAddedSeconds = 0.6;

// A kind of event, as the editor's event slot offers it. Two kinds that
// differ only in how long they draw (once, or while the aura lasts) are one
// choice; the time slot picks between them.
struct EventChoice {
    const char* key;
    TriggerTiming timing;
    bool beginner;
};
constexpr EventChoice kSpellEvents[] = {
    {"mapnotes.event.casts", TriggerTiming::OnCastSuccess, true},
    {"mapnotes.event.starts", TriggerTiming::OnCastStart, true},
    {"mapnotes.event.debuffs", TriggerTiming::DuringDebuff, true},
    {"mapnotes.event.hits", TriggerTiming::OnDamage, true},
    {"mapnotes.event.keeps_casting", TriggerTiming::DuringCast, false},
    {"mapnotes.event.hurts", TriggerTiming::OnDamageTaken, false},
    {"mapnotes.event.debuff_ends", TriggerTiming::OnDebuffEnd, false},
    {"mapnotes.event.fixates", TriggerTiming::Fixate, false},
    {"mapnotes.event.tethers", TriggerTiming::Tether, false},
    {"mapnotes.event.gains", TriggerTiming::DuringBuff, false},
    {"mapnotes.event.loses", TriggerTiming::OnBuffEnd, false},
};
constexpr EventChoice kActorEvents[] = {
    {"mapnotes.event.is_around", TriggerTiming::ActorFollow, false},
    {"mapnotes.event.walks", TriggerTiming::ActorTrail, false},
    {"mapnotes.event.appears", TriggerTiming::ActorSpawn, false},
    {"mapnotes.event.dies", TriggerTiming::ActorDeath, false},
};

// The choice a timing shows as
TriggerTiming eventFamily(TriggerTiming timing) {
    if (timing == TriggerTiming::OnDebuffApplied) return TriggerTiming::DuringDebuff;
    if (timing == TriggerTiming::OnBuffApplied) return TriggerTiming::DuringBuff;
    return timing;
}

// A timing that can draw once or for as long as its aura stays
bool hasOnceAndLasting(TriggerTiming timing) {
    const TriggerTiming family = eventFamily(timing);
    return family == TriggerTiming::DuringDebuff || family == TriggerTiming::DuringBuff;
}

bool lastsByItself(TriggerTiming timing) {
    return timing == TriggerTiming::DuringDebuff || timing == TriggerTiming::DuringBuff ||
           timing == TriggerTiming::Fixate || timing == TriggerTiming::Tether || timing == TriggerTiming::ActorFollow;
}

constexpr TriggerAnchor kPlaces[] = {TriggerAnchor::Target, TriggerAnchor::Caster, TriggerAnchor::CasterFacing,
                                     TriggerAnchor::TargetFacing, TriggerAnchor::SourceToTarget};

constexpr AnnotationVisualStyle kStyles[] = {AnnotationVisualStyle::Solid, AnnotationVisualStyle::Striped,
                                             AnnotationVisualStyle::Hatched, AnnotationVisualStyle::RippleRings,
                                             AnnotationVisualStyle::Swirl};
constexpr const char* kStyleKeys[] = {"common.solid", "common.striped", "common.hatched",
                                      "mapnotes.style.ripples", "mapnotes.style.swirl"};

int roundToInt(float value) {
    return static_cast<int>(std::lround(value));
}

// A combo in a sentence is as wide as its current choice, so the sentence
// reads on as few lines as it can; its list is as wide as it needs
awlui::ComboSpec slotCombo(const awlui::ComboItem* items, int count, int current, bool glyph = false) {
    awlui::ComboSpec spec;
    const char* label = current >= 0 && current < count && items[current].label ? items[current].label : "";
    spec.width = awlui::ButtonWidth(label, awlui::ButtonSize::Md, glyph, true);
    return spec;
}

std::string lowered(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

// Free settings a rule uses, named for the line Beginner shows over them
std::string freeSettingsUsed(const AutoAnnotationTrigger& rule) {
    std::vector<std::string> parts;
    if (rule.offsetX != 0.0f || rule.offsetY != 0.0f) parts.emplace_back(L("mapnotes.uses.offset"));
    if (rule.leadTimeMs != 0) {
        parts.push_back(LF("mapnotes.uses.lead_fmt", map_notes::secondsText(rule.leadTimeMs).c_str()));
    }
    if (rule.minStacks != 0 || rule.maxStacks != 0 || rule.stackColorCount != 0) {
        parts.emplace_back(L("mapnotes.uses.stacks"));
    }
    if (rule.visualStyle != AnnotationVisualStyle::Solid) {
        for (size_t i = 0; i < std::size(kStyles); ++i) {
            if (kStyles[i] == rule.visualStyle) parts.push_back(lowered(L(kStyleKeys[i])));
        }
    }
    if (rule.enableEdgeFade || rule.enableGlow || rule.enableOutline || rule.enableGradient) {
        parts.emplace_back(L("mapnotes.uses.edges"));
    }
    if (rule.useSecondaryColor || rule.useInnerZoneColor) parts.emplace_back(L("mapnotes.uses.colours"));
    if (rule.motion.type != AnnotationMotionType::None) parts.emplace_back(L("mapnotes.uses.motion"));
    if (rule.fansOut()) parts.emplace_back(L("mapnotes.uses.copies"));
    if (rule.estimate) parts.emplace_back(L("mapnotes.uses.estimate"));
    if (rule.ignoreEarlyPullCasts) parts.emplace_back(L("mapnotes.uses.skips_early"));
    if (rule.isNegation) parts.emplace_back(L("mapnotes.uses.clears"));
    if (rule.endsOnEvent()) parts.emplace_back(L("mapnotes.uses.until"));
    if (rule.dimensions[3] != 0.0f && rule.shape != AnnotationShape::Circle && rule.shape != AnnotationShape::Donut) {
        parts.emplace_back(L("mapnotes.uses.rotation"));
    }
    if (rule.timing == TriggerTiming::DuringCast && rule.castExtendMs != 0) parts.emplace_back(L("mapnotes.uses.extend"));
    std::string text;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i) text += ", ";
        text += parts[i];
    }
    return text;
}

// The rule as it would draw with a new event chosen
void chooseEvent(AutoAnnotationTrigger& rule, TriggerTiming chosen) {
    const bool actor = AutoAnnotationTrigger::isActorTiming(chosen);
    if (actor && rule.actorNameFilter.empty()) rule.actorNameFilter = rule.creature_name;
    rule.category = actor ? TriggerCategory::Actor : TriggerCategory::Spell;
    // The aura events keep how long they drew when the family stays the same
    if (eventFamily(rule.timing) == chosen && hasOnceAndLasting(chosen)) return;
    rule.timing = chosen;
    if (lastsByItself(chosen)) return;
    if (rule.durationMs <= 0) rule.durationMs = 6000;
}

}  // namespace

// What the editor's slots need while its sentence is drawn
struct MapNotesPanel::EditorContext {
    MapNotesPanel* panel = nullptr;
    AutoAnnotationTrigger* rule = nullptr;
    bool beginner = true;
    bool changed = false;
    std::vector<std::string> casters;   // for {who} and {actor}
};

bool MapNotesPanel::editorSlot(std::string_view name, void* user) {
    auto& ctx = *static_cast<EditorContext*>(user);
    AutoAnnotationTrigger& rule = *ctx.rule;
    const float s = awlui::Scale();

    const auto number = [&](const char* id, float* value, int lo, int hi, const char* suffix) {
        int32_t whole = roundToInt(*value);
        awlui::NumberSpec spec;
        spec.lo = lo;
        spec.hi = hi;
        spec.suffix = suffix;
        awlui::SentenceSlot(kNumberWidth * s);
        if (awlui::NumberField(id, &whole, spec, kNumberWidth * s)) {
            *value = static_cast<float>(whole);
            ctx.changed = true;
        }
        return true;
    };

    if (name == "who" || name == "actor") {
        const bool actor = name == "actor";
        std::string& field = actor ? rule.actorNameFilter : rule.creature_name;
        std::vector<std::string> names = ctx.casters;
        if (!field.empty() && std::find(names.begin(), names.end(), field) == names.end()) names.push_back(field);
        std::vector<awlui::ComboItem> items;
        items.push_back({actor ? L("mapnotes.actor.every") : L("mapnotes.who.any")});
        for (const std::string& n : names) items.push_back({n.c_str()});
        const bool environment = !actor && !ctx.beginner;
        if (environment) items.push_back({L("mapnotes.who.environment")});
        int current = 0;
        if (!actor && rule.sourceFilter == SourceFilter::EnvironmentOnly && environment) {
            current = static_cast<int>(items.size()) - 1;
        } else if (!field.empty()) {
            const auto it = std::find(names.begin(), names.end(), field);
            current = 1 + static_cast<int>(it - names.begin());
        }
        const awlui::ComboSpec spec = slotCombo(items.data(), static_cast<int>(items.size()), current);
        awlui::SentenceSlot(spec.width);
        if (awlui::Combo("##who", &current, items.data(), static_cast<int>(items.size()), spec)) {
            if (environment && current == static_cast<int>(items.size()) - 1) {
                rule.sourceFilter = SourceFilter::EnvironmentOnly;
                field.clear();
            } else {
                if (!actor && rule.sourceFilter == SourceFilter::EnvironmentOnly) rule.sourceFilter = SourceFilter::Any;
                field = current == 0 ? std::string() : names[static_cast<size_t>(current - 1)];
            }
            ctx.changed = true;
        }
        return true;
    }

    if (name == "event") {
        std::vector<awlui::ComboItem> items;
        std::vector<TriggerTiming> timings;
        const bool actorRule = rule.category == TriggerCategory::Actor;
        const TriggerTiming family = eventFamily(rule.timing);
        for (const EventChoice& choice : kSpellEvents) {
            if (actorRule) break;
            if (ctx.beginner && !choice.beginner && choice.timing != family) continue;
            items.push_back({L(choice.key)});
            timings.push_back(choice.timing);
        }
        if (!ctx.beginner || actorRule) {
            if (!actorRule) {
                awlui::ComboItem caption;
                caption.label = L("common.units");
                caption.caption = true;
                items.push_back(caption);
                timings.push_back(TriggerTiming::ActorFollow);
            }
            for (const EventChoice& choice : kActorEvents) {
                items.push_back({L(choice.key)});
                timings.push_back(choice.timing);
            }
            if (actorRule && !ctx.beginner) {
                awlui::ComboItem caption;
                caption.label = L("mapnotes.event.abilities");
                caption.caption = true;
                items.push_back(caption);
                timings.push_back(TriggerTiming::OnCastSuccess);
                for (const EventChoice& choice : kSpellEvents) {
                    items.push_back({L(choice.key)});
                    timings.push_back(choice.timing);
                }
            }
        }
        int current = 0;
        for (size_t i = 0; i < timings.size(); ++i) {
            if (!items[i].caption && timings[i] == family) current = static_cast<int>(i);
        }
        const awlui::ComboSpec spec = slotCombo(items.data(), static_cast<int>(items.size()), current);
        awlui::SentenceSlot(spec.width);
        if (awlui::Combo("##event", &current, items.data(), static_cast<int>(items.size()), spec)) {
            chooseEvent(rule, timings[static_cast<size_t>(current)]);
            ctx.changed = true;
        }
        return true;
    }

    if (name == "spell") {
        const bool picked = rule.spell_id != 0;
        const std::string label = picked ? ctx.panel->spellNameOf(rule.spell_id) : std::string(L("mapnotes.pick_ability"));
        const float w = awlui::ButtonWidth(label.c_str(), awlui::ButtonSize::Md, false, true);
        awlui::SentenceSlot(w);
        const std::string id = label + "##spell";
        if (ctx.panel->focusNewRuleSpell_ && ctx.panel->newRule_ && ctx.rule == &*ctx.panel->newRule_) {
            awlui::FocusNext();
            ctx.panel->focusNewRuleSpell_ = false;
        }
        if (awlui::Button(id.c_str(), awlui::ButtonVariant::Secondary, awlui::ButtonSize::Md, ImVec2(w, 0), nullptr, true)) {
            ctx.panel->pickerAnchorMin_ = awlui::LastItemMin();
            ctx.panel->pickerAnchorMax_ = awlui::LastItemMax();
            ctx.panel->pickerRule_ = ctx.panel->newRule_ && ctx.rule == &*ctx.panel->newRule_ ? 0 : rule.id;
            ctx.panel->pickerSearch_[0] = '\0';
            ctx.panel->pickerJustOpened_ = true;
            // Opened where the picker is drawn: the slot's ids would hide it
            ctx.panel->openPickerNext_ = true;
        }
        if (!picked) awlui::ItemTooltip(L("mapnotes.pick_ability_first"));
        return true;
    }

    if (name == "shape") {
        static const AnnotationShape shapes[] = {AnnotationShape::Circle, AnnotationShape::Donut,
                                                 AnnotationShape::Cone, AnnotationShape::Rectangle,
                                                 AnnotationShape::Line, AnnotationShape::Star};
        awlui::ComboItem items[6];
        int current = 0;
        for (int i = 0; i < 6; ++i) {
            items[i].label = L(map_notes::shapePhraseKey(shapes[i]));
            items[i].glyph = awlui::ShapeGlyphFn;
            items[i].glyphKind = static_cast<int>(shapes[i]);
            items[i].glyphColour = awlui::ToU32(map_notes_ui::toColour(rule.color));
            if (shapes[i] == rule.shape) current = i;
        }
        const awlui::ComboSpec spec = slotCombo(items, 6, current, true);
        awlui::SentenceSlot(spec.width);
        if (awlui::Combo("##shape", &current, items, 6, spec)) {
            map_notes::changeShape(rule, shapes[current]);
            ctx.changed = true;
        }
        return true;
    }

    // The size's numbers, by shape
    const char* yd = L("mapnotes.unit.yd");
    if (name == "r") return number("##r", &rule.dimensions[0], 1, 100, yd);
    if (name == "hollow") return number("##hollow", &rule.dimensions[1], 0, 100, yd);
    if (name == "len") {
        return number("##len", rule.shape == AnnotationShape::Rectangle ? &rule.dimensions[1] : &rule.dimensions[0], 1,
                      200, yd);
    }
    if (name == "w") {
        return number("##w", rule.shape == AnnotationShape::Rectangle ? &rule.dimensions[0] : &rule.dimensions[1], 1,
                      100, yd);
    }
    if (name == "angle") return number("##angle", &rule.dimensions[1], 5, 360, L("mapnotes.unit.deg"));
    if (name == "points") {
        float points = rule.pointCount;
        number("##points", &points, 3, 12, nullptr);
        rule.pointCount = static_cast<uint8_t>(std::clamp(roundToInt(points), 3, 12));
        return true;
    }

    if (name == "colour") {
        ImVec4 colour = map_notes_ui::toColour(rule.color);
        awlui::ColourPreset presets[1];
        const char* names[map_notes_ui::kNoteColourCount];
        for (int i = 0; i < map_notes_ui::kNoteColourCount; ++i) names[i] = L(map_notes_ui::kNoteColourKeys[i]);
        presets[0].label = L("common.notes");
        presets[0].colours = map_notes_ui::kNoteColours;
        presets[0].names = names;
        presets[0].count = map_notes_ui::kNoteColourCount;
        awlui::ColourSwatchSpec spec;
        spec.presets = presets;
        spec.presetCount = 1;
        spec.alpha = true;
        spec.tooltip = L("common.colour");
        awlui::SentenceSlot(T::SwatchSize * s, T::SwatchSize * s);
        if (awlui::ColourSwatch("##colour", &colour, spec).changed) {
            rule.color = map_notes_ui::fromColour(colour);
            ctx.changed = true;
        }
        return true;
    }

    if (name == "place") {
        awlui::ComboItem items[std::size(kPlaces)];
        int current = 0;
        for (size_t i = 0; i < std::size(kPlaces); ++i) {
            items[i].label = L(map_notes::placeKey(kPlaces[i]));
            if (kPlaces[i] == rule.anchor) current = static_cast<int>(i);
        }
        const awlui::ComboSpec spec = slotCombo(items, static_cast<int>(std::size(kPlaces)), current);
        awlui::SentenceSlot(spec.width);
        if (awlui::Combo("##place", &current, items, static_cast<int>(std::size(kPlaces)), spec)) {
            rule.anchor = kPlaces[current];
            ctx.changed = true;
        }
        return true;
    }

    if (name == "time") {
        const bool onceOrLasting = hasOnceAndLasting(rule.timing);
        if (lastsByItself(rule.timing) && !onceOrLasting) {
            awlui::SentenceText(L("mapnotes.time.lasts"));
            return true;
        }
        // How long: for a while, while the aura stays, or the whole pull (Free)
        std::vector<awlui::ComboItem> items;
        std::vector<int> kinds;   // 0 for a while, 1 while it lasts, 2 whole pull
        items.push_back({L("mapnotes.time.for")});
        kinds.push_back(0);
        if (onceOrLasting) {
            items.push_back({L("mapnotes.time.lasts")});
            kinds.push_back(1);
        }
        if (!ctx.beginner || rule.durationType == AnnotationDuration::Encounter) {
            items.push_back({L("mapnotes.time.whole")});
            kinds.push_back(2);
        }
        int kind = 0;
        if (lastsByItself(rule.timing)) kind = 1;
        else if (rule.durationType == AnnotationDuration::Encounter) kind = 2;
        int current = 0;
        for (size_t i = 0; i < kinds.size(); ++i) {
            if (kinds[i] == kind) current = static_cast<int>(i);
        }
        if (items.size() > 1) {
            const awlui::ComboSpec spec = slotCombo(items.data(), static_cast<int>(items.size()), current);
            awlui::SentenceSlot(spec.width);
            if (awlui::Combo("##time_kind", &current, items.data(), static_cast<int>(items.size()), spec)) {
                const int chosen = kinds[static_cast<size_t>(current)];
                const TriggerTiming family = eventFamily(rule.timing);
                if (onceOrLasting) {
                    const bool debuff = family == TriggerTiming::DuringDebuff;
                    rule.timing = chosen == 1 ? family
                                              : (debuff ? TriggerTiming::OnDebuffApplied : TriggerTiming::OnBuffApplied);
                }
                rule.durationType = chosen == 2 ? AnnotationDuration::Encounter : AnnotationDuration::Timed;
                if (rule.durationMs <= 0) rule.durationMs = 6000;
                ctx.changed = true;
            }
        } else {
            awlui::SentenceText(L("mapnotes.time.for"));
        }
        if (kind == 0) {
            int32_t seconds = std::max(1, (rule.durationMs + 500) / 1000);
            awlui::NumberSpec spec;
            spec.lo = 1;
            spec.hi = 600;
            spec.suffix = L("mapnotes.unit.s");
            awlui::SentenceSlot(kNumberWidth * s);
            if (awlui::NumberField("##seconds", &seconds, spec, kNumberWidth * s)) {
                rule.durationMs = seconds * 1000;
                ctx.changed = true;
            }
        }
        return true;
    }
    return false;
}

// --- The tab ---------------------------------------------------------------------

void MapNotesPanel::renderAutomatic(float x0, float top, float width, float bottom) {
    (void)top;
    (void)bottom;
    const float s = awlui::Scale();
    AutoAnnotationTriggerManager* rules = owners_.rules;
    if (!rules) return;

    // A value dragged in the editor is written once the button is let go
    if (pendingSave_ && !awlui::MouseDown()) {
        rules->saveToFile();
        pendingSave_ = false;
    }

    // The log's suggestions for abilities no rule covers
    const std::vector<const boss_roles::BossAbility*> suggestions = openSuggestions();
    if (!suggestions.empty() || (owners_.loading && !rolesReady_)) {
        // Folded to their line in a short window (1280x720 and under), until the user says
        if (!suggestionsFoldSet_) suggestionsFolded_ = bodyHeight_ < 480.0f * s;
        renderSuggestions(x0, width, suggestionsFolded_);
        awlui::Gap(8.0f * s);
    }
    if (rolesReady_ && !roles_.hasPositions && !suggestions.empty()) {
        awlui::MoveTo(ImVec2(x0, awlui::Cursor().y));
        awlui::Paragraph(TextRole::Muted, L("mapnotes.no_positions"), width, awlui::LineHeight(TextRole::Body) + 2.0f * s);
        awlui::Gap(8.0f * s);
    }

    // Dismissed ones, brought back on request
    if (showDismissed_ && !rules->dismissed().empty()) {
        awlui::MoveTo(ImVec2(x0, awlui::Cursor().y));
        awlui::SectionCaption(L("mapnotes.dismissed"), nullptr, T::TextMuted, width);
        const std::vector<uint32_t> dismissed = rules->dismissed();
        for (uint32_t spellId : dismissed) {
            awlui::PushId(static_cast<int>(spellId));
            awlui::MoveTo(ImVec2(x0, awlui::Cursor().y));
            if (awlui::NoteLine("##dismissed", nullptr, spellNameOf(spellId).c_str(), false, L("mapnotes.bring_back"),
                                width)) {
                rules->undismiss(spellId);
            }
            awlui::PopId();
        }
        awlui::Gap(8.0f * s);
    }

    // A rule being made
    if (newRule_) {
        awlui::MoveTo(ImVec2(x0, awlui::Cursor().y));
        renderRuleEditor(*newRule_, x0, width, true);
        awlui::Gap(8.0f * s);
    }

    // The rules, by who casts them: bosses first, in the order first seen;
    // the ones for abilities not in this pull last
    // Kept by id: a rule added or deleted from a row moves the others
    struct Group {
        std::string name;
        std::vector<uint64_t> rules;
        int order = 0;
    };
    std::vector<Group> groups;
    std::unordered_map<std::string, int> casterOrder;
    if (owners_.enemyCasts) {
        std::vector<const EnemyCasts*> enemies;
        for (const EnemyCasts& enemy : *owners_.enemyCasts) enemies.push_back(&enemy);
        std::stable_sort(enemies.begin(), enemies.end(), [](const EnemyCasts* a, const EnemyCasts* b) {
            if (a->isBoss != b->isBoss) return a->isBoss;
            return a->firstSeenMs < b->firstSeenMs;
        });
        for (size_t i = 0; i < enemies.size(); ++i) casterOrder.emplace(enemies[i]->name, static_cast<int>(i));
    }
    const auto inPull = [&](uint32_t spellId) {
        if (owners_.enemyCasts) {
            for (const EnemyCasts& enemy : *owners_.enemyCasts) {
                for (const EnemyCasts::Spell& spell : enemy.spells) {
                    if (spell.spellId == spellId) return true;
                }
            }
        }
        if (owners_.enemies) {
            for (const HostileCreatureSpells& enemy : *owners_.enemies) {
                for (const auto* list : {&enemy.spell_ids, &enemy.debuff_ids, &enemy.damage_ids, &enemy.buff_ids}) {
                    if (std::find(list->begin(), list->end(), spellId) != list->end()) return true;
                }
            }
        }
        return roles_.find(spellId) != nullptr;
    };
    const std::string notInPull = L("common.not_in_this_pull");
    for (const AutoAnnotationTrigger& rule : rules->getTriggers()) {
        std::string name;
        int order = 100000;
        if (rule.category == TriggerCategory::Actor) {
            name = L("common.units");
            order = 50000;
        } else if (!inPull(rule.spell_id)) {
            name = notInPull;
            order = 200000;
        } else if (rule.creature_name.empty()) {
            name = L("mapnotes.any_enemy");
            order = 90000;
        } else {
            name = rule.creature_name;
            const auto it = casterOrder.find(name);
            order = it != casterOrder.end() ? it->second : 60000;
        }
        auto group = std::find_if(groups.begin(), groups.end(), [&](const Group& g) { return g.name == name; });
        if (group == groups.end()) {
            groups.push_back({name, {}, order});
            group = groups.end() - 1;
        }
        group->rules.push_back(rule.id);
    }
    std::stable_sort(groups.begin(), groups.end(), [](const Group& a, const Group& b) { return a.order < b.order; });

    if (groups.empty() && !newRule_) {
        const ImVec2 at = awlui::Cursor();
        if (suggestions.empty()) {
            const ImVec2 full(at.x + width, std::max(at.y + 160.0f * s, bottom - 8.0f * s));
            // Leaves room under it for the fight's spells
            const ImVec2 max(at.x + width, undrawnSpells().empty() ? full.y : at.y + 120.0f * s);
            if (awlui::EmptyNote("##auto_empty", L("mapnotes.empty.auto"), L("mapnotes.empty.auto_hint"),
                                 L("mapnotes.add_rule"), ImVec2(at.x, at.y), max)) {
                openNewRule(0, {});
            }
            awlui::MoveTo(ImVec2(at.x, max.y));
        } else {
            awlui::Paragraph(TextRole::Muted, L("mapnotes.no_rules"), width, awlui::LineHeight(TextRole::Body) + 2.0f * s);
        }
    }

    for (const Group& group : groups) {
        awlui::MoveTo(ImVec2(x0, awlui::Cursor().y));
        const std::string count = group.rules.size() == 1 ? std::string(L("mapnotes.rules_one"))
                                                          : LF("mapnotes.rules_fmt", static_cast<int>(group.rules.size()));
        awlui::SectionCaption(group.name.c_str(), count.c_str(), T::TextMuted, width);
        for (const uint64_t ruleId : group.rules) {
            const AutoAnnotationTrigger* found = rules->getTrigger(ruleId);
            if (!found) continue;
            AutoAnnotationTrigger rule = *found;
            awlui::MoveTo(ImVec2(x0, awlui::Cursor().y));
            if (rule.id == selectedRule_ && !newRule_) {
                editorChanged_ = false;
                renderRuleEditor(rule, x0, width, false);
                // Unless the editor deleted it; a value still being dragged
                // is written to the file once it is let go
                if (rules->getTrigger(rule.id) && editorChanged_) {
                    if (awlui::MouseDown()) {
                        rules->updateTriggerUnsaved(rule);
                        pendingSave_ = true;
                    } else {
                        commitRule(rule);
                    }
                }
                editorChanged_ = false;
                continue;
            }
            renderRuleRow(rule, x0, width);
        }
        awlui::Gap(6.0f * s);
    }

    renderSpellList(x0, width);

    if (rules->lastSaveFailed()) {
        awlui::MoveTo(ImVec2(x0, awlui::Cursor().y));
        awlui::TextIn(TextRole::Body, T::Danger, L("mapnotes.save_failed"), true);
        if (awlui::Button(L("common.try_again"), awlui::ButtonVariant::Link)) {
            rules->markDirty();
            rules->saveToFile();
        }
    }

    // The menu of a rule row
    if (awlui::BeginContextMenu("##mapnotes_rule_menu")) {
        const AutoAnnotationTrigger* rule = rules->getTrigger(menuRule_);
        if (!rule) {
            awlui::CloseContextMenu("##mapnotes_rule_menu");
        } else {
            const uint64_t id = rule->id;  // a copy made below can move the rules
            const std::string name = spellNameOf(rule->spell_id);
            awlui::MenuSubjectSpec subject;
            subject.name = rule->category == TriggerCategory::Actor ? rule->actorNameFilter.c_str() : name.c_str();
            awlui::MenuSubject(subject);
            if (awlui::MenuItem(L("common.edit"), "Enter")) openRule(rule->id);
            if (awlui::MenuItem(L(rule->enabled ? "mapnotes.rule_menu.turn_off" : "mapnotes.rule_menu.turn_on"), "Space")) {
                rules->toggleTrigger(rule->id);
            }
            if (awlui::MenuItem(L("mapnotes.rule_menu.duplicate"))) {
                const uint64_t copy = addRule(*rule);
                selectedRule_ = copy;
            }
            awlui::MenuSeparator();
            awlui::MenuItemSpec del;
            del.label = L("mapnotes.rule_menu.delete");
            del.style = awlui::MenuItemStyle::Danger;
            del.keepOpen = true;
            if (awlui::MenuItem(del)) menuConfirmDelete_ = true;
            if (menuConfirmDelete_) {
                const std::string question = LF("mapnotes.confirm.delete_rule_fmt", drawCount(id));
                const awlui::ConfirmResult answer =
                    awlui::MenuConfirm("##delete_rule", question.c_str(), L("common.delete"), L("btn.keep"));
                if (answer == awlui::ConfirmResult::Confirmed) {
                    if (selectedRule_ == id) selectedRule_ = 0;
                    rules->removeTrigger(id);
                }
                if (answer != awlui::ConfirmResult::None) menuConfirmDelete_ = false;
            }
        }
        awlui::EndContextMenu();
    } else {
        menuConfirmDelete_ = false;
    }
}

void MapNotesPanel::renderSuggestions(float x0, float width, bool folded) {
    const float s = awlui::Scale();
    const std::vector<const boss_roles::BossAbility*> suggestions = openSuggestions();
    const char* addAll = L("mapnotes.add_all");
    const float addAllW = awlui::ButtonWidth(addAll, awlui::ButtonSize::Sm, false, false, awlui::ButtonVariant::Link);

    // The caption, its fold chevron, and Add all
    const ImVec2 head = awlui::Cursor();
    const float headH = 26.0f * s;
    awlui::MoveTo(ImVec2(x0, head.y));
    if (awlui::IconButton("##fold_suggestions", folded ? awlui::icons::ChevronRight : awlui::icons::ChevronDown,
                          nullptr, false)) {
        suggestionsFolded_ = !folded;
        suggestionsFoldSet_ = true;
    }
    const float captionX = x0 + 30.0f * s;
    const std::string count = std::to_string(suggestions.size());
    awlui::MoveTo(ImVec2(captionX, head.y + (28.0f * s - headH) * 0.5f + 4.0f * s));
    awlui::SectionCaption(L("common.suggested_from_this_pull"), suggestions.empty() ? nullptr : count.c_str(), T::TextMuted,
                          width - (captionX - x0) - addAllW - 10.0f * s);
    if (!suggestions.empty()) {
        awlui::MoveTo(ImVec2(x0 + width - addAllW, head.y + 3.0f * s));
        if (awlui::Button(addAll, awlui::ButtonVariant::Link, awlui::ButtonSize::Sm)) {
            for (const boss_roles::BossAbility* ability : suggestions) addRule(ruleFromSuggestion(*ability));
        }
    }
    awlui::MoveTo(ImVec2(x0, head.y + 30.0f * s));
    if (owners_.loading && !rolesReady_) {
        awlui::Spinner(L("mapnotes.reading"));
        return;
    }
    if (folded) return;

    for (const boss_roles::BossAbility* ability : suggestions) {
        awlui::PushId(static_cast<int>(ability->spellId));
        const AutoAnnotationTrigger rule = ruleFromSuggestion(*ability);
        map_notes::RuleSentence& sentence = sentenceFor(rule, true);
        const ImVec2 at = awlui::Cursor();
        const float lineW = width - 8.0f * s;
        const float textH =
            awlui::SentenceRunsHeight(sentence.runs(), sentence.count(), lineW, TextRole::Body, sentence.layout());
        const std::string evidence = map_notes_ui::evidenceText(*ability);
        const float blockH = 30.0f * s + textH + awlui::LineHeight(TextRole::Muted) + 10.0f * s;
        const ImVec2 blockMax(at.x + width, at.y + blockH);
        const bool hovered = awlui::MouseIn(at, blockMax);
        if (hovered) {
            awlui::FillRect(at, blockMax, awlui::RowHover(), T::RadiusControl * s);
            hoveredSpell_ = ability->spellId;
            previewRule(rule);
        }
        // Line 1: the ability, its role, Add and dismiss
        const float midY = at.y + 15.0f * s;
        const float icon = 20.0f * s;
        if (owners_.icons) {
            awlui::DrawImage(owners_.icons->getSpellIcon(ability->spellId), ImVec2(at.x + 4.0f * s, midY - icon * 0.5f),
                             ImVec2(at.x + 4.0f * s + icon, midY + icon * 0.5f));
        }
        const char* add = L("common.add");
        const float addW = awlui::ButtonWidth(add, awlui::ButtonSize::Sm);
        const float closeW = 24.0f * s;
        const std::string name = spellNameOf(ability->spellId);
        const std::string role = L(map_notes_ui::lookNameKey(map_notes_ui::lookForRole(ability->role)).c_str());
        const float roleW = awlui::TextWidth(TextRole::Caption, role.c_str()) + 12.0f * s;
        const float nameX = at.x + 4.0f * s + icon + 8.0f * s;
        const float nameRoom = std::max(at.x + width - addW - closeW - roleW - 24.0f * s - nameX, 20.0f * s);
        awlui::TextAt(ImVec2(nameX, midY - awlui::LineHeight(TextRole::Subheading) * 0.5f), TextRole::Subheading,
                      name.c_str(), nameRoom);
        const float chipX = nameX + std::min(awlui::TextWidth(TextRole::Subheading, name.c_str()), nameRoom) + 8.0f * s;
        const float chipH = awlui::LineHeight(TextRole::Caption) + 4.0f * s;
        awlui::FillRect(ImVec2(chipX, midY - chipH * 0.5f), ImVec2(chipX + roleW, midY + chipH * 0.5f), T::Surface3,
                        3.0f * s);
        awlui::TextAt(ImVec2(chipX + 6.0f * s, midY - awlui::LineHeight(TextRole::Caption) * 0.5f), TextRole::Caption,
                      role.c_str(), 0.0f, T::TextSecondary);
        awlui::MoveTo(ImVec2(at.x + width - closeW - addW - 6.0f * s, midY - 11.0f * s));
        if (awlui::Button(add, awlui::ButtonVariant::Secondary, awlui::ButtonSize::Sm)) {
            addRule(rule);
            clearPreview();
        }
        awlui::MoveTo(ImVec2(at.x + width - closeW, midY - 12.0f * s));
        if (awlui::IconButton("##dismiss", awlui::icons::Close, L("mapnotes.dismiss_tip"), false) && owners_.rules) {
            owners_.rules->dismiss(ability->spellId);
            clearPreview();
        }
        // Line 2: what it would draw; line 3: why
        awlui::SentenceRunsAt(ImVec2(at.x + 4.0f * s, at.y + 30.0f * s), sentence.runs(), sentence.count(), lineW,
                              TextRole::Body, false, sentence.layout());
        awlui::TextAt(ImVec2(at.x + 4.0f * s, at.y + 30.0f * s + textH), TextRole::Muted, evidence.c_str(), lineW);
        awlui::MoveTo(at);
        awlui::Reserve(ImVec2(width, blockH));
        awlui::LineH(ImVec2(at.x, at.y + blockH - 1.0f), width, T::Divider);
        awlui::PopId();
    }
}

// --- Every spell of the fight -----------------------------------------------------------

std::vector<const boss_spells::BossSpell*> MapNotesPanel::undrawnSpells() {
    const uint32_t encounter = captureEncounter_ != 0 ? captureEncounter_ : CurrentEncounter::instance().getId();
    // The pull's enemies are collected again as it loads: what they hold tells
    uint64_t key = encounter + 1;
    if (owners_.enemies) {
        for (const HostileCreatureSpells& enemy : *owners_.enemies) {
            key = key * 1099511628211ull ^ (enemy.spell_ids.size() * 3 + enemy.debuff_ids.size() * 5 +
                                            enemy.damage_ids.size() * 7 + enemy.buff_ids.size() * 11 + 1);
        }
    }
    if (guide_) key ^= 0x8000000000000000ull;
    if (key != spellsKey_) {
        spellsKey_ = key;
        std::vector<boss_spells::BossSpell> seen;
        if (owners_.enemies) {
            for (const HostileCreatureSpells& enemy : *owners_.enemies) {
                const auto add = [&](const std::vector<uint32_t>& ids, bool boss_spells::BossSpell::* how) {
                    for (uint32_t spellId : ids) {
                        boss_spells::BossSpell spell;
                        spell.spellId = spellId;
                        spell.caster = enemy.creature_name;
                        spell.*how = true;
                        seen.push_back(std::move(spell));
                    }
                };
                add(enemy.spell_ids, &boss_spells::BossSpell::cast);
                add(enemy.debuff_ids, &boss_spells::BossSpell::debuff);
                add(enemy.damage_ids, &boss_spells::BossSpell::hit);
                add(enemy.buff_ids, &boss_spells::BossSpell::buff);
            }
        }
        static const std::vector<boss_spells::BossSpell> none;
        const std::vector<boss_spells::BossSpell>* guide = &none;
        if (guide_) {
            if (const auto it = guide_->find(encounter); it != guide_->end()) guide = &it->second;
        }
        spells_ = boss_spells::listSpells(*guide, seen);
        if (owners_.loadSpells) {
            std::unordered_set<uint32_t> ids;
            for (const boss_spells::BossSpell& spell : *guide) ids.insert(spell.spellId);
            if (!ids.empty()) owners_.loadSpells(ids);
        }
    }

    const std::vector<const boss_roles::BossAbility*> suggested = openSuggestions();
    std::vector<const boss_spells::BossSpell*> open;
    for (const boss_spells::BossSpell& spell : spells_) {
        if (ruleForSpell(spell.spellId) || ruleForSpell(spell.drawnById)) continue;
        if (std::any_of(suggested.begin(), suggested.end(),
                        [&](const auto* ability) { return ability->spellId == spell.spellId; })) {
            continue;
        }
        open.push_back(&spell);
    }
    return open;
}

void MapNotesPanel::renderSpellList(float x0, float width) {
    const float s = awlui::Scale();
    const std::vector<const boss_spells::BossSpell*> undrawn = undrawnSpells();
    if (undrawn.empty()) return;

    // A caption that folds what is under it
    const auto foldCaption = [&](const char* id, const char* label, size_t count, bool* folded) {
        const ImVec2 at = awlui::Cursor();
        awlui::MoveTo(ImVec2(x0, at.y));
        if (awlui::IconButton(id, *folded ? awlui::icons::ChevronRight : awlui::icons::ChevronDown, nullptr, false)) {
            *folded = !*folded;
        }
        awlui::MoveTo(ImVec2(x0 + 30.0f * s, at.y + 5.0f * s));
        awlui::SectionCaption(label, std::to_string(count).c_str(), T::TextMuted, width - 30.0f * s);
        awlui::MoveTo(ImVec2(x0, at.y + 32.0f * s));
    };

    awlui::Gap(4.0f * s);
    foldCaption("##fold_spells", L("mapnotes.spells.title"), undrawn.size(), &spellsFolded_);
    if (spellsFolded_) return;
    awlui::Paragraph(TextRole::Muted, L("mapnotes.spells.hint"), width, awlui::LineHeight(TextRole::Body) + 2.0f * s);
    awlui::Gap(4.0f * s);
    awlui::MoveTo(ImVec2(x0, awlui::Cursor().y));
    awlui::SearchField("##find_spell", spellSearch_, sizeof(spellSearch_), L("mapnotes.spells.find"), width);
    awlui::Gap(4.0f * s);

    // By name, caster or spell id. A search opens the ones not in the pull too.
    const std::string search = lowered(spellSearch_);
    std::vector<const boss_spells::BossSpell*> seen;
    std::vector<const boss_spells::BossSpell*> unseen;
    for (const boss_spells::BossSpell* spell : undrawn) {
        if (!search.empty() && lowered(spellNameOf(spell->spellId)).find(search) == std::string::npos &&
            lowered(spell->caster).find(search) == std::string::npos &&
            std::to_string(spell->spellId).find(search) == std::string::npos) {
            continue;
        }
        (spell->seen() ? seen : unseen).push_back(spell);
    }
    const auto rows = [&](const std::vector<const boss_spells::BossSpell*>& spells) {
        // By caster, bosses first, then each where it first comes
        std::vector<std::string> casters;
        for (const boss_spells::BossSpell* spell : spells) {
            if (std::find(casters.begin(), casters.end(), spell->caster) == casters.end()) casters.push_back(spell->caster);
        }
        const auto isBoss = [&](const std::string& name) {
            return owners_.enemyCasts && std::any_of(owners_.enemyCasts->begin(), owners_.enemyCasts->end(),
                                                     [&](const EnemyCasts& e) { return e.isBoss && e.name == name; });
        };
        std::stable_partition(casters.begin(), casters.end(), isBoss);
        for (const std::string& caster : casters) {
            awlui::MoveTo(ImVec2(x0, awlui::Cursor().y));
            awlui::TextIn(TextRole::Subheading, T::TextPrimary, caster.empty() ? L("mapnotes.any_enemy") : caster.c_str());
            for (const boss_spells::BossSpell* spell : spells) {
                if (spell->caster != caster) continue;
                awlui::MoveTo(ImVec2(x0, awlui::Cursor().y));
                renderSpellRow(*spell, width);
            }
            awlui::Gap(6.0f * s);
        }
    };
    rows(seen);
    if (!unseen.empty()) {
        foldCaption("##fold_unseen", L("common.not_in_this_pull"), unseen.size(), &unseenFolded_);
        if (!unseenFolded_ || !search.empty()) rows(unseen);
    }
    if (seen.empty() && unseen.empty()) {
        awlui::Paragraph(TextRole::Muted, L("mapnotes.spells.no_match"), width, awlui::LineHeight(TextRole::Body));
    }
}

void MapNotesPanel::renderSpellRow(const boss_spells::BossSpell& spell, float width) {
    using boss_spells::SpellKind;
    const float s = awlui::Scale();
    const float rowH = 44.0f * s;
    // Under the ability that leads to it
    const float indent = spell.parentId != 0 ? 20.0f * s : 0.0f;

    // What it is: what the pull shows first, then what the game data says
    std::string detail;
    const auto part = [&detail](const char* text) {
        if (!detail.empty()) detail += " \xC2\xB7 ";
        detail += text;
    };
    if (spell.debuff || (!spell.seen() && spell.kind == SpellKind::Debuff)) part(L("mapnotes.spells.debuff"));
    if (spell.buff || (!spell.seen() && spell.kind == SpellKind::Buff)) part(L("mapnotes.spells.buff"));
    if (spell.wholeRaid || spell.kind == SpellKind::Raid) part(L("mapnotes.spells.raid"));
    else if (spell.kind == SpellKind::Tank) part(L("mapnotes.spells.tank"));
    else if (spell.kind == SpellKind::Target) part(L("mapnotes.spells.target"));
    else if (spell.kind == SpellKind::Script) part(L("mapnotes.spells.script"));
    else if (spell.kind == SpellKind::Unknown && detail.empty()) {
        part(L(spell.cast ? "mapnotes.spells.cast" : "mapnotes.spells.hit"));
    }
    if (spell.parentId != 0) part(LF("mapnotes.spells.from_fmt", spellNameOf(spell.parentId).c_str()).c_str());
    const bool canDraw = spell.logged || spell.seen();
    if (!canDraw) part(L("mapnotes.spells.not_logged"));

    const AutoAnnotationTrigger rule = map_notes::ruleForSpell(spell);
    char id[32];
    std::snprintf(id, sizeof(id), "##spell%u", spell.spellId);
    const awlui::RowState row = awlui::BeginRow(id, width, rowH, false);
    awlui::PushId(id);
    const bool ticked = awlui::CellCheck(row, "##on", indent + kCheckX * s, false,
                                         L(canDraw ? "mapnotes.draw_tip" : "mapnotes.spells.not_logged_tip"), canDraw);
    awlui::PopId();
    const float icon = 20.0f * s;
    if (owners_.icons && row.visible) awlui::CellIcon(row, indent + kIconX * s, owners_.icons->getSpellIcon(spell.spellId), icon);

    const float textX = row.min.x + indent + kTextX * s;
    const std::string number = std::to_string(spell.spellId);
    const float numberW = awlui::TextWidth(TextRole::NumberSmall, number.c_str());
    const float room = std::max(row.max.x - 6.0f * s - textX, 20.0f * s);
    const float nameY = row.min.y + 5.0f * s;
    awlui::TextAt(ImVec2(textX, nameY), TextRole::Body, spellNameOf(spell.spellId).c_str(),
                  std::max(room - numberW - 10.0f * s, 20.0f * s), canDraw ? T::TextPrimary : T::TextMuted);
    awlui::TextAt(ImVec2(row.max.x - 6.0f * s - numberW, nameY + 1.0f * s), TextRole::NumberSmall, number.c_str(), 0.0f,
                  T::TextMuted);
    awlui::TextAt(ImVec2(textX, row.max.y - 5.0f * s - awlui::LineHeight(TextRole::Caption)), TextRole::Caption,
                  detail.c_str(), room, T::TextMuted);

    if (row.hovered) {
        hoveredSpell_ = spell.spellId;
        if (spell.seen()) previewRule(rule);
        if (awlui::TextWidth(TextRole::Caption, detail.c_str()) > room) awlui::ShowTooltip(detail.c_str());
    }
    // A click opens the rule it makes, to change; the check just draws it
    if (canDraw && (ticked || row.clicked)) {
        const uint64_t added = addRule(rule);
        if (!ticked) {
            selectedRule_ = added;
            newRule_.reset();
        }
        clearPreview();
    }
    awlui::EndRow();
}

void MapNotesPanel::renderRuleRow(const AutoAnnotationTrigger& rule, float x0, float width) {
    (void)x0;
    const float s = awlui::Scale();
    map_notes::RuleSentence& sentence = sentenceFor(rule, false);
    const float textX = kTextX * s;
    const float textW = std::max(width - textX - kCountWidth * s, 40.0f * s);
    const float textH =
        awlui::SentenceRunsHeight(sentence.runs(), sentence.count(), textW, TextRole::Body, sentence.layout());
    const float rowH = std::max(kRowMin * s, textH + 12.0f * s);
    char id[32];
    std::snprintf(id, sizeof(id), "##rule%llu", static_cast<unsigned long long>(rule.id));
    const awlui::RowState row = awlui::BeginRow(id, width, rowH, false);
    // Just added: the row lights up and fades
    if (rule.id == addedRule_) {
        const float t = static_cast<float>((awlui::Now() - addedAt_) / kAddedSeconds);
        if (t < 1.0f) {
            ImVec4 fill = T::Surface3;
            fill.w = 1.0f - t;
            awlui::FillRect(row.min, row.max, fill);
            awlui::KeepAnimating();
        }
    }
    awlui::PushId(id);
    if (awlui::CellCheck(row, "##on", kCheckX * s, rule.enabled, L("mapnotes.draw_tip")) && owners_.rules) {
        owners_.rules->toggleTrigger(rule.id);
    }
    awlui::PopId();
    const float icon = 20.0f * s;
    const float iconY = row.min.y + (rowH - icon) * 0.5f;
    if (owners_.icons && row.visible && rule.category == TriggerCategory::Spell) {
        awlui::DrawImage(owners_.icons->getSpellIcon(rule.spell_id), ImVec2(row.min.x + kIconX * s, iconY),
                         ImVec2(row.min.x + kIconX * s + icon, iconY + icon),
                         ImVec4(1.0f, 1.0f, 1.0f, rule.enabled ? 1.0f : 0.5f));
    } else if (rule.category == TriggerCategory::Actor) {
        // A unit rule has no spell: the shape it draws, in its colour
        ImVec4 colour = map_notes_ui::toColour(rule.color);
        colour.w = rule.enabled ? 1.0f : 0.5f;
        awlui::DrawGlyph(awlui::ShapeGlyphFn, ImVec2(row.min.x + kIconX * s + icon * 0.5f, iconY + icon * 0.5f), 16.0f * s,
                         static_cast<int>(rule.shape), awlui::ToU32(colour));
    }
    awlui::SentenceRunsAt(ImVec2(row.min.x + textX, row.min.y + (rowH - textH) * 0.5f), sentence.runs(),
                          sentence.count(), textW, TextRole::Body, !rule.enabled, sentence.layout());
    const int draws = drawCount(rule.id);
    const std::string count = LF("mapnotes.count_fmt", draws);
    const float countW = awlui::TextWidth(TextRole::NumberSmall, count.c_str());
    const ImVec2 countAt(row.max.x - 6.0f * s - countW, row.min.y + (rowH - awlui::LineHeight(TextRole::NumberSmall)) * 0.5f);
    awlui::TextAt(countAt, TextRole::NumberSmall, count.c_str(), 0.0f, T::TextMuted);
    if (awlui::MouseIn(countAt, ImVec2(countAt.x + countW, countAt.y + awlui::LineHeight(TextRole::NumberSmall)))) {
        awlui::ShowTooltip(LF("mapnotes.count_tip_fmt", draws).c_str());
    }
    if (row.hovered) {
        hoveredSpell_ = rule.spell_id;
        if (sentence.layout().lines > 3) awlui::ShowTooltip(sentence.plain().c_str());
    }
    if (row.clicked) {
        selectedRule_ = rule.id;
        newRule_.reset();
    }
    // Keys on the cursor row: Space turns it on or off, Enter opens it
    if (row.cursor && awlui::KeysFree()) {
        if (owners_.rules && awlui::RowKeyPressed(ImGuiKey_Space)) owners_.rules->toggleTrigger(rule.id);
        if (awlui::EnterPressed()) selectedRule_ = rule.id;
    }
    if (awlui::ContextMenuOnRect(row.min, row.max)) {
        menuRule_ = rule.id;
        menuConfirmDelete_ = false;
        awlui::OpenContextMenu("##mapnotes_rule_menu", awlui::MousePos());
    }
    awlui::EndRow();
}

void MapNotesPanel::renderRuleEditor(AutoAnnotationTrigger& rule, float x0, float width, bool isNew) {
    const float s = awlui::Scale();
    const bool beginner = !owners_.free;
    const ImVec2 start(x0, awlui::Cursor().y);
    char id[40];
    std::snprintf(id, sizeof(id), "##editor%llu", static_cast<unsigned long long>(isNew ? 0 : rule.id));
    awlui::PushId(id);
    const float lastH = editorHeights_.count(rule.id) && !isNew ? editorHeights_[rule.id] : 140.0f * s;
    const ImVec2 blockMax(x0 + width, start.y + (isNew ? newRuleHeight_ : lastH));
    awlui::FillRect(start, blockMax, T::InsetFill, 4.0f * s);
    awlui::StrokeRect(start, blockMax, T::BorderSubtle, 4.0f * s);
    awlui::FillRect(start, ImVec2(start.x + 2.0f * s, blockMax.y), T::Accent);

    const float pad = kEditorPad * s;
    const float innerX = x0 + pad;
    const float innerW = width - pad * 2.0f;
    float y = start.y + pad;
    bool changed = false;

    // The head: on, the ability, how many it draws
    {
        const float headH = 26.0f * s;
        awlui::RowState head;
        head.min = ImVec2(x0, y);
        head.max = ImVec2(x0 + width, y + headH);
        if (!isNew) {
            if (awlui::CellCheck(head, "##on", (kCheckX + 4.0f) * s, rule.enabled, L("mapnotes.draw_tip"))) {
                rule.enabled = !rule.enabled;
                changed = true;
            }
        }
        const float icon = 20.0f * s;
        const float midY = y + headH * 0.5f;
        if (owners_.icons && rule.spell_id != 0 && rule.category == TriggerCategory::Spell) {
            awlui::DrawImage(owners_.icons->getSpellIcon(rule.spell_id), ImVec2(x0 + (kIconX + 4.0f) * s, midY - icon * 0.5f),
                             ImVec2(x0 + (kIconX + 4.0f) * s + icon, midY + icon * 0.5f));
        }
        std::string title;
        if (isNew) title = L("mapnotes.new_rule");
        else if (rule.category == TriggerCategory::Actor) title = rule.actorNameFilter;
        else title = spellNameOf(rule.spell_id);
        std::string count;
        if (!isNew) count = LF("mapnotes.count_fmt", drawCount(rule.id));
        const float countW = awlui::TextWidth(TextRole::NumberSmall, count.c_str());
        awlui::TextAt(ImVec2(x0 + kTextX * s, midY - awlui::LineHeight(TextRole::Subheading) * 0.5f),
                      TextRole::Subheading, title.c_str(), width - kTextX * s - countW - 16.0f * s);
        if (!isNew) {
            awlui::TextAt(ImVec2(x0 + width - pad - countW, midY - awlui::LineHeight(TextRole::NumberSmall) * 0.5f),
                          TextRole::NumberSmall, count.c_str(), 0.0f, T::TextMuted);
        }
        y += headH + 4.0f * s;
    }

    // The sentence, its words as controls
    {
        EditorContext ctx;
        ctx.panel = this;
        ctx.rule = &rule;
        ctx.beginner = beginner;
        if (owners_.enemyCasts) {
            std::vector<const EnemyCasts*> enemies;
            for (const EnemyCasts& enemy : *owners_.enemyCasts) enemies.push_back(&enemy);
            std::stable_sort(enemies.begin(), enemies.end(), [](const EnemyCasts* a, const EnemyCasts* b) {
                if (a->isBoss != b->isBoss) return a->isBoss;
                return a->firstSeenMs < b->firstSeenMs;
            });
            for (const EnemyCasts* enemy : enemies) {
                if (std::find(ctx.casters.begin(), ctx.casters.end(), enemy->name) == ctx.casters.end()) {
                    ctx.casters.push_back(enemy->name);
                }
            }
        }
        const bool actor = rule.category == TriggerCategory::Actor;
        std::string tmpl = L(actor ? "mapnotes.edit.actor" : "mapnotes.edit.spell");
        tmpl = awlui::format::ReplaceSlot(tmpl, "size",
                                          std::string(L(map_notes::sizeTemplateKey(rule.shape))) + " {colour}");
        awlui::MoveTo(ImVec2(innerX + 30.0f * s, y));
        awlui::SentenceTemplate("##sentence", tmpl.c_str(), innerW - 30.0f * s, &MapNotesPanel::editorSlot, &ctx);
        y += awlui::SentenceHeight("##sentence") + 6.0f * s;
        changed = changed || ctx.changed;
    }

    // Look, and watching the next one
    {
        const std::optional<map_notes::Look> look = map_notes::lookOf(rule);
        awlui::ComboItem items[map_notes::kLookCount + 1];
        std::string names[map_notes::kLookCount + 1];
        std::string details[map_notes::kLookCount];
        for (int i = 0; i < map_notes::kLookCount; ++i) {
            const auto each = static_cast<map_notes::Look>(i);
            names[i] = L(map_notes_ui::lookNameKey(each).c_str());
            details[i] = L(map_notes_ui::lookDetailKey(each).c_str());
            items[i].label = names[i].c_str();
            items[i].detail = details[i].c_str();
            items[i].glyph = awlui::ShapeGlyphFn;
            items[i].glyphKind = map_notes_ui::lookShapeKind(each);
            items[i].glyphColour = map_notes_ui::lookColour(each);
        }
        names[map_notes::kLookCount] = L("mapnotes.look.yours");
        items[map_notes::kLookCount].label = names[map_notes::kLookCount].c_str();
        items[map_notes::kLookCount].enabled = false;
        int current = look ? static_cast<int>(*look) : map_notes::kLookCount;
        const float labelW = awlui::TextWidth(TextRole::Label, L("mapnotes.look"));
        const float lineH = T::ControlHeight * s;
        awlui::TextAt(ImVec2(innerX + 30.0f * s, y + (lineH - awlui::LineHeight(TextRole::Label)) * 0.5f),
                      TextRole::Label, L("mapnotes.look"));
        const float comboX = innerX + 30.0f * s + labelW + 10.0f * s;
        awlui::MoveTo(ImVec2(comboX, y));
        const int count = look ? map_notes::kLookCount : map_notes::kLookCount + 1;
        const awlui::ComboSpec spec = slotCombo(items, count, current, true);
        if (awlui::Combo("##look", &current, items, count, spec) && current < map_notes::kLookCount) {
            map_notes::applyLook(rule, static_cast<map_notes::Look>(current));
            changed = true;
        }
        y += lineH + 8.0f * s;
        // Watching the next one: beside the look when there is room, else under it
        const char* watch = L("mapnotes.watch_next");
        const float watchW = awlui::ButtonWidth(watch, awlui::ButtonSize::Sm, false, false, awlui::ButtonVariant::Link);
        if (rule.spell_id != 0 && !isNew) {
            const bool beside = comboX + spec.width + 16.0f * s + watchW <= innerX + innerW;
            const float watchY = beside ? y - lineH - 8.0f * s : y - 4.0f * s;
            awlui::MoveTo(ImVec2(beside ? innerX + innerW - watchW : innerX + 30.0f * s, watchY + (lineH - 22.0f * s) * 0.5f));
            if (awlui::Button(watch, awlui::ButtonVariant::Link, awlui::ButtonSize::Sm)) seekToNextCast(rule.spell_id);
            if (!beside) y += 26.0f * s;
        }
    }

    // Its shape or the real spell effect, when the art for that is here. Also
    // shown for a note already set to it, so it can be set back.
    if (rule.drawAs != NoteDrawAs::Shape || (owners_.canPlayEffect && owners_.canPlayEffect(rule))) {
        awlui::ComboItem items[3];
        items[0].label = L("mapnotes.draw_as.shape");
        items[1].label = L("mapnotes.draw_as.effect");
        items[1].detail = L("mapnotes.draw_as.effect_detail");
        items[2].label = L("mapnotes.draw_as.both");
        items[2].detail = L("mapnotes.draw_as.both_detail");
        int current = static_cast<int>(rule.drawAs);
        const float labelW = awlui::TextWidth(TextRole::Label, L("mapnotes.draw_as"));
        const float lineH = T::ControlHeight * s;
        awlui::TextAt(ImVec2(innerX + 30.0f * s, y + (lineH - awlui::LineHeight(TextRole::Label)) * 0.5f),
                      TextRole::Label, L("mapnotes.draw_as"));
        awlui::MoveTo(ImVec2(innerX + 40.0f * s + labelW, y));
        if (awlui::Combo("##draw_as", &current, items, 3, slotCombo(items, 3, current))) {
            rule.drawAs = static_cast<NoteDrawAs>(current);
            changed = true;
        }
        y += lineH + 8.0f * s;
    }

    // Beginner: what Free settings the rule has, and the way to them
    if (beginner) {
        const std::string used = freeSettingsUsed(rule);
        if (!used.empty()) {
            const std::string line = LF("mapnotes.also_uses_fmt", used.c_str());
            awlui::MoveTo(ImVec2(innerX + 30.0f * s, y));
            y += awlui::Paragraph(TextRole::Muted, line.c_str(), innerW - 30.0f * s,
                                  awlui::LineHeight(TextRole::Body) + 2.0f * s) +
                 4.0f * s;
        }
    } else {
        awlui::MoveTo(ImVec2(innerX, y));
        renderFreeRows(rule, innerX, innerW);
        y = awlui::Cursor().y + 4.0f * s;
    }

    // The last line: Free's link, then delete or add
    {
        const float lineH = T::ControlHeight * s;
        if (isNew) {
            awlui::StripButton buttons[2];
            buttons[0].label = L("common.cancel");
            buttons[0].variant = awlui::ButtonVariant::Ghost;
            buttons[0].shortcut = "Esc";
            buttons[1].label = L("mapnotes.add_rule_button");
            buttons[1].enabled = rule.spell_id != 0 || rule.category == TriggerCategory::Actor;
            buttons[1].tooltip = L("mapnotes.pick_ability_first");
            awlui::MoveTo(ImVec2(innerX, y));
            const int pressed = awlui::ButtonRow("##new_rule_buttons", buttons, 2, innerW, 1);
            if (pressed == 0) {
                newRule_.reset();
            } else if (pressed == 1 || (buttons[1].enabled && awlui::EnterPressed() && awlui::KeysFree())) {
                const uint64_t added = addRule(rule);
                newRule_.reset();
                selectedRule_ = added;
            }
        } else if (confirmDeleteRule_ == rule.id) {
            const std::string question = LF("mapnotes.confirm.delete_rule_fmt", drawCount(rule.id));
            awlui::MoveTo(ImVec2(innerX, y));
            const float h = awlui::InlineConfirmHeight(question.c_str(), L("common.delete"), L("btn.keep"), innerW);
            const awlui::ConfirmResult answer =
                awlui::InlineConfirm("##delete_rule", question.c_str(), L("common.delete"), L("btn.keep"), innerW, h);
            if (answer == awlui::ConfirmResult::Confirmed && owners_.rules) {
                owners_.rules->removeTrigger(rule.id);
                selectedRule_ = 0;
                changed = false;
            }
            if (answer != awlui::ConfirmResult::None) confirmDeleteRule_ = 0;
            y += h - lineH;
        } else {
            awlui::MoveTo(ImVec2(innerX + 30.0f * s, y));
            if (beginner) {
                if (awlui::Button(L("mapnotes.more_free"), awlui::ButtonVariant::Link, awlui::ButtonSize::Sm) &&
                    owners_.switchToFree) {
                    owners_.switchToFree();
                }
                awlui::ItemTooltip(L("mapnotes.more_free_tip"));
            }
            const char* del = L("mapnotes.delete_rule");
            const float delW = awlui::ButtonWidth(del, awlui::ButtonSize::Sm, false, false, awlui::ButtonVariant::Link);
            awlui::MoveTo(ImVec2(innerX + innerW - delW, y));
            if (awlui::Button(del, awlui::ButtonVariant::Link, awlui::ButtonSize::Sm)) confirmDeleteRule_ = rule.id;
        }
        y += lineH + pad * 0.5f;
    }

    const float height = y - start.y;
    if (isNew) newRuleHeight_ = height;
    else editorHeights_[rule.id] = height;
    awlui::MoveTo(start);
    awlui::Reserve(ImVec2(width, height));
    awlui::PopId();
    if (changed) {
        editorChanged_ = true;
        sentences_.erase(rule.id);
    }
}

void MapNotesPanel::renderFreeRows(AutoAnnotationTrigger& rule, float x0, float width) {
    const float s = awlui::Scale();
    bool changed = false;
    const float labelW = 120.0f * s;
    const auto row = [&](const char* label, const char* help = nullptr) {
        awlui::FormRowSpec spec;
        spec.label = label;
        spec.help = help;
        spec.labelWidth = labelW;
        spec.height = 34.0f * s;
        awlui::MoveTo(ImVec2(x0, awlui::Cursor().y));
        return awlui::FormRow(spec, width);
    };
    const auto slider = [&](const char* id, float* value, float lo, float hi, float step, const char* fmt) {
        awlui::SliderSpec spec;
        spec.lo = lo;
        spec.hi = hi;
        spec.step = step;
        spec.fmt = fmt;
        spec.width = std::max(x0 + width - awlui::Cursor().x, 1.0f);
        if (awlui::SliderFloat(id, value, spec)) changed = true;
    };
    const auto check = [&](const char* label, bool* value) {
        if (awlui::Checkbox(label, value)) changed = true;
    };
    const auto colour = [&](const char* id, std::array<float, 4>* value) {
        ImVec4 c = map_notes_ui::toColour(*value);
        awlui::ColourSwatchSpec spec;
        spec.alpha = true;
        if (awlui::ColourSwatch(id, &c, spec).changed) {
            *value = map_notes_ui::fromColour(c);
            changed = true;
        }
    };
    const bool aura = rule.isAuraTiming();
    const bool actor = rule.category == TriggerCategory::Actor;
    awlui::PushId("##free_rows");

    // Who it comes from, for the aura events
    if (aura) {
        const awlui::FormRowFrame r = row(L("mapnotes.free.source"), L("mapnotes.free.source_tip"));
        awlui::BeginRowValue(r);
        const char* items[3] = {L("mapnotes.free.source_any"), L("mapnotes.free.source_creature"),
                                L("mapnotes.free.source_environment")};
        int current = static_cast<int>(rule.sourceFilter);
        awlui::NextItemWidth(220.0f * s);
        if (awlui::Combo("##source", &current, items, 3)) {
            rule.sourceFilter = static_cast<SourceFilter>(current);
            changed = true;
        }
        awlui::EndRowValue();
    }
    {
        const awlui::FormRowFrame r = row(L("mapnotes.free.offset_east"), L("mapnotes.free.offset_tip"));
        awlui::BeginRowValue(r);
        slider("##east", &rule.offsetX, -50.0f, 50.0f, 0.5f, "%.1f yd");
        awlui::EndRowValue();
        const awlui::FormRowFrame r2 = row(L("mapnotes.free.offset_north"));
        awlui::BeginRowValue(r2);
        slider("##north", &rule.offsetY, -50.0f, 50.0f, 0.5f, "%.1f yd");
        awlui::EndRowValue();
    }
    {
        const awlui::FormRowFrame r = row(L("mapnotes.free.lead"), L("mapnotes.free.lead_tip"));
        awlui::BeginRowValue(r);
        float seconds = static_cast<float>(rule.leadTimeMs) / 1000.0f;
        const bool before = changed;
        slider("##lead", &seconds, 0.0f, 10.0f, 0.1f, "%.1f s");
        if (changed != before) rule.leadTimeMs = static_cast<int32_t>(std::lround(seconds * 1000.0f));
        awlui::EndRowValue();
    }
    {
        // How tall it stands off the ground: the second number for a circle, the third for the rest
        const awlui::FormRowFrame r = row(L("mapnotes.prop.thickness"), L("mapnotes.prop.thickness_tip"));
        awlui::BeginRowValue(r);
        float* height = rule.shape == AnnotationShape::Circle ? &rule.dimensions[1] : &rule.dimensions[2];
        slider("##thickness", height, 0.1f, 5.0f, 0.1f, "%.1f");
        awlui::EndRowValue();
    }
    if (rule.shape != AnnotationShape::Circle && rule.shape != AnnotationShape::Donut) {
        const awlui::FormRowFrame r = row(L("common.rotation"));
        awlui::BeginRowValue(r);
        float degrees = map_notes::rotationDegrees(rule);
        const bool before = changed;
        slider("##rotation", &degrees, -180.0f, 180.0f, 1.0f, "%.0f\xC2\xB0");
        if (changed != before) map_notes::setRotationDegrees(rule, degrees);
        awlui::EndRowValue();
    }
    // Several at once, fanned out around the facing
    {
        AutoAnnotationTrigger several = rule;
        several.copies = 2;
        if (several.fansOut()) {
            const awlui::FormRowFrame r = row(L("mapnotes.free.copies"), L("mapnotes.free.copies_tip"));
            awlui::BeginRowValue(r);
            int32_t copies = rule.copies;
            awlui::NumberSpec spec;
            spec.lo = 1;
            spec.hi = AutoAnnotationTrigger::kMaxCopies;
            if (awlui::NumberField("##copies", &copies, spec, 110.0f * s)) {
                rule.copies = static_cast<uint8_t>(copies);
                changed = true;
            }
            awlui::EndRowValue();
            if (rule.copies > 1) {
                const awlui::FormRowFrame ar = row(L("mapnotes.free.copies_apart"));
                awlui::BeginRowValue(ar);
                slider("##copies_apart", &rule.copiesApart_deg, 1.0f, 180.0f, 1.0f, "%.0f\xC2\xB0");
                awlui::EndRowValue();
            }
        }
    }
    if (rule.timing == TriggerTiming::DuringCast || rule.timing == TriggerTiming::ActorTrail) {
        const awlui::FormRowFrame r = row(L("mapnotes.free.every"), L("mapnotes.free.every_tip"));
        awlui::BeginRowValue(r);
        float seconds = static_cast<float>(rule.trailIntervalMs) / 1000.0f;
        const bool before = changed;
        slider("##interval", &seconds, kMinTrailIntervalMs / 1000.0f, 10.0f, 0.1f, "%.1f s");
        if (changed != before) {
            rule.trailIntervalMs = std::max(kMinTrailIntervalMs, static_cast<int32_t>(std::lround(seconds * 1000.0f)));
        }
        awlui::EndRowValue();
    }
    if (rule.timing == TriggerTiming::DuringCast) {
        const awlui::FormRowFrame r = row(L("mapnotes.free.extend"), L("mapnotes.free.extend_tip"));
        awlui::BeginRowValue(r);
        float seconds = static_cast<float>(rule.castExtendMs) / 1000.0f;
        const bool before = changed;
        slider("##extend", &seconds, 0.0f, 10.0f, 0.1f, "%.1f s");
        if (changed != before) rule.castExtendMs = static_cast<int32_t>(std::lround(seconds * 1000.0f));
        awlui::EndRowValue();
    }
    if (actor) {
        const awlui::FormRowFrame r = row(L("mapnotes.free.when_it_dies"));
        awlui::BeginRowValue(r);
        const char* items[3] = {L("mapnotes.free.dies_goes"), L("mapnotes.free.dies_stays"), L("mapnotes.free.dies_fades")};
        int current = static_cast<int>(rule.deathBehavior);
        awlui::NextItemWidth(220.0f * s);
        if (awlui::Combo("##death", &current, items, 3)) {
            rule.deathBehavior = static_cast<ActorDeathBehavior>(current);
            changed = true;
        }
        awlui::EndRowValue();
    }

    // Stacks, for the aura events
    if (aura) {
        const awlui::FormRowFrame r = row(L("mapnotes.free.stacks"), L("mapnotes.free.stacks_tip"));
        awlui::BeginRowValue(r);
        int32_t lo = rule.minStacks;
        int32_t hi = rule.maxStacks;
        awlui::NumberSpec spec;
        spec.lo = 0;
        spec.hi = 99;
        spec.zeroLabel = L("mapnotes.free.no_limit");
        if (awlui::NumberField("##min_stacks", &lo, spec, 110.0f * s)) {
            rule.minStacks = static_cast<uint8_t>(lo);
            changed = true;
        }
        awlui::SameLine();
        awlui::Text(TextRole::Body, "%s", L("mapnotes.free.to"));
        awlui::SameLine();
        if (awlui::NumberField("##max_stacks", &hi, spec, 110.0f * s)) {
            rule.maxStacks = static_cast<uint8_t>(hi);
            changed = true;
        }
        awlui::EndRowValue();

        // Colours by stacks, most stacks first
        AutoAnnotationTrigger::StackColorThreshold entries[4];
        int entryCount = rule.stackColorCount;
        for (int i = 0; i < entryCount; ++i) entries[i] = rule.stackColors[static_cast<size_t>(i)];
        bool entriesChanged = false;
        int remove = -1;
        for (int i = 0; i < entryCount; ++i) {
            awlui::PushId(i);
            const awlui::FormRowFrame er = row(i == 0 ? L("mapnotes.free.stack_colours") : "");
            awlui::BeginRowValue(er);
            int32_t count = entries[i].stackCount;
            awlui::NumberSpec countSpec;
            countSpec.lo = 1;
            countSpec.hi = 99;
            countSpec.suffix = L("mapnotes.free.stacks_suffix");
            if (awlui::NumberField("##count", &count, countSpec, 110.0f * s)) {
                entries[i].stackCount = static_cast<uint8_t>(count);
                entriesChanged = true;
            }
            awlui::SameLine();
            ImVec4 c = map_notes_ui::toColour(entries[i].color);
            awlui::ColourSwatchSpec swatch;
            swatch.alpha = true;
            if (awlui::ColourSwatch("##stack_colour", &c, swatch).changed) {
                entries[i].color = map_notes_ui::fromColour(c);
                entriesChanged = true;
            }
            awlui::SameLine();
            if (awlui::IconButton("##remove", awlui::icons::Close, L("mapnotes.free.remove_colour"), false)) remove = i;
            awlui::EndRowValue();
            awlui::PopId();
        }
        if (remove >= 0) {
            for (int i = remove; i + 1 < entryCount; ++i) entries[i] = entries[i + 1];
            --entryCount;
            entriesChanged = true;
        }
        if (entryCount < 4) {
            awlui::MoveTo(ImVec2(x0 + labelW, awlui::Cursor().y + 2.0f * s));
            if (awlui::Button(L("mapnotes.free.add_colour"), awlui::ButtonVariant::Link, awlui::ButtonSize::Sm)) {
                entries[entryCount].stackCount = static_cast<uint8_t>(entryCount + 1);
                entries[entryCount].color = rule.color;
                ++entryCount;
                entriesChanged = true;
            }
        }
        if (entriesChanged) {
            map_notes::setStackColours(rule, entries, entryCount);
            changed = true;
        }
    }

    // How it is drawn
    {
        const awlui::FormRowFrame r = row(L("mapnotes.prop.style"));
        awlui::BeginRowValue(r);
        const char* items[std::size(kStyles)];
        int current = 0;
        for (size_t i = 0; i < std::size(kStyles); ++i) {
            items[i] = L(kStyleKeys[i]);
            if (kStyles[i] == rule.visualStyle) current = static_cast<int>(i);
        }
        awlui::NextItemWidth(180.0f * s);
        if (awlui::Combo("##style", &current, items, static_cast<int>(std::size(kStyles)))) {
            rule.visualStyle = kStyles[current];
            changed = true;
        }
        awlui::EndRowValue();
        if (rule.visualStyle != AnnotationVisualStyle::Solid) {
            const awlui::FormRowFrame sr = row(L("mapnotes.free.stripe_spacing"));
            awlui::BeginRowValue(sr);
            slider("##stripes", &rule.stripeSpacing, 0.5f, 10.0f, 0.1f, "%.1f yd");
            awlui::EndRowValue();
        }
        if (rule.visualStyle == AnnotationVisualStyle::RippleRings) {
            const awlui::FormRowFrame sr = row(L("mapnotes.free.ripple_speed"));
            awlui::BeginRowValue(sr);
            slider("##ripple_speed", &rule.rippleSpeed, 1.0f, 20.0f, 0.5f, "%.1f yd/s");
            awlui::EndRowValue();
            const awlui::FormRowFrame cr = row(L("mapnotes.free.ripple_count"));
            awlui::BeginRowValue(cr);
            slider("##ripple_count", &rule.rippleCount, 1.0f, 10.0f, 0.5f, "%.1f");
            awlui::EndRowValue();
        }
    }
    {
        const awlui::FormRowFrame r = row(L("mapnotes.prop.edges"));
        awlui::BeginRowValue(r);
        check(L("mapnotes.edge.outline"), &rule.enableOutline);
        awlui::SameLine();
        check(L("mapnotes.edge.soft"), &rule.enableEdgeFade);
        awlui::EndRowValue();
        const awlui::FormRowFrame r2 = row("");
        awlui::BeginRowValue(r2);
        check(L("mapnotes.edge.glow"), &rule.enableGlow);
        awlui::SameLine();
        check(L("mapnotes.edge.shading"), &rule.enableGradient);
        awlui::EndRowValue();
        if (rule.enableOutline) {
            const awlui::FormRowFrame wr = row(L("mapnotes.edge.outline_width"));
            awlui::BeginRowValue(wr);
            slider("##outline_width", &rule.outlineWidth, 0.01f, 0.2f, 0.01f, "%.2f");
            awlui::EndRowValue();
        }
        if (rule.enableEdgeFade) {
            const awlui::FormRowFrame wr = row(L("mapnotes.edge.soft_width"));
            awlui::BeginRowValue(wr);
            slider("##fade_width", &rule.edgeFadeWidth, 0.01f, 0.4f, 0.01f, "%.2f");
            awlui::EndRowValue();
        }
        if (rule.enableGlow) {
            const awlui::FormRowFrame wr = row(L("mapnotes.edge.glow_strength"));
            awlui::BeginRowValue(wr);
            slider("##glow", &rule.glowIntensity, 0.1f, 3.0f, 0.1f, "%.1f");
            awlui::EndRowValue();
        }
    }
    {
        const awlui::FormRowFrame r = row(L("mapnotes.free.second_colour"), L("mapnotes.free.second_colour_tip"));
        awlui::BeginRowValue(r);
        check("##use_second", &rule.useSecondaryColor);
        if (rule.useSecondaryColor) {
            awlui::SameLine();
            colour("##second", &rule.secondaryColor);
        }
        awlui::EndRowValue();
        const awlui::FormRowFrame r2 = row(L("mapnotes.free.inner_colour"), L("mapnotes.free.inner_colour_tip"));
        awlui::BeginRowValue(r2);
        check("##use_inner", &rule.useInnerZoneColor);
        if (rule.useInnerZoneColor) {
            awlui::SameLine();
            colour("##inner", &rule.innerZoneColor);
        }
        awlui::EndRowValue();
    }

    // Motion
    {
        AnnotationMotionConfig& motion = rule.motion;
        const awlui::FormRowFrame r = row(L("mapnotes.free.motion"));
        awlui::BeginRowValue(r);
        const char* items[4] = {L("mapnotes.motion.none"), L("mapnotes.motion.rotate"), L("mapnotes.motion.projectile"),
                                L("mapnotes.motion.raindrops")};
        int current = static_cast<int>(motion.type);
        awlui::NextItemWidth(180.0f * s);
        if (awlui::Combo("##motion", &current, items, 4)) {
            motion.type = static_cast<AnnotationMotionType>(current);
            changed = true;
        }
        awlui::EndRowValue();
        if (motion.type == AnnotationMotionType::Rotate) {
            const awlui::FormRowFrame mr = row(L("mapnotes.motion.turn_speed"), L("mapnotes.motion.turn_speed_tip"));
            awlui::BeginRowValue(mr);
            slider("##turn", &motion.rotationSpeed_degPerSec, -360.0f, 360.0f, 5.0f, "%.0f\xC2\xB0/s");
            awlui::EndRowValue();
        } else if (motion.type == AnnotationMotionType::Projectile) {
            const awlui::FormRowFrame er = row(L("mapnotes.motion.ends"));
            awlui::BeginRowValue(er);
            const char* ends[3] = {L("mapnotes.motion.end_offset"), L("mapnotes.motion.end_target"),
                                   L("mapnotes.motion.end_facing")};
            int end = static_cast<int>(motion.endMode);
            awlui::NextItemWidth(220.0f * s);
            if (awlui::Combo("##end_mode", &end, ends, 3)) {
                motion.endMode = static_cast<ProjectileEndMode>(end);
                changed = true;
            }
            awlui::EndRowValue();
            if (motion.endMode == ProjectileEndMode::InFacingDirection) {
                const awlui::FormRowFrame dr = row(L("mapnotes.motion.distance"));
                awlui::BeginRowValue(dr);
                slider("##distance", &motion.projectileDistance, 5.0f, 100.0f, 1.0f, "%.0f yd");
                awlui::EndRowValue();
                const awlui::FormRowFrame fr = row(L("mapnotes.motion.facing_offset"), L("mapnotes.motion.facing_offset_tip"));
                awlui::BeginRowValue(fr);
                slider("##facing", &motion.facingOffset_deg, -180.0f, 180.0f, 1.0f, "%.0f\xC2\xB0");
                awlui::EndRowValue();
            }
            const awlui::FormRowFrame xr = row(L(motion.endMode == ProjectileEndMode::Manual ? "mapnotes.motion.end_east"
                                                                                               : "mapnotes.motion.fallback_east"));
            awlui::BeginRowValue(xr);
            slider("##end_x", &motion.endOffsetX, -100.0f, 100.0f, 0.5f, "%.1f yd");
            awlui::EndRowValue();
            const awlui::FormRowFrame yr = row(L(motion.endMode == ProjectileEndMode::Manual ? "mapnotes.motion.end_north"
                                                                                               : "mapnotes.motion.fallback_north"));
            awlui::BeginRowValue(yr);
            slider("##end_y", &motion.endOffsetY, -100.0f, 100.0f, 0.5f, "%.1f yd");
            awlui::EndRowValue();
            const awlui::FormRowFrame tr = row(L("mapnotes.motion.travel"));
            awlui::BeginRowValue(tr);
            float seconds = static_cast<float>(motion.travelTime_ms) / 1000.0f;
            const bool before = changed;
            slider("##travel", &seconds, 0.5f, 30.0f, 0.1f, "%.1f s");
            if (changed != before) motion.travelTime_ms = static_cast<int32_t>(std::lround(seconds * 1000.0f));
            awlui::EndRowValue();
            const awlui::FormRowFrame br = row(L("mapnotes.motion.at_end"));
            awlui::BeginRowValue(br);
            const char* behaviours[2] = {L("mapnotes.motion.stays"), L("mapnotes.motion.goes")};
            int behaviour = static_cast<int>(motion.endBehavior);
            awlui::NextItemWidth(180.0f * s);
            if (awlui::Combo("##end_behaviour", &behaviour, behaviours, 2)) {
                motion.endBehavior = static_cast<ProjectileEndBehavior>(behaviour);
                changed = true;
            }
            awlui::SameLine();
            check(L("mapnotes.motion.comes_back"), &motion.returnToOrigin);
            awlui::EndRowValue();
        } else if (motion.type == AnnotationMotionType::Raindrops) {
            const awlui::FormRowFrame pr = row(L("mapnotes.motion.drops"));
            awlui::BeginRowValue(pr);
            slider("##drops", &motion.dropsPerSecond, 1.0f, 20.0f, 0.5f, "%.1f/s");
            awlui::EndRowValue();
            const awlui::FormRowFrame rr = row(L("mapnotes.motion.drop_size"));
            awlui::BeginRowValue(rr);
            slider("##drop_size", &motion.dropRadius, 0.5f, 5.0f, 0.1f, "%.1f yd");
            awlui::EndRowValue();
            const awlui::FormRowFrame lr = row(L("mapnotes.motion.drop_lasts"));
            awlui::BeginRowValue(lr);
            float seconds = static_cast<float>(motion.dropLifetime_ms) / 1000.0f;
            const bool before = changed;
            slider("##drop_lasts", &seconds, 0.5f, 2.0f, 0.1f, "%.1f s");
            if (changed != before) motion.dropLifetime_ms = static_cast<int32_t>(std::lround(seconds * 1000.0f));
            awlui::EndRowValue();
        }
    }

    // When it fires
    {
        const awlui::FormRowFrame r = row(L("mapnotes.free.early"));
        awlui::BeginRowValue(r);
        check(L("mapnotes.free.skip_early"), &rule.ignoreEarlyPullCasts);
        awlui::EndRowValue();
    }
    if (rule.shape == AnnotationShape::Circle) {
        const awlui::FormRowFrame r = row(L("mapnotes.free.clears"), L("mapnotes.free.clears_tip"));
        awlui::BeginRowValue(r);
        check(L("mapnotes.free.clears_on"), &rule.isNegation);
        awlui::EndRowValue();
        if (rule.isNegation) {
            std::vector<std::string> names;
            for (uint32_t spellId : rule.negatesSpellIds) names.push_back(spellNameOf(spellId));
            std::vector<const char*> labels;
            for (const std::string& n : names) labels.push_back(n.c_str());
            awlui::MoveTo(ImVec2(x0 + labelW, awlui::Cursor().y));
            const awlui::TagListResult tags =
                awlui::TagList("##clears", labels.data(), static_cast<int>(labels.size()), clearsField_,
                               sizeof(clearsField_), L("mapnotes.free.clears_hint"), L("common.add"), width - labelW,
                               L("mapnotes.free.clears_none"));
            if (tags.removed >= 0) {
                rule.negatesSpellIds.erase(rule.negatesSpellIds.begin() + tags.removed);
                changed = true;
            }
            if (tags.added) {
                const uint32_t spellId = static_cast<uint32_t>(std::strtoul(clearsField_, nullptr, 10));
                if (spellId != 0 && std::find(rule.negatesSpellIds.begin(), rule.negatesSpellIds.end(), spellId) ==
                                        rule.negatesSpellIds.end()) {
                    rule.negatesSpellIds.push_back(spellId);
                    changed = true;
                }
                clearsField_[0] = '\0';
            }
        }
    }
    renderUntilRows(rule, x0, width, labelW, changed);
    awlui::PopId();
    if (changed) editorChanged_ = true;
}

// Goes early: the later event that takes each note away
void MapNotesPanel::renderUntilRows(AutoAnnotationTrigger& rule, float x0, float width, float labelW, bool& changed) {
    const float s = awlui::Scale();
    const auto row = [&](const char* label, const char* help = nullptr) {
        awlui::FormRowSpec spec;
        spec.label = label;
        spec.help = help;
        spec.labelWidth = labelW;
        spec.height = 34.0f * s;
        awlui::MoveTo(ImVec2(x0, awlui::Cursor().y));
        return awlui::FormRow(spec, width);
    };
    {
        const awlui::FormRowFrame r = row(L("mapnotes.free.until"), L("mapnotes.free.until_tip"));
        awlui::BeginRowValue(r);
        bool on = rule.endsOnEvent();
        if (awlui::Checkbox(L("mapnotes.free.until_on"), &on)) {
            // Starts on the rule's own spell, which the user changes from here
            rule.untilSpellId = on ? rule.spell_id : 0;
            if (on && rule.untilSpellId == 0) rule.untilSpellId = 1;
            changed = true;
        }
        awlui::EndRowValue();
    }
    if (!rule.endsOnEvent()) return;
    {
        const awlui::FormRowFrame r = row(L("common.spell"), L("mapnotes.free.until_spell_tip"));
        awlui::BeginRowValue(r);
        int32_t spellId = static_cast<int32_t>(rule.untilSpellId);
        awlui::NumberSpec spec;
        spec.lo = 1;
        if (awlui::NumberField("##until_spell", &spellId, spec, 110.0f * s)) {
            rule.untilSpellId = static_cast<uint32_t>(std::max(spellId, 1));
            changed = true;
        }
        awlui::SameLineGap(8.0f * s);
        awlui::Text(TextRole::Muted, "%s", spellNameOf(rule.untilSpellId).c_str());
        awlui::EndRowValue();
    }
    {
        const awlui::FormRowFrame r = row(L("mapnotes.free.until_event"));
        awlui::BeginRowValue(r);
        const char* items[3] = {L("mapnotes.free.until_event_hit"), L("mapnotes.free.until_event_aura"),
                                L("mapnotes.free.until_event_cast")};
        int current = static_cast<int>(rule.untilEvent);
        awlui::NextItemWidth(220.0f * s);
        if (awlui::Combo("##until_event", &current, items, 3)) {
            rule.untilEvent = static_cast<UntilEvent>(current);
            changed = true;
        }
        awlui::EndRowValue();
    }
    {
        const awlui::FormRowFrame r = row(L("mapnotes.free.until_match"));
        awlui::BeginRowValue(r);
        const char* items[3] = {L("mapnotes.free.until_match_near"), L("mapnotes.free.until_match_same"),
                                L("mapnotes.free.until_match_oldest")};
        int current = static_cast<int>(rule.untilMatch);
        awlui::NextItemWidth(220.0f * s);
        if (awlui::Combo("##until_match", &current, items, 3)) {
            rule.untilMatch = static_cast<UntilMatch>(current);
            changed = true;
        }
        awlui::EndRowValue();
    }
    if (rule.untilMatch == UntilMatch::Near) {
        const awlui::FormRowFrame r = row(L("mapnotes.free.until_radius"), L("mapnotes.free.until_radius_tip"));
        awlui::BeginRowValue(r);
        awlui::SliderSpec spec;
        spec.lo = 1.0f;
        spec.hi = 30.0f;
        spec.step = 0.5f;
        spec.fmt = "%.1f yd";
        if (awlui::SliderFloat("##until_radius", &rule.untilRadius, spec)) changed = true;
        awlui::EndRowValue();
    }
}

// --- Picking an ability ----------------------------------------------------------------

void MapNotesPanel::renderAbilityPicker() {
    const float s = awlui::Scale();
    const float width = 380.0f * s;
    if (openPickerNext_) {
        awlui::OpenMenu("##ability_picker");
        openPickerNext_ = false;
    }
    if (!awlui::MenuOpen("##ability_picker")) return;
    // Beside the window, its top level with the slot
    // unless its list would run off the page
    const float lowest = awlui::PageOrigin().y + awlui::PageSize().y - 590.0f * s;
    awlui::PlaceNextPopup(ImVec2(pickerRight_, std::max(std::min(pickerAnchorMin_.y, lowest), awlui::PageOrigin().y)),
                          ImVec2(1.0f, 0.0f));
    if (!awlui::BeginPanelPopup("##ability_picker", width, 12.0f * s)) return;
    const float inner = width - 24.0f * s;
    if (pickerJustOpened_) {
        awlui::FocusNext();
        pickerJustOpened_ = false;
    }
    awlui::SearchField("##find_ability", pickerSearch_, sizeof(pickerSearch_), L("mapnotes.find_ability"), inner);
    awlui::Gap(6.0f * s);
    const std::string search = lowered(pickerSearch_);

    struct Entry {
        uint32_t spellId;
        std::string name;
        int casts;
        std::string caster;
        bool boss;
    };
    std::vector<Entry> entries;
    if (owners_.enemyCasts) {
        std::vector<const EnemyCasts*> enemies;
        for (const EnemyCasts& enemy : *owners_.enemyCasts) enemies.push_back(&enemy);
        std::stable_sort(enemies.begin(), enemies.end(), [](const EnemyCasts* a, const EnemyCasts* b) {
            if (a->isBoss != b->isBoss) return a->isBoss;
            return a->firstSeenMs < b->firstSeenMs;
        });
        for (const EnemyCasts* enemy : enemies) {
            for (const EnemyCasts::Spell& spell : enemy->spells) {
                entries.push_back({spell.spellId, spellNameOf(spell.spellId), spell.casts, enemy->name, enemy->isBoss});
            }
        }
    }
    // What the enemies put on players or hit them with, without casting it
    if (owners_.enemies) {
        for (const HostileCreatureSpells& enemy : *owners_.enemies) {
            for (const auto* list : {&enemy.debuff_ids, &enemy.damage_ids}) {
                for (uint32_t spellId : *list) {
                    const bool listed = std::any_of(entries.begin(), entries.end(),
                                                    [&](const Entry& e) { return e.spellId == spellId; });
                    if (!listed) entries.push_back({spellId, spellNameOf(spellId), 0, enemy.creature_name, false});
                }
            }
        }
    }

    const float listMax = 480.0f * s;
    const float rowH = 28.0f * s;
    awlui::BeginArea("##ability_list", ImVec2(inner, std::min(listMax, rowH * static_cast<float>(entries.size() + 6))),
                     ImVec2(0, 0), true);
    std::string lastCaster;
    int lastSection = -1;
    uint32_t chosen = 0;
    std::string chosenCaster;
    uint32_t first = 0;
    std::string firstCaster;
    for (const Entry& entry : entries) {
        if (!search.empty() && lowered(entry.name).find(search) == std::string::npos) continue;
        if (first == 0) {
            first = entry.spellId;
            firstCaster = entry.caster;
        }
        const int section = entry.boss ? 0 : 1;
        if (section != lastSection) {
            awlui::SectionCaption(L(section == 0 ? "common.bosses" : "mapnotes.others"), nullptr, T::TextMuted, inner - 10.0f * s);
            lastSection = section;
            lastCaster.clear();
        }
        if (entry.caster != lastCaster) {
            awlui::TextIn(TextRole::Subheading, T::TextPrimary, entry.caster.c_str());
            lastCaster = entry.caster;
        }
        awlui::PushId(static_cast<int>(entry.spellId));
        const awlui::RowState row = awlui::BeginRow("##ability", inner - 10.0f * s, rowH);
        if (owners_.icons && row.visible) awlui::CellIcon(row, 4.0f * s, owners_.icons->getSpellIcon(entry.spellId), 20.0f * s);
        const std::string casts = entry.casts == 1 ? std::string(L("mapnotes.casts_one"))
                                                   : (entry.casts > 0 ? LF("mapnotes.casts_fmt", entry.casts) : std::string());
        const float castsW = awlui::TextWidth(TextRole::NumberSmall, casts.c_str());
        const bool hasRule = ruleForSpell(entry.spellId) != nullptr;
        const char* tag = L("mapnotes.rules_one");
        const float tagW = hasRule ? awlui::TextWidth(TextRole::Caption, tag) + 12.0f * s : 0.0f;
        awlui::CellText(row, 32.0f * s, inner - 10.0f * s - 40.0f * s - castsW - tagW, TextRole::Body, entry.name.c_str());
        const float midY = (row.min.y + row.max.y) * 0.5f;
        awlui::TextAt(ImVec2(row.max.x - 6.0f * s - castsW, midY - awlui::LineHeight(TextRole::NumberSmall) * 0.5f),
                      TextRole::NumberSmall, casts.c_str(), 0.0f, T::TextMuted);
        if (hasRule) {
            const float tx = row.max.x - 12.0f * s - castsW - tagW;
            const float th = awlui::LineHeight(TextRole::Caption) + 4.0f * s;
            awlui::FillRect(ImVec2(tx, midY - th * 0.5f), ImVec2(tx + tagW - 4.0f * s, midY + th * 0.5f), T::Surface3, 3.0f * s);
            awlui::TextAt(ImVec2(tx + 4.0f * s, midY - awlui::LineHeight(TextRole::Caption) * 0.5f), TextRole::Caption, tag, 0.0f,
                          T::TextSecondary);
        }
        if (row.clicked) {
            chosen = entry.spellId;
            chosenCaster = entry.caster;
        }
        awlui::EndRow();
        awlui::PopId();
    }
    awlui::EndArea();
    awlui::Gap(4.0f * s);
    awlui::Text(TextRole::Muted, "%s", L("mapnotes.first_seen"));
    // Enter takes the first one the search leaves
    if (chosen == 0 && awlui::EnterPressed() && first != 0) {
        chosen = first;
        chosenCaster = firstCaster;
    }
    if (chosen != 0) {
        AutoAnnotationTrigger* target = nullptr;
        AutoAnnotationTrigger copy;
        if (pickerRule_ == 0 && newRule_) {
            target = &*newRule_;
        } else if (owners_.rules) {
            if (const AutoAnnotationTrigger* rule = owners_.rules->getTrigger(pickerRule_)) {
                copy = *rule;
                target = &copy;
            }
        }
        if (target) {
            const bool isNewRule = pickerRule_ == 0;
            target->spell_id = chosen;
            if (target->creature_name.empty() || isNewRule) target->creature_name = chosenCaster;
            if (!isNewRule) commitRule(*target);
        }
        awlui::CloseMenu();
    }
    awlui::EndPanelPopup();
}
