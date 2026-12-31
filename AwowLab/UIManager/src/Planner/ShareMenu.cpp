#include "Planner/ShareMenu.h"
#include "Planner/PageFiles.h"
#include "Planner/PlanMarks.h"
#include "AbilityPreview/CreatureLooks.h"
#include "AwlUI/Components.h"
#include "AwlUI/Fields.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Widgets.h"
#include "Core/BrowserHelper.h"
#include "Core/FileDialog.h"
#include "Core/LocalizationManager.h"
#include "Core/Plan/PlanFile.h"
#include "Core/Plan/PlanReminders.h"
#include "Core/Plan/PlanSheet.h"
#include "Core/UnifiedSettings.h"
#include "Core/Utils/FileNameUtils.h"

#include <algorithm>
#include <cstdlib>
#include <string>
#include <vector>

using awlui::TextRole;

namespace planner {

namespace {

namespace T = awlui::theme;

constexpr float kShareWidth = 400.0f;
constexpr size_t kMostTexts = 14;
constexpr const char* kAddonPage = "https://github.com/Wobblucy/AWowlab_Addon";

// What somebody wrote into the plan themselves, each once. Casts are named by the game.
std::vector<std::string> writtenIn(const fight_plan::FightPlan& plan) {
    std::vector<std::string> texts;
    const auto add = [&](const std::string& text) {
        if (!text.empty() && text != plan.encounterName && !std::ranges::contains(texts, text)) texts.push_back(text);
    };
    add(plan.name);
    for (const auto& [name, who] : plan.groups) add(name);
    for (const fight_plan::FightStage& stage : plan.stages) {
        for (const auto& [name, who] : stage.groups) add(name);
    }
    for (const fight_plan::Job& job : plan.jobs) add(job.name);
    for (const fight_plan::Cast& cast : plan.casts) {
        if (cast.spell == 0) add(cast.name);
        add(cast.note);
    }
    for (const fight_plan::Move& move : plan.moves) add(move.note);
    return texts;
}

}  // namespace

std::optional<fight_plan::GameLook> gameLook(uint32_t npc, uint32_t body) {
    const auto look = ability_preview::serverScales().look(npc, body);
    if (look) return fight_plan::GameLook{look->display, look->height};
    return body ? std::optional(fight_plan::GameLook{body, 0}) : std::nullopt;
}

NamesShown namesShown() { return static_cast<NamesShown>(std::clamp(SettingsCache::instance().get().plannerNames, 0, 2)); }

void showNamesAs(NamesShown how) {
    if (namesShown() == how) return;
    SettingsCache::instance().get().plannerNames = static_cast<int>(how);
    SettingsCache::instance().markDirty();
}

void addonButton() {
    if (awlui::Button(L("planner.addon_get"), awlui::ButtonVariant::Ghost)) BrowserHelper::openUrl(kAddonPage);
    awlui::ItemTooltip(L("planner.addon_get_tip"));
}

void ShareMenu::save(const fight_plan::FightPlan& plan, const fight_plan::NameBook& names, const SpellIconLoader* icons, bool page) {
    std::string title = plan.name.empty() ? plan.encounterName : plan.name;
    if (page && stage_) title += ", " + plan.stages[*stage_].name;
    std::filesystem::path called = fight_plan::planFileFor({}, real_ ? title : names.clean(title)).filename();
    if (page) called.replace_extension(".html");
    const std::string suggested = awow::files::utf8FromPath(called);
    const auto ask = [&] {
#if AWOWLAB_UI_CAPTURE
        if (const char* here = std::getenv("AWOWLAB_SAVE_PAGE")) return std::string(here);      // nobody is there to choose
#endif
        return page ? FileDialog::savePageFile(L("planner.page_title"), suggested) : FileDialog::savePlanFile(L("planner.share_title"), suggested);
    };
    const std::string chosen = ask();
    if (chosen.empty()) return;
    const std::filesystem::path file = awow::files::pathFromUtf8(chosen);
    // Both are made of the same copy, so a page can't have a name in it that the file wouldn't
    std::string text = names.shared(plan, real_ != 0);
    if (page) {
        const auto copy = fight_plan::readPlan(text);
        text = copy ? pageOf(*copy, icons, stage_) : std::string();
    }
    failed_ = text.empty() || !fight_plan::writeWhole(file, text);
    savedPage_ = page;
    saved_ = failed_ ? std::nullopt : std::optional(file);
}

bool ShareMenu::draw(const fight_plan::FightPlan& plan, const fight_plan::NameBook& names, const SpellIconLoader* icons, ImVec2 buttonMin, ImVec2 buttonMax) {
    if (std::exchange(asked_, false)) {
        // Real names are asked for each time
        real_ = 0;
        stage_.reset();
        saved_.reset();
        failed_ = false;
        forGame_ = ForGame::No;
        reminders_ = {};
        awlui::OpenMenu("##share");
    }
    if (!awlui::MenuOpen("##share")) return false;
    const float s = awlui::Scale(), width = kShareWidth * s, padding = 14.0f * s;
    if (!awlui::BeginPanelPopup("##share", buttonMin, buttonMax, width, padding, awlui::DisplaySize().y * 0.85f)) return false;
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    const float room = awlui::Available().x, line = awlui::LineHeight(TextRole::Body) + 4.0f * s, little = awlui::LineHeight(TextRole::Secondary) + 4.0f * s;
    awlui::Paragraph(TextRole::Subheading, L("planner.share_title"), room, awlui::LineHeight(TextRole::Subheading) + 4.0f * s);
    awlui::Gap(4.0f * s);
    awlui::Paragraph(TextRole::Body, L("planner.share_hint"), room, line, T::TextSecondary);
    awlui::Gap(12.0f * s);
    const char* const choices[] = {L("planner.share_without"), L("planner.share_with")};
    if (awlui::SegmentedChoiceWidth(choices, 2) <= room) {
        if (awlui::SegmentedChoice("##names", choices, 2, &real_)) saved_.reset();
    } else {
        for (int i = 0; i < 2; ++i) {
            if (awlui::MenuItem({.label = choices[i], .checked = real_ == i, .keepOpen = true})) real_ = i, saved_.reset();
        }
    }
    awlui::Gap(12.0f * s);
    if (real_) {
        awlui::Paragraph(TextRole::Secondary, L("planner.share_with_hint"), room, little, T::Warn);
    } else {
        awlui::Paragraph(TextRole::Secondary, L("planner.share_without_hint"), room, little, T::TextSecondary);
        const std::vector<std::string> texts = writtenIn(fight_plan::readPlan(names.shared(plan, false)).value_or(fight_plan::FightPlan{}));
        if (!texts.empty()) {
            std::string all;
            for (size_t i = 0; i < (std::min)(texts.size(), kMostTexts); ++i) all += (i ? ", " : "") + texts[i];
            if (texts.size() > kMostTexts) all += ", \xE2\x80\xA6";
            awlui::Gap(10.0f * s);
            awlui::SectionCaption(L("planner.share_texts"), nullptr, T::TextMuted, room);
            awlui::Gap(5.0f * s);
            awlui::Paragraph(TextRole::Secondary, all.c_str(), room, little, T::TextPrimary);
        }
    }
    awlui::Gap(14.0f * s);
    if (stage_ && *stage_ >= plan.stages.size()) stage_.reset();
    if (plan.stages.size() > 1) {
        if (awlui::Button(stage_ ? plan.stages[*stage_].name.c_str() : L("planner.page_all"), awlui::ButtonVariant::Secondary, awlui::ButtonSize::Md, ImVec2(0, 0), nullptr, true)) awlui::OpenMenu("##pagestage");
        awlui::ItemTooltip(L("planner.page_stage_tip"));
        if (awlui::BeginMenuPopup("##pagestage")) {
            const auto row = [&](const char* name, const char* figure, std::optional<size_t> stage) {
                if (awlui::MenuItem({.label = name, .figure = figure, .checked = stage_ == stage})) stage_ = stage, saved_.reset();
            };
            row(L("planner.page_all"), nullptr, std::nullopt);
            for (size_t i = 0; i < plan.stages.size(); ++i) {
                awlui::PushId(static_cast<int>(i));
                row(plan.stages[i].name.c_str(), clockOf(i == 0 ? 0 : fight_plan::secondsOf(plan, plan.stages[i].at)).c_str(), i);
                awlui::PopId();
            }
            awlui::EndMenuPopup();
        }
        awlui::Gap(8.0f * s);
    }
    if (awlui::Button(L("planner.page_save"), saved_ ? awlui::ButtonVariant::Secondary : awlui::ButtonVariant::Primary)) save(plan, names, icons, true);
    awlui::ItemTooltip(L("planner.page_tip"));
    awlui::SameLineGap(8.0f * s);
    if (awlui::Button(L("planner.share_save"), awlui::ButtonVariant::Secondary)) save(plan, names, icons, false);
    awlui::ItemTooltip(L("planner.share_save_tip"));
    if (saved_) {
        awlui::Gap(10.0f * s);
        if (awlui::Button(L("common.show_in_folder"), awlui::ButtonVariant::Ghost)) BrowserHelper::showInFolder(awow::files::utf8FromPath(*saved_));
        if (savedPage_) {
            awlui::SameLineGap(8.0f * s);
            if (awlui::Button(L("planner.page_open"), awlui::ButtonVariant::Ghost)) BrowserHelper::openFile(awow::files::utf8FromPath(*saved_));
        }
        awlui::Gap(10.0f * s);
        awlui::Paragraph(TextRole::Secondary, LF("planner.share_saved_fmt", awow::files::utf8FromPath(saved_->filename()).c_str()).c_str(), room, little);
    } else if (failed_) {
        awlui::Gap(10.0f * s);
        awlui::Paragraph(TextRole::Secondary, L("plan.cant_save"), room, little, T::Danger);
    }
    awlui::Gap(18.0f * s);
    awlui::SectionCaption(L("planner.game_title"), nullptr, T::TextMuted, room);
    awlui::Gap(5.0f * s);
    awlui::Paragraph(TextRole::Secondary, L("planner.game_hint"), room, little, T::TextSecondary);
    awlui::Gap(10.0f * s);
    if (awlui::Button(L("planner.game_copy"), awlui::ButtonVariant::Secondary)) {
        const fight_plan::PlannedFight fight = fight_plan::playPlan(plan);
        const auto text = fight_plan::planForGame(plan, fight_plan::PlanSheet(plan, fight), gameLook);
        if (text) awlui::SetClipboard(text->c_str());
        forGame_ = text ? ForGame::Copied : ForGame::TooLong;
    }
    awlui::SameLineGap(8.0f * s);
    addonButton();
    if (forGame_ != ForGame::No) {
        const bool copied = forGame_ == ForGame::Copied;
        awlui::Gap(10.0f * s);
        awlui::Paragraph(TextRole::Secondary, L(copied ? "planner.game_copied" : "planner.game_too_long"), room, little, copied ? T::TextPrimary : T::Danger);
    }
    awlui::Gap(18.0f * s);
    awlui::SectionCaption(L("planner.reminders_title"), nullptr, T::TextMuted, room);
    awlui::Gap(5.0f * s);
    awlui::Paragraph(TextRole::Secondary, L("planner.reminders_hint"), room, little, T::TextSecondary);
    awlui::Gap(10.0f * s);
    if (awlui::Button(L("planner.reminders_copy"), awlui::ButtonVariant::Secondary)) {
        const fight_plan::PlannedFight fight = fight_plan::playPlan(plan);
        const fight_plan::Reminders note = fight_plan::remindersFor(plan, fight_plan::PlanSheet(plan, fight));
        if (note.lines > 0) awlui::SetClipboard(note.text.c_str());
        reminders_ = {true, note.lines, note.nameless};
    }
    if (reminders_.copied) {
        awlui::Gap(10.0f * s);
        awlui::Paragraph(TextRole::Secondary, reminders_.lines > 0 ? LF("planner.reminders_copied_fmt", reminders_.lines).c_str() : L("planner.reminders_none"), room, little, reminders_.lines > 0 ? T::TextPrimary : T::Warn);
        if (reminders_.nameless > 0) {
            awlui::Gap(4.0f * s);
            awlui::Paragraph(TextRole::Secondary, LF("planner.reminders_nameless_fmt", reminders_.nameless).c_str(), room, little, T::Warn);
        }
    }
    awlui::Gap(18.0f * s);
    awlui::SectionCaption(L("planner.take_caption"), nullptr, T::TextMuted, room);
    awlui::Gap(5.0f * s);
    awlui::Paragraph(TextRole::Secondary, L("planner.take_about"), room, little, T::TextSecondary);
    awlui::Gap(10.0f * s);
    const bool take = awlui::Button(L("planner.take_open"), awlui::ButtonVariant::Secondary);
    if (take) awlui::CloseMenu();
    awlui::PopSpacing();
    awlui::EndPanelPopup();
    return take;
}

}  // namespace planner
