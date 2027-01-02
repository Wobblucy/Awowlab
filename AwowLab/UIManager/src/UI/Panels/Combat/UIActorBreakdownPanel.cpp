// The breakdown beside a meter: who, four figures, their output over the
// pull, and their spells, targets and pets as ledgers. Figures are built when
// they refresh (once a second, or when the meter's time or the picked range
// moves); drawing only lays them out.

#include "UI/Panels/Combat/UIActorBreakdownPanel.h"
#include "UI/Panels/Combat/BreakdownRoles.h"
#include "Core/ReplayLayout.h"
#include "UI/ISpellIconRenderer.h"
#include "UI/ContextMenus.h"
#include "UI/SpellContextMenu.h"
#include "UI/SpellLinkOpener.h"
#include "Color/ActorColorGenerator.h"
#include "AwlUI/Colour.h"
#include "AwlUI/Components.h"
#include "AwlUI/Fields.h"
#include "AwlUI/Format.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Ledger.h"
#include "AwlUI/Timeline.h"
#include "AwlUI/Widgets.h"
#include "Core/UIUtils.h"
#include "Core/LocalizationManager.h"
#include "Core/MeterTypes.h"
#include "Core/PhaseSettings.h"
#include "Core/SpellNameDatabase.h"
#include "AvoidanceDatabase.h"
#include "Parser/SpecializationColors.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {

namespace T = awlui::theme;
using benchmark::CastRole;

constexpr float kBreakdownWidth = 480.0f;
constexpr float kBreakdownMaxHeight = 760.0f;
constexpr float kBreakdownLineHeight = 26.0f;
// The menu a right-click on a spell row opens
constexpr const char* kBreakdownSpellMenuId = "###awl.breakdown.spellmenu";
constexpr int32_t kBreakdownStepMs = 2000;
constexpr int32_t kBreakdownRefreshMs = 1000;

// Each role group's name and its colour in the share strip
struct RoleGroupInfo {
    const char* key;
    ImVec4 colour;
};
constexpr RoleGroupInfo kRoleGroups[] = {
    {"common.rotation", T::Series[0]},
    {"common.cooldowns", T::Series[5]},
    {"breakdown.group.items", T::Series[4]},
    {"common.auto_attack", T::Series[3]},
    {"breakdown.group.passive", T::Series[7]},
    {"common.pets", T::Series[2]},
    {"breakdown.group.other", T::Series[6]},
};

bool isMeleeSpell(uint32_t spellId) {
    return spellId <= benchmark::kMeleeSpellId;
}

bool isHealingBreakdown(CombatMetricType metric) {
    return metric == CombatMetricType::HealingDone || metric == CombatMetricType::HealingReceived;
}

// The figure columns of each kind of breakdown, left to right
struct BreakdownColumns {
    const char* keys[4];
    float widths[4];
};
BreakdownColumns breakdownSpellColumns(CombatMetricType metric) {
    switch (metric) {
        case CombatMetricType::HealingDone:
            return {{"common.amount", "breakdown.col.share", "common.overheal", "common.crit"},
                    {54, 46, 54, 46}};
        case CombatMetricType::DamageTaken:
            return {{"common.amount", "breakdown.col.share", "common.hits", "breakdown.col.mitigated"},
                    {54, 46, 40, 56}};
        default:
            return {{"common.amount", "breakdown.col.share", "common.hits", "common.crit"},
                    {54, 46, 40, 46}};
    }
}

void copyFigure(char (&out)[16], const std::string& text) {
    std::snprintf(out, sizeof(out), "%s", text.c_str());
}

void copyShare(char (&out)[16], double part, double total) {
    std::snprintf(out, sizeof(out), "%.1f%%", total > 0.0 ? part / total * 100.0 : 0.0);
}

std::string breakdownSpan(int32_t fromMs, int32_t toMs) {
    return awlui::format::formatDuration(std::max(fromMs, 0)) + "\xE2\x80\x93" +
           awlui::format::formatDuration(std::max(toMs, 0));
}

ImU32 packWithAlpha(ImVec4 colour, float alpha) {
    colour.w *= alpha;
    return IM_COL32(static_cast<int>(colour.x * 255.0f + 0.5f), static_cast<int>(colour.y * 255.0f + 0.5f),
                    static_cast<int>(colour.z * 255.0f + 0.5f), static_cast<int>(colour.w * 255.0f + 0.5f));
}

ImVec4 breakdownActorColour(const std::shared_ptr<ActorColorGenerator>& colorGen, const std::string& guid) {
    if (!colorGen) return T::TextPrimary;
    const uint16_t specId = colorGen->getSpecId(guid);
    if (specId != 0) {
        const parser::ClassColor c = parser::getColorFromSpecId(specId);
        return ImVec4(c.rf(), c.gf(), c.bf(), 1.0f);
    }
    const ActorColor c = colorGen->getCachedColor(guid);
    return ImVec4(c.r, c.g, c.b, 1.0f);
}

}  // namespace

UIActorBreakdownPanel::UIActorBreakdownPanel() {
    leaveOut_.loadFromSettings();
}

void UIActorBreakdownPanel::open(const std::string& actorGuid, CombatMetricType metricType) {
    const bool samePlayer = isOpen_ && actorGuid == actorGuid_;
    actorGuid_ = actorGuid;
    metricType_ = metricType;
    isOpen_ = true;
    dirty_ = true;
    if (!samePlayer) {
        // A new player starts from the list, with no spell and no range
        selectedSpell_ = 0;
        selectedPet_ = -2;
        rangeFrom_ = rangeTo_ = -1;
        specId_ = 0;
        castSpells_.clear();
        openPets_.clear();
    }
    leaveOut_.loadFromSettings();
}

void UIActorBreakdownPanel::close() {
    isOpen_ = false;
}

std::optional<int32_t> UIActorBreakdownPanel::consumeSeek() {
    auto seek = seek_;
    seek_.reset();
    return seek;
}

bool UIActorBreakdownPanel::consumeWholePull() {
    const bool wanted = wholePull_;
    wholePull_ = false;
    return wanted;
}

void UIActorBreakdownPanel::pickRange(int32_t fromMs, int32_t toMs) {
    rangeFrom_ = std::min(fromMs, toMs);
    rangeTo_ = std::max(fromMs, toMs);
    dirty_ = true;
}

void UIActorBreakdownPanel::restoreDefaults() {
    tab_ = TabSpells;
    byRole_ = false;
    selectedSpell_ = 0;
    selectedPet_ = -2;
    rangeFrom_ = rangeTo_ = -1;
    leftOutOpen_ = false;
    openPets_.clear();
    closedPetGroups_.clear();
    std::fill(std::begin(closedGroups_), std::end(closedGroups_), false);
    spellSeries_.clear();
    dirty_ = true;
}

void UIActorBreakdownPanel::showByRole(bool byRole) {
    byRole_ = byRole;
    tab_ = TabSpells;
}

std::string UIActorBreakdownPanel::spellName(uint32_t spellId, const BreakdownSources& sources) const {
    if (isMeleeSpell(spellId)) return L("common.melee");
    if (sources.spellNames) {
        if (auto it = sources.spellNames->find(spellId); it != sources.spellNames->end() && !it->second.empty()) {
            return it->second;
        }
    }
    const char* name = SPELL_NAME(spellId);
    if (name && name[0]) return name;
    return LF("format.spell_id", spellId);
}

// --- The figures ---------------------------------------------------------------

void UIActorBreakdownPanel::refresh(const BreakdownSources& sources, const BreakdownTime& time) {
    const CombatDatabase* combatDb = sources.combat;
    if (!combatDb || actorGuid_.empty()) return;

    // A change of the meter's time clears the range
    const std::string timeKey = time.label + (time.upToNow ? "+" : "");
    if (timeKey != timeKey_) {
        if (!timeKey_.empty()) rangeFrom_ = rangeTo_ = -1;
        timeKey_ = timeKey;
        dirty_ = true;
    }
    if (time.targetGuid != targetKey_) {
        targetKey_ = time.targetGuid;
        dirty_ = true;
    }

    int32_t from = time.fromMs;
    int32_t to = time.toMs;
    if (rangeFrom_ >= 0) {
        from = std::max(from, rangeFrom_);
        to = std::min(to, rangeTo_);
    }
    const double now = awlui::Now();
    const bool windowMoved = from != builtFrom_ || to != builtTo_;
    if (!dirty_ && !windowMoved && now - lastRefresh_ < kBreakdownRefreshMs / 1000.0) return;
    builtFrom_ = from;
    builtTo_ = to;
    lastRefresh_ = now;
    dirty_ = false;

    if (specId_ == 0 && sources.colorGen) {
        specId_ = sources.colorGen->getSpecId(actorGuid_);
        if (roles_) roles_->prepare(actorGuid_, specId_, castSpells_);
    }
    if (!targetKey_.empty()) {
        combatDb->loadAgainstTarget(targetFigures_, targetRecords_, actorGuid_, targetKey_, time.targetNpcId);
        combatDb = &targetFigures_;
    }
    graphColour_ = breakdownActorColour(sources.colorGen, actorGuid_);
    name_ = sources.guidToName
                ? ui::resolveActorName(actorGuid_, *sources.guidToName, 64, sources.combatGuidToName)
                : actorGuid_;
    if (actorGuid_.starts_with("Player-")) name_ = awlui::format::playerName(name_);

    stats_ = {};
    stats_.actor_guid = actorGuid_;
    leftOut_.clear();
    durationMs_ = static_cast<uint32_t>(std::max(to - from, 1));
    if (to > from || (to == from && rangeFrom_ < 0 && !time.upToNow)) {
        leaveOut_.loadFromSettings();
        const auto& leftOutIds = leaveOut_.getBlacklistedSpells();
        const bool leaving = time.leaveOutSpells && !leftOutIds.empty();
        std::vector<ActorCombatStats> all;
        if (metricType_ == CombatMetricType::DamageTaken) {
            all = combatDb->getRankedByDamageTakenWithPets(from, to, SIZE_MAX, true);
        } else {
            all = combatDb->getRankedByActorWithPets(metricType_, from, to, SIZE_MAX, true,
                                                     leaving ? &leftOutIds : nullptr);
        }
        for (auto& actor : all) {
            if (actor.actor_guid == actorGuid_) {
                stats_ = std::move(actor);
                break;
            }
        }

        // Friendly fire and healing taken have no table of their own: the
        // ranking gave the actor's plain totals, so take the filtered spells
        // and add them up
        if (metricType_ == CombatMetricType::FriendlyFire || metricType_ == CombatMetricType::HealingReceived) {
            stats_.spell_breakdown = combatDb->getSpellBreakdown(actorGuid_, metricType_, from, to);
            stats_.pet_spell_groups.clear();
            stats_.pet_breakdown.clear();
            stats_.target_breakdown.clear();
            stats_.total_amount = stats_.effective_amount = 0;
            stats_.hit_count = stats_.crit_count = 0;
            for (const auto& spell : stats_.spell_breakdown) {
                stats_.total_amount += spell.total_amount;
                stats_.effective_amount += spell.effective_amount;
                stats_.hit_count += spell.hit_count;
                stats_.crit_count += spell.crit_count;
            }
        }

        // What the meter leaves out, for putting back
        if (leaving) {
            for (auto& spell : combatDb->getSpellBreakdown(actorGuid_, metricType_, from, to)) {
                if (leftOutIds.count(spell.spell_id) && spell.effective_amount > 0) leftOut_.push_back(spell);
            }
            std::sort(leftOut_.begin(), leftOut_.end(), [](const SpellCombatStats& a, const SpellCombatStats& b) {
                return a.effective_amount > b.effective_amount;
            });
        }
    }

    buildLines(sources);
    buildSeries(*combatDb, time);
}

void UIActorBreakdownPanel::buildLines(const BreakdownSources& sources) {
    spells_.clear();
    pets_.clear();
    targets_.clear();
    petTotals_.clear();
    std::fill(std::begin(groupAmounts_), std::end(groupAmounts_), 0.0);
    std::fill(std::begin(groupCounts_), std::end(groupCounts_), 0);

    const double total = static_cast<double>(stats_.effective_amount);
    const bool healing = metricType_ == CombatMetricType::HealingDone;
    const bool taken = metricType_ == CombatMetricType::DamageTaken;
    const auto fill = [&](SpellLine& line, const SpellCombatStats& spell) {
        copyFigure(line.figures[0], awlui::format::formatAmount(spell.effective_amount));
        copyShare(line.figures[1], static_cast<double>(spell.effective_amount), total);
        if (healing || taken) {
            // Overheal for healing, what was mitigated for damage taken
            copyShare(line.figures[2], static_cast<double>(spell.total_amount - spell.effective_amount),
                     static_cast<double>(spell.total_amount));
            if (healing) copyShare(line.figures[3], spell.crit_count, spell.hit_count);
            else std::snprintf(line.figures[2], sizeof(line.figures[2]), "%u", spell.hit_count);
            if (taken) {
                copyShare(line.figures[3], static_cast<double>(spell.total_amount - spell.effective_amount),
                         static_cast<double>(spell.total_amount));
            }
        } else {
            std::snprintf(line.figures[2], sizeof(line.figures[2]), "%u", spell.hit_count);
            copyShare(line.figures[3], spell.crit_count, spell.hit_count);
        }
    };

    // What they cast, by name, for damage the log files under another id
    std::unordered_map<std::string, uint32_t> castByName;
    for (uint32_t castId : castSpells_) castByName.emplace(spellName(castId, sources), castId);

    // The player's own spells, and the group each falls in
    for (const auto& spell : stats_.spell_breakdown) {
        if (spell.effective_amount <= 0 && spell.hit_count == 0) continue;
        SpellLine& line = spells_.emplace_back();
        line.stats = &spell;
        line.spellId = spell.spell_id;
        line.name = spellName(spell.spell_id, sources);
        fill(line, spell);
        bool cast = castSpells_.count(spell.spell_id) > 0;
        line.roleSpellId = spell.spell_id;
        if (!cast) {
            if (const auto named = castByName.find(line.name); named != castByName.end()) {
                line.roleSpellId = named->second;
                cast = true;
            }
        }
        BreakdownRoles::Role role;
        if (roles_ && specId_ != 0) role = roles_->roleOf(specId_, line.roleSpellId);
        line.yours = role.changed;
        if (isMeleeSpell(spell.spell_id) || role.role == CastRole::Melee) {
            line.group = Melee;
        } else if (!cast && !role.ruled) {
            line.group = Passive;   // a fact of the log: it does damage, nobody pressed it
        } else {
            switch (role.role) {
                case CastRole::Filler:
                case CastRole::ProcConsumer:
                case CastRole::ResourceSpender:
                case CastRole::Cantrip:
                    line.group = Rotation;
                    break;
                case CastRole::MajorCooldown:
                case CastRole::MinorCooldown:
                    line.group = Cooldowns;
                    break;
                case CastRole::Trinket:
                    line.group = Items;
                    break;
                default:
                    line.group = cast ? Other : Passive;
                    break;
            }
        }
    }

    // Pets: one line per pet type, their spells under it
    for (size_t p = 0; p < stats_.pet_spell_groups.size(); ++p) {
        const PetSpellGroup& group = stats_.pet_spell_groups[p];
        PetLine& pet = pets_.emplace_back();
        pet.key = group.npc_id != 0 ? "n" + std::to_string(group.npc_id) : "g" + group.pet_guid;
        pet.name = sources.guidToName
                       ? ui::resolveActorName(group.pet_guid, *sources.guidToName, 32, sources.combatGuidToName)
                       : group.pet_guid;
        int64_t amount = 0;
        uint32_t hits = 0;
        int64_t biggest = -1;
        for (const auto& spell : group.spells) {
            amount += spell.effective_amount;
            hits += spell.hit_count;
            if (spell.effective_amount > biggest) {
                biggest = spell.effective_amount;
                pet.iconSpell = spell.spell_id;
            }
            SpellLine& line = spells_.emplace_back();
            line.stats = &spell;
            line.spellId = spell.spell_id;
            line.pet = static_cast<int>(p);
            line.group = Pets;
            line.name = spellName(spell.spell_id, sources);
            fill(line, spell);
        }
        pet.amount = amount;
        pet.hits = hits;
        copyFigure(pet.figures[0], awlui::format::formatAmount(amount));
        copyShare(pet.figures[1], static_cast<double>(amount), total);
        std::snprintf(pet.figures[2], sizeof(pet.figures[2]), "%u", hits);
    }

    // Biggest first, within each group
    std::stable_sort(spells_.begin(), spells_.end(), [](const SpellLine& a, const SpellLine& b) {
        return a.stats->effective_amount > b.stats->effective_amount;
    });
    topSpellAmount_ = 1;
    for (const SpellLine& line : spells_) {
        topSpellAmount_ = std::max(topSpellAmount_, line.stats->effective_amount);
        groupAmounts_[line.group] += static_cast<double>(line.stats->effective_amount);
        groupCounts_[line.group] += 1;
    }

    // Targets and pets as plain lines
    for (const auto& target : stats_.target_breakdown) {
        PlainLine& line = targets_.emplace_back();
        line.name = sources.guidToName
                        ? ui::resolveActorName(target.target_guid, *sources.guidToName, 32, sources.combatGuidToName)
                        : target.target_guid;
        line.amount = target.total_amount;
        copyFigure(line.figures[0], awlui::format::formatAmount(target.total_amount));
        copyShare(line.figures[1], static_cast<double>(target.total_amount), total);
        std::snprintf(line.figures[2], sizeof(line.figures[2]), "%u", target.hit_count);
    }
    for (const auto& pet : stats_.pet_breakdown) {
        PlainLine& line = petTotals_.emplace_back();
        line.name = sources.guidToName
                        ? ui::resolveActorName(pet.pet_guid, *sources.guidToName, 32, sources.combatGuidToName)
                        : pet.pet_guid;
        line.amount = pet.total_amount;
        copyFigure(line.figures[0], awlui::format::formatAmount(pet.total_amount));
        copyShare(line.figures[1], static_cast<double>(pet.total_amount), total);
        std::snprintf(line.figures[2], sizeof(line.figures[2]), "%u", pet.hit_count);
    }
    const auto byAmount = [](const PlainLine& a, const PlainLine& b) { return a.amount > b.amount; };
    std::stable_sort(targets_.begin(), targets_.end(), byAmount);
    std::stable_sort(petTotals_.begin(), petTotals_.end(), byAmount);

    // The four figures at the top
    const bool none = stats_.hit_count == 0 && stats_.effective_amount == 0;
    const auto put = [](char (&out)[24], const std::string& text) {
        std::snprintf(out, sizeof(out), "%s", text.c_str());
    };
    const double seconds = static_cast<double>(durationMs_) / 1000.0;
    const auto crit = [&]() {
        char text[16];
        copyShare(text, stats_.crit_count, stats_.hit_count);
        return std::string(text);
    };
    put(statValues_[0], awlui::format::formatAmount(stats_.effective_amount));
    put(statValues_[1], awlui::format::formatPerSecond(static_cast<float>(stats_.effective_amount / seconds)));
    if (healing) {
        put(statValues_[2], awlui::format::formatAmount(stats_.total_amount - stats_.effective_amount));
        put(statValues_[3], crit());
    } else {
        put(statValues_[2], std::to_string(stats_.hit_count));
        if (taken) {
            uint32_t avoided = 0;
            if (sources.avoidance && !sources.avoidance->empty()) {
                avoided = sources.avoidance->getBreakdownForTarget(actorGuid_, builtFrom_, builtTo_).total_count;
            }
            put(statValues_[3], std::to_string(avoided));
        } else {
            put(statValues_[3], crit());
        }
    }
    if (none) {
        for (auto& value : statValues_) put(value, awlui::format::kNone);
    }

    // The selected spell may have gone with the window
    if (selectedPet_ >= -1) {
        const bool still = std::any_of(spells_.begin(), spells_.end(), [this](const SpellLine& line) {
            return line.spellId == selectedSpell_ && line.pet == selectedPet_;
        });
        if (!still) {
            selectedSpell_ = 0;
            selectedPet_ = -2;
            spellSeries_.clear();
        }
    }
}

void UIActorBreakdownPanel::buildSeries(const CombatDatabase& combatDb, const BreakdownTime& time) {
    const auto& leftOutIds = leaveOut_.getBlacklistedSpells();
    const std::unordered_set<uint32_t>* leaving =
        time.leaveOutSpells && !leftOutIds.empty() ? &leftOutIds : nullptr;
    switch (metricType_) {
        case CombatMetricType::HealingDone:
            series_ = combatDb.getActorHealingTimeSeries(actorGuid_, 1000, leaving);
            break;
        case CombatMetricType::DamageTaken:
            series_ = combatDb.getActorDamageTakenTimeSeries(actorGuid_, 1000, nullptr);
            break;
        case CombatMetricType::HealingReceived:
            series_.clear();   // no series for what others healed them for
            break;
        default:
            series_ = combatDb.getActorDamageTimeSeries(actorGuid_, 1000, leaving);
            break;
    }

    // Per second, in 2 s steps from the pull's start
    seriesStartMs_ = time.pullStartMs;
    const int32_t length = std::max(time.pullEndMs - time.pullStartMs, 1);
    const size_t steps = static_cast<size_t>((length + kBreakdownStepMs - 1) / kBreakdownStepMs);
    playerSeries_.assign(std::max<size_t>(steps, 1), 0.0f);
    for (const auto& bucket : series_) {
        const int32_t at = bucket.timestamp_ms - time.pullStartMs;
        if (at < 0) continue;
        const size_t index = std::min(static_cast<size_t>(at / kBreakdownStepMs), playerSeries_.size() - 1);
        playerSeries_[index] += static_cast<float>(bucket.total_damage);
    }
    playerPeak_ = 0.0f;
    for (float& value : playerSeries_) {
        value /= kBreakdownStepMs / 1000.0f;
        playerPeak_ = std::max(playerPeak_, value);
    }
    std::snprintf(peakText_, sizeof(peakText_), "%s",
                  awlui::format::formatAmount(static_cast<int64_t>(playerPeak_)).c_str());
    std::snprintf(headerSpan_, sizeof(headerSpan_), "%s", breakdownSpan(time.fromMs, time.toMs).c_str());
    buildSpellSeries();
}

void UIActorBreakdownPanel::buildSpellSeries() {
    spellSeries_.clear();
    if (selectedPet_ < -1 || playerSeries_.empty()) return;
    spellSeries_.assign(playerSeries_.size(), 0.0f);
    for (const auto& bucket : series_) {
        const int32_t at = bucket.timestamp_ms - seriesStartMs_;
        if (at < 0) continue;
        for (const auto& [spellId, amount] : bucket.by_spell) {
            if (spellId != selectedSpell_) continue;
            const size_t index = std::min(static_cast<size_t>(at / kBreakdownStepMs), spellSeries_.size() - 1);
            spellSeries_[index] += static_cast<float>(amount) / (kBreakdownStepMs / 1000.0f);
        }
    }
}

// --- Drawing -------------------------------------------------------------------

void UIActorBreakdownPanel::render(const BreakdownSources& sources, const BreakdownTime& time,
                                   const BreakdownPlace& place) {
    if (!isOpen_) return;
    const float s = awlui::Scale();
    refresh(sources, time);

    const std::string title = LF("breakdown.title_fmt", time.viewName.c_str());
    auto& layout = replay::ReplayLayout::instance();
    const awlui::ToolWindowFrame frame =
        place.anchorKey ? layout.beginPanelBeside("breakdown", title.c_str(), &isOpen_, place.anchorKey,
                                                  kBreakdownWidth * s, kBreakdownMaxHeight * s)
                        : layout.beginPanel("breakdown", title.c_str(), &isOpen_);
    if (frame.shown) {
        const float width = frame.max.x - frame.min.x;
        awlui::MoveTo(frame.min);
        drawHeader(sources, time, width);

        awlui::MoveTo(ImVec2(frame.min.x, awlui::Cursor().y + 2.0f * s));
        const awlui::StatCell cells[4] = {
            {L(metricType_ == CombatMetricType::DamageTaken ? "breakdown.stat.taken"
               : isHealingBreakdown(metricType_)               ? "common.healing"
                                                            : "common.damage"),
             statValues_[0]},
            {L(metricType_ == CombatMetricType::DamageTaken ? "common.dtps"
               : isHealingBreakdown(metricType_)               ? "common.hps"
                                                            : "common.dps"),
             statValues_[1]},
            {L(metricType_ == CombatMetricType::HealingDone ? "common.overheal" : "common.hits"),
             statValues_[2]},
            {L(metricType_ == CombatMetricType::DamageTaken ? "common.avoided" : "common.crit"),
             statValues_[3]},
        };
        awlui::StatCells(cells, 4, width);

        const float graphH = (frame.max.y - frame.min.y < 600.0f * s ? 72.0f : 92.0f) * s;
        awlui::MoveTo(ImVec2(frame.min.x, awlui::Cursor().y + 6.0f * s));
        drawGraph(time, width, graphH);

        // The picked range, and a way back to the meter's time
        if (rangeFrom_ >= 0) {
            awlui::MoveTo(ImVec2(frame.min.x, awlui::Cursor().y + 6.0f * s));
            char span[64];
            std::snprintf(span, sizeof(span), "%s",
                          LF("breakdown.range_fmt", awlui::format::formatDuration(std::max(rangeFrom_, 0)).c_str(),
                             awlui::format::formatDuration(std::max(rangeTo_, 0)).c_str(),
                             static_cast<int>((rangeTo_ - rangeFrom_ + 500) / 1000))
                              .c_str());
            if (awlui::NoteLine("##range", L("breakdown.range"), span, true, L("breakdown.clear_range"), width)) {
                rangeFrom_ = rangeTo_ = -1;
                dirty_ = true;
            }
        }

        awlui::MoveTo(ImVec2(frame.min.x, awlui::Cursor().y + 8.0f * s));
        drawSpells(sources, time, awlui::Cursor(), frame.max);

        // The pointer at the meter row this is about
        if (place.anchorKey && place.rowVisible) {
            const float windowRight = frame.max.x + 12.0f * s;
            const bool beside = place.anchorLeft - windowRight <= 24.0f * s && place.anchorLeft >= windowRight;
            const bool inReach = place.rowMidY > frame.min.y - 20.0f * s && place.rowMidY < frame.max.y;
            if (beside && inReach) awlui::PointerNotch(ImVec2(windowRight + 8.0f * s, place.rowMidY), 16.0f * s);
        }

        // Esc closes the hit table first, then the breakdown; Enter closes
        // the hit table
        const bool keys = awlui::WindowFocused() && awlui::KeysFree();
        if (keys && awlui::EnterPressed() && selectedPet_ >= -1) {
            selectedSpell_ = 0;
            selectedPet_ = -2;
            spellSeries_.clear();
        } else if (keys && awlui::KeyPressed(ImGuiKey_Escape)) {
            if (selectedPet_ >= -1) {
                selectedSpell_ = 0;
                selectedPet_ = -2;
                spellSeries_.clear();
            } else {
                isOpen_ = false;
            }
        }
        lastMeasuredSize_ = awlui::ToolWindowSize();
    }
    layout.endPanel();
}

void UIActorBreakdownPanel::drawHeader(const BreakdownSources&, const BreakdownTime& time, float width) {
    const float s = awlui::Scale();
    const ImVec2 at = awlui::Cursor();
    const float height = 28.0f * s;
    const float midY = at.y + height * 0.5f;

    // The time at the right first, so the name knows where to stop
    float right = at.x + width;
    if (headerSpan_[0]) {
        const float w = awlui::TextWidth(awlui::TextRole::NumberSmall, headerSpan_);
        right -= w;
        awlui::TextAt(ImVec2(right, midY - awlui::LineHeight(awlui::TextRole::NumberSmall) * 0.5f),
                      awlui::TextRole::NumberSmall, headerSpan_, 0.0f, T::TextMuted);
        right -= 8.0f * s;
    }
    if (!time.label.empty()) {
        const float w = awlui::TextWidth(awlui::TextRole::Body, time.label.c_str());
        right -= w;
        awlui::TextAt(ImVec2(right, midY - awlui::LineHeight(awlui::TextRole::Body) * 0.5f), awlui::TextRole::Body,
                      time.label.c_str(), 0.0f, T::TextSecondary);
        right -= 16.0f * s;
    }

    const std::string& name = name_;
    const float room = std::max(right - at.x, 1.0f);
    awlui::TextAt(ImVec2(at.x, midY - awlui::LineHeight(awlui::TextRole::Label) * 0.5f), awlui::TextRole::Label,
                  name.c_str(), room, graphColour_);
    const float nameW = std::min(awlui::TextWidth(awlui::TextRole::Label, name.c_str()), room);
    if (specId_ != 0) {
        const std::string spec = std::string(parser::getSpecName(specId_)) + " " + parser::getClassName(specId_);
        const float x = at.x + nameW + 8.0f * s;
        if (x < right) {
            awlui::TextAt(ImVec2(x, midY - awlui::LineHeight(awlui::TextRole::Body) * 0.5f), awlui::TextRole::Body,
                          spec.c_str(), right - x, T::TextMuted);
        }
    }
    awlui::Reserve(ImVec2(width, height));
}

void UIActorBreakdownPanel::drawGraph(const BreakdownTime& time, float width, float height) {
    const float s = awlui::Scale();
    const ImVec2 at = awlui::Cursor();
    awlui::PullAxis axis;
    axis.x0 = at.x;
    axis.x1 = at.x + width;
    axis.lengthMs = std::max(time.pullEndMs - time.pullStartMs, 1);
    const float top = at.y;
    const float bottom = at.y + height;
    const int32_t nowMs = std::clamp(time.nowMs - time.pullStartMs, 0, axis.lengthMs);

    awlui::FillRect(ImVec2(axis.x0, top), ImVec2(axis.x1, bottom), T::Surface0, 3.0f * s);
    if (!time.phaseStartsMs.empty()) {
        std::vector<int32_t> starts;
        for (int32_t start : time.phaseStartsMs) starts.push_back(start - time.pullStartMs);
        awlui::PhaseBands(axis, top, bottom, starts.data(), static_cast<int>(starts.size()));
    }
    if (!playerSeries_.empty() && playerPeak_ > 0.0f) {
        awlui::TrackArea(axis, top + 14.0f * s, height - 14.0f * s, playerSeries_.data(),
                         static_cast<int>(playerSeries_.size()), kBreakdownStepMs, playerPeak_, graphColour_, 0.28f);
        if (!spellSeries_.empty()) {
            ImVec4 line = T::TextPrimary;
            line.w = 0.85f;
            awlui::TrackArea(axis, top + 14.0f * s, height - 14.0f * s, spellSeries_.data(),
                             static_cast<int>(spellSeries_.size()), kBreakdownStepMs, playerPeak_, line, 0.19f);
        }
        awlui::TextAt(ImVec2(axis.x0 + 6.0f * s, top + 3.0f * s), awlui::TextRole::NumberSmall, peakText_, 0.0f,
                      T::TextMuted);
    }
    // Up to now: what hasn't played yet is out of the figures
    if (time.upToNow) {
        ImVec4 scrim = T::Surface0;
        scrim.w = 0.70f;
        awlui::TrackScrim(axis, nowMs, top, bottom, scrim);
    }
    if (rangeFrom_ >= 0) {
        awlui::TrackRange(axis, rangeFrom_ - time.pullStartMs, rangeTo_ - time.pullStartMs, top, bottom);
    }
    const float nowX = std::floor(axis.xAt(nowMs));
    awlui::FillRect(ImVec2(nowX - 1.0f * s, top), ImVec2(nowX + 1.0f * s, bottom), T::TextPrimary);

    // Click to watch from there; drag to pick a range
    const awlui::RangePick pick = awlui::RangeSelect("##graph", axis, top, bottom, 1000);
    if (pick.clicked) seek_ = time.pullStartMs + pick.clickMs;
    if (pick.picked) pickRange(time.pullStartMs + pick.fromMs, time.pullStartMs + pick.toMs);
    if (pick.hovered && !pick.dragging && !awlui::AnyMenuOpen()) {
        const int32_t ms = awlui::TrackHoverMs(axis, top, bottom);
        if (ms >= 0) {
            awlui::TrackCursor(axis, top, bottom, ms);
            if (awlui::BeginRichTooltipNow()) {
                float value = 0.0f;
                if (!playerSeries_.empty()) {
                    const size_t step = static_cast<size_t>(ms / kBreakdownStepMs);
                    value = playerSeries_[std::min(step, playerSeries_.size() - 1)];
                }
                const std::string line =
                    LF("breakdown.graph_value_fmt", awlui::format::formatDuration(ms).c_str(),
                       awlui::format::formatAmount(static_cast<int64_t>(value)).c_str());
                awlui::TextIn(awlui::TextRole::NumberSmall, T::TextPrimary, line.c_str());
                awlui::TextIn(awlui::TextRole::Muted, T::TextMuted, L("breakdown.graph_tip"));
                awlui::EndRichTooltip();
            }
        }
    }

    awlui::MoveTo(ImVec2(at.x, bottom));
    awlui::TimeAxis(axis, bottom, 18.0f * s, -1);
    awlui::Reserve(ImVec2(width, 18.0f * s));
}

bool UIActorBreakdownPanel::drawEmpty(const BreakdownTime& time, ImVec2 min, ImVec2 max) {
    const bool nothing = stats_.effective_amount == 0 && stats_.hit_count == 0 && pets_.empty();
    if (!nothing) return false;
    if (rangeFrom_ >= 0) {
        const std::string text = LF("breakdown.empty_range_fmt", breakdownSpan(rangeFrom_, rangeTo_).c_str());
        if (awlui::EmptyNote("##empty", text.c_str(), nullptr, L("breakdown.clear_range"), min, max)) {
            rangeFrom_ = rangeTo_ = -1;
            dirty_ = true;
        }
        return true;
    }
    if (time.upToNow && time.nowMs <= time.pullStartMs + 1000) {
        const std::string text = LF("meter.empty.nothing_yet", awlui::format::formatDuration(
                                                                   std::max(time.nowMs - time.pullStartMs, 0))
                                                                   .c_str());
        if (awlui::EmptyNote("##empty", text.c_str(), nullptr, L("meter.empty.show_whole"), min, max)) {
            wholePull_ = true;
        }
        return true;
    }
    const std::string text = LF("breakdown.empty_window_fmt", name_.c_str());
    awlui::EmptyNote("##empty", text.c_str(), nullptr, nullptr, min, max);
    return true;
}

void UIActorBreakdownPanel::drawSpells(const BreakdownSources& sources, const BreakdownTime& time, ImVec2 min,
                                       ImVec2 max) {
    const float s = awlui::Scale();
    const float width = max.x - min.x;

    // The tabs, and List | By role at the right on Spells
    char counts[3][8];
    std::snprintf(counts[0], sizeof(counts[0]), "%zu", spells_.size());
    std::snprintf(counts[1], sizeof(counts[1]), "%zu", targets_.size());
    std::snprintf(counts[2], sizeof(counts[2]), "%zu", petTotals_.size());
    const char* labels[3] = {L("common.spells"), L("breakdown.tab.targets"), L("common.pets")};
    const char* countText[3] = {counts[0], counts[1], counts[2]};
    const bool usable[3] = {true, !targets_.empty(), !petTotals_.empty()};
    if (!usable[tab_]) tab_ = TabSpells;
    awlui::MoveTo(min);
    awlui::CountTabs("##breakdown_tabs", labels, countText, 3, &tab_, usable, width);
    const float tabsBottom = min.y + awlui::CountTabsHeight();
    if (tab_ == TabSpells && roles_) {
        const char* choices[2] = {L("breakdown.list"), L("breakdown.by_role")};
        const float w = awlui::SegmentedChoiceWidth(choices, 2);
        awlui::MoveTo(ImVec2(max.x - w, min.y + (awlui::CountTabsHeight() - 26.0f * s) * 0.5f - 2.0f * s));
        int chosen = byRole_ ? 1 : 0;
        if (awlui::SegmentedChoice("##by_role", choices, 2, &chosen)) byRole_ = chosen == 1;
    }
    float y = tabsBottom + 8.0f * s;

    if (drawEmpty(time, ImVec2(min.x, y), max)) return;

    if (tab_ == TabTargets) {
        drawPlainList(targets_, L("common.target"), ImVec2(min.x, y), max);
        return;
    }
    if (tab_ == TabPets) {
        drawPlainList(petTotals_, L("common.pet"), ImVec2(min.x, y), max);
        return;
    }

    // The role strip: how the total splits by role, even in List
    if (roles_) {
        awlui::SharePart parts[GroupCount];
        for (int g = 0; g < GroupCount; ++g) {
            parts[g].label = L(kRoleGroups[g].key);
            parts[g].amount = groupAmounts_[g];
            parts[g].colour = kRoleGroups[g].colour;
        }
        awlui::MoveTo(ImVec2(min.x, y));
        const awlui::ShareStripResult strip = awlui::ShareStrip("##roles", parts, GroupCount, width);
        hoveredShare_ = strip.hovered;
        if (strip.clicked >= 0) {
            byRole_ = true;
            closedGroups_[strip.clicked] = false;
        }
        y = awlui::Cursor().y + 4.0f * s;
    }

    // Column labels, then the lines
    const BreakdownColumns set = breakdownSpellColumns(metricType_);
    awlui::FigureColumn* columns = spellColumns_;
    for (int i = 0; i < 4; ++i) {
        columns[i].label = L(set.keys[i]);
        columns[i].width = set.widths[i] * s;
    }
    const char* samples[4] = {"888.8K", "88.8%", nullptr, "88.8%"};
    awlui::FitFigureColumns(columns, 4, samples);
    awlui::LedgerLineSpec probe;
    if (!spells_.empty()) probe.icon = ui::getSpellIconSafe(sources.icons, spells_.front().spellId);
    awlui::MoveTo(ImVec2(min.x, y));
    awlui::FigureLabels(L("common.spell"), awlui::LedgerTextX(probe), columns, 4, width, 20.0f * s);
    y += 20.0f * s;

    const float lineH = kBreakdownLineHeight * s;
    awlui::MoveTo(ImVec2(min.x, y));
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    awlui::BeginArea("##spells", ImVec2(width, std::max(max.y - y, lineH)));
    const float rowW = width - 10.0f * s;

    if (!byRole_ || !roles_) {
        // List: the player's spells by amount, pets as a line each with
        // their spells under it when open
        std::vector<int> petShown(pets_.size(), 0);
        for (size_t i = 0; i < spells_.size(); ++i) {
            const SpellLine& line = spells_[i];
            if (line.pet >= 0) continue;
            drawSpellLine(line, static_cast<int>(i), sources, rowW, 0.0f);
        }
        for (size_t p = 0; p < pets_.size(); ++p) {
            PetLine& pet = pets_[p];
            const bool open = openPets_.count(pet.key) > 0;
            awlui::LedgerLineSpec spec;
            spec.icon = ui::getSpellIconSafe(sources.icons, pet.iconSpell);
            spec.text = pet.name.c_str();
            spec.disclosure = true;
            spec.open = open;
            const char* figures[4] = {pet.figures[0], pet.figures[1], pet.figures[2], pet.figures[3]};
            const bool small[4] = {false, true, true, true};
            spec.figures = figures;
            spec.smallFigures = small;
            awlui::PushId(static_cast<int>(p) + 5000);
            const awlui::LedgerLineResult row = awlui::LedgerLine("##pet", spec, columns, 4, rowW, lineH);
            awlui::PopId();
            if (row.clicked) {
                if (open) openPets_.erase(pet.key);
                else openPets_.insert(pet.key);
            }
            if (!open) continue;
            for (size_t i = 0; i < spells_.size(); ++i) {
                if (spells_[i].pet == static_cast<int>(p)) {
                    drawSpellLine(spells_[i], static_cast<int>(i), sources, rowW, 20.0f * s);
                }
            }
        }
    } else {
        // By role: each group with its total, biggest group first; pets
        // each a group of their own
        int order[GroupCount];
        for (int g = 0; g < GroupCount; ++g) order[g] = g;
        std::stable_sort(std::begin(order), std::end(order),
                         [this](int a, int b) { return groupAmounts_[a] > groupAmounts_[b]; });
        const double total = static_cast<double>(stats_.effective_amount);
        for (int g : order) {
            if (groupCounts_[g] == 0) continue;
            if (g == Pets) {
                for (size_t p = 0; p < pets_.size(); ++p) {
                    const PetLine& pet = pets_[p];
                    const std::string label = LF("breakdown.group.pet_fmt", pet.name.c_str());
                    int count = 0;
                    for (const SpellLine& line : spells_) count += line.pet == static_cast<int>(p) ? 1 : 0;
                    const char* figures[4] = {pet.figures[0], pet.figures[1], nullptr, nullptr};
                    bool open = closedPetGroups_.count(pet.key) == 0;
                    awlui::PushId(static_cast<int>(p) + 6000);
                    awlui::LedgerGroup("##pet_group", label.c_str(), count, figures, columns, 4, rowW, lineH,
                                       &open);
                    awlui::PopId();
                    if (open) closedPetGroups_.erase(pet.key);
                    else closedPetGroups_.insert(pet.key);
                    if (!open) continue;
                    for (size_t i = 0; i < spells_.size(); ++i) {
                        if (spells_[i].pet == static_cast<int>(p)) {
                            drawSpellLine(spells_[i], static_cast<int>(i), sources, rowW, 0.0f);
                        }
                    }
                }
                continue;
            }
            char amount[16];
            char share[16];
            copyFigure(amount, awlui::format::formatAmount(static_cast<int64_t>(groupAmounts_[g])));
            copyShare(share, groupAmounts_[g], total);
            const char* figures[4] = {amount, share, nullptr, nullptr};
            bool open = !closedGroups_[g];
            awlui::PushId(g + 7000);
            awlui::LedgerGroup("##group", L(kRoleGroups[g].key), groupCounts_[g], figures, columns, 4, rowW, lineH,
                               &open);
            awlui::PopId();
            closedGroups_[g] = !open;
            if (!open) continue;
            for (size_t i = 0; i < spells_.size(); ++i) {
                if (spells_[i].group == g) drawSpellLine(spells_[i], static_cast<int>(i), sources, rowW, 0.0f);
            }
        }
    }

    // What the meter leaves out, closed by default
    if (!leftOut_.empty()) {
        char count[16];
        std::snprintf(count, sizeof(count), "%zu", leftOut_.size());
        awlui::Gap(8.0f * s);
        if (awlui::BeginDisclosure(L("breakdown.left_out"), count, &leftOutOpen_)) {
            for (size_t i = 0; i < leftOut_.size(); ++i) {
                const SpellCombatStats& spell = leftOut_[i];
                const std::string name = spellName(spell.spell_id, sources);
                char amount[16];
                copyFigure(amount, awlui::format::formatAmount(spell.effective_amount));
                const char* figures[4] = {amount, nullptr, nullptr, nullptr};
                const ImVec2 rowAt = awlui::Cursor();
                awlui::LedgerLineSpec spec;
                spec.icon = ui::getSpellIconSafe(sources.icons, spell.spell_id);
                spec.text = name.c_str();
                spec.figures = figures;
                awlui::PushId(static_cast<int>(i) + 8000);
                awlui::LedgerLine("##left_out", spec, columns, 4, rowW, lineH);
                const char* putBack = L("breakdown.put_back");
                const float w = awlui::ButtonWidth(putBack, awlui::ButtonSize::Sm, false, false,
                                                   awlui::ButtonVariant::Ghost);
                awlui::MoveTo(ImVec2(rowAt.x + rowW - w - 4.0f * s, rowAt.y + (lineH - 22.0f * s) * 0.5f));
                if (awlui::Button(putBack, awlui::ButtonVariant::Ghost, awlui::ButtonSize::Sm)) {
                    leaveOut_.unblacklistSpell(spell.spell_id);
                    leaveOut_.saveToSettings();
                    dirty_ = true;
                }
                awlui::MoveTo(ImVec2(rowAt.x, rowAt.y + lineH));
                awlui::PopId();
            }
            awlui::EndDisclosure();
        }
    }
    drawSpellMenu(sources);
    awlui::FadeAreaBottom(22.0f * s, T::Surface1);
    awlui::EndArea();
    awlui::PopSpacing();
}

void UIActorBreakdownPanel::drawSpellLine(const SpellLine& line, int index, const BreakdownSources& sources,
                                          float width, float indent) {
    const float s = awlui::Scale();
    const float lineH = kBreakdownLineHeight * s;
    const awlui::FigureColumn* columns = spellColumns_;
    const bool selected = selectedPet_ >= -1 && line.spellId == selectedSpell_ && line.pet == selectedPet_;

    awlui::LedgerLineSpec spec;
    spec.icon = ui::getSpellIconSafe(sources.icons, line.spellId);
    spec.text = line.name.c_str();
    spec.tag = line.yours ? L("breakdown.yours") : nullptr;
    spec.indent = indent;
    const char* figures[4] = {line.figures[0], line.figures[1], line.figures[2], line.figures[3]};
    const bool small[4] = {false, true, true, true};
    spec.figures = figures;
    spec.smallFigures = small;
    spec.footFraction = static_cast<float>(static_cast<double>(line.stats->effective_amount) /
                                           static_cast<double>(std::max<int64_t>(topSpellAmount_, 1)));
    spec.footColour = packWithAlpha(graphColour_, hoveredShare_ >= 0 && hoveredShare_ != line.group ? 0.15f : 0.55f);
    spec.cursor = selected;
    spec.held = awlui::ContextMenuHeld(kBreakdownSpellMenuId) && menuSpell_ == line.spellId;
    awlui::PushId(index + 1);
    const awlui::LedgerLineResult row = awlui::LedgerLine("##spell", spec, columns, 4, width, lineH);
    awlui::PopId();
    if (row.clicked) {
        if (awlui::CtrlHeld() && ui::spellLinkOpener() && !isMeleeSpell(line.spellId)) {
            ui::spellLinkOpener()(line.spellId);
        } else if (selected) {
            selectedSpell_ = 0;
            selectedPet_ = -2;
            spellSeries_.clear();
        } else {
            selectedSpell_ = line.spellId;
            selectedPet_ = line.pet;
            buildSpellSeries();
        }
    }
    if (row.rightClicked) {
        menuSpell_ = line.spellId;
        menuRoleSpell_ = line.roleSpellId;
        menuSpellName_ = line.name;
        menuPet_ = line.pet;
        awlui::OpenContextMenu(kBreakdownSpellMenuId, awlui::MousePos());
    }
    if (selected && line.stats) drawHitTable(*line.stats, width);
}

void UIActorBreakdownPanel::drawHitTable(const SpellCombatStats& spell, float width) {
    const float s = awlui::Scale();
    const ImVec2 at = awlui::Cursor();
    awlui::BeginInset("##hits", width);
    const float inner = width - 40.0f * s;
    const awlui::MiniTableColumn columns[] = {
        {L("common.hits"), inner * 0.40f},
        {L("common.share"), inner * 0.55f},
        {L("breakdown.hit.min"), inner * 0.70f},
        {L("breakdown.hit.average"), inner * 0.86f},
        {L("breakdown.hit.max"), inner},
    };
    awlui::MoveTo(ImVec2(at.x + 28.0f * s, at.y + 4.0f * s));
    awlui::MiniTableHeader(columns, 5, 22.0f * s);
    const float captionY = at.y + 4.0f * s + (22.0f * s - awlui::LineHeight(awlui::TextRole::Caption)) * 0.5f;
    awlui::TextAt(ImVec2(at.x + 28.0f * s, captionY), awlui::TextRole::Caption, L("breakdown.hit.type"), 0.0f,
                  T::TextMuted);

    const auto row = [&](const char* label, uint32_t count, int64_t total, int64_t low, int64_t high) {
        if (count == 0) return;
        char hits[16];
        char share[16];
        char lowText[16];
        char average[16];
        char highText[16];
        std::snprintf(hits, sizeof(hits), "%u", count);
        copyShare(share, count, spell.hit_count);
        copyFigure(lowText, awlui::format::formatAmount(low == INT64_MAX ? 0 : low));
        copyFigure(average, awlui::format::formatAmount(total / static_cast<int64_t>(count)));
        copyFigure(highText, awlui::format::formatAmount(high));
        const char* values[5] = {hits, share, lowText, average, highText};
        awlui::MoveTo(ImVec2(at.x + 28.0f * s, awlui::Cursor().y));
        awlui::MiniTableRow(label, values, columns, 5, true, 22.0f * s);
    };
    row(L("breakdown.hit.normal"), spell.normal_count, spell.normal_total, spell.normal_min, spell.normal_max);
    row(L("breakdown.hit.critical"), spell.crit_count, spell.crit_total, spell.crit_min, spell.crit_max);
    row(L("breakdown.hit.glancing"), spell.glance_hits.count, spell.glance_hits.total, spell.glance_hits.min,
        spell.glance_hits.max);
    row(L("breakdown.hit.blocked"), spell.blocked_hits.count, spell.blocked_hits.total, spell.blocked_hits.min,
        spell.blocked_hits.max);
    row(L("breakdown.hit.resisted"), spell.resisted_hits.count, spell.resisted_hits.total, spell.resisted_hits.min,
        spell.resisted_hits.max);
    row(L("breakdown.hit.absorbed"), spell.absorbed_hits.count, spell.absorbed_hits.total, spell.absorbed_hits.min,
        spell.absorbed_hits.max);
    awlui::MoveTo(ImVec2(at.x, awlui::Cursor().y + 6.0f * s));
    awlui::Reserve(ImVec2(width, 0.0f));
    awlui::EndInset();
}

void UIActorBreakdownPanel::drawPlainList(const std::vector<PlainLine>& lines, const char* nameLabel, ImVec2 min,
                                          ImVec2 max) {
    const float s = awlui::Scale();
    const float width = max.x - min.x;
    awlui::FigureColumn columns[3] = {
        {L("common.amount"), 54.0f * s},
        {L("breakdown.col.share"), 46.0f * s},
        {L("common.hits"), 40.0f * s},
    };
    const char* samples[3] = {"888.8K", "88.8%", nullptr};
    awlui::FitFigureColumns(columns, 3, samples);
    awlui::MoveTo(min);
    awlui::FigureLabels(nameLabel, 12.0f * s, columns, 3, width - 10.0f * s, 20.0f * s);
    const float y = min.y + 20.0f * s;
    const float lineH = kBreakdownLineHeight * s;
    awlui::MoveTo(ImVec2(min.x, y));
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    awlui::BeginArea("##plain", ImVec2(width, std::max(max.y - y, lineH)));
    const double top = lines.empty() ? 1.0 : std::max(static_cast<double>(lines.front().amount), 1.0);
    const ImU32 bar = packWithAlpha(T::RefSeries, 0.55f);
    for (size_t i = 0; i < lines.size(); ++i) {
        const PlainLine& line = lines[i];
        awlui::LedgerLineSpec spec;
        spec.text = line.name.c_str();
        const char* figures[3] = {line.figures[0], line.figures[1], line.figures[2]};
        const bool small[3] = {false, true, true};
        spec.figures = figures;
        spec.smallFigures = small;
        spec.footFraction = static_cast<float>(static_cast<double>(line.amount) / top);
        spec.footColour = bar;
        awlui::PushId(static_cast<int>(i) + 1);
        awlui::LedgerLine("##plain_line", spec, columns, 3, width - 10.0f * s, lineH);
        awlui::PopId();
    }
    awlui::FadeAreaBottom(22.0f * s, T::Surface1);
    awlui::EndArea();
    awlui::PopSpacing();
}

void UIActorBreakdownPanel::drawSpellMenu(const BreakdownSources& sources) {
    if (!awlui::BeginContextMenu(kBreakdownSpellMenuId)) return;
    ui::SpellMenuSubject subject;
    subject.spellId = menuSpell_;
    subject.name = menuSpellName_;
    subject.melee = isMeleeSpell(menuSpell_);
    subject.hostile = !actorGuid_.starts_with("Player-") && !ui::isActorFriendly(actorGuid_, sources.colorGen);
    subject.casterGuid = actorGuid_;
    subject.specId = specId_;
    subject.roleSpellId = menuRoleSpell_;
    subject.pet = menuPet_ >= 0;
    const ui::SpellAction picked = ui::drawSpellMenu(subject);
    if (picked == ui::SpellAction::Role) dirty_ = true;
    if (picked == ui::SpellAction::LeaveOut) {
        leaveOut_.loadFromSettings();
        dirty_ = true;
    }
    awlui::EndContextMenu();
}
