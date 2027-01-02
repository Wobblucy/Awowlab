// The part of an open plan that says who does what
#include "Planner/PlanView.h"
#include "AwlUI/Components.h"
#include "AwlUI/Fields.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Widgets.h"
#include "Core/LocalizationManager.h"
#include "Planner/PlanMarks.h"
#include "UI/SpellIconLoader.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

using awlui::TextRole;
using fight_plan::SheetAbility;
using fight_plan::SheetGroup;
using fight_plan::SheetJob;
using fight_plan::SheetTurn;
using fight_plan::Step;

namespace planner {

namespace {

namespace T = awlui::theme;

constexpr float kWidth = 404.0f;
constexpr float kMargin = 18.0f;
constexpr float kJobRow = 34.0f;
constexpr float kChip = 28.0f;
constexpr float kTime = 60.0f;
constexpr float kLongestName = 150.0f;

// A time that goes there when it is clicked
bool timeLink(const char* id, ImVec2 at, float height, double seconds) {
    const float s = awlui::Scale();
    awlui::MoveTo(at);
    const bool clicked = awlui::HitArea(id, ImVec2(kTime * s, height));
    if (awlui::LastItemHovered()) awlui::SetMouseShape(awlui::MouseShape::Hand);
    textIn(at, height, TextRole::NumberSmall, clockOf(seconds).c_str(), awlui::LastItemHovered() ? T::TextPrimary : T::TextMuted);
    return clicked;
}

}  // namespace

float PlanView::besideWho() const { return whoOpen_ ? kWidth * awlui::Scale() : 0.0f; }

void PlanView::drawWho(const Inputs& in, float top) {
    const float s = awlui::Scale();
    const ImVec2 display = awlui::DisplaySize();
    // One player only wants to know what they have to do
    const std::optional<size_t> me = only();
    const float width = (std::min)(kWidth * s, display.x * 0.6f), head = (me ? 96.0f : 134.0f) * s;
    const float most = display.y - timeline_.height() - top - 10.0f * s;
    const ImVec2 min(display.x - width, top), max(display.x, top + (std::max)(head + 40.0f * s, (std::min)(most, head + listHeight_)));
    whoBottom_ = max.y;
    awlui::BeginSceneBox("##PlanWho", min, max, 0.0f);
    const float left = min.x + kMargin * s;
    awlui::TextAt(ImVec2(left, min.y + 14.0f * s), TextRole::Subheading, me ? LF("planner.what_does_fmt", plan_->players[*me].name.c_str()).c_str() : L("planner.who_does_what"), width - 70.0f * s);
    const std::vector<Step>& steps = sheet_->steps();
    const auto todo = std::ranges::count(steps, Step::State::Open, &Step::state);
    if (!steps.empty() && !me) {
        const std::string says = LF("planner.steps_done_fmt", static_cast<int>(steps.size()) - static_cast<int>(todo), static_cast<int>(steps.size()));
        const float w = awlui::TextWidth(TextRole::Caption, says.c_str());
        textIn(ImVec2(max.x - 50.0f * s - w, min.y + 10.0f * s), T::ControlHeight * s, TextRole::Caption, says.c_str(), T::TextMuted);
    }
    awlui::MoveTo(ImVec2(max.x - 40.0f * s, min.y + 10.0f * s));
    if (awlui::IconButton("##close", awlui::icons::Close, L("btn.close"), false)) whoOpen_ = false;
    textIn(ImVec2(left, min.y + 50.0f * s), T::ControlHeight * s, TextRole::Body, L("classify.show"), T::TextSecondary);
    awlui::MoveTo(ImVec2(left + 70.0f * s, min.y + 50.0f * s));
    drawShowMenu(in);
    if (todo > 0 && !me) {
        const char* next = L("planner.next_open");
        awlui::MoveTo(ImVec2(max.x - kMargin * s - awlui::ButtonWidth(next), min.y + 50.0f * s));
        if (awlui::Button(next)) openNextStep(in);
        awlui::ItemTooltip(L("planner.next_open_tip"));
    }
    if (me) {
        awlui::LineH(ImVec2(min.x, min.y + head - 8.0f * s), width);
        awlui::MoveTo(ImVec2(min.x, min.y + head));
        awlui::BeginArea("##mine", ImVec2(width, max.y - min.y - head), ImVec2(kMargin * s, 0.0f), true);
        awlui::PushSpacing(ImVec2(0.0f, 0.0f));
        const float from = awlui::Cursor().y;
        drawMine(in, width - 2 * kMargin * s);
        listHeight_ = awlui::Cursor().y - from;
        awlui::PopSpacing();
        awlui::EndArea();
        awlui::EndSceneBox();
        return;
    }
    const char *cast = L("planner.add_cast"), *move = L("planner.movement_only");
    awlui::MoveTo(ImVec2(left, min.y + 88.0f * s));
    const bool wantsCast = awlui::Button(cast, awlui::ButtonVariant::Secondary, awlui::ButtonSize::Md, ImVec2(0, 0), awlui::icons::Plus);
    awlui::ItemTooltip(LF("planner.at_line_tip_fmt", clockOf(t_).c_str()).c_str());
    const ImVec2 castMin = awlui::LastItemMin(), castMax = awlui::LastItemMax();
    drawAddCast(in, wantsCast, castMin, castMax);
    awlui::MoveTo(ImVec2(castMax.x + 8.0f * s, min.y + 88.0f * s));
    if (awlui::Button(move, awlui::ButtonVariant::Secondary, awlui::ButtonSize::Md, ImVec2(0, 0), awlui::icons::Plus, true)) awlui::OpenMenu("##movement");
    awlui::ItemTooltip(LF("planner.movement_tip_fmt", clockOf(t_).c_str()).c_str());
    if (awlui::BeginMenuPopup("##movement")) {
        moverRows({{}, fight_plan::tenth(t_)});
        awlui::EndMenuPopup();
    }
    awlui::LineH(ImVec2(min.x, min.y + head - 8.0f * s), width);

    awlui::MoveTo(ImVec2(min.x, min.y + head));
    awlui::BeginArea("##list", ImVec2(width, max.y - min.y - head), ImVec2(kMargin * s, 0.0f), true);
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    const float from = awlui::Cursor().y, room = width - 2 * kMargin * s;
    drawNameless(room);
    drawKeepAll(room);
    drawBetween(room);
    drawSteps(in, room);
    awlui::Reserve(ImVec2(room, 12.0f * s));
    if (!sheet_->groups().empty()) {
        textIn(awlui::Cursor(), 36.0f * s, TextRole::Subheading, L("planner.groups"), T::TextPrimary);
        awlui::Reserve(ImVec2(room, 36.0f * s));
        for (size_t i = 0; i < sheet_->groups().size(); ++i) {
            const SheetGroup& group = sheet_->groups()[i];
            const ImVec2 at = awlui::Cursor();
            awlui::PushId(static_cast<int>(i));
            bool go = timeLink("##when", at, kJobRow * s, group.from);
            const std::string count = std::to_string(group.people.size());
            const float nameW = (std::min)(awlui::TextWidth(TextRole::Body, group.name.c_str()), room - (kTime + 60.0f) * s);
            const ImVec2 chip(at.x + kTime * s, at.y + (kJobRow - kChip) * 0.5f * s);
            const ImVec2 end(chip.x + nameW + awlui::TextWidth(TextRole::Body, count.c_str()) + 30.0f * s, chip.y + kChip * s);
            awlui::MoveTo(chip);
            if (awlui::HitArea("##group", ImVec2(end.x - chip.x, end.y - chip.y))) {
                go = go || fight_plan::stageOf(*plan_, t_) != fight_plan::stageOf(*plan_, group.from);
                pick(Picked::people({group.id}));
                members_ = group.id;
            } else if (members_ == group.id && picked_.who == Names{group.id}) {
                // Not before the line about them is there, for a window that comes up closes every menu
                members_.clear();
                if (!awlui::MenuOpen("##members")) awlui::OpenMenu("##members");
            }
            groupMenu(group);
            const bool now = picked_.kind == Picked::Kind::People && picked_.who == Names{group.id};
            awlui::FillRect(chip, end, T::Surface3, kChip * 0.5f * s);
            if (now || awlui::LastItemHovered()) awlui::StrokeRect(chip, end, now ? T::Accent : T::BorderStrong, kChip * 0.5f * s);
            textIn(ImVec2(chip.x + 12.0f * s, chip.y), kChip * s, TextRole::Body, group.name.c_str(), T::TextPrimary, nameW + 1.0f);
            textIn(ImVec2(chip.x + nameW + 18.0f * s, chip.y), kChip * s, TextRole::Body, count.c_str(), T::TextMuted);
            if (awlui::MouseIn(chip, end) && !awlui::AnyMenuOpen()) {
                std::string names;
                for (const size_t p : group.people) names += (names.empty() ? "" : ", ") + plan_->players[p].name;
                awlui::ShowTooltip(names.c_str());
            }
            if (go) goTo(in.playback, group.from);
            awlui::PopId();
            awlui::MoveTo(at);
            awlui::Reserve(ImVec2(room, kJobRow * s));
        }
        awlui::Reserve(ImVec2(room, 8.0f * s));
    }
    if (steps.empty() && sheet_->groups().empty()) {
        awlui::Paragraph(TextRole::Body, L("planner.who_empty"), room, awlui::LineHeight(TextRole::Body) + 4.0f * s, T::TextSecondary);
        awlui::Reserve(ImVec2(room, 14.0f * s));
    }
    listHeight_ = awlui::Cursor().y - from;
    awlui::PopSpacing();
    awlui::EndArea();
    drawJobMenu(in);
    awlui::EndSceneBox();
}

void PlanView::groupMenu(const SheetGroup& group) {
    if (!awlui::BeginMenuPopup("##members")) return;
    const auto isSide = [](const std::string& id) { return std::ranges::contains(fight_plan::kSides, id); };
    const double t = group.from + 0.01;
    const auto row = [&](size_t p, bool in, const char* tip) {
        const ImVec4 colour = nameColour(plan_->players[p].spec);
        awlui::PushId(static_cast<int>(p));
        const bool clicked = awlui::MenuItem({.label = plan_->players[p].name.c_str(), .tooltip = tip, .checked = in, .keepOpen = true, .colour = &colour});
        awlui::PopId();
        return clicked;
    };
    const auto put = [&](const std::string& player, bool in) {
        change(Did::Group, [&](fight_plan::FightPlan& plan) { fight_plan::putInGroup(plan, group.id, player, in, t); });
        members_ = group.id;             // for the next one
    };
    const auto other = std::ranges::find_if(sheet_->groups(), [&](const SheetGroup& one) { return one.id != group.id && isSide(one.id) && std::abs(one.from - group.from) < 0.05; });
    if (isSide(group.id) && other != sheet_->groups().end()) {
        // Both sides, and a click sends somebody over
        for (const SheetGroup* side : {&group, &*other}) {
            awlui::MenuCaption((side->name + "  " + std::to_string(side->people.size())).c_str());
            for (const size_t p : side->people) {
                if (row(p, false, LF("planner.to_side_fmt", (side == &group ? *other : group).name.c_str()).c_str())) put(plan_->players[p].id, side != &group);
            }
        }
    } else {
        awlui::MenuCaption(L("planner.group_who"));
        for (size_t p = 0; p < plan_->players.size(); ++p) {
            const bool in = std::ranges::contains(group.people, p);
            if (row(p, in, nullptr)) put(plan_->players[p].id, !in);
        }
    }
    awlui::MenuSeparator();
    if (awlui::MenuItem(L("planner.rename_group"))) askName({group.id}, group.name);
    awlui::EndMenuPopup();
}

// The steps one player has something to do in, in words, and where they go when they are clicked
void PlanView::drawMine(const Inputs& in, float room) {
    const float s = awlui::Scale(), line = awlui::LineHeight(TextRole::Body) + 3.0f * s;
    const size_t player = *only();
    if (mine_.of != sheet_ || mine_.keeps != shown_ || mine_.player != player) mine_ = {sheet_, shown_, player, fight_plan::dutiesOf(*plan_, *sheet_, player)};
    if (mine_.all.empty()) {
        awlui::Paragraph(TextRole::Body, L("planner.duty_none"), room, line, T::TextSecondary);
        awlui::Reserve(ImVec2(room, 14.0f * s));
        return;
    }
    // The one to look at: the latest that has begun
    size_t now = SIZE_MAX, stage = SIZE_MAX;
    for (size_t i = 0; i < mine_.all.size(); ++i) {
        if ((std::min)(mine_.all[i].leaves, sheet_->steps()[mine_.all[i].step].at) <= t_ + 0.05) now = i;
    }
    for (size_t i = 0; i < mine_.all.size(); ++i) {
        const fight_plan::Duty& duty = mine_.all[i];
        const Step& step = sheet_->steps()[duty.step];
        if (const size_t in_ = sheet_->stageAt(step.at); !plan_->stages.empty() && in_ != stage) {
            stage = in_;
            awlui::Gap((i > 0 ? 14.0f : 2.0f) * s);
            awlui::SectionCaption(plan_->stages[stage].name.c_str(), nullptr, T::TextMuted, room);
            awlui::Gap(6.0f * s);
        }
        std::vector<std::string> says = fight_plan::wordsFor(*plan_, *sheet_, duty, player);
        const std::string& note = fight_plan::noteOf(*plan_, *sheet_, step);
        if (!note.empty()) says.insert(says.begin(), note);
        const bool walks = duty.leaves > 0.05 && duty.leaves < duty.at - 1;
        const float text = 92.0f * s, w = room - text;
        float height = 10.0f * s + line;
        for (const std::string& one : says) height += awlui::WrappedHeight(TextRole::Body, one.c_str(), w, line);
        if (walks) height += line;
        const ImVec2 at = awlui::Cursor();
        awlui::PushId(static_cast<int>(i));
        const bool clicked = awlui::HitArea("##duty", ImVec2(room, height)), over = awlui::LastItemHovered();
        awlui::PopId();
        if (over) awlui::SetMouseShape(awlui::MouseShape::Hand);
        if (over || i == now) awlui::FillRect(ImVec2(at.x - 8.0f * s, at.y), ImVec2(at.x + room + 8.0f * s, at.y + height), T::Surface2, T::RadiusControl * s);
        if (i == now) {
            awlui::FillRect(ImVec2(at.x - 8.0f * s, at.y + 6.0f * s), ImVec2(at.x - 5.0f * s, at.y + height - 6.0f * s), T::Accent, 1.5f * s);
            if (seenDuty_ != i && in.playback.isPlaying()) awlui::ScrollToCursor(0.4f);
            seenDuty_ = i;
        }
        std::string when = clockOf(std::round(duty.at));
        if (const size_t dot = when.find('.'); dot != std::string::npos) when.resize(dot);
        const SheetCast* cast = step.casts.empty() ? nullptr : &sheet_->casts()[step.casts.front()];
        const float top = at.y + 5.0f * s, icon = 28.0f * s;
        awlui::TextAt(ImVec2(at.x, top + 2.0f * s), TextRole::NumberSmall, when.c_str(), 0, T::TextMuted);
        if (cast && in.icons) awlui::DrawImage(in.icons->getSpellIcon(cast->cast->spell), ImVec2(at.x + 50.0f * s, top), ImVec2(at.x + 50.0f * s + icon, top + icon));
        awlui::TextAt(ImVec2(at.x + text, top), TextRole::Secondary, cast ? cast->title.c_str() : L(step.at < 0.05 ? "planner.at_pull" : "planner.movement_only"), w, T::TextSecondary);
        float y = top + line;
        for (const std::string& one : says) {
            awlui::MoveTo(ImVec2(at.x + text, y));
            awlui::Paragraph(TextRole::Body, one.c_str(), w, line, T::TextPrimary);
            y += awlui::WrappedHeight(TextRole::Body, one.c_str(), w, line);
        }
        awlui::MoveTo(ImVec2(at.x + text, y));
        if (walks) awlui::Paragraph(TextRole::Secondary, LF("planner.duty_leaves_fmt", clockOf(duty.leaves).c_str()).c_str(), w, line, T::TextMuted);
        if (clicked) goTo(in.playback, duty.at);
        awlui::MoveTo(at);
        awlui::Reserve(ImVec2(room, height));
        awlui::Gap(4.0f * s);
    }
    awlui::Reserve(ImVec2(room, 12.0f * s));
}

// The other casts aren't in sight, so the button says for a moment that something came of it
std::string PlanView::fillLabel() const {
    constexpr double kSaysCopied = 4;
    if (copied_.step != openStep_ || awlui::Now() - copied_.at > kSaysCopied) return L("planner.fill_in");
    return copied_.casts == 1 ? std::string(L("planner.copied_to_one")) : LF("planner.copied_to_fmt", static_cast<int>(copied_.casts));
}

// Who does an ability's jobs the other times it is cast: like this time, or in turns
void PlanView::drawFill(const SheetAbility& ability, const std::string& cast, size_t turn) {
    if (awlui::Button(fillLabel().c_str(), awlui::ButtonVariant::Ghost, awlui::ButtonSize::Md, ImVec2(0, 0), nullptr, true)) awlui::OpenMenu("##fill");
    if (!awlui::BeginMenuPopup("##fill", awlui::MenuAlign::Right)) return;
    const auto copied = [&](size_t casts) { copied_ = {openStep_, casts, awlui::Now()}; };
    const auto fill = [&](const char* text, size_t turns) {
        if (ability.turns.size() <= turns || !awlui::MenuItem(text)) return;
        if (change(Did::Jobs, [&](fight_plan::FightPlan& plan) { fight_plan::fillIn(plan, *sheet_, ability.spell, turns, fillSpots_); })) copied(ability.turns.size() - turns);
    };
    const auto like = [&](const char* text, bool later) {
        if (!awlui::MenuItem(text)) return;
        if (change(Did::Jobs, [&](fight_plan::FightPlan& plan) { fight_plan::fillLike(plan, *sheet_, cast, later, fillSpots_); })) copied(ability.turns.size() - (later ? turn : 0) - 1);
    };
    awlui::MenuCaption(L("planner.fill_caption"));
    like(L("planner.fill_all"), false);
    if (turn > 0 && turn + 1 < ability.turns.size()) like(L("planner.fill_later"), true);
    fill(L("planner.fill_two"), 2);
    fill(L("planner.fill_three"), 3);
    awlui::MenuSeparator();
    if (awlui::MenuItem({.label = L("planner.fill_spots"), .tooltip = L("planner.fill_spots_tip"), .checked = fillSpots_, .keepOpen = true})) fillSpots_ = !fillSpots_;
    const bool drawn = std::ranges::any_of(ability.turns, [&](const SheetTurn& turn) {
        return std::ranges::any_of(turn.jobs, [&](size_t job) { return !sheet_->jobs()[job].job->whoever.empty(); });
    });
    if (drawn) {
        awlui::MenuSeparator();
        if (awlui::MenuItem(L("planner.show_others"), nullptr, true, L("planner.show_others_tip"))) {
            change(Did::Jobs, [&](fight_plan::FightPlan& plan) { fight_plan::showWithOthers(plan, *sheet_, ability.spell); });
        }
    }
    awlui::EndMenuPopup();
}

void PlanView::drawShowMenu(const Inputs& in) {
    const float s = awlui::Scale();
    const std::optional<size_t> me = only();
    const std::string now = me ? LF("planner.only_fmt", plan_->players[*me].name.c_str()) : std::string(L("planner.everybody"));
    if (awlui::Button(now.c_str(), awlui::ButtonVariant::Secondary, awlui::ButtonSize::Md, ImVec2(0, 0), nullptr, true)) awlui::OpenMenu("##show");
    const ImVec2 min = awlui::LastItemMin(), max = awlui::LastItemMax();
    const float width = 330.0f * s, padding = 12.0f * s, room = width - 2 * padding;
    if (!awlui::BeginPanelPopup("##show", min, max, width, padding, awlui::DisplaySize().y * 0.6f, awlui::MenuAlign::Left)) return;
    if (awlui::MenuRadio(L("planner.everybody"), !me)) {
        showOnly(in.camera, std::nullopt);
        awlui::CloseMenu();
    }
    awlui::Gap(6.0f * s);
    awlui::SectionCaption(L("planner.only_caption"), nullptr, T::TextMuted, room);
    awlui::Gap(6.0f * s);
    std::vector<const char*> names;
    std::vector<ImVec4> colours;
    for (const fight_plan::Player& player : plan_->players) {
        names.push_back(player.name.c_str());
        colours.push_back(nameColour(player.spec));
    }
    const int picked = awlui::NameChips("##players", names.data(), colours.data(), static_cast<int>(names.size()), room);
    if (picked >= 0) {
        showOnly(in.camera, static_cast<size_t>(picked));
        awlui::CloseMenu();
    }
    awlui::EndPanelPopup();
}

float PlanView::drawJob(const Inputs& in, size_t index, bool manyJobs, ImVec2 at, bool measure) {
    const float s = awlui::Scale(), height = kChip * s;
    const SheetJob& job = sheet_->jobs()[index];
    const bool whoever = !job.job->whoever.empty();
    const auto assigned = plan_->assigned.find(job.job->id);
    // One person has a face, a group or several people a name
    std::optional<size_t> one;
    if (assigned != plan_->assigned.end() && assigned->second.size() == 1 && job.people.size() == 1 &&
        plan_->players[job.people.front()].id == assigned->second.front()) {
        one = job.people.front();
    }
    const bool nobody = job.people.empty() && job.enemy.empty(), typed = job.job->does != fight_plan::Does::Other;
    std::string who = nobody ? std::string(L("planner.nobody_yet")) : !job.enemy.empty() ? job.enemy : one ? plan_->players[*one].name : sheet_->titleOf(assigned->second);
    if (whoever && !nobody) who = LF("planner.eg_fmt", who.c_str());
    const std::string number = job.number > 0 ? std::to_string(job.number) : std::string();
    const std::string& name = job.job->name;
    const bool named = manyJobs && !name.empty() && !typed;

    const float whoW = (std::min)(awlui::TextWidth(TextRole::Body, who.c_str()), kLongestName * s);
    const float numberW = number.empty() ? 0.0f : awlui::TextWidth(TextRole::Number, number.c_str()) + 9.0f * s;
    const float jobW = named ? awlui::TextWidth(TextRole::Body, name.c_str()) + 7.0f * s : 0.0f;
    const float faceW = one ? 26.0f * s : 0.0f;
    const bool plain = !one && number.empty();
    const float width = (plain || named ? 11.0f : 6.0f) * s + numberW + jobW + faceW + whoW + (job.twoPlaces || job.tooSoon ? 14.0f : 0.0f) * s + 11.0f * s;
    if (measure) return width;

    const ImVec2 max(at.x + width, at.y + height);
    awlui::MoveTo(at);
    if (awlui::HitArea("##job", ImVec2(width, height))) {
        if (const fight_plan::Cast* cast = fight_plan::castCalled(*plan_, job.job->cast)) {
            // When they are to be there; without a spot yet, when they would have to
            const auto frame = std::ranges::find(plan_->moves, Names{job.job->id}, &fight_plan::Move::who);
            const double due = frame != plan_->moves.end() ? fight_plan::secondsOf(*plan_, frame->at)
                               : typed                     ? fight_plan::secondsOf(*plan_, fight_plan::dueFor(*plan_, *job.job))
                                                           : fight_plan::secondsOf(*plan_, cast->at) + cast->seconds;
            if (typed ? std::abs(due - t_) > 1 : !sheet_->jobOn(index, t_)) goTo(in.playback, due);
        }
        jobMenu_ = {job.job->id, at, max, true};
        std::snprintf(jobName_, sizeof(jobName_), "%s", name.c_str());
        jobNameWas_ = jobName_;
    }
    const bool hovered = awlui::LastItemHovered();
    if (whoever || nobody) {
        ImVec4 edge = nobody ? T::TextMuted : T::Accent;
        edge.w = hovered ? 1.0f : 0.65f;
        drawDashedPill(awlui::DrawList(), ImVec2(at.x + 0.5f, at.y + 0.5f), ImVec2(max.x - 0.5f, max.y - 0.5f), edge, 1.0f * s);
    } else {
        awlui::FillRect(at, max, T::Surface3, height * 0.5f);
        if (hovered) awlui::StrokeRect(at, max, T::BorderStrong, height * 0.5f);
    }
    float x = at.x + (plain || named ? 11.0f : 6.0f) * s;
    if (!number.empty()) {
        textIn(ImVec2(x + 3.0f * s, at.y), height, TextRole::Number, number.c_str(), T::Accent);
        x += numberW;
    }
    if (named) {
        textIn(ImVec2(x, at.y), height, TextRole::Body, name.c_str(), T::TextMuted);
        x += jobW;
    }
    if (one) {
        drawPlayer(awlui::DrawList(), ImVec2(x + 10.0f * s, at.y + height * 0.5f), 9.5f * s, plan_->players[*one].spec);
        x += faceW;
    }
    textIn(ImVec2(x, at.y), height, TextRole::Body, who.c_str(), nobody ? T::TextMuted : T::TextPrimary, whoW + 1.0f);
    if (job.twoPlaces || job.tooSoon) awlui::DrawList()->AddCircleFilled(ImVec2(x + whoW + 9.0f * s, at.y + height * 0.5f), 4.0f * s, awlui::ToU32(T::Accent));
    if (hovered) {
        if (job.twoPlaces) awlui::ShowTooltip(LF("planner.also_has_fmt", plan_->players[job.clashPlayer].name.c_str(), sheet_->titleOf({plan_->jobs[job.clashJob].id}).c_str()).c_str());
        else if (job.tooSoon) awlui::ShowTooltip(LF("planner.too_soon_fmt", plan_->players[job.tiredPlayer].name.c_str(), sheet_->titleOf({plan_->jobs[*job.tooSoon].id}).c_str()).c_str());
        else {
            std::string says = !job.job->instead.empty() ? LF("planner.stand_ins_fmt", sheet_->titleOf(job.job->instead).c_str()) : whoever ? LF("planner.whoever_tip_fmt", sheet_->titleOf(job.job->whoever).c_str()) : std::string();
            if (typed && !job.placed) says += (says.empty() ? "" : "\n") + std::string(L("planner.no_spot_tip"));
            if (!says.empty()) awlui::ShowTooltip(says.c_str());
        }
    }
    return width;
}

// Who gets a job
void PlanView::drawJobMenu(const Inputs& in) {
    if (jobMenu_.asked) awlui::OpenMenu("##jobmenu");
    jobMenu_.asked = false;
    if (!awlui::MenuOpen("##jobmenu")) return;
    const float s = awlui::Scale(), width = 372.0f * s, padding = 12.0f * s, room = width - 2 * padding;
    if (!awlui::BeginPanelPopup("##jobmenu", jobMenu_.min, jobMenu_.max, width, padding, awlui::DisplaySize().y * 0.62f, awlui::MenuAlign::Left)) return;
    const auto it = std::ranges::find(plan_->jobs, jobMenu_.job, &fight_plan::Job::id);
    if (it == plan_->jobs.end()) {
        awlui::CloseMenu();
        awlui::EndPanelPopup();
        return;
    }
    const size_t index = static_cast<size_t>(it - plan_->jobs.begin());
    const fight_plan::Job& job = *it;
    const std::string id = job.id;
    const bool whoever = !job.whoever.empty();
    const auto assigned = plan_->assigned.find(id);
    const Names has = whoever || assigned == plan_->assigned.end() ? Names{} : assigned->second;
    const auto give = [&](Names who) {
        if (change(Did::Jobs, [&](fight_plan::FightPlan& plan) { fight_plan::giveJob(plan, id, who); })) awlui::CloseMenu();
    };
    const auto caption = [&](const char* text) {
        awlui::Gap(8.0f * s);
        awlui::SectionCaption(text, nullptr, T::TextMuted, room);
        awlui::Gap(6.0f * s);
    };
    // Chips for some names; what was clicked
    const auto chips = [&](const char* name, const std::vector<std::string>& says, const std::vector<ImVec4>& colours) {
        std::vector<const char*> texts;
        for (const std::string& text : says) texts.push_back(text.c_str());
        return awlui::NameChips(name, texts.data(), colours.empty() ? nullptr : colours.data(), static_cast<int>(texts.size()), room);
    };

    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    awlui::Paragraph(TextRole::Subheading, sheet_->titleOf({id}).c_str(), room, awlui::LineHeight(TextRole::Subheading) + 2.0f * s);

    // What it is. The boss and an add stay what they are
    using fight_plan::Does;
    const bool enemys = job.does == Does::Boss || job.does == Does::Add || job.does == Does::Knock || job.does == Does::Kick, everyones = job.does == Does::Everyone;
    if (!enemys) {
        const Does kinds[] = {Does::Debuff, Does::Bait, Does::Soak, Does::Linked, Does::Everyone};
        const char* labels[] = {kindLabel(kinds[0]), kindLabel(kinds[1]), kindLabel(kinds[2]), kindLabel(kinds[3]), kindLabel(kinds[4])};
        constexpr int kKinds = 5;
        const auto now = std::ranges::find(kinds, job.does);
        int chosen = now == std::end(kinds) ? -1 : static_cast<int>(now - kinds);
        const auto become = [&](Does does) {
            change(Did::Jobs, [&](fight_plan::FightPlan& plan) { fight_plan::setDoes(plan, *sheet_, id, does); });
        };
        caption(L("planner.kind"));
        if (awlui::SegmentedChoiceWidth(labels, kKinds) <= room) {
            if (awlui::SegmentedChoice("##kind", labels, kKinds, &chosen)) become(kinds[chosen]);
        } else {
            for (int i = 0; i < kKinds; ++i) {
                if (awlui::MenuItem({.label = labels[i], .checked = i == chosen, .keepOpen = true}) && i != chosen) become(kinds[i]);
            }
        }
        awlui::Gap(4.0f * s);
    }
    if (!enemys && !everyones) {
        caption(L("planner.always_same"));
        std::vector<std::string> free, busy;
        std::vector<ImVec4> freeColours, busyColours;
        std::vector<size_t> freeWho, busyWho;
        for (size_t p = 0; p < plan_->players.size(); ++p) {
            const fight_plan::Player& player = plan_->players[p];
            const bool other = !sheet_->alsoHas(p, index).empty();
            (other ? busy : free).push_back(player.name);
            (other ? busyColours : freeColours).push_back(nameColour(player.spec));
            (other ? busyWho : freeWho).push_back(p);
        }
        if (const int clicked = chips("##free", free, freeColours); clicked >= 0) give({plan_->players[freeWho[static_cast<size_t>(clicked)]].id});
        if (!busy.empty()) {
            awlui::Gap(8.0f * s);
            awlui::Paragraph(TextRole::Caption, L("planner.busy_then"), room, awlui::LineHeight(TextRole::Caption) + 5.0f * s, T::Warn);
            if (const int clicked = chips("##busy", busy, busyColours); clicked >= 0) give({plan_->players[busyWho[static_cast<size_t>(clicked)]].id});
        }
        // Several people for one job: a group
        Names groups{"tanks", "healers", "melee", "ranged"};
        for (const std::string& name : fight_plan::groupsOf(*plan_)) groups.push_back(name);
        std::vector<std::string> titles;
        for (const std::string& name : groups) titles.push_back(sheet_->groupName(name));
        awlui::Gap(8.0f * s);
        if (const int clicked = chips("##groups", titles, {}); clicked >= 0) give({groups[static_cast<size_t>(clicked)]});

        // For when the boss gives one of them something else to do
        if (fight_plan::hasStandIns(job) && !has.empty()) {
            const Names doing = fight_plan::membersOf(*plan_, has, fight_plan::secondsOf(*plan_, fight_plan::dueFor(*plan_, job)));
            std::vector<std::string> says, ids = job.instead;
            std::vector<ImVec4> colours;
            for (const size_t p : freeWho) {
                const std::string& one = plan_->players[p].id;
                if (!std::ranges::contains(ids, one) && !std::ranges::contains(doing, one)) ids.push_back(one);
            }
            for (size_t i = 0; i < ids.size(); ++i) {
                const fight_plan::Player* player = fight_plan::playerCalled(*plan_, ids[i]);
                const std::string name = player ? player->name : sheet_->groupName(ids[i]);
                says.push_back(i < job.instead.size() ? std::to_string(i + 1) + "  " + name : name);
                colours.push_back(i < job.instead.size() ? T::Accent : player ? nameColour(player->spec) : T::TextPrimary);
            }
            caption(L("planner.stand_ins"));
            awlui::Paragraph(TextRole::Caption, L("planner.stand_ins_say"), room, awlui::LineHeight(TextRole::Caption) + 5.0f * s, T::TextSecondary);
            if (const int clicked = chips("##instead", says, colours); clicked >= 0) {
                change(Did::Jobs, [&, who = ids[static_cast<size_t>(clicked)]](fight_plan::FightPlan& plan) { fight_plan::standIn(plan, id, who); });
            }
        }
        // Whoever is picked on the map
        const Names picked = picked_.kind == Picked::Kind::People && fight_plan::assignment(*plan_, picked_.who).empty() ? pickedIds() : Names{};
        if (picked.size() > 1 && std::ranges::all_of(picked, [&](const std::string& one) { return fight_plan::playerCalled(*plan_, one) != nullptr; })) {
            if (awlui::MenuItem(LF("planner.give_picked_fmt", static_cast<int>(picked.size())).c_str())) give(picked_.who);
        }

        caption(L("planner.whoever_gets_it"));
        poolRows(whoever ? &job.whoever : nullptr, [&](const Names& pool) {
            if (change(Did::Jobs, [&](fight_plan::FightPlan& plan) { fight_plan::giveToWhoever(plan, id, pool); })) awlui::CloseMenu();
        });
        if (whoever && awlui::MenuItem({.label = L("planner.show_another"), .keepOpen = true})) {
            change(Did::Jobs, [&](fight_plan::FightPlan& plan) { fight_plan::showWithAnother(plan, id); });
        }

        awlui::MenuSeparator();
        if (awlui::MenuRadio(L("planner.nobody_yet_choice"), !whoever && has.empty())) give({});
        if (awlui::MenuItem(L("planner.click_them"))) {
            aim_ = Aim::Job;
            aimAt_ = id;
            awlui::CloseMenu();
        }
        }
        if (awlui::MenuItem(L("planner.pick_job"))) {
            pick(Picked::people({id}));
            awlui::CloseMenu();
    }
    awlui::MenuSeparator();
    if (job.does != Does::Boss && !everyones) {
        awlui::Gap(4.0f * s);
        const bool entered = awlui::InlineField("##jobname", jobName_, sizeof(jobName_), L("planner.job_name_hint"), room);
        // As it was shown, which may not be the name it has
        if (const std::string name = jobName_; name != jobNameWas_) {
            jobNameWas_ = name;
            change(Did::Rename, [&](fight_plan::FightPlan& plan) {
                // Those of a kind are called the same each time
                if (job.does != Does::Other) fight_plan::renameAlike(plan, *sheet_, id, name);
                else std::ranges::find(plan.jobs, id, &fight_plan::Job::id)->name = name;
            }, "jobname");
        }
        if (entered) awlui::CloseMenu();
        awlui::Gap(6.0f * s);
    }
    if (awlui::MenuItem(L("planner.remove_job"), nullptr, true, nullptr, awlui::MenuItemStyle::Danger)) {
        change(Did::Jobs, [&](fight_plan::FightPlan& plan) { fight_plan::removeJob(plan, id); });
        awlui::CloseMenu();
    }
    awlui::PopSpacing();
    static_cast<void>(in);
    awlui::EndPanelPopup();
}

}  // namespace planner
