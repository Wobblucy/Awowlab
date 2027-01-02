#include "UI/Benchmark/UIBenchmarkReportCard.h"
#include "ReportCardModel.h"
#include "Core/UIUtils.h"
#include "Parser/SpecializationColors.h"
#include "UI/GroupRoster.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Components.h"

#include "Core/Benchmark/SpellClassification.h"
#include "Core/LocalizationManager.h"
#include "Core/MobWeightSettings.h"
#include "AwlUI/Format.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Widgets.h"
#include "AwlUI/Map.h"
#include "UI/SpellIconLoader.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace benchmark_ui {

namespace {

using namespace awlui;
using namespace benchmark;

// Icon lookup for the chart helpers. Returns nothing when the spell has no
// icon of its own, so the chart shows a name chip instead of the generic
// placeholder icon.
std::function<ImTextureID(uint32_t)> realIconLookup(SpellIconLoader* loader) {
    return [loader](uint32_t spellId) -> ImTextureID {
        if (!loader || !loader->hasRealIcon(spellId)) return ImTextureID{};
        return loader->getSpellIcon(spellId);
    };
}

// Three letters of a spell name, for the chip drawn in place of a missing
// icon on the narrow strips.
std::string chipLabel(std::string name) {
    if (ui::utf8CharCount(name) > 4) name = ui::utf8Truncate(name, 3);
    return name;
}

// Per-key totals for the user (first) and the reference (second).
template <typename Value>
using PairTotals = std::unordered_map<uint32_t, std::pair<Value, Value>>;

template <typename Value>
using PairRows = std::vector<std::pair<uint32_t, std::pair<Value, Value>>>;

// The rows with the largest gap between the two players, biggest first.
template <typename Value>
PairRows<Value> largestGapsFirst(const PairTotals<Value>& totals, size_t limit) {
    PairRows<Value> rows(totals.begin(), totals.end());
    std::sort(rows.begin(), rows.end(),
              [](const auto& a, const auto& b) {
                  return std::abs(a.second.first - a.second.second) >
                         std::abs(b.second.first - b.second.second);
              });
    if (rows.size() > limit) rows.resize(limit);
    return rows;
}

// Shared axis for a group of pair bars.
template <typename Value>
double peakOf(const PairRows<Value>& rows) {
    double peak = 1.0;
    for (const auto& [key, pair] : rows) {
        peak = std::max({peak, static_cast<double>(pair.first),
                         static_cast<double>(pair.second)});
    }
    return peak;
}

constexpr size_t kMaxPairRows = 10;

} // namespace

void UIBenchmarkReportCard::setVisible(bool visible) {
    visible_ = visible;
    if (visible) {
        justOpened_ = true;
        requestedTimeMs_ = -1;
        iconsPreloaded_ = false;
    }
}

std::string UIBenchmarkReportCard::spellName(const ReportContext& context,
                                             uint32_t spellId) const {
    if (context.spellNames) {
        if (auto it = context.spellNames->find(spellId);
            it != context.spellNames->end() && !it->second.empty()) {
            return it->second;
        }
    }
    return LF("benchmark.unknown_spell", spellId);
}

std::string UIBenchmarkReportCard::npcName(const ReportContext& context,
                                           uint32_t npcId) const {
    if (context.npcNames) {
        if (auto it = context.npcNames->find(npcId);
            it != context.npcNames->end() && !it->second.empty()) {
            return it->second;
        }
    }
    return LF("benchmark.unknown_npc", npcId);
}

namespace {

// How a finding's two values read, and which way is better
struct FindingFormat {
    enum class Unit { Amount, Count, Time, Share, Rate, None } unit = Unit::Amount;
    bool higherIsBetter = true;
    bool judged = true;
};

FindingFormat formatOf(benchmark::FindingKind kind) {
    using K = benchmark::FindingKind;
    using U = FindingFormat::Unit;
    switch (kind) {
        case K::CooldownDelayed: return {U::Time, false, true};
        case K::CooldownUnused:
        case K::CooldownFewerUses: return {U::Count, true, true};
        case K::CooldownWindowWeaker:
        case K::FillerDpsLower: return {U::Amount, true, true};
        case K::FillerIdleHigher: return {U::Share, false, true};
        case K::CastRateLower: return {U::Rate, true, true};
        case K::DamageTakenHigher: return {U::Amount, false, true};
        case K::TargetSelection: return {U::Share, true, false};
        case K::ProcWasted:
        case K::ResourceCapped: return {U::Count, false, true};
        case K::MaintenanceUptime: return {U::Share, true, true};
        case K::PhaseUncomparable: return {U::None, true, false};
    }
    return {};
}

std::string formatValue(double value, FindingFormat::Unit unit) {
    char text[32];
    switch (unit) {
        case FindingFormat::Unit::Amount: return awlui::format::formatAmount(static_cast<int64_t>(std::llround(value)));
        case FindingFormat::Unit::Count: std::snprintf(text, sizeof(text), "%.0f", value); return text;
        case FindingFormat::Unit::Time: return awlui::format::formatDuration(static_cast<int32_t>(value));
        case FindingFormat::Unit::Share: std::snprintf(text, sizeof(text), "%.0f%%", value * 100.0); return text;
        case FindingFormat::Unit::Rate: std::snprintf(text, sizeof(text), "%.1f", value); return text;
        case FindingFormat::Unit::None: break;
    }
    return {};
}

std::string formatDelta(double delta, FindingFormat::Unit unit) {
    switch (unit) {
        case FindingFormat::Unit::Amount: return awlui::format::formatSignedAmount(delta);
        case FindingFormat::Unit::Count: return awlui::format::formatSignedWhole(delta);
        case FindingFormat::Unit::Time: return awlui::format::formatSigned(delta / 1000.0, "s");
        case FindingFormat::Unit::Share: return awlui::format::formatSigned(delta * 100.0, " pts");
        case FindingFormat::Unit::Rate: return awlui::format::formatSigned(delta);
        case FindingFormat::Unit::None: break;
    }
    return {};
}

}  // namespace

void UIBenchmarkReportCard::renderVerdict(const ReportContext& context, float left, float right) {
    const float s = awlui::Scale();
    const auto& summary = context.result->summary;
    const ImVec2 at = awlui::Cursor();
    const float lineH = 40.0f * s;
    const float midY = at.y + lineH * 0.5f;
    const std::string mentor = awlui::format::playerName(context.mentorName);

    // No colour on the verdict: the difference line carries it
    const double magnitude = summary.mentorDps > 0.0 ? std::abs(summary.dpsDelta) / summary.mentorDps * 100.0 : 0.0;
    const std::string verdict = magnitude < 0.5 ? LF("benchmark.verdict_even", mentor.c_str())
                              : LF(summary.dpsDelta < 0.0 ? "benchmark.verdict_behind" : "benchmark.verdict_ahead",
                                   magnitude, mentor.c_str());
    awlui::TextAt(ImVec2(left, midY - awlui::LineHeight(awlui::TextRole::Heading) * 0.5f), awlui::TextRole::Heading,
                  verdict.c_str());
    float x = left + awlui::TextWidth(awlui::TextRole::Heading, verdict.c_str()) + 14.0f * s;

    const std::string compared = awlui::format::formatDuration(summary.comparedDurationMs);
    std::string window = summary.userDied ? LF("benchmark.window_died", compared.c_str(),
                                               awlui::format::playerName(context.userName).c_str())
                       : summary.cappedByMentor ? LF("benchmark.window_mentor_end", compared.c_str())
                                                : LF("benchmark.window_survived", compared.c_str());
    if (!context.liveStatus.empty() && context.livePulls && context.shownLivePull >= 0 &&
        context.shownLivePull < static_cast<int>(context.livePulls->size())) {
        window = LF("benchmark.window_live", (*context.livePulls)[context.shownLivePull].number, window.c_str());
    }

    // Where the missing damage went: in cooldown windows, and between them
    float splitLeft = right;
    if (summary.burstDamageDelta < 0 || summary.fillerDamageDelta < 0) {
        const int64_t burst = std::max<int64_t>(0, -summary.burstDamageDelta);
        const int64_t filler = std::max<int64_t>(0, -summary.fillerDamageDelta);
        const std::string burstText = LF("benchmark.shortfall_burst", awlui::format::formatAmount(burst).c_str());
        const std::string fillerText = LF("benchmark.shortfall_filler", awlui::format::formatAmount(filler).c_str());
        const std::string missing = LF("benchmark.missing", awlui::format::formatAmount(burst + filler).c_str());
        ImVec4 fillerColour = theme::DeltaWorse;
        fillerColour.w *= 0.45f;
        const awlui::SplitPart parts[] = {{burstText.c_str(), static_cast<double>(burst), theme::DeltaWorse},
                                          {fillerText.c_str(), static_cast<double>(filler), fillerColour}};
        // A narrow window has a shorter bar, or none, so it keeps off the verdict
        const float full = 200.0f * s;
        const float over = x + 10.0f * s - (right - awlui::SplitBarWidth(missing.c_str(), parts, 2, full));
        const float barW = std::min(full, full - over);
        if (barW >= 40.0f * s) {
            splitLeft = right - awlui::SplitBarWidth(missing.c_str(), parts, 2, barW);
            awlui::SplitBar(ImVec2(splitLeft, midY), missing.c_str(), parts, 2, barW);
        }
    }
    // Left out where only a few letters of it would fit
    if (splitLeft - 24.0f * s - x >= 120.0f * s) {
        awlui::TextAt(ImVec2(x, midY - awlui::LineHeight(awlui::TextRole::Body) * 0.5f), awlui::TextRole::Body,
                      window.c_str(), splitLeft - 24.0f * s - x, theme::TextMuted);
    }
    awlui::Reserve(ImVec2(right - left, lineH));
}

void UIBenchmarkReportCard::renderVersus(const ReportContext& context, float left, float right) {
    const float s = awlui::Scale();
    const float width = right - left;
    const auto& r = *context.result;
    const auto& sum = r.summary;
    const bool valid = r.valid;
    const float figureW = (width / s >= 1300.0f ? 128.0f : 104.0f) * s;
    const awlui::FigureColumn columns[] = {
        {L("common.length"), 64.0f * s}, {L("common.damage_per_second"), figureW},
        {L("benchmark.stat.cpm"), figureW},     {L("benchmark.stat.burst"), figureW},
        {L("benchmark.stat.filler"), figureW},  {L("common.damage_taken"), figureW},
    };
    constexpr int kCount = 6;
    awlui::MoveTo(ImVec2(left, awlui::Cursor().y));
    awlui::VersusHeader(L("common.player"), columns, kCount, width, 28.0f * s);

    const auto amount = [](double v) { return awlui::format::formatAmount(static_cast<int64_t>(std::llround(v))); };
    const auto one = [](double v) {
        char text[32];
        std::snprintf(text, sizeof(text), "%.1f", v);
        return std::string(text);
    };
    const auto line = [&](const char* who, const benchmark::MentorProfile* profile, const std::string& name,
                          double dps, double cpm, double burst, double filler, int64_t taken, ImVec4 colour) {
        std::string figures[kCount];
        if (profile) figures[0] = awlui::format::formatDuration(profile->pullDurationMs);
        if (valid) {
            figures[1] = amount(dps);
            figures[2] = one(cpm);
            figures[3] = amount(burst);
            figures[4] = amount(filler);
            figures[5] = amount(static_cast<double>(taken));
        }
        const char* texts[kCount];
        for (int i = 0; i < kCount; ++i) texts[i] = figures[i].empty() ? "\xE2\x80\x93" : figures[i].c_str();
        const uint16_t specId = profile ? profile->specId : 0;
        const char* spec = specId != 0 ? parser::getSpecName(specId) : "";
        awlui::MoveTo(ImVec2(left, awlui::Cursor().y));
        awlui::VersusLine(who, awlui::format::playerName(name).c_str(), specId != 0 ? specColour(specId) : IM_COL32(200, 200, 200, 255),
                          spec, texts, colour, columns, kCount, width, 38.0f * s);
    };
    line(L("common.you"), context.userProfile, context.userName, sum.userDps, sum.userCastsPerMinute,
         sum.userBurstDps, sum.userFillerDps, sum.userDamageTaken, theme::TextPrimary);
    line(L("benchmark.who_ref"), context.mentorProfile, context.mentorName, sum.mentorDps, sum.mentorCastsPerMinute,
         sum.mentorBurstDps, sum.mentorFillerDps, sum.mentorDamageTaken, theme::TextSecondary);
    if (!valid) return;

    std::string values[kCount];
    std::string percents[kCount];
    ImVec4 colours[kCount];
    const int32_t lengthDelta = (context.userProfile ? context.userProfile->pullDurationMs : 0) -
                                (context.mentorProfile ? context.mentorProfile->pullDurationMs : 0);
    values[0] = awlui::format::signOf(lengthDelta) + awlui::format::formatDuration(std::abs(lengthDelta));
    colours[0] = theme::TextSecondary;
    const auto cell = [&](int i, double user, double mentor, bool higherIsBetter, bool asAmount) {
        const double delta = user - mentor;
        values[i] = asAmount ? awlui::format::formatSignedAmount(delta) : awlui::format::formatSigned(delta);
        percents[i] = awlui::format::formatSignedPercent(delta, mentor);
        colours[i] = awlui::DeltaColour(delta, higherIsBetter);
    };
    cell(1, sum.userDps, sum.mentorDps, true, true);
    cell(2, sum.userCastsPerMinute, sum.mentorCastsPerMinute, true, false);
    cell(3, sum.userBurstDps, sum.mentorBurstDps, true, true);
    cell(4, sum.userFillerDps, sum.mentorFillerDps, true, true);
    cell(5, static_cast<double>(sum.userDamageTaken), static_cast<double>(sum.mentorDamageTaken), false, true);
    const char* valueTexts[kCount];
    const char* percentTexts[kCount];
    for (int i = 0; i < kCount; ++i) {
        valueTexts[i] = values[i].c_str();
        percentTexts[i] = percents[i].c_str();
    }
    awlui::MoveTo(ImVec2(left, awlui::Cursor().y));
    awlui::VersusDifference(L("common.difference"), valueTexts, percentTexts, colours, columns, kCount, width,
                            38.0f * s);
}

void UIBenchmarkReportCard::renderBlocked(const ReportContext& context, ReportAction& action, float left,
                                          float right) {
    const float s = awlui::Scale();
    const auto& result = *context.result;
    const std::string& reason = result.blockingReason;

    // Every condition a comparison needs, in the order it's checked; the
    // failed one is marked, the ones after it can't be told yet
    struct Condition {
        const char* reason;
        const char* title;
        const char* detail;
    };
    const Condition conditions[] = {
        {"unconfirmed_spells", "common.every_spell_has_a_role", "benchmark.blocked.unconfirmed_hint"},
        {"spec_mismatch", "benchmark.need_spec", "benchmark.blocked.spec_hint"},
        {"encounter_mismatch", "benchmark.need_boss", "benchmark.need_boss_hint"},
        {"phase_rules_changed", "benchmark.need_phases", "benchmark.blocked.phases_hint"},
        {"no_overlap", "benchmark.need_overlap", "benchmark.need_overlap_hint"},
    };
    int failed = -1;
    for (int i = 0; i < 5; ++i) {
        if (reason == conditions[i].reason) failed = i;
    }

    awlui::MoveTo(ImVec2(left, awlui::Cursor().y + 20.0f * s));
    awlui::SectionCaption(L("benchmark.needs_caption"), nullptr, theme::TextMuted, right - left);
    for (int i = 0; i < 5; ++i) {
        awlui::RunState state = failed < 0 ? awlui::RunState::Waiting
                              : i < failed ? awlui::RunState::Done
                              : i == failed ? awlui::RunState::Failed
                                            : awlui::RunState::Waiting;
        std::string detail;
        if (i == failed) {
            detail = L(conditions[i].detail);
            if (i == 0 && !result.unclassifiedSpellIds.empty()) {
                detail = LF("benchmark.spells_waiting", static_cast<int>(result.unclassifiedSpellIds.size() +
                                                                          result.unclassifiedAuraIds.size())) +
                         " " + detail;
            }
        }
        awlui::MoveTo(ImVec2(left, awlui::Cursor().y));
        awlui::RunStep(i + 1, state, L(conditions[i].title), detail.c_str(), nullptr, nullptr, -1.0f, right - left,
                       (i == failed ? 56.0f : 40.0f) * s);
    }
    if (failed < 0 && !reason.empty()) {
        awlui::MoveTo(ImVec2(left, awlui::Cursor().y + 8.0f * s));
        awlui::Text(awlui::TextRole::Body, "%s", reason.c_str());
    }

    // The fix, where there is one to offer here
    awlui::MoveTo(ImVec2(left, awlui::Cursor().y + 20.0f * s));
    if (failed == 0) {
        if (awlui::Button(L("benchmark.fix_spells"), awlui::ButtonVariant::Primary)) {
            action = ReportAction::ReviewClasses;
        }
    } else if (failed == 3 && context.canRebuild) {
        if (awlui::Button(L("benchmark.action.rebuild"), awlui::ButtonVariant::Primary)) {
            action = ReportAction::RebuildMentor;
        }
    } else if (failed == 1 || failed == 2) {
        awlui::Muted(L("benchmark.fix_other_reference"));
    }
}

void UIBenchmarkReportCard::renderFindingLedger(const ReportContext& context, float width) {
    const float s = awlui::Scale();
    const auto& result = *context.result;
    std::vector<const benchmark::Finding*> findings;
    for (const auto& f : result.overall) findings.push_back(&f);
    for (const auto& phase : result.phases) {
        for (const auto& f : phase.findings) findings.push_back(&f);
    }
    // Larger first, then by how far apart the two values are
    std::stable_sort(findings.begin(), findings.end(), [](const benchmark::Finding* a, const benchmark::Finding* b) {
        if (a->weight != b->weight) return a->weight > b->weight;
        const auto gap = [](const benchmark::Finding* f) {
            return f->mentorValue != 0.0 ? std::abs(f->userValue - f->mentorValue) / std::abs(f->mentorValue) : 0.0;
        };
        return gap(a) > gap(b);
    });

    const awlui::FigureColumn columns[] = {
        {L("common.phase"), 64.0f * s}, {L("benchmark.col_at"), 56.0f * s},
        {L("common.you"), 96.0f * s},   {L("benchmark.who_ref"), 96.0f * s},
        {L("common.difference"), 104.0f * s},
    };
    constexpr int kCount = 5;
    awlui::VersusHeader(L("common.difference"), columns, kCount, width, 28.0f * s);
    if (findings.empty()) {
        awlui::Reserve(ImVec2(width, 8.0f * s));
        awlui::Text(awlui::TextRole::Secondary, "%s", L("benchmark.no_findings"));
        return;
    }

    // Keys: arrows move through the findings, Enter shows why
    if (awlui::KeysFree()) {
        const int n = static_cast<int>(findings.size());
        if (awlui::KeyPressed(ImGuiKey_DownArrow)) findingCursor_ = std::min(findingCursor_ + 1, n - 1);
        if (awlui::KeyPressed(ImGuiKey_UpArrow)) findingCursor_ = std::max(findingCursor_ - 1, 0);
    }
    using W = benchmark::FindingWeight;
    int shown = 0;
    const benchmark::Finding* open = nullptr;
    const bool enter = awlui::EnterPressed();
    for (const W weight : {W::Major, W::Notable, W::Info}) {
        int count = 0;
        for (const auto* f : findings) count += f->weight == weight ? 1 : 0;
        if (count == 0) continue;
        const std::string number = std::to_string(count);
        awlui::ListDayHeader(L(weight == W::Major ? "benchmark.weight.major"
                               : weight == W::Notable ? "benchmark.weight.notable"
                                                      : "benchmark.weight.info"),
                             number.c_str(), 30.0f * s);
        int index = 0;
        for (const auto* f : findings) {
            if (f->weight != weight) continue;
            const FindingFormat format = formatOf(f->kind);
            std::string figures[kCount];
            ImVec4 colours[kCount] = {theme::TextSecondary, theme::TextSecondary, theme::TextPrimary,
                                      theme::TextSecondary, theme::TextSecondary};
            figures[0] = f->phaseLabel;
            if (f->pullOffsetMs >= 0) figures[1] = awlui::format::formatDuration(f->pullOffsetMs);
            if (format.unit != FindingFormat::Unit::None) {
                figures[2] = formatValue(f->userValue, format.unit);
                figures[3] = formatValue(f->mentorValue, format.unit);
                figures[4] = formatDelta(f->userValue - f->mentorValue, format.unit);
                if (format.judged) colours[4] = awlui::DeltaColour(f->userValue - f->mentorValue, format.higherIsBetter);
            }
            const char* texts[kCount];
            for (int i = 0; i < kCount; ++i) texts[i] = figures[i].c_str();
            ImTextureID icon = (f->spellId != 0 && context.iconLoader) ? context.iconLoader->getSpellIcon(f->spellId)
                                                                       : ImTextureID{};
            char id[32];
            std::snprintf(id, sizeof(id), "##finding%d_%d", static_cast<int>(weight), index++);
            const bool leads = f->kind != benchmark::FindingKind::PhaseUncomparable;
            const bool cursor = shown == findingCursor_;
            const awlui::LedgerLineResult line =
                awlui::LedgerLine(id, icon, (f->summary.empty() ? describeFinding(context, *f) : f->summary).c_str(), texts, colours, columns, kCount, width, 40.0f * s, leads,
                                  cursor);
            if (leads && (line.clicked || (cursor && enter))) open = f;
            ++shown;
        }
    }
    if (open) openFinding(*open);
}

std::string UIBenchmarkReportCard::describeFinding(const ReportContext& context,
                                                   const benchmark::Finding& finding) const {
    using K = benchmark::FindingKind;
    const auto amountOf = [](double v) { return awlui::format::formatRounded(v); };
    // Each says what differed and by how much, without saying the user was
    // wrong; the log does not hold enough to judge that
    switch (finding.kind) {
        case K::CooldownDelayed: {
            const double deltaSec = (finding.userValue - finding.mentorValue) / 1000.0;
            return LF("benchmark.finding.cd_delayed", spellName(context, finding.spellId).c_str(), std::abs(deltaSec),
                      L(deltaSec >= 0 ? "benchmark.later" : "benchmark.earlier"));
        }
        case K::CooldownWindowWeaker:
            return LF("benchmark.finding.cd_weaker", spellName(context, finding.spellId).c_str(),
                      amountOf(finding.userValue).c_str(), amountOf(finding.mentorValue).c_str());
        case K::CooldownUnused:
            return LF("benchmark.finding.cd_unused", spellName(context, finding.spellId).c_str(),
                      static_cast<int>(finding.mentorValue));
        case K::CooldownFewerUses:
            return LF("benchmark.finding.cd_fewer", spellName(context, finding.spellId).c_str(),
                      static_cast<int>(finding.userValue), static_cast<int>(finding.mentorValue));
        case K::FillerDpsLower:
            return LF("benchmark.finding.filler_dps", amountOf(finding.userValue).c_str(),
                      amountOf(finding.mentorValue).c_str());
        case K::FillerIdleHigher:
            return LF("benchmark.finding.filler_idle", finding.userValue * 100.0, finding.mentorValue * 100.0);
        case K::CastRateLower:
            return LF("benchmark.finding.cast_rate", spellName(context, finding.spellId).c_str(), finding.userValue,
                      finding.mentorValue);
        case K::DamageTakenHigher:
            // "You took %s from %s": the amount, then what it came from
            return LF("benchmark.finding.damage_taken", amountOf(finding.userValue).c_str(),
                      spellName(context, finding.spellId).c_str(), amountOf(finding.mentorValue).c_str());
        case K::TargetSelection:
            return LF("benchmark.finding.target", npcName(context, finding.npcId).c_str(), finding.userValue * 100.0,
                      finding.mentorValue * 100.0);
        case K::ProcWasted:
            return LF("benchmark.finding.proc_wasted", spellName(context, finding.spellId).c_str(),
                      static_cast<int>(finding.userValue));
        case K::MaintenanceUptime:
            return LF("benchmark.finding.uptime", spellName(context, finding.spellId).c_str(), finding.userValue * 100.0,
                      finding.mentorValue * 100.0);
        case K::ResourceCapped:
            return LF("benchmark.finding.resource_capped", finding.userValue);
        case K::PhaseUncomparable:
            break;
    }
    return L("benchmark.finding.uncomparable");
}

void UIBenchmarkReportCard::openFinding(const benchmark::Finding& finding) {
    using K = benchmark::FindingKind;
    cameFromFinding_ = true;
    switch (finding.kind) {
        case K::CooldownDelayed:
        case K::CooldownWindowWeaker:
        case K::CooldownUnused:
        case K::CooldownFewerUses:
            activeTab_ = 1;
            break;
        case K::FillerDpsLower:
        case K::FillerIdleHigher:
            activeTab_ = 3;
            break;
        case K::CastRateLower:
        case K::ProcWasted:
        case K::MaintenanceUptime:
        case K::ResourceCapped:
        case K::DamageTakenHigher:
        case K::TargetSelection:
            activeTab_ = 2;
            break;
        case K::PhaseUncomparable:
            cameFromFinding_ = false;
            return;
    }
    if (!model_) return;
    if (activeTab_ == 1) {
        // The window with this cooldown that opened nearest the finding
        int best = -1;
        int32_t bestGap = INT32_MAX;
        for (size_t i = 0; i < model_->windows.size(); ++i) {
            const auto& w = model_->windows[i];
            if (std::find(w.spellIds.begin(), w.spellIds.end(), finding.spellId) == w.spellIds.end()) continue;
            const int32_t start = w.youStartMs >= 0 ? w.youStartMs : w.refStartMs;
            const int32_t gap = finding.pullOffsetMs >= 0 ? std::abs(start - finding.pullOffsetMs) : 0;
            if (gap < bestGap) {
                bestGap = gap;
                best = static_cast<int>(i);
            }
        }
        openWindow_ = best;
        if (best >= 0) windowCursor_ = best;
    } else if (activeTab_ == 3) {
        pinnedMs_ = finding.pullOffsetMs >= 0 ? finding.pullOffsetMs : model_->fastestFrom;
    } else {
        const char* section = finding.kind == K::DamageTakenHigher ? "benchmark.section.taken_by_spell"
                            : finding.kind == K::TargetSelection   ? "benchmark.section.targets"
                                                                   : "benchmark.section.by_spell";
        const uint32_t id = finding.kind == K::TargetSelection ? finding.npcId : finding.spellId;
        damageCursor_ = {-1, -1};
        for (size_t si = 0; si < model_->damage.size(); ++si) {
            if (std::string(model_->damage[si].captionKey) != section) continue;
            for (size_t ri = 0; ri < model_->damage[si].rows.size(); ++ri) {
                if (model_->damage[si].rows[ri].id == id) damageCursor_ = {static_cast<int>(si), static_cast<int>(ri)};
            }
        }
    }
}

namespace {

// Trailing window for each point on the dps line. Long enough to smooth over
// a single global, short enough that a lull still shows as a dip.
constexpr int32_t kDpsWindowMs = 30000;

// A bucket's real span, taken from the next bucket's start. The last bucket
// is usually partial, and the nominal size would show a false dps drop.
double bucketSeconds(const std::vector<benchmark::ProfileTimelineBucket>& buckets,
                     size_t index) {
    if (index + 1 < buckets.size()) {
        return (buckets[index + 1].startMs - buckets[index].startMs) / 1000.0;
    }
    if (index > 0) {
        return (buckets[index].startMs - buckets[index - 1].startMs) / 1000.0;
    }
    return 0.0;
}

} // namespace

void UIBenchmarkReportCard::renderLiveStrip(const ReportContext& context, float left, float right, float top,
                                            float height, float margin, ReportAction& action) {
    const float s = awlui::Scale();
    using awlui::TextRole;
    const std::vector<benchmark::BenchmarkSession::LivePull> empty;
    const auto& pulls = context.livePulls ? *context.livePulls : empty;
    const int shown = context.shownLivePull;
    awlui::BarStrip(ImVec2(left - margin, top), ImVec2(right + margin, top + height), nullptr);
    const float midY = top + height * 0.5f;
    const auto lineAt = [&](TextRole role) { return midY - awlui::LineHeight(role) * 0.5f; };
    awlui::TextAt(ImVec2(left, lineAt(TextRole::Caption)), TextRole::Caption, L("benchmark.live_caption"), 0.0f,
                  theme::TextMuted);

    // The best pull, at the right: the smallest gap or the largest lead
    int best = -1;
    for (size_t i = 0; i < pulls.size(); ++i) {
        if (pulls[i].compared && (best < 0 || pulls[i].dpsDeltaPercent > pulls[best].dpsDeltaPercent)) {
            best = static_cast<int>(i);
        }
    }
    const auto gapText = [](double percent, const char* who) {
        return LF(percent < 0.0 ? "benchmark.live_gap_behind" : "benchmark.live_gap_ahead", std::abs(percent), who);
    };
    const std::string refName = awlui::format::playerName(context.mentorName);
    float rightEdge = right;
    if (best >= 0) {
        const std::string text =
            LF("benchmark.live_best", pulls[best].number, gapText(pulls[best].dpsDeltaPercent, refName.c_str()).c_str());
        const float w = awlui::TextWidth(TextRole::Body, text.c_str());
        awlui::TextAt(ImVec2(right - w, lineAt(TextRole::Body)), TextRole::Body, text.c_str(), 0.0f, theme::TextMuted);
        rightEdge = right - w - 24.0f * s;
    }

    // One mark per pull, on one scale of at least 5%
    float scale = 5.0f;
    std::vector<awlui::PullDelta> marks;
    marks.reserve(pulls.size());
    for (const auto& pull : pulls) {
        marks.push_back({static_cast<float>(pull.dpsDeltaPercent), pull.compared});
        if (pull.compared) scale = std::max(scale, static_cast<float>(std::abs(pull.dpsDeltaPercent)));
    }
    const float marksX = left + 112.0f * s;
    const float marksMax = std::max((rightEdge - marksX) * 0.45f, 60.0f * s);
    const awlui::PullDeltaResult strip = awlui::PullDeltaStrip(ImVec2(marksX, midY), marks.data(),
                                                               static_cast<int>(marks.size()), height - 12.0f * s,
                                                               marksMax, scale, shown, context.liveReading);
    if (strip.hovered >= 0 && awlui::BeginRichTooltipNow()) {
        const auto& pull = pulls[strip.hovered];
        awlui::Subheading(LF("benchmark.live_pull", pull.number).c_str());
        const std::string length = awlui::format::formatDuration(pull.durationMs);
        awlui::TextIn(TextRole::Body, theme::TextSecondary,
                      LF(pull.kill ? "benchmark.live_tip_kill" : "benchmark.live_tip_result", length.c_str()).c_str());
        if (pull.compared) {
            awlui::TextIn(TextRole::Body, awlui::DeltaColour(pull.dpsDeltaPercent, true),
                          gapText(pull.dpsDeltaPercent, refName.c_str()).c_str());
            if (strip.hovered != shown) awlui::Muted(L("benchmark.live_tip_click"));
        } else {
            awlui::TextIn(TextRole::Body, theme::Warn, pull.skipReason.c_str(), true);
        }
        awlui::EndRichTooltip();
    }
    // Click a mark, or walk the compared pulls with the arrow keys
    int want = -1;
    if (strip.clicked >= 0 && pulls[strip.clicked].compared) want = strip.clicked;
    const bool arrowsFree = !(activeTab_ == 3 && pinnedMs_ >= 0);
    if (arrowsFree && shown >= 0) {
        const auto step = [&](int direction) {
            for (int i = shown + direction; i >= 0 && i < static_cast<int>(pulls.size()); i += direction) {
                if (pulls[i].compared) return i;
            }
            return -1;
        };
        if (awlui::KeyPressed(ImGuiKey_LeftArrow)) want = step(-1);
        if (awlui::KeyPressed(ImGuiKey_RightArrow)) want = step(1);
    }
    if (want >= 0 && want != shown) {
        requestedLivePull_ = want;
        action = ReportAction::ShowLivePull;
    }

    // The pull shown, and how it went against the one before
    float x = marksX + strip.width + 24.0f * s;
    if (shown >= 0 && shown < static_cast<int>(pulls.size())) {
        const auto& pull = pulls[shown];
        const std::string title = LF("benchmark.live_pull", pull.number);
        awlui::TextAt(ImVec2(x, lineAt(TextRole::Subheading)), TextRole::Subheading, title.c_str());
        x += awlui::TextWidth(TextRole::Subheading, title.c_str()) + 10.0f * s;
        const std::string gap = gapText(pull.dpsDeltaPercent, refName.c_str());
        awlui::TextAt(ImVec2(x, lineAt(TextRole::Body)), TextRole::Body, gap.c_str(), 0.0f, theme::TextSecondary);
        x += awlui::TextWidth(TextRole::Body, gap.c_str()) + 10.0f * s;
        int previous = -1;
        for (int i = shown - 1; i >= 0; --i) {
            if (pulls[i].compared) {
                previous = i;
                break;
            }
        }
        if (previous >= 0) {
            const double change = pull.dpsDeltaPercent - pulls[previous].dpsDeltaPercent;
            if (std::abs(change) >= 0.2) {
                const std::string trend = LF(change > 0.0 ? "benchmark.live_closer" : "benchmark.live_further",
                                             std::abs(change), pulls[previous].number);
                awlui::TextAt(ImVec2(x, lineAt(TextRole::Body)), TextRole::Body, trend.c_str(), 0.0f,
                              change > 0.0 ? theme::DeltaBetter : theme::DeltaWorse);
                x += awlui::TextWidth(TextRole::Body, trend.c_str()) + 10.0f * s;
            }
        }
        x += 10.0f * s;
        awlui::LineV(ImVec2(x, midY - 9.0f * s), 18.0f * s, theme::BorderStrong);
        x += 20.0f * s;
    }
    // What the watcher is doing
    if (x < rightEdge) {
        awlui::TextAt(ImVec2(x, lineAt(TextRole::Body)), TextRole::Body, context.liveStatus.c_str(), rightEdge - x,
                      theme::TextMuted);
    }
}

void UIBenchmarkReportCard::renderMovementSection(const ReportContext& context) {
    if (!context.userProfile || !context.mentorProfile) return;

    const auto& user = *context.userProfile;
    const auto& mentor = *context.mentorProfile;

    if (user.positions.empty() && mentor.positions.empty()) {
        awlui::EmptyState("##nopositions", "=", L("benchmark.no_positions"),
                          L("benchmark.no_positions_hint"));
        return;
    }

    awlui::Hint(L("benchmark.movement_hint"));
    awlui::Reserve(ImVec2(0, theme::SpaceS));

    awlui::Checkbox(L("benchmark.movement_relative"), &movementRelative_);
    awlui::Reserve(ImVec2(0, theme::SpaceS));

    struct Path {
        std::vector<float> x, y;
        std::vector<int32_t> timeMs;
    };
    const auto pathOf = [&](const benchmark::MentorProfile& profile) {
        Path path;
        for (const auto& pos : profile.positions) {
            if (movementRelative_) {
                // Skip samples with no boss position rather than placing them
                // at the origin, which would read as standing on the boss.
                if (!pos.hasBoss) continue;
                path.x.push_back(pos.x - pos.bossX);
                path.y.push_back(pos.y - pos.bossY);
            } else {
                path.x.push_back(pos.x);
                path.y.push_back(pos.y);
            }
            path.timeMs.push_back(pos.timeMs);
        }
        return path;
    };

    const int32_t duration = std::max(user.pullDurationMs, mentor.pullDurationMs);

    static constexpr int32_t kTrailOptions[] = {0, 5000, 10000, 20000, 30000};
    static constexpr const char* kTrailKeys[] = {
        "benchmark.trail.full", "benchmark.trail.5s", "benchmark.trail.10s",
        "benchmark.trail.20s", "benchmark.trail.30s",
    };
    static constexpr float kSpeeds[] = {1.0f, 2.0f, 4.0f, 8.0f, 20.0f, 50.0f};

    if (awlui::Button(moviePlaying_ ? L("common.pause")
                                    : L("benchmark.movie.play"),
                      awlui::ButtonVariant::Secondary, awlui::ButtonSize::Sm)) {
        moviePlaying_ = !moviePlaying_;
        // Pressing play at the end restarts from the beginning.
        if (moviePlaying_ && movieTimeMs_ >= duration) movieTimeMs_ = 0;
    }

    awlui::SameLine();
    if (awlui::Button(L("benchmark.movie.restart"),
                      awlui::ButtonVariant::Secondary, awlui::ButtonSize::Sm)) {
        movieTimeMs_ = 0;
    }

    awlui::SameLine();
    awlui::NextItemWidth(90.0f * awlui::Scale());
    int speedIndex = 0;
    for (int i = 0; i < IM_ARRAYSIZE(kSpeeds); ++i) {
        if (std::abs(kSpeeds[i] - movieSpeed_) < 0.01f) speedIndex = i;
    }
    std::string speedLabels[IM_ARRAYSIZE(kSpeeds)];
    const char* speedPtrs[IM_ARRAYSIZE(kSpeeds)];
    for (int i = 0; i < IM_ARRAYSIZE(kSpeeds); ++i) {
        speedLabels[i] = LF("benchmark.movie.speed", kSpeeds[i]);
        speedPtrs[i] = speedLabels[i].c_str();
    }
    if (awlui::Combo("##moviespeed", &speedIndex, speedPtrs, IM_ARRAYSIZE(kSpeeds))) {
        movieSpeed_ = kSpeeds[speedIndex];
    }

    awlui::SameLine();
    awlui::NextItemWidth(120.0f * awlui::Scale());
    const char* trailPtrs[IM_ARRAYSIZE(kTrailOptions)];
    for (int i = 0; i < IM_ARRAYSIZE(kTrailOptions); ++i) {
        trailPtrs[i] = L(kTrailKeys[i]);
    }
    awlui::Combo("##movietrail", &movieTrailIndex_, trailPtrs,
                 IM_ARRAYSIZE(kTrailOptions));

    awlui::NextItemWidth(awlui::Available().x - 90.0f * awlui::Scale());
    int scrub = static_cast<int>(movieTimeMs_);
    if (awlui::SliderInt("##moviescrub", &scrub, 0, std::max(duration, 1),
                         awlui::format::formatDuration(scrub).c_str())) {
        movieTimeMs_ = scrub;
        moviePlaying_ = false;
    }

    if (moviePlaying_) {
        movieTimeMs_ += static_cast<double>(awlui::FrameSeconds()) * 1000.0 * movieSpeed_;
        if (movieTimeMs_ >= duration) {
            movieTimeMs_ = duration;
            moviePlaying_ = false;
        }
    }

    awlui::Reserve(ImVec2(0, theme::SpaceS));

    // You in your class colour over the reference in slate
    const Path yours = pathOf(user);
    const Path theirs = pathOf(mentor);
    const std::string yourName = awlui::format::playerName(context.userName);
    const std::string theirName = awlui::format::playerName(context.mentorName);
    const awlui::MapPath paths[] = {
        {yours.x.data(), yours.y.data(), yours.timeMs.data(), static_cast<int>(yours.x.size()), userColour_,
         yourName.c_str()},
        {theirs.x.data(), theirs.y.data(), theirs.timeMs.data(), static_cast<int>(theirs.x.size()), theme::RefSeries,
         theirName.c_str()},
    };
    const bool playing = moviePlaying_ || movieTimeMs_ > 0;
    const ImVec2 at = awlui::Cursor();
    const float width = awlui::Available().x;
    const float height = 420.0f * awlui::Scale();
    // The reference first, so yours draws on top
    const awlui::MapPath ordered[] = {paths[1], paths[0]};
    awlui::PathMap(at, ImVec2(at.x + width, at.y + height), ordered, 2, movementRelative_,
                   playing ? static_cast<int>(movieTimeMs_) : -1, kTrailOptions[movieTrailIndex_]);
    awlui::Reserve(ImVec2(width, height));
}

ReportAction UIBenchmarkReportCard::render(const ReportContext& context) {
    ReportAction action = ReportAction::None;
    if (!visible_ || !context.result) return action;

    if (justOpened_) {
        awlui::FocusNextPage();
        justOpened_ = false;
    }

    // The icon loader's mapping table is normally filled by the encounter
    // loader, which the report flows skip, so request the ids here once per
    // open. Without it the cast sequences fall back to text chips.
    if (!iconsPreloaded_ && context.iconLoader) {
        std::unordered_set<uint32_t> iconIds;
        const auto collect = [&](const benchmark::MentorProfile* profile) {
            if (!profile) return;
            for (const auto& use : profile->cooldownUses) {
                iconIds.insert(use.spellId);
                iconIds.insert(use.castSequence.begin(), use.castSequence.end());
                for (const auto& buff : use.buffs) iconIds.insert(buff.spellId);
            }
        };
        collect(context.userProfile);
        collect(context.mentorProfile);
        iconIds.erase(0);
        if (!iconIds.empty()) {
            context.iconLoader->loadMappingsForIds(iconIds);
        }
        iconsPreloaded_ = true;
    }

    // Applied here rather than in the section that raised it, because
    // changing a role rebuilds the store's lists that section iterates.
    if (pendingBlacklist_ != 0) {
        auto& store = benchmark::ClassificationStore::instance();
        const uint16_t specId =
            context.mentorProfile ? context.mentorProfile->specId : 0;
        if (const auto* spec = store.find(specId)) {
            const auto* aura = spec->findAura(pendingBlacklist_);
            const bool already = aura && aura->confirmed &&
                                 aura->role == AuraRole::Unimportant;

            // ruleUnlistedAura rather than confirmAura: most buffs in a
            // cooldown window come from other players and have no entry
            // to update.
            //
            // Right-clicking a blacklisted buff removes it from the list.
            // It goes back to Unclassified, not CooldownBuff.
            store.ruleUnlistedAura(specId, pendingBlacklist_,
                                   already ? AuraRole::Unclassified
                                           : AuraRole::Unimportant);
        }
        pendingBlacklist_ = 0;
    }

    const float s = awlui::Scale();
    const bool live = !context.liveStatus.empty();
    // The user's side in their class colour, the reference in slate; amber
    // stays for actions
    userColour_ = context.userProfile && context.userProfile->specId != 0
                      ? awlui::ToColour(specColour(context.userProfile->specId))
                      : theme::Series[0];
    const std::string against = LF("benchmark.crumb_against", awlui::format::playerName(context.mentorName).c_str());
    const awlui::Crumb crumbs[4] = {{L("common.home")},
                                    {L(live ? "common.watch_live" : "common.compare_a_pull")},
                                    {context.encounterName.c_str()},
                                    {against.c_str()}};
    const awlui::TaskFrame frame =
        awlui::BeginTaskFrame("##ReportCard", L("landing.title"), crumbs, 4, 1, L("common.back"), nullptr, 0);
    const bool escape = awlui::KeyPressed(ImGuiKey_Escape);
    if (escape && cameFromFinding_ && activeTab_ != 0) {
        activeTab_ = 0;
        cameFromFinding_ = false;
    } else if (frame.crumbClicked == 0 || escape) {
        action = ReportAction::Dismiss;
        visible_ = false;
    }
    const float left = frame.min.x + frame.margin;
    const float right = frame.max.x - frame.margin;
    float y = frame.min.y;

    // Strips under the bar: watching live, and figures from old rulings
    const auto strip = [&](const char* caption, const char* status, ImVec4 statusColour, const ImVec4* edge,
                           bool spinner, const awlui::StripButton* button) {
        const float h = 40.0f * s;
        const ImVec2 min(frame.min.x, y);
        const ImVec2 max(frame.max.x, y + h);
        awlui::BarStrip(min, max, edge);
        awlui::StripContent content;
        content.caption = caption;
        content.contentX = left + 112.0f * s;
        content.status = status;
        content.statusColour = statusColour;
        content.spinner = spinner;
        content.buttons = button;
        content.buttonCount = button ? 1 : 0;
        const awlui::StripResult pressed = awlui::StripLine(caption, min, max, frame.margin, content);
        y += h;
        return pressed.pressed == 0;
    };
    if (live) {
        const float h = (awlui::PageSize().y / s < 800.0f ? 44.0f : 52.0f) * s;
        renderLiveStrip(context, left, right, y, h, frame.margin, action);
        y += h;
        if (action == ReportAction::ShowLivePull) {
            awlui::EndTaskFrame();
            return action;
        }
    }
    if (context.profilesStale) {
        const awlui::StripButton rebuild{L("benchmark.action.rebuild"), awlui::ButtonVariant::Primary};
        if (strip(L("benchmark.stale_caption"), L("benchmark.stale_rulings"), theme::Warn, &theme::Warn, false,
                  context.canRebuild ? &rebuild : nullptr)) {
            action = ReportAction::RebuildMentor;
        }
    }

    // Watching, with no pull of the boss compared yet
    const std::string& blocked = context.result->blockingReason;
    const bool noPullYet = live && !context.result->valid && (blocked.empty() || blocked == "missing_profile");

    // The verdict, with the spell roles at the right of its line
    y += 12.0f * s;
    if (context.result->valid) {
        awlui::MoveTo(ImVec2(left, y));
        const float rolesW = awlui::ButtonWidth(L("common.change_spell_roles"), awlui::ButtonSize::Md, false,
                                                false, awlui::ButtonVariant::Ghost);
        renderVerdict(context, left, right - rolesW - 24.0f * s);
        awlui::MoveTo(ImVec2(right - rolesW, y + (40.0f * s - theme::ControlHeight * s) * 0.5f));
        if (awlui::Button(L("common.change_spell_roles"), awlui::ButtonVariant::Ghost)) {
            action = ReportAction::ReviewClasses;
        }
        y += 40.0f * s + 8.0f * s;
    } else {
        awlui::TextAt(ImVec2(left, y + (40.0f * s - awlui::LineHeight(awlui::TextRole::Heading)) * 0.5f),
                      awlui::TextRole::Heading,
                      L(noPullYet ? "benchmark.live_no_pull" : "benchmark.blocked.generic"));
        y += 48.0f * s;
    }

    awlui::MoveTo(ImVec2(left, y));
    renderVersus(context, left, right);

    if (!context.result->valid) {
        if (noPullYet) {
            awlui::MoveTo(ImVec2(left, awlui::Cursor().y + 20.0f * s));
            awlui::Muted(LF("benchmark.live_no_pull_hint", context.encounterName.c_str()).c_str());
        } else {
            renderBlocked(context, action, left, right);
        }
        awlui::EndTaskFrame();
        return action;
    }

    // Built once per comparison; everything under the tabs reads it
    if (!model_ || model_->generation != context.generation) {
        // Another comparison: what was picked in the last one means nothing here
        if (model_) {
            findingCursor_ = openWindow_ = windowCursor_ = -1;
            damageCursor_ = {-1, -1};
            pinnedMs_ = -1;
            moviePlaying_ = false;
            movieTimeMs_ = 0.0;
        }
        buildModel(context);
    }

    // The tabs, with how much each holds
    awlui::MoveTo(ImVec2(left, awlui::Cursor().y + 20.0f * s));
    size_t findingCount = context.result->overall.size();
    for (const auto& phase : context.result->phases) findingCount += phase.findings.size();
    const size_t windows = model_->windows.size();
    const std::string findingsText = std::to_string(findingCount);
    const std::string windowsText = std::to_string(windows);
    static const char* const kTabs[] = {"benchmark.tab.findings", "common.cooldowns", "common.damage",
                                        "benchmark.tab.over_time", "benchmark.tab.movement"};
    constexpr int kTabCount = IM_ARRAYSIZE(kTabs);
    const char* tabLabels[kTabCount];
    for (int i = 0; i < kTabCount; ++i) tabLabels[i] = L(kTabs[i]);
    const char* tabCounts[kTabCount] = {findingsText.c_str(), windowsText.c_str(), nullptr, nullptr, nullptr};
    const ImVec2 tabsAt = awlui::Cursor();
    if (awlui::CountTabs("##benchmarktabs", tabLabels, tabCounts, kTabCount, &activeTab_, nullptr, right - left)) {
        cameFromFinding_ = false;
    }
    // What the open tab is sorted by, at the right of the row
    const char* order = activeTab_ == 0 ? L("benchmark.order_hint") : activeTab_ == 2 ? L("benchmark.damage_order") : nullptr;
    if (order) {
        const float orderW = awlui::TextWidth(awlui::TextRole::Caption, order);
        awlui::TextAt(ImVec2(right - orderW, tabsAt.y + (awlui::CountTabsHeight() - awlui::LineHeight(awlui::TextRole::Caption)) * 0.5f),
                      awlui::TextRole::Caption, order);
    }
    const float tabsH = awlui::CountTabsHeight();

    const float bodyTop = tabsAt.y + tabsH + 12.0f * s;
    awlui::MoveTo(ImVec2(left, bodyTop));
    awlui::PushSpacing(ImVec2(8.0f * s, 8.0f * s));
    awlui::BeginArea("##benchmarkbody", ImVec2(right - left, frame.max.y - bodyTop), ImVec2(0.0f, 0.0f), true);
    const float bodyW = awlui::Available().x;
    switch (activeTab_) {
        case 0:
            awlui::PushSpacing(ImVec2(0.0f, 0.0f));
            renderFindingLedger(context, bodyW);
            awlui::PopSpacing();
            break;
        case 1: renderCooldowns(context, bodyW); break;
        case 2: renderDamage(context, bodyW); break;
        case 3: renderOverTime(context, bodyW); break;
        case 4: renderMovementSection(context); break;
        default: break;
    }
    awlui::EndArea();
    awlui::PopSpacing();
    if (pendingAction_ != ReportAction::None) {
        action = pendingAction_;
        pendingAction_ = ReportAction::None;
    }
    awlui::EndTaskFrame();
    return action;
}

} // namespace benchmark_ui
