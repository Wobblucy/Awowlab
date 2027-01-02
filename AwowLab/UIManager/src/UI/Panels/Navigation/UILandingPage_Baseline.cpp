// The start page, season baselines: the form, the run and its result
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
                seasonRebuild_ = runDetached([token]() {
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
