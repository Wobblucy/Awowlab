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

// Settings and the folder dialog hold paths as UTF-8
std::filesystem::path pathOf(const std::string& utf8) {
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}
using awlui::TextRole;

// Capture runs neither read nor write the user's saved filters
bool gCaptureRun = false;

// The date filter's choices: this season (0), today, then the past so many
// days
constexpr int kDateDays[] = {0, 1, 7, 30, 90};
constexpr int kDateCount = 5;
constexpr int kThisSeason = 0;

// Local midnight `days - 1` days before `nowMs`, so "past 7 days" is today
// and the six before it
int64_t sinceForDays(int64_t nowMs, int days) {
    const std::time_t now = static_cast<std::time_t>(nowMs / 1000);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    local.tm_hour = 0;
    local.tm_min = 0;
    local.tm_sec = 0;
    local.tm_mday -= days - 1;
    local.tm_isdst = -1;
    return static_cast<int64_t>(std::mktime(&local)) * 1000;
}

// The raid difficulty choices, hardest first, against RecentRow::tier
constexpr const char* kDifficultyKeys[] = {"difficulty.mythic", "difficulty.heroic", "difficulty.normal",
                                           "common.lfr"};
int tierOfChoice(int choice) { return choice < 0 ? -1 : 3 - choice; }
int choiceOfTier(int tier) { return tier < 0 ? -1 : 3 - tier; }

}  // namespace

#if AWOWLAB_UI_CAPTURE
void UILandingPage::resetSessionForCapture() {
    gCaptureRun = true;
}
#endif

UILandingPage::UILandingPage() {
    reportStrip_ = std::make_unique<ReportStrip>();
    reportStrip_->setSavedReports([this](const ReportStrip::Link& link) {
        if (!responseCache_) return false;
        return link.fight > 0 ? responseCache_->hasCachedFightEvents(link.code, link.fight)
                              : responseCache_->hasCachedReport(link.code);
    });
}

void UILandingPage::reset() {
    result_ = LandingPageResult{};
    pick_ = PickPurpose::None;
    view_ = HomeView::List;
    referencesCounted_ = false;
    if (!setupFixed_) setupProbed_ = false;
}

void UILandingPage::setResponseCache(warcraftlogs::ResponseCache* cache) {
    responseCache_ = cache;
    // The downloaded fights are counted from the index, so it is loaded first
    fightIndex_.load();
    scanStarted_ = false;   // the cleanup reads kinds from the index
    countCachedFights();
    // The list reflects the new cache next frame
    textLocale_ = -1;
}

size_t UILandingPage::getCachedFightCount() const {
    return cachedCount_;
}

void UILandingPage::countCachedFights() {
    cachedCount_ = 0;
    if (!responseCache_) return;
    for (const IndexedSource& source : fightIndex_.sources()) {
        if (source.kind != IndexedSource::Kind::Report) continue;
        for (const IndexedPull& pull : source.pulls) {
            if (responseCache_->hasCachedFightEvents(source.id, pull.fightId)) ++cachedCount_;
        }
    }
}

size_t UILandingPage::cachedFightCount() const {
#if AWOWLAB_UI_CAPTURE
    if (captureCachedCount_ > 0) return captureCachedCount_;
#endif
    return getCachedFightCount();
}

void UILandingPage::orderReferencesByUse() {
    referencesByUse_.resize(referenceLines_.size());
    for (size_t i = 0; i < referencesByUse_.size(); ++i) referencesByUse_[i] = static_cast<int>(i);
    std::stable_sort(referencesByUse_.begin(), referencesByUse_.end(), [this](int a, int b) {
        return referenceLines_[a].lastUsedMs > referenceLines_[b].lastUsedMs;
    });
}

void UILandingPage::refreshText() {
    if (!referencesCounted_) {
        referenceEncounters_.clear();
        referenceLines_.clear();
        const auto references = benchmark::BenchmarkSession::instance().storedMentors();
        const auto encounterNames = fightIndex_.encounterNames();
        for (const auto& entry : references) {
            if (std::find(referenceEncounters_.begin(), referenceEncounters_.end(), entry.key.encounterId) ==
                referenceEncounters_.end()) {
                referenceEncounters_.push_back(entry.key.encounterId);
            }
            ReferenceLine line;
            line.name = entry.playerName;
            newNames_.push_back(line.name);
            const auto encounter = encounterNames.find(entry.key.encounterId);
            line.detail = entry.specName;
            if (encounter != encounterNames.end()) line.detail += " \xC2\xB7 " + encounter->second;
            line.colour = specColour(entry.key.specId);
            line.encounterId = entry.key.encounterId;
            line.specId = entry.key.specId;
            line.encounter = encounter != encounterNames.end() ? encounter->second
                                                               : LF("mentorpicker.unknown_encounter",
                                                                    static_cast<int>(entry.key.encounterId));
            line.spec = entry.specName;
            line.length = awlui::format::formatDuration(entry.pullDurationMs);
            line.lastUsedMs = entry.lastUsedMs;
            referenceLines_.push_back(std::move(line));
        }
        orderReferencesByUse();
        referenceCount_ = references.size();
        referencesCounted_ = true;
    }
    const int locale = static_cast<int>(LocalizationManager::instance().getLocale());
    const size_t cached = cachedFightCount();
    if (locale == textLocale_ && cached == textCachedCount_ &&
        referenceCount_ == textReferenceCount_) {
        return;
    }
    textLocale_ = locale;
    textCachedCount_ = cached;
    textReferenceCount_ = referenceCount_;

    referencesSaved_ = LF("home.refs_saved", static_cast<int>(referenceCount_));
    rebuildRecent();

    if (locale != gameNamesLocale_) lookForGameNames();
}

void UILandingPage::lookForGameNames() {
    const Locale locale = LocalizationManager::instance().getLocale();
    gameNamesLocale_ = static_cast<int>(locale);
    gameNamesFailed_ = false;
    if (locale == Locale::en_US) {
        gameNames_.look({}, {}, {});   // these ship with the app
    } else {
        gameNames_.look(game_files::likelyInstall(pathOf(SettingsCache::instance().get().gameFolder)),
                        LocalizationManager::getLocaleCode(locale),
                        SpellNameDatabase::instance().playerFile(locale));
    }
    buildGameNamesText();
}

void UILandingPage::pollGameNames() {
    using Outcome = game_files::SpellNameSetup::Outcome;
    bool current = false;
    const Outcome outcome = pollGameSpellNames(&current);
    if (outcome == Outcome::None) return;
    // After a patch the names of the one before are still there
    if (outcome == Outcome::Failed && current && gameNamesWanted()) {
        gameNamesFailed_ = true;
        setNotice(awlui::Status::Error, LocalizationManager::instance().getEnglish("langpack.game_failed"));
    }
    buildGameNamesText();
}

void UILandingPage::buildGameNamesText() {
    // In English, which can be read on a PC without a font for this language
    const auto& strings = LocalizationManager::instance();
    const char* localeName = LocalizationManager::getLocaleDisplayName(strings.getLocale());
    char text[256];
    if (gameNamesOffered()) {
        std::snprintf(text, sizeof(text),
                      strings.getEnglish(gameNames_.running() ? "langpack.game_reading" : "langpack.game_has"), localeName);
        gameNamesText_ = text;
        return;
    }
    if (gameFolderWanted()) {
        const bool noGame = gameNames_.missing() == game_files::SpellNameSetup::Missing::Game;
        std::snprintf(text, sizeof(text), strings.getEnglish(noGame ? "langpack.game_where" : "langpack.game_no_language"), localeName);
        gameNamesText_ = text;
        return;
    }
}

void UILandingPage::rebuildRecent() {
    int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
#if AWOWLAB_UI_CAPTURE
    // Capture runs list the fixture they were given, as of a fixed time
    if (captureNowMs_ > 0) {
        now = captureNowMs_;
    } else
#endif
    {
        fightIndex_.load();
    }
    // A Chinese or Korean log names its bosses and dungeons in that language
    std::set<std::string> fightNames;
    for (const auto& source : fightIndex_.sources()) {
        for (const auto& pull : source.pulls) fightNames.insert(pull.name);
    }
    newNames_.insert(newNames_.end(), fightNames.begin(), fightNames.end());
    if (!filtersLoaded_) loadFilters();
    warcraftlogs::ResponseCache* cache = responseCache_;
    const auto eventsCached = [cache](const std::string& code, int32_t fightId) {
        return cache ? cache->hasCachedFightEvents(code, fightId) : true;
    };
    // A sub-filter applies only while its kind is on
    auto applied = [this, now]() {
        RecentFilter filter;
        filter.kind = recentFilter_.kind;
        if (recentFilter_.kind == static_cast<int>(RecentRow::Kind::Raid)) filter.tier = recentFilter_.tier;
        if (recentFilter_.kind == static_cast<int>(RecentRow::Kind::MythicPlus)) filter.minKey = recentFilter_.minKey;
        filter.order = recentFilter_.order;
        if (recentFilter_.datePreset == kThisSeason) {
            if (!season_.empty()) filter.season = &season_;
        } else if (recentFilter_.datePreset > 0 && recentFilter_.datePreset < kDateCount) {
            filter.sinceMs = sinceForDays(now, kDateDays[recentFilter_.datePreset]);
        }
        return filter;
    };
    recent_.build(fightIndex_.sources(), now, eventsCached, applied());
    // A saved kind or key level the index no longer has
    bool reset = false;
    if (recentFilter_.kind >= 0 && recent_.countOf(static_cast<RecentRow::Kind>(recentFilter_.kind)) == 0) {
        recentFilter_.kind = -1;
        reset = true;
    }
    const std::vector<int> levels = recent_.keyLevels();
    if (recentFilter_.minKey > 0 && !std::binary_search(levels.begin(), levels.end(), recentFilter_.minKey)) {
        recentFilter_.minKey = 0;
        reset = true;
    }
    if (reset) recent_.build(fightIndex_.sources(), now, eventsCached, applied());
    // Clear shows only when something differs from the defaults
    const RecentFilter defaults = defaultFilter();
    filtersApplied_ = recentFilter_.kind != defaults.kind || applied().tier >= 0 || applied().minKey > 0 ||
                      recentFilter_.datePreset != defaults.datePreset;
    menuRow_ = -1;

    // The filters' labels, and the widest the row of them can get, so
    // picking a value never moves the list
    const float s = awlui::Scale();
    keyLevelsDesc_.assign(levels.rbegin(), levels.rend());
    keyLabels_.clear();
    for (int level : keyLevelsDesc_) keyLabels_.push_back(LF("home.filter_key_min", level));
    for (int i = 0; i < kDateCount; ++i) {
        dateLabels_[i] = kDateDays[i] == 0   ? std::string(L("home.filter_date_season"))
                       : kDateDays[i] == 1 ? std::string(L("common.today"))
                                           : LF("home.filter_date_days", kDateDays[i]);
    }
    keyColours_.clear();
    for (int level : keyLevelsDesc_) keyColours_.push_back(T::keystoneColour(level));
    tabCounts_[0] = std::to_string(recent_.total());
    tabCounts_[1] = std::to_string(recent_.countOf(RecentRow::Kind::Raid));
    tabCounts_[2] = std::to_string(recent_.countOf(RecentRow::Kind::MythicPlus));
    tabCounts_[3] = std::to_string(recent_.countOf(RecentRow::Kind::Other));
    float sub = std::max(awlui::TextMenuWidth(L("home.filter_difficulty_any")),
                         awlui::TextMenuWidth(L("home.filter_key_any")));
    for (const char* key : kDifficultyKeys) sub = std::max(sub, awlui::TextMenuWidth(L(key)));
    for (const std::string& label : keyLabels_) sub = std::max(sub, awlui::TextMenuWidth(label.c_str()));
    float date = awlui::TextMenuWidth(L("home.filter_date_any"));
    for (const std::string& label : dateLabels_) date = std::max(date, awlui::TextMenuWidth(label.c_str()));
    filterMenusMaxW_ = sub + 4.0f * s + date + 12.0f * s +
                       awlui::ButtonWidth(L("common.defaults"), awlui::ButtonSize::Md, false, false,
                                          awlui::ButtonVariant::Link);
    orderLabels_[0] = L("home.order_date");
    orderLabels_[1] = L("home.order_encounter");
    // The list's groups, for laying it out
    groupKeys_.clear();
    groupRows_.clear();
    for (const RecentDay& day : recent_.days()) {
        groupKeys_.push_back(day.header);
        groupRows_.push_back(day.count);
    }
    list_.invalidate();

    // Column widths for this language: the widest time of day or short
    // date, and the widest result word after its dot
    std::tm late{};
    late.tm_year = 126;
    late.tm_mon = 11;
    late.tm_mday = 28;
    late.tm_hour = 23;
    late.tm_min = 58;
    late.tm_isdst = -1;
    const int64_t sample = static_cast<int64_t>(std::mktime(&late)) * 1000;
    timeColumn_ = std::max(awlui::TextWidth(TextRole::Number, RecentFights::clockTime(sample).c_str()),
                           awlui::TextWidth(TextRole::Number, RecentFights::shortDate(sample).c_str()));
    resultColumn_ = 0.0f;
    for (const char* key : {"home.kill", "home.wipe", "home.completed", "home.abandoned"}) {
        resultColumn_ = std::max(resultColumn_, awlui::TextWidth(TextRole::Body, L(key)));
    }
    // The widest difficulty mark and pull count the rows can show
    badgeColumn_ = 16.0f * s;
    for (const char* key : {"common.lfr", "badge.normal", "badge.heroic", "badge.mythic"}) {
        badgeColumn_ = std::max(badgeColumn_, awlui::TextWidth(TextRole::Subheading, L(key)) + 16.0f * s);
    }
    badgeColumn_ = std::max(badgeColumn_, awlui::TextWidth(TextRole::Subheading, "+88") + 16.0f * s);
    countColumn_ = awlui::TextWidth(TextRole::Number, "888");
}

bool UILandingPage::gameNamesWanted() const {
    const Locale locale = LocalizationManager::instance().getLocale();
    if (locale == Locale::en_US || SpellNameDatabase::instance().hasPlayerFile(locale) ||
        SettingsCache::instance().get().spellNamesDeclined == LocalizationManager::getLocaleCode(locale)) {
        return false;
    }
    return gameNamesOffered() || gameFolderWanted();
}

bool UILandingPage::gameFolderWanted() const {
    return !gameNamesFailed_ && gameNames_.missing() != game_files::SpellNameSetup::Missing::Nothing;
}

void UILandingPage::chooseGameFolder() {
    auto& cache = SettingsCache::instance();
    const std::string picked = FileDialog::selectToolsFolder(L("preview.setup_pick_title"), cache.get().gameFolder);
    if (picked.empty()) return;
    const std::filesystem::path install = game_files::installAround(pathOf(picked));
    if (install.empty()) {
        setNotice(awlui::Status::Error, LocalizationManager::instance().getEnglish("preview.setup_not_the_game"));
        return;
    }
    const std::u8string folder = install.u8string();
    cache.get().gameFolder.assign(folder.begin(), folder.end());
    cache.markDirty();
    lookForGameNames();
    // They were asked for by picking the folder
    if (gameNames_.available()) gameNames_.start();
    buildGameNamesText();
}

void UILandingPage::declineSpellNames() {
    // Until the language is changed again
    auto& cache = SettingsCache::instance();
    cache.get().spellNamesDeclined = LocalizationManager::getLocaleCode(LocalizationManager::instance().getLocale());
    cache.markDirty();
}

// --- Layout ------------------------------------------------------------------

UILandingPage::Layout UILandingPage::computeLayout() const {
    Layout layout;
    const float s = awlui::Scale();
    layout.scale = s;
    layout.origin = awlui::PageOrigin();
    layout.width = awlui::PageSize().x;
    layout.height = awlui::PageSize().y;

    // Breakpoints are in unscaled pixels, so a larger UI scale reaches the
    // narrow layouts sooner
    const float w = layout.width / s;
    const float h = layout.height / s;
    const bool shortWindow = h < 800.0f;
    layout.margin = (w >= 1280.0f ? 32.0f : 24.0f) * s;
    layout.bar = (shortWindow ? 48.0f : 52.0f) * s;
    layout.footer = (shortWindow ? 28.0f : 32.0f) * s;
    layout.rowHeight = (shortWindow ? 36.0f : 40.0f) * s;
    layout.dayHeight = (shortWindow ? 28.0f : 30.0f) * s;
    layout.narrowBar = w < 900.0f;

    layout.strip = reportStrip_->isOpen() || toolResult_.open ? (shortWindow ? 48.0f : 52.0f) * s : 0.0f;
    const bool banner = !noticeText_.empty() || updateBannerWanted() || gameNamesWanted();
    layout.bannerHeight = banner ? 36.0f * s : 0.0f;
    layout.contentTop = layout.bar + layout.strip + (banner ? layout.bannerHeight + 16.0f * s : 0.0f);
    layout.bottom = layout.height - layout.footer;

    // The tools beside the list, or folded into a menu when there isn't room
    layout.toolsAsMenu = w < 1100.0f;
    layout.tools = (w >= 1440.0f ? 300.0f : 264.0f) * s;
    layout.listLeft = layout.margin;
    layout.toolsLeft = layout.width - layout.margin - layout.tools;
    layout.listRight = layout.toolsAsMenu ? layout.width - layout.margin : layout.toolsLeft - 48.0f * s;

    // The filter menus share the tabs' line while the widest they can get
    // fits; otherwise they take a line of their own under the tabs
    const char* tabs[] = {L("home.tab_all"), L("common.raid"), L("common.mythic_plus"), L("home.filter_other")};
    const char* counts[] = {tabCounts_[0].c_str(), tabCounts_[1].c_str(), tabCounts_[2].c_str(),
                            tabCounts_[3].c_str()};
    float rightW = awlui::TextWidth(TextRole::Caption, L("home.order")) + 4.0f * s +
                   std::max(awlui::TextMenuWidth(orderLabels_[0].c_str()), awlui::TextMenuWidth(orderLabels_[1].c_str()));
    if (layout.toolsAsMenu) {
        rightW += 12.0f * s + awlui::ButtonWidth(L("common.tools"), awlui::ButtonSize::Md, false, true);
    }
    const float need = awlui::CountTabsWidth(tabs, counts, 4) + 29.0f * s + filterMenusMaxW_ + 24.0f * s + rightW;
    layout.filtersWrapped = need > layout.listRight - layout.listLeft;

    const float tabRow = T::ControlHeight * s + 8.0f * s;
    layout.pickBar = pick_ != PickPurpose::None ? (h < 800.0f ? 36.0f : 40.0f) * s : 0.0f;
    layout.tabsTop = layout.contentTop + 12.0f * s + (layout.pickBar > 0.0f ? layout.pickBar + 8.0f * s : 0.0f);
    layout.headerTop = layout.tabsTop + tabRow + (layout.filtersWrapped ? tabRow : 0.0f) + 4.0f * s;
    layout.listTop = layout.headerTop + 28.0f * s;
    return layout;
}

// --- Page --------------------------------------------------------------------

bool UILandingPage::render() {
    if (result_.choice != LandingPageChoice::None) {
        return true;  // Already made a selection
    }

    // A WarcraftLogs load that failed comes back with its link and why
    if (awow::wclLoadFailure().kind != awow::WclFailure::None) {
        auto& failure = awow::wclLoadFailure();
        reportStrip_->openFailed(failure);
        std::snprintf(pasteBuffer_, sizeof(pasteBuffer_), "%s", failure.url.c_str());
        lastPaste_ = pasteBuffer_;
        failure = {};
    }
    stripOpenAtStart_ = reportStrip_->isOpen() || toolResult_.open;
    update_ = awow::update_check::status();
    pollBaseline();
    pollGameNames();
    moreToolsRequested_ = false;
    pollCleanup();

    // The season list may land while the page is up (a season baselines run
    // fetches it); look for it now and then until it does
    if (season_.empty() && filtersLoaded_ && !gCaptureRun &&
        awlui::Now() - seasonCheckedAt_ > 2.0) {
        seasonCheckedAt_ = awlui::Now();
        std::error_code error;
        if (std::filesystem::exists(seasonZonesFile(), error)) {
            season_ = currentSeasonFights();
            // Only a user who never chose a date gets the new default
            if (!season_.empty() && SettingsCache::instance().get().recentFilters.empty()) {
                recentFilter_.datePreset = kThisSeason;
            }
            rebuildRecent();
        }
    }

    refreshText();

    awlui::BeginPage("##LandingPage", T::Surface0);

    const Layout layout = computeLayout();
    renderCommandBar(layout);
    renderReportStrip(layout);
    if (!reportStrip_->isOpen()) renderToolStrip(layout);
    renderBanner(layout);
    if (view_ == HomeView::Settings) {
        renderSettings(layout);
    } else if (view_ == HomeView::Baseline) {
        renderBaseline(layout);
    } else if (view_ == HomeView::Compare && !referenceLines_.empty()) {
        renderCompare(layout);
    } else if (recent_.indexed() == 0) {
        renderFirstRun(layout);
    } else {
        renderLedger(layout);
    }
    if (!layout.toolsAsMenu) renderTools(layout);
    renderFooter(layout);

    awlui::EndPage();

    return result_.choice != LandingPageChoice::None;
}

void UILandingPage::renderCommandBar(const Layout& layout) {
    const float s = layout.scale;
    const ImVec2 o = layout.origin;
    awlui::FillRect(o, ImVec2(o.x + layout.width, o.y + layout.bar), T::Surface1);
    // With the strip open, the bar's rule moves to the strip's bottom
    if (layout.strip <= 0.0f) awlui::LineH(ImVec2(o.x, o.y + layout.bar - 0.5f), layout.width);
    const float midY = o.y + layout.bar * 0.5f;
    const float controlY = midY - T::ControlHeight * s * 0.5f;

    // Mark and wordmark. The name is not translated.
    float x = o.x + layout.margin;
    awlui::icons::Mark(ImVec2(x + 9.0f * s, midY), 9.0f * s, T::TextPrimary);
    awlui::TextAt(ImVec2(x + 26.0f * s, midY - awlui::LineHeight(TextRole::Subheading) * 0.5f),
                  TextRole::Subheading, L("landing.title"));
    x += 26.0f * s + awlui::TextWidth(TextRole::Subheading, L("landing.title")) + 28.0f * s;

    // The one amber button on the page, unless the setup check has a log
    // to offer, which is the more specific next step
    // A strip waiting on Load report or Sign in again holds it instead
    const ReportStrip::State strip = reportStrip_->state();
    const bool offeringLog = (recent_.indexed() == 0 && !setup_.newestLog.empty()) ||
                             strip == ReportStrip::State::SignedOut || strip == ReportStrip::State::Ready ||
                             strip == ReportStrip::State::SignInRefused;
    awlui::MoveTo(ImVec2(x, controlY));
    if (awlui::Button(L("home.open_log"), offeringLog ? awlui::ButtonVariant::Secondary : awlui::ButtonVariant::Primary,
                      awlui::ButtonSize::Md, ImVec2(0, 0), awlui::icons::Folder)) {
        result_.choice = LandingPageChoice::LocalFile;
    }
    awlui::ItemTooltip(L("home.open_shortcut"));
    // Where keyboard navigation starts on this page
    awlui::FocusLastItem();
    x = awlui::LastItemMax().x + 8.0f * s;

    // A WarcraftLogs link pasted here loads, or opens the strip under the
    // bar when there is something to settle first
    awlui::MoveTo(ImVec2(x, controlY));
    pasteTextX_ = x + 34.0f * s;
    if (layout.narrowBar) {
        const float side = T::ControlHeight * s;
        if (awlui::Button("##wcl", awlui::ButtonVariant::Ghost, awlui::ButtonSize::Md, ImVec2(side, side),
                          awlui::icons::Link)) {
            reportStrip_->openEmpty();
        }
        awlui::ItemTooltip(L("home.wcl_hint"));
    } else {
        const float fieldW = (layout.width / s >= 1280.0f ? 340.0f : 240.0f) * s;
        if (awlui::PasteField("##wcl_paste", pasteBuffer_, sizeof(pasteBuffer_), L("home.wcl_hint"), fieldW)) {
            lastPaste_ = pasteBuffer_;
            if (reportStrip_->submit(pasteBuffer_)) loadFromStrip();
        } else if (reportStrip_->isOpen() && lastPaste_ != pasteBuffer_) {
            lastPaste_ = pasteBuffer_;
            reportStrip_->edited(pasteBuffer_);
        }
    }
    x = awlui::LastItemMax().x + 8.0f * s;

    awlui::MoveTo(ImVec2(x, controlY));
    if (awlui::Button(L("home.open_snapshot_short"), awlui::ButtonVariant::Ghost, awlui::ButtonSize::Md, ImVec2(0, 0),
                      awlui::icons::Snapshot)) {
        result_.choice = LandingPageChoice::ImportSnapshot;
    }
    awlui::ItemTooltip(L("home.open_snapshot"));
    const float leftEnd = awlui::LastItemMax().x + 16.0f * s;

    // Ctrl+O, unless a dialog has the keyboard
    if (awlui::GlobalShortcut(ImGuiMod_Ctrl | ImGuiKey_O)) {
        result_.choice = LandingPageChoice::LocalFile;
    }

    // Right side, laid out from the right edge: language, settings, updates, issues, Releases
    auto& locMgr = LocalizationManager::instance();
    const char* names[static_cast<int>(Locale::COUNT)];
    for (int i = 0; i < static_cast<int>(Locale::COUNT); ++i) {
        names[i] = LocalizationManager::getLocaleDisplayName(static_cast<Locale>(i));
    }
    int selected = static_cast<int>(locMgr.getLocale());
    float right = o.x + layout.width - layout.margin;
    right -= awlui::ButtonWidth(names[selected], awlui::ButtonSize::Md, true, true);
    awlui::MoveTo(ImVec2(right, controlY));
    if (awlui::Combo("##language", &selected, names, static_cast<int>(Locale::COUNT), awlui::icons::Globe)) {
        setLanguage(selected);
    }

    // Settings, shown in its open look while the view is up; Ctrl+, too
    const bool settingsOpen = view_ == HomeView::Settings;
    const char* settingsLabel = layout.narrowBar ? "##settings" : L("common.settings");
    right -= 8.0f * s + awlui::ButtonWidth(settingsLabel, awlui::ButtonSize::Md, true, false,
                                           settingsOpen ? awlui::ButtonVariant::Secondary
                                                        : awlui::ButtonVariant::Ghost);
    awlui::MoveTo(ImVec2(right, controlY));
    if (awlui::Button(settingsLabel, settingsOpen ? awlui::ButtonVariant::Secondary : awlui::ButtonVariant::Ghost,
                      awlui::ButtonSize::Md, ImVec2(0, 0), awlui::icons::Gear) ||
        awlui::GlobalShortcut(ImGuiMod_Ctrl | ImGuiKey_Comma)) {
        if (settingsOpen) view_ = HomeView::List;
        else openSettings();
    }
    awlui::ItemTooltip(L("home.settings_tip"));
    updateInBar_ = false;
    if (layout.narrowBar) return;

#if AWOWLAB_ENABLE_UPDATER
    // In the footer instead where the bar has no room for it
    const std::string updateLabel = updateButtonLabel();
    const float updateLeft = right - 8.0f * s - awlui::ButtonWidth(updateLabel.c_str(), awlui::ButtonSize::Md);
    if (updateLeft >= leftEnd) {
        updateInBar_ = true;
        right = updateLeft;
        awlui::MoveTo(ImVec2(right, controlY));
        updateButton(updateLabel, awlui::ButtonVariant::Secondary);
    }
#endif

    // Issues and releases on the project page this build was configured
    // with (project_url in awowlab.config.json), so a fork links to itself
    static const std::string issuesUrl = std::string(AWOWLAB_PROJECT_URL) + "/issues";
    static const std::string releasesUrl = std::string(AWOWLAB_PROJECT_URL) + "/releases";
    const float linkY = midY - awlui::LineHeight(TextRole::Body) * 0.5f;
    // Left out where the bar has no room for them: large text, long languages
    right -= 16.0f * s + awlui::ExternalLinkWidth(L("landing.report_issue"));
    if (right < leftEnd) return;
    awlui::MoveTo(ImVec2(right, linkY));
    if (awlui::ExternalLink(L("landing.report_issue"), issuesUrl.c_str())) {
        BrowserHelper::openUrl(issuesUrl);
    }
    right -= 20.0f * s + awlui::ExternalLinkWidth(L("landing.releases"));
    if (right < leftEnd) return;
    awlui::MoveTo(ImVec2(right, linkY));
    if (awlui::ExternalLink(L("landing.releases"), releasesUrl.c_str())) {
        BrowserHelper::openUrl(releasesUrl);
    }
}

void UILandingPage::renderReportStrip(const Layout& layout) {
    // A link pasted this frame opened the strip after the page was laid out
    // without one. It has no height yet, so it shows from the next frame.
    if (reportStrip_->isOpen() && layout.strip <= 0.0f) return;

    const ImVec2 o = layout.origin;
    const float s = layout.scale;
    // Called while closed too: a sign-in can finish after the strip is gone
    const float captionEnd = o.x + layout.margin + awlui::TextWidth(TextRole::Caption, L("wcl.strip_label")) + 24.0f * s;
    if (reportStrip_->render(ImVec2(o.x, o.y + layout.bar), ImVec2(o.x + layout.width, o.y + layout.bar + layout.strip),
                             layout.margin, std::max(pasteTextX_, captionEnd))) {
        loadFromStrip();
    }
    if (!reportStrip_->isOpen() && !lastPaste_.empty()) {
        pasteBuffer_[0] = '\0';
        lastPaste_.clear();
    }
}

void UILandingPage::loadFromStrip() {
    const ReportStrip::Load& load = reportStrip_->load();
    result_.choice = LandingPageChoice::WarcraftLogs;
    result_.warcraftLogsUrl = load.url;
    result_.useUserAuth = load.useUserAuth;
    result_.accessToken = load.accessToken;
    pasteBuffer_[0] = '\0';
    lastPaste_.clear();
}

// The WarcraftLogs account at the footer's right: signed in or not, and the
// points used this hour. A click opens sign in or out.
void UILandingPage::renderAccount(float right, float midY) {
    const float s = awlui::Scale();
    const bool signedIn = reportStrip_->signedIn();
    const char* figure = nullptr;
    if (signedIn) {
        const int used = awow::wclPointUsage(static_cast<int64_t>(std::time(nullptr))).used;
        if (used != pointsShown_) {
            pointsShown_ = used;
            pointsShort_ = LF("wcl.points_short", used);
        }
        if (used > 0) figure = pointsShort_.c_str();
    }
    const char* state = reportStrip_->waiting() ? L("wcl.footer_waiting")
                      : signedIn               ? L("common.signed_in")
                                               : L("common.not_signed_in");
    const float w = awlui::StatusItemWidth("WarcraftLogs", state, figure);
    if (awlui::StatusItem("##wcl_account", "WarcraftLogs", state, signedIn ? T::TextSecondary : T::TextMuted, figure,
                          ImVec2(right - w, midY))) {
        awlui::OpenMenu("##wcl_account_menu");
    }
    if (figure) awlui::ItemTooltip(L("wcl.points_used_hint"));
    if (awlui::BeginMenuPopup("##wcl_account_menu", awlui::LastItemMin(), awlui::LastItemMax(),
                              awlui::MenuAlign::Right)) {
        if (signedIn) {
            if (awlui::MenuItem(L("wcl.sign_out"))) reportStrip_->signOut();
        } else if (awlui::MenuItem(L("wcl.sign_in"), nullptr, !reportStrip_->waiting())) {
            reportStrip_->signIn();
        }
        if (awlui::MenuItem(L("wcl.points_more"), nullptr, true, nullptr, awlui::MenuItemStyle::External)) {
            BrowserHelper::openUrl("https://www.patreon.com/warcraftlogs");
        }
        awlui::EndMenuPopup();
    }
    (void)s;
}

void UILandingPage::renderBanner(const Layout& layout) {
    if (layout.bannerHeight <= 0.0f) return;
    const float s = layout.scale;
    awlui::MoveTo(ImVec2(layout.origin.x + layout.margin,
                                     layout.origin.y + layout.bar + layout.strip + 8.0f * s));
    const float width = layout.width - 2.0f * layout.margin;

    // One at a time: a failed open first, it is about what the user just did
    if (!noticeText_.empty()) {
        if (awlui::Banner(noticeStatus_, noticeText_.c_str(), nullptr, L("home.dismiss"), width) ==
            awlui::BannerResult::Dismissed) {
            noticeText_.clear();
        }
        return;
    }

    if (updateBannerWanted()) {
        renderUpdateBanner(width);
        return;
    }

    if (gameNamesOffered()) {
        const auto& strings = LocalizationManager::instance();
        const bool reading = gameNames_.running();
        const awlui::BannerResult picked =
            awlui::Banner(awlui::Status::Info, gameNamesText_.c_str(),
                          reading ? nullptr : strings.getEnglish("langpack.game_read"),
                          reading ? nullptr : strings.getEnglish("langpack.no_thanks"), width);
        if (picked == awlui::BannerResult::Action) {
            gameNames_.start();
            buildGameNamesText();
        } else if (picked == awlui::BannerResult::Dismissed) {
            declineSpellNames();
        }
        return;
    }

    const auto& strings = LocalizationManager::instance();
    const awlui::BannerResult picked =
        awlui::Banner(awlui::Status::Info, gameNamesText_.c_str(), strings.getEnglish("langpack.game_choose"),
                      strings.getEnglish("langpack.no_thanks"), width);
    if (picked == awlui::BannerResult::Action) {
        chooseGameFolder();
    } else if (picked == awlui::BannerResult::Dismissed) {
        declineSpellNames();
    }
}

// --- Updates -----------------------------------------------------------------

bool UILandingPage::updateBannerWanted() const {
    using awow::update_check::State;
    if (update_.state == State::Newer) {
        return updateAsked_ || SettingsCache::instance().get().updateNoticeClosed != update_.version;
    }
    // The other answers are only news to someone who asked
    return updateAsked_ && (update_.state == State::Newest || update_.state == State::NoAnswer);
}

void UILandingPage::renderUpdateBanner(float width) {
    using awow::update_check::State;
    const bool newer = update_.state == State::Newer;
    const bool newest = update_.state == State::Newest;
    const std::string text = newer    ? LF("update.out_fmt", update_.version.c_str(), awow::VERSION)
                             : newest ? LF("update.newest_fmt", awow::VERSION)
                                      : std::string(L("update.no_answer"));
    // The updater also puts back files that are missing or changed
    const char* action = newer ? L("update.now") : newest ? L("update.check_files") : nullptr;
    const awlui::BannerResult picked =
        awlui::Banner(newer || newest ? awlui::Status::Info : awlui::Status::Error, text.c_str(), action,
                      L("home.dismiss"), width);
    if (picked == awlui::BannerResult::Action) {
        launchUpdater("--update");
    } else if (picked == awlui::BannerResult::Dismissed) {
        updateAsked_ = false;
        if (newer) {
            SettingsCache::instance().get().updateNoticeClosed = update_.version;
            SettingsCache::instance().markDirty();
        }
    }
}

std::string UILandingPage::updateButtonLabel() const {
    using awow::update_check::State;
    if (update_.state == State::Newer) return LF("update.to_fmt", update_.version.c_str());
    return L(update_.state == State::Checking && updateAsked_ ? "update.checking" : "btn.check_updates");
}

void UILandingPage::updateButton(const std::string& label, awlui::ButtonVariant variant) {
    using awow::update_check::State;
    const bool checking = update_.state == State::Checking && updateAsked_;
    awlui::BeginDisabled(checking);
    if (awlui::Button((label + "##update").c_str(), variant)) {
        if (update_.state == State::Newer) {
            launchUpdater("--update");
        } else {
            noticeText_.clear();   // the answer goes in its place
            updateAsked_ = true;
            awow::update_check::start();
        }
    }
    awlui::EndDisabled();
}

// --- Recent fights -----------------------------------------------------------

void UILandingPage::renderLedger(const Layout& layout) {
    if (pick_ != PickPurpose::None) {
        const float s = layout.scale;
        awlui::MoveTo(ImVec2(layout.origin.x + layout.listLeft, layout.origin.y + layout.contentTop + 12.0f * s));
        if (awlui::PickBar(L(pick_ == PickPurpose::Package ? "common.package_a_fight_for_ai" : "pick.reference"), L("pick.how"),
                           L("common.cancel"),
                           layout.listRight - layout.listLeft, layout.pickBar)) {
            pick_ = PickPurpose::None;
        }
    }
    renderTabs(layout);
    renderRecentList(layout);
}

void UILandingPage::renderTabs(const Layout& layout) {
    const float s = layout.scale;
    const ImVec2 o = layout.origin;
    const float left = o.x + layout.listLeft;
    const float right = o.x + layout.listRight;
    const float tabRow = awlui::CountTabsHeight();
    const float top = o.y + layout.tabsTop;
    bool changed = false;

    // Kind as tabs, each with how many fights it has. The order of the tabs
    // isn't RecentRow::Kind's: All first, then the content people sort by.
    constexpr int kKindOfTab[] = {-1, static_cast<int>(RecentRow::Kind::Raid),
                                  static_cast<int>(RecentRow::Kind::MythicPlus),
                                  static_cast<int>(RecentRow::Kind::Other)};
    const char* tabs[] = {L("home.tab_all"), L("common.raid"), L("common.mythic_plus"), L("home.filter_other")};
    const char* counts[] = {tabCounts_[0].c_str(), tabCounts_[1].c_str(), tabCounts_[2].c_str(),
                            tabCounts_[3].c_str()};
    bool enabled[4] = {true};
    int active = 0;
    for (int i = 1; i < 4; ++i) {
        enabled[i] = recent_.countOf(static_cast<RecentRow::Kind>(kKindOfTab[i])) > 0;
        if (recentFilter_.kind == kKindOfTab[i]) active = i;
    }
    awlui::MoveTo(ImVec2(left, top));
    // The rule under the row is the open tab's
    if (awlui::CountTabs("##kind", tabs, counts, 4, &active, enabled, right - left)) {
        recentFilter_.kind = kKindOfTab[active];
        changed = true;
    }
    const float tabsRight = left + awlui::CountTabsWidth(tabs, counts, 4);

    // The menus: after a short divider, or on their own line
    float x;
    float menuY;
    if (layout.filtersWrapped) {
        x = left;
        menuY = top + tabRow + (tabRow - T::ControlHeight * s) * 0.5f;
    } else {
        const float dividerX = tabsRight + 20.0f * s;
        const float midY = top + tabRow * 0.5f;
        awlui::LineV(ImVec2(dividerX, midY - 8.0f * s), 16.0f * s, T::BorderStrong);
        x = dividerX + 9.0f * s;
        menuY = top + (tabRow - T::ControlHeight * s) * 0.5f;
    }

    if (recentFilter_.kind == static_cast<int>(RecentRow::Kind::Raid)) {
        const char* items[4];
        bool usable[4];
        ImVec4 colours[4];
        for (int i = 0; i < 4; ++i) {
            items[i] = L(kDifficultyKeys[i]);
            usable[i] = recent_.countOfTier(tierOfChoice(i)) > 0;
            colours[i] = T::difficultyColour(tierOfChoice(i));
        }
        int choice = choiceOfTier(recentFilter_.tier);
        awlui::MoveTo(ImVec2(x, menuY));
        if (awlui::TextMenu("##difficulty", L("home.filter_difficulty_any"), L("home.filter_difficulty_any"),
                            &choice, items, 4, usable, colours)) {
            recentFilter_.tier = tierOfChoice(choice);
            changed = true;
        }
        x += awlui::TextMenuWidth(choice >= 0 ? items[choice] : L("home.filter_difficulty_any")) + 4.0f * s;
    } else if (recentFilter_.kind == static_cast<int>(RecentRow::Kind::MythicPlus)) {
        std::vector<const char*> items;
        for (const std::string& label : keyLabels_) items.push_back(label.c_str());
        const auto at = std::find(keyLevelsDesc_.begin(), keyLevelsDesc_.end(), recentFilter_.minKey);
        int choice = at == keyLevelsDesc_.end() ? -1 : static_cast<int>(at - keyLevelsDesc_.begin());
        awlui::MoveTo(ImVec2(x, menuY));
        if (awlui::TextMenu("##key_level", L("home.filter_key_any"), L("home.filter_key_any"), &choice, items.data(),
                            static_cast<int>(items.size()), nullptr, keyColours_.data())) {
            recentFilter_.minKey = choice < 0 ? 0 : keyLevelsDesc_[choice];
            changed = true;
        }
        x += awlui::TextMenuWidth(choice >= 0 ? items[choice] : L("home.filter_key_any")) + 4.0f * s;
    }

    // When it was played
    const char* dates[kDateCount];
    for (int i = 0; i < kDateCount; ++i) dates[i] = dateLabels_[i].c_str();
    awlui::MoveTo(ImVec2(x, menuY));
    // This season needs the season list, which the baselines fetch saves
    bool dateUsable[kDateCount];
    for (int i = 0; i < kDateCount; ++i) dateUsable[i] = i != kThisSeason || !season_.empty();
    if (awlui::TextMenu("##date", L("home.filter_date_any"), L("home.filter_date_any"), &recentFilter_.datePreset,
                        dates, kDateCount, dateUsable)) {
        changed = true;
    }
    // With its popup closed the menu is the last item, so it can say what
    // the dates are measured by
    if (!awlui::AnyMenuOpen()) awlui::ItemTooltip(L("home.filter_date_tip"));
    x += awlui::TextMenuWidth(recentFilter_.datePreset >= 0 ? dates[recentFilter_.datePreset]
                                                            : L("home.filter_date_any")) + 12.0f * s;

    if (filtersApplied_ && !changed) {
        awlui::MoveTo(ImVec2(x, menuY + (T::ControlHeight * s - awlui::LineHeight(TextRole::Body)) * 0.5f));
        if (awlui::Button(L("common.defaults"), awlui::ButtonVariant::Link)) {
            clearFilters();
            return;
        }
    }

    // Right end: the Tools menu when the column has no room, and the cache
    float rightX = right;
    if (layout.toolsAsMenu) {
        rightX -= awlui::ButtonWidth(L("common.tools"), awlui::ButtonSize::Md, false, true);
        awlui::MoveTo(ImVec2(rightX, top + (tabRow - T::ControlHeight * s) * 0.5f));
        if (awlui::Button(L("common.tools"), awlui::ButtonVariant::Secondary, awlui::ButtonSize::Md, ImVec2(0, 0),
                          nullptr, true)) {
            awlui::OpenMenu("##tools_menu");
        }
        awlui::PopupBelowLastItem();
        if (awlui::BeginPanelPopup("##tools_menu", layout.tools + 32.0f * s, 16.0f * s)) {
            const PickPurpose before = pick_;
            toolsSections(layout.tools);
            if (pick_ != before) awlui::CloseMenu();  // the fight is picked from the list under it
            awlui::EndPanelPopup();
        }
        rightX -= 12.0f * s;
    }
    // How the list is arranged: by day, or by boss
    const char* orders[] = {orderLabels_[0].c_str(), orderLabels_[1].c_str()};
    const float orderW = awlui::TextMenuWidth(orders[recentFilter_.order]);
    const float orderY = top + (tabRow - T::ControlHeight * s) * 0.5f;
    awlui::MoveTo(ImVec2(rightX - orderW, orderY));
    if (awlui::TextMenu("##order", orders[recentFilter_.order], nullptr, &recentFilter_.order, orders, 2)) {
        changed = true;
    }
    const float captionW = awlui::TextWidth(TextRole::Caption, L("home.order"));
    awlui::TextAt(ImVec2(rightX - orderW - 4.0f * s - captionW,
                         top + (tabRow - awlui::LineHeight(TextRole::Caption)) * 0.5f),
                  TextRole::Caption, L("home.order"));

    if (changed) {
        saveFilters();
        rebuildRecent();
        scrollRecentToTop_ = true;
    }
}

RecentFilter UILandingPage::defaultFilter() const {
    // Every kind, this season when the season is known
    RecentFilter filter;
    if (!season_.empty()) filter.datePreset = kThisSeason;
    return filter;
}

void UILandingPage::clearFilters() {
    // Back to the defaults. The order is how the list is arranged, not a
    // filter, so it stays.
    const int order = recentFilter_.order;
    recentFilter_ = defaultFilter();
    recentFilter_.order = order;
    saveFilters();
    rebuildRecent();
    scrollRecentToTop_ = true;
}

void UILandingPage::loadFilters() {
    filtersLoaded_ = true;
    season_ = currentSeasonFights();
    if (gCaptureRun) return;
    recentFilter_ = defaultFilter();
    const std::string& saved = SettingsCache::instance().get().recentFilters;
    int kind = -1, tier = -1, minKey = 0, date = -1, order = 0;
    if (std::sscanf(saved.c_str(), "v2,%d,%d,%d,%d,%d", &kind, &tier, &minKey, &date, &order) == 5) {
        recentFilter_.kind = std::clamp(kind, -1, RecentRow::kKindCount - 1);
        recentFilter_.tier = std::clamp(tier, -1, 3);
        recentFilter_.minKey = std::max(minKey, 0);
        recentFilter_.datePreset = std::clamp(date, -1, kDateCount - 1);
        recentFilter_.order = std::clamp(order, 0, 1);
    }
    if (recentFilter_.datePreset == kThisSeason && season_.empty()) recentFilter_.datePreset = -1;
}

void UILandingPage::saveFilters() const {
    if (gCaptureRun) return;
    char text[64];
    std::snprintf(text, sizeof(text), "v2,%d,%d,%d,%d,%d", recentFilter_.kind, recentFilter_.tier,
                  recentFilter_.minKey, recentFilter_.datePreset, recentFilter_.order);
    auto& cache = SettingsCache::instance();
    if (cache.get().recentFilters == text) return;
    cache.get().recentFilters = text;
    cache.markDirty();
}

void UILandingPage::renderNoMatches(const Layout& layout, ImVec2 pos) {
    const float s = layout.scale;
    const float lineH = 40.0f * s;
    const float textY = pos.y + (lineH - awlui::LineHeight(TextRole::Body)) * 0.5f;
    // On the defaults it is the season that hides them, as for everyone when a
    // new one starts: going back to the defaults would change nothing
    const bool onlySeason = !filtersApplied_ && recentFilter_.datePreset == kThisSeason;
    const char* text = onlySeason ? L("home.season_empty") : L("home.filter_empty");
    awlui::TextAt(ImVec2(pos.x + 12.0f * s, textY), TextRole::Secondary, text);
    awlui::MoveTo(ImVec2(pos.x + 12.0f * s + awlui::TextWidth(TextRole::Secondary, text) + 12.0f * s, textY));
    if (!onlySeason) {
        if (awlui::Button(L("home.filter_clear_all"), awlui::ButtonVariant::Link)) clearFilters();
    } else if (awlui::Button(L("home.season_older"), awlui::ButtonVariant::Link)) {
        recentFilter_.datePreset = -1;
        saveFilters();
        rebuildRecent();
        scrollRecentToTop_ = true;
    }
}

void UILandingPage::renderFirstRun(const Layout& layout) {
    const float s = layout.scale;
    const ImVec2 o = layout.origin;
    const float left = o.x + layout.listLeft;
    const float width = std::min(layout.listRight - layout.listLeft, 820.0f * s);
    float y = o.y + layout.contentTop + 40.0f * s;

    // The user's own install, read once when this shows
    if (!setupProbed_) {
        setup_ = probeSetup(awow::combatLogsFolder());
        setupProbed_ = true;
    }

    awlui::TextAt(ImVec2(left, y), TextRole::Display, L("home.start_title"));
    y += awlui::LineHeight(TextRole::Display) + 12.0f * s;
    awlui::MoveTo(ImVec2(left, y));
    y += awlui::Paragraph(TextRole::Secondary, L("home.start_sub"), width, 22.0f * s) + 32.0f * s;

    awlui::LineH(ImVec2(left, y), width);
    awlui::MoveTo(ImVec2(left, y));
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    const float stepH = 64.0f * s;

    // 1. Advanced Combat Logging, from the newest log in the folder
    using State = awlui::SetupState;
    const State aclState = setup_.advancedLogging == SetupProbe::Logging::On  ? State::Good
                         : setup_.advancedLogging == SetupProbe::Logging::Off ? State::Bad
                                                                              : State::Unknown;
    const char* aclText = setup_.advancedLogging == SetupProbe::Logging::On  ? L("home.state_on")
                        : setup_.advancedLogging == SetupProbe::Logging::Off ? L("home.state_off")
                        : setup_.newestLog.empty()                           ? L("home.state_no_log")
                                                                             : L("home.state_unknown");
    awlui::SetupStep(1, L("home.step_acl"), L("home.step_acl_where"), nullptr, false, aclState, aclText, width, stepH,
                     0.0f);

    // 2. /combatlog in game, which can't be checked from here
    awlui::SetupStep(2, L("home.step_slash"), L("home.step_slash_detail"), "/combatlog", false, State::None, nullptr,
                     width, stepH, 0.0f);

    // 3. The Logs folder, which can be pointed somewhere else
    const std::string folder = setup_.folder.empty() ? std::string(L("home.state_not_found"))
                                                     : setup_.folder.string();
    const char* folderAction = setup_.folderFound ? L("home.change") : L("home.choose_folder");
    const awlui::ButtonVariant folderVariant =
        setup_.folderFound ? awlui::ButtonVariant::Ghost : awlui::ButtonVariant::Secondary;
    const ImVec2 folderAt = awlui::SetupStep(
        3, L("home.step_folder"), folder.c_str(), nullptr, true, setup_.folderFound ? State::Good : State::Bad,
        setup_.folderFound ? L("home.state_found") : L("home.state_not_found"), width, stepH,
        awlui::ButtonWidth(folderAction, awlui::ButtonSize::Md, false, false, folderVariant));
    const ImVec2 afterFolder = awlui::Cursor();
    awlui::MoveTo(folderAt);
    if (awlui::Button(folderAction, folderVariant)) {
        // The app asks, saves the folder and comes back here, which reads
        // the install again
        result_.choice = LandingPageChoice::ChooseLogsFolder;
    }
    awlui::MoveTo(afterFolder);

    // 4. The newest log, with the one amber button on the page
    if (!setup_.newestLog.empty()) {
        const std::string detail = setup_.newestLog.filename().string() + " \xC2\xB7 " +
                                   LF("home.size_mb", static_cast<int>(setup_.newestSize / (1024 * 1024))) +
                                   " \xC2\xB7 " + RecentFights::shortDate(setup_.newestModifiedMs) + " " +
                                   RecentFights::clockTime(setup_.newestModifiedMs);
        const ImVec2 openAt = awlui::SetupStep(
            4, L("home.step_newest"), detail.c_str(), nullptr, true, State::None, nullptr, width, stepH,
            awlui::ButtonWidth(L("home.open_this_log"), awlui::ButtonSize::Md, true));
        const ImVec2 afterNewest = awlui::Cursor();
        awlui::MoveTo(openAt);
        if (awlui::Button(L("home.open_this_log"), awlui::ButtonVariant::Primary, awlui::ButtonSize::Md, ImVec2(0, 0),
                          awlui::icons::Folder)) {
            result_.choice = LandingPageChoice::LocalFile;
            result_.localFilePath = setup_.newestLog.string();
        }
        awlui::MoveTo(afterNewest);
    } else {
        awlui::SetupStep(4, L("home.step_newest"), L("home.no_logs_yet"), nullptr, false, State::None, nullptr, width,
                         stepH, 0.0f);
    }
    awlui::PopSpacing();

    const ImVec2 after = awlui::Cursor();
    awlui::TextAt(ImVec2(left + 32.0f * s, after.y + 12.0f * s), TextRole::Muted, L("home.or_paste"));
}

void UILandingPage::renderRecentList(const Layout& layout) {
    const float s = layout.scale;
    const ImVec2 o = layout.origin;
    const float left = o.x + layout.listLeft;
    const float right = o.x + layout.listRight;
    const float listTop = o.y + layout.listTop;
    const float listWidth = right - left;

    // Columns narrow with the window, then drop: duration below 760 wide,
    // the result word below a 760 list (the length takes its colour)
    const float w = layout.width / s;
    awlui::FightRowColumns columns;
    columns.badge = badgeColumn_;
    columns.count = countColumn_;
    columns.strip = (w >= 1440.0f ? 248.0f : (listWidth / s >= 760.0f ? 160.0f : 120.0f)) * s;
    columns.duration = w >= 760.0f ? 48.0f * s : 0.0f;
    columns.result = listWidth / s >= 760.0f ? resultColumn_ : 0.0f;
    columns.time = timeColumn_;
    // Every player gets a mark, and every row's blocks line up: the damage
    // block starts past the widest tank and healer block. Narrow lists get
    // smaller marks rather than fewer.
    if (recent_.widestDamage() + recent_.widestSupport() > 0) {
        columns.groupSmall = listWidth / s < 760.0f;
        columns.groupLeft = awlui::ColourMarksWidth(recent_.widestSupport(), columns.groupSmall);
        columns.group = columns.groupLeft + awlui::GroupMarksGap() +
                        awlui::ColourMarksWidth(std::max(recent_.widestDamage(), 1), columns.groupSmall);
    }

    // Column labels over the rows
    awlui::MoveTo(ImVec2(left, o.y + layout.headerTop));
    awlui::FightRowLabels labels;
    const bool byEncounter = recentFilter_.order == 1;
    labels.fight = byEncounter ? L("home.col_when") : L("home.col_fight");
    labels.group = L("home.col_group");
    labels.pulls = L("common.pulls");
    labels.result = L("home.col_result");
    labels.length = L("common.length");
    labels.played = L("home.col_played");
    awlui::FightRowHeader(columns, labels, listWidth, 28.0f * s);

    awlui::MoveTo(ImVec2(left, listTop));
    // Scrolls with the wheel; the fade at the bottom says there is more
    awlui::BeginArea("##recent", ImVec2(listWidth, o.y + layout.bottom - listTop));
    if (scrollRecentToTop_) {
        awlui::SetAreaScroll(0.0f);
        scrollRecentToTop_ = false;
    }
    // Filters that keep nothing say so, with a way out
    if (recent_.empty()) {
        renderNoMatches(layout, ImVec2(left, listTop));
        awlui::EndArea();
        return;
    }
    // Rows and day headers sit edge to edge
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));

    const auto& rows = recent_.rows();
    const auto& days = recent_.days();

    // Bosses start collapsed, so a season's worth fits on one screen; an
    // open one gets room around it
    awlui::GroupedList::Heights heights;
    heights.heading = byEncounter ? layout.rowHeight : layout.dayHeight;
    heights.collapsedHeading = layout.rowHeight - 4.0f * s;
    heights.row = layout.rowHeight;
    heights.gap = byEncounter ? 8.0f * s : 0.0f;
    list_.setGroups(groupKeys_, groupRows_, heights, byEncounter);

    int hoveredRow = -1;
    awlui::FightRowResult hovered;
    int first = 0;
    int last = -1;
    list_.visible(awlui::AreaScroll(), awlui::AreaHeight(), &first, &last);
    for (int item = first; item <= last; ++item) {
        awlui::MoveToInArea(ImVec2(0.0f, list_.top(item)));
        const awlui::GroupedList::Item& entry = list_.item(item);
        const RecentDay& day = days[entry.group];
        if (entry.heading()) {
            if (byEncounter) {
                const bool open = list_.open(entry.group);
                char id[32];
                std::snprintf(id, sizeof(id), "##group%d", entry.group);
                if (awlui::GroupHeader(id, day.header.c_str(), day.summary.c_str(), columns, listWidth,
                                       open ? heights.heading : heights.collapsedHeading, open)) {
                    list_.toggle(entry.group);
                }
            } else {
                awlui::ListDayHeader(day.header.c_str(), day.summary.c_str(), heights.heading);
            }
            continue;
        }
        const int i = day.first + entry.row;
        const RecentRow& row = rows[i];
        // Under a boss's heading the row says when instead of the name
        awlui::FightRowData data = RecentFights::rowData(row, byEncounter);
        if (cleanupOpen_ && purgePreview_.count(row.source == RecentRow::Source::LocalLog ? row.logPath
                                                                                           : row.reportCode)) {
            data.dimmed = true;
            data.edge = T::Danger;
        }

        // The visible part is the name, so a row can be found by it
        char id[160];
        std::snprintf(id, sizeof(id), "%s##recent%d", row.name.c_str(), i);
        const bool picking = pick_ != PickPurpose::None;
        const char* pickLabel = L(pick_ == PickPurpose::Package ? "pick.act_package" : "common.use_as_reference");
        const awlui::FightRowResult picked =
            picking ? awlui::FightRow(id, data, listWidth, layout.rowHeight, columns, pickLabel, false)
                    : awlui::FightRow(id, data, listWidth, layout.rowHeight, columns, L("home.replay"));
        if (picking && picked.action != awlui::FightRowAction::None) {
            // A row takes its best pull, a bar that pull
            const int pull = picked.action == awlui::FightRowAction::OpenPull ? picked.pull : row.bestIndex;
            const LandingPageChoice choice = pick_ == PickPurpose::Package ? LandingPageChoice::PackageForAnalysis
                                                                           : LandingPageChoice::PrepareMentor;
            pick_ = PickPurpose::None;
            openRecentRow(row, pull, choice);
            break;
        }
        switch (picked.action) {
            case awlui::FightRowAction::Open:
            case awlui::FightRowAction::Replay:
                openRecentRow(row, row.bestIndex, LandingPageChoice::CachedFight);
                break;
            case awlui::FightRowAction::OpenPull:
                openRecentRow(row, picked.pull, LandingPageChoice::CachedFight);
                break;
            case awlui::FightRowAction::Menu:
                menuRow_ = i;
                menuAnchorMin_ = picked.menuMin;
                menuAnchorMax_ = picked.menuMax;
                awlui::OpenMenu("##row_menu");
                break;
            case awlui::FightRowAction::None:
                break;
        }
        if (picked.hoveredPull >= 0 || picked.bodyHovered) {
            hoveredRow = i;
            hovered = picked;
        }
    }
    // The list's full height, so it scrolls over every row
    awlui::MoveToInArea(ImVec2(0.0f, list_.height()));
    awlui::Reserve(ImVec2(0.0f, 0.0f));
    awlui::PopSpacing();

    // A bar's tooltip at once; the row's after a moment, saying which pull
    // a click opens
    if (hoveredRow >= 0 && hovered.hoveredPull >= 0) {
        const RecentRow& row = rows[hoveredRow];
        const int pull = hovered.hoveredPull;
        const bool keystone = row.keystone > 0;
        const bool kill = row.pulls[pull].kill;
        char title[96];
        std::snprintf(title, sizeof(title), L("home.pull_tip"), pull + 1);
        const char* outcome = L(pullResultKey(keystone, kill));
        if (awlui::BeginRichTooltipNow()) {
            awlui::Text(TextRole::Subheading, "%s · %s", title, outcome);
            const std::string length = awlui::format::formatDuration(row.pulls[pull].durationMs);
            if (row.pullStartedAtMs[pull] > 0) {
                awlui::Text(TextRole::Number, "%s · %s", length.c_str(),
                            RecentFights::clockTime(row.pullStartedAtMs[pull]).c_str());
            } else {
                awlui::Text(TextRole::Number, "%s", length.c_str());
            }
            awlui::Muted(pick_ == PickPurpose::Reference ? L("pick.bar_reference")
                         : pick_ == PickPurpose::Package  ? L("pick.bar_package")
                                                           : L("home.pull_click"));
            if (!row.pulls[pull].ready) awlui::Muted(L("home.downloads_first"));
            awlui::EndRichTooltip();
        }
    } else if (hoveredRow >= 0 && hovered.bodyTooltip && hovered.groupHovered && columns.group > 0.0f) {
        // The group by role, or why it isn't known
        const RecentRow& row = rows[hoveredRow];
        if (awlui::BeginRichTooltipNow()) {
            const auto count = [&row](int line) { return static_cast<int>(row.group[line].size()); };
            if (count(0) + count(1) + count(2) + count(3) == 0) {
                awlui::Text(TextRole::Body, "%s", L("home.group_unknown"));
            } else {
                awlui::Text(TextRole::Subheading, L("home.group_counts"), count(0), count(1), count(2), count(3));
                if (row.multiSpec > 0) awlui::Text(TextRole::Secondary, L("home.group_unknown_specs"), row.multiSpec);
                awlui::Muted(L("home.group_which"));
            }
            awlui::EndRichTooltip();
        }
    } else if (hoveredRow >= 0 && hovered.bodyTooltip) {
        const RecentRow& row = rows[hoveredRow];
        if (awlui::BeginRichTooltipNow()) {
            const char* does = pick_ == PickPurpose::Reference ? "pick.bar_reference"
                               : pick_ == PickPurpose::Package ? "pick.bar_package"
                               : row.keystone > 0 ? (row.success ? "home.replays_completed" : "home.replays_latest_run")
                               : row.success                   ? "home.replays_kill"
                                                               : "home.replays_latest";
            awlui::Text(TextRole::Body, "%s", L(does));
            // The word its column has no room for
            if (columns.result <= 0.0f) awlui::Text(TextRole::Secondary, "%s", row.result.c_str());
            if (row.metadataOnly) awlui::Muted(L("home.downloads_first"));
            awlui::EndRichTooltip();
        }
    }

    renderRowMenu();

    // More below: fade the last rows into the page
    awlui::FadeAreaBottom(32.0f * s, T::Surface0);

    awlui::EndArea();
}

void UILandingPage::openRecentRow(const RecentRow& row, int pull, LandingPageChoice choice) {
    if (row.source == RecentRow::Source::LocalLog) {
        if (row.missing || pull < 0 || pull >= static_cast<int>(row.pullStartMs.size())) return;
        // The same choices, for a log on disk
        switch (choice) {
            case LandingPageChoice::PrepareMentor: choice = LandingPageChoice::PrepareMentorLocal; break;
            case LandingPageChoice::PackageForAnalysis: break;
            default:                               choice = LandingPageChoice::RecentLog; break;
        }
        result_.choice = choice;
        result_.localFilePath = row.logPath;
        result_.localPullStartMs = row.pullStartMs[pull];
        return;
    }
    if (pull < 0 || pull >= static_cast<int>(row.fightIds.size())) return;
    result_.choice = choice;
    result_.cachedReportCode = row.reportCode;
    result_.cachedFightId = row.fightIds[pull];
}

void UILandingPage::removeRecentLog(const std::string& path) {
    fightIndex_.remove(path);
    fightIndex_.save();
    // Rebuilt from the store as it is now, next frame
    textLocale_ = -1;
    menuRow_ = -1;
}

void UILandingPage::renderRowMenu() {
    if (menuRow_ < 0 || menuRow_ >= static_cast<int>(recent_.rows().size())) return;
    if (!awlui::BeginMenuPopup("##row_menu", menuAnchorMin_, menuAnchorMax_, awlui::MenuAlign::Right)) return;
    const RecentRow& row = recent_.rows()[menuRow_];
    const bool fromLog = row.source == RecentRow::Source::LocalLog;
    if (fromLog && row.missing) {
        // A moved log is found again through the file dialog, and its old
        // entry goes; opening it records it afresh
        if (awlui::MenuItem(L("menu.locate_file"))) {
            removeRecentLog(row.logPath);
            result_.choice = LandingPageChoice::LocalFile;
        }
        if (awlui::MenuItem(L("menu.remove_from_list"))) removeRecentLog(row.logPath);
        awlui::EndMenuPopup();
        return;
    }

    if (awlui::MenuItem(L("common.use_as_reference"))) {
        openRecentRow(row, row.bestIndex, LandingPageChoice::PrepareMentor);
    }
    // A reference for this boss, matched by name like the list's groups
    int reference = -1;
    for (size_t i = 0; i < referenceLines_.size() && reference < 0; ++i) {
        if (referenceLines_[i].encounter == row.name) reference = static_cast<int>(i);
    }
    if (awlui::MenuItem(L("menu.compare_with_reference"), nullptr, reference >= 0,
                        reference >= 0 ? nullptr : L("menu.compare_needs_ref"))) {
        openCompare(reference);
    }
    awlui::MenuSeparator();
    if (fromLog) {
        if (awlui::MenuItem(L("common.show_in_folder"))) BrowserHelper::showInFolder(row.logPath);
        if (awlui::MenuItem(L("menu.remove_from_list"))) removeRecentLog(row.logPath);
    } else if (awlui::MenuItem(L("menu.open_on_wcl"), nullptr, true, nullptr, awlui::MenuItemStyle::External)) {
        BrowserHelper::openUrl(std::string("https://") + warcraftlogs::site::host() + "/reports/" + row.reportCode +
                               "#fight=" + std::to_string(row.fightIds[row.bestIndex]));
    }
    awlui::EndMenuPopup();
}

// --- Tools -------------------------------------------------------------------

void UILandingPage::renderTools(const Layout& layout) {
    const float s = layout.scale;
    const ImVec2 o = layout.origin;
    const float top = o.y + layout.contentTop + 20.0f * s;

    // A rule between the list and the tools, the full height of the page
    const float ruleX = o.x + layout.toolsLeft - 24.0f * s;
    awlui::LineV(ImVec2(ruleX, o.y + layout.contentTop), layout.bottom - layout.contentTop);

    // The column scrolls on its own when it doesn't fit; the page never does
    awlui::MoveTo(ImVec2(o.x + layout.toolsLeft, top));
    awlui::BeginArea("##Tools", ImVec2(layout.tools, o.y + layout.bottom - top));
    toolsSections(layout.tools);
    awlui::EndArea();
}

void UILandingPage::toolsSections(float width) {
    const float s = awlui::Scale();
    awlui::PushSpacing(ImVec2(8.0f * s, 8.0f * s));
    toolsReferences(width);
    awlui::Gap(24.0f * s);
    toolsPreview(width);
    awlui::Gap(24.0f * s);
    toolsOverlay(width);
    awlui::Gap(24.0f * s);
    toolsExport(width);
    awlui::Gap(24.0f * s);
    toolsCleanup(width);
    awlui::PopSpacing();
}

void UILandingPage::toolsReferences(float width) {
    const float s = awlui::Scale();
    const bool haveReferences = referenceCount_ > 0;
    awlui::SectionCaption(L("home.refs"), nullptr, T::TextMuted, width);

    // The three most recently used, by name in their class colour; clicking
    // one compares a pull against it. All of them are a click away.
    constexpr size_t kShown = 3;
    for (size_t shown = 0; shown < std::min(kShown, referencesByUse_.size()); ++shown) {
        const int i = referencesByUse_[shown];
        const ReferenceLine& line = referenceLines_[i];
        awlui::PushId(i);
        const ImVec2 min = awlui::Cursor();
        const float height = 28.0f * s;
        if (awlui::HitArea("##reference", ImVec2(width, height))) {
            openCompare(i);
        }
#if AWOWLAB_UI_CAPTURE
        imgui_item_log::labelLastItem(line.name.c_str());
#endif
        if (awlui::LastItemHovered()) {
            awlui::FillRect(ImVec2(min.x - 8.0f * s, min.y), ImVec2(min.x + width + 8.0f * s, min.y + height),
                            T::Surface1);
        }
        const float textY = min.y + (height - awlui::LineHeight(TextRole::Subheading)) * 0.5f;
        awlui::TextAt(ImVec2(min.x, textY), TextRole::Subheading, line.name.c_str(), width,
                      awlui::ToColour(line.colour));
        const float detailX = min.x + awlui::TextWidth(TextRole::Subheading, line.name.c_str()) + 8.0f * s;
        awlui::TextAt(ImVec2(detailX, min.y + (height - awlui::LineHeight(TextRole::Muted)) * 0.5f), TextRole::Muted,
                      line.detail.c_str(), min.x + width - detailX);
        awlui::PopId();
    }
    if (!haveReferences) {
        awlui::Paragraph(TextRole::Muted, L("home.refs_empty"), width, 20.0f * s);
    } else {
        // Every reference, grouped by boss, in the Compare view
        const std::string count = std::to_string(referenceLines_.size());
        if (awlui::ActionRow("##all_refs", L("home.refs_all"), width, true, nullptr, view_ == HomeView::Compare,
                             count.c_str())) {
            openCompare(referencesByUse_.empty() ? 0 : referencesByUse_.front());
        }
        awlui::Gap(4.0f * s);
    }

    // Compare against one, or add another
    awlui::BeginDisabled(!haveReferences);
    if (awlui::Button(L("common.compare_a_pull"))) openCompare(compareRef_);
    awlui::EndDisabled();
    if (!haveReferences) awlui::ItemTooltip(L("home.needs_reference"));
    awlui::SameLineGap(8.0f * s);
    awlui::BeginDisabled(!haveReferences);
    if (awlui::Button(L("common.watch_live"), awlui::ButtonVariant::Ghost)) openCompare(compareRef_);
    awlui::EndDisabled();

    const char* addLabel = haveReferences ? L("home.add_reference") : L("common.save_a_reference");
    if (awlui::Button(addLabel, awlui::ButtonVariant::Ghost, awlui::ButtonSize::Md, ImVec2(0, 0), nullptr, true)) {
        awlui::OpenMenu("##PrepareSource");
    }
    renderPrepareSourceMenu();
}

void UILandingPage::toolsPreview(float width) {
    awlui::SectionCaption(L("home.section_preview"), nullptr, T::TextMuted, width);
    if (awlui::ActionRow("##bosspreview", L("preview.title"), width, true, L("home.preview_desc"))) {
        result_.choice = LandingPageChoice::BossPreview;
    }
    if (awlui::ActionRow("##progress", L("progress.title"), width, true, L("progress.home_desc"), false, nullptr, L("common.alpha"))) {
        result_.choice = LandingPageChoice::ProgressReport;
    }
    if (awlui::ActionRow("##planner", L("planner.title"), width, true, L("planner.home_desc"), false, nullptr, L("common.alpha"))) {
        result_.choice = LandingPageChoice::FightPlanner;
    }
}

void UILandingPage::toolsOverlay(float width) {
    awlui::SectionCaption(L("home.section_overlay"), nullptr, T::TextMuted, width);
    if (awlui::ActionRow("##overlay", L("home.launch_overlay"), width, true, L("home.overlay_desc"))) {
        result_.choice = LandingPageChoice::OverlayMode;
    }
}

void UILandingPage::toolsExport(float width) {
    awlui::SectionCaption(L("home.section_export"), nullptr, T::TextMuted, width);
    // Picks a fight from the list; clicking it again stops picking
    const bool packaging = pick_ == PickPurpose::Package;
    if (awlui::ActionRow("##package", L("common.package_a_fight_for_ai"), width, true, L("home.package_desc"), packaging)) {
        pick_ = packaging ? PickPurpose::None : PickPurpose::Package;
        scrollRecentToTop_ = true;
    }
    // Its own view, with every choice and what the run will cost
    if (awlui::ActionRow("##baselines", L("home.baselines_title"), width, true, L("home.baselines_desc"),
                         view_ == HomeView::Baseline)) {
        openBaseline();
    }

}

// --- Footer ------------------------------------------------------------------

void UILandingPage::renderFooter(const Layout& layout) {
    const float s = layout.scale;
    const ImVec2 o = layout.origin;
    const float top = o.y + layout.height - layout.footer;
    const float midY = top + layout.footer * 0.5f;
    const float textH = awlui::LineHeight(TextRole::Caption);
    awlui::FillRect(ImVec2(o.x, top), ImVec2(o.x + layout.width, o.y + layout.height), T::Surface1);
    awlui::LineH(ImVec2(o.x, top + 0.5f), layout.width);

    // Esc to quit, shown as the key
    const float keyH = awlui::LineHeight(TextRole::Subheading) + 4.0f;
    awlui::MoveTo(ImVec2(o.x + layout.margin, midY - keyH * 0.5f));
    awlui::Keycap("Esc");
    const ImVec2 keyMax = awlui::LastItemMax();
    awlui::TextAt(ImVec2(keyMax.x + 8.0f * s, midY - textH * 0.5f), TextRole::Caption,
                  reportStrip_->isOpen() || toolResult_.open ? L("btn.close")
                  : pick_ != PickPurpose::None  ? L("common.cancel")
                  : baselineRun_ && baselineRun_->running() ? L("tool.stop")
                  : view_ != HomeView::List    ? L("common.back")
                                               : L("home.quit"));

    // Right side, from the right edge: update state, version, translate link
    float x = o.x + layout.width - layout.margin;
#if AWOWLAB_ENABLE_UPDATER
    if (!updateInBar_) {
        const std::string label = updateButtonLabel();
        x -= awlui::ButtonWidth(label.c_str(), awlui::ButtonSize::Md, false, false, awlui::ButtonVariant::Link);
        awlui::MoveTo(ImVec2(x, midY - awlui::LineHeight(TextRole::Body) * 0.5f));
        updateButton(label, awlui::ButtonVariant::Link);
        x -= 16.0f * s;
    }
#else
    // Built without the updater; say so where the link would be
    x -= awlui::TextWidth(TextRole::Caption, L("update.disabled_build"));
    awlui::TextAt(ImVec2(x, midY - textH * 0.5f), TextRole::Caption, L("update.disabled_build"), 0.0f,
                  T::TextDisabled);
    x -= 16.0f * s;
#endif
    x -= awlui::TextWidth(TextRole::NumberSmall, awow::VERSION);
    awlui::TextAt(ImVec2(x, midY - awlui::LineHeight(TextRole::NumberSmall) * 0.5f), TextRole::NumberSmall,
                  awow::VERSION);
    x -= 24.0f * s;
    renderAccount(x, midY);
    x = awlui::LastItemMin().x;

    // Translations are the CSV files under AwowLab/data/lang, changed by pull
    // request; English readers have nothing to translate
    if (LocalizationManager::instance().getLocale() != Locale::en_US) {
        static const std::string translateUrl =
            std::string(AWOWLAB_PROJECT_URL) + "/blob/HEAD/CONTRIBUTING.md#translations";
        x -= 24.0f * s + awlui::ExternalLinkWidth(L("home.help_translate"));
        awlui::MoveTo(ImVec2(x, midY - awlui::LineHeight(TextRole::Body) * 0.5f));
        if (awlui::ExternalLink(L("home.help_translate"), L("landing.translate_hint"))) {
            BrowserHelper::openUrl(translateUrl);
        }
    }

    // ESC exits only from the bare landing page. While a dialog, popup or
    // text field is up, ESC belongs to that and closing it must not quit.
    const bool landingDialogOpen = stripOpenAtStart_;
    if (!landingDialogOpen && awlui::KeyPressed(ImGuiKey_Escape)) {
        // Esc leaves a pick or the Compare view first, then the app
        if (pick_ != PickPurpose::None) {
            pick_ = PickPurpose::None;
        } else if (baselineRun_ && baselineRun_->running()) {
            baselineRun_->stop();
        } else if (view_ != HomeView::List) {
            view_ = HomeView::List;
        } else {
            result_.choice = LandingPageChoice::Exit;
        }
    }
}

void UILandingPage::launchUpdater(const std::string& args) {
#if !AWOWLAB_ENABLE_UPDATER
    // Built without the updater; the buttons that call this are hidden too
    (void)args;
#elif defined(_WIN32)
    char exePath[MAX_PATH];
    GetModuleFileNameA(nullptr, exePath, MAX_PATH);
    std::filesystem::path exeDir = std::filesystem::path(exePath).parent_path();

    // Construct path to updater
    std::filesystem::path updaterPath = exeDir / "updater" / "AwowLabUpdater.exe";

    if (!std::filesystem::exists(updaterPath)) {
        // Updater not found - show a message
        MessageBoxW(nullptr, awow::files::pathFromUtf8(L("update.missing")).c_str(), L"AwowLab",
                    MB_OK | MB_ICONINFORMATION);
        return;
    }

    // Launch updater with specified arguments
    STARTUPINFOA si = {};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {};

    std::string cmdLine = "\"" + updaterPath.string() + "\" " + args;

    if (CreateProcessA(
        nullptr,
        cmdLine.data(),
        nullptr,
        nullptr,
        FALSE,
        0,
        nullptr,
        exeDir.string().c_str(),
        &si,
        &pi
    )) {
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);

        // Signal to exit the application for the update
        result_.choice = LandingPageChoice::ExitForUpdate;
    }
#else
    // Linux/macOS: Not implemented yet
    (void)args;
#endif
}
