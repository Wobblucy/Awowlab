// The fight planner: building a plan, watching it and reading pulls for it
#include "Application.h"
#include "ApplicationParts.h"
#include "Core/CombatLogsFolder.h"
#include "Core/Tools/ToolsFolder.h"
#include "Core/FightIndex.h"
#include "Core/FightIndexSources.h"
#include "FileDialog.h"
#include "AwowLabBuildOptions.h"
#include "Database/AnalysisPackage/PackageBuilder.h"
#include "Models/SeasonZones.h"
#include "Models/Fight.h"
#include "Version.h"
#include "Models/RankingSample.h"
#include "LogSession.h"
#include "WarcraftLogsSession.h"
#include "PerfMonitor.h"
#include "LocalizationManager.h"
#include "SpellNameDatabase.h"
#include "HeroTalents.h"
#include "ErrorLogger.h"
#include "CurrentEncounter.h"
#include "EncounterDataLoader.h"
#include "FileAssociation.h"
#include "ReplayNavigation.h"
#include "SingleInstance.h"
#include "Core/UpdateCheck.h"
#include "Core/Utils/ExecutablePath.h"
#include "Overlay/LiveLogManager.h"
#include "Overlay/PullSegment.h"
#include "Benchmark/BenchmarkSession.h"
#include "Parser/Include/Parser/SpecializationColors.h"
#include "Utils/FileNameUtils.h"

#include <future>
#include <chrono>
#include <algorithm>
#include <cctype>
#include <ctime>
#include <fstream>
#include <functional>
#include <optional>
#include "AwlUI/Layout.h"
#include "Settings/WclSettings.h"
#include "Database/OutputWriter.h"
#include "Database/HasteBuffData.h"
#include "SnapshotManager/include/SnapshotImporter.h"
#include "Core/PlanSession.h"
#include "SnapshotManager/include/SnapshotExporter.h"
#include "AnnotationManager/include/AnnotationTypes.h"  // For Annotation struct
#include "AnnotationManager/include/AutoAnnotationTypes.h"  // For AutoAnnotationTrigger struct
#include "AnnotationManager/include/AutoAnnotationTriggerManager.h"  // For direct access to trigger manager
#include "Database/CooldownModifiers/CooldownModifierRegistry.h"  // For early WCL loading
#include "Parser/Include/Encounter/EncounterScanner.h"
#include "Parser/Include/Encounter/EncounterSegment.h"
#include "UIManager/include/Core/BrowserHelper.h"
#include "UIManager/include/Core/UIManager.h"
#include "UIManager/include/Planner/PlannerScreen.h"
#include "UIManager/include/Planner/PullGuide.h"
#include "UIManager/include/Progress/ProgressScreen.h"
#include "UIManager/include/UI/SpellLinkOpener.h"
#include "UIManager/include/UI/UISettings.h"
#include "UIManager/include/UI/Panels/Navigation/UILandingPage.h"
#include "UIManager/include/UI/Panels/WarcraftLogs/ReportStrip.h"
#include "warcraftlogs_manager/include/Auth/Site.h"
#include "warcraftlogs_manager/include/Storage/ResponseCache.h"
#include "Utils/ExecutablePath.h"
#include <GLFW/glfw3.h>
#include <filesystem>

using namespace app_parts;

struct Application::HeldPull {
    std::optional<fight_plan::PullSketch> sketch;
    planner::PullPage::Wish source;
    std::optional<size_t> miss;          // the one that was told last
    uint32_t encounter = 0;              // the plan's, held or not
    std::string boss;
    planner::PlanView::Night night;      // all of that night, once they are asked for
    std::vector<planner::RaidMenu::Raid> raids;      // of the other plans
};

namespace {

// The boss pull that was just read
fight_plan::PullSketch sketchOfPull(const ExtractedData& data) {
    const CurrentEncounter& fight = CurrentEncounter::instance();
    // Reports number the bosses of a test realm their own way
    constexpr uint32_t kTestRealm = 50000;
    const uint32_t encounter = fight.getId() % kTestRealm;
    // An empty plan's name for it, for some bosses had another one then
    const auto known = std::ranges::find(fight_plan::raidBosses(), encounter, &fight_plan::RaidBoss::encounter);
    const fight_plan::PullInfo info = planner::guideTo(awow::getExecutableDirectoryPath() / "data", data, encounter, fight.getDifficulty(),
                                                       fight.getDurationMs() / 1000.0, known != fight_plan::raidBosses().end() ? known->name : fight.getName());
    return fight_plan::sketchOf(data, info);
}

// The pulls of the same boss in the same log or report, in the order they were played
std::vector<planner::PullPage::Wish> nightOf(const planner::PullPage::Wish& pull) {
    constexpr int32_t kLeastMs = 15000;      // a shorter one was called off
    FightIndex index;
    index.load();
    const bool log = !pull.log.empty();
    const IndexedSource* source = log ? index.findCurrentLog(pull.log) : nullptr;
    for (const IndexedSource& one : index.sources()) {
        if (!log && one.kind == IndexedSource::Kind::Report && !one.id.empty() && pull.report.find(one.id) != std::string::npos) source = &one;
    }
    if (!source) return {};
    const auto same = std::ranges::find_if(source->pulls, [&](const IndexedPull& p) { return log ? p.startMs == pull.startMs : p.fightId == pull.fight; });
    if (same == source->pulls.end()) return {};
    const warcraftlogs::ResponseCache reports(kWclCacheDir);
    std::vector<planner::PullPage::Wish> night;
    for (const IndexedPull& one : source->pulls) {
        if (one.encounterId != same->encounterId || one.difficulty != same->difficulty || one.durationMs < kLeastMs) continue;
        // Never one that would have to be downloaded, which costs points
        if (!log && !reports.hasCachedFightEvents(source->id, one.fightId)) continue;
        planner::PullPage::Wish wish = pull;
        if (log) wish.startMs = one.startMs;
        else wish.report = source->id, wish.fight = one.fightId;
        night.push_back(std::move(wish));
    }
    return night;
}

}  // namespace

void Application::readNight(HeldPull& held) {
    AWOW_LOG_INFO("PLAN", "Reading a night for a plan");
    std::vector<fight_plan::PullSketch> pulls;
    takePull_ = [&pulls](const ExtractedData& data, int32_t) {
        if (fight_plan::PullSketch sketch = sketchOfPull(data); !sketch.people.empty()) pulls.push_back(std::move(sketch));
    };
    // One that can't be read is left out
    for (const planner::PullPage::Wish& wish : nightOf(held.source)) openPull(wish.log, wish.startMs, wish.report, wish.fight, wish.token);
    takePull_ = {};
    awow::wclLoadFailure() = {};
    uiManager_->takeLandingNotice();
    uiManager_->resetNavigationFlags();
    held.night = std::make_shared<const std::vector<fight_plan::PullSketch>>(std::move(pulls));
}

void Application::runPlanner(std::filesystem::path file, bool watch) {
    const std::filesystem::path settings = std::filesystem::path(awow::getExecutableDirectory()) / "User Settings";
    // Who is who in the plans isn't kept beside them, where it could be handed on with them
    fight_plan::NameBook names(settings / "plan names");
    planner::PlannerScreen screen(settings / "plans", names);
    warcraftlogs::ResponseCache reports(kWclCacheDir);
    screen.pulls().setReports(&reports);
    if (!file.empty()) file = screen.bring(file);
    while (true) {
        if (file.empty()) {
            uiManager_->setWindowTitle("AwowLab - Fight Planner");
            uiManager_->resetNavigationFlags();
            if (!uiManager_->runPlannerPage(screen)) break;
            if (screen.pulls().wishes()) {
                readPullFor(screen);
                continue;
            }
            file = screen.picked();
        }
        screen.remember(file);
        const bool fresh = screen.takeFresh();
        PlanEnd end = PlanEnd::Again;
        if (std::exchange(watch, false)) {
            // What can't be read is left to the planner, which says why
            if (auto plan = fight_plan::readPlanFile(file).and_then([](const std::string& text) { return fight_plan::readPlan(text); })) {
                names.dress(*plan);
                end = watchPlan(std::move(*plan), 0, names);
            }
        }
        HeldPull held{.sketch = screen.takePull(), .source = screen.pulls().source(), .raids = screen.raids(file)};
        while (end == PlanEnd::Again) end = runPlan(file, fresh, names, held);
        if (end == PlanEnd::Failed) {
            screen.explain(file);
        } else if (end == PlanEnd::Pull) {
            screen.askForPull(file, held.encounter, held.boss);
        } else if (uiManager_->shouldReturnToLandingPage() || uiManager_->shouldLoadPendingFile()) {
            break;
        }
        file.clear();
    }
    // A file another instance sent is opened from the home page
    uiManager_->resetNavigationFlags();
}

void Application::readPullFor(planner::PlannerScreen& screen) {
    planner::PullPage& page = screen.pulls();
    planner::PullPage::Wish wish = *page.takeWish();
    AWOW_LOG_INFO("PLAN", "Reading a pull for a plan");
    page.fail({});
    awow::wclLoadFailure() = {};
    if (wish.lastOf && loadCombatLog(wish.log, false)) {
        // One that was called off only when there is no other
        constexpr int32_t kCalledOffMs = 15000;
        const EncounterSegment* last = nullptr;
        for (const EncounterSegment& one : logSession_->getEncounters()) {
            const bool raid = one.difficultyId >= 14 && one.difficultyId <= 16;
            if (!raid || (*wish.lastOf && one.encounterId != *wish.lastOf)) continue;
            if (!last || one.endTimestamp_ms - one.startTimestamp_ms >= kCalledOffMs || last->endTimestamp_ms - last->startTimestamp_ms < kCalledOffMs) last = &one;
        }
        if (last) wish.startMs = last->startTimestamp_ms;
        clearCombatLog();
        uiManager_->setWindowTitle("AwowLab - Fight Planner");
    }
    wish.lastOf.reset();
    takePull_ = [&page, &wish](const ExtractedData& data, int32_t which) {
        const CurrentEncounter& fight = CurrentEncounter::instance();
        if (fight.isMythicPlus() || fight.getId() == 0) {
            page.fail(L("planner.only_bosses"));
            return;
        }
        fight_plan::PullSketch sketch = sketchOfPull(data);
        if (sketch.people.empty()) page.fail(L("planner.no_raid"));
        else {
            planner::PullPage::Wish same = wish;
            (wish.log.empty() ? same.fight : same.startMs) = which;
            page.take(std::move(sketch), std::move(same));
        }
    };
    if (!openPull(wish.log, wish.startMs, wish.report, wish.fight, wish.token)) {
        if (wish.log.empty()) page.reportFailed();
        else page.fail(uiManager_->takeLandingNotice());
    }
    takePull_ = {};
    screen.pullIsThere();
}

bool Application::openPull(const std::string& log, int32_t startMs, const std::string& report, int32_t fight, const std::string& token) {
    if (!log.empty()) {
        if (!loadCombatLog(log, startMs != INT32_MIN)) return false;
        pendingPullStartMs_ = startMs;
        runEncounterLoop();
        clearCombatLog();
        return true;
    }
    const std::string link = fight >= 0 ? reportFightUrl(report, fight) : report;
    if (runWarcraftLogsFlow(link, token.empty() ? storedWclAccessToken() : token)) return true;
    // Back to the link, with the reason
    if (awow::wclLoadFailure().kind != awow::WclFailure::None) awow::wclLoadFailure().url = link;
    return false;
}

Application::PlanEnd Application::runPlan(const std::filesystem::path& file, bool fresh, fight_plan::NameBook& names, HeldPull& held) {
    // Neither the file's name nor what is wrong with it goes into the log: both can have somebody's name in them
    AWOW_LOG_INFO("PLAN", "Opening a plan");
    uiManager_->unloadDatabases();
    std::optional<PlanSession::Watch> watch;
    std::optional<double> pullFrom;
    bool night = false;
    std::optional<fight_plan::FightPlan> plan;
    {
        PlanSession session(*uiManager_, file, fresh, names);
        if (const auto opened = session.open(); !opened) {
            // Not logged as an error, which the next replay would show a warning for
            AWOW_LOG_INFO("PLAN", "Plan not opened");
            return PlanEnd::Failed;
        }
        uiManager_->setWindowTitle("AwowLab - " + session.plan().encounterName + " (Plan)");
        uiManager_->resetNavigationFlags();
        held.encounter = session.plan().encounter;
        held.boss = session.plan().encounterName;
        session.setRaids(held.raids);
        if (held.sketch) {
            session.holdAgainst(*held.sketch, held.miss);
            if (held.night) session.holdNight(held.night);
            else session.offerNight(nightOf(held.source).size());
        }
        uiManager_->setFrameTask([&session] { session.follow(awlui::Now()); });
        uiManager_->run();
        uiManager_->setFrameTask({});
        // A box of its own: there may be no page after this one
        if (const std::string unsaved = session.leave(); !unsaved.empty()) {
            MessageBoxW(nullptr, awow::files::pathFromUtf8(unsaved).c_str(), L"AwowLab", MB_OK | MB_ICONWARNING);
        }
        if (session.wantsPull()) return PlanEnd::Pull;
        watch = session.toWatch();
        held.miss = session.miss();
        if (!session.holdsPull()) held.sketch.reset();       // put away
        if (!session.holdsNight()) held.night.reset();
        night = session.wantsNight();
        pullFrom = session.wantsPullReplay();
        if (pullFrom) plan = session.plan();
    }
    if (night) {
        readNight(held);
        return PlanEnd::Again;
    }
    if (pullFrom) return watchPull(held, std::move(*plan), *pullFrom);
    return watch ? watchPlan(std::move(watch->plan), watch->at, names) : PlanEnd::Left;
}

Application::PlanEnd Application::watchPlan(fight_plan::FightPlan plan, double at, const fight_plan::NameBook& names) {
    AWOW_LOG_INFO("PLAN", "Showing a plan as a replay");
    uiManager_->unloadDatabases();
    uiManager_->setWindowTitle("AwowLab - " + plan.encounterName + " (Plan)");
    const std::string shared = names.shared(plan, false);
    PlanReplay replay(*uiManager_, std::move(plan), shared);
    // Everybody in a snapshot has a stand-in, as in the plan's file
    uiManager_->setExportCallback([&replay](const ExtractedData*, const std::vector<Annotation>& notes, const std::vector<AutoAnnotationTrigger>& rules,
                                            const std::vector<CachedAnnotationEvent>& events, int32_t from, int32_t until) {
        return exportSnapshot(replay.toShare(), notes, rules, events, from, until);
    });
    uiManager_->goTo(at);
    uiManager_->resetNavigationFlags();
    uiManager_->run();
    uiManager_->setExportCallback(exportSnapshot);
    return endOfReplay();
}

Application::PlanEnd Application::watchPull(const HeldPull& held, fight_plan::FightPlan plan, double at) {
    AWOW_LOG_INFO("PLAN", "Showing a pull with a plan over it");
    uiManager_->unloadDatabases();
    const PlanOverPull over(*uiManager_, std::move(plan), *held.sketch);
    fromPlan_ = true;
    pendingMomentMs_ = static_cast<int32_t>(std::lround(at * 1000));
    const planner::PullPage::Wish& from = held.source;
    const bool opened = openPull(from.log, from.startMs, from.report, from.fight, from.token);
    fromPlan_ = false;
    pendingMomentMs_ = INT32_MIN;
    pendingPullStartMs_ = INT32_MIN;
    // The log may be gone since; the plan is still there
    return opened ? endOfReplay() : PlanEnd::Again;
}

Application::PlanEnd Application::endOfReplay() const {
    return uiManager_->shouldReturnToLandingPage() || uiManager_->shouldLoadPendingFile() || !uiManager_->shouldReturnToEncounterSelector() ? PlanEnd::Left : PlanEnd::Again;
}
