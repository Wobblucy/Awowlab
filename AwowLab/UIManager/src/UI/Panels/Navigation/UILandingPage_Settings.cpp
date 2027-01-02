// The start page, the settings page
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

void UILandingPage::setLanguage(int index) {
    const Locale locale = static_cast<Locale>(index);
    LocalizationManager::instance().setLocale(locale);
    if (locale == Locale::zh_CN) warcraftlogs::site::useChina();
    SpellNameDatabase::instance().setSpellNameLocale(locale);
    auto& cache = SettingsCache::instance();
    cache.get().locale = LocalizationManager::getLocaleCode(locale);
    cache.get().spellNamesDeclined.clear();
    cache.markDirty();
}

void UILandingPage::openSettings() {
    view_ = HomeView::Settings;
    pick_ = PickPurpose::None;
    // What the folder rows say, read once as the view opens
    setup_ = probeSetup(awow::combatLogsFolder());
}

void UILandingPage::renderSettings(const Layout& layout) {
    const float s = layout.scale;
    const ImVec2 o = layout.origin;
    const float left = o.x + layout.listLeft;
    const float right = o.x + layout.listRight;
    const float top = o.y + layout.contentTop + 12.0f * s;

    const float barH = 36.0f * s;
    // Esc is the footer's: taken here too, the one press would also quit
    if (awlui::ViewBar(L("common.home"), L("common.settings"), nullptr, ImVec2(left, top), right - left, barH)) {
        view_ = HomeView::List;
        return;
    }

    const float width = std::min(right - left, 820.0f * s);
    const float labelW = 168.0f * s;
    const float rowH = (layout.width / s < 1300.0f ? 36.0f : 40.0f) * s;
    const float controlH = T::ControlHeight * s;
    const float areaTop = top + barH + 20.0f * s;
    awlui::MoveTo(ImVec2(left, areaTop));
    awlui::BeginArea("##Settings", ImVec2(right - left, std::max(o.y + layout.bottom - areaTop, 1.0f)), ImVec2(0, 0),
                     true);
    awlui::Text(TextRole::Secondary, "%s", L("settings.lead"));
    awlui::Gap(20.0f * s);

    // A value on a row, and muted text after it
    const auto value = [&](ImVec2 at, const char* text, const char* after, ImVec4 colour) {
        const float y = at.y - awlui::LineHeight(TextRole::Body) * 0.5f;
        awlui::TextAt(ImVec2(at.x, y), TextRole::Body, text, 0.0f, colour);
        if (after && after[0]) {
            const float x = at.x + awlui::TextWidth(TextRole::Body, text) + 12.0f * s;
            awlui::TextAt(ImVec2(x, y), TextRole::Body, after, left + width - x, T::TextMuted);
        }
    };
    // A button at the row's right end
    const auto rowButton = [&](ImVec2 at, const char* label, awlui::ButtonVariant variant) {
        const ImVec2 back = awlui::Cursor();
        const float w = awlui::ButtonWidth(label, awlui::ButtonSize::Md, false, false, variant);
        awlui::MoveTo(ImVec2(left + width - w, at.y - controlH * 0.5f));
        const bool pressed = awlui::Button(label, variant);
        awlui::MoveTo(back);
        return pressed;
    };
    // A folder: the path, a second line under it, a state and Change
    const auto folderRow = [&](const char* label, const std::string& path, const std::string& detail,
                               ImVec4 detailColour, const char* state, ImVec4 stateColour, const char* button,
                               awlui::ButtonVariant variant) {
        const ImVec2 at = awlui::FormRow(label, labelW, width, rowH + 16.0f * s);
        const float buttonW = awlui::ButtonWidth(button, awlui::ButtonSize::Md, false, false, variant);
        const float stateW = state ? awlui::TextWidth(TextRole::Body, state) + 16.0f * s : 0.0f;
        const float valueW = width - labelW - buttonW - stateW - 16.0f * s;
        const float lineH = awlui::LineHeight(TextRole::Number);
        awlui::TextAt(ImVec2(at.x, at.y - lineH), TextRole::Number, path.c_str(), valueW, T::TextPrimary);
        awlui::TextAt(ImVec2(at.x, at.y + 2.0f * s), TextRole::NumberSmall, detail.c_str(), valueW, detailColour);
        if (state) {
            awlui::TextAt(ImVec2(left + width - buttonW - stateW, at.y - awlui::LineHeight(TextRole::Body) * 0.5f),
                          TextRole::Body, state, 0.0f, stateColour);
        }
        return rowButton(at, button, variant);
    };

    // Combat logs
    awlui::FormSection(L("settings.sec_logs"), width);
    {
        const std::string path = std::filesystem::path(setup_.folder).make_preferred().string();
        std::string detail;
        ImVec4 detailColour = T::TextMuted;
        if (!setup_.folderFound) {
            detail = L("settings.logs_gone");
            detailColour = T::Warn;
        } else if (setup_.newestLog.empty()) {
            detail = L("settings.logs_empty");
        } else {
            detail = LF("settings.logs_newest", setup_.newestLog.filename().string().c_str(),
                        RecentFights::shortDate(setup_.newestModifiedMs).c_str(),
                        RecentFights::clockTime(setup_.newestModifiedMs).c_str());
        }
        const bool found = setup_.folderFound;
        if (folderRow(L("home.step_folder"), path, detail, detailColour,
                      L(found ? "home.state_found" : "home.state_not_found"), found ? T::Success : T::Warn,
                      L(found ? "home.change" : "home.choose_folder"),
                      found ? awlui::ButtonVariant::Ghost : awlui::ButtonVariant::Secondary)) {
            // Saved where the overlay keeps it, which is where
            // combatLogsFolder() looks first
            const std::string picked = FileDialog::selectLogsFolder(L("home.choose_folder"), path);
            if (!picked.empty()) {
                auto& cache = SettingsCache::instance();
                cache.get().overlayLogsFolder = picked;
                cache.markDirty();
                setup_ = probeSetup(awow::combatLogsFolder());
            }
        }
        const ImVec2 at = awlui::FormRow(L("settings.acl"), labelW, width, rowH);
        switch (setup_.advancedLogging) {
            case SetupProbe::Logging::On:
                value(at, L("settings.on"), L("settings.acl_on_detail"), T::Success);
                break;
            case SetupProbe::Logging::Off:
                value(at, L("settings.off"), L("settings.acl_off"), T::Warn);
                break;
            case SetupProbe::Logging::Unknown:
                if (setup_.newestLog.empty()) {
                    value(at, L("settings.acl_no_log"), nullptr, T::TextMuted);
                } else {
                    value(at, L("home.state_unknown"), L("settings.acl_where"), T::TextMuted);
                }
                break;
        }
    }

    // Display
    awlui::Gap(36.0f * s);
    awlui::FormSection(L("settings.sec_display"), width);
    {
        const ImVec2 at = awlui::FormRow(L("settings.text_size"), labelW, width, rowH);
        const ImVec2 back = awlui::Cursor();
        awlui::MoveTo(ImVec2(at.x, at.y - awlui::CountTabsHeight() * 0.5f));
        awlui::UiScaleTabs("##text_size");
        const char* reset = L("settings.text_size_reset");
        awlui::TextAt(ImVec2(left + width - awlui::TextWidth(TextRole::Muted, reset),
                             at.y - awlui::LineHeight(TextRole::Muted) * 0.5f),
                      TextRole::Muted, reset, 0.0f, T::TextMuted);
        awlui::MoveTo(back);

        const ImVec2 langAt = awlui::FormRow(L("settings.language"), labelW, width, rowH);
        const ImVec2 langBack = awlui::Cursor();
        const char* names[static_cast<int>(Locale::COUNT)];
        for (int i = 0; i < static_cast<int>(Locale::COUNT); ++i) {
            names[i] = LocalizationManager::getLocaleDisplayName(static_cast<Locale>(i));
        }
        int selected = static_cast<int>(LocalizationManager::instance().getLocale());
        awlui::MoveTo(ImVec2(langAt.x, langAt.y - controlH * 0.5f));
        if (awlui::Combo("##settings_language", &selected, names, static_cast<int>(Locale::COUNT),
                         awlui::icons::Globe)) {
            setLanguage(selected);
        }
        awlui::MoveTo(langBack);

        // Where the replay's panels go, the same choice as the replay's bar
        const ImVec2 layoutAt = awlui::FormRow(L("layout.label"), labelW, width, rowH);
        const ImVec2 layoutBack = awlui::Cursor();
        auto& replayLayout = replay::ReplayLayout::instance();
        const char* modes[2] = {L("layout.beginner"), L("layout.free")};
        int mode = replayLayout.mode() == replay::LayoutMode::Free ? 1 : 0;
        awlui::MoveTo(ImVec2(layoutAt.x, layoutAt.y - controlH * 0.5f));
        if (awlui::SegmentedChoice("##settings_layout", modes, 2, &mode)) {
            replayLayout.setMode(mode == 1 ? replay::LayoutMode::Free : replay::LayoutMode::Beginner);
        }
        const float modesW = awlui::SegmentedChoiceWidth(modes, 2);
        awlui::TextAt(ImVec2(layoutAt.x + modesW + 12.0f * s, layoutAt.y - awlui::LineHeight(TextRole::Body) * 0.5f),
                      TextRole::Body, L("layout.mode_tip"), left + width - layoutAt.x - modesW - 12.0f * s,
                      T::TextMuted);
        awlui::MoveTo(layoutBack);
    }

    // Files
    awlui::Gap(36.0f * s);
    awlui::FormSection(L("settings.sec_files"), width);
    {
        const std::string folder = toolsFolder();
        if (folderRow(L("settings.tool_files"), folder, L("settings.tool_files_detail"), T::TextMuted, nullptr,
                      T::TextMuted, L("home.change"), awlui::ButtonVariant::Ghost)) {
            const std::string picked = FileDialog::selectToolsFolder(L("tool.choose_folder"), folder);
            if (!picked.empty()) {
                auto& cache = SettingsCache::instance();
                cache.get().toolsFolder = picked;
                cache.markDirty();
            }
        }
    }

    // Backup: the replay's settings in one file, the same rows as the replay's Settings
    awlui::Gap(36.0f * s);
    awlui::FormSection(L("common.backup"), width);
    awlui::Gap(8.0f * s);
    awlui::Text(TextRole::Secondary, "%s", L("backup.home_lead"));
    awlui::Gap(12.0f * s);
    // Kept clear of the scrollbar when the page is narrower than the column
    settings_ui::backupRows(std::min(width, right - left - 16.0f * s), settings_ui::BackupPlace::Home);

    // WarcraftLogs
    awlui::Gap(36.0f * s);
    awlui::FormSection(L("common.warcraftlogs"), width);
    {
        const ImVec2 at = awlui::FormRow(L("settings.account"), labelW, width, rowH);
        if (reportStrip_->waiting()) {
            value(at, L("wcl.footer_waiting"), nullptr, T::TextMuted);
        } else if (reportStrip_->signedIn()) {
            value(at, L("common.signed_in"), nullptr, T::TextPrimary);
            if (rowButton(at, L("wcl.sign_out"), awlui::ButtonVariant::Ghost)) reportStrip_->signOut();
        } else {
            value(at, L("common.not_signed_in"), L("settings.account_needed"), T::TextMuted);
            if (rowButton(at, L("wcl.sign_in"), awlui::ButtonVariant::Secondary)) reportStrip_->signIn();
        }

        const ImVec2 askAt = awlui::FormRow(L("common.downloads"), labelW, width, rowH);
        const ImVec2 back = awlui::Cursor();
        auto& cache = SettingsCache::instance();
        bool ask = cache.get().wclAskBeforeSpending;
        awlui::MoveTo(ImVec2(askAt.x, askAt.y - awlui::LineHeight(TextRole::Body) * 0.5f));
        if (awlui::Toggle(L("settings.ask_points_detail"), &ask)) {
            cache.get().wclAskBeforeSpending = ask;
            cache.markDirty();
        }
        awlui::MoveTo(back);

        const int used = awow::wclPointUsage(static_cast<int64_t>(std::time(nullptr))).used;
        const ImVec2 pointsAt = awlui::FormRow(L("settings.points"), labelW, width, rowH);
        value(pointsAt, std::to_string(used).c_str(), L("settings.points_detail"), T::TextPrimary);
    }

    // About
    awlui::Gap(36.0f * s);
    awlui::FormSection(L("settings.sec_about"), width);
    value(awlui::FormRow(L("settings.version"), labelW, width, rowH), awow::VERSION, nullptr, T::TextPrimary);
#if AWOWLAB_ENABLE_UPDATER
    {
        const ImVec2 at = awlui::FormRow(L("settings.updates"), labelW, width, rowH);
        const ImVec2 back = awlui::Cursor();
        auto& cache = SettingsCache::instance();
        bool look = cache.get().lookForUpdates;
        awlui::MoveTo(ImVec2(at.x, at.y - awlui::LineHeight(TextRole::Body) * 0.5f));
        if (awlui::Toggle(L("settings.updates_detail"), &look)) {
            cache.get().lookForUpdates = look;
            cache.markDirty();
        }
        awlui::MoveTo(back);
    }
#endif
    awlui::Gap(16.0f * s);

    awlui::EndArea();
}
