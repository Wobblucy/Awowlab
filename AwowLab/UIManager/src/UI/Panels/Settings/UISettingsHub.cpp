#include "UI/Panels/Settings/UISettingsHub.h"

#include "AwlUI/Components.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Text.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Widgets.h"
#include "Core/LocalizationManager.h"
#include "Core/ReplayLayout.h"

#include <algorithm>
#include <string>

namespace {

namespace T = awlui::theme;
using awlui::TextRole;

constexpr float kPadding = 12.0f;
constexpr float kScrollRoom = 18.0f;   // the scrollbar and the gap the rows keep from it

}  // namespace

UISettingsHub::UISettingsHub() = default;
UISettingsHub::~UISettingsHub() = default;

void UISettingsHub::render() {
    if (!visible_) {
        if (tab_ == settings_ui::Tab::Backup) settings_ui::leaveBackup();
        asking_ = false;
        return;
    }

    auto& layout = replay::ReplayLayout::instance();
    const awlui::ToolWindowFrame frame = layout.beginPanel("settings", L("common.settings"), &visible_);
    if (!frame.shown) {
        layout.endPanel();
        return;
    }
    const float s = awlui::Scale();
    const float pad = kPadding * s;
    const float width = std::max(frame.max.x - frame.min.x - pad * 2.0f, 1.0f);
    const bool free = layout.mode() == replay::LayoutMode::Free;

    settings_ui::Context context;
    if (fill_) fill_(context);

    // Ctrl+Tab and Ctrl+Shift+Tab walk the tabs
    const settings_ui::Tab before = tab_;
    if (awlui::WindowFocused() && awlui::CtrlHeld() && awlui::KeyPressed(ImGuiKey_Tab)) {
        const int step = awlui::ShiftHeld() ? 2 : 1;
        tab_ = static_cast<settings_ui::Tab>((static_cast<int>(tab_) + step) % 3);
    }

    // The head: the tabs, and at the right how many rows differ and the way back
    awlui::MoveTo(ImVec2(frame.min.x + pad, frame.min.y + pad));
    const char* labels[3] = {L("settings.tab_display"), L("common.nameplates"), L("common.backup")};
    int active = static_cast<int>(tab_);
    if (awlui::CountTabs("##settings_tabs", labels, nullptr, 3, &active, nullptr, width)) {
        tab_ = static_cast<settings_ui::Tab>(active);
    }
    if (tab_ != before) {
        asking_ = false;
        if (before == settings_ui::Tab::Backup) settings_ui::leaveBackup();
    }
    const float headTop = frame.min.y + pad;
    const float headH = awlui::CountTabsHeight();
    const int changed = tab_ == settings_ui::Tab::Backup ? 0 : settings_ui::changedCount(context, tab_);
    if (tab_ != settings_ui::Tab::Backup) {
        const char* useDefaults = L("common.use_the_defaults");
        const float linkW =
            awlui::ButtonWidth(useDefaults, awlui::ButtonSize::Md, false, false, awlui::ButtonVariant::Link);
        const float right = frame.min.x + pad + width;
        const float midY = headTop + headH * 0.5f;
        awlui::MoveTo(ImVec2(right - linkW, midY - awlui::LineHeight(TextRole::Body) * 0.5f));
        awlui::BeginDisabled(changed == 0);
        if (awlui::Button(useDefaults, awlui::ButtonVariant::Link)) asking_ = true;
        awlui::EndDisabled();
        if (changed == 0) awlui::ItemTooltip(L("settings.use_defaults_none_tip"));
        if (changed > 0) {
            const std::string count = LF("settings.changed_fmt", changed);
            const float countW = awlui::TextWidth(TextRole::Caption, count.c_str());
            awlui::TextAt(ImVec2(right - linkW - 14.0f * s - countW, midY - awlui::LineHeight(TextRole::Caption) * 0.5f),
                          TextRole::Caption, count.c_str(), 0.0f, T::TextMuted);
        }
    }
    if (changed == 0) asking_ = false;

    float bodyTop = headTop + headH + 12.0f * s;
    if (asking_) {
        const std::string question = LF("settings.reset_q_fmt", changed);
        awlui::MoveTo(ImVec2(frame.min.x + pad, headTop + headH + 8.0f * s));
        const awlui::ConfirmResult answer = awlui::InlineConfirm("##reset_tab", question.c_str(),
                                                                 L("common.use_the_defaults"), L("btn.keep"), width, 0.0f);
        if (answer == awlui::ConfirmResult::Confirmed) {
            settings_ui::resetTab(context, tab_);
            asking_ = false;
        } else if (answer == awlui::ConfirmResult::Cancelled) {
            asking_ = false;
        }
        bodyTop = awlui::Cursor().y + 8.0f * s;
    }

    // The body scrolls under the head
    awlui::MoveTo(ImVec2(frame.min.x + pad, bodyTop));
    const ImVec2 area(frame.max.x - frame.min.x - pad, std::max(frame.max.y - bodyTop, 1.0f));
    awlui::BeginArea("##settings_body", area, ImVec2(0.0f, 0.0f), true);
    const float rowsW = std::max(width - kScrollRoom * s + pad, 1.0f);
    switch (tab_) {
        case settings_ui::Tab::Display:
            if (settings_ui::displayRows(context, free, rowsW)) layout.setMode(replay::LayoutMode::Free);
            break;
        case settings_ui::Tab::Nameplates:
            settings_ui::nameplateRows(context, free, rowsW);
            break;
        case settings_ui::Tab::Backup:
            settings_ui::backupRows(rowsW, settings_ui::BackupPlace::Replay);
            break;
    }
    awlui::Gap(pad);
    awlui::EndArea();
    layout.endPanel();
}
