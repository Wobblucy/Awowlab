#include "UI/Benchmark/UIClassificationReview.h"
#include "UI/Benchmark/SpellRoleNames.h"

#include "Core/Benchmark/BenchmarkStore.h"
#include "Core/LocalizationManager.h"
#include "Parser/SpecializationColors.h"
#include "AwlUI/FightRow.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Components.h"
#include "AwlUI/Format.h"
#include "AwlUI/Text.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Widgets.h"
#include "UI/GroupRoster.h"
#include "UI/SpellIconLoader.h"
#include "PlayAlong/PlayAlongKeybindSettings.h"

#include <algorithm>
#include <unordered_set>
#include <cctype>
#include <cstdio>

namespace benchmark_ui {

namespace {

// The resource name for a builder resource a spell spends
const char* powerKey(int8_t powerType) {
    switch (powerType) {
        case 1:  return "power.rage";
        case 4:  return "power.combo_points";
        case 6:  return "power.runic_power";
        case 7:  return "power.soul_shards";
        case 8:  return "power.lunar_power";
        case 9:  return "power.holy_power";
        case 11: return "power.maelstrom";
        case 12: return "power.chi";
        case 13: return "power.insanity";
        case 16: return "power.arcane_charges";
        case 17: return "power.fury";
        case 19: return "power.essence";
        default: return "power.power";
    }
}

using namespace benchmark;
namespace theme = awlui::theme;
using awlui::TextRole;

// The menu's order, which is also the number keys' (1-9, then 0)
const CastRole kCastRoles[] = {
    CastRole::Filler,        CastRole::ProcConsumer, CastRole::ResourceSpender, CastRole::MajorCooldown,
    CastRole::MinorCooldown, CastRole::Trinket,      CastRole::Cantrip,         CastRole::Melee,
    CastRole::Defensive,     CastRole::Utility,
};
const char* const kCastGroups[] = {"common.damage", "common.cooldowns", "classify.group.other"};
const int kCastGroupStart[] = {0, 3, 6};
const char* const kKeys[] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", "0"};


const AuraRole kAuraRoles[] = {
    AuraRole::Proc, AuraRole::Maintenance, AuraRole::Channel, AuraRole::CooldownBuff, AuraRole::MajorCooldown,
};


std::string displayName(const ClassificationReviewContext& context, uint32_t id) {
    if (context.spellNames) {
        if (auto it = context.spellNames->find(id); it != context.spellNames->end() && !it->second.empty()) {
            return it->second;
        }
    }
    return LF("benchmark.unknown_spell", id);
}

bool nameIsAmbiguous(const ClassificationReviewContext& context, uint32_t spellId, const std::string& name) {
    if (!context.spellNames) return false;
    for (const auto& [otherId, otherName] : *context.spellNames) {
        if (otherId != spellId && otherName == name) return true;
    }
    return false;
}

// Write the rulings made on the entries back through the store, which
// rebuilds its pending lists (they drive the comparison's blocking check).
// They are collected first because confirmSpell rebuilds the maps being read.
void commit(uint16_t specId) {
    auto& store = ClassificationStore::instance();
    SpecClassification* spec = store.find(specId);
    if (!spec) return;
    std::vector<std::pair<uint32_t, CastRole>> spells;
    for (const auto& [id, spell] : spec->spells) {
        if (spell.confirmed) spells.emplace_back(id, spell.role);
    }
    std::vector<std::pair<uint32_t, AuraRole>> auras;
    for (const auto& [id, aura] : spec->auras) {
        if (aura.confirmed) auras.emplace_back(id, aura.role);
    }
    ClassificationStore::BatchGuard batch(store);
    for (const auto& [id, role] : spells) store.confirmSpell(specId, id, role);
    for (const auto& [id, role] : auras) store.confirmAura(specId, id, role);
}

} // namespace

void UIClassificationReview::setVisible(bool visible) {
    visible_ = visible;
    if (visible) justOpened_ = true;
}

bool UIClassificationReview::hasPendingWork(uint16_t specId) {
    const auto* spec = ClassificationStore::instance().find(specId);
    return spec && !spec->fullyConfirmed();
}

bool UIClassificationReview::matchesFilter(const std::string& name, uint32_t id) const {
    if (filter_[0] == '\0') return true;
    const std::string needle = awlui::format::lower(filter_);
    if (awlui::format::lower(name).find(needle) != std::string::npos) return true;
    // Also match on id, for spells whose name never resolved
    return std::to_string(id).find(needle) != std::string::npos;
}

void UIClassificationReview::takeRows(const ClassificationReviewContext& context,
                                      const SpecClassification& spec) {
    rows_.clear();
    const auto wanted = [&](bool confirmed) { return show_ == 2 || (show_ == 0) != confirmed; };
    // Waiting first, then ruled; the most cast (or applied) first inside
    // each, so what matters most to the comparison is at the top
    const auto count = [&](uint32_t id) {
        if (const auto it = spec.spells.find(id); it != spec.spells.end()) return static_cast<int>(it->second.observedCasts);
        if (const auto it = spec.auras.find(id); it != spec.auras.end()) return static_cast<int>(it->second.applications);
        return 0;
    };
    const auto order = [&](auto& list) {
        std::stable_sort(list.begin(), list.end(), [&](const auto& a, const auto& b) {
            if (a.first != b.first) return !a.first;
            const int ca = count(a.second), cb = count(b.second);
            if (ca != cb) return ca > cb;
            return awlui::format::lower(displayName(context, a.second)) < awlui::format::lower(displayName(context, b.second));
        });
    };
    std::vector<std::pair<bool, uint32_t>> spells;
    for (const auto& [id, spell] : spec.spells) {
        if (wanted(spell.confirmed) && matchesFilter(displayName(context, id), id)) spells.emplace_back(spell.confirmed, id);
    }
    std::vector<std::pair<bool, uint32_t>> auras;
    for (const auto& [id, aura] : spec.auras) {
        if (wanted(aura.confirmed) && matchesFilter(displayName(context, id), id)) auras.emplace_back(aura.confirmed, id);
    }
    order(spells);
    order(auras);
    for (const auto& [ruled, id] : spells) rows_.emplace_back(false, id);
    casts_ = static_cast<int>(rows_.size());
    for (const auto& [ruled, id] : auras) rows_.emplace_back(true, id);
    shownFor_ = show_;
    filterFor_ = filter_;
    cursor_ = std::clamp(cursor_, 0, std::max(0, static_cast<int>(rows_.size()) - 1));
}

bool UIClassificationReview::renderBody(const ClassificationReviewContext& context, float left, float top, float right,
                                        float bottom) {
    const float s = awlui::Scale();
    const float width = right - left;
    auto& store = ClassificationStore::instance();
    SpecClassification* spec = store.find(context.specId);
    if (!spec) {
        awlui::TextAt(ImVec2(left, top), TextRole::Secondary, L("classify.empty"), width);
        return false;
    }

    int waiting = 0;
    int ruled = 0;
    for (const auto& [id, spell] : spec->spells) (spell.confirmed ? ruled : waiting)++;
    for (const auto& [id, aura] : spec->auras) (aura.confirmed ? ruled : waiting)++;
    if (show_ < 0) show_ = waiting > 0 ? 0 : 2;
    const bool hadWaiting = waiting > 0;

    // The toolbar: what to show, a search, and confirming every suggestion
    const float controlH = theme::ControlHeight * s;
    const float barH = 36.0f * s;
    const std::string waitingText = std::to_string(waiting);
    const std::string ruledText = std::to_string(ruled);
    const std::string allText = std::to_string(waiting + ruled);
    const char* showLabels[] = {L("classify.tab_waiting"), L("classify.tab_ruled"), L("classify.tab_all")};
    const char* showCounts[] = {waitingText.c_str(), ruledText.c_str(), allText.c_str()};
    awlui::TextAt(ImVec2(left, top + (barH - awlui::LineHeight(TextRole::Caption)) * 0.5f), TextRole::Caption,
                  L("classify.show"), 0.0f, theme::TextMuted);
    awlui::MoveTo(ImVec2(left + awlui::TextWidth(TextRole::Caption, L("classify.show")) + 12.0f * s,
                                     top + (barH - controlH - 8.0f * s) * 0.5f));
    awlui::CountTabs("##show", showLabels, showCounts, 3, &show_);

    bool changed = false;
    float x = right;
    if (waiting > 0) {
        const std::string confirmAll = LF("classify.confirm_n", waiting);
        const float w = awlui::ButtonWidth(confirmAll.c_str(), awlui::ButtonSize::Md, false, false,
                                           awlui::ButtonVariant::Primary, "Ctrl+Enter");
        x -= w;
        awlui::MoveTo(ImVec2(x, top + (barH - controlH) * 0.5f));
        const bool all = awlui::ChordPressed(ImGuiMod_Ctrl | ImGuiKey_Enter);
        if (awlui::Button(confirmAll.c_str(), awlui::ButtonVariant::Primary, awlui::ButtonSize::Md, ImVec2(0, 0),
                          nullptr, false, "Ctrl+Enter") || all) {
            store.confirmAllSuggested(context.specId);
            spec = store.find(context.specId);
            changed = false;   // the store wrote it already
        }
        x -= 12.0f * s;
    } else {
        const float w = awlui::TextWidth(TextRole::Caption, L("common.every_spell_has_a_role"));
        x -= w;
        awlui::TextAt(ImVec2(x, top + (barH - awlui::LineHeight(TextRole::Caption)) * 0.5f), TextRole::Caption,
                      L("common.every_spell_has_a_role"), 0.0f, theme::Success);
        x -= 16.0f * s;
    }
    const float searchW = 240.0f * s;
    awlui::MoveTo(ImVec2(x - searchW, top + (barH - controlH) * 0.5f));
    awlui::SearchField("##classify_search", filter_, sizeof(filter_), L("classify.filter_hint"), searchW);
    if (!spec) return false;
    if (show_ != shownFor_ || filterFor_ != filter_) {
        takeRows(context, *spec);
        // The icon loader learns which file each id uses on request
        if (context.iconLoader) {
            std::unordered_set<uint32_t> ids;
            for (const auto& [isBuff, id] : rows_) ids.insert(id);
            context.iconLoader->loadMappingsForIds(ids);
        }
    }

    // The table
    // Spends comes first of the figures, nearest the decision it drives
    const awlui::FigureColumn castFigures[] = {{L("classify.col.spends"), 120.0f * s},
                                               {L("common.casts"), 56.0f * s},
                                               {L("common.per_min"), 64.0f * s},
                                               {L("classify.col.apart"), 72.0f * s}};
    const awlui::FigureColumn buffFigures[] = {
        {L("classify.col.applied"), 56.0f * s}, {L("classify.col.up"), 64.0f * s}, {L("classify.col.each"), 72.0f * s}};
    awlui::RulingLayout castLayout{castFigures, 4};
    awlui::RulingLayout buffLayout{buffFigures, 3};
    if (context.keys) {
        // Both, so the reasons and figures line up under one header
        castLayout.key = 200.0f;
        buffLayout.key = 200.0f;
    }
    bool keyClicked = false;
    const float listTop = top + barH + 8.0f * s + 28.0f * s;
    awlui::MoveTo(ImVec2(left, listTop));
    awlui::BeginArea("##rulings", ImVec2(width, bottom - listTop), ImVec2(0.0f, 0.0f), true);
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    const float rowH = 40.0f * s;
    const float listW = awlui::Available().x;

    // Keys: arrows move, Enter confirms, the number keys set the role
    const int rowCount = static_cast<int>(rows_.size());
    int setRole = -1;
    bool confirmCursor = false;
    if (rowCount > 0 && awlui::KeysFree()) {
        if (awlui::KeyPressed(ImGuiKey_DownArrow)) cursor_ = std::min(cursor_ + 1, rowCount - 1);
        if (awlui::KeyPressed(ImGuiKey_UpArrow)) cursor_ = std::max(cursor_ - 1, 0);
        if (!awlui::CtrlHeld() &&
            awlui::EnterPressed()) {
            confirmCursor = true;
        }
        for (int k = 0; k < 10; ++k) {
            if (awlui::KeyPressed(static_cast<ImGuiKey>(k == 9 ? ImGuiKey_0 : ImGuiKey_1 + k))) setRole = k;
        }
        if (awlui::KeyPressed(ImGuiKey_Space)) menuRow_ = cursor_;
    }

    const auto caption = [&](const char* key, int shown, int total) {
        const std::string count = shown == total ? std::to_string(total)
                                                 : LF("classify.n_of_m", shown, total);
        awlui::ListDayHeader(L(key), count.c_str(), 30.0f * s);
    };
    for (int i = 0; i < rowCount; ++i) {
        const auto [isBuff, id] = rows_[i];
        if (i == 0 && casts_ > 0) caption("common.casts", casts_, static_cast<int>(spec->spells.size()));
        if (i == casts_) {
            awlui::Reserve(ImVec2(listW, 12.0f * s));
            caption("common.buffs", rowCount - casts_, static_cast<int>(spec->auras.size()));
        }
        const std::string name = displayName(context, id);
        const std::string idText = nameIsAmbiguous(context, id, name) ? LF("classify.spell_id", id) : std::string();
        std::string figures[4];
        std::string why;
        std::string role;
        bool ruledRow = false;
        if (!isBuff) {
            auto it = spec->spells.find(id);
            if (it == spec->spells.end()) continue;
            SpellClass& spell = it->second;
            ruledRow = spell.confirmed;
            if (spell.spendsPowerType >= 0) {
                figures[0] = LF("classify.spends_amount", spell.spendsCost, L(powerKey(spell.spendsPowerType)));
            }
            figures[1] = std::to_string(spell.observedCasts);
            char perMin[16];
            std::snprintf(perMin, sizeof(perMin), "%.1f", spell.castsPerMinute);
            figures[2] = perMin;
            const bool irregular =
                spell.basis == SuggestionBasis::Irregular || spell.basis == SuggestionBasis::Rotational;
            figures[3] = spell.observedCasts <= 1 ? "\xE2\x80\x93"
                         : irregular             ? L("classify.irregular")
                                                 : awlui::format::formatAbout(spell.medianGapMs);
            // Only what the figures don't say
            if (spec->auras.count(id)) {
                const bool window = spell.role == CastRole::MajorCooldown || spell.role == CastRole::MinorCooldown;
                why = L(window ? "classify.window_pair" : "classify.window_pair_idle");
            } else if (spell.basis == SuggestionBasis::SingleUse) {
                why = L("classify.note.single");
            } else if (spell.basis == SuggestionBasis::FasterThanGcd) {
                why = L("classify.note.fast");
            } else if (spell.basis == SuggestionBasis::AutoAttack) {
                why = L("common.auto_attack");
            } else if (spell.basis == SuggestionBasis::OffGcdProc) {
                why = L("common.proc");
            } else if (spell.basis == SuggestionBasis::DamageSpike) {
                why = L("classify.note.spike");
            } else if (spell.basis == SuggestionBasis::GameDefensive) {
                why = L("classify.note.game_defensive");
            } else if (spell.basis == SuggestionBasis::NotOnBar) {
                why = L("classify.note.not_on_bar");
            } else if (spell.basis == SuggestionBasis::GameUtility) {
                why = L("classify.note.game_utility");
            } else if (spell.basis == SuggestionBasis::GameEssential) {
                why = L("classify.note.game_essential");


            }
            role = L(castRoleKey(spell.role));
            if (i == cursor_ && setRole >= 0) {
                spell.role = kCastRoles[setRole];
                spell.confirmed = true;
                changed = true;
            }
            if (i == cursor_ && confirmCursor && !spell.confirmed) {
                spell.confirmed = true;
                changed = true;
            }
        } else {
            auto it = spec->auras.find(id);
            if (it == spec->auras.end()) continue;
            AuraClass& aura = it->second;
            ruledRow = aura.confirmed;
            figures[0] = std::to_string(aura.applications);
            char text[16];
            std::snprintf(text, sizeof(text), "%.0f%%", aura.uptimeShare * 100.0f);
            figures[1] = text;
            const double each = aura.applications > 0 ? (aura.totalUptimeMs / 1000.0) / aura.applications : 0.0;
            std::snprintf(text, sizeof(text), "%.1fs", each);
            figures[2] = text;
            if (spec->spells.count(id)) why = L("classify.window_pair_buff");
            role = L(auraRoleKey(aura.role));
            if (i == cursor_ && setRole >= 0 && setRole < static_cast<int>(std::size(kAuraRoles))) {
                aura.role = kAuraRoles[setRole];
                aura.confirmed = true;
                changed = true;
            }
            if (i == cursor_ && confirmCursor && !aura.confirmed) {
                aura.confirmed = true;
                changed = true;
            }
        }
        const char* figureTexts[4] = {figures[0].c_str(), figures[1].c_str(), figures[2].c_str(), figures[3].c_str()};
        ImTextureID icon = context.iconLoader ? context.iconLoader->getSpellIcon(id) : ImTextureID{};
        char rowId[32];
        std::snprintf(rowId, sizeof(rowId), "##ruling%d", i);

        // Play Along's key for a spell; buffs aren't pressed
        awlui::RulingKey key;
        std::string keyParts[4];
        const char* keyPartTexts[4] = {};
        if (context.keys && !isBuff) {
            const PlayAlong::Keybind& bound = context.keys->getKeybind(id);
            const bool ignored = spec->spells[id].role == CastRole::Ignored;
            const bool needed = !ignored && context.castInPull && context.castInPull->count(id);
            key.tooltip = L("playalong.key_tip");
            if (capturing_ == id) {
                const bool refused = awlui::Now() < refusedUntil_;
                key.state = refused ? awlui::KeyCellState::Refused : awlui::KeyCellState::Capturing;
                key.text = refused ? refusedText_.c_str() : L("playalong.press_a_key");
            } else if (!bound.isUnbound()) {
                key.state = awlui::KeyCellState::Set;
                if (bound.ctrl) keyParts[key.partCount++] = "Ctrl";
                if (bound.shift) keyParts[key.partCount++] = "Shift";
                if (bound.alt) keyParts[key.partCount++] = "Alt";
                keyParts[key.partCount++] = PlayAlong::PlayAlongKeybindSettings::imguiKeyToName(bound.imguiKey);
                for (int p = 0; p < key.partCount; ++p) keyPartTexts[p] = keyParts[p].c_str();
                key.parts = keyPartTexts;
            } else {
                key.state = needed ? awlui::KeyCellState::Wanted : awlui::KeyCellState::Empty;
                key.text = L("playalong.set_a_key");
            }
        }
        const awlui::RulingRowResult row =
            awlui::RulingRow(rowId, icon, name.c_str(), idText.c_str(), why.c_str(), figureTexts,
                             isBuff ? buffLayout : castLayout, role.c_str(), L("classify.suggested"), ruledRow,
                             L("classify.confirm"), L("classify.ruled"), i == cursor_, listW, rowH,
                             context.keys && !isBuff ? &key : nullptr);
        if (row.keyClicked) {
            capturing_ = id;
            captureFrame_ = awlui::FrameNumber();
            refusedUntil_ = 0.0;
            keyClicked = true;
        }
        if (row.hovered) cursor_ = i;
        if (row.confirmClicked) {
            if (isBuff) spec->auras[id].confirmed = true;
            else spec->spells[id].confirmed = true;
            changed = true;
        }
        if (row.roleClicked) menuRow_ = i;

        // The role menu, under its cell, with each role's number key
        if (menuRow_ == i) {
            awlui::OpenMenu("##role_menu");
            menuRow_ = -2 - i;   // opened; remember which row it's for
        }
        if (menuRow_ == -2 - i &&
            awlui::BeginMenuPopup("##role_menu", row.roleMin, row.roleMax, awlui::MenuAlign::Left)) {
            if (!isBuff) {
                SpellClass& spell = spec->spells[id];
                for (int g = 0; g < 3; ++g) {
                    awlui::MenuCaption(L(kCastGroups[g]));
                    const int end = g == 2 ? 10 : kCastGroupStart[g + 1];
                    for (int r = kCastGroupStart[g]; r < end; ++r) {
                        const bool current = spell.confirmed && spell.role == kCastRoles[r];
                        if (awlui::MenuItem(L(castRoleKey(kCastRoles[r])), current ? nullptr : kKeys[r], true, nullptr,
                                            awlui::MenuItemStyle::Normal, current)) {
                            spell.role = kCastRoles[r];
                            spell.confirmed = true;
                            changed = true;
                        }
                    }
                }
                awlui::MenuSeparator();
                if (awlui::MenuItem(L("classify.role.ignored"))) {
                    spell.role = CastRole::Ignored;
                    spell.confirmed = true;
                    changed = true;
                }
            } else {
                AuraClass& aura = spec->auras[id];
                for (int r = 0; r < static_cast<int>(std::size(kAuraRoles)); ++r) {
                    const bool current = aura.confirmed && aura.role == kAuraRoles[r];
                    if (awlui::MenuItem(L(auraRoleKey(kAuraRoles[r])), current ? nullptr : kKeys[r], true, nullptr,
                                        awlui::MenuItemStyle::Normal, current)) {
                        aura.role = kAuraRoles[r];
                        aura.confirmed = true;
                        changed = true;
                    }
                }
                awlui::MenuSeparator();
                if (awlui::MenuItem(L("classify.aura.unimportant"))) {
                    aura.role = AuraRole::Unimportant;
                    aura.confirmed = true;
                    changed = true;
                }
            }
            awlui::EndMenuPopup();
        } else if (menuRow_ == -2 - i && !awlui::MenuOpen("##role_menu")) {
            menuRow_ = -1;
        }
    }
    if (rowCount == 0) {
        awlui::Reserve(ImVec2(listW, 12.0f * s));
        if (filter_[0]) {
            awlui::Text(TextRole::Secondary, "%s", LF("classify.no_match", filter_).c_str());
        } else {
            awlui::Text(TextRole::Secondary, "%s", L(show_ == 0 ? "classify.none_waiting" : "classify.none_ruled"));
        }
    }
    awlui::PopSpacing();
    awlui::EndArea();

    // Taking a key: the press after the click binds it, Backspace clears it,
    // Esc or a click elsewhere keeps the old one. Play Along reads W, A, S, D,
    // V and Space itself, with any modifiers, so those can't be bound.
    if (context.keys && capturing_ != 0 && awlui::FrameNumber() != captureFrame_) {
        static constexpr ImGuiKey kPlayAlongKeys[] = {ImGuiKey_W, ImGuiKey_A, ImGuiKey_S,
                                                      ImGuiKey_D, ImGuiKey_V, ImGuiKey_Space};
        awlui::CapturedKey pressed;
        ImGuiKey refused = ImGuiKey_None;
        switch (awlui::CaptureKey(&pressed, kPlayAlongKeys, static_cast<int>(std::size(kPlayAlongKeys)), &refused)) {
            case awlui::KeyCapture::Bound: {
                PlayAlong::Keybind bound;
                bound.imguiKey = static_cast<int>(pressed.key);
                bound.ctrl = pressed.ctrl;
                bound.shift = pressed.shift;
                bound.alt = pressed.alt;
                context.keys->setKeybind(capturing_, bound);
                context.keys->save();
                capturing_ = 0;
                break;
            }
            case awlui::KeyCapture::Cleared:
                context.keys->clearKeybind(capturing_);
                context.keys->save();
                capturing_ = 0;
                break;
            case awlui::KeyCapture::Cancelled:
                capturing_ = 0;
                break;
            case awlui::KeyCapture::Refused:
                refusedText_ = LF("playalong.key_reserved",
                                  PlayAlong::PlayAlongKeybindSettings::imguiKeyToName(refused).c_str());
                refusedUntil_ = awlui::Now() + 2.5;
                break;
            case awlui::KeyCapture::Waiting:
                if (!keyClicked && awlui::MouseClicked()) capturing_ = 0;
                break;
        }
    }

    // The header goes in after the list, at the list's width less any
    // scrollbar, so its labels sit over the figures
    awlui::MoveTo(ImVec2(left, top + barH + 8.0f * s));
    awlui::RulingHeader(L("common.spell"), L("classify.col.why"), L("common.role"), castLayout, listW,
                        28.0f * s, context.keys ? L("playalong.col_key") : nullptr);

    if (changed) commit(context.specId);
    const SpecClassification* now = store.find(context.specId);
    return hadWaiting && now && now->fullyConfirmed();
}

bool UIClassificationReview::render(const ClassificationReviewContext& context) {
    if (!visible_) return false;
    const float s = awlui::Scale();
    if (justOpened_) {
        justOpened_ = false;
        hadPendingOnOpen_ = hasPendingWork(context.specId);
        show_ = -1;
        shownFor_ = -2;
    }

    std::string specLabel = context.specName;
    if (specLabel.empty() && context.specId != 0) specLabel = parser::getSpecName(context.specId);
    const awlui::Crumb crumbs[3] = {{L("common.home")}, {L("classify.title")},
                                    {specLabel.c_str(), context.specId != 0 ? specColour(context.specId) : 0u}};
    const awlui::KeyHint keys[] = {{"1-0", L("classify.key_role")}, {"Enter", L("classify.confirm")}};
    const awlui::TaskFrame frame =
        awlui::BeginTaskFrame("##SpellRoles", L("landing.title"), crumbs, 3, 1, L("common.back"), keys, 2);
    if (frame.crumbClicked == 0 || awlui::KeyPressed(ImGuiKey_Escape)) {
        visible_ = false;
    }
    const float left = frame.min.x + frame.margin;
    const float right = frame.max.x - frame.margin;
    awlui::TextAt(ImVec2(left, frame.min.y + 14.0f * s), TextRole::Body, L("classify.scope"), right - left,
                  theme::TextMuted);
    const bool finished =
        renderBody(context, left, frame.min.y + 14.0f * s + awlui::LineHeight(TextRole::Body) + 12.0f * s, right,
                   frame.max.y);
    awlui::EndTaskFrame();
    return finished && hadPendingOnOpen_;
}

} // namespace benchmark_ui
