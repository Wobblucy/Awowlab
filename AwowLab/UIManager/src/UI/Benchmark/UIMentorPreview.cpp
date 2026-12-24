#include "UI/Benchmark/UIMentorPreview.h"
#include "UI/Benchmark/SpellRoleNames.h"
#include "UI/Benchmark/UIPrepareWizard.h"
#include "AwlUI/Components.h"
#include "AwlUI/Format.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Ledger.h"
#include "AwlUI/Text.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Widgets.h"

#include "Core/Benchmark/MentorProfile.h"
#include "Core/Benchmark/SpellClassification.h"
#include "Core/LocalizationManager.h"
#include "Parser/SpecializationColors.h"
#include "UI/GroupRoster.h"
#include "UI/SpellIconLoader.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <unordered_set>

namespace benchmark_ui {

namespace {

using namespace benchmark;
using awlui::TextRole;
namespace T = awlui::theme;

// Names joined with commas, every one of them
template <typename Ids, typename Name>
std::string joined(const Ids& ids, Name name) {
    std::string out;
    for (uint32_t id : ids) {
        if (!out.empty()) out += ", ";
        out += name(id);
    }
    return out;
}

}  // namespace

void UIMentorPreview::setVisible(bool visible) {
    visible_ = visible;
    if (visible) justOpened_ = true;
}

std::string UIMentorPreview::spellName(const MentorPreviewContext& context, uint32_t spellId) const {
    if (auto it = context.spellNames.find(spellId); it != context.spellNames.end()) {
        if (!it->second.empty()) return it->second;
    }
    return LF("benchmark.unknown_spell", spellId);
}

void UIMentorPreview::build(const MentorPreviewContext& context) {
    const MentorProfile& p = *context.profile;
    Model m;
    m.profile = context.profile;
    m.namesSeen = context.spellNames.size();
    const auto name = [&](uint32_t id) { return spellName(context, id); };
    const double minutes = p.pullDurationMs / 60000.0;

    // The reference's figures, in the columns the compare result shows
    int32_t globals = 0;
    int64_t taken = 0;
    for (const auto& bucket : p.timeline) {
        globals += bucket.casts;
        taken += bucket.damageTaken;
    }
    ProfileThroughputSplit burst;
    ProfileThroughputSplit filler;
    for (const auto& phase : p.phases) {
        burst.durationMs += phase.inCooldowns.durationMs;
        burst.damage += phase.inCooldowns.damage;
        filler.durationMs += phase.outsideCooldowns.durationMs;
        filler.damage += phase.outsideCooldowns.damage;
    }
    const double dps = p.pullDurationMs > 0 ? p.weightedDamageDone * 1000.0 / p.pullDurationMs : 0.0;
    const double gpm = minutes > 0.0 ? globals / minutes : 0.0;
    m.figures[0] = awlui::format::formatDuration(p.pullDurationMs);
    m.figures[1] = awlui::format::formatRounded(dps);
    m.figures[2] = awlui::format::formatOneDecimal(gpm);
    m.figures[3] = awlui::format::formatRounded(burst.dps());
    m.figures[4] = awlui::format::formatRounded(filler.dps());
    m.figures[5] = awlui::format::formatRounded(static_cast<double>(taken));
    m.detail = std::string(p.specId != 0 ? parser::getSpecName(p.specId) : "") + " \xC2\xB7 " +
               L(p.kill ? "home.kill" : "home.wipe") + " \xC2\xB7 " + p.sourceLabel;

    // Phases, from the running sum of their lengths
    int32_t start = 0;
    m.phaseLabels.reserve(p.phases.size());
    for (size_t i = 0; i < p.phases.size(); ++i) {
        const auto& phase = p.phases[i];
        const std::string label = phase.label.empty() ? "P" + std::to_string(i + 1) : phase.label;
        m.phaseLabels.push_back(label + "  " + awlui::format::formatDuration(phase.durationMs));
        if (i > 0) m.phaseStarts.push_back(start);
        start += phase.durationMs;
    }
    for (size_t i = 0; i < p.phases.size(); ++i) {
        const int32_t from = i == 0 ? 0 : m.phaseStarts[i - 1];
        awlui::TrackSpan span;
        span.startMs = from;
        span.endMs = from + p.phases[i].durationMs;
        span.colour = T::Surface2;
        span.labelColour = T::TextSecondary;
        m.phaseSpans.push_back(span);
    }
    const int rules = static_cast<int>(p.phaseRules.size());
    const int unfired = static_cast<int>(p.unresolvedPhaseLabels.size());
    m.phasesSummary = rules == 0 ? std::string(L("preview.lane_phases_none"))
                                 : LF("preview.lane_phases_sum", rules - unfired, rules);

    // Cooldown windows, in time order
    std::vector<const ProfileCooldownUse*> uses;
    for (const auto& use : p.cooldownUses) uses.push_back(&use);
    std::sort(uses.begin(), uses.end(), [](auto* a, auto* b) { return a->pullOffsetMs < b->pullOffsetMs; });
    int32_t windowTime = 0;
    for (size_t i = 0; i < uses.size(); ++i) {
        const ProfileCooldownUse& use = *uses[i];
        Window w;
        w.spellIds.push_back(use.spellId);
        for (uint32_t id : use.stackedSpellIds) {
            if (std::find(w.spellIds.begin(), w.spellIds.end(), id) == w.spellIds.end()) w.spellIds.push_back(id);
        }
        w.number = std::to_string(i + 1);
        w.startMs = use.pullOffsetMs;
        w.endMs = use.pullOffsetMs + use.windowMs;
        w.opened = awlui::format::formatDuration(use.pullOffsetMs);
        w.length = awlui::format::formatSeconds(use.windowMs);
        w.damage = awlui::format::formatRounded(static_cast<double>(use.damageInWindow));
        w.dps = use.windowMs > 0 ? awlui::format::formatRounded(use.damageInWindow * 1000.0 / use.windowMs) : awlui::format::kNone;
        w.globals = std::to_string(use.castsInWindow);
        w.tip = LF("preview.window_tip", static_cast<int>(i + 1), w.opened.c_str(),
                   awlui::format::formatDuration(w.endMs).c_str()) +
                "\n" + joined(w.spellIds, name);
        if (!use.buffs.empty()) {
            std::string buffs;
            for (const auto& buff : use.buffs) {
                if (!buffs.empty()) buffs += ", ";
                buffs += name(buff.spellId) + " " + awlui::format::formatSeconds(buff.overlapMs);
            }
            w.tip += "\n" + LF("preview.window_buffs", buffs.c_str());
        }
        windowTime += use.windowMs;
        m.windows.push_back(std::move(w));
    }
    for (const Window& w : m.windows) {
        awlui::TrackSpan span;
        span.startMs = w.startMs;
        span.endMs = w.endMs;
        span.label = w.number.c_str();
        m.windowSpans.push_back(span);
    }
    m.windowsSummary = LF("preview.lane_windows_sum", static_cast<int>(m.windows.size()),
                          awlui::format::formatDuration(windowTime).c_str());

    // Damage per bucket, per second
    const float bucketSeconds = std::max(p.bucketMs, 1) / 1000.0f;
    for (const auto& bucket : p.timeline) {
        const float value = static_cast<float>(bucket.damageDone) / bucketSeconds;
        m.damage.push_back(value);
        m.damagePeak = std::max(m.damagePeak, value);
    }
    m.damageSummary = LF("preview.lane_damage_sum", awlui::format::formatRounded(m.damagePeak).c_str());

    // Gaps without a cast, longest first as stored
    int32_t gapTime = 0;
    for (const auto& gap : p.downtimeGaps) {
        Gap g;
        g.before = gap.beforeSpellId;
        g.after = gap.afterSpellId;
        g.startMs = gap.startMs;
        g.at = awlui::format::formatDuration(gap.startMs);
        g.length = awlui::format::formatSeconds(gap.durationMs);
        if (!gap.debuffSpellIds.empty()) {
            g.why = LF("preview.gap_debuff", name(gap.debuffSpellIds.front()).c_str());
        } else if (gap.cancelledCast) {
            g.why = LF("preview.gap_cancelled", name(gap.cancelledSpellId).c_str());
        } else if (gap.inCooldown) {
            g.why = L("preview.gap_window");
        }
        gapTime += gap.durationMs;
        awlui::TrackSpan span;
        span.startMs = gap.startMs;
        span.endMs = gap.startMs + gap.durationMs;
        span.colour = T::TextSecondary;
        m.gapSpans.push_back(span);
        m.gaps.push_back(std::move(g));
    }
    m.gapsSummary = LF("preview.lane_idle_sum", static_cast<int>(m.gaps.size()),
                       awlui::format::formatSeconds(gapTime).c_str());

    // Every spell cast, most cast first
    std::unordered_map<uint32_t, std::pair<int32_t, int64_t>> perSpell;
    for (const auto& phase : p.phases) {
        for (const auto& usage : phase.spells) {
            auto& entry = perSpell[usage.spellId];
            entry.first += usage.casts;
            entry.second += usage.damage;
        }
    }
    const SpecClassification* spec = ClassificationStore::instance().find(p.specId);
    int32_t castTotal = 0;
    for (const auto& [id, totals] : perSpell) {
        Cast c;
        c.spellId = id;
        c.name = name(id);
        const SpellClass* ruled = spec ? spec->findSpell(id) : nullptr;
        const CastRole role = ruled ? ruled->role : CastRole::Unclassified;
        c.role = L(castRoleKey(role));
        c.major = role == CastRole::MajorCooldown;
        c.casts = std::to_string(totals.first);
        c.perMinute = minutes > 0.0 ? awlui::format::formatOneDecimal(totals.first / minutes) : awlui::format::kNone;
        c.damage = totals.second > 0 ? awlui::format::formatRounded(static_cast<double>(totals.second)) : awlui::format::kNone;
        castTotal += totals.first;
        if (totals.second > 0) m.castsHaveDamage = true;
        m.casts.push_back(std::move(c));
    }
    std::sort(m.casts.begin(), m.casts.end(), [&](const Cast& a, const Cast& b) {
        const int32_t ca = perSpell[a.spellId].first;
        const int32_t cb = perSpell[b.spellId].first;
        return ca != cb ? ca > cb : a.name < b.name;
    });
    m.castsSummary = LF("preview.casts_state", static_cast<int>(m.casts.size()), static_cast<int>(castTotal));

    // The checks
    const auto add = [&](bool fine, const char* titleKey, std::string detail, std::string figure, int fixStep) {
        Check check;
        check.fine = fine;
        check.title = L(titleKey);
        check.detail = std::move(detail);
        check.figure = std::move(figure);
        check.fixStep = fine ? -1 : fixStep;
        if (!fine) ++m.flagged;
        m.checks.push_back(std::move(check));
    };
    const auto& majors = p.majorCooldownSpellIds;
    add(!majors.empty(), "preview.check_major",
        majors.empty() ? std::string(L("preview.no_cooldowns_warning")) : joined(majors, name),
        std::to_string(majors.size()), 0);
    std::vector<uint32_t> unopened;
    for (uint32_t id : majors) {
        const bool opened = std::any_of(p.cooldownUses.begin(), p.cooldownUses.end(), [id](const auto& use) {
            return use.spellId == id ||
                   std::find(use.stackedSpellIds.begin(), use.stackedSpellIds.end(), id) != use.stackedSpellIds.end();
        });
        if (!opened) unopened.push_back(id);
    }
    if (!majors.empty()) {
        add(unopened.empty(), "common.cooldown_windows",
            unopened.empty() ? std::string(L("preview.windows_ok"))
                             : LF("preview.windows_missing", joined(unopened, name).c_str()),
            std::to_string(m.windows.size()), 0);
    }
    if (rules == 0) {
        add(true, "preview.check_phases", L("preview.phases_none"), "0", 1);
    } else {
        std::string labels;
        for (const auto& label : p.unresolvedPhaseLabels) {
            if (!labels.empty()) labels += ", ";
            labels += label;
        }
        add(unfired == 0, "preview.check_phases",
            unfired == 0 ? LF("preview.phases_fired", rules) : LF("preview.phases_unfired", labels.c_str()),
            std::to_string(rules - unfired) + "/" + std::to_string(rules), 1);
    }
    if (gpm > 60.0 && !m.casts.empty()) {
        // The likeliest cause: the spell cast most
        const Cast& most = m.casts.front();
        add(false, "preview.check_gpm", LF("preview.gpm_high", most.name.c_str(), most.perMinute.c_str()),
            awlui::format::formatOneDecimal(gpm), 0);
    } else {
        add(true, "preview.check_gpm", L("preview.gpm_ok"), awlui::format::formatOneDecimal(gpm), 0);
    }
    if (p.rawDamageDone > 0 && p.weightedDamageDone < p.rawDamageDone) {
        const int share = static_cast<int>(std::lround(100.0 * p.weightedDamageDone / p.rawDamageDone));
        add(true, "common.mob_weights",
            LF("preview.weights_detail", awlui::format::formatRounded(static_cast<double>(p.weightedDamageDone)).c_str(),
               awlui::format::formatRounded(static_cast<double>(p.rawDamageDone)).c_str()),
            std::to_string(share) + "%", 2);
    } else {
        add(true, "common.mob_weights", L("preview.weights_none"), "100%", 2);
    }
    add(true, "preview.ignored", p.ignoredSpellIds.empty() ? std::string(L("preview.none")) : joined(p.ignoredSpellIds, name),
        std::to_string(p.ignoredSpellIds.size()), 0);
    add(true, "preview.off_global",
        p.offGlobalSpellIds.empty() ? std::string(L("preview.none")) : joined(p.offGlobalSpellIds, name),
        std::to_string(p.offGlobalSpellIds.size()), 0);
    if (!p.downtimeGaps.empty()) {
        const auto& longest = p.downtimeGaps.front();
        add(true, "preview.check_idle",
            LF("preview.idle_detail", static_cast<int>(p.downtimeGaps.size()), awlui::format::formatSeconds(longest.durationMs).c_str(),
               awlui::format::formatDuration(longest.startMs).c_str()),
            awlui::format::formatSeconds(gapTime), 0);
    } else {
        add(true, "preview.check_idle", L("preview.none"), awlui::format::formatSeconds(0), 0);
    }

    // The icon loader learns which file each id uses on request
    if (context.iconLoader) {
        std::unordered_set<uint32_t> ids;
        for (const Cast& c : m.casts) ids.insert(c.spellId);
        for (const Window& w : m.windows) ids.insert(w.spellIds.begin(), w.spellIds.end());
        for (const Gap& g : m.gaps) {
            ids.insert(g.before);
            ids.insert(g.after);
        }
        ids.erase(0);
        context.iconLoader->loadMappingsForIds(ids);
    }
    model_ = std::move(m);
    // The span labels point into the model's own strings
    for (size_t i = 0; i < model_.windowSpans.size(); ++i) model_.windowSpans[i].label = model_.windows[i].number.c_str();
    for (size_t i = 0; i < model_.phaseSpans.size(); ++i) model_.phaseSpans[i].label = model_.phaseLabels[i].c_str();
}

void UIMentorPreview::renderReference(const MentorPreviewContext& context, float left, float right) {
    const float s = awlui::Scale();
    const float width = right - left;
    const float figureW = (width / s >= 1300.0f ? 128.0f : 104.0f) * s;
    const awlui::FigureColumn columns[] = {
        {L("common.length"), 64.0f * s}, {L("common.damage_per_second"), figureW},
        {L("benchmark.stat.cpm"), figureW},     {L("benchmark.stat.burst"), figureW},
        {L("benchmark.stat.filler"), figureW},  {L("common.damage_taken"), figureW},
    };
    awlui::MoveTo(ImVec2(left, awlui::Cursor().y));
    awlui::VersusHeader(L("common.player"), columns, 6, width, 24.0f * s);
    const char* figures[6];
    for (int i = 0; i < 6; ++i) figures[i] = model_.figures[i].c_str();
    const MentorProfile& p = *context.profile;
    awlui::MoveTo(ImVec2(left, awlui::Cursor().y));
    awlui::VersusLine(L("benchmark.who_ref"), awlui::format::playerName(p.playerName).c_str(),
                      p.specId != 0 ? specColour(p.specId) : IM_COL32(200, 200, 200, 255), model_.detail.c_str(),
                      figures, T::TextPrimary, columns, 6, width, 38.0f * s);
}

void UIMentorPreview::renderLanes(float left, float right, float top) {
    const float s = awlui::Scale();
    const bool compact = awlui::PageSize().y / s < 800.0f;
    const float laneH = 22.0f * s;
    const float damageH = (compact ? 32.0f : 44.0f) * s;
    const float axisH = 24.0f * s;
    const float lanesTop = top + axisH;
    const float lanesBottom = lanesTop + laneH * 3.0f + damageH;
    const int32_t hoverMs = awlui::TrackHoverMs(axis_, lanesTop, lanesBottom);
    int32_t cursorMs = hoverMs;
    if (cursorMs < 0 && hoveredWindow_ >= 0 && hoveredWindow_ < static_cast<int>(model_.windows.size())) {
        cursorMs = model_.windows[hoveredWindow_].startMs;
    }

    awlui::TimeAxis(axis_, top, axisH, cursorMs);
    awlui::PhaseBands(axis_, lanesTop, lanesBottom, model_.phaseStarts.data(), static_cast<int>(model_.phaseStarts.size()));

    float y = lanesTop;
    awlui::TrackLane(L("common.phases"), model_.phasesSummary.c_str(), axis_, left, right, y, laneH);
    awlui::TrackSpans(axis_, y, laneH, model_.phaseSpans.data(), static_cast<int>(model_.phaseSpans.size()),
                      laneH - 6.0f * s);
    y += laneH;

    awlui::TrackLane(L("common.cooldown_windows"), model_.windowsSummary.c_str(), axis_, left, right, y, laneH);
    std::vector<awlui::TrackSpan> windows = model_.windowSpans;
    if (hoveredWindow_ >= 0 && hoveredWindow_ < static_cast<int>(windows.size())) {
        windows[hoveredWindow_].colour = T::TextPrimary;
    }
    const int overWindow = awlui::TrackSpans(axis_, y, laneH, windows.data(), static_cast<int>(windows.size()),
                                             laneH - 8.0f * s);
    if (overWindow >= 0) awlui::ShowTooltip(model_.windows[overWindow].tip.c_str());
    y += laneH;

    awlui::TrackLane(L("common.damage_per_second"), model_.damageSummary.c_str(), axis_, left, right, y, damageH);
    awlui::TrackArea(axis_, y, damageH, model_.damage.data(), static_cast<int>(model_.damage.size()),
                     model_.profile->bucketMs, model_.damagePeak, T::RefSeries);
    y += damageH;

    awlui::TrackLane(L("common.not_casting"), model_.gapsSummary.c_str(), axis_, left, right, y, laneH);
    awlui::TrackSpans(axis_, y, laneH, model_.gapSpans.data(), static_cast<int>(model_.gapSpans.size()),
                      laneH - 12.0f * s);
    awlui::TrackCursor(axis_, lanesTop, lanesBottom, cursorMs);
}

int UIMentorPreview::renderChecks(float left, float width, float top, float bottom, bool compact) {
    const float s = awlui::Scale();
    int fix = -1;
    awlui::MoveTo(ImVec2(left, top));
    const int fine = static_cast<int>(model_.checks.size()) - model_.flagged;
    const std::string state = model_.flagged > 0 ? LF("preview.checks_state", fine, model_.flagged)
                                                 : std::string(L("preview.checks_all_fine"));
    awlui::SectionCaption(L("preview.checks"), state.c_str(), model_.flagged > 0 ? T::Warn : T::Success, width);
    const float listTop = awlui::Cursor().y + 4.0f * s;
    awlui::MoveTo(ImVec2(left, listTop));
    awlui::BeginArea("##checks", ImVec2(width, bottom - listTop));
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    for (size_t i = 0; i < model_.checks.size(); ++i) {
        const Check& check = model_.checks[i];
        const std::string link = check.fixStep >= 0 ? LF("preview.fix_step", check.fixStep + 1) : std::string();
        awlui::PushId(static_cast<int>(i));
        const awlui::CheckLineResult result =
            awlui::CheckLine("##check", check.fine, check.title.c_str(), check.detail.c_str(), check.figure.c_str(),
                             link.empty() ? nullptr : link.c_str(), !compact, width, (compact ? 28.0f : 44.0f) * s);
        if (result.fixClicked) fix = check.fixStep;
        awlui::PopId();
    }
    awlui::PopSpacing();
    awlui::FadeAreaBottom(24.0f * s, T::Surface0);
    awlui::EndArea();
    return fix;
}

void UIMentorPreview::renderWindows(const MentorPreviewContext& context, float left, float width, float top,
                                    float bottom, bool withGaps) {
    const float s = awlui::Scale();
    SpellIconLoader* icons = context.iconLoader;
    const auto icon = [icons](uint32_t id) { return icons && id ? icons->getSpellIcon(id) : ImTextureID{}; };
    awlui::MoveTo(ImVec2(left, top));
    awlui::BeginArea("##windows", ImVec2(width, bottom - top));
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    awlui::SectionCaption(L("common.cooldown_windows"), std::to_string(model_.windows.size()).c_str(), T::TextMuted, width);
    awlui::Reserve(ImVec2(width, 4.0f * s));

    const float globalsR = width - 12.0f * s;
    const float dpsR = globalsR - 64.0f * s;
    const float damageR = dpsR - 80.0f * s;
    const float lengthR = damageR - 80.0f * s;
    const float openedR = lengthR - 64.0f * s;
    const awlui::ColumnLabel labels[] = {
        {"#", 8.0f * s, false},
        {L("common.cooldowns"), 32.0f * s, false},
        {L("preview.col_opened"), openedR, true},
        {L("common.length"), lengthR, true},
        {L("common.damage"), damageR, true},
        {L("common.dps"), dpsR, true},
        {L("preview.col_globals"), globalsR, true},
    };
    awlui::ColumnLabels(labels, 7, width, 24.0f * s);
    int hovered = -1;
    if (model_.windows.empty()) {
        const awlui::RowState row = awlui::BeginRow("##nowindows", width, 30.0f * s);
        awlui::CellText(row, 12.0f * s, width - 24.0f * s, TextRole::Body, L("preview.no_windows"), T::TextMuted);
        awlui::EndRow();
    }
    for (size_t i = 0; i < model_.windows.size(); ++i) {
        const Window& w = model_.windows[i];
        awlui::PushId(static_cast<int>(i));
        const awlui::RowState row = awlui::BeginRow("##window", width, 30.0f * s);
        awlui::CellFigure(row, 20.0f * s, w.number.c_str(), T::TextMuted);
        std::vector<ImTextureID> ids;
        for (uint32_t id : w.spellIds) ids.push_back(icon(id));
        awlui::IconRun(ImVec2(row.min.x + 32.0f * s, (row.min.y + row.max.y) * 0.5f), ids.data(),
                       static_cast<int>(ids.size()), openedR - 72.0f * s - 32.0f * s, 16.0f * s);
        awlui::CellFigure(row, openedR, w.opened.c_str(), T::TextSecondary);
        awlui::CellFigure(row, lengthR, w.length.c_str(), T::TextSecondary);
        awlui::CellFigure(row, damageR, w.damage.c_str());
        awlui::CellFigure(row, dpsR, w.dps.c_str());
        awlui::CellFigure(row, globalsR, w.globals.c_str(), T::TextSecondary);
        if (row.hovered) {
            hovered = static_cast<int>(i);
            awlui::ShowTooltip(w.tip.c_str());
        }
        awlui::EndRow();
        awlui::PopId();
    }
    hoveredWindow_ = hovered;

    if (withGaps) {
        awlui::Reserve(ImVec2(width, 16.0f * s));
        awlui::SectionCaption(L("preview.gaps"), LF("preview.gaps_state", static_cast<int>(model_.gaps.size())).c_str(),
                              T::TextMuted, width);
        awlui::Reserve(ImVec2(width, 4.0f * s));
        const float lengthGapR = width - 12.0f * s;
        const awlui::ColumnLabel gapLabels[] = {
            {L("preview.col_at"), 48.0f * s, true},
            {L("preview.col_between"), 64.0f * s, false},
            {L("preview.col_why"), 136.0f * s, false},
            {L("common.length"), lengthGapR, true},
        };
        awlui::ColumnLabels(gapLabels, 4, width, 24.0f * s);
        for (size_t i = 0; i < model_.gaps.size(); ++i) {
            const Gap& g = model_.gaps[i];
            awlui::PushId(1000 + static_cast<int>(i));
            const awlui::RowState row = awlui::BeginRow("##gap", width, 28.0f * s);
            awlui::CellFigure(row, 48.0f * s, g.at.c_str(), T::TextSecondary);
            const float midY = (row.min.y + row.max.y) * 0.5f;
            const ImTextureID pair[] = {icon(g.before), icon(g.after)};
            awlui::IconRun(ImVec2(row.min.x + 64.0f * s, midY), pair, 1, 16.0f * s, 16.0f * s);
            awlui::FillRect(ImVec2(row.min.x + 83.0f * s, midY - 0.5f), ImVec2(row.min.x + 95.0f * s, midY + 0.5f),
                            T::TextMuted);
            awlui::IconRun(ImVec2(row.min.x + 98.0f * s, midY), pair + 1, 1, 16.0f * s, 16.0f * s);
            if (g.why.empty()) {
                awlui::CellText(row, 136.0f * s, 0.0f, TextRole::Body, awlui::format::kNone, T::TextMuted);
            } else {
                awlui::CellText(row, 136.0f * s, lengthGapR - 60.0f * s - 136.0f * s, TextRole::Body, g.why.c_str(),
                                T::TextSecondary);
            }
            awlui::CellFigure(row, lengthGapR, g.length.c_str());
            awlui::EndRow();
            awlui::PopId();
        }
    }
    awlui::PopSpacing();
    awlui::FadeAreaBottom(24.0f * s, T::Surface0);
    awlui::EndArea();
}

void UIMentorPreview::renderCasts(const MentorPreviewContext& context, float left, float width, float top,
                                  float bottom) {
    const float s = awlui::Scale();
    awlui::MoveTo(ImVec2(left, top));
    awlui::BeginArea("##casts", ImVec2(width, bottom - top));
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    awlui::SectionCaption(L("common.casts"), model_.castsSummary.c_str(), T::TextMuted, width);
    awlui::Reserve(ImVec2(width, 4.0f * s));
    // Older references kept no damage per spell; then the column goes
    const float damageR = width - 12.0f * s;
    const float perMinR = model_.castsHaveDamage ? damageR - 88.0f * s : damageR;
    const float castsR = perMinR - 64.0f * s;
    const float roleX = castsR - 56.0f * s - 140.0f * s;
    const awlui::ColumnLabel labels[] = {
        {L("common.ability"), 32.0f * s, false},
        {L("common.role"), roleX, false},
        {L("common.casts"), castsR, true},
        {L("common.per_min"), perMinR, true},
        {L("common.damage"), damageR, true},
    };
    awlui::ColumnLabels(labels, model_.castsHaveDamage ? 5 : 4, width, 24.0f * s);
    for (size_t i = 0; i < model_.casts.size(); ++i) {
        const Cast& c = model_.casts[i];
        awlui::PushId(static_cast<int>(i));
        const awlui::RowState row = awlui::BeginRow("##cast", width, 26.0f * s);
        awlui::CellIcon(row, 8.0f * s, context.iconLoader ? context.iconLoader->getSpellIcon(c.spellId) : ImTextureID{},
                        16.0f * s);
        awlui::CellText(row, 32.0f * s, roleX - 44.0f * s, TextRole::Body, c.name.c_str());
        awlui::CellText(row, roleX, castsR - 48.0f * s - roleX, TextRole::Body, c.role.c_str(),
                        c.major ? T::TextPrimary : T::TextMuted);
        awlui::CellFigure(row, castsR, c.casts.c_str());
        awlui::CellFigure(row, perMinR, c.perMinute.c_str(), T::TextSecondary);
        if (model_.castsHaveDamage) awlui::CellFigure(row, damageR, c.damage.c_str(), T::TextSecondary);
        awlui::EndRow();
        awlui::PopId();
    }
    awlui::PopSpacing();
    awlui::FadeAreaBottom(24.0f * s, T::Surface0);
    awlui::EndArea();
}

PreviewAction UIMentorPreview::render(const MentorPreviewContext& context) {
    PreviewAction action = PreviewAction::None;
    if (!visible_ || !context.profile) return action;
    if (model_.profile != context.profile || model_.namesSeen != context.spellNames.size()) build(context);
    const float s = awlui::Scale();
    const auto& profile = *context.profile;

    const std::string who = LF("prepare.subtitle", profile.playerName.c_str(), context.encounterName.c_str());
    const awlui::Crumb crumbs[3] = {{L("common.home")}, {L("common.save_a_reference")}, {who.c_str()}};
    const awlui::KeyHint keys[] = {{"Enter", L("preview.action.accept")}};
    const awlui::TaskFrame frame =
        awlui::BeginTaskFrame("##ReferenceCheck", L("landing.title"), crumbs, 3, 1, L("preview.action.accept"), keys, 1);
    const float left = frame.min.x + frame.margin;
    const float right = frame.max.x - frame.margin;
    const float top = frame.min.y + 12.0f * s;
    const float tabsH = awlui::CountTabsHeight();
    const bool compact = awlui::PageSize().y / s < 800.0f || (right - left) / s < 1300.0f;

    // The same steps as the wizard, on Check; an earlier step goes back to it
    awlui::MoveTo(ImVec2(left, top));
    const int clicked = PrepareStepTabs(profile.specId, profile.encounterId, 3, true, right - left);
    if (clicked >= 0 && clicked < 3) {
        reopenStep_ = clicked;
        action = PreviewAction::ReopenPrepare;
    }
    const float doneW = awlui::ButtonWidth(L("preview.action.accept"), awlui::ButtonSize::Md, false, false,
                                           awlui::ButtonVariant::Primary);
    awlui::MoveTo(ImVec2(right - doneW, top + (tabsH - T::ControlHeight * s) * 0.5f));
    const bool enter = awlui::EnterPressed();
    const bool escape = awlui::KeyPressed(ImGuiKey_Escape);
    if (awlui::Button(L("preview.action.accept"), awlui::ButtonVariant::Primary) || enter || escape ||
        frame.crumbClicked == 0) {
        action = PreviewAction::Accept;
        visible_ = false;
    }

    // The reference as the compare result's versus table will show it
    awlui::MoveTo(ImVec2(left, top + tabsH + 12.0f * s));
    renderReference(context, left, right);

    // The pull on the time axis
    float y = awlui::Cursor().y + 12.0f * s;
    awlui::MoveTo(ImVec2(left, y));
    awlui::SectionCaption(LF("preview.pull_caption", awlui::format::playerName(profile.playerName).c_str()).c_str(),
                          nullptr, T::TextMuted, right - left);
    y = awlui::Cursor().y;
    haveAxis_ = awlui::MakePullAxis(left, right, profile.pullDurationMs, 120.0f * s, &axis_);
    if (haveAxis_) {
        renderLanes(left, right, y);
        y += 24.0f * s + 22.0f * s * 3.0f + (awlui::PageSize().y / s < 800.0f ? 32.0f : 44.0f) * s;
    }
    y += 16.0f * s;

    // Checks, windows and gaps, casts
    const float bottom = frame.max.y;
    int fix = -1;
    if (compact) {
        const float gap = 32.0f * s;
        const float colW = (right - left - gap) * 0.5f;
        const float checksH = (static_cast<float>(model_.checks.size()) * 28.0f + 36.0f) * s;
        fix = renderChecks(left, colW, y, std::min(y + checksH, bottom), true);
        if (y + checksH < bottom - 60.0f * s) renderWindows(context, left, colW, y + checksH + 12.0f * s, bottom, true);
        renderCasts(context, left + colW + gap, colW, y, bottom);
    } else {
        const float gap = 32.0f * s;
        const float checksW = 420.0f * s;
        const float rest = right - left - checksW - gap * 2.0f;
        const float windowsW = rest * 0.51f;
        fix = renderChecks(left, checksW, y, bottom, false);
        renderWindows(context, left + checksW + gap, windowsW, y, bottom, true);
        renderCasts(context, left + checksW + gap * 2.0f + windowsW, rest - windowsW, y, bottom);
    }
    if (fix >= 0) {
        reopenStep_ = fix;
        action = PreviewAction::ReopenPrepare;
    }
    awlui::EndTaskFrame();
    return action;
}

} // namespace benchmark_ui
