#include "Planner/RaidMenu.h"
#include "Planner/PlanMarks.h"
#include "AwlUI/Components.h"
#include "AwlUI/Fields.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Widgets.h"
#include "Core/CombatLogsFolder.h"
#include "Core/LastRaid.h"
#include "Core/LocalizationManager.h"
#include "Core/Plan/PlanNames.h"
#include "Core/UnifiedSettings.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <utility>

using awlui::TextRole;

namespace planner {

namespace {

namespace T = awlui::theme;

constexpr float kRaidWidth = 440.0f;
constexpr float kRaidRow = T::ControlHeight + 4.0f;
constexpr float kPlace = 108.0f;         // room for "Death Knight 2"

}  // namespace

std::filesystem::path logsFolder() {
#if AWOWLAB_UI_CAPTURE
    if (const char* here = std::getenv("AWOWLAB_RAID_LOGS")) return here;
#endif
    return awow::combatLogsFolder();
}

bool isNameless(const fight_plan::FightPlan& plan) {
    return !plan.players.empty() && std::ranges::all_of(plan.players, [](const fight_plan::Player& one) { return one.name.empty() || fight_plan::isStandIn(one.name); });
}

void RaidMenu::start(const Players& players) {
    rows_.clear();
    left_.clear();
    found_.clear();
    bad_ = false;
    fight_plan::FightPlan plan;
    plan.players = players;
    const Players places = fight_plan::hideNames(plan, {}, true).plan.players;
    for (size_t i = 0; i < players.size(); ++i) {
        Row& row = rows_.emplace_back(players[i], places[i].name, players[i].spec);
        std::snprintf(row.name, sizeof(row.name), "%s", players[i].name.c_str());
    }
}

void RaidMenu::fill(const std::string& list) {
    Players players;
    for (const Row& row : rows_) players.push_back(row.was);
    left_.clear();
    players = fight_plan::namedFrom(std::move(players), list, &left_);
    size_t named = 0;
    for (size_t i = 0; i < rows_.size(); ++i) {
        named += players[i].name != rows_[i].was.name || players[i].spec != rows_[i].was.spec;
        std::snprintf(rows_[i].name, sizeof(rows_[i].name), "%s", players[i].name.c_str());
        rows_[i].spec = players[i].spec;
    }
    fight_plan::namedFrom({}, list, &players);               // all of them
    const size_t came = players.size();
    bad_ = came == 0;
    if (bad_) found_ = L("planner.raid_no_names");
    else if (came < rows_.size()) found_ = LF("planner.raid_found_few_fmt", static_cast<int>(came), static_cast<int>(rows_.size() - came));
    else found_ = named == 0 ? L("planner.raid_same") : LF("planner.raid_found_fmt", static_cast<int>(came));
}

void RaidMenu::drawRow(size_t index, const std::string& says, float room) {
    Row& row = rows_[index];
    const float s = awlui::Scale(), swap = T::ControlHeight * s, left = (26.0f + kPlace) * s;
    const ImVec2 at = awlui::Cursor();
    awlui::PushId(row.was.id.c_str());
    // What whoever is here has to do
    awlui::HitArea("##place", ImVec2(left, T::ControlHeight * s));
    const bool other = row.spec && row.was.spec && fight_plan::roleOf(row.spec) != fight_plan::roleOf(row.was.spec);
    const std::string tip = (other ? LF("planner.raid_other_role_fmt", row.name) : std::string()) + (other && !says.empty() ? "\n" : "") + says;
    if (!tip.empty()) awlui::ItemTooltip(tip.c_str());
    drawPlayer(awlui::DrawList(), ImVec2(at.x + 11.0f * s, at.y + T::ControlHeight * 0.5f * s), 10.0f * s, row.spec);
    textIn(ImVec2(at.x + 28.0f * s, at.y), T::ControlHeight * s, TextRole::Secondary, row.place.c_str(), other ? T::Warn : T::TextMuted, (kPlace - 8.0f) * s);
    awlui::MoveTo(ImVec2(at.x + left, at.y));
    awlui::InlineField("##name", row.name, sizeof(row.name), L("planner.name_hint"), room - left - swap - 6.0f * s);
    awlui::MoveTo(ImVec2(at.x + room - swap, at.y));
    if (awlui::IconButton("##swap", awlui::icons::ChevronDown, L("planner.raid_swap_tip"), false)) awlui::OpenMenu("##others");
    if (awlui::BeginMenuPopup("##others", awlui::MenuAlign::Right)) {
        // Whoever has no place yet comes first
        for (size_t i = 0; i < left_.size(); ++i) {
            awlui::PushId(static_cast<int>(i));
            if (awlui::MenuItem({.label = left_[i].name.c_str(), .figure = L("planner.raid_no_place")})) {
                const fight_plan::Player out{{}, row.name, row.spec};
                std::snprintf(row.name, sizeof(row.name), "%s", left_[i].name.c_str());
                if (left_[i].spec) row.spec = left_[i].spec;
                left_[i] = out;
            }
            awlui::PopId();
        }
        if (!left_.empty()) awlui::MenuSeparator();
        // Then those who play the same role
        const auto alike = [&](size_t i) { return row.spec && rows_[i].spec && fight_plan::roleOf(row.spec) == fight_plan::roleOf(rows_[i].spec); };
        for (const bool same : {true, false})
        for (size_t i = 0; i < rows_.size(); ++i) {
            if (i == index || !rows_[i].name[0] || alike(i) != same) continue;
            awlui::PushId(static_cast<int>(1000 + i));
            if (awlui::MenuItem({.label = rows_[i].name, .figure = rows_[i].place == rows_[i].name ? nullptr : rows_[i].place.c_str()})) {
                std::swap(row.name, rows_[i].name);
                std::swap(row.spec, rows_[i].spec);
            }
            awlui::PopId();
        }
        awlui::EndMenuPopup();
    }
    awlui::PopId();
    awlui::MoveTo(at);
    awlui::Reserve(ImVec2(room, kRaidRow * s));
}

std::optional<RaidMenu::Players> RaidMenu::draw(const Players& players, const std::vector<std::string>& says, ImVec2 buttonMin, ImVec2 buttonMax) {
    if (std::exchange(asked_, false)) {
        start(players);
        if (!people_.empty()) fill(fight_plan::listOf(std::exchange(people_, {})));
        awlui::OpenMenu("##roster");
    }
    if (!awlui::MenuOpen("##roster")) return std::nullopt;
    const float s = awlui::Scale(), padding = 14.0f * s, most = awlui::DisplaySize().y * 0.85f;
    if (!awlui::BeginPanelPopup("##roster", buttonMin, buttonMax, kRaidWidth * s, padding, most)) return std::nullopt;
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    const float room = awlui::Available().x, little = awlui::LineHeight(TextRole::Secondary) + 4.0f * s;
    awlui::Paragraph(TextRole::Subheading, L("planner.roster_title"), room, awlui::LineHeight(TextRole::Subheading) + 4.0f * s);
    awlui::Gap(4.0f * s);
    awlui::Paragraph(TextRole::Secondary, L("planner.roster_hint"), room, little, T::TextSecondary);
    awlui::Gap(10.0f * s);
    if (awlui::Button(L("planner.raid_last_pull"))) {
        Players people;
        for (const benchmark::RosterEntry& one : awow::lastRaidIn(logsFolder())) people.push_back({{}, one.name, one.specId});
        if (people.empty()) found_ = L("planner.raid_no_log"), bad_ = true;
        else fill(fight_plan::listOf(people));
    }
    awlui::ItemTooltip(L("planner.raid_last_pull_tip"));
    awlui::SameLineGap(8.0f * s);
    if (awlui::Button(L("planner.roster_paste"))) fill(awlui::Clipboard());
    awlui::ItemTooltip(L("planner.roster_paste_tip"));
    if (!raids_.empty()) {
        awlui::SameLineGap(8.0f * s);
        if (awlui::Button(L("planner.raid_other_plan"), awlui::ButtonVariant::Secondary, awlui::ButtonSize::Md, ImVec2(0, 0), nullptr, true)) awlui::OpenMenu("##raids");
        awlui::ItemTooltip(L("planner.raid_other_plan_tip"));
        if (awlui::BeginMenuPopup("##raids")) {
            for (size_t i = 0; i < raids_.size(); ++i) {
                awlui::PushId(static_cast<int>(i));
                if (awlui::MenuItem({.label = raids_[i].plan.c_str(), .figure = raids_[i].facts.c_str()})) fill(fight_plan::listOf(raids_[i].players));
                awlui::PopId();
            }
            awlui::EndMenuPopup();
        }
    }
    if (!found_.empty()) {
        awlui::Gap(8.0f * s);
        awlui::Paragraph(TextRole::Secondary, found_.c_str(), room, little, bad_ ? T::Warn : T::TextPrimary);
    }
    if (!left_.empty()) {
        std::string names;
        for (const fight_plan::Player& one : left_) names += (names.empty() ? "" : ", ") + one.name;
        awlui::Gap(4.0f * s);
        awlui::Paragraph(TextRole::Secondary, LF("planner.raid_left_fmt", names.c_str()).c_str(), room, little, T::TextSecondary);
    }
    awlui::Gap(10.0f * s);
    // The button that uses them stays in sight, however many there are
    const float below = 12.0f * s + T::ControlHeight * s + padding, list = kRaidRow * s * static_cast<float>(rows_.size());
    awlui::BeginArea("##places", ImVec2(room, (std::min)(list, (std::max)(most - (awlui::Cursor().y - buttonMax.y) - below, 4 * kRaidRow * s))), ImVec2(0.0f, 0.0f), true);
    const float wide = awlui::Available().x;
    for (size_t i = 0; i < rows_.size(); ++i) drawRow(i, i < says.size() ? says[i] : std::string(), wide);
    awlui::EndArea();
    awlui::Gap(12.0f * s);
    std::optional<Players> chosen;
    if (awlui::Button(L("planner.roster_save"), awlui::ButtonVariant::Primary)) {
        chosen.emplace();
        for (const Row& row : rows_) chosen->push_back({row.was.id, row.name[0] ? row.name : row.was.name, row.spec});
        awlui::CloseMenu();
    }
    awlui::PopSpacing();
    awlui::EndPanelPopup();
    return chosen;
}

}  // namespace planner
