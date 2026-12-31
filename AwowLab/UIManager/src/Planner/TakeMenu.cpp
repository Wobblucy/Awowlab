#include "Planner/TakeMenu.h"
#include "Planner/PlanMarks.h"
#include "Planner/ShareMenu.h"
#include "AwlUI/Components.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Widgets.h"
#include "Core/FileDialog.h"
#include "Core/LocalizationManager.h"
#include "Core/Plan/PlanDuties.h"
#include "Core/Plan/PlanFile.h"
#include "Core/Plan/PlanNames.h"
#include "Core/Utils/FileNameUtils.h"
#include "UI/SpellIconLoader.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <utility>

using awlui::TextRole;

namespace planner {

namespace {

namespace T = awlui::theme;

constexpr float kTakeWidth = 520.0f;
constexpr float kTakeRow = 46.0f;
constexpr size_t kMostRows = 9;          // then the list scrolls

}  // namespace

struct TakeMenu::Theirs {
    struct Seen {                        // a plan and what is made of it, which points into it
        fight_plan::FightPlan plan;
        fight_plan::PlannedFight fight;
        std::unique_ptr<fight_plan::PlanSheet> sheet;

        explicit Seen(fight_plan::FightPlan of, std::map<std::string, std::string> groups = {}) : plan(std::move(of)), fight(fight_plan::playPlan(plan)) {
            sheet = std::make_unique<fight_plan::PlanSheet>(plan, fight, std::move(groups));
        }
    };
    std::string file;
    std::unique_ptr<Seen> plan;
    std::unique_ptr<Seen> masked;        // while other names are shown
    std::vector<fight_plan::TheirStep> steps;
    std::vector<char> on;                // which of them are wanted
    uint64_t revision = 0;               // of the plan here that they were held against
};

TakeMenu::TakeMenu() = default;
TakeMenu::~TakeMenu() = default;

void TakeMenu::read(const fight_plan::PlanDesk& desk, const fight_plan::NameBook& names) {
    const auto askFile = [] {
#if AWOWLAB_UI_CAPTURE
        if (const char* here = std::getenv("AWOWLAB_TAKE_FROM")) return std::string(here);      // nobody is there to choose
#endif
        return FileDialog::openPlanFile(L("planner.take_title"), {});
    };
    theirs_.reset();
    problem_.clear();
    const std::string chosen = askFile();
    if (chosen.empty()) return;
    const std::filesystem::path file = awow::files::pathFromUtf8(chosen);
    const auto text = fight_plan::readPlanFile(file);
    auto plan = text ? fight_plan::readPlan(*text) : std::unexpected(text.error());
    if (!plan) {
        problem_ = plan.error();
    } else if (plan->encounter != desk.plan().encounter) {
        problem_ = LF("planner.take_other_boss_fmt", plan->encounterName.c_str());
    } else {
        // A copy without names is of the same people
        if (plan->names.empty()) plan->names = desk.plan().names;
        names.dress(*plan);
        fight_plan::sameIds(*plan, desk.plan());
        theirs_ = std::make_unique<Theirs>();
        theirs_->file = awow::files::utf8FromPath(file.stem());
        theirs_->plan = std::make_unique<Theirs::Seen>(std::move(*plan));
        if (namesShown() != NamesShown::Real) {
            fight_plan::NameBook::Masked masked = names.masked(theirs_->plan->plan);
            theirs_->masked = std::make_unique<Theirs::Seen>(std::move(masked.plan), std::move(masked.groups));
        }
        compare(desk);
        if (theirs_->steps.empty()) problem_ = L("planner.take_nothing");
    }
    awlui::OpenMenu("##take");
}

void TakeMenu::compare(const fight_plan::PlanDesk& desk) {
    theirs_->steps = fight_plan::theirSteps(desk.plan(), desk.sheet(), theirs_->plan->plan, *theirs_->plan->sheet);
    theirs_->on.clear();
    for (const fight_plan::TheirStep& step : theirs_->steps) theirs_->on.push_back(step.wanted);
    theirs_->revision = desk.revision();
}

std::optional<size_t> TakeMenu::draw(fight_plan::PlanDesk& desk, const fight_plan::NameBook& names, double t, SpellIconLoader* icons, ImVec2 buttonMin, ImVec2 buttonMax) {
    if (std::exchange(asked_, false)) read(desk, names);
    if (!awlui::MenuOpen("##take")) {
        theirs_.reset();
        return std::nullopt;
    }
    const float s = awlui::Scale(), padding = 14.0f * s;
    if (!awlui::BeginPanelPopup("##take", buttonMin, buttonMax, kTakeWidth * s, padding, awlui::DisplaySize().y * 0.85f)) return std::nullopt;
    if (theirs_ && theirs_->revision != desk.revision()) compare(desk);
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    const float room = awlui::Available().x, line = awlui::LineHeight(TextRole::Body) + 4.0f * s;
    awlui::Paragraph(TextRole::Subheading, L("planner.take_title"), room, awlui::LineHeight(TextRole::Subheading) + 4.0f * s);
    awlui::Gap(4.0f * s);
    std::optional<size_t> came;
    if (!theirs_ || theirs_->steps.empty()) {
        awlui::Paragraph(TextRole::Body, problem_.empty() ? L("planner.take_nothing") : problem_.c_str(), room, line, T::TextSecondary);
    } else {
        Theirs& theirs = *theirs_;
        awlui::Paragraph(TextRole::Body, LF("planner.take_hint_fmt", theirs.file.c_str()).c_str(), room, line, T::TextSecondary);
        awlui::Gap(10.0f * s);
        const Theirs::Seen& seen = theirs.masked ? *theirs.masked : *theirs.plan;
        const float height = static_cast<float>((std::min)(theirs.steps.size(), kMostRows)) * kTakeRow * s;
        awlui::BeginArea("##steps", ImVec2(room, height), ImVec2(0.0f, 0.0f), true);
        const float wide = awlui::Available().x;
        for (size_t i = 0; i < theirs.steps.size(); ++i) {
            const fight_plan::TheirStep& one = theirs.steps[i];
            const fight_plan::Step& step = seen.sheet->steps()[one.step];
            const fight_plan::SheetCast* cast = step.casts.empty() ? nullptr : &seen.sheet->casts()[step.casts.front()];
            awlui::PushId(static_cast<int>(i));
            const ImVec2 at = awlui::Cursor();
            if (awlui::HitArea("##one", ImVec2(wide, kTakeRow * s))) theirs.on[i] = !theirs.on[i];
            if (awlui::LastItemHovered()) {
                awlui::SetMouseShape(awlui::MouseShape::Hand);
                awlui::FillRect(at, ImVec2(at.x + wide, at.y + kTakeRow * s), T::Surface3, T::RadiusControl * s);
            }
            const float box = T::CheckboxBox * s;
            awlui::detail::CheckBox(ImVec2(at.x + 8.0f * s, at.y + (kTakeRow * s - box) * 0.5f), theirs.on[i] != 0, awlui::LastItemHovered(), true);
            std::string when = clockOf(std::round(step.at));
            if (const size_t dot = when.find('.'); dot != std::string::npos) when.resize(dot);
            textIn(ImVec2(at.x + 34.0f * s, at.y), kTakeRow * s, TextRole::NumberSmall, when.c_str(), T::TextMuted);
            const float icon = 26.0f * s, x = at.x + 78.0f * s, y = at.y + (kTakeRow * s - icon) * 0.5f;
            if (cast && icons) awlui::DrawImage(icons->getSpellIcon(cast->cast->spell), ImVec2(x, y), ImVec2(x + icon, y + icon));
            if (!cast) peopleSign(awlui::DrawList(), ImVec2(x + 4.0f * s, y + 4.0f * s), icon - 8.0f * s, awlui::ToU32(T::TextSecondary));
            // What becomes of the one here
            const char* instead = L(one.wanted ? "planner.take_new" : "planner.take_instead");
            const float side = awlui::TextWidth(TextRole::Caption, instead) + 8.0f * s, left = x + icon + 10.0f * s, most = at.x + wide - side - left - 10.0f * s;
            textIn(ImVec2(at.x + wide - side, at.y), kTakeRow * s, TextRole::Caption, instead, one.wanted ? T::TextMuted : T::Warn);
            const char* title = cast ? cast->title.c_str() : L(step.at < 0.05 ? "planner.at_pull" : "planner.movement_only");
            awlui::TextAt(ImVec2(left, at.y + 5.0f * s), TextRole::Body, title, most, T::TextPrimary);
            const std::string& note = fight_plan::noteOf(seen.plan, *seen.sheet, step);
            awlui::TextAt(ImVec2(left, at.y + 25.0f * s), TextRole::Caption, note.empty() ? fight_plan::saysOf(seen.plan, *seen.sheet, step).c_str() : note.c_str(), most, T::TextSecondary);
            awlui::PopId();
        }
        awlui::EndArea();
        awlui::Gap(12.0f * s);
        const auto count = static_cast<size_t>(std::ranges::count_if(theirs.on, [](char on) { return on != 0; }));
        awlui::BeginDisabled(count == 0);
        const bool take = awlui::Button(count == 0 ? L("planner.take_zero") : count == 1 ? L("planner.take_one") : LF("planner.take_button_fmt", static_cast<int>(count)).c_str(), awlui::ButtonVariant::Primary);
        awlui::EndDisabled();
        if (take && count > 0) {
            std::vector<fight_plan::TheirStep> wanted;
            for (size_t i = 0; i < theirs.steps.size(); ++i) {
                if (theirs.on[i]) wanted.push_back(theirs.steps[i]);
            }
            const auto put = [&](fight_plan::FightPlan& plan) { fight_plan::takeSteps(plan, desk.sheet(), theirs.plan->plan, *theirs.plan->sheet, wanted); };
            if (desk.change(fight_plan::Did::Take, t, put, false)) came = count;
            awlui::CloseMenu();
        }
        awlui::SameLineGap(8.0f * s);
        const bool all = count == theirs.on.size();
        if (awlui::Button(L(all ? "planner.take_none" : "planner.take_all"), awlui::ButtonVariant::Ghost)) std::ranges::fill(theirs.on, all ? char(0) : char(1));
    }
    awlui::PopSpacing();
    awlui::EndPanelPopup();
    return came;
}

}  // namespace planner
