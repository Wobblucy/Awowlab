#include "UI/Panels/Navigation/UILandingPage.h"
#include <sstream>
#include <shlobj.h>
#include "Parser/Include/Parser/SpecializationColors.h"
#include "Core/WarcraftLogsSession.h"
#include "Auth/Site.h"
#include "Core/FileDialog.h"
#include "Core/HeroTalents.h"
#include "Core/Tools/BaselineRun.h"
#include "Core/Tools/ToolsFolder.h"
#include "Storage/ResponseCache.h"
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

// --- Season baselines -------------------------------------------------------------

namespace {

constexpr float kFormLabel = 168.0f;
constexpr float kFormRow = 40.0f;
constexpr int kContentKeys = 3;
const char* const kContentLabels[kContentKeys] = {"btn.baseline_dungeon", "common.raid", "btn.baseline_dummy"};
const char* const kContentTips[kContentKeys] = {"tooltip.baseline_dungeon", "tooltip.baseline_raid",
                                                "tooltip.baseline_dummy"};

}  // namespace

std::string UILandingPage::toolsFolder() const {
    return awow::toolsFolder();
}

void UILandingPage::openBaseline() {
    view_ = HomeView::Baseline;
    pick_ = PickPurpose::None;
    if (baselineRun_ && (baselineRun_->running() || baselineProgress_.finished)) {
        baselineShowRun_ = true;
        return;
    }
    baselineShowRun_ = false;
    awow::HeroTalents::instance().load(awow::getExecutableDirectory() + "data");
    if (baselineClasses_.empty()) {
        baselineClasses_ = awow::baseline::classNames();
        for (const std::string& name : baselineClasses_) {
            const auto specs = awow::baseline::specsOfClass(name);
            baselineClassColours_.push_back(
                awlui::ToColour(specs.empty() ? IM_COL32_WHITE : specColour(specs.front())));
        }
    }
    // The last choice, else the newest reference's spec, else the first class
    uint16_t specId = 0;
    std::string hero;
    int content = 0;
    const std::string& last = SettingsCache::instance().get().baselineLast;
    if (!last.empty()) {
        std::istringstream in(last);
        std::string part;
        if (std::getline(in, part, ',')) specId = static_cast<uint16_t>(std::atoi(part.c_str()));
        std::getline(in, hero, ',');
        if (std::getline(in, part, ',')) content = std::clamp(std::atoi(part.c_str()), 0, kContentKeys - 1);
    } else if (!referenceLines_.empty()) {
        specId = referenceLines_.front().specId;
    }
    baselineClass_ = 0;
    if (specId != 0) {
        const char* cls = parser::getClassName(specId);
        for (size_t i = 0; cls && i < baselineClasses_.size(); ++i) {
            if (baselineClasses_[i] == cls) baselineClass_ = static_cast<int>(i);
        }
    }
    baselineContent_ = content;
    baselineSpecs_ = awow::baseline::specsOfClass(baselineClasses_[baselineClass_]);
    baselineSpec_ = 0;
    for (size_t i = 0; i < baselineSpecs_.size(); ++i) {
        if (baselineSpecs_[i] == specId) baselineSpec_ = static_cast<int>(i);
    }
    baselineHero_ = -1;
    baselineTrees_.clear();
    baselineChanged();
    for (size_t i = 1; i < baselineTrees_.size(); ++i) {
        if (baselineTrees_[i] == hero) baselineHero_ = static_cast<int>(i);
    }
    baselineChanged();
}

// After any choice: the spec and hero lists for the class, the plan, and the
// choice remembered for next time
void UILandingPage::baselineChanged() {
    baselineSpecs_ = awow::baseline::specsOfClass(baselineClasses_[baselineClass_]);
    baselineSpecNames_.clear();
    for (uint16_t id : baselineSpecs_) baselineSpecNames_.push_back(parser::getSpecName(id));
    baselineSpec_ = std::clamp(baselineSpec_, 0, std::max(0, static_cast<int>(baselineSpecs_.size()) - 1));
    const uint16_t specId = baselineSpecs_.empty() ? 0 : baselineSpecs_[baselineSpec_];

    const std::vector<std::string> trees = awow::HeroTalents::instance().treesForSpec(specId);
    std::vector<std::string> list{L("baseline.hero_any")};
    list.insert(list.end(), trees.begin(), trees.end());
    if (list != baselineTrees_) {
        baselineTrees_ = std::move(list);
        // A single tree by default: mixing two averages playstyles nobody uses
        baselineHero_ = baselineTrees_.size() > 1 ? 1 : 0;
    }
    baselineHero_ = std::clamp(baselineHero_, 0, static_cast<int>(baselineTrees_.size()) - 1);

    const std::string hero = baselineHero_ > 0 ? baselineTrees_[baselineHero_] : std::string();
    const auto content = static_cast<awow::baseline::Content>(baselineContent_);

    // The encounters this content has this season; the one chosen is kept
    // by id across a change of content, else it goes back to all of them
    const int32_t chosenId = baselineEncounter_ > 0 && baselineEncounter_ <= static_cast<int>(baselineEncounters_.size())
                                 ? baselineEncounters_[baselineEncounter_ - 1].id
                                 : 0;
    baselineEncounters_ = awow::baseline::seasonEncounters(content);
    baselineEncounterNames_ = {L("baseline.encounter_all")};
    baselineEncounter_ = 0;
    for (size_t i = 0; i < baselineEncounters_.size(); ++i) {
        baselineEncounterNames_.push_back(baselineEncounters_[i].name);
        if (baselineEncounters_[i].id == chosenId) baselineEncounter_ = static_cast<int>(i) + 1;
    }

    baselineChoice_ = awow::baseline::choiceFor(specId, hero, content);
    if (baselineEncounter_ > 0) baselineChoice_.encounterId = baselineEncounters_[baselineEncounter_ - 1].id;
    baselinePlan_ = awow::baseline::plan(baselineChoice_);

    auto& cache = SettingsCache::instance();
    const std::string last = std::to_string(specId) + "," + hero + "," + std::to_string(baselineContent_);
    if (cache.get().baselineLast != last) {
        cache.get().baselineLast = last;
        cache.markDirty();
    }
}

void UILandingPage::pollBaseline() {
    if (seasonRebuild_.valid() &&
        seasonRebuild_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const std::string error = seasonRebuild_.get();
        seasonNoteBad_ = !error.empty();
        seasonNote_ = error.empty() ? std::string(L("baseline.rebuilt"))
                    : awow::isSignInError(error) ? std::string(L("baseline.rebuild_sign_in"))
                                                 : LF("baseline.rebuild_failed", error.c_str());
        season_ = currentSeasonFights();
        if (view_ == HomeView::Baseline) baselineChanged();
    }
    if (baselineRun_ && !baselineRun_->running() && baselineProgress_.finished &&
        baselineProgress_.failure == awow::baseline::Failure::Paused && view_ == HomeView::Baseline &&
        static_cast<int64_t>(std::time(nullptr)) >= baselineProgress_.resumeAt) {
        startBaselineRun();
    }
    const std::string shownPlayer = baselineProgress_.currentPlayer;
    if (!baselineRun_ || !baselineRun_->poll(baselineProgress_)) return;
    if (baselineProgress_.currentPlayer != shownPlayer) newNames_.push_back(baselineProgress_.currentPlayer);
    // Points are added to the hour's tally here, on the page's thread
    const int64_t now = static_cast<int64_t>(std::time(nullptr));
    if (baselineProgress_.pointsResetAt > 0) awow::setWclPointsResetAt(baselineProgress_.pointsResetAt, now);
    if (baselineProgress_.pointsSpent > 0) awow::addWclPointUsage(baselineProgress_.pointsSpent, now);
    if (!baselineProgress_.finished || baselineEndedAt_ > 0.0) return;
    baselineEndedAt_ = awlui::Now();
    showBaselineResult();
}

// The finished run's result, in the strip under the bar
void UILandingPage::showBaselineResult() {
    using awow::baseline::Failure;
    const auto& p = baselineProgress_;
    toolResult_ = ToolResult{};
    toolResult_.open = true;
    toolResult_.caption = L("home.baselines_title");
    toolResult_.ok = p.failure == Failure::None;
    switch (p.failure) {
        case Failure::None: {
            toolResult_.path = p.zipPath;
            toolResult_.file = awlui::format::fileName(p.zipPath);
            char size[32];
            std::snprintf(size, sizeof(size), "%.1f MB", static_cast<double>(p.zipBytes) / (1024.0 * 1024.0));
            toolResult_.status = LF("baseline.done", p.fights, size);
            break;
        }
        case Failure::Stopped:
            toolResult_.status = LF("baseline.stopped", p.pullsDone, p.pullsTotal);
            break;
        case Failure::SignIn: toolResult_.status = L("baseline.err_sign_in"); break;
        case Failure::Network: toolResult_.status = LF("tool.err_network", p.detail.c_str()); break;
        case Failure::NoSeason:
            toolResult_.status = L(baselineContent_ == 1 ? "baseline.err_no_raid"
                                   : baselineContent_ == 2 ? "baseline.err_no_dummy"
                                                           : "baseline.err_no_dungeon");
            break;
        case Failure::NoRankings: toolResult_.status = L("baseline.err_no_rankings"); break;
        case Failure::PointsSpent:
            toolResult_.status = LF("baseline.err_points", p.pullsDone, p.pullsTotal);
            break;
        case Failure::Paused:
            // Not a failure: the run view says it and offers Continue
            toolResult_.open = false;
            break;
        case Failure::NoFights: toolResult_.status = LF("baseline.err_no_fights", p.pullsTotal); break;
        case Failure::Write: toolResult_.status = LF("tool.err_write", p.detail.c_str()); break;
    }
}

void UILandingPage::renderToolStrip(const Layout& layout) {
    if (!toolResult_.open) return;
    const ImVec2 o = layout.origin;
    const ImVec2 min(o.x, o.y + layout.bar);
    const ImVec2 max(o.x + layout.width, o.y + layout.bar + layout.strip);
    const bool fromBaseline = toolResult_.caption == L("home.baselines_title");
    const bool stopped = fromBaseline && baselineProgress_.failure == awow::baseline::Failure::Stopped;
    const ImVec4 edge = toolResult_.ok ? T::Success : stopped ? T::BorderStrong : T::Danger;
    awlui::BarStrip(min, max, &edge);

    awlui::StripContent content;
    content.caption = toolResult_.caption.c_str();
    content.contentX = std::max(pasteTextX_, o.x + layout.margin +
                                                 awlui::TextWidth(TextRole::Caption, content.caption) + 24.0f * layout.scale);
    if (!toolResult_.file.empty()) content.code = toolResult_.file.c_str();
    content.status = toolResult_.status.c_str();
    content.statusColour = toolResult_.ok ? T::TextSecondary : stopped ? T::TextSecondary : T::Danger;
    awlui::StripButton buttons[1];
    if (toolResult_.ok) {
        buttons[0] = {L("common.show_in_folder"), awlui::ButtonVariant::Secondary};
    } else {
        buttons[0] = {L(stopped ? "tool.start_again" : "common.try_again"), awlui::ButtonVariant::Secondary};
    }
    content.buttons = buttons;
    content.buttonCount = 1;
    content.closeTooltip = L("btn.close");
    const awlui::StripResult result = awlui::StripLine("##tool_strip", min, max, layout.margin, content);
    if (result.closed) toolResult_.open = false;
    if (result.pressed == 0) {
        if (toolResult_.ok) {
            BrowserHelper::showInFolder(toolResult_.path);
        } else if (fromBaseline) {
            toolResult_.open = false;
            openBaseline();
            baselineShowRun_ = false;
        } else if (toolResult_.again != LandingPageChoice::None) {
            toolResult_.open = false;
            result_.choice = toolResult_.again;
            result_.localFilePath = toolResult_.path;
        } else {
            // Try again: pick a fight again
            toolResult_.open = false;
            pick_ = PickPurpose::Package;
            scrollRecentToTop_ = true;
        }
    }
}

void UILandingPage::renderBaseline(const Layout& layout) {
    const float s = layout.scale;
    const ImVec2 o = layout.origin;
    const float left = o.x + layout.listLeft;
    const float right = o.x + layout.listRight;
    const float top = o.y + layout.contentTop + 12.0f * s;
    const bool running = baselineRun_ && baselineRun_->running();
    const std::string count = running ? std::string(L("tool.running")) : std::string();
    awlui::BeginDisabled(running);
    const bool back = awlui::ViewBar(L("common.home"), L("home.baselines_title"), count.c_str(),
                                     ImVec2(left, top), right - left, 36.0f * s);
    awlui::EndDisabled();
    if (back) {
        view_ = HomeView::List;
        return;
    }
    const float width = std::min(right - left, 820.0f * s);
    const float bodyTop = top + 36.0f * s + 20.0f * s;
    // A region of its own, so each line starts at the column's left edge
    awlui::MoveTo(ImVec2(left, bodyTop));
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    awlui::BeginArea("##BaselineView", ImVec2(width, o.y + layout.bottom - bodyTop), ImVec2(0.0f, 0.0f), true);
    if (baselineShowRun_) {
        renderBaselineRun(left, width);
    } else {
        renderBaselineForm(left, width);
    }
    awlui::EndArea();
    awlui::PopSpacing();
}

namespace {

// "Mythic+ Season 2 · 8 encounters"
std::string seasonText(const std::string& season, int encounters) {
    return encounters == 1 ? LF("baseline.season_one", season.c_str())
                           : LF("baseline.season_value", season.c_str(), encounters);
}

}  // namespace

void UILandingPage::renderBaselineForm(float left, float width) {
    const float top = awlui::Cursor().y;   // moves as the area scrolls
    const float s = awlui::Scale();
    const float labelW = kFormLabel * s;
    const float rowH = kFormRow * s;
    const float controlH = T::ControlHeight * s;
    awlui::MoveTo(ImVec2(left, top));
    awlui::TextAt(ImVec2(left, top), TextRole::Secondary, L("baseline.lead"), width);
    awlui::MoveTo(ImVec2(left, top + awlui::LineHeight(TextRole::Secondary) + 20.0f * s));

    // The spec
    awlui::SectionCaption(L("baseline.sec_spec"), nullptr, T::TextMuted, width);
    awlui::Gap(4.0f * s);
    bool changed = false;
    ImVec2 at = awlui::FormRow(L("baseline.class"), labelW, width, rowH);
    {
        const ImVec2 back = awlui::Cursor();
        std::vector<const char*> names;
        for (const std::string& name : baselineClasses_) names.push_back(name.c_str());
        awlui::MoveTo(ImVec2(at.x, at.y - controlH * 0.5f));
        if (awlui::TextMenu("##baseline_class", L("baseline.class"), nullptr, &baselineClass_, names.data(),
                            static_cast<int>(names.size()), nullptr, baselineClassColours_.data())) {
            baselineSpec_ = 0;
            changed = true;
        }
        awlui::MoveTo(back);
    }
    const auto tabsRow = [&](const char* label, const std::vector<std::string>& items, int* active) {
        const ImVec2 value = awlui::FormRow(label, labelW, width, rowH);
        const ImVec2 back = awlui::Cursor();
        std::vector<const char*> labels;
        for (const std::string& item : items) labels.push_back(item.c_str());
        const float tabsH = controlH + 8.0f * s;
        awlui::MoveTo(ImVec2(value.x, value.y - tabsH * 0.5f));
        awlui::PushId(label);
        const bool picked = awlui::CountTabs("##tabs", labels.data(), nullptr, static_cast<int>(labels.size()), active);
        awlui::PopId();
        awlui::MoveTo(back);
        return picked;
    };
    changed |= tabsRow(L("baseline.spec"), baselineSpecNames_, &baselineSpec_);
    if (baselineTrees_.size() > 1) {
        changed |= tabsRow(L("baseline.hero"), baselineTrees_, &baselineHero_);
    } else {
        const ImVec2 value = awlui::FormRow(L("baseline.hero"), labelW, width, rowH);
        awlui::TextAt(ImVec2(value.x, value.y - awlui::LineHeight(TextRole::Muted) * 0.5f), TextRole::Muted,
                      L("baseline.hero_unknown"), width - labelW);
    }
    std::vector<std::string> contents;
    for (const char* key : kContentLabels) contents.push_back(L(key));
    changed |= tabsRow(L("baseline.content"), contents, &baselineContent_);
    // One boss or dungeon, or the whole season
    if (baselineEncounterNames_.size() > 1) {
        const ImVec2 value = awlui::FormRow(L("baseline.encounter"), labelW, width, rowH);
        const ImVec2 back = awlui::Cursor();
        std::vector<const char*> names;
        for (const std::string& name : baselineEncounterNames_) names.push_back(name.c_str());
        awlui::MoveTo(ImVec2(value.x, value.y - controlH * 0.5f));
        changed |= awlui::TextMenu("##baseline_encounter", L("baseline.encounter"), nullptr, &baselineEncounter_,
                                   names.data(), static_cast<int>(names.size()));
        awlui::MoveTo(back);
    }
    if (changed) baselineChanged();

    // What the run will do
    awlui::Gap(20.0f * s);
    awlui::SectionCaption(L("baseline.sec_run"), nullptr, T::TextMuted, width);
    awlui::Gap(4.0f * s);
    const awow::baseline::Plan& plan = baselinePlan_;
    const auto factRow = [&](const char* label, const std::string& value, const std::string& muted,
                             const ImVec4& valueColour) {
        const ImVec2 v = awlui::FormRow(label, labelW, width, rowH);
        const float y = v.y - awlui::LineHeight(TextRole::Body) * 0.5f;
        awlui::TextAt(ImVec2(v.x, y), TextRole::Body, value.c_str(), 0.0f, valueColour);
        if (!muted.empty()) {
            awlui::TextAt(ImVec2(v.x + awlui::TextWidth(TextRole::Body, value.c_str()), y), TextRole::Body,
                          muted.c_str(), 0.0f, T::TextMuted);
        }
        return v;
    };

    // The season, and rebuilding its list
    const bool rebuilding = seasonRebuild_.valid();
    std::string seasonValue = plan.haveSeason
                                  ? seasonText(plan.seasonName, baselineEncounters_.empty()
                                                                    ? plan.encounters
                                                                    : static_cast<int>(baselineEncounters_.size()))
                                  : std::string(L("baseline.no_list"));
    std::string seasonMuted = !seasonNote_.empty() ? " \xC2\xB7 " + seasonNote_ : std::string();
    const ImVec2 seasonAt = factRow(L("baseline.season"), seasonValue, rebuilding ? std::string() : seasonMuted,
                                    plan.haveSeason ? T::TextPrimary : T::Warn);
    {
        const ImVec2 back = awlui::Cursor();
        if (rebuilding) {
            const float x = seasonAt.x + awlui::TextWidth(TextRole::Body, seasonValue.c_str()) + 12.0f * s;
            awlui::MoveTo(ImVec2(x, seasonAt.y - awlui::LineHeight(TextRole::Body) * 0.5f));
            awlui::Spinner(L("baseline.rebuilding"), 7.0f * s);
        } else {
            const float w = awlui::ButtonWidth(L("baseline.rebuild"), awlui::ButtonSize::Md, false, false,
                                               awlui::ButtonVariant::Ghost);
            awlui::MoveTo(ImVec2(left + width - w, seasonAt.y - controlH * 0.5f));
            if (awlui::Button(L("baseline.rebuild"), awlui::ButtonVariant::Ghost)) {
                const std::string token = WclSettings::readFrom(SettingsCache::instance().get()).accessToken;
                seasonNote_.clear();
                seasonRebuild_ = std::async(std::launch::async, [token]() {
                    warcraftlogs::WarcraftLogsSession session;
                    session.setCacheEnabled(true, "./wcl_cache");
                    if (!token.empty()) session.setUserAccessToken(token);
                    std::string json;
                    return session.loadWorldZones(seasonZonesPath().string(), true, json, nullptr);
                });
            }
            awlui::ItemTooltip(L("tooltip.baseline_rebuild"));
        }
        awlui::MoveTo(back);
    }

    if (plan.haveSeason) {
        const int toFetch = plan.encounters - plan.rankingsSaved;
        const int pullsToFetch = plan.pulls - plan.pullsSaved;
        factRow(L("common.downloads"),
                toFetch == 1 ? LF("baseline.downloads_one_list", pullsToFetch)
                             : LF("baseline.downloads_value", toFetch, pullsToFetch),
                plan.rankingsSaved + plan.pullsSaved > 0
                    ? LF("baseline.saved_part", plan.rankingsSaved + plan.pullsSaved)
                    : std::string(),
                T::TextPrimary);
        const int used = awow::wclPointUsage(static_cast<int64_t>(std::time(nullptr))).used;
        factRow(L("common.points"),
                plan.points > 0 ? LF("baseline.points_value", plan.points) : std::string(L("baseline.points_none")),
                used > 0 ? LF("baseline.points_used", used) : std::string(), T::TextPrimary);
    }

    // Where the zip goes
    const std::string folder = toolsFolder();
    const ImVec2 saveAt = awlui::FormRow(L("tool.save_to"), labelW, width, rowH + 16.0f * s);
    {
        const ImVec2 back = awlui::Cursor();
        const float changeW = awlui::ButtonWidth(L("home.change"), awlui::ButtonSize::Md, false, false,
                                                 awlui::ButtonVariant::Ghost);
        const float valueW = width - labelW - changeW - 16.0f * s;
        const float lineH = awlui::LineHeight(TextRole::Number);
        awlui::TextAt(ImVec2(saveAt.x, saveAt.y - lineH), TextRole::Number, folder.c_str(), valueW, T::TextPrimary);
        const std::string file = awow::baseline::zipName(baselineChoice_);
        awlui::TextAt(ImVec2(saveAt.x, saveAt.y + 2.0f * s), TextRole::NumberSmall, file.c_str(), valueW,
                      T::TextMuted);
        awlui::MoveTo(ImVec2(left + width - changeW, saveAt.y - controlH * 0.5f));
        if (awlui::Button(L("home.change"), awlui::ButtonVariant::Ghost)) {
            const std::string picked = FileDialog::selectToolsFolder(L("tool.choose_folder"), folder);
            if (!picked.empty()) {
                auto& cache = SettingsCache::instance();
                cache.get().toolsFolder = picked;
                cache.markDirty();
            }
        }
        awlui::MoveTo(back);
    }

    // Start: the page's one amber button
    awlui::Gap(24.0f * s);
    const bool signedIn = reportStrip_->signedIn();
    const bool canStart = plan.haveSeason && !rebuilding && signedIn && !baselineSpecs_.empty();
    awlui::BeginDisabled(!canStart);
    const bool start = awlui::Button(L("common.start"), awlui::ButtonVariant::Primary, awlui::ButtonSize::Md,
                                     ImVec2(0, 0), nullptr, false, "Enter");
    awlui::EndDisabled();
    if (!canStart) {
        awlui::ItemTooltip(!signedIn ? L("baseline.needs_sign_in") : L("baseline.no_list"));
    }
    awlui::SameLineGap(16.0f * s);
    const ImVec2 noteAt = awlui::Cursor();
    const float midY = noteAt.y + controlH * 0.5f;
    if (!signedIn) {
        awlui::TextAt(ImVec2(noteAt.x, midY - awlui::LineHeight(TextRole::Body) * 0.5f), TextRole::Body,
                      L("baseline.needs_sign_in"), 0.0f, T::Warn);
        const float x = noteAt.x + awlui::TextWidth(TextRole::Body, L("baseline.needs_sign_in")) + 12.0f * s;
        awlui::MoveTo(ImVec2(x, noteAt.y));
        if (awlui::Button(L("wcl.sign_in"), awlui::ButtonVariant::Secondary)) reportStrip_->signIn();
    } else {
        awlui::TextAt(ImVec2(noteAt.x, midY - awlui::LineHeight(TextRole::Body) * 0.5f), TextRole::Body,
                      L("tool.stop_note_before"), 0.0f, T::TextMuted);
    }
    const bool enter = canStart && awlui::EnterPressed();
    if ((start || enter) && canStart) startBaselineRun();
}

void UILandingPage::startBaselineRun() {
    const std::string folder = toolsFolder();
    std::error_code error;
    std::filesystem::create_directories(std::filesystem::path(reinterpret_cast<const char8_t*>(folder.c_str())), error);
    if (!baselineRun_) baselineRun_ = std::make_unique<awow::baseline::Run>();
    baselineProgress_ = awow::baseline::Progress{};
    baselineRun_->start(baselineChoice_, folder, WclSettings::readFrom(SettingsCache::instance().get()).accessToken);
    baselineStartedAt_ = awlui::Now();
    baselineEndedAt_ = 0.0;
    baselineShowRun_ = true;
    toolResult_.open = false;
}

void UILandingPage::renderBaselineRun(float left, float width) {
    const float top = awlui::Cursor().y;   // moves as the area scrolls
    const float s = awlui::Scale();
    using awow::baseline::Step;
    using awow::baseline::Failure;
    const auto& p = baselineProgress_;
    const bool running = baselineRun_ && baselineRun_->running();
    const double now = awlui::Now();
    const double elapsed = (baselineEndedAt_ > 0.0 ? baselineEndedAt_ : now) - baselineStartedAt_;
    if (running) awlui::KeepAnimating();

    // Who it's for, and the clock
    const awow::baseline::Choice& c = baselineChoice_;
    const ImVec4 classColour = awlui::ToColour(specColour(c.specId));
    const std::string who = LF("baseline.spec_class", c.specName.c_str(), c.className.c_str());
    awlui::TextAt(ImVec2(left, top), TextRole::Subheading, who.c_str(), 0.0f, classColour);
    std::string rest = " \xC2\xB7 ";
    rest += c.heroTree.empty() ? L("baseline.hero_any") : c.heroTree.c_str();
    rest += " \xC2\xB7 ";
    rest += L(kContentLabels[static_cast<int>(c.content)]);
    if (!p.seasonName.empty()) rest += " \xC2\xB7 " + p.seasonName;
    awlui::TextAt(ImVec2(left + awlui::TextWidth(TextRole::Subheading, who.c_str()),
                         top + (awlui::LineHeight(TextRole::Subheading) - awlui::LineHeight(TextRole::Body)) * 0.5f),
                  TextRole::Body, rest.c_str(), 0.0f, T::TextMuted);
    const std::string clockText = awlui::format::formatDuration(static_cast<int32_t>(elapsed * 1000.0));
    awlui::TextAt(ImVec2(left + width - awlui::TextWidth(TextRole::Number, clockText.c_str()), top), TextRole::Number,
                  clockText.c_str(), 0.0f, T::TextSecondary);

    // The four steps
    awlui::MoveTo(ImVec2(left, top + awlui::LineHeight(TextRole::Subheading) + 16.0f * s));
    const float stepH = 56.0f * s;
    const bool failed = p.finished && p.failure != Failure::None && p.failure != Failure::Stopped &&
                        p.failure != Failure::Paused;
    const auto stateOf = [&](Step step) {
        if (p.step > step || (p.finished && p.failure == Failure::None)) return awlui::RunState::Done;
        if (p.step < step) return awlui::RunState::Waiting;
        if (failed) return awlui::RunState::Failed;
        return p.finished ? awlui::RunState::Waiting : awlui::RunState::Running;
    };
    char figure[32];
    std::string detail;

    detail = p.seasonName.empty() ? std::string() : seasonText(p.seasonName, p.encounters);
    if (p.seasonFromDisk && !detail.empty()) detail += L("tool.saved_copy");
    awlui::RunStep(1, stateOf(Step::Season), L("baseline.step_season"), detail.c_str(), nullptr, nullptr, -1.0f, width,
                   stepH);

    std::snprintf(figure, sizeof(figure), "%d / %d", p.rankingsDone, p.encounters);
    detail = p.step == Step::Rankings ? p.currentEncounter
           : p.step > Step::Rankings ? LF("baseline.rankings_done", p.rankingsSaved, p.rankingsDone - p.rankingsSaved)
                                     : std::string();
    awlui::RunStep(2, stateOf(Step::Rankings), L("baseline.step_rankings"), detail.c_str(),
                   p.encounters > 0 ? figure : nullptr, nullptr,
                   p.encounters > 0 ? static_cast<float>(p.rankingsDone) / p.encounters : -1.0f, width, stepH);

    std::snprintf(figure, sizeof(figure), "%d / %d", p.pullsDone, p.pullsTotal);
    detail = p.step == Step::Pulls ? p.currentEncounter + " \xC2\xB7 " + p.currentPlayer
           : p.step > Step::Pulls  ? LF("baseline.pulls_done", p.pullsSaved,
                                       p.pullsDone - p.pullsSaved - static_cast<int>(p.skipped.size()),
                                       static_cast<int>(p.skipped.size()))
                                   : std::string();
    awlui::RunStep(3, stateOf(Step::Pulls), L("common.pulls"), detail.c_str(),
                   p.pullsTotal > 0 ? figure : nullptr, nullptr,
                   p.pullsTotal > 0 ? static_cast<float>(p.pullsDone) / p.pullsTotal : -1.0f, width, stepH);

    detail = p.step == Step::Done ? awlui::format::fileName(p.zipPath)
                                  : awow::baseline::zipName(c);
    if (p.step == Step::Done) {
        detail += " \xC2\xB7 " + LF("tool.n_files", static_cast<int>(p.fileCount));
    }
    awlui::RunStep(4, stateOf(Step::Zip), L("baseline.step_zip"), detail.c_str(), nullptr, nullptr, -1.0f, width,
                   stepH);

    // Every skipped pull, never folded
    if (!p.skipped.empty()) {
        awlui::Gap(16.0f * s);
        const std::string countText = std::to_string(p.skipped.size());
        awlui::SectionCaption(L("tool.skipped"), countText.c_str(), T::TextMuted, width);
        awlui::Gap(4.0f * s);
        for (const auto& skip : p.skipped) {
            const char* why = L(skip.reason == awow::baseline::SkipReason::NoRankingList   ? "baseline.skip_rankings"
                                : skip.reason == awow::baseline::SkipReason::ReportUnreadable ? "baseline.skip_report"
                                : skip.reason == awow::baseline::SkipReason::NotInReport    ? "baseline.skip_not_in_report"
                                : skip.reason == awow::baseline::SkipReason::EmptyDownload  ? "baseline.skip_empty"
                                                                                           : "baseline.skip_failed");
            std::string line = skip.player.empty() ? skip.encounter : skip.player + " \xC2\xB7 " + skip.encounter;
            line += " \xC2\xB7 ";
            line += why;
            const ImVec2 at = awlui::Cursor();
            awlui::TextAt(at, TextRole::Body, line.c_str(), width, T::TextSecondary);
            if (!skip.detail.empty() && awlui::MouseIn(at, ImVec2(at.x + width, at.y + 22.0f * s))) {
                awlui::ShowTooltip(skip.detail.c_str());
            }
            awlui::Reserve(ImVec2(width, 22.0f * s));
        }
    }

    // Stop, or once it ended, back to the choices
    awlui::Gap(24.0f * s);
    if (running) {
        awlui::BeginDisabled(baselineRun_->stopping());
        if (awlui::Button(baselineRun_->stopping() ? L("tool.stopping") : L("tool.stop"),
                          awlui::ButtonVariant::Secondary, awlui::ButtonSize::Md, ImVec2(0, 0), nullptr, false,
                          "Esc")) {
            baselineRun_->stop();
        }
        awlui::EndDisabled();
        awlui::SameLineGap(16.0f * s);
        const ImVec2 at = awlui::Cursor();
        awlui::TextAt(ImVec2(at.x, at.y + (T::ControlHeight * s - awlui::LineHeight(TextRole::Body)) * 0.5f),
                      TextRole::Body, L("tool.stop_note"), 0.0f, T::TextMuted);
    } else if (p.finished) {
        // Paused: carries on by itself when the points refill, or now
        if (p.failure == Failure::Paused) {
            awlui::TextWrapped(TextRole::Body, "%s", LF("baseline.paused", p.pullsDone, p.pullsTotal).c_str());
            awlui::Gap(8.0f * s);
            if (awlui::Button(L("baseline.continue"), awlui::ButtonVariant::Primary)) startBaselineRun();
            awlui::SameLineGap(16.0f * s);
            const int64_t wait = std::max<int64_t>(0, p.resumeAt - static_cast<int64_t>(std::time(nullptr)));
            const ImVec2 at = awlui::Cursor();
            awlui::TextAt(ImVec2(at.x, at.y + (T::ControlHeight * s - awlui::LineHeight(TextRole::Body)) * 0.5f),
                          TextRole::Body, LF("baseline.resumes_in", static_cast<int>((wait + 59) / 60)).c_str(),
                          0.0f, T::TextMuted);
            awlui::Gap(12.0f * s);
        }
        if (awlui::Button(L("baseline.change_choices"), awlui::ButtonVariant::Ghost)) {
            baselineShowRun_ = false;
            baselineChanged();
        }
    }
}

// --- Settings ----------------------------------------------------------------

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

// --- Compare -----------------------------------------------------------------

void UILandingPage::renderPrepareSourceMenu() {
    if (awlui::BeginMenuPopup("##PrepareSource")) {
        if (awlui::MenuItem(L("prepare.source_list"))) {
            pick_ = PickPurpose::Reference;
            scrollRecentToTop_ = true;
        }
        if (awlui::MenuItem(L("prepare.source_local"))) {
            AWOW_LOG_INFO("BENCHMARK", "Prepare pressed - local log requested");
            result_.choice = LandingPageChoice::PrepareMentorLocal;
        }
        awlui::EndMenuPopup();
    }
}

void UILandingPage::openCompare(int reference) {
    if (referenceLines_.empty()) return;
    compareRef_ = std::clamp(reference, 0, static_cast<int>(referenceLines_.size()) - 1);
    deletingRef_ = -1;
    pick_ = PickPurpose::None;
    view_ = HomeView::Compare;
    buildCompareRows();
}

void UILandingPage::buildCompareRows() {
    if (referenceLines_.empty()) return;
    const ReferenceLine& line = referenceLines_[std::min<size_t>(compareRef_, referenceLines_.size() - 1)];
    // Every pull of the reference's boss, from any source, any date
    compareNames_ = {line.encounter};
    RecentFilter filter;
    filter.names = &compareNames_;
    warcraftlogs::ResponseCache* cache = responseCache_;
    const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::system_clock::now().time_since_epoch()).count();
    compareRows_.build(fightIndex_.sources(), now,
                       [cache](const std::string& code, int32_t fightId) {
                           return cache ? cache->hasCachedFightEvents(code, fightId) : true;
                       },
                       filter);
    compareKeys_.clear();
    compareGroupRows_.clear();
    for (const RecentDay& day : compareRows_.days()) {
        compareKeys_.push_back(day.header);
        compareGroupRows_.push_back(day.count);
    }
    compareList_.invalidate();
    compareClass_ = specClassName(line.specId);
}

void UILandingPage::renderCompare(const Layout& layout) {
    const float s = layout.scale;
    const ImVec2 o = layout.origin;
    const float left = o.x + layout.listLeft;
    const float right = o.x + layout.listRight;
    const float top = o.y + layout.contentTop + 12.0f * s;
    compareRef_ = std::min(compareRef_, static_cast<int>(referenceLines_.size()) - 1);
    const ReferenceLine& chosen = referenceLines_[compareRef_];

    // The view's bar: back to the list, the view's name, and watching live
    const float barH = 36.0f * s;
    if (awlui::ViewBar(L("common.home"), L("common.compare_a_pull"), nullptr, ImVec2(left, top), right - left, barH)) {
        view_ = HomeView::List;
        return;
    }
    const std::string watch = LF("compare.watch_live", chosen.name.c_str());
    const float watchW = awlui::ButtonWidth(watch.c_str(), awlui::ButtonSize::Md, false, false,
                                            awlui::ButtonVariant::Ghost);
    awlui::MoveTo(ImVec2(right - watchW, top + (barH - T::ControlHeight * s) * 0.5f));
    if (awlui::Button(watch.c_str(), awlui::ButtonVariant::Ghost)) {
        result_.choice = LandingPageChoice::CompareLive;
        result_.benchmarkEncounterId = chosen.encounterId;
        result_.benchmarkSpecId = chosen.specId;
        result_.benchmarkEncounter = chosen.encounter;
        return;
    }

    // References on the left, grouped by boss
    const float paneTop = top + barH + 16.0f * s;
    const float paneH = std::max(o.y + layout.bottom - paneTop, 1.0f);
    const float refW = (layout.width / s >= 1440.0f ? 300.0f : 280.0f) * s;
    awlui::MoveTo(ImVec2(left, paneTop));
    awlui::PushSpacing(ImVec2(8.0f * s, 0.0f));
    awlui::BeginArea("##CompareRefs", ImVec2(refW + 16.0f * s, paneH));
    awlui::SectionCaption(L("home.refs"), referencesSaved_.c_str(), T::TextMuted, refW);
    awlui::Gap(8.0f * s);
    const float lineH = 32.0f * s;
    std::string lastEncounter;
    for (int i = 0; i < static_cast<int>(referenceLines_.size()); ++i) {
        const ReferenceLine& line = referenceLines_[i];
        if (line.encounter != lastEncounter) {
            lastEncounter = line.encounter;
            if (i > 0) awlui::Gap(6.0f * s);
            const ImVec2 at = awlui::Cursor();
            awlui::TextAt(ImVec2(at.x, at.y + (26.0f * s - awlui::LineHeight(TextRole::Caption)) * 0.5f),
                          TextRole::Caption, line.encounter.c_str(), refW, T::TextSecondary);
            awlui::Reserve(ImVec2(refW, 26.0f * s));
        }
        awlui::PushId(i);
        if (deletingRef_ == i) {
            const awlui::ConfirmResult answer = awlui::InlineConfirm("##delete_ref", L("compare.delete_ref_confirm"),
                                                                     L("common.delete"), L("home.keep"), refW, lineH);
            if (answer == awlui::ConfirmResult::Confirmed) {
                benchmark::BenchmarkSession::instance().forgetMentor({line.encounterId, line.specId});
                deletingRef_ = -1;
                referencesCounted_ = false;
                textLocale_ = -1;
                awlui::PopId();
                break;   // the lines are read again next frame
            }
            if (answer == awlui::ConfirmResult::Cancelled) deletingRef_ = -1;
        } else {
            const awlui::ReferenceLineResult picked =
                awlui::ReferenceLine("##ref", line.name.c_str(), line.colour, line.spec.c_str(), line.length.c_str(),
                                     L("compare.delete_ref"), i == compareRef_, refW, lineH);
            if (picked.deleteClicked) {
                deletingRef_ = i;
            } else if (picked.clicked && i != compareRef_) {
                compareRef_ = i;
                buildCompareRows();
            }
        }
        awlui::PopId();
    }
    awlui::Gap(12.0f * s);
    awlui::PushSpacing(ImVec2(8.0f * s, 8.0f * s));
    if (awlui::Button(L("home.add_reference"), awlui::ButtonVariant::Ghost, awlui::ButtonSize::Md, ImVec2(0, 0),
                      nullptr, true)) {
        awlui::OpenMenu("##PrepareSource");
    }
    renderPrepareSourceMenu();
    awlui::PopSpacing();
    awlui::EndArea();
    awlui::PopSpacing();

    // A rule, then the chosen boss's pulls
    const float ruleX = left + refW + 24.0f * s;
    awlui::LineV(ImVec2(ruleX, paneTop), o.y + layout.bottom - paneTop);
    const float pullLeft = ruleX + 24.0f * s;
    const float pullWidth = right - pullLeft;

    int pulls = 0;
    for (const RecentRow& row : compareRows_.rows()) pulls += static_cast<int>(row.pulls.size());
    const int fightCount = static_cast<int>(compareRows_.rows().size());
    const std::string fights = (fightCount == 1 ? std::string(L("home.fight_one")) : LF("home.fights", fightCount)) +
                               " \xC2\xB7 " + (pulls == 1 ? std::string(L("home.pull_one")) : LF("home.pulls", pulls));
    awlui::MoveTo(ImVec2(pullLeft, paneTop));
    awlui::SectionCaption(LF("compare.pulls_of", chosen.encounter.c_str()).c_str(), fights.c_str(), T::TextMuted,
                          pullWidth);

    awlui::FightRowColumns columns;
    columns.badge = badgeColumn_;
    columns.count = countColumn_;
    columns.strip = (pullWidth / s >= 760.0f ? 200.0f : 120.0f) * s;
    columns.duration = 48.0f * s;
    columns.result = 0.0f;   // the length carries the result's colour
    columns.time = timeColumn_;
    if (compareRows_.widestDamage() + compareRows_.widestSupport() > 0) {
        columns.groupSmall = pullWidth / s < 760.0f;
        columns.groupLeft = awlui::ColourMarksWidth(compareRows_.widestSupport(), columns.groupSmall);
        columns.group = columns.groupLeft + awlui::GroupMarksGap() +
                        awlui::ColourMarksWidth(std::max(compareRows_.widestDamage(), 1), columns.groupSmall);
    }
    const float headerTop = paneTop + awlui::LineHeight(TextRole::Caption) + 8.0f * s;
    awlui::MoveTo(ImVec2(pullLeft, headerTop));
    awlui::FightRowLabels labels;
    labels.fight = L("home.col_when");
    labels.group = L("home.col_group");
    labels.pulls = L("common.pulls");
    labels.length = L("common.length");
    labels.played = L("home.col_played");
    awlui::FightRowHeader(columns, labels, pullWidth, 28.0f * s);

    const float listTop = headerTop + 28.0f * s;
    awlui::MoveTo(ImVec2(pullLeft, listTop));
    awlui::BeginArea("##ComparePulls", ImVec2(pullWidth, o.y + layout.bottom - listTop));
    awlui::PushSpacing(ImVec2(0.0f, 0.0f));
    if (compareRows_.empty()) {
        const ImVec2 at = awlui::Cursor();
        awlui::TextAt(ImVec2(at.x + 12.0f * s, at.y + 12.0f * s), TextRole::Secondary,
                      LF("compare.no_pulls", chosen.encounter.c_str()).c_str(), pullWidth - 24.0f * s);
    }

    awlui::GroupedList::Heights heights;
    heights.heading = layout.dayHeight;
    heights.row = layout.rowHeight;
    compareList_.setGroups(compareKeys_, compareGroupRows_, heights, false);
    const auto& rows = compareRows_.rows();
    const auto& days = compareRows_.days();
    int first = 0;
    int last = -1;
    compareList_.visible(awlui::AreaScroll(), awlui::AreaHeight(), &first, &last);
    int hoveredRow = -1;
    awlui::FightRowResult hovered;
    for (int item = first; item <= last; ++item) {
        awlui::MoveToInArea(ImVec2(0.0f, compareList_.top(item)));
        const awlui::GroupedList::Item& entry = compareList_.item(item);
        const RecentDay& day = days[entry.group];
        if (entry.heading()) {
            awlui::ListDayHeader(day.header.c_str(), day.summary.c_str(), heights.heading);
            continue;
        }
        const int i = day.first + entry.row;
        const RecentRow& row = rows[i];
        awlui::FightRowData data = RecentFights::rowData(row, true);
        // Comparing reads a WarcraftLogs report, and needs someone of the
        // reference's class in the group; other rows are greyed
        const bool fromLog = row.source == RecentRow::Source::LocalLog;
        const bool noClass = !compareClass_.empty() && !row.classes.empty() &&
                             std::find(row.classes.begin(), row.classes.end(), compareClass_) == row.classes.end();
        data.inert = fromLog || noClass;
        data.dimmed = data.inert;

        char id[64];
        std::snprintf(id, sizeof(id), "##compare%d", i);
        const awlui::FightRowResult picked = awlui::FightRow(id, data, pullWidth, layout.rowHeight, columns,
                                                             L("common.compare"), false);
        if (!data.inert && picked.action != awlui::FightRowAction::None) {
            const int pull = picked.action == awlui::FightRowAction::OpenPull ? picked.pull : row.bestIndex;
            if (pull >= 0 && pull < static_cast<int>(row.fightIds.size())) {
                result_.choice = LandingPageChoice::CompareReports;
                result_.benchmarkEncounterId = chosen.encounterId;
                result_.benchmarkSpecId = chosen.specId;
                result_.benchmarkEncounter = chosen.encounter;
                result_.cachedReportCode = row.reportCode;
                result_.cachedFightId = row.fightIds[pull];
            }
        }
        if (picked.hoveredPull >= 0 || picked.bodyHovered) {
            hoveredRow = i;
            hovered = picked;
        }
    }
    awlui::MoveToInArea(ImVec2(0.0f, compareList_.height()));
    awlui::Reserve(ImVec2(0.0f, 0.0f));
    awlui::PopSpacing();

    // Why a row is greyed, or what a bar's click does
    if (hoveredRow >= 0) {
        const RecentRow& row = rows[hoveredRow];
        const bool fromLog = row.source == RecentRow::Source::LocalLog;
        const bool noClass = !compareClass_.empty() && !row.classes.empty() &&
                             std::find(row.classes.begin(), row.classes.end(), compareClass_) == row.classes.end();
        if ((fromLog || noClass) && hovered.bodyTooltip && awlui::BeginRichTooltipNow()) {
            awlui::Text(TextRole::Body, "%s",
                        fromLog ? L("compare.needs_report") : LF("compare.no_class", chosen.name.c_str()).c_str());
            awlui::EndRichTooltip();
        } else if (!fromLog && !noClass && hovered.hoveredPull >= 0 && awlui::BeginRichTooltipNow()) {
            const int pull = hovered.hoveredPull;
            char title[96];
            std::snprintf(title, sizeof(title), L("home.pull_tip"), pull + 1);
            const bool kill = row.pulls[pull].kill;
            awlui::Text(TextRole::Subheading, "%s \xC2\xB7 %s", title, L(pullResultKey(row.keystone > 0, kill)));
            awlui::Text(TextRole::Number, "%s", awlui::format::formatDuration(row.pulls[pull].durationMs).c_str());
            awlui::Muted(LF("compare.bar_tip", chosen.name.c_str()).c_str());
            if (!row.pulls[pull].ready) awlui::Muted(L("home.downloads_first"));
            awlui::EndRichTooltip();
        }
    }
    awlui::EndArea();
}

// --- Cleanup -----------------------------------------------------------------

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

void UILandingPage::startCleanupScan() {
    // Off the UI thread: it walks the whole cache folder and the logs
    std::vector<IndexedSource> sources = fightIndex_.sources();
    const std::filesystem::path logs = awow::combatLogsFolder();
    scanJob_ = std::async(std::launch::async, [sources = std::move(sources), logs]() {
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
        MessageBoxA(nullptr,
            "Updater not found.\n\nThe updater (updater/AwowLabUpdater.exe) is missing.\n"
            "Please download the latest version from GitHub.",
            "Update Check", MB_ICONINFORMATION);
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
