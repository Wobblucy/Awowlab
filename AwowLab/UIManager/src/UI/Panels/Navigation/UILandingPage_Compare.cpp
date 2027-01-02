// The start page, compare: which fight against which
#include "UI/Panels/Navigation/UILandingPage.h"
#include <sstream>
#include <shlobj.h>
#include "Parser/Include/Parser/SpecializationColors.h"
#include "Core/WarcraftLogsSession.h"
#include "Core/Utils/FileNameUtils.h"
#include "Auth/Site.h"
#include "Core/FileDialog.h"
#include "Core/HeroTalents.h"
#include "Core/Tools/BaselineRun.h"
#include "Core/Tools/ToolsFolder.h"
#include "Storage/ResponseCache.h"
#include "Core/Utils/Detached.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Components.h"
#include "AwlUI/Fields.h"
#include "AwlUI/FightRow.h"
#include "AwlUI/GroupedList.h"
#include "AwlUI/Format.h"
#include "AwlUI/Icons.h"
#include "AwlUI/Widgets.h"
#include "UI/UISettings.h"
#include "UI/Panels/Settings/SettingsRows.h"
#include "Core/ReplayLayout.h"
#include "UI/GroupRoster.h"
#include "Core/LocalizationManager.h"
#include "Core/ErrorLogger.h"
#include "Core/SpellNameDatabase.h"
#include "GameFiles/ArtSetup.h"
#include "Core/UnifiedSettings.h"
#include "Core/UpdateCheck.h"
#include "Core/Version.h"
#include "Core/BrowserHelper.h"
#include "Core/CombatLogsFolder.h"
#include "Core/SeasonEncounters.h"
#include "Core/Cleanup.h"
#include "Core/Utils/ExecutablePath.h"
#include "Core/Benchmark/BenchmarkSession.h"
#include "AwowLabBuildOptions.h"
#if AWOWLAB_UI_CAPTURE
#include "Core/ImGuiItemLog.h"
#endif
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <set>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <shellapi.h>
#endif

namespace {
namespace T = awlui::theme;
using awlui::TextRole;
}  // namespace

void UILandingPage::renderPrepareSourceMenu() {
    if (awlui::BeginMenuPopup("##PrepareSource")) {
        if (awlui::MenuItem(L("prepare.source_list"))) {
            pick_ = PickPurpose::Reference;
            scrollRecentToTop_ = true;
        }
        if (awlui::MenuItem(L("prepare.source_local"))) {
            AWOW_LOG_INFO("BENCHMARK", "Prepare pressed - local log requested");
            result_.choice = LandingPageChoice::PrepareMentorLocal;
        }
        awlui::EndMenuPopup();
    }
}

void UILandingPage::openCompare(int reference) {
    if (referenceLines_.empty()) return;
    compareRef_ = std::clamp(reference, 0, static_cast<int>(referenceLines_.size()) - 1);
    deletingRef_ = -1;
    pick_ = PickPurpose::None;
    view_ = HomeView::Compare;
    buildCompareRows();
}

void UILandingPage::buildCompareRows() {
    if (referenceLines_.empty()) return;
    const ReferenceLine& line = referenceLines_[std::min<size_t>(compareRef_, referenceLines_.size() - 1)];
    // Every pull of the reference's boss, from any source, any date
    compareNames_ = {line.encounter};
    RecentFilter filter;
    filter.names = &compareNames_;
    warcraftlogs::ResponseCache* cache = responseCache_;
    const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::system_clock::now().time_since_epoch()).count();
    compareRows_.build(fightIndex_.sources(), now,
                       [cache](const std::string& code, int32_t fightId) {
                           return cache ? cache->hasCachedFightEvents(code, fightId) : true;
                       },
                       filter);
    compareKeys_.clear();
    compareGroupRows_.clear();
    for (const RecentDay& day : compareRows_.days()) {
        compareKeys_.push_back(day.header);
        compareGroupRows_.push_back(day.count);
    }
    compareList_.invalidate();
    compareClass_ = specClassName(line.specId);
}

void UILandingPage::renderCompare(const Layout& layout) {
    const float s = layout.scale;
    const ImVec2 o = layout.origin;
    const float left = o.x + layout.listLeft;
    const float right = o.x + layout.listRight;
    const float top = o.y + layout.contentTop + 12.0f * s;
    compareRef_ = std::min(compareRef_, static_cast<int>(referenceLines_.size()) - 1);
    const ReferenceLine& chosen = referenceLines_[compareRef_];

    // The view's bar: back to the list, the view's name, and watching live
    const float barH = 36.0f * s;
    if (awlui::ViewBar(L("common.home"), L("common.compare_a_pull"), nullptr, ImVec2(left, top), right - left, barH)) {
        view_ = HomeView::List;
        return;
    }
    const std::string watch = LF("compare.watch_live", chosen.name.c_str());
    const float watchW = awlui::ButtonWidth(watch.c_str(), awlui::ButtonSize::Md, false, false,
                                            awlui::ButtonVariant::Ghost);
    awlui::MoveTo(ImVec2(right - watchW, top + (barH - T::ControlHeight * s) * 0.5f));
    if (awlui::Button(watch.c_str(), awlui::ButtonVariant::Ghost)) {
        result_.choice = LandingPageChoice::CompareLive;
        result_.benchmarkEncounterId = chosen.encounterId;
        result_.benchmarkSpecId = chosen.specId;
        result_.benchmarkEncounter = chosen.encounter;
        return;
    }

    // References on the left, grouped by boss
    const float paneTop = top + barH + 16.0f * s;
    const float paneH = std::max(o.y + layout.bottom - paneTop, 1.0f);
    const float refW = (layout.width / s >= 1440.0f ? 300.0f : 280.0f) * s;
    awlui::MoveTo(ImVec2(left, paneTop));
    awlui::PushSpacing(ImVec2(8.0f * s, 0.0f));
    awlui::BeginArea("##CompareRefs", ImVec2(refW + 16.0f * s, paneH));
    awlui::SectionCaption(L("home.refs"), referencesSaved_.c_str(), T::TextMuted, refW);
    awlui::Gap(8.0f * s);
    const float lineH = 32.0f * s;
    std::string lastEncounter;
    for (int i = 0; i < static_cast<int>(referenceLines_.size()); ++i) {
        const ReferenceLine& line = referenceLines_[i];
        if (line.encounter != lastEncounter) {
            lastEncounter = line.encounter;
            if (i > 0) awlui::Gap(6.0f * s);
            const ImVec2 at = awlui::Cursor();
            awlui::TextAt(ImVec2(at.x, at.y + (26.0f * s - awlui::LineHeight(TextRole::Caption)) * 0.5f),
                          TextRole::Caption, line.encounter.c_str(), refW, T::TextSecondary);
            awlui::Reserve(ImVec2(refW, 26.0f * s));
        }
        awlui::PushId(i);
        if (deletingRef_ == i) {
            const awlui::ConfirmResult answer = awlui::InlineConfirm("##delete_ref", L("compare.delete_ref_confirm"),
                                                                     L("common.delete"), L("home.keep"), refW, lineH);
            if (answer == awlui::ConfirmResult::Confirmed) {
                benchmark::BenchmarkSession::instance().forgetMentor({line.encounterId, line.specId});
                deletingRef_ = -1;
                referencesCounted_ = false;
                textLocale_ = -1;
                awlui::PopId();
                break;   // the lines are read again next frame
            }
            if (answer == awlui::ConfirmResult::Cancelled) deletingRef_ = -1;
        } else {
            const awlui::ReferenceLineResult picked =
                awlui::ReferenceLine("##ref", line.name.c_str(), line.colour, line.spec.c_str(), line.length.c_str(),
                                     L("compare.delete_ref"), i == compareRef_, refW, lineH);
            if (picked.deleteClicked) {
                deletingRef_ = i;
            } else if (picked.clicked && i != compareRef_) {
                compareRef_ = i;
                buildCompareRows();
            }
        }
        awlui::PopId();
    }
    awlui::Gap(12.0f * s);
    awlui::PushSpacing(ImVec2(8.0f * s, 8.0f * s));
    if (awlui::Button(L("home.add_reference"), awlui::ButtonVariant::Ghost, awlui::ButtonSize::Md, ImVec2(0, 0),
                      nullptr, true)) {
        awlui::OpenMenu("##PrepareSource");
    }
    renderPrepareSourceMenu();
    awlui::PopSpacing();
    awlui::EndArea();
    awlui::PopSpacing();

    // A rule, then the chosen boss's pulls
    const float ruleX = left + refW + 24.0f * s;
    awlui::LineV(ImVec2(ruleX, paneTop), o.y + layout.bottom - paneTop);
    const float pullLeft = ruleX + 24.0f * s;
    const float pullWidth = right - pullLeft;

    int pulls = 0;
    for (const RecentRow& row : compareRows_.rows()) pulls += static_cast<int>(row.pulls.size());
    const int fightCount = static_cast<int>(compareRows_.rows().size());
    const std::string fights = (fightCount == 1 ? std::string(L("home.fight_one")) : LF("home.fights", fightCount)) +
                               " \xC2\xB7 " + (pulls == 1 ? std::string(L("home.pull_one")) : LF("home.pulls", pulls));
    awlui::MoveTo(ImVec2(pullLeft, paneTop));
    awlui::SectionCaption(LF("compare.pulls_of", chosen.encounter.c_str()).c_str(), fights.c_str(), T::TextMuted,
                          pullWidth);

    awlui::FightRowColumns columns;
    columns.badge = badgeColumn_;
    columns.count = countColumn_;
    columns.strip = (pullWidth / s >= 760.0f ? 200.0f : 120.0f) * s;
    columns.duration = 48.0f * s;
    columns.result = 0.0f;   // the length carries the result's colour
    columns.time = timeColumn_;
    if (compareRows_.widestDamage() + compareRows_.widestSupport() > 0) {
        columns.groupSmall = pullWidth / s < 760.0f;
        columns.groupLeft = awlui::ColourMarksWidth(compareRows_.widestSupport(), columns.groupSmall);
        columns.group = columns.groupLeft + awlui::GroupMarksGap() +
                        awlui::ColourMarksWidth(std::max(compareRows_.widestDamage(), 1), columns.groupSmall);
    }
    const float headerTop = paneTop + awlui::LineHeight(TextRole::Caption) + 8.0f * s;
    awlui::MoveTo(ImVec2(pullLeft, headerTop));
    awlui::FightRowLabels labels;
    labels.fight = L("home.col_when");
    labels.group = L("home.col_group");
    labels.pulls = L("common.pulls");
    labels.length = L("common.length");
    labels.played = L("home.col_played");
    awlui::FightRowHeader(columns, labels, pullWidth, 28.0f * s);

    const float listTop = headerTop + 28.0f * s;
    awlui::MoveTo(ImVec2(pullLeft, listTop));
    awlui::BeginArea("##ComparePulls", ImVec2(pullWidth, o.y + layout.bottom - listTop));
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    if (compareRows_.empty()) {
        const ImVec2 at = awlui::Cursor();
        awlui::TextAt(ImVec2(at.x + 12.0f * s, at.y + 12.0f * s), TextRole::Secondary,
                      LF("compare.no_pulls", chosen.encounter.c_str()).c_str(), pullWidth - 24.0f * s);
    }

    awlui::GroupedList::Heights heights;
    heights.heading = layout.dayHeight;
    heights.row = layout.rowHeight;
    compareList_.setGroups(compareKeys_, compareGroupRows_, heights, false);
    const auto& rows = compareRows_.rows();
    const auto& days = compareRows_.days();
    int first = 0;
    int last = -1;
    compareList_.visible(awlui::AreaScroll(), awlui::AreaHeight(), &first, &last);
    int hoveredRow = -1;
    awlui::FightRowResult hovered;
    for (int item = first; item <= last; ++item) {
        awlui::MoveToInArea(ImVec2(0.0f, compareList_.top(item)));
        const awlui::GroupedList::Item& entry = compareList_.item(item);
        const RecentDay& day = days[entry.group];
        if (entry.heading()) {
            awlui::ListDayHeader(day.header.c_str(), day.summary.c_str(), heights.heading);
            continue;
        }
        const int i = day.first + entry.row;
        const RecentRow& row = rows[i];
        awlui::FightRowData data = RecentFights::rowData(row, true);
        // Comparing reads a WarcraftLogs report, and needs someone of the
        // reference's class in the group; other rows are greyed
        const bool fromLog = row.source == RecentRow::Source::LocalLog;
        const bool noClass = !compareClass_.empty() && !row.classes.empty() &&
                             std::find(row.classes.begin(), row.classes.end(), compareClass_) == row.classes.end();
        data.inert = fromLog || noClass;
        data.dimmed = data.inert;

        char id[64];
        std::snprintf(id, sizeof(id), "##compare%d", i);
        const awlui::FightRowResult picked = awlui::FightRow(id, data, pullWidth, layout.rowHeight, columns,
                                                             L("common.compare"), false);
        if (!data.inert && picked.action != awlui::FightRowAction::None) {
            const int pull = picked.action == awlui::FightRowAction::OpenPull ? picked.pull : row.bestIndex;
            if (pull >= 0 && pull < static_cast<int>(row.fightIds.size())) {
                result_.choice = LandingPageChoice::CompareReports;
                result_.benchmarkEncounterId = chosen.encounterId;
                result_.benchmarkSpecId = chosen.specId;
                result_.benchmarkEncounter = chosen.encounter;
                result_.cachedReportCode = row.reportCode;
                result_.cachedFightId = row.fightIds[pull];
            }
        }
        if (picked.hoveredPull >= 0 || picked.bodyHovered) {
            hoveredRow = i;
            hovered = picked;
        }
    }
    awlui::MoveToInArea(ImVec2(0.0f, compareList_.height()));
    awlui::Reserve(ImVec2(0.0f, 0.0f));
    awlui::PopSpacing();

    // Why a row is greyed, or what a bar's click does
    if (hoveredRow >= 0) {
        const RecentRow& row = rows[hoveredRow];
        const bool fromLog = row.source == RecentRow::Source::LocalLog;
        const bool noClass = !compareClass_.empty() && !row.classes.empty() &&
                             std::find(row.classes.begin(), row.classes.end(), compareClass_) == row.classes.end();
        if ((fromLog || noClass) && hovered.bodyTooltip && awlui::BeginRichTooltipNow()) {
            awlui::Text(TextRole::Body, "%s",
                        fromLog ? L("compare.needs_report") : LF("compare.no_class", chosen.name.c_str()).c_str());
            awlui::EndRichTooltip();
        } else if (!fromLog && !noClass && hovered.hoveredPull >= 0 && awlui::BeginRichTooltipNow()) {
            const int pull = hovered.hoveredPull;
            char title[96];
            std::snprintf(title, sizeof(title), L("home.pull_tip"), pull + 1);
            const bool kill = row.pulls[pull].kill;
            awlui::Text(TextRole::Subheading, "%s \xC2\xB7 %s", title, L(pullResultKey(row.keystone > 0, kill)));
            awlui::Text(TextRole::Number, "%s", awlui::format::formatDuration(row.pulls[pull].durationMs).c_str());
            awlui::Muted(LF("compare.bar_tip", chosen.name.c_str()).c_str());
            if (!row.pulls[pull].ready) awlui::Muted(L("home.downloads_first"));
            awlui::EndRichTooltip();
        }
    }
    awlui::EndArea();
}
