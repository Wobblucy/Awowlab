// Whom each role follows when no step has them anywhere, over the list of steps
#include "Planner/PlanView.h"
#include "AwlUI/Components.h"
#include "AwlUI/Fields.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Widgets.h"
#include "Core/LocalizationManager.h"
#include "Planner/PlanMarks.h"

#include <algorithm>
#include <cmath>
#include <string>

using awlui::TextRole;
using fight_plan::Between;

namespace planner {

namespace {

namespace T = awlui::theme;

constexpr float kHeadRow = 46.0f;
constexpr float kRoleRow = 34.0f;
constexpr float kRoleRoom = 74.0f;
constexpr float kYardsField = 84.0f;

constexpr const char* kRoles[] = {"tanks", "melee", "healers", "ranged"};

struct Way {
    Between::Is is;
    const char *label, *tip, *brief, *label_with;
};
constexpr Way kWays[] = {{Between::Is::Front, "planner.between_front", "planner.between_front_tip", "planner.between_front_short", "planner.between_front_fmt"},
                         {Between::Is::Behind, "planner.between_behind", "planner.between_behind_tip", "planner.between_behind_short", "planner.between_behind_fmt"},
                         {Between::Is::Loose, "planner.between_loose", "planner.between_loose_tip", "planner.between_loose_short", "planner.between_loose_fmt"}};
const Way& wayOf(Between::Is is) { return *std::ranges::find(kWays, is, &Way::is); }

}  // namespace

void PlanView::drawBetween(float room) {
    const float s = awlui::Scale();
    const fight_plan::Betweens& now = plan_->between;

    // "Tanks in front · Melee behind · Healers, Ranged loose"
    std::string says;
    for (size_t i = 0; i < std::size(kRoles); ++i) {
        const auto mine = now.find(kRoles[i]);
        if (mine == now.end()) continue;
        says += (says.empty() ? "" : " \xC2\xB7 ") + sheet_->groupName(kRoles[i]);
        for (; i + 1 < std::size(kRoles); ++i) {
            const auto next = now.find(kRoles[i + 1]);
            if (next == now.end() || next->second.is != mine->second.is || next->second.with != mine->second.with) break;
            says += ", " + sheet_->groupName(kRoles[i + 1]);
        }
        says += std::string(" ") + L(wayOf(mine->second.is).brief);
        if (!mine->second.with.empty()) says += " (" + sheet_->titleOf({mine->second.with}) + ")";
    }
    if (says.empty()) says = L("planner.between_off");

    const ImVec2 at = awlui::Cursor();
    if (awlui::HitArea("##between", ImVec2(room, kHeadRow * s))) betweenOpen_ = !betweenOpen_;
    const bool over = awlui::LastItemHovered();
    if (over) {
        awlui::SetMouseShape(awlui::MouseShape::Hand);
        awlui::ShowTooltip(L("planner.between_tip"));
    }
    awlui::TextAt(ImVec2(at.x, at.y + 5.0f * s), TextRole::Body, L("planner.between"), room - 24.0f * s, T::TextPrimary);
    awlui::TextAt(ImVec2(at.x, at.y + 25.0f * s), TextRole::Caption, says.c_str(), room - 24.0f * s, over ? T::TextSecondary : T::TextMuted);
    (betweenOpen_ ? awlui::icons::ChevronUp : awlui::icons::ChevronDown)(awlui::DrawList(), ImVec2(at.x + room - 16.0f * s, at.y + 16.0f * s), 14.0f * s, awlui::ToU32(over ? T::TextPrimary : T::TextMuted));

    for (const char* role : kRoles) {
        if (!betweenOpen_) break;
        const auto it = now.find(role);
        const std::optional<Between> mine = it == now.end() ? std::nullopt : std::optional(it->second);
        const auto set = [&](std::optional<Between> what, const char* field = nullptr) {
            change(Did::Between, [&](fight_plan::FightPlan& plan) {
                if (what) plan.between[role] = *what;
                else plan.between.erase(role);
            }, field);
        };
        awlui::PushId(role);
        const ImVec2 row = awlui::Cursor();
        textIn(row, T::ControlHeight * s, TextRole::Body, sheet_->groupName(role).c_str(), T::TextSecondary, kRoleRoom * s);
        awlui::MoveTo(ImVec2(row.x + kRoleRoom * s, row.y));
        std::string label = L(mine ? wayOf(mine->is).label : "planner.between_stay");
        if (mine && !mine->with.empty()) label = LF(wayOf(mine->is).label_with, sheet_->titleOf({mine->with}).c_str());
        if (awlui::Button(label.c_str(), awlui::ButtonVariant::Ghost, awlui::ButtonSize::Md, ImVec2(0, 0), nullptr, true)) awlui::OpenMenu("##way");
        if (awlui::BeginMenuPopup("##way")) {
            for (const Way& way : kWays) {
                const bool chosen = mine && mine->is == way.is;
                if (awlui::MenuItem({.label = L(way.label), .tooltip = L(way.tip), .checked = chosen}) && !chosen) set(Between{way.is, fight_plan::usualYards(way.is), mine ? mine->with : std::string()});
            }
            if (awlui::MenuItem({.label = L("planner.between_stay"), .tooltip = L("planner.between_stay_tip"), .checked = !mine}) && mine) set(std::nullopt);
            // Whom, when there is anybody but the boss
            if (mine && std::ranges::count(plan_->enemies, false, &fight_plan::Enemy::friendly) > 1) {
                awlui::MenuSeparator();
                const auto follow = [&](const std::string& name, const std::string& enemy) {
                    Between other = *mine;
                    other.with = enemy;
                    if (awlui::MenuItem({.label = name.c_str(), .tooltip = L("planner.between_with_tip"), .checked = mine->with == enemy}) && mine->with != enemy) set(other);
                };
                follow(L("planner.between_nearest"), {});
                for (const fight_plan::Enemy& enemy : plan_->enemies) {
                    if (enemy.friendly) continue;
                    awlui::PushId(enemy.id.c_str());
                    const double from = fight_plan::secondsOf(*plan_, enemy.from);
                    follow(sheet_->titleOf({enemy.id}) + (from > 0 ? "  " + clockOf(from) : ""), enemy.id);
                    awlui::PopId();
                }
            }
            awlui::EndMenuPopup();
        }
        if (mine) {
            awlui::NumberSpec spec;
            spec.lo = 1;
            spec.hi = 60;
            spec.suffix = L("planner.yards");
            int32_t yards = static_cast<int32_t>(std::lround(mine->yards));
            awlui::MoveTo(ImVec2(row.x + room - kYardsField * s, row.y));
            if (awlui::NumberField("##yards", &yards, spec, kYardsField * s)) set(Between{mine->is, static_cast<double>(yards), mine->with}, role);
        }
        awlui::PopId();
        awlui::MoveTo(row);
        awlui::Reserve(ImVec2(room, kRoleRow * s));
    }
    awlui::Gap(4.0f * s);
    awlui::LineH(awlui::Cursor(), room);
    awlui::Gap(6.0f * s);
}

}  // namespace planner
