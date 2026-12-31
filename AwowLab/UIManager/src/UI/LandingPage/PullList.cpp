#include "UI/LandingPage/PullList.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Components.h"
#include "AwlUI/FightRow.h"
#include "AwlUI/Format.h"
#include "AwlUI/Text.h"
#include "AwlUI/Theme.h"
#include "Core/FightIndex.h"
#include "Core/LocalizationManager.h"
#include "Core/Settings/WclSettings.h"
#include <algorithm>
#include <chrono>
#include <cstdio>

namespace T = awlui::theme;
using awlui::TextRole;

void PullList::build(const std::vector<IndexedSource>& sources, const RecentFights::EventsCached& eventsCached) {
    const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::system_clock::now().time_since_epoch()).count();
    // Under the day they were played. The home page lists by when a report was
    // last opened, which here is always today
    std::vector<IndexedSource> played = sources;
    for (IndexedSource& source : played) source.openedAtMs = 0;
    rows_.build(played, now, eventsCached);
    groupKeys_.clear();
    groupRows_.clear();
    for (const RecentDay& day : rows_.days()) {
        groupKeys_.push_back(day.header);
        groupRows_.push_back(day.count);
    }
    list_.invalidate();
    cursor_ = 0;
}

bool PullList::draw(float left, float top, float right, float bottom, float windowWidth, const char* actionLabel,
                    const RecentRow** pickedRow, int* pickedPull) {
    const float s = awlui::Scale();
    const float width = right - left;
    const auto& rows = rows_.rows();
    const auto& days = rows_.days();
    const int rowCount = static_cast<int>(rows.size());
    bool picked = false;
    const auto take = [&](int index, int pull) {
        *pickedRow = &rows[index];
        *pickedPull = pull;
        picked = true;
    };

    if (rowCount > 0 && awlui::KeysFree()) {
        if (awlui::KeyPressed(ImGuiKey_DownArrow)) cursor_ = std::min(cursor_ + 1, rowCount - 1);
        if (awlui::KeyPressed(ImGuiKey_UpArrow)) cursor_ = std::max(cursor_ - 1, 0);
        if (awlui::EnterPressed()) {
            take(cursor_, rows[cursor_].bestIndex);
        }
    }

    awlui::FightRowColumns columns = rows_.columns(width, windowWidth);
    // A boss's name goes first: the length can say how it went, and who was there can be left out
    float names = 0.0f;
    for (const RecentRow& row : rows) names = std::max(names, awlui::TextWidth(TextRole::Subheading, row.name.c_str()));
    names = std::min(names, 220.0f * s);
    const auto tight = [&] {
        const awlui::FightRowLayout at = awlui::LayoutFightRow(width, columns);
        return at.nameRight - at.name < names;
    };
    if (tight()) columns.strip = std::min(columns.strip, 120.0f * s);
    if (tight()) columns.result = 0.0f;
    if (tight()) columns.group = 0.0f;
    awlui::MoveTo(ImVec2(left, top));
    awlui::FightRowLabels labels;
    labels.fight = L("home.col_fight");
    labels.group = L("home.col_group");
    labels.pulls = L("common.pulls");
    labels.result = L("home.col_result");
    labels.length = L("common.length");
    labels.played = L("home.col_played");
    awlui::FightRowHeader(columns, labels, width, 28.0f * s);

    const float listTop = top + 28.0f * s;
    const bool shortWindow = awlui::PageSize().y / s < 800.0f;
    const float rowH = (shortWindow ? 36.0f : 40.0f) * s;
    awlui::MoveTo(ImVec2(left, listTop));
    awlui::BeginArea("##pulls", ImVec2(width, bottom - listTop));
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    awlui::GroupedList::Heights heights;
    heights.heading = (shortWindow ? 28.0f : 30.0f) * s;
    heights.row = rowH;
    list_.setGroups(groupKeys_, groupRows_, heights, false);
    int first = 0;
    int last = -1;
    list_.visible(awlui::AreaScroll(), awlui::AreaHeight(), &first, &last);
    int hoveredRow = -1;
    int hoveredPull = -1;
    for (int item = first; item <= last; ++item) {
        awlui::MoveToInArea(ImVec2(0.0f, list_.top(item)));
        const awlui::GroupedList::Item& entry = list_.item(item);
        const RecentDay& day = days[entry.group];
        if (entry.heading()) {
            awlui::ListDayHeader(day.header.c_str(), day.summary.c_str(), heights.heading);
            continue;
        }
        const int i = day.first + entry.row;
        const RecentRow& row = rows[i];
        awlui::FightRowData data = RecentFights::rowData(row, false);
        data.source = nullptr;   // every row is from the same log or report
        if (i == cursor_) data.edge = T::Accent;
        char id[160];
        std::snprintf(id, sizeof(id), "%s##pull%d", row.name.c_str(), i);
        const awlui::FightRowResult result = awlui::FightRow(id, data, width, rowH, columns, actionLabel, false);
        if (result.bodyHovered || result.hoveredPull >= 0) {
            cursor_ = i;
            hoveredRow = i;
            hoveredPull = result.hoveredPull;
        }
        if (result.action != awlui::FightRowAction::None) {
            take(i, result.action == awlui::FightRowAction::OpenPull ? result.pull : row.bestIndex);
        }
    }
    awlui::MoveToInArea(ImVec2(0.0f, list_.height()));
    awlui::Reserve(ImVec2(0.0f, 0.0f));
    awlui::PopSpacing();

    // A bar's pull: when, how it went, and for a report pull not saved yet
    // what it costs to download
    if (hoveredRow >= 0 && hoveredPull >= 0 && awlui::BeginRichTooltipNow()) {
        const RecentRow& row = rows[hoveredRow];
        const awlui::PullMark& mark = row.pulls[hoveredPull];
        char title[96];
        std::snprintf(title, sizeof(title), L("home.pull_tip"), hoveredPull + 1);
        awlui::Text(TextRole::Subheading, "%s \xC2\xB7 %s", title, L(pullResultKey(row.keystone > 0, mark.kill)));
        awlui::Text(TextRole::Number, "%s", awlui::format::formatDuration(mark.durationMs).c_str());
        if (!mark.ready) {
            awlui::Muted(LF("pick.costs_points",
                            awow::estimateFightPoints(mark.durationMs, row.keystone > 0)).c_str());
        }
        awlui::EndRichTooltip();
    }
    awlui::EndArea();

    if (rows.empty()) {
        awlui::TextAt(ImVec2(left, listTop + 12.0f * s), TextRole::Secondary, L("pick.no_pulls"), width);
    }
    return picked;
}
