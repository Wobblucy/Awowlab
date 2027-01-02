// UIMeterPanel_Ledger.cpp
// The meter: one toolbar line (view, time, Copy, more), column labels, a
// row per player and the total under them. The figures are formatted when
// they refresh, once a second; drawing only lays them out. The replay and
// the overlay draw the same ledger.

#include "UI/Panels/Combat/UIMeterPanel.h"
#include "UI/Panels/Combat/MissTypeLabel.h"
#include "AwlUI/Colour.h"
#include "AwlUI/Components.h"
#include "AwlUI/Format.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Ledger.h"
#include "AwlUI/Widgets.h"
#include "UI/ContextMenus.h"
#include "Color/ActorColorGenerator.h"
#include "Core/LocalizationManager.h"
#include "Core/SpellNameDatabase.h"
#include "Core/UIUtils.h"
#include "Core/UnifiedSettings.h"
#include "DeathDatabase.h"
#include "Parser/SpecializationColors.h"
#include <algorithm>
#include <cstdio>

bool opensBreakdown(MeterViewType view) {
    switch (view) {
        case MeterViewType::DamageDealt:
        case MeterViewType::HealingDone:
        case MeterViewType::DamageTaken:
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

CombatMetricType breakdownMetricFor(MeterViewType viewType) {
    switch (viewType) {
        case MeterViewType::HealingDone:
        case MeterViewType::Overhealing:
            return CombatMetricType::HealingDone;
        case MeterViewType::HealingTaken:
            // "who healed X" - synthesizes a per-spell breakdown
            // from every source that healed this actor.
            return CombatMetricType::HealingReceived;
        case MeterViewType::DamageTaken:
        case MeterViewType::DamageTakenByAbility:
            return CombatMetricType::DamageTaken;
        case MeterViewType::DamageTakenBy:
            // Rows here are players ranked by the damage they did
            // to the selected enemy, so their drill-down is damage
            // dealt - their abilities against that target - not the
            // damage they took.
            return CombatMetricType::DamageDealt;
        case MeterViewType::FriendlyFire:
            // Restrict the actor's damage breakdown to hits on
            // player targets so the drill-down only lists
            // FF-relevant spells.
            return CombatMetricType::FriendlyFire;
        case MeterViewType::EnemyHealing:
            return CombatMetricType::HealingDone;
        default:
            return CombatMetricType::DamageDealt;
    }
}

namespace {

// Each view's figure columns, in the order the view menu lists them
struct ViewColumns {
    MeterViewType view;
    int category;                   // 0 damage, 1 healing, 2 utility, 3 survival
    const char* nameKey;
    const char* labelKeys[3];       // left to right; null past the last
    float widths[3];                // at 100% text size
    const char* footerRateKey;      // "%s DPS" after the total; null for none
    const char* emptyKey;
};

constexpr ViewColumns kViewColumns[] = {
    {MeterViewType::DamageDealt, 0, "meter.view.damage_done",
     {"common.amount", "common.dps", "meter.col.share"}, {48, 52, 44}, "meter.footer.dps",
     "meter.empty.no_damage"},
    {MeterViewType::DamageTaken, 0, "common.damage_taken",
     {"common.amount", "common.dtps", "meter.col.share"}, {48, 52, 44}, "meter.footer.dtps",
     "meter.empty.no_damage_taken"},
    {MeterViewType::DamageTakenByAbility, 0, "meter.view.damage_taken_by_spell",
     {"common.amount", "common.hits", "meter.col.share"}, {48, 40, 44}, nullptr,
     "meter.empty.no_damage_taken"},
    {MeterViewType::DamageTakenBy, 0, "meter.view.damage_to_target",
     {"common.amount", "common.dps", "meter.col.share"}, {48, 52, 44}, "meter.footer.dps",
     "meter.empty.no_damage_to_target"},
    {MeterViewType::FriendlyFire, 0, "meter.view.friendly_fire",
     {"common.amount", "meter.col.share", nullptr}, {48, 44, 0}, nullptr, "meter.empty.no_friendly_fire"},
    {MeterViewType::EnemyDamage, 0, "meter.view.enemy_damage",
     {"common.amount", "common.dps", "meter.col.share"}, {48, 52, 44}, "meter.footer.dps",
     "meter.empty.no_enemy_damage"},
    {MeterViewType::HealingDone, 1, "meter.view.healing_done",
     {"common.amount", "common.hps", "meter.col.share"}, {48, 52, 44}, "meter.footer.hps",
     "meter.empty.no_healing"},
    {MeterViewType::Overhealing, 1, "meter.view.overhealing",
     {"common.overheal", "meter.col.over_share", "meter.col.share"}, {56, 48, 44}, nullptr,
     "meter.empty.no_overhealing"},
    {MeterViewType::HealingTaken, 1, "meter.view.healing_taken",
     {"common.amount", "common.hps", "meter.col.share"}, {48, 52, 44}, "meter.footer.hps",
     "meter.empty.no_healing_taken"},
    {MeterViewType::Absorbs, 1, "meter.view.absorbs",
     {"meter.col.prevented", "meter.col.share", nullptr}, {64, 44, 0}, nullptr, "meter.empty.no_absorbs"},
    {MeterViewType::EnemyHealing, 1, "meter.view.enemy_healing",
     {"common.amount", "common.hps", "meter.col.share"}, {48, 52, 44}, "meter.footer.hps",
     "meter.empty.no_enemy_healing"},
    {MeterViewType::Dispels, 2, "common.dispels",
     {"common.dispels", "meter.col.share", nullptr}, {48, 44, 0}, nullptr, "meter.empty.no_dispels"},
    {MeterViewType::Interrupts, 2, "meter.view.interrupts",
     {"meter.col.kicks", "meter.col.share", nullptr}, {40, 44, 0}, nullptr, "meter.empty.no_interrupts"},
    {MeterViewType::CCBreaks, 2, "meter.view.cc_breaks",
     {"meter.col.breaks", "meter.col.share", nullptr}, {44, 44, 0}, nullptr, "meter.empty.no_cc_breaks"},
    {MeterViewType::Deaths, 3, "common.deaths",
     {"common.deaths", "meter.col.first_at", nullptr}, {44, 52, 0}, nullptr, "meter.empty.no_deaths"},
    {MeterViewType::Avoidance, 3, "meter.view.avoidance",
     {"common.avoided", "meter.col.prevented", "meter.col.share"}, {52, 64, 44}, "meter.footer.prevented",
     "meter.empty.no_avoidance"},
};

// Damage to a target before a target is picked: one row per enemy type
constexpr ViewColumns kPickerColumns = {
    MeterViewType::DamageTakenBy, 0, "meter.view.damage_to_target",
    {"common.damage_taken", "meter.col.share", nullptr}, {64, 44, 0}, nullptr, "meter.empty.no_enemies"};

const char* const kCategoryKeys[] = {"common.damage", "common.healing", "common.utility",
                                     "meter.category.survival"};

const ViewColumns& viewColumns(MeterViewType view) {
    for (const ViewColumns& info : kViewColumns) {
        if (info.view == view) return info;
    }
    return kViewColumns[0];
}

int columnCount(const ViewColumns& info) {
    int count = 0;
    while (count < 3 && info.labelKeys[count]) ++count;
    return count;
}

// Views that grow from the first second of a pull, so an empty one in Up to
// now has simply not started yet
bool addsUpFromThePull(MeterViewType view) {
    switch (view) {
        case MeterViewType::DamageDealt:
        case MeterViewType::HealingDone:
        case MeterViewType::DamageTaken:
        case MeterViewType::DamageTakenByAbility:
        case MeterViewType::HealingTaken:
        case MeterViewType::EnemyDamage:
            return true;
        default:
            return false;
    }
}

// Views where a mob weight changes the figures. Damage to one target shows
// what was really dealt: its weight would only shrink every row alike.
bool weightedView(MeterViewType view) {
    return view == MeterViewType::DamageDealt;
}

// The spell query behind a row's "Most:" line
CombatMetricType spellMetricFor(MeterViewType view) {
    switch (view) {
        case MeterViewType::HealingDone:
        case MeterViewType::Overhealing:
        case MeterViewType::EnemyHealing:
            return CombatMetricType::HealingDone;
        case MeterViewType::DamageTaken:
            return CombatMetricType::DamageTaken;
        case MeterViewType::HealingTaken:
            return CombatMetricType::HealingReceived;
        case MeterViewType::FriendlyFire:
            return CombatMetricType::FriendlyFire;
        default:
            return CombatMetricType::DamageDealt;
    }
}

const char* const kDash = "\xE2\x80\x93";

void putFigure(char (&out)[16], const std::string& text) {
    std::snprintf(out, sizeof(out), "%s", text.c_str());
}

void putShare(char (&out)[16], double part, double total) {
    std::snprintf(out, sizeof(out), "%.1f%%", total > 0.0 ? part / total * 100.0 : 0.0);
}

void putCount(char (&out)[16], uint32_t count) {
    std::snprintf(out, sizeof(out), "%u", count);
}

// "1:12.4"
void putFightTime(char (&out)[16], int32_t ms) {
    const int32_t clamped = std::max(ms, 0);
    std::snprintf(out, sizeof(out), "%d:%02d.%d", clamped / 60000, (clamped / 1000) % 60, (clamped / 100) % 10);
}

std::string spanText(int32_t fromMs, int32_t toMs) {
    return awlui::format::formatDuration(fromMs) + kDash + awlui::format::formatDuration(toMs);
}

// Name from position data first, then from combat events (pets and
// guardians often only appear there), then the head of the GUID
std::string ledgerActorName(const std::string& guid,
                            const std::unordered_map<std::string_view, std::string_view>& guidToName,
                            const std::unordered_map<std::string, std::string>* combatGuidToName) {
    std::string name;
    if (auto it = guidToName.find(std::string_view(guid)); it != guidToName.end()) {
        name = std::string(it->second);
    } else if (combatGuidToName) {
        if (auto it2 = combatGuidToName->find(guid); it2 != combatGuidToName->end()) name = it2->second;
    }
    if (name.empty()) name = guid.substr(0, 16);
    return ui::isEnvironmentSource(guid, name) ? ui::environmentName() : name;
}

const char* spellName(uint32_t spellId) {
    if (spellId == 0) return L("common.melee");
    const char* name = SPELL_NAME(spellId);
    return name && name[0] ? name : "?";
}

}  // namespace

const char* UIMeterPanel::viewNameKey(MeterViewType view) {
    return viewColumns(view).nameKey;
}

const char* UIMeterPanel::timeLabel() const {
    if (selectedPhase_ >= 0) return phaseLabel(selectedPhase_);
    return config_.time_mode == MeterTimeMode::FullEncounter ? L("common.whole_pull") : L("meter.time.up_to_now");
}

// --- The figures ---------------------------------------------------------------

void UIMeterPanel::refreshLedger(const LedgerSources& sources,
                                 const std::shared_ptr<ActorColorGenerator>& colorGen,
                                 const std::unordered_map<std::string_view, std::string_view>& guidToName,
                                 const std::unordered_map<std::string, std::string>* combatGuidToName,
                                 uint32_t currentTime_ms) {
    const MeterViewType view = config_.view_type;
    bool refreshed = false;
    switch (view) {
        case MeterViewType::DamageTakenBy:
            refreshed = selectedTargetGuid_.empty()
                ? refreshEnemyTypes(sources.combat, colorGen, currentTime_ms)
                : refreshCombatStats(view, sources.combat, colorGen, currentTime_ms);
            break;
        case MeterViewType::Dispels:
        case MeterViewType::Interrupts:
            refreshed = refreshDispelStats(view, sources.dispel, currentTime_ms);
            break;
        case MeterViewType::CCBreaks:
            refreshed = refreshCCBreakStats(sources.aura, currentTime_ms);
            break;
        case MeterViewType::Deaths:
            refreshed = refreshDeathStats(sources.death, currentTime_ms);
            break;
        case MeterViewType::Avoidance:
            refreshed = refreshAvoidanceStats(sources.avoidance, colorGen, currentTime_ms);
            break;
        case MeterViewType::Absorbs:
            refreshed = refreshAbsorbStats(sources.absorb, currentTime_ms);
            break;
        default:
            refreshed = refreshCombatStats(view, sources.combat, colorGen, currentTime_ms);
            break;
    }
    if (sources.combat && !sources.combat->empty()) {
        pullStart_ms_ = givenPullStart_ms_ >= 0 ? givenPullStart_ms_ : std::max(sources.combat->getMinTimestamp(), 0);
        pullEnd_ms_ = std::max(sources.combat->getMaxTimestamp(), pullStart_ms_);
    }
    std::snprintf(nowLabel_, sizeof(nowLabel_), "%s",
                  awlui::format::formatDuration(static_cast<int32_t>(currentTime_ms) - pullStart_ms_).c_str());

    if (refreshed || linesDirty_ || linesView_ != view) {
        buildLines(colorGen, guidToName, combatGuidToName);
        linesDirty_ = false;
    }
}

void UIMeterPanel::buildLines(const std::shared_ptr<ActorColorGenerator>& colorGen,
                              const std::unordered_map<std::string_view, std::string_view>& guidToName,
                              const std::unordered_map<std::string, std::string>* combatGuidToName) {
    const MeterViewType view = config_.view_type;
    lines_.clear();
    linesView_ = view;
    tooltipGuid_.clear();
    footerTotal_[0] = footerRate_[0] = footerSpan_[0] = '\0';

    const auto& settings = SettingsCache::instance().get();
    const bool classBars = settings.meterClassColors;
    const ImU32 plainBar = awlui::MeterBarColour(awlui::theme::RefSeries);
    const double seconds = std::max<uint32_t>(cachedDuration_ms_, 1) / 1000.0;
    const auto rate = [seconds](int64_t amount) {
        return awlui::format::formatPerSecond(static_cast<float>(static_cast<double>(amount) / seconds));
    };

    const auto addActor = [&](const std::string& guid, double value) -> MeterLine& {
        MeterLine& line = lines_.emplace_back();
        line.guid = guid;
        line.value = value;
        const std::string full = ledgerActorName(guid, guidToName, combatGuidToName);
        line.isPlayer = guid.starts_with("Player-");
        line.isEnemy = !line.isPlayer && !ui::isActorFriendly(guid, colorGen);
        if (line.isPlayer) {
            line.name = awlui::format::playerName(full);
            line.realm = awlui::format::playerRealm(full);
            // "Name-Realm", without the region the log adds
            line.fullName = line.realm.empty() ? line.name : line.name + "-" + line.realm;
        } else {
            line.name = full;
            line.fullName = full;
        }
        const uint16_t specId = colorGen ? colorGen->getSpecId(guid) : 0;
        if (specId != 0) {
            const parser::ClassColor c = parser::getColorFromSpecId(specId);
            line.colour = ImVec4(c.rf(), c.gf(), c.bf(), 1.0f);
            line.spec = std::string(parser::getSpecName(specId)) + " " + parser::getClassName(specId);
            line.specName = parser::getSpecName(specId);
        } else if (colorGen) {
            const ActorColor c = colorGen->getCachedColor(guid);
            line.colour = ImVec4(c.r, c.g, c.b, 1.0f);
        }
        line.barColour = classBars && line.isPlayer ? awlui::MeterBarColour(line.colour) : plainBar;
        return line;
    };

    int64_t total = 0;
    switch (view) {
        case MeterViewType::DamageTakenByAbility: {
            for (const auto& spell : cachedSpellsTaken_) total += spell.amount;
            for (const auto& spell : cachedSpellsTaken_) {
                MeterLine& line = lines_.emplace_back();
                line.spellId = spell.spell_id;
                line.name = spellName(spell.spell_id);
                // The overlay names spells from the log itself
                if (currentSpellNameFallback_) {
                    const auto named = currentSpellNameFallback_->find(spell.spell_id);
                    if (named != currentSpellNameFallback_->end() && !named->second.empty()) line.name = named->second;
                }
                line.fullName = line.name;
                line.value = static_cast<double>(spell.amount);
                line.barColour = plainBar;
                putFigure(line.figures[0], awlui::format::formatAmount(spell.amount));
                putCount(line.figures[1], spell.hits);
                putShare(line.figures[2], static_cast<double>(spell.amount), static_cast<double>(total));
            }
            break;
        }
        case MeterViewType::DamageTakenBy:
            if (selectedTargetGuid_.empty()) {
                total = cachedGrandTotal_;
                for (const auto& type : cachedEnemyTypes_) {
                    MeterLine& line = addActor(type.guid, static_cast<double>(type.amount));
                    line.isEnemy = true;
                    line.barColour = plainBar;
                    // A count of spawns, not a fold: every spawn is in the figure
                    if (type.spawns > 1) line.name += " \xC3\x97" + std::to_string(type.spawns);
                    line.fullName = line.name;
                    putFigure(line.figures[0], awlui::format::formatAmount(type.amount));
                    putShare(line.figures[1], static_cast<double>(type.amount), static_cast<double>(total));
                }
                break;
            }
            [[fallthrough]];
        case MeterViewType::DamageDealt:
        case MeterViewType::HealingDone:
        case MeterViewType::DamageTaken:
        case MeterViewType::HealingTaken:
        case MeterViewType::EnemyDamage:
        case MeterViewType::EnemyHealing:
            total = cachedGrandTotal_;
            for (const auto& stats : cachedCombatStats_) {
                MeterLine& line = addActor(stats.actor_guid, static_cast<double>(stats.effective_amount));
                putFigure(line.figures[0], awlui::format::formatAmount(stats.effective_amount));
                putFigure(line.figures[1], rate(stats.effective_amount));
                putShare(line.figures[2], static_cast<double>(stats.effective_amount), static_cast<double>(total));
            }
            break;
        case MeterViewType::FriendlyFire:
            total = cachedGrandTotal_;
            for (const auto& stats : cachedCombatStats_) {
                MeterLine& line = addActor(stats.actor_guid, static_cast<double>(stats.effective_amount));
                putFigure(line.figures[0], awlui::format::formatAmount(stats.effective_amount));
                putShare(line.figures[1], static_cast<double>(stats.effective_amount), static_cast<double>(total));
            }
            break;
        case MeterViewType::Overhealing:
            total = cachedGrandTotal_;
            for (const auto& stats : cachedCombatStats_) {
                MeterLine& line = addActor(stats.actor_guid, static_cast<double>(stats.effective_amount));
                putFigure(line.figures[0], awlui::format::formatAmount(stats.effective_amount));
                const auto raw = cachedRawHealing_.find(stats.actor_guid);
                if (raw != cachedRawHealing_.end() && raw->second > 0) {
                    putShare(line.figures[1], static_cast<double>(stats.effective_amount),
                             static_cast<double>(raw->second));
                } else {
                    putFigure(line.figures[1], awlui::format::kNone);
                }
                putShare(line.figures[2], static_cast<double>(stats.effective_amount), static_cast<double>(total));
            }
            break;
        case MeterViewType::Absorbs:
            total = cachedAbsorbTotal_;
            for (const auto& stats : cachedAbsorbStats_) {
                MeterLine& line = addActor(stats.actor_guid, static_cast<double>(stats.total_absorbed));
                putFigure(line.figures[0], awlui::format::formatAmount(stats.total_absorbed));
                putShare(line.figures[1], static_cast<double>(stats.total_absorbed), static_cast<double>(total));
                for (const auto& spell : stats.spell_breakdown) {
                    if (!line.list.empty()) line.list += "\n";
                    line.list += (spell.spell_name.empty() ? std::string("?") : spell.spell_name) + "  " +
                                 awlui::format::formatAmount(spell.total_absorbed);
                }
            }
            break;
        case MeterViewType::Dispels:
        case MeterViewType::Interrupts:
            total = cachedDispelTotal_;
            for (const auto& stats : cachedDispelStats_) {
                MeterLine& line = addActor(stats.actor_guid, static_cast<double>(stats.total_count));
                putCount(line.figures[0], stats.total_count);
                putShare(line.figures[1], stats.total_count, static_cast<double>(total));
                for (const auto& spell : stats.spell_breakdown) {
                    if (!line.list.empty()) line.list += "\n";
                    line.list += spell.extra_spell_name + " \xC3\x97" + std::to_string(spell.count);
                }
            }
            break;
        case MeterViewType::CCBreaks:
            total = cachedCCBreakTotal_;
            for (const auto& stats : cachedCCBreakStats_) {
                MeterLine& line = addActor(stats.actor_guid, static_cast<double>(stats.break_count));
                putCount(line.figures[0], stats.break_count);
                putShare(line.figures[1], stats.break_count, static_cast<double>(total));
                for (const auto& broke : stats.breakdown) {
                    if (!line.list.empty()) line.list += "\n";
                    line.list += broke.cc_spell_name + " \xC3\x97" + std::to_string(broke.count);
                }
            }
            break;
        case MeterViewType::Deaths: {
            // In the order they first died
            total = cachedDeathTotal_;
            std::unordered_map<std::string, size_t> at;
            std::vector<uint32_t> counts;
            for (size_t i = 0; i < cachedDeathActorGuids_.size(); ++i) {
                const std::string& guid = cachedDeathActorGuids_[i];
                auto [it, added] = at.try_emplace(guid, lines_.size());
                if (added) {
                    MeterLine& line = addActor(guid, 0.0);
                    putFightTime(line.figures[1], i < cachedDeathTimes_.size() ? cachedDeathTimes_[i] - pullStart_ms_ : 0);
                    counts.push_back(0);
                }
                counts[it->second] += 1;
            }
            for (size_t i = 0; i < lines_.size(); ++i) {
                lines_[i].value = counts[i];
                putCount(lines_[i].figures[0], counts[i]);
            }
            break;
        }
        case MeterViewType::Avoidance: {
            total = cachedAvoidanceTotal_;
            for (const auto& stats : cachedAvoidanceStats_) {
                MeterLine& line = addActor(stats.actor_guid, static_cast<double>(stats.total_count));
                putCount(line.figures[0], stats.total_count);
                putFigure(line.figures[1], stats.total_amount > 0 ? awlui::format::formatAmount(stats.total_amount)
                                                                 : std::string(awlui::format::kNone));
                putShare(line.figures[2], stats.total_count, static_cast<double>(total));
                for (const auto& kind : stats.breakdown) {
                    if (!line.list.empty()) line.list += "\n";
                    line.list += std::string(missTypeLabel(kind.type)) + " \xC3\x97" + std::to_string(kind.count);
                }
            }
            if (cachedAvoidanceAmount_ > 0) {
                std::snprintf(footerRate_, sizeof(footerRate_), "%s",
                              LF("meter.footer.prevented", awlui::format::formatAmount(cachedAvoidanceAmount_).c_str())
                                  .c_str());
            }
            break;
        }
    }

    // Highest first, ties by name; Deaths keep the order they died in
    if (view != MeterViewType::Deaths) {
        std::stable_sort(lines_.begin(), lines_.end(), [](const MeterLine& a, const MeterLine& b) {
            return a.value != b.value ? a.value > b.value : a.name < b.name;
        });
    }

    // The footer: the total, its rate, and the window it covers
    if (!lines_.empty()) {
        const bool counts = view == MeterViewType::Dispels || view == MeterViewType::Interrupts ||
                            view == MeterViewType::CCBreaks || view == MeterViewType::Deaths ||
                            view == MeterViewType::Avoidance;
        std::snprintf(footerTotal_, sizeof(footerTotal_), "%s",
                      counts ? std::to_string(total).c_str() : awlui::format::formatAmount(total).c_str());
        const ViewColumns& info = viewColumns(view);
        const bool picker = view == MeterViewType::DamageTakenBy && selectedTargetGuid_.empty();
        if (info.footerRateKey && !picker && view != MeterViewType::Avoidance) {
            std::snprintf(footerRate_, sizeof(footerRate_), "%s", LF(info.footerRateKey, rate(total).c_str()).c_str());
        }
    }
    std::snprintf(footerSpan_, sizeof(footerSpan_), "%s",
                  spanText(std::max(cachedWindowStart_ms_ - pullStart_ms_, 0),
                           std::max(cachedWindowEnd_ms_ - pullStart_ms_, 0)).c_str());

    // The cursor and the open menu stay on their players
    if (cursorRow_ >= static_cast<int>(lines_.size())) cursorRow_ = static_cast<int>(lines_.size()) - 1;
}

float UIMeterPanel::preferredHeight() const {
    // The frame's title, padding, toolbar, labels and footer, then the rows
    const int rows = std::clamp(static_cast<int>(lines_.size()), 3, 10);
    float height = 142.0f + 24.0f * static_cast<float>(rows);
    // And the notes over them
    const MeterViewType view = config_.view_type;
    if (view == MeterViewType::DamageTakenBy) height += selectedTargetGuid_.empty() ? 22.0f : 34.0f;
    if (frameCombatDb_ && frameCombatDb_->hasActiveTargetWeights() && weightedView(view)) height += 34.0f;
    return height;
}

// --- What rows do --------------------------------------------------------------

void UIMeterPanel::chooseTime(MeterTimeMode mode, int phase) {
    config_.time_mode = phase >= 0 ? MeterTimeMode::FullEncounter : mode;
    selectPhase(phase);
    linesDirty_ = true;
}

void UIMeterPanel::activateRow(size_t index) {
    if (index >= lines_.size()) return;
    const MeterLine& line = lines_[index];
    const MeterViewType view = config_.view_type;
    if (view == MeterViewType::DamageTakenBy && selectedTargetGuid_.empty()) {
        // The picker: this enemy type becomes the target
        setSelectedTarget(line.guid);
        cursorRow_ = -1;
        linesDirty_ = true;
        return;
    }
    if (line.spellId != 0 || view == MeterViewType::DamageTakenByAbility) return;
    if (view == MeterViewType::Deaths) {
        clickedActor_ = line.guid;
        return;
    }
    if (!opensBreakdown(view)) {
        rowRequest_ = MeterRowRequest{MeterRowRequest::Kind::Select, line.guid};
        // The overlay opens its avoidance details from the click
        if (view == MeterViewType::Avoidance) clickedActor_ = line.guid;
        return;
    }
    if (line.guid == breakdownShownGuid_) {
        breakdownCloseRequested_ = true;
        return;
    }
    ActorCombatStats stats;
    for (const auto& s : cachedCombatStats_) {
        if (s.actor_guid == line.guid) {
            stats = s;
            break;
        }
    }
    clickedActor_ = line.guid;
    breakdownRequest_ = ui::BreakdownRequest{line.guid, std::move(stats), cachedDuration_ms_};
    auto& cache = SettingsCache::instance();
    if (cache.get().meterBreakdownsOpened < 3) {
        cache.get().meterBreakdownsOpened += 1;
        cache.markDirty();
    }
}

std::string UIMeterPanel::lineText(const MeterLine& line) const {
    // "Merrowin 2.3M (78.9K, 17.9%)"
    std::string text = line.name + " " + line.figures[0];
    std::string rest;
    for (int i = 1; i < 3; ++i) {
        if (!line.figures[i][0]) continue;
        if (!rest.empty()) rest += ", ";
        rest += line.figures[i];
    }
    if (!rest.empty()) text += " (" + rest + ")";
    return text;
}

std::string UIMeterPanel::copyText() const {
    // WoW chat drops everything past the first line on paste and caps a
    // message around 255 characters: the view, the span, the top five
    std::string text = std::string(L(viewColumns(config_.view_type).nameKey)) + " (" + footerSpan_ + "): ";
    const size_t count = std::min<size_t>(5, lines_.size());
    for (size_t i = 0; i < count; ++i) {
        if (i > 0) text += ", ";
        text += std::to_string(i + 1) + ". " + lines_[i].name + " " + lines_[i].figures[0];
    }
    return text;
}

void UIMeterPanel::drawRowMenu() {
    char id[40];
    std::snprintf(id, sizeof(id), "###awl.meter%d.rowmenu", instanceId_);
    if (!awlui::BeginContextMenu(id)) return;
    size_t index = lines_.size();
    for (size_t i = 0; i < lines_.size(); ++i) {
        const bool spellRow = menuSpellId_ != 0 && lines_[i].spellId == menuSpellId_;
        const bool unitRow = menuSpellId_ == 0 && !menuGuid_.empty() && lines_[i].guid == menuGuid_;
        if (spellRow || unitRow) {
            index = i;
            break;
        }
    }
    if (index < lines_.size()) {
        const MeterLine& line = lines_[index];
        if (menuSpellId_ != 0) {
            // Damage taken by spell: the spell's own menu, as on the band
            ui::SpellMenuSubject subject;
            subject.spellId = line.spellId;
            subject.name = line.name;
            subject.hostile = true;
            ui::drawSpellMenu(subject);
        } else {
            ui::UnitMenuSubject subject;
            subject.guid = line.guid;
            subject.name = line.name;
            subject.spec = line.specName;
            subject.colour = line.colour;
            subject.isPlayer = line.isPlayer;
            subject.canBreakdown = opensBreakdown(config_.view_type);
            subject.copyLine = true;
            switch (ui::drawUnitMenu(subject)) {
                case ui::UnitAction::Breakdown: activateRow(index); break;
                case ui::UnitAction::Select:
                    rowRequest_ = MeterRowRequest{MeterRowRequest::Kind::Select, line.guid};
                    break;
                case ui::UnitAction::Follow:
                    rowRequest_ = MeterRowRequest{MeterRowRequest::Kind::Follow, line.guid};
                    break;
                case ui::UnitAction::WatchDeath:
                    rowRequest_ = MeterRowRequest{MeterRowRequest::Kind::WatchDeath, line.guid};
                    break;
                case ui::UnitAction::PlayAlong:
                    rowRequest_ = MeterRowRequest{MeterRowRequest::Kind::PlayAlong, line.guid};
                    break;
                case ui::UnitAction::Appearance:
                    rowRequest_ = MeterRowRequest{MeterRowRequest::Kind::Appearance, line.guid};
                    break;
                case ui::UnitAction::CopyLine: awlui::SetClipboard(lineText(line).c_str()); break;
                case ui::UnitAction::None: break;
            }
        }
    }
    awlui::EndContextMenu();
}

void UIMeterPanel::drawRowTooltip(const MeterLine& line, float meterLeft, float rowTop) {
    const float s = awlui::Scale();
    const MeterViewType view = config_.view_type;
    const bool picker = view == MeterViewType::DamageTakenBy && selectedTargetGuid_.empty();

    // The three biggest spells, asked for once per row per refresh
    const bool wantsMost = opensBreakdown(view) && !picker && view != MeterViewType::DamageTakenBy && frameCombatDb_;
    if (wantsMost && tooltipGuid_ != line.guid) {
        tooltipGuid_ = line.guid;
        tooltipMost_.clear();
        auto spells = frameCombatDb_->getSpellBreakdown(line.guid, spellMetricFor(view), cachedWindowStart_ms_,
                                                        cachedWindowEnd_ms_);
        int64_t sum = 0;
        for (const auto& spell : spells) sum += spell.effective_amount;
        std::sort(spells.begin(), spells.end(), [](const SpellCombatStats& a, const SpellCombatStats& b) {
            return a.effective_amount > b.effective_amount;
        });
        std::string most;
        for (size_t i = 0; i < spells.size() && i < 3 && sum > 0; ++i) {
            if (!most.empty()) most += ", ";
            char share[16];
            std::snprintf(share, sizeof(share), " %.0f%%",
                          static_cast<double>(spells[i].effective_amount) / static_cast<double>(sum) * 100.0);
            most += std::string(spellName(spells[i].spell_id)) + share;
        }
        if (!most.empty()) tooltipMost_ = LF("meter.row.tip_most", most.c_str());
    }

    if (!awlui::BeginRichTooltipLeftOf(ImVec2(meterLeft, rowTop), 360.0f * s)) return;
    awlui::TextIn(awlui::TextRole::Label, line.isPlayer || line.isEnemy ? line.colour : awlui::theme::TextPrimary,
                  line.fullName.c_str());
    if (!line.spec.empty()) {
        awlui::SameLineGap(8.0f * s);
        awlui::TextIn(awlui::TextRole::Body, awlui::theme::TextMuted, line.spec.c_str());
    }

    // The figures with what they are
    const ViewColumns& info = picker ? kPickerColumns : viewColumns(view);
    std::string figures;
    for (int i = 0; i < columnCount(info); ++i) {
        if (!line.figures[i][0]) continue;
        if (!figures.empty()) figures += "  \xC2\xB7  ";
        figures += line.figures[i];
        const char* label = L(info.labelKeys[i]);
        if (std::string_view(label) != "%") figures += std::string(" ") + label;
    }
    awlui::TextIn(awlui::TextRole::NumberSmall, awlui::theme::TextPrimary, figures.c_str());

    const std::string& body = !line.list.empty() ? line.list : (wantsMost ? tooltipMost_ : line.list);
    if (!body.empty()) {
        awlui::Divider(6.0f * s);
        awlui::TextIn(awlui::TextRole::Body, awlui::theme::TextSecondary, body.c_str(), true);
    }
    if (opensBreakdown(view) && !picker && SettingsCache::instance().get().meterBreakdownsOpened < 3) {
        awlui::Divider(6.0f * s);
        awlui::TextIn(awlui::TextRole::Muted, awlui::theme::TextMuted, L("meter.row.tip_hint"));
    }
    awlui::EndRichTooltip();
}

// --- Drawing -------------------------------------------------------------------

void UIMeterPanel::drawLedger(ImVec2 bodyMin, ImVec2 bodyMax, const CombatDatabase* combatDb,
                              const std::unordered_map<std::string_view, std::string_view>& guidToName,
                              const std::unordered_map<std::string, std::string>* combatGuidToName,
                              uint32_t currentTime_ms) {
    namespace T = awlui::theme;
    const float s = awlui::Scale();
    const float width = bodyMax.x - bodyMin.x;
    const MeterViewType view = config_.view_type;
    const bool picker = view == MeterViewType::DamageTakenBy && selectedTargetGuid_.empty();
    const ViewColumns& info = picker ? kPickerColumns : viewColumns(view);
    // Under 1200 wide the column is 300: Copy moves into the more menu and
    // the rank goes. At 440 and up there is room for realms.
    const bool narrow = width < 300.0f * s;
    const bool wide = width >= 440.0f * s;
    auto& cache = SettingsCache::instance();
    const float x = bodyMin.x;
    float y = bodyMin.y;
    frameLeft_ = bodyMin.x - 12.0f * s;
    // The overlay picks its time and phase in its own header
    const bool timeMenu = !phaseControlsExternal_;

    // --- The toolbar: view, time, Copy, more
    const float button = T::ControlHeight * s;
    const float buttonsW = narrow ? button : button * 2.0f + 4.0f * s;
    const float menusRoom = width - buttonsW - 8.0f * s;
    const char* shownTime = timeLabel();
    // The view takes what the time leaves, and never less than 58%
    const float timeW = timeMenu ? awlui::MenuButtonWidth(shownTime, awlui::TextRole::Body, menusRoom) : 0.0f;
    const float viewMax = std::max(menusRoom * 0.58f, menusRoom - 4.0f * s - timeW);
    awlui::MoveTo(ImVec2(x, y + 1.0f * s));
    awlui::MenuButton("##meter_view", L(viewColumns(view).nameKey), awlui::TextRole::Label, viewMax);
    const float viewRight = awlui::LastItemMax().x;
    if (awlui::BeginMenuPopup("##meter_view")) {
        int category = -1;
        for (const ViewColumns& entry : kViewColumns) {
            if (entry.category != category) {
                category = entry.category;
                awlui::MenuCaption(L(kCategoryKeys[category]));
            }
            if (awlui::MenuItem(L(entry.nameKey), nullptr, true, nullptr, awlui::MenuItemStyle::Normal,
                                entry.view == view) &&
                entry.view != view) {
                config_.view_type = entry.view;
                cursorRow_ = -1;
                linesDirty_ = true;
            }
        }
        awlui::EndMenuPopup();
    }

    if (timeMenu) {
        awlui::MoveTo(ImVec2(viewRight + 4.0f * s, y + 1.0f * s));
        awlui::MenuButton("##meter_time", shownTime, awlui::TextRole::Body, x + menusRoom - viewRight - 4.0f * s);
    }
    if (timeMenu && awlui::BeginMenuPopup("##meter_time")) {
        const int32_t now = std::clamp(static_cast<int32_t>(currentTime_ms), pullStart_ms_, pullEnd_ms_);
        const bool upToNow = selectedPhase_ < 0 && config_.time_mode == MeterTimeMode::Cumulative;
        const bool wholePull = selectedPhase_ < 0 && config_.time_mode == MeterTimeMode::FullEncounter;
        if (awlui::MenuRadio(L("meter.time.up_to_now"), upToNow, spanText(0, now - pullStart_ms_).c_str())) {
            chooseTime(MeterTimeMode::Cumulative, -1);
        }
        if (awlui::MenuRadio(L("common.whole_pull"), wholePull, spanText(0, pullEnd_ms_ - pullStart_ms_).c_str())) {
            chooseTime(MeterTimeMode::FullEncounter, -1);
        }
        awlui::MenuCaption(L("common.phases"));
        if (phases_.empty()) {
            awlui::MenuItem(L("meter.time.no_phases"), nullptr, false);
        }
        for (int i = 0; i < static_cast<int>(phases_.size()); ++i) {
            awlui::PushId(i);
            const MeterPhase& phase = phases_[static_cast<size_t>(i)];
            if (awlui::MenuRadio(phase.label.c_str(), selectedPhase_ == i,
                                 spanText(phase.start_ms - pullStart_ms_, phase.end_ms - pullStart_ms_).c_str())) {
                chooseTime(MeterTimeMode::FullEncounter, i);
            }
            awlui::PopId();
        }
        awlui::MenuSeparator();
        if (awlui::MenuItem(L("meter.time.edit_phases"))) phaseEditorRequested_ = true;
        awlui::EndMenuPopup();
    }

    const auto copyNow = [this]() {
        lastCopied_ = copyText();
        awlui::SetClipboard(lastCopied_.c_str());
    };
    float buttonX = bodyMax.x - button;
    awlui::MoveTo(ImVec2(buttonX, y));
    if (awlui::IconButton("##meter_more", awlui::icons::More, nullptr, awlui::MenuOpen("##meter_more_menu"))) {
        awlui::OpenMenu("##meter_more_menu");
    }
    if (awlui::BeginMenuPopup("##meter_more_menu", awlui::MenuAlign::Right)) {
        if (narrow && awlui::MenuItem(L("common.copy_the_top_5_for_chat"), "Ctrl+C", !lines_.empty())) copyNow();
        bool classColours = cache.get().meterClassColors;
        if (awlui::MenuItem(L("meter.class_colors"), nullptr, true, nullptr, awlui::MenuItemStyle::Normal,
                            classColours)) {
            cache.get().meterClassColors = !classColours;
            cache.markDirty();
            // Written through at once, so the app and the overlay agree
            cache.flush();
            linesDirty_ = true;
        }
        const bool realms = cache.get().meterShowRealms;
        if (awlui::MenuItem(L("meter.menu.realms"), nullptr, true, nullptr, awlui::MenuItemStyle::Normal, realms)) {
            cache.get().meterShowRealms = !realms;
            cache.markDirty();
        }
        awlui::MenuSeparator();
        if (awlui::MenuItem(L("common.mob_weights_more"))) mobWeightsRequested_ = true;
        awlui::EndMenuPopup();
    }
    if (!narrow) {
        buttonX -= button + 4.0f * s;
        awlui::MoveTo(ImVec2(buttonX, y));
        const std::string copied = LF("meter.copied_tip", lastCopied_.c_str());
        if (awlui::CopyButton("##meter_copy", L("common.copy_the_top_5_for_chat"), copied.c_str(), !lines_.empty())) copyNow();
    }
    y += T::ControlHeight * s + 8.0f * s;

    // --- Notes that apply
    const float noteGap = 8.0f * s;
    if (combatDb && combatDb->hasActiveTargetWeights() && weightedView(view)) {
        awlui::MoveTo(ImVec2(x, y));
        if (awlui::NoteLine("##mob_weights", nullptr, L("meter.mobweights.note"), false, L("common.mob_weights"),
                            width)) {
            mobWeightsRequested_ = true;
        }
        y += awlui::NoteLineHeight() + noteGap;
    }
    if (view == MeterViewType::DamageTakenBy && !selectedTargetGuid_.empty()) {
        awlui::MoveTo(ImVec2(x, y));
        const std::string target = LF("meter.target.chosen",
                                      ledgerActorName(selectedTargetGuid_, guidToName, combatGuidToName).c_str());
        if (awlui::NoteLine("##target", nullptr, target.c_str(), false, L("meter.target.change"), width)) {
            clearSelectedTarget();
            linesDirty_ = true;
        }
        y += awlui::NoteLineHeight() + noteGap;
    }

    // --- Nothing to show
    if (lines_.empty()) {
        const bool upToNow = selectedPhase_ < 0 && config_.time_mode == MeterTimeMode::Cumulative;
        const bool notStarted = static_cast<int32_t>(currentTime_ms) < pullStart_ms_ + 1000;
        if (upToNow && (notStarted || addsUpFromThePull(view))) {
            const std::string headline = LF("meter.empty.nothing_yet", nowLabel_);
            if (awlui::EmptyNote("##meter_empty", headline.c_str(), L("meter.empty.adds_up"),
                                 L("meter.empty.show_whole"), ImVec2(x, y), bodyMax)) {
                chooseTime(MeterTimeMode::FullEncounter, -1);
            }
        } else {
            awlui::EmptyNote("##meter_empty", nullptr, L(info.emptyKey), nullptr, ImVec2(x, y), bodyMax);
        }
        return;
    }

    // --- Column labels, rows, footer
    if (picker) {
        awlui::TextAt(ImVec2(x + 4.0f * s, y + 2.0f * s), awlui::TextRole::Caption, L("meter.target.pick"), width,
                      T::TextMuted);
        y += 22.0f * s;
    }
    awlui::FigureColumn columns[3];
    const int count = columnCount(info);
    for (int i = 0; i < count; ++i) {
        columns[i].label = L(info.labelKeys[i]);
        columns[i].width = info.widths[i] * s;
    }
    const char* samples[3] = {"888.8K", nullptr, nullptr};
    awlui::FitFigureColumns(columns, count, samples);

    awlui::MoveTo(ImVec2(x, y));
    awlui::FigureLabels(nullptr, 0.0f, columns, count, width, 20.0f * s);
    y += 20.0f * s;

    const float rowH = 24.0f * s;
    // No total in a frame too low for half a row above it
    const bool showFooter = bodyMax.y - y >= awlui::LedgerFooterHeight() + rowH * 0.5f;
    const float footerH = showFooter ? awlui::LedgerFooterHeight() : 0.0f;
    const float rowsH = std::max(bodyMax.y - footerH - y, 1.0f);
    const double top = std::max(lines_.front().value, 1.0);
    const bool showRealms = wide && cache.get().meterShowRealms;
    char rowMenuId[40];
    std::snprintf(rowMenuId, sizeof(rowMenuId), "###awl.meter%d.rowmenu", instanceId_);
    const bool menuOpen = awlui::ContextMenuHeld(rowMenuId);
    const float meterLeft = bodyMin.x - 12.0f * s - 8.0f * s;
    const bool smallFigures[3] = {false, true, true};

    // Keys, while the meter has the keyboard
    if (awlui::WindowFocused() && awlui::KeysFree()) {
        const int last = static_cast<int>(lines_.size()) - 1;
        if (awlui::KeyPressed(ImGuiKey_DownArrow)) cursorRow_ = std::min(cursorRow_ + 1, last);
        if (awlui::KeyPressed(ImGuiKey_UpArrow)) cursorRow_ = std::max(cursorRow_ - 1, 0);
        if (awlui::EnterPressed() && cursorRow_ >= 0) activateRow(static_cast<size_t>(cursorRow_));
        if (awlui::KeyPressed(ImGuiKey_Escape) && !breakdownShownGuid_.empty()) breakdownCloseRequested_ = true;
        if (awlui::ChordPressed(ImGuiMod_Ctrl | ImGuiKey_C)) copyNow();
        // Shift+F10 or the Menu key: the menu of the row under the cursor
        if (awlui::MenuKeyPressed() && cursorRow_ >= 0 && cursorRow_ <= last) {
            const MeterLine& line = lines_[static_cast<size_t>(cursorRow_)];
            const bool spellRow = view == MeterViewType::DamageTakenByAbility && line.spellId != 0;
            if (!picker && (spellRow || line.spellId == 0)) {
                menuGuid_ = line.guid;
                menuSpellId_ = spellRow ? line.spellId : 0;
                char keyMenuId[40];
                std::snprintf(keyMenuId, sizeof(keyMenuId), "###awl.meter%d.rowmenu", instanceId_);
                awlui::OpenContextMenu(keyMenuId, cursorRowAt_);
            }
        }
    }

    awlui::MoveTo(ImVec2(x, y));
    // Rows sit edge to edge, their dividers between them
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    awlui::BeginArea("##meter_rows", ImVec2(width, rowsH));
    for (size_t i = 0; i < lines_.size(); ++i) {
        const MeterLine& line = lines_[i];
        awlui::LedgerLineSpec spec;
        spec.text = line.name.c_str();
        spec.tooltipText = line.fullName.c_str();
        spec.detail = showRealms && !line.realm.empty() ? line.realm.c_str() : nullptr;
        spec.rank = narrow ? 0 : static_cast<int>(i) + 1;
        spec.barFraction = static_cast<float>(std::max(line.value, 0.0) / top);
        spec.barColour = line.barColour;
        if (view == MeterViewType::DamageTakenByAbility) {
            spec.icon = ui::getSpellIconSafe(frameIcons_, line.spellId);
            spec.iconSize = 18.0f;
        }
        const char* figures[3] = {line.figures[0], line.figures[1], line.figures[2]};
        spec.figures = figures;
        spec.smallFigures = smallFigures;
        spec.cursor = (!line.guid.empty() && line.guid == breakdownShownGuid_) || static_cast<int>(i) == cursorRow_;
        spec.held = menuOpen && (menuSpellId_ != 0 ? line.spellId == menuSpellId_
                                                    : !line.guid.empty() && line.guid == menuGuid_);
        spec.ownTooltip = true;
        char id[24];
        std::snprintf(id, sizeof(id), "##row%zu", i);
        const awlui::LedgerLineResult row = awlui::LedgerLine(id, spec, columns, count, width, rowH);
        if (row.clicked) activateRow(i);
        if (static_cast<int>(i) == cursorRow_) cursorRowAt_ = ImVec2(row.min.x + 40.0f * s, (row.min.y + row.max.y) * 0.5f);
        const bool spellMenu = view == MeterViewType::DamageTakenByAbility && line.spellId != 0;
        const bool hasMenu = !picker && (spellMenu || (line.spellId == 0 && view != MeterViewType::DamageTakenByAbility));
        if (row.rightClicked && hasMenu) {
            menuGuid_ = line.guid;
            menuSpellId_ = spellMenu ? line.spellId : 0;
            awlui::OpenContextMenu(rowMenuId, awlui::MousePos());
        }
        if (row.tooltip && !awlui::AnyMenuOpen()) drawRowTooltip(line, meterLeft, row.min.y);
        // Where the breakdown's pointer goes, while the row is in sight
        if (!line.guid.empty() && line.guid == breakdownShownGuid_) {
            shownRowMidY_ = (row.min.y + row.max.y) * 0.5f;
            shownRowVisible_ = shownRowMidY_ >= y && shownRowMidY_ <= y + rowsH;
        }
    }
    drawRowMenu();
    awlui::FadeAreaBottom(24.0f * s, T::Surface1);
    awlui::EndArea();
    awlui::PopSpacing();

    if (!showFooter) return;
    awlui::MoveTo(ImVec2(x, bodyMax.y - footerH));
    awlui::LedgerFooter(L("meter.total"), footerTotal_, footerRate_[0] ? footerRate_ : nullptr, footerSpan_, width);
}
