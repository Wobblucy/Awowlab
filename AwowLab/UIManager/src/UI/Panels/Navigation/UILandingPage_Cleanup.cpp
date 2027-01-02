// The start page, clean-up: old logs and cached reports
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

namespace {
// The cleanup's choices of age, in days
constexpr int kCleanupDays[] = {30, 90, 180, 365};
constexpr int kCleanupDayCount = 4;
// Its kind tabs in order (All, Raid, Mythic+, Other), as cleanup::Kind
constexpr int kCleanupKindOfTab[] = {-1, static_cast<int>(cleanup::Kind::Raid),
                                     static_cast<int>(cleanup::Kind::MythicPlus),
                                     static_cast<int>(cleanup::Kind::Other)};
constexpr const char* kCleanupCacheDir = "wcl_cache";

int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch()).count();
}
}  // namespace

UILandingPage::~UILandingPage() {
    // Deleting files goes on without the page, and the app waits for it at exit
    static std::vector<std::future<cleanup::Result>> deleting;
    std::erase_if(deleting, [](const auto& job) { return job.wait_for(std::chrono::seconds(0)) == std::future_status::ready; });
    if (purgeJob_.valid()) deleting.push_back(std::move(purgeJob_));
}

void UILandingPage::startCleanupScan() {
    // Off the UI thread: it walks the whole cache folder and the logs
    std::vector<IndexedSource> sources = fightIndex_.sources();
    const std::filesystem::path logs = awow::combatLogsFolder();
    scanJob_ = runDetached([sources = std::move(sources), logs]() {
        return cleanup::scan(sources, kCleanupCacheDir, logs, nowMs());
    });
}

void UILandingPage::pollCleanup() {
    if (!scanStarted_) {
        scanStarted_ = true;
        startCleanupScan();
    }
    using namespace std::chrono_literals;
    if (scanJob_.valid() && scanJob_.wait_for(0s) == std::future_status::ready) {
        scan_ = scanJob_.get();
        scanned_ = true;
        updatePurgePreview();
    }
    if (purgeJob_.valid() && purgeJob_.wait_for(0s) == std::future_status::ready) {
        const cleanup::Result result = purgeJob_.get();
        for (const std::string& id : result.removed) fightIndex_.remove(id);
        fightIndex_.save();
        // Say what went, from separate strings
        std::string text;
        if (result.reports > 0) {
            text = LF("cleanup.done_reports", result.reports, cleanup::formatBytes(result.reportBytes).c_str());
        }
        if (result.logs > 0) {
            if (!text.empty()) text += " \xC2\xB7 ";
            text += LF("cleanup.done_logs", result.logs, cleanup::formatBytes(result.logBytes).c_str());
        }
        cleanupStatus_ = result.logsKept > 0 ? awlui::Status::Warning : awlui::Status::Success;
        if (result.logsKept > 0) {
            if (!text.empty()) text += " \xC2\xB7 ";
            text += LF("cleanup.partial", result.logsKept);
        }
        cleanupStatusText_ = text;
        cleanupOpen_ = false;
        purgePreview_.clear();
        rebuildRecent();
        startCleanupScan();
    }
    if (scanJob_.valid() || purgeJob_.valid()) awlui::KeepAnimating();
}

cleanup::Choice UILandingPage::cleanupChoice() const {
    cleanup::Choice choice;
    choice.kind = kCleanupKindOfTab[cleanupKind_];
    choice.reports = cleanupSource_ != 1;
    choice.logs = cleanupSource_ != 0;
    choice.days = kCleanupDays[cleanupDays_];
    return choice;
}

void UILandingPage::updatePurgePreview() {
    purgePreview_.clear();
    if (!scanned_) return;
    const cleanup::Choice choice = cleanupChoice();
    const int64_t now = nowMs();
    for (const cleanup::Entry& entry : scan_.entries) {
        if (cleanup::takes(entry, choice, now)) purgePreview_.insert(entry.id);
    }
}

void UILandingPage::removeDeadLogs() {
    std::vector<std::string> gone;
    for (const IndexedSource& source : fightIndex_.sources()) {
        std::error_code error;
        if (source.kind == IndexedSource::Kind::Log && !std::filesystem::exists(source.id, error)) {
            gone.push_back(source.id);
        }
    }
    for (const std::string& id : gone) fightIndex_.remove(id);
    fightIndex_.save();
    cleanupStatus_ = awlui::Status::Success;
    cleanupStatusText_ = LF("cleanup.dead_done", static_cast<int>(gone.size()));
    rebuildRecent();
    startCleanupScan();
}

void UILandingPage::toolsCleanup(float width) {
    const float s = awlui::Scale();
    std::string sizes = scanned_ ? LF("cleanup.sizes", cleanup::formatBytes(scan_.cacheBytes).c_str(),
                                      cleanup::formatBytes(scan_.logBytes).c_str())
                                 : std::string("\xE2\x80\xA6");
    awlui::SectionCaption(L("home.section_cleanup"), sizes.c_str(), T::TextMuted, width);

    // Index entries for logs that are gone: dropped at once, nothing is deleted
    char dead[16];
    std::snprintf(dead, sizeof(dead), "%d", scan_.deadLogs);
    const bool anyDead = scanned_ && scan_.deadLogs > 0;
    if (awlui::ActionRow("##dead_logs", L("cleanup.dead_logs"), width, anyDead,
                         scanned_ && !anyDead ? L("cleanup.dead_none") : nullptr, false, scanned_ ? dead : nullptr)) {
        removeDeadLogs();
    }

    // Old reports and logs, chosen in a panel that unfolds under the row
    if (awlui::ActionRow("##purge", L("cleanup.purge"), width, scanned_ && !purgeJob_.valid(), nullptr,
                         cleanupOpen_)) {
        cleanupOpen_ = !cleanupOpen_;
        updatePurgePreview();
        if (cleanupOpen_) scrollToPurge_ = true;
    }
    if (cleanupOpen_) purgePanel(width);

    if (!cleanupStatusText_.empty()) {
        awlui::Gap(4.0f * s);
        awlui::StatusNote(cleanupStatus_, cleanupStatusText_.c_str());
    }
}

void UILandingPage::purgePanel(float width) {
    const float s = awlui::Scale();
    const ImVec2 start = awlui::Cursor();
    bool changed = false;

    awlui::Gap(4.0f * s);
    // Which kind, in the list's own words
    const char* kinds[] = {L("home.tab_all"), L("common.raid"), L("common.mythic_plus"), L("home.filter_other")};
    changed |= awlui::CountTabs("##purge_kind", kinds, nullptr, 4, &cleanupKind_);
    // From where
    const char* sources[] = {L("common.warcraftlogs"), L("cleanup.src_logs"), L("cleanup.src_both")};
    changed |= awlui::CountTabs("##purge_source", sources, nullptr, 3, &cleanupSource_);
    awlui::Gap(4.0f * s);

    // How old
    std::string dayLabels[kCleanupDayCount];
    const char* days[kCleanupDayCount];
    for (int i = 0; i < kCleanupDayCount; ++i) {
        dayLabels[i] = LF("cleanup.days", kCleanupDays[i]);
        days[i] = dayLabels[i].c_str();
    }
    const ImVec2 ageRow = awlui::Cursor();
    const float rowH = T::ControlHeight * s;
    awlui::TextAt(ImVec2(ageRow.x, ageRow.y + (rowH - awlui::LineHeight(TextRole::Secondary)) * 0.5f),
                  TextRole::Secondary, L("cleanup.not_modified"));
    const float menuW = awlui::TextMenuWidth(days[cleanupDays_]);
    awlui::MoveTo(ImVec2(ageRow.x + width - menuW, ageRow.y));
    changed |= awlui::TextMenu("##purge_days", days[cleanupDays_], nullptr, &cleanupDays_, days, kCleanupDayCount);
    awlui::MoveTo(ImVec2(ageRow.x, ageRow.y + rowH));
    if (changed) updatePurgePreview();

    // What each kind would lose, under this source and age
    const cleanup::Choice choice = cleanupChoice();
    const int64_t now = nowMs();
    int reports[cleanup::kKindCount] = {};
    int logs[cleanup::kKindCount] = {};
    uint64_t bytes[cleanup::kKindCount] = {};
    int takenReports = 0;
    int takenLogs = 0;
    cleanup::Choice anyKind = choice;
    anyKind.kind = -1;
    for (const cleanup::Entry& entry : scan_.entries) {
        if (!cleanup::takes(entry, anyKind, now)) continue;
        const int kind = static_cast<int>(entry.kind);
        (entry.source == cleanup::Source::Report ? reports : logs)[kind]++;
        bytes[kind] += entry.bytes;
        if (cleanup::takes(entry, choice, now)) {
            (entry.source == cleanup::Source::Report ? takenReports : takenLogs)++;
        }
    }
    const awlui::MiniTableColumn columns[] = {
        {L("cleanup.col_reports"), width * 0.55f}, {L("cleanup.col_logs"), width * 0.75f}, {L("common.size"), width}};
    const float lineH = 22.0f * s;
    awlui::Gap(4.0f * s);
    awlui::MiniTableHeader(columns, 3, lineH);
    const struct {
        cleanup::Kind kind;
        const char* label;
    } lines[] = {{cleanup::Kind::Raid, L("common.raid")},
                 {cleanup::Kind::MythicPlus, L("common.mythic_plus")},
                 {cleanup::Kind::Other, L("home.filter_other")},
                 {cleanup::Kind::Mixed, L("cleanup.mixed")}};
    for (const auto& line : lines) {
        const int k = static_cast<int>(line.kind);
        char r[16], l[16];
        std::snprintf(r, sizeof(r), "%d", reports[k]);
        std::snprintf(l, sizeof(l), "%d", logs[k]);
        // Reports are never mixed: their kind comes from downloaded fights
        const std::string size = cleanup::formatBytes(bytes[k]);
        const char* values[] = {line.kind == cleanup::Kind::Mixed ? "\xE2\x80\x93" : r, l, size.c_str()};
        const bool active = choice.kind < 0 || choice.kind == k;
        awlui::MiniTableRow(line.label, values, columns, 3, active, lineH);
    }
    if (logs[static_cast<int>(cleanup::Kind::Mixed)] > 0) {
        awlui::Paragraph(TextRole::Caption, L("cleanup.mixed_note"), width, 18.0f * s);
    }

    // What happens, then the decision
    awlui::Gap(6.0f * s);
    const char* what = cleanupSource_ == 0 ? L("cleanup.what_wcl")
                     : cleanupSource_ == 1 ? L("cleanup.what_logs")
                                           : L("cleanup.what");
    awlui::Paragraph(TextRole::Muted, what, width, 20.0f * s);
    awlui::Gap(6.0f * s);

    std::string label;
    if (takenReports > 0) label = LF("cleanup.delete_reports", takenReports);
    if (takenLogs > 0) label += (label.empty() ? "" : " \xC2\xB7 ") + LF("cleanup.delete_logs", takenLogs);
    if (purgeJob_.valid()) label = L("cleanup.deleting");
    if (label.empty()) label = L("cleanup.nothing");
    label += "##purge_go";
    const bool any = takenReports + takenLogs > 0 && !purgeJob_.valid();
    awlui::BeginDisabled(!any);
    if (awlui::Button(label.c_str(), awlui::ButtonVariant::Danger)) {
        std::vector<cleanup::Entry> chosen;
        for (const cleanup::Entry& entry : scan_.entries) {
            if (cleanup::takes(entry, choice, now)) chosen.push_back(entry);
        }
        purgeJob_ = std::async(std::launch::async, [chosen = std::move(chosen), now]() {
            return cleanup::purge(chosen, kCleanupCacheDir, now);
        });
    }
    awlui::EndDisabled();
    awlui::SameLineGap(8.0f * s);
    if (awlui::Button(L("common.cancel"), awlui::ButtonVariant::Ghost)) {
        cleanupOpen_ = false;
        purgePreview_.clear();
    }

    // A danger edge down the panel's left, the way a row going away is marked
    const float end = awlui::Cursor().y;
    awlui::FillRect(ImVec2(start.x - 8.0f * s, start.y), ImVec2(start.x - 6.0f * s, end), T::Danger);
    if (scrollToPurge_) {
        awlui::ScrollToCursor(1.0f);
        scrollToPurge_ = false;
    }
}
