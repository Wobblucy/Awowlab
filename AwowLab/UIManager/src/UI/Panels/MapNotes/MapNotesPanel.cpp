#include "UI/Panels/MapNotes/MapNotesPanel.h"
#include "MapNotesShared.h"

#include "AnnotationManager.h"
#include "AutoAnnotationTriggerManager.h"
#include "AwlUI/Components.h"
#include "AwlUI/Fields.h"
#include "AwlUI/Format.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Text.h"
#include "AwlUI/Widgets.h"
#include "Core/CurrentEncounter.h"
#include "Core/LocalizationManager.h"
#include "Core/NoteIconOverlay.h"
#include "Core/ReplayLayout.h"
#include "Core/UnifiedSettings.h"
#include "Database/SpellCastDatabase.h"
#include "UI/ContextMenus.h"
#include "UI/Panels/Navigation/BossTimerStrip.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {

namespace T = awlui::theme;
using awlui::TextRole;

constexpr float kHeadGap = 8.0f;
constexpr float kFooterHeight = 36.0f;
constexpr double kStripSeconds = 8.0;
constexpr double kHoverPreviewSeconds = 0.25;
// Kept per user: whether automatic notes show on the map at all
constexpr const char* kAutoShownKey = "mapNotesAutomaticShown";

bool automaticShownSetting() {
    const auto& extra = SettingsCache::instance().get().extraValues;
    const auto it = extra.find(kAutoShownKey);
    return it == extra.end() || it->second != "false";
}

}  // namespace

MapNotesPanel::MapNotesPanel() = default;
MapNotesPanel::~MapNotesPanel() = default;

void MapNotesPanel::setRoles(boss_roles::PullRoles roles) {
    roles_ = std::move(roles);
    rolesReady_ = true;
}

void MapNotesPanel::pullChanged() {
    spells_.clear();
    spellsKey_ = 0;
    sentences_.clear();
    drawCounts_.clear();
    countedEvents_ = static_cast<uint64_t>(-1);
}

void MapNotesPanel::resetForNewPull() {
    pullChanged();
    roles_ = {};
    rolesReady_ = false;
    spellSearch_[0] = '\0';
    selectedRule_ = 0;
    newRule_.reset();
    selectedNote_ = 0;
    confirmDeleteRule_ = 0;
    confirmDeleteNote_ = 0;
    confirmClearPlaced_ = false;
    hoveredSpell_ = 0;
    strip_.reset();
    clearPreview();
}

void MapNotesPanel::setVisible(bool visible) {
    if (visible && !open_) justOpened_ = true;
    open_ = visible;
}

void MapNotesPanel::open() {
    if (!everOpened_) {
        // First time: the tab with something in it
        const bool anyRules = owners_.rules && owners_.rules->hasTriggers();
        tab_ = (anyRules || !openSuggestions().empty()) ? Tab::Automatic : Tab::Placed;
    }
    setVisible(true);
}

void MapNotesPanel::openTab(Tab tab) {
    tab_ = tab;
    setVisible(true);
}

void MapNotesPanel::openRule(uint64_t ruleId) {
    tab_ = Tab::Automatic;
    selectedRule_ = ruleId;
    newRule_.reset();
    setVisible(true);
}

void MapNotesPanel::openNote(uint64_t noteId) {
    tab_ = Tab::Placed;
    selectedNote_ = noteId;
    if (owners_.notes) owners_.notes->setSelectedAnnotation(noteId);
    setVisible(true);
}

void MapNotesPanel::openNewRule(uint32_t spellId, const std::string& casterName) {
    tab_ = Tab::Automatic;
    selectedRule_ = 0;
    AutoAnnotationTrigger rule;
    map_notes::applyLook(rule, map_notes::Look::Soak);
    rule.spell_id = spellId;
    rule.creature_name = casterName;
    newRule_ = rule;
    focusNewRuleSpell_ = spellId == 0;
    setVisible(true);
}

std::string MapNotesPanel::spellNameOf(uint32_t spellId) const {
    if (owners_.spellName) {
        std::string name = owners_.spellName(spellId);
        if (!name.empty()) return name;
    }
    return std::to_string(spellId);
}

map_notes::RuleSentence& MapNotesPanel::sentenceFor(const AutoAnnotationTrigger& rule, bool suggestion) {
    // Suggestions have no rule id: they are kept by their ability
    const uint64_t key = suggestion ? (0x8000000000000000ull | rule.spell_id) : rule.id;
    auto& slot = sentences_[key];
    if (!slot) slot = std::make_unique<map_notes::RuleSentence>();
    const std::string untilName = rule.endsOnEvent() ? spellNameOf(rule.untilSpellId) : std::string();
    slot->update(rule, spellNameOf(rule.spell_id), suggestion, untilName);
    return *slot;
}

int MapNotesPanel::drawCount(uint64_t ruleId) {
    if (!owners_.rules) return 0;
    const auto& events = owners_.rules->getCachedEvents();
    if (!owners_.rules->isCacheValid()) return drawCounts_.count(ruleId) ? drawCounts_[ruleId] : 0;
    // Counted again whenever the cache was built again, whatever its size
    if (owners_.rules->cacheGeneration() != countedEvents_) {
        // A note that follows its target is many samples of one chain
        drawCounts_.clear();
        std::unordered_map<uint64_t, std::vector<uint64_t>> chains;
        for (const CachedAnnotationEvent& event : events) {
            if (event.sampleChainId != 0) {
                auto& seen = chains[event.triggerId];
                if (std::find(seen.begin(), seen.end(), event.sampleChainId) != seen.end()) continue;
                seen.push_back(event.sampleChainId);
            }
            ++drawCounts_[event.triggerId];
        }
        countedEvents_ = owners_.rules->cacheGeneration();
    }
    const auto it = drawCounts_.find(ruleId);
    return it == drawCounts_.end() ? 0 : it->second;
}

const AutoAnnotationTrigger* MapNotesPanel::ruleForSpell(uint32_t spellId) const {
    if (!owners_.rules || spellId == 0) return nullptr;
    for (const AutoAnnotationTrigger& rule : owners_.rules->getTriggers()) {
        if (rule.category == TriggerCategory::Spell && rule.spell_id == spellId) return &rule;
    }
    return nullptr;
}

uint64_t MapNotesPanel::addRule(AutoAnnotationTrigger rule) {
    if (!owners_.rules) return 0;
    rule.enabled = true;
    rule.isAutoGenerated = true;
    const uint64_t id = owners_.rules->addTrigger(rule);
    addedRule_ = id;
    addedAt_ = awlui::Now();
    return id;
}

void MapNotesPanel::commitRule(const AutoAnnotationTrigger& rule) {
    if (owners_.rules) owners_.rules->updateTrigger(rule);
}

AutoAnnotationTrigger MapNotesPanel::ruleFromSuggestion(const boss_roles::BossAbility& ability) const {
    AutoAnnotationTrigger rule;
    rule.spell_id = ability.spellId;
    rule.creature_name = ability.casterName;
    const map_notes::LookSizes sizes = map_notes_ui::sizesOf(ability);
    map_notes::applyLook(rule, map_notes_ui::lookForRole(ability.role), &sizes);
    rule.suggestedRole = static_cast<uint8_t>(ability.role);
    // An ability that only hits, never cast, draws when it hits
    if (rule.timing == TriggerTiming::OnCastSuccess && owners_.casts && !owners_.casts->firstCastTime(ability.spellId)) {
        rule.timing = TriggerTiming::OnDamage;
    }
    return rule;
}

std::vector<const boss_roles::BossAbility*> MapNotesPanel::openSuggestions() const {
    std::vector<const boss_roles::BossAbility*> open;
    for (const boss_roles::BossAbility& ability : roles_.abilities) {
        if (!boss_roles::drawsOnMap(ability.role)) continue;
        if (ruleForSpell(ability.spellId)) continue;
        if (owners_.rules && owners_.rules->isDismissed(ability.spellId)) continue;
        // One suggestion per ability, whoever casts it
        if (std::any_of(open.begin(), open.end(), [&](const auto* other) { return other->spellId == ability.spellId; })) {
            continue;
        }
        open.push_back(&ability);
    }
    return open;
}

void MapNotesPanel::seekToNextCast(uint32_t spellId) {
    if (!owners_.seek || !owners_.nowMs) return;
    const int32_t now = owners_.nowMs();
    // The next note it draws after the playhead, else the first
    std::vector<int32_t> times;
    if (owners_.rules) {
        for (const CachedAnnotationEvent& event : owners_.rules->getCachedEvents()) {
            const AutoAnnotationTrigger* rule = owners_.rules->getTrigger(event.triggerId);
            if (rule && rule->spell_id == spellId) times.push_back(event.eventTimestamp_ms);
        }
    }
    if (times.empty() && owners_.casts) {
        for (const auto& [guid, casts] : owners_.casts->getAllActorCasts()) {
            for (const SpellCastEvent& cast : casts) {
                if (cast.spell_id == spellId) times.push_back(cast.timestamp_ms());
            }
        }
    }
    if (times.empty()) return;
    std::sort(times.begin(), times.end());
    // 3 s before it, so it can be seen coming
    const auto next = std::upper_bound(times.begin(), times.end(), now + 3000);
    const int32_t at = next != times.end() ? *next : times.front();
    owners_.seek(at - 3000);
}

void MapNotesPanel::previewRule(const AutoAnnotationTrigger& rule) {
    if (!owners_.notes || !owners_.rules || rule.spell_id == 0) return;
    // Built once per thing pointed at, then only kept
    uint64_t key = rule.spell_id;
    key = key * 31 + static_cast<uint64_t>(rule.shape);
    key = key * 31 + static_cast<uint64_t>(rule.anchor);
    key = key * 31 + static_cast<uint64_t>(rule.timing);
    for (const float d : rule.dimensions) key = key * 31 + static_cast<uint64_t>(std::lround(d * 10.0f));
    for (const float c : rule.color) key = key * 31 + static_cast<uint64_t>(std::lround(c * 255.0f));
    previewTouched_ = true;
    if (previewShown_ && key == previewKey_) return;
    previewKey_ = key;
    float x = 0.0f;
    float y = 0.0f;
    if (!owners_.rules->getFirstEventPositionForSpell(rule.spell_id, rule.timing, rule.anchor, owners_.casts,
                                                      owners_.combat, owners_.auras, owners_.events, x, y)) {
        return;
    }
    Annotation preview;
    preview.spellId = rule.spell_id;
    preview.shape = rule.shape;
    preview.color = rule.color;
    preview.color[3] *= 0.5f;
    preview.dimensions = rule.dimensions;
    preview.pointCount = rule.pointCount;
    preview.worldX = x + rule.offsetX;
    preview.worldY = y + rule.offsetY;
    preview.anchorMode = AnnotationAnchor::World;
    preview.durationType = AnnotationDuration::Encounter;
    preview.visualStyle = rule.visualStyle;
    preview.stripeSpacing = rule.stripeSpacing;
    preview.rippleSpeed = rule.rippleSpeed;
    preview.rippleCount = rule.rippleCount;
    preview.enableEdgeFade = rule.enableEdgeFade;
    preview.enableGlow = rule.enableGlow;
    preview.enableOutline = rule.enableOutline;
    preview.enableGradient = rule.enableGradient;
    preview.edgeFadeWidth = rule.edgeFadeWidth;
    preview.outlineWidth = rule.outlineWidth;
    preview.glowIntensity = rule.glowIntensity;
    preview.useSecondaryColor = rule.useSecondaryColor;
    preview.useInnerZoneColor = rule.useInnerZoneColor;
    preview.secondaryColor = rule.secondaryColor;
    preview.innerZoneColor = rule.innerZoneColor;
    preview.motion = rule.motion;
    owners_.notes->setPreviewAnnotation(preview);
    previewShown_ = true;
    previewTouched_ = true;
}

void MapNotesPanel::clearPreview() {
    if (previewShown_ && owners_.notes) owners_.notes->clearPreviewAnnotation();
    previewShown_ = false;
}

uint32_t MapNotesPanel::previewSpellId() const {
    if (!open_ || tab_ != Tab::Automatic) return 0;
    if (hoveredSpell_ != 0) return hoveredSpell_;
    if (newRule_) return newRule_->spell_id;
    if (owners_.rules) {
        if (const AutoAnnotationTrigger* rule = owners_.rules->getTrigger(selectedRule_)) return rule->spell_id;
    }
    return 0;
}

bool MapNotesPanel::automaticShown() const {
    return automaticShownSetting();
}

void MapNotesPanel::render() {
    // A preview nothing pointed at last frame goes
    if (!previewTouched_) clearPreview();
    previewTouched_ = false;
    hoveredSpell_ = 0;
    if (!open_) {
        newRule_.reset();
        return;
    }
    everOpened_ = true;

    const float s = awlui::Scale();
    auto& layout = replay::ReplayLayout::instance();
    replay::ReplayLayout::AuthoringSpec spec;
    spec.key = "mapnotes";
    spec.title = L("common.map_notes");
    spec.minHeight = 300.0f;
    spec.width = 520.0f;
    spec.open = &open_;
    if (justOpened_) layout.focusNextPanel();
    justOpened_ = false;
    const awlui::ToolWindowFrame frame = layout.beginAuthoring(spec);
    if (!frame.shown) {
        layout.endAuthoring();
        return;
    }

    const float x0 = frame.min.x;
    const float width = std::max(frame.max.x - frame.min.x, 1.0f);
    renderHead(x0, frame.min.y, width);
    const float listTop = frame.min.y + awlui::CountTabsHeight() + kHeadGap * s;
    const float footerTop = frame.max.y - kFooterHeight * s;
    bodyHeight_ = frame.max.y - frame.min.y;

    awlui::MoveTo(ImVec2(x0, listTop));
    awlui::BeginArea(tab_ == Tab::Placed ? "##placed_list" : "##auto_list",
                     ImVec2(width, std::max(footerTop - listTop - 4.0f * s, 1.0f)), ImVec2(0.0f, 0.0f), true);
    const float listWidth = width - 16.0f * s;   // room for the scroll bar
    if (tab_ == Tab::Placed) {
        renderPlaced(awlui::Cursor().x, awlui::Cursor().y, listWidth, footerTop);
    } else {
        renderAutomatic(awlui::Cursor().x, awlui::Cursor().y, listWidth, footerTop);
    }
    awlui::FadeAreaBottom(20.0f * s, T::Surface1);
    awlui::EndArea();

    // The footer: what to do next, and where the notes are kept
    awlui::LineH(ImVec2(x0, footerTop), width, T::BorderSubtle);
    const float footerMid = footerTop + kFooterHeight * s * 0.5f + 2.0f * s;
    if (tab_ == Tab::Placed) {
        const bool fromSnapshot = owners_.notes && owners_.notes->fromSnapshot();
        awlui::TextAt(ImVec2(x0, footerMid - awlui::LineHeight(TextRole::Body) * 0.5f), TextRole::Body,
                      fromSnapshot ? L("mapnotes.from_snapshot") : L("mapnotes.place_hint"), width, T::TextMuted);
    } else {
        const char* add = L("mapnotes.add_rule");
        awlui::MoveTo(ImVec2(x0, footerMid - T::ControlHeight * s * 0.5f));
        awlui::BeginDisabled(newRule_.has_value());
        if (awlui::Button(add, awlui::ButtonVariant::Secondary, awlui::ButtonSize::Md, ImVec2(0, 0), awlui::icons::Plus)) {
            openNewRule(0, {});
        }
        awlui::EndDisabled();
        const float addW = awlui::ButtonWidth(add, awlui::ButtonSize::Md, true);
        const std::string& encounter = CurrentEncounter::instance().getName();
        if (!encounter.empty()) {
            const std::string kept = owners_.rules && owners_.rules->fromSnapshot()
                                         ? std::string(L("mapnotes.from_snapshot"))
                                         : LF("mapnotes.kept_for_fmt", encounter.c_str());
            const float keptW = std::min(awlui::TextWidth(TextRole::Caption, kept.c_str()), width - addW - 12.0f * s);
            awlui::TextAt(ImVec2(x0 + width - keptW, footerMid - awlui::LineHeight(TextRole::Caption) * 0.5f),
                          TextRole::Caption, kept.c_str(), keptW, T::TextMuted);
        }
    }

    // Esc closes the editor first
    if (awlui::WindowFocused() && awlui::KeysFree() && awlui::KeyPressed(ImGuiKey_Escape, false)) {
        if (newRule_) newRule_.reset();
        else if (selectedRule_ != 0) selectedRule_ = 0;
        else if (selectedNote_ != 0) {
            // On the map too, or the tab would pick it up again from there
            selectedNote_ = 0;
            if (owners_.notes) owners_.notes->clearSelection();
        }
    }
    if (awlui::WindowFocused() && awlui::KeysFree() && awlui::ChordPressed(ImGuiMod_Ctrl | ImGuiKey_N)) {
        openNewRule(0, {});
    }
    pickerRight_ = x0 - 20.0f * s;
    renderAbilityPicker();
    layout.endAuthoring();
}

void MapNotesPanel::renderHead(float x0, float top, float width) {
    const float s = awlui::Scale();
    int placed = 0;
    if (owners_.notes) {
        for (const Annotation& note : owners_.notes->getAnnotations()) placed += !note.deleted && !note.isAutoGenerated;
    }
    const int rules = owners_.rules ? static_cast<int>(owners_.rules->getTriggerCount()) : 0;
    const std::string placedCount = std::to_string(placed);
    const std::string ruleCount = std::to_string(rules);
    const char* labels[2] = {L("mapnotes.tab.placed"), L("mapnotes.tab.automatic")};
    const char* counts[2] = {placedCount.c_str(), ruleCount.c_str()};
    int active = tab_ == Tab::Placed ? 0 : 1;
    awlui::MoveTo(ImVec2(x0, top));
    if (awlui::CountTabs("##mapnotes_tabs", labels, counts, 2, &active, nullptr, width)) {
        tab_ = active == 0 ? Tab::Placed : Tab::Automatic;
        clearPreview();
    }
    const float button = 28.0f * s;
    awlui::MoveTo(ImVec2(x0 + width - button, top + (awlui::CountTabsHeight() - button) * 0.5f - 2.0f * s));
    const bool menuOpen = awlui::MenuOpen("##mapnotes_more");
    if (awlui::IconButton("##mapnotes_more_button", awlui::icons::More, L("common.more"), menuOpen)) {
        awlui::OpenMenu("##mapnotes_more");
    }
    renderMoreMenu();
}

void MapNotesPanel::renderMoreMenu() {
    if (!awlui::BeginMenuPopup("##mapnotes_more", awlui::MenuAlign::Right)) return;
    AnnotationManager* notes = owners_.notes;
    AutoAnnotationTriggerManager* rules = owners_.rules;
    awlui::MenuCaption(L("mapnotes.menu.on_map"));
    // Every placed note shown or hidden at once
    int placed = 0;
    bool anyShown = false;
    if (notes) {
        for (const Annotation& note : notes->getAnnotations()) {
            if (note.deleted || note.isAutoGenerated) continue;
            ++placed;
            anyShown = anyShown || note.visible;
        }
    }
    {
        awlui::MenuItemSpec item;
        item.label = L("mapnotes.menu.placed");
        item.checked = placed > 0 && anyShown;
        item.enabled = placed > 0;
        item.reason = L("mapnotes.menu.none");
        item.keepOpen = true;
        if (awlui::MenuItem(item) && notes) {
            for (const Annotation& note : notes->getAnnotations()) {
                if (note.deleted || note.isAutoGenerated) continue;
                Annotation changed = note;
                changed.visible = !anyShown;
                notes->updateAnnotation(note.id, changed);
            }
        }
    }
    {
        awlui::MenuItemSpec item;
        item.label = L("mapnotes.menu.automatic");
        item.checked = automaticShownSetting();
        item.keepOpen = true;
        if (awlui::MenuItem(item)) {
            auto& cache = SettingsCache::instance();
            cache.get().extraValues[kAutoShownKey] = item.checked ? "false" : "true";
            cache.markDirty();
        }
    }
    awlui::MenuSeparator();
    bool anyOn = false;
    if (rules) {
        for (const AutoAnnotationTrigger& rule : rules->getTriggers()) anyOn = anyOn || rule.enabled;
    }
    {
        awlui::MenuItemSpec item;
        item.label = L("facts.note_icons");
        item.checked = NoteIconOverlay::shown();
        item.keepOpen = true;
        if (awlui::MenuItem(item)) NoteIconOverlay::setShown(!item.checked);
    }
    {
        awlui::MenuItemSpec item;
        item.label = L(anyOn ? "mapnotes.menu.all_off" : "mapnotes.menu.all_on");
        item.enabled = rules && rules->hasTriggers();
        item.reason = L("mapnotes.menu.none");
        if (awlui::MenuItem(item) && rules) {
            for (AutoAnnotationTrigger rule : rules->getTriggers()) {
                if (rule.enabled == !anyOn) continue;
                rule.enabled = !anyOn;
                rules->updateTriggerUnsaved(rule);
            }
            rules->saveToFile();
        }
    }
    {
        const int dismissed = rules ? static_cast<int>(rules->dismissed().size()) : 0;
        const std::string figure = std::to_string(dismissed);
        awlui::MenuItemSpec item;
        item.label = L("mapnotes.menu.dismissed");
        item.checked = showDismissed_ && dismissed > 0;
        item.figure = dismissed > 0 ? figure.c_str() : nullptr;
        item.enabled = dismissed > 0;
        item.reason = L("mapnotes.menu.none");
        if (awlui::MenuItem(item)) {
            showDismissed_ = !showDismissed_;
            tab_ = Tab::Automatic;
        }
    }
    awlui::MenuSeparator();
    {
        awlui::MenuItemSpec save;
        save.label = L("mapnotes.menu.save_placed");
        save.enabled = placed > 0;
        save.reason = L("mapnotes.menu.none");
        save.tooltip = L("mapnotes.menu.save_placed_tip");
        if (awlui::MenuItem(save) && notes) notes->exportManualAnnotations();
        awlui::MenuItemSpec load;
        load.label = L("mapnotes.menu.load_placed");
        load.tooltip = L("mapnotes.menu.load_placed_tip");
        if (awlui::MenuItem(load) && notes) notes->importManualAnnotations();
    }
    awlui::MenuSeparator();
    {
        awlui::MenuItemSpec clear;
        clear.label = L("mapnotes.menu.clear_placed");
        clear.style = awlui::MenuItemStyle::Danger;
        clear.enabled = placed > 0;
        clear.reason = L("mapnotes.menu.none");
        clear.keepOpen = true;
        if (awlui::MenuItem(clear)) confirmClearPlaced_ = true;
        if (confirmClearPlaced_) {
            const std::string question = LF("mapnotes.confirm.clear_placed_fmt", placed);
            const awlui::ConfirmResult answer =
                awlui::MenuConfirm("##clear_placed", question.c_str(), L("common.delete"), L("btn.keep"));
            if (answer == awlui::ConfirmResult::Confirmed && notes) {
                std::vector<uint64_t> ids;
                for (const Annotation& note : notes->getAnnotations()) {
                    if (!note.deleted && !note.isAutoGenerated) ids.push_back(note.id);
                }
                for (uint64_t id : ids) notes->deleteAnnotation(id);
                selectedNote_ = 0;
            }
            if (answer != awlui::ConfirmResult::None) confirmClearPlaced_ = false;
        }
    }
    awlui::EndMenuPopup();
}

// --- The strip under the bar ---------------------------------------------------------

float MapNotesPanel::drawStrip(float top) {
    if (!strip_ || !owners_.rules) return 0.0f;
    const AutoAnnotationTrigger* rule = owners_.rules->getTrigger(strip_->ruleId);
    if (!rule) {
        strip_.reset();
        return 0.0f;
    }
    const float s = awlui::Scale();
    const float height = 40.0f * s;
    const ImVec2 page = awlui::PageOrigin();
    const ImVec2 pageSize = awlui::PageSize();
    const awlui::BandFrame band = awlui::BeginBand("##MapNoteStrip", top, height);
    const ImVec2 min(page.x, top);
    const ImVec2 max(page.x + pageSize.x, top + height);
    awlui::BarStrip(min, max, &T::Success);
    awlui::StripButton buttons[2];
    buttons[0].label = L("common.edit");
    buttons[1].label = L("strip.undo");
    buttons[1].variant = awlui::ButtonVariant::Ghost;
    const map_notes::RuleSentence& sentence = sentenceFor(*rule, false);
    awlui::StripContent content;
    content.caption = L(strip_->kind == Strip::Kind::Added ? "strip.mapnote_added" : "strip.mapnote_changed");
    content.captionIcon = awlui::icons::Check;
    content.captionIconColour = T::Success;
    content.contentX = band.min.x + 170.0f * s;
    content.status = sentence.plain().c_str();
    content.statusColour = T::TextPrimary;
    content.buttons = buttons;
    content.buttonCount = 2;
    content.closeTooltip = L("btn.close");
    const awlui::StripResult answer = awlui::StripLine("##mapnote_strip", min, max, band.margin, content);
    if (awlui::MouseIn(min, max)) strip_->shownAt = awlui::Now();
    awlui::EndBand();
    if (answer.pressed == 0) {
        openRule(strip_->ruleId);
        strip_.reset();
    } else if (answer.pressed == 1) {
        if (strip_->kind == Strip::Kind::Added) {
            owners_.rules->removeTrigger(strip_->ruleId);
            if (selectedRule_ == strip_->ruleId) selectedRule_ = 0;
        } else if (strip_->before) {
            owners_.rules->updateTrigger(*strip_->before);
        }
        strip_.reset();
    } else if (answer.closed || awlui::Now() - strip_->shownAt > kStripSeconds) {
        strip_.reset();
    }
    if (strip_) awlui::KeepAnimating();
    return height;
}

// --- A boss cast's menu --------------------------------------------------------------

void MapNotesPanel::drawCastMenu(const ui::SpellMenuSubject& subject) {
    const uint32_t spellId = subject.spellId;
    const AutoAnnotationTrigger* existing = ruleForSpell(spellId);
    const boss_roles::BossAbility* found = roles_.find(spellId);
    const boss_roles::BossAbility* suggestion =
        found && boss_roles::drawsOnMap(found->role) && !existing &&
                !(owners_.rules && owners_.rules->isDismissed(spellId))
            ? found
            : nullptr;
    std::string caster = found ? found->casterName : std::string();
    if (caster.empty() && owners_.enemyCasts) {
        for (const EnemyCasts& enemy : *owners_.enemyCasts) {
            for (const EnemyCasts::Spell& spell : enemy.spells) {
                if (spell.spellId == spellId && caster.empty()) caster = enemy.name;
            }
        }
    }
    const std::optional<map_notes::Look> current = existing ? map_notes::lookOf(*existing) : std::nullopt;
    const std::optional<map_notes::Look> suggested =
        suggestion ? std::optional<map_notes::Look>(map_notes_ui::lookForRole(suggestion->role)) : std::nullopt;

    // One look: picking makes the rule, or gives the rule there the look
    const auto lookRow = [&](map_notes::Look look) {
        const std::string name = L(map_notes_ui::lookNameKey(look).c_str());
        map_notes::LookSizes sizes;
        if (suggested && *suggested == look) sizes = map_notes_ui::sizesOf(*suggestion);
        const std::string figure = map_notes_ui::lookFigure(look, sizes);
        awlui::MenuItemSpec row;
        row.label = name.c_str();
        row.figure = figure.c_str();
        row.checked = current && *current == look;
        row.glyph = awlui::ShapeGlyphFn;
        row.glyphKind = map_notes_ui::lookShapeKind(look);
        row.glyphColour = map_notes_ui::lookColour(look);
        const bool picked = awlui::MenuItem(row);
        if (awlui::LastItemHovered()) {
            // A look of the ability, on the map, after a moment over the row
            const int lookIndex = static_cast<int>(look);
            if (menuHoverLook_ != lookIndex || menuHoverSpell_ != spellId) {
                menuHoverLook_ = lookIndex;
                menuHoverSpell_ = spellId;
                menuHoverSince_ = awlui::Now();
            }
            if (awlui::Now() - menuHoverSince_ >= kHoverPreviewSeconds) {
                AutoAnnotationTrigger preview = existing ? *existing : AutoAnnotationTrigger{};
                preview.spell_id = spellId;
                map_notes::applyLook(preview, look, &sizes);
                previewRule(preview);
            } else {
                awlui::KeepAnimating();
                previewTouched_ = true;
            }
        }
        if (!picked) return;
        if (existing) {
            Strip strip;
            strip.kind = Strip::Kind::Changed;
            strip.ruleId = existing->id;
            strip.before = *existing;
            AutoAnnotationTrigger changed = *existing;
            map_notes::applyLook(changed, look, &sizes);
            changed.enabled = true;
            commitRule(changed);
            strip.shownAt = awlui::Now();
            strip_ = strip;
        } else {
            AutoAnnotationTrigger rule;
            if (suggested && *suggested == look) {
                rule = ruleFromSuggestion(*suggestion);
            } else {
                rule.spell_id = spellId;
                rule.creature_name = caster;
                map_notes::applyLook(rule, look);
            }
            Strip strip;
            strip.kind = Strip::Kind::Added;
            strip.ruleId = addRule(rule);
            strip.shownAt = awlui::Now();
            strip_ = strip;
        }
        clearPreview();
    };

    if (existing) {
        awlui::MenuCaption(L("ctx.draw.drawn_now"));
        if (!current) {
            awlui::MenuItemSpec own;
            own.label = L("mapnotes.look.yours");
            own.checked = true;
            awlui::MenuItem(own);
        }
        if (current) lookRow(*current);
        if (awlui::MenuItem(L("ctx.draw.edit"))) openRule(existing->id);
        awlui::MenuItemSpec stop;
        stop.label = L(existing->enabled ? "ctx.draw.stop" : "ctx.draw.again");
        if (awlui::MenuItem(stop) && owners_.rules) owners_.rules->toggleTrigger(existing->id);
        awlui::MenuSeparator();
        awlui::MenuCaption(L("ctx.draw.other_looks"));
        for (int i = 0; i < map_notes::kLookCount; ++i) {
            const auto look = static_cast<map_notes::Look>(i);
            if (current && *current == look) continue;
            lookRow(look);
        }
    } else {
        if (suggestion) {
            awlui::MenuCaption(L("common.suggested_from_this_pull"));
            lookRow(*suggested);
            const std::string evidence = map_notes_ui::evidenceText(*suggestion);
            awlui::MenuCaption(evidence.c_str(), &T::TextMuted, nullptr);
            awlui::MenuSeparator();
            awlui::MenuCaption(L("ctx.draw.other_looks"));
        } else {
            awlui::MenuCaption(L("ctx.draw.looks"));
        }
        for (int i = 0; i < map_notes::kLookCount; ++i) {
            const auto look = static_cast<map_notes::Look>(i);
            if (suggested && *suggested == look) continue;
            lookRow(look);
        }
    }
    awlui::MenuSeparator();
    if (awlui::MenuItem(L("ctx.draw.setup"))) openNewRule(spellId, caster);
}

#if AWOWLAB_UI_CAPTURE
void MapNotesPanel::addBossLookForCapture(map_notes::Look look) {
    if (!owners_.enemyCasts) return;
    const EnemyCasts* boss = nullptr;
    for (const EnemyCasts& enemy : *owners_.enemyCasts) {
        if (enemy.spells.empty()) continue;
        if (!boss || (enemy.isBoss && !boss->isBoss)) boss = &enemy;
    }
    if (!boss) return;
    AutoAnnotationTrigger rule;
    rule.spell_id = boss->spells.front().spellId;
    rule.creature_name = boss->name;
    map_notes::applyLook(rule, look);
    Strip strip;
    strip.ruleId = addRule(rule);
    strip.shownAt = awlui::Now();
    strip_ = strip;
}

void MapNotesPanel::selectFirstRuleForCapture() {
    if (!owners_.rules || !owners_.rules->hasTriggers()) return;
    openRule(owners_.rules->getTriggers().front().id);
}

void MapNotesPanel::startNewRuleForCapture() {
    openNewRule(0, {});
}

void MapNotesPanel::showSpellListForCapture(uint32_t encounterId, const char* search) {
    captureEncounter_ = encounterId;
    suggestionsFolded_ = true;
    suggestionsFoldSet_ = true;
    unseenFolded_ = false;
    std::snprintf(spellSearch_, sizeof(spellSearch_), "%s", search);
    openTab(Tab::Automatic);
}

void MapNotesPanel::resetForCapture() {
    open_ = false;
    captureEncounter_ = 0;
    spellsFolded_ = false;
    unseenFolded_ = true;
    spellSearch_[0] = '\0';
    tab_ = Tab::Automatic;
    everOpened_ = false;
    selectedRule_ = 0;
    selectedNote_ = 0;
    newRule_.reset();
    showDismissed_ = false;
    suggestionsFoldSet_ = false;
    confirmDeleteRule_ = 0;
    confirmDeleteNote_ = 0;
    confirmClearPlaced_ = false;
    strip_.reset();
    clearPreview();
}
#endif
