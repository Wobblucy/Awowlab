// WarcraftLogs reports: loading one, playing a fight, mentors and analysis packages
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

namespace {

// The points notice: they ran out, and when they come back. The reset time
// is the one the last report request brought back, or failing that the
// stored estimate's.
std::string userPointsSpentText(const warcraftlogs::WarcraftLogsSession& session) {
    const int64_t now = static_cast<int64_t>(std::time(nullptr));
    int64_t resetAt = session.userPointsResetAt();
    if (resetAt <= now) {
        resetAt = awow::wclPointUsage(now).resetsAt;
    }
    return resetAt > now ? LF("wcl.user_points_spent", static_cast<int>((resetAt - now + 59) / 60))
                         : std::string(L("wcl.user_points_spent_unknown"));
}

// Keeps why a WarcraftLogs load failed for the home page's report strip.
// Spent points leave the sign-in alone; a refused sign-in forgets the token.
void noteWclFailure(const warcraftlogs::WarcraftLogsSession* session, const std::string& error) {
    auto& failure = awow::wclLoadFailure();
    if (session && awow::isUserPointsError(error)) {
        failure.kind = awow::WclFailure::Points;
        failure.message = userPointsSpentText(*session);
    } else if (awow::isConnectionError(error)) {   // before the sign-in check: an address can contain "auth"
        failure.kind = awow::WclFailure::Report;
        failure.message = L("wcl.err_no_answer");
    } else if (awow::isSignInError(error)) {
        failure.kind = awow::WclFailure::SignIn;
        failure.message.clear();
        ReportStrip::forgetToken();
    } else {
        failure.kind = awow::WclFailure::Report;
        failure.message = error;
    }
}

// Adds a fight load to the running estimate of the user's WarcraftLogs
// points and keeps the reset time WarcraftLogs sent back with it. A fight
// from the cache cost nothing; one player's events are a page or two.
void noteFightPoints(const warcraftlogs::WarcraftLogsSession& session, int32_t fightId,
                     bool wasCached, bool onePlayer) {
    const int64_t now = static_cast<int64_t>(std::time(nullptr));
    awow::setWclPointsResetAt(session.userPointsResetAt(), now);
    if (wasCached) return;

    int points = 1;
    if (!onePlayer) {
        for (const auto& fight : session.getFights()) {
            if (fight.id == fightId) {
                points = awow::estimateFightPoints(fight.duration(), fight.isMythicPlus());
                break;
            }
        }
    }
    awow::addWclPointUsage(points, now);
}

// Spell names for an analysis package come from the shipped database rather
// than the log, so packages from every source read the same.
std::function<std::string_view(uint32_t)> shippedSpellNameResolver() {
    return [](uint32_t id) -> std::string_view {
        auto& spellDb = SpellNameDatabase::instance();
        return spellDb.hasSpellName(id) ? std::string_view(spellDb.getSpellName(id))
                                        : std::string_view{};
    };
}

}  // namespace

bool Application::runWarcraftLogsFlow(const std::string& urlOrCode, const std::string& cachedAccessToken) {
    using namespace warcraftlogs;

    wclSession_ = std::make_unique<WarcraftLogsSession>();
    wclSession_->setCacheEnabled(true, kWclCacheDir);

    // Loaded before any fight data: the WCL adapter matches talents against it
    auto& modifierRegistry = awow::CooldownModifierRegistry::instance();
    {
        std::string spellDataVersion = SettingsCache::instance().get().spellDataVersion;
        std::string modifierPath = awow::getExecutableDirectory() +
            "data\\cooldown_modifiers_" + spellDataVersion + ".json";
        if (!modifierRegistry.loadFromJson(modifierPath)) {
            AWOW_LOG_WARNING("DATA", "Failed to load talent CD modifiers from: " + modifierPath + " - using base cooldown values");
        }
    }

    AWOW_LOG_INFO("WCL", "Parsing WarcraftLogs URL...");
    if (!wclSession_->initialize(urlOrCode)) {
        AWOW_LOG_ERROR("WCL", "Failed to parse URL '" + urlOrCode + "': " + wclSession_->getLastError());
        wclSession_.reset();
        return false;
    }

    AWOW_LOG_INFO("WCL", "Report code: " + wclSession_->getReportCode());

    // If we have a cached access token from the dialog, inject it into the session
    // Token will be used if an API call is needed (cache miss)
    if (!cachedAccessToken.empty()) {
        AWOW_LOG_INFO("WCL", "Injecting cached access token into session.");
        wclSession_->setUserAccessToken(cachedAccessToken);
    }

    // No sign-in check up front. Auth happens only when a cache miss needs
    // the API, so cached fights load without it.

    awow::wclLoadFailure() = {};
    AWOW_LOG_INFO("WCL", "Fetching report metadata...");
    if (!wclSession_->fetchReport([this](const std::string& msg, float progress) {
        uiManager_->renderProgressFrame(msg, progress);
    })) {
        std::string error = wclSession_->getLastError();
        AWOW_LOG_ERROR("WCL", "Failed to fetch report for code '" + wclSession_->getReportCode() + "': " + error);
        noteWclFailure(wclSession_.get(), error);
        wclSession_.reset();
        return false;
    }

    // Fetching keeps the report in the cache; the index lists it as opened now
    indexCachedReport(warcraftlogs::ResponseCache(kWclCacheDir), wclSession_->getReportCode(), true);

    const auto& fights = wclSession_->getFights();
    AWOW_LOG_INFO("WCL", "Found " + std::to_string(fights.size()) + " fights in report.");

    if (fights.empty()) {
        AWOW_LOG_ERROR("WCL", "No fights found in report: " + wclSession_->getReportCode());
        noteWclFailure(nullptr, L("wcl.err_no_fights"));
        wclSession_.reset();
        return false;
    }

    // A fight named in the URL (or picked from the cache list) opens straight
    // away. Change Encounter and F5 come back to this report's fight list,
    // which is already loaded, so going round again costs nothing.
    std::optional<int32_t> requestedFightId = wclSession_->getRequestedFightId();
    bool backFromReplay = false;
    bool ok = true;

    while (true) {
        int32_t selectedFightId = -1;

        if (requestedFightId.has_value()) {
            selectedFightId = *requestedFightId;
            requestedFightId.reset();
            AWOW_LOG_INFO("WCL", "Using fight from URL: " + std::to_string(selectedFightId));
        } else {
            selectedFightId = uiManager_->showFightSelector(wclSession_.get());

            if (selectedFightId < 0) {
                AWOW_LOG_INFO("WCL", "Fight selection cancelled.");
                // Backing out after a replay is just going home, not a failure
                ok = backFromReplay;
                break;
            }
        }

        if (selectedFightId < 0) {
            AWOW_LOG_ERROR("WCL", "No fight selected for report: " + wclSession_->getReportCode());
            ok = false;
            break;
        }

        bool pickAnother = false;
        ok = playWarcraftLogsFight(selectedFightId, pickAnother);
        if (!ok || !pickAnother) {
            break;
        }
        backFromReplay = true;
        AWOW_LOG_INFO("WCL", "Returning to fight selector...");
    }

    wclSession_.reset();
    if (ok) {
        AWOW_LOG_INFO("WCL", "Returning to landing page...");
    }
    return ok;
}

bool Application::playWarcraftLogsFight(int32_t selectedFightId, bool& pickAnother) {
    const auto& fights = wclSession_->getFights();

    // Find fight info for window title and CurrentEncounter
    std::string fightName = "Unknown Fight";
    int32_t encounterId = 0;
    uint16_t difficulty = 0;
    int32_t durationMs = 0;
    int32_t keystoneLevel = 0;
    bool killed = false;
    std::vector<int32_t> inFight;
    for (const auto& fight : fights) {
        if (fight.id == selectedFightId) {
            killed = fight.kill;
            inFight = fight.friendlyPlayers;
            fightName = fight.name;
            encounterId = fight.encounterID;
            difficulty = static_cast<uint16_t>(warcraftlogs::wclDifficultyToWow(fight.difficulty));
            durationMs = static_cast<int32_t>(fight.duration());
            keystoneLevel = fight.keystoneLevel;
            break;
        }
    }

    // Global encounter info, read by trigger persistence and snapshot export
    // Ensures annotations transfer between WarcraftLogs and local logs for same encounter
    CurrentEncounter::instance().set(
        fightName,
        encounterId,
        difficulty,
        0,  // mapId will be derived from mapChangeEvents during export
        durationMs
    );
    if (keystoneLevel > 0) {
        CurrentEncounter::instance().setMythicPlusInfo(static_cast<uint32_t>(keystoneLevel));
    }
    if (encounterId > 0 || keystoneLevel > 0) CurrentEncounter::instance().setKill(killed);  // not for trash

    uiManager_->setWindowTitle("AwowLab - " + fightName + " (WarcraftLogs)");

    // Both benchmark flows ask who to profile before the events are fetched.
    // The roster is already in the report metadata, so picking costs nothing;
    // cancelling here avoids downloading and parsing a fight nobody wanted.
    std::string prepareGuid;
    std::string prepareName;
    uint16_t prepareSpecId = 0;
    bool comparingAgainstReference = false;

    if (benchmark::BenchmarkSession::instance().isPrepareMentorPending() ||
        benchmark::BenchmarkSession::instance().isReportComparePending() || packageNext_) {

        comparingAgainstReference =
            benchmark::BenchmarkSession::instance().isReportComparePending();
        std::vector<PlayAlong::PlayerInfo> roster;
        if (const auto* metadata = wclSession_->getReportMetadata()) {
            for (const auto& actor : metadata->actors) {
                if (actor.actorType != warcraftlogs::WclActorType::Player) continue;
                // The report also lists players the log only saw nearby
                if (!inFight.empty() && std::find(inFight.begin(), inFight.end(), actor.id) == inFight.end()) continue;
                PlayAlong::PlayerInfo player;
                player.guid = actor.guid;
                player.name = actor.name.empty() ? actor.guid : actor.name;
                player.specId = actor.specId;
                player.className = actor.className;
                roster.push_back(std::move(player));
            }
        }

        // Comparing narrows to the reference's class, not its spec. Report
        // metadata names the class for every player but only carries a spec
        // for some - a bare "DemonHunter" icon with no suffix is common - so
        // filtering on spec dropped players who do play it and simply were not
        // labelled. Class is the strongest filter the metadata can support,
        // and a wrong-spec pick is caught by the engine rather than silently
        // compared.
        auto& benchSession = benchmark::BenchmarkSession::instance();
        if (comparingAgainstReference) {
            const std::string wantedClass =
                parser::getClassName(benchSession.specId());

            if (!wantedClass.empty() && wantedClass != "Unknown") {
                const auto squash = [](std::string text) {
                    text.erase(std::remove_if(text.begin(), text.end(),
                                              [](unsigned char c) {
                                                  return std::isspace(c) != 0;
                                              }),
                               text.end());
                    std::transform(text.begin(), text.end(), text.begin(),
                                   [](unsigned char c) {
                                       return static_cast<char>(std::tolower(c));
                                   });
                    return text;
                };

                // "Demon Hunter" from the table vs "DemonHunter" from the
                // report - same class, different spacing.
                const std::string wanted = squash(wantedClass);
                roster.erase(std::remove_if(roster.begin(), roster.end(),
                                            [&](const PlayAlong::PlayerInfo& p) {
                                                return squash(p.className) != wanted;
                                            }),
                             roster.end());
            }
        }

        AWOW_LOG_INFO("BENCHMARK",
            std::string(comparingAgainstReference ? "Compare" : "Prepare") +
            ": offering " + std::to_string(roster.size()) + " players from metadata");

        const auto clearPending = [&benchSession]() {
            benchSession.setPrepareMentorPending(false);
            benchSession.setReportComparePending(false);
        };

        if (roster.empty()) {
            AWOW_LOG_ERROR("BENCHMARK",
                comparingAgainstReference
                    ? "Nobody in this report plays the reference's spec"
                    : "No players in this report's metadata");
            clearPending();
            return false;
        }

        const auto picked = uiManager_->pickBenchmarkPlayer(
            roster, {packageNext_                ? PlayAlong::PickFor::Package
                     : comparingAgainstReference ? PlayAlong::PickFor::Compare
                                                 : PlayAlong::PickFor::Reference,
                     fightName, benchSession.selfPlayerName()});
        if (!picked.selected) {
            AWOW_LOG_INFO("BENCHMARK", "Cancelled before loading the fight");
            clearPending();
            return true;
        }

        prepareGuid = picked.playerGuid;
        prepareName = picked.playerName;
        prepareSpecId = picked.specId;
        AWOW_LOG_INFO("BENCHMARK",
            prepareName + " picked, loading their events");
    }

    AWOW_LOG_INFO("WCL", "Loading fight " + std::to_string(selectedFightId) + " (" + fightName + ")...");
    benchmark::BenchmarkSession::instance().setLoadedSource(
        wclSession_ ? wclSession_->getReportCode() : std::string(),
        std::string(), selectedFightId);

    const bool fightWasCached = wclSession_->isFightCached(selectedFightId);
    // A download spends the user's points: say how many and ask first.
    // Back returns to the report's fight list.
    if (!fightWasCached &&
        !uiManager_->confirmPointsSpend(fightName, awow::estimateFightPoints(durationMs, keystoneLevel > 0))) {
        benchmark::BenchmarkSession::instance().setPrepareMentorPending(false);
        benchmark::BenchmarkSession::instance().setReportComparePending(false);
        pickAnother = true;
        return true;
    }

    ExtractedData extractedData;
    try {
        extractedData = wclSession_->loadFight(selectedFightId, [this, &fightName](const std::string& /*msg*/, float progress) {
            uiManager_->renderProgressFrame(LF("loading.fight", fightName.c_str()), progress);
        });
        noteFightPoints(*wclSession_, selectedFightId, fightWasCached, false);
        indexParsedPlayers(true, wclSession_->getReportCode(), selectedFightId, extractedData);
    } catch (const std::exception& e) {
        std::string error = e.what();
        AWOW_LOG_ERROR("WCL", "Failed to load fight " + std::to_string(selectedFightId) + " from " + wclSession_->getReportCode() + ": " + error);
        noteWclFailure(wclSession_.get(), error);
        return false;
    }

    AWOW_LOG_INFO("WCL", "Parsed " + std::to_string(extractedData.actorEvents.size()) + " position events, "
              + std::to_string(extractedData.spellCastEvents.size()) + " spell cast events, "
              + std::to_string(extractedData.resourceEvents.size()) + " resource events");

    if (takePull_) {
        takePull_(extractedData, selectedFightId);
        return true;
    }

    // Preparing a reference wants the events, not the replay. Building the
    // databases and entering the render loop would be work nobody asked for,
    // and it drops the user into a 3D view when all they wanted was to pick a
    // player and classify some spells.
    // Packaging a report's pull for AI: the picked player's tables, then home
    if (!prepareGuid.empty() && packageNext_) {
        namespace pkg = awow::analysis;
        pkg::FightData fight;
        fight.data = &extractedData;
        fight.info.fightKey = "01_" + std::to_string(encounterId);
        fight.info.sourceName = wclSession_->getReportCode();
        fight.info.fightId = static_cast<uint32_t>(selectedFightId);
        fight.info.encounterId = encounterId;
        fight.info.encounterName = fightName;
        fight.info.difficultyId = difficulty;
        fight.info.keystoneLevel = static_cast<uint32_t>(std::max(keystoneLevel, 0));
        fight.info.durationMs = durationMs;
        fight.info.playerGuid = prepareGuid;
        fight.info.playerName = prepareName;
        fight.info.specId = prepareSpecId;
        for (const auto& info : extractedData.combatantInfoEvents) {
            if (info.player_guid == prepareGuid) fight.info.itemLevel = std::max<uint32_t>(fight.info.itemLevel, info.item_level);
        }
        for (const auto& candidate : wclSession_->getFights()) {
            if (candidate.id == selectedFightId) fight.info.kill = candidate.kill;
        }
        writeAnalysisPackage(fight, pkg::PackageSource::Wcl, prepareName);
        return true;
    }

    if (!prepareGuid.empty()) {
        auto& benchSession = benchmark::BenchmarkSession::instance();

        if (comparingAgainstReference) {
            // Measure this pull against the reference and show the result.
            // Never opens the replay: the report card is the answer, and the
            // replay is something the user opens from it if they want it.
            AWOW_LOG_INFO("BENCHMARK", "Comparing " + prepareName + " to the reference");

            const auto& result = benchSession.compareAgainst(
                extractedData, prepareGuid, prepareName);

            if (!result.valid) {
                AWOW_LOG_INFO("BENCHMARK",
                    "Comparison blocked: " + result.blockingReason);

                // Unconfirmed classifications are the one blocker the user can
                // clear right here, so offer that instead of a dead end.
                if (result.blockingReason == "unconfirmed_spells") {
                    uiManager_->runClassificationReview(benchSession.specId(),
                                                        benchSession.spellNames());
                    // The user's side is re-extracted, not just re-scored -
                    // the rulings that just landed decide what its numbers
                    // even mean, and the events are right here. The reference
                    // was built on an earlier night from a log this flow does
                    // not have; if its rulings moved too, the card says so
                    // and offers a rebuild.
                    benchSession.compareAgainst(extractedData, prepareGuid,
                                                prepareName);
                }
            }

            AWOW_LOG_INFO("BENCHMARK",
                std::string("Comparison ") +
                (benchSession.result().valid ? "ready - showing the report card"
                                             : "could not run"));

            showBenchmarkReport();

            benchSession.setReportComparePending(false);
            return true;
        }

        AWOW_LOG_INFO("BENCHMARK", "Building reference for " + prepareName);

        // The origin comes from setLoadedSource above, which recorded the
        // report code and fight id when this log was opened.
        prepareMentorFrom(extractedData, prepareGuid, prepareName, prepareSpecId);

        benchSession.setPrepareMentorPending(false);
        return true;
    }

    EncounterDataLoader loader;
    loader.setPerformanceMonitoring(true);
#ifndef NDEBUG
    loader.setDebugDumping(true, "wcl_");
#endif
    DatabaseBundle bundle = loader.loadFromExtractedData(extractedData);

    if (!bundle.isValid()) {
        AWOW_LOG_ERROR("WCL", "Failed to create database bundle");
        return false;
    }

    loader.loadIntoUI(uiManager_.get(), bundle, extractedData, CurrentEncounter::instance().getId());


    uiManager_->setExportCallback(exportSnapshot);

    startAtMoment();
    uiManager_->resetNavigationFlags();
    uiManager_->run();

    uiManager_->unloadDatabases();
    pickAnother = !fromPlan_ && awow::nextAfterReplay(awow::ReplaySource::WarcraftLogs,
                                        replayExitReason(*uiManager_)) ==
                  awow::ReplayNext::FightSelector;
    return true;
}

bool Application::loadMentorSourceEvents(ExtractedData& data) {
    auto& benchSession = benchmark::BenchmarkSession::instance();
    const auto origin = benchSession.mentorOrigin();
    if (!origin.isValid()) {
        AWOW_LOG_WARNING("BENCHMARK",
            "The reference has no recorded source to reopen");
        return false;
    }

    if (!origin.reportCode.empty()) {
        // Cached reports only. A rebuild is a consequence of the user changing
        // a spell role, and silently spending API budget on it is not a cost
        // they asked for.
        //
        // A session of its own: wclSession_ is open on whatever report the
        // user is looking at now, which need not be the reference's. It is
        // given no access token, so a cache miss fails instead of fetching.
        warcraftlogs::WarcraftLogsSession session;
        session.setCacheEnabled(true, kWclCacheDir);
        if (!session.initialize(origin.reportCode) || !session.fetchReport()) {
            AWOW_LOG_WARNING("BENCHMARK",
                "The reference's report is not cached: " + session.getLastError());
            return false;
        }
        try {
            data = session.loadFight(origin.fightId, nullptr);
        } catch (const std::exception& e) {
            AWOW_LOG_ERROR("BENCHMARK",
                std::string("Could not reload the report: ") + e.what());
            return false;
        }
    } else {
        LogSession session;
        if (!session.open(origin.logPath)) {
            AWOW_LOG_ERROR("BENCHMARK",
                "Could not reopen " + origin.logPath);
            return false;
        }

        const auto* profile = benchSession.mentorProfile();
        if (!profile) return false;

        // Found by boss id, not by the index recorded at prepare time: a log
        // that has grown since then has different indices, and rebuilding
        // against the wrong pull would be worse than not rebuilding at all.
        // Benchmarking is raid-only for now, so the id identifies the fight.
        const auto& encounters = session.getEncounters();
        size_t index = encounters.size();
        for (size_t i = 0; i < encounters.size(); ++i) {
            if (encounters[i].encounterId == profile->encounterId) {
                index = i;
                break;
            }
        }
        if (index == encounters.size()) {
            AWOW_LOG_ERROR("BENCHMARK",
                "Could not find the original encounter in " + origin.logPath);
            return false;
        }

        data = OutputWriter::extractAllEvents(session.getEncounterLines(index));
    }

    return true;
}

bool Application::reopenMentorPrepare() {
    auto& benchSession = benchmark::BenchmarkSession::instance();

    const auto* profile = benchSession.mentorProfile();
    if (!profile) return false;

    // Captured before the reload: prepareMentorFrom re-cuts the profile, and
    // reading these back off it afterwards would read the new one.
    const std::string playerGuid = profile->origin.actorGuid;
    const std::string playerName = profile->playerName;
    const uint16_t specId = profile->specId;

    ExtractedData data;
    if (!loadMentorSourceEvents(data)) {
        return false;
    }

    // Straight back into the same three steps, against the mentor's own log
    // rather than whatever happens to be loaded. prepareMentorFrom re-cuts on
    // the way out, so a role, phase or weight changed here lands in the
    // numbers before the preview reappears.
    prepareMentorFrom(data, playerGuid, playerName, specId);
    return true;
}

void Application::prepareMentorFrom(const ExtractedData& data,
                                    const std::string& playerGuid,
                                    const std::string& playerName,
                                    uint16_t specId) {
    auto& benchSession = benchmark::BenchmarkSession::instance();

    // The prepare flow stops before EncounterDataLoader runs, so nothing else
    // hands the session these events - and without them the phase step has no
    // spells or emotes to offer, leaving fixed-time splits as the only option.
    benchSession.setLiveExtractedData(&data);

    const size_t pending = benchSession.setMentor(
        data, playerGuid, playerName, specId, std::string(),
        CurrentEncounter::instance().getName(),
        CurrentEncounter::instance().getId(),
        CurrentEncounter::instance().getDifficulty());

    AWOW_LOG_INFO("BENCHMARK",
        "Reference built - " + std::to_string(pending) + " spells to classify");

    // Spell roles, phases and mob weights all shape what the extractor
    // produces, so all three are settled before the reference is kept. The
    // profile above exists only to generate the suggestions the first step
    // rules on; it is re-cut below once those answers are in.
    if (!uiManager_->runPrepareWizard(specId, playerName,
                                      benchSession.spellNames())) {
        // Cancelled: leave nothing half-prepared behind, and drop the events
        // pointer before returning past the clear at the end.
        benchSession.clear();
        benchSession.setLiveExtractedData(nullptr);
        AWOW_LOG_INFO("BENCHMARK", "Prepare cancelled");
        return;
    }

    if (benchSession.refreshMentorAfterReview(data)) {
        AWOW_LOG_INFO("BENCHMARK", "Reference cut with the chosen settings");
    }

    // Show what was built, so a broken reference is caught now rather than
    // in a confusing comparison later. "Change prepared log" reopens the
    // three steps against the log still in hand and re-cuts, so a changed
    // spell role, phase boundary or mob weight shows up straight away.
    while (uiManager_->runMentorPreview(benchSession.spellNames())) {
        if (!uiManager_->runPrepareWizard(specId, playerName,
                                          benchSession.spellNames())) {
            break;   // Cancelled out of the settings; keep what was built.
        }
        if (benchSession.refreshMentorAfterReview(data)) {
            AWOW_LOG_INFO("BENCHMARK", "Reference re-cut after settings change");
        }
    }

    // These events belong to the caller and are about to go out of scope, so
    // the session must not keep pointing at them.
    benchSession.setLiveExtractedData(nullptr);
}

void Application::showBenchmarkReport() {
    uiManager_->runBenchmarkReport();

    // The card closed asking to go back to the reference. Done here rather
    // than in the panel: the mentor's own log has to be re-opened, and only
    // this layer can reach a file or a report.
    //
    // Opens the prepare steps rather than re-cutting silently, because the
    // reason to come back is rarely just a spell role - a phase boundary or a
    // mob weight is as likely, and all three live in those steps.
    auto& benchSession = benchmark::BenchmarkSession::instance();
    if (benchSession.isMentorRebuildRequested()) {
        benchSession.clearMentorRebuildRequest();
        if (!reopenMentorPrepare()) {
            // Both paths read the same origin, so there is nothing to fall
            // back to - the profile predates origins being recorded, or the
            // report is no longer cached. loadMentorSourceEvents logged why.
            AWOW_LOG_WARNING("BENCHMARK",
                "Could not reopen the reference; it is unchanged");
        }
    }
}

bool Application::runWarcraftLogsFlowWithFight(const std::string& reportCode, int32_t fightId) {
    const std::string url = reportFightUrl(reportCode, fightId);
    AWOW_LOG_INFO("WCL", "Loading cached fight via URL: " + url);
    return runWarcraftLogsFlow(url, storedWclAccessToken());
}

bool Application::runPackageForAnalysis(const std::string& filepath, int32_t pullStartMs) {
    if (!loadCombatLog(filepath, true)) {
        AWOW_LOG_ERROR("PACKAGE", "Failed to load combat log: " + filepath);
        uiManager_->setLandingToolResult({true, false, L("common.package_a_fight_for_ai"), {}, L("package.err_no_pulls"), {}});
        return false;
    }

    // The pull picked on the home page, found by where it starts
    pendingPullStartMs_ = pullStartMs;
    const std::optional<size_t> pickedPull = takePendingPull();
    const auto& current = logSession_->getEncounters();
    if (!pickedPull || *pickedPull >= current.size()) {
        AWOW_LOG_INFO("PACKAGE", "The picked pull is no longer in this log");
        uiManager_->setLandingToolResult({true, false, L("common.package_a_fight_for_ai"), {}, L("package.err_no_pulls"), {}});
        clearCombatLog();
        return false;
    }
    const size_t index = *pickedPull;
    const auto& segment = current[index];

    auto lines = logSession_->getEncounterLines(index);
    if (lines.empty()) {
        AWOW_LOG_ERROR("PACKAGE", "Selected encounter tokenized to nothing");
        clearCombatLog();
        return false;
    }
    ExtractedData data = OutputWriter::extractAllEvents(lines);

    // Whose pull this is. COMBATANT_INFO names everyone who was there, and it
    // is already parsed, so there is no need to re-read the file for a roster.
    std::vector<PlayAlong::PlayerInfo> players;
    players.reserve(data.combatantInfoEvents.size());
    for (const auto& info : data.combatantInfoEvents) {
        auto nameIt = data.guidToNameMap.find(info.player_guid);
        players.push_back({info.player_guid,
                           nameIt == data.guidToNameMap.end() ? info.player_guid
                                                             : nameIt->second,
                           info.spec_id,
                           {}});
    }
    if (players.empty()) {
        AWOW_LOG_ERROR("PACKAGE",
                       "No COMBATANT_INFO in this encounter, so there is nobody to scope to");
        uiManager_->setLandingToolResult({true, false, L("common.package_a_fight_for_ai"), {}, L("package.err_no_players"), {}});
        clearCombatLog();
        return false;
    }

    const auto picked = uiManager_->pickBenchmarkPlayer(
        players, {PlayAlong::PickFor::Package, segment.encounterName,
                  benchmark::BenchmarkSession::instance().selfPlayerName()});
    if (!picked.selected) {
        AWOW_LOG_INFO("PACKAGE", "No character picked. Returning to landing page.");
        clearCombatLog();
        return true;
    }

    namespace pkg = awow::analysis;
    pkg::FightData fight;
    fight.data = &data;
    fight.info = pkg::fightInfoFromSegment(
        segment, data, picked.playerGuid, static_cast<uint32_t>(index + 1),
        std::filesystem::path(filepath).filename().string());
    const bool written = writeAnalysisPackage(fight, pkg::PackageSource::LocalLog, picked.playerName);
    clearCombatLog();
    return written;
}

bool Application::writeAnalysisPackage(awow::analysis::FightData& fight, awow::analysis::PackageSource source,
                                       const std::string& playerName) {
    // The tools' folder, asked for once on the baselines page rather than
    // every time
    const std::string outputDir = awow::toolsFolder();
    std::error_code folderError;
    std::filesystem::create_directories(std::filesystem::path(reinterpret_cast<const char8_t*>(outputDir.c_str())),
                                        folderError);

    namespace pkg = awow::analysis;
    pkg::PackageRequest request;
    request.type = pkg::PackageType::ReviewEncounter;
    request.source = source;

    SpellNameDatabase::instance().loadSpellIds(fight.data->collectAllSpellIds());
    request.resolveSpellName = shippedSpellNameResolver();

    const auto result = pkg::buildPackage(outputDir, request, {fight});

    ToolResult shown;
    shown.open = true;
    shown.caption = L("common.package_a_fight_for_ai");
    shown.ok = result.ok;
    if (!result.ok) {
        AWOW_LOG_ERROR("PACKAGE", "Could not write the package: " + result.error);
        shown.status = LF("tool.err_write", result.error.c_str());
        uiManager_->setLandingToolResult(shown);
        return false;
    }

    AWOW_LOG_INFO("PACKAGE", "Wrote " + std::to_string(result.fileCount)
                                 + " files to " + result.zipPath);
    shown.path = result.zipPath;
    shown.file = std::filesystem::path(reinterpret_cast<const char8_t*>(result.zipPath.c_str())).filename().string();
    char size[32];
    std::snprintf(size, sizeof(size), "%.1f MB", static_cast<double>(result.zipBytes) / (1024.0 * 1024.0));
    shown.status = LF("package.done", fight.info.encounterName.c_str(), playerName.c_str(),
                      static_cast<int>(result.fileCount), size);
    uiManager_->setLandingToolResult(shown);
    return true;
}
