#include "Core/Tools/BaselineRun.h"

#include "Core/ErrorLogger.h"
#include "Core/SeasonEncounters.h"
#include "Core/Settings/WclSettings.h"
#include "Core/SpellNameDatabase.h"
#include "Core/WarcraftLogsSession.h"
#include "Database/AnalysisPackage/PackageBuilder.h"
#include "Database/EventTypes.h"
#include "Models/Fight.h"
#include "Models/RankingSample.h"
#include "Models/SeasonZones.h"
#include "Parser/Include/Parser/SpecializationColors.h"
#include "warcraftlogs_manager/include/Storage/ResponseCache.h"

#include <ctime>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <iterator>
#include <set>
#include <unordered_map>

namespace awow::baseline {
namespace {

constexpr const char* kWclCacheDir = "./wcl_cache";

// How many ranked pulls to fetch per encounter. Each one costs a query and the
// rankings hand back hundreds, so this takes the top few: enough to see how the
// spec is played, without spending an hour of the rate limit on evidence that
// repeats itself.
constexpr size_t kPullsPerEncounter = 3;

// A report's metadata and one player's events, as measured
constexpr int kPointsPerPull = 3;

// One run downloads at most this many points' worth, then pauses until the
// points refill: under half the smallest account's hour (100), so a baseline
// never empties it. Downloads are cached, so the next run picks up where this
// one stopped and pays only for what is left.
constexpr int kBatchPoints = 45;

warcraftlogs::ZoneKind zoneKindFor(Content content) {
    switch (content) {
        case Content::Raid:  return warcraftlogs::ZoneKind::Raid;
        case Content::Dummy: return warcraftlogs::ZoneKind::Dummy;
        case Content::Dungeon:
        default:             return warcraftlogs::ZoneKind::Dungeon;
    }
}

// WCL's difficulty ids: Mythic for raids, the single "Dungeon" for keystones,
// Normal for a dummy zone, which offers nothing else
int32_t difficultyFor(Content content) {
    switch (content) {
        case Content::Raid:  return 5;
        case Content::Dummy: return 3;
        case Content::Dungeon:
        default:             return 10;
    }
}

// Recorded in the manifest so a reader knows which population the package was
// drawn from. A dummy sample and an encounter sample answer different
// questions and must not be pooled.
const char* contentStratum(Content content) {
    switch (content) {
        case Content::Raid:  return "raid";
        case Content::Dummy: return "dummy";
        case Content::Dungeon:
        default:             return "dungeon";
    }
}

// Kept beside the rest of the WCL cache rather than in a folder the user
// picks, so a second baseline costs no queries. Named with the API spelling
// so the file and the query that filled it can't disagree.
std::filesystem::path rankingsFile(const Choice& choice, int32_t encounterId) {
    return std::filesystem::path("wcl_cache") / "rankings" /
           (std::to_string(encounterId) + "_" + choice.apiClassName + "_" + choice.specName + ".json");
}

std::string readFile(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) return {};
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// The top few pulls per encounter, in ranking order
std::vector<const warcraftlogs::RankedPull*> choosePulls(const warcraftlogs::RankingSample& sample) {
    std::vector<const warcraftlogs::RankedPull*> chosen;
    std::unordered_map<int32_t, size_t> taken;
    for (const auto& pull : sample.pulls) {
        size_t& count = taken[pull.encounterId];
        if (count >= kPullsPerEncounter) continue;
        ++count;
        chosen.push_back(&pull);
    }
    return chosen;
}

}  // namespace

std::vector<std::string> classNames() {
    std::vector<std::string> names;
    std::set<std::string> seen;
    size_t count = 0;
    const uint16_t* ids = parser::allSpecIds(count);
    for (size_t i = 0; i < count; ++i) {
        const char* cls = parser::getClassName(ids[i]);
        if (cls && *cls && seen.insert(cls).second) names.emplace_back(cls);
    }
    std::sort(names.begin(), names.end());
    return names;
}

// The tables carry an extra "initial" spec per class, for a character that
// has not chosen yet, named after the class itself; it has nothing to rank
std::vector<uint16_t> specsOfClass(const std::string& className) {
    std::vector<uint16_t> specs;
    size_t count = 0;
    const uint16_t* ids = parser::allSpecIds(count);
    for (size_t i = 0; i < count; ++i) {
        const char* cls = parser::getClassName(ids[i]);
        if (!cls || className != cls) continue;
        const char* spec = parser::getSpecName(ids[i]);
        if (!spec || !*spec || className == spec) continue;
        specs.push_back(ids[i]);
    }
    return specs;
}

Choice choiceFor(uint16_t specId, const std::string& heroTree, Content content) {
    Choice choice;
    choice.specId = specId;
    if (const char* cls = parser::getClassName(specId)) choice.className = cls;
    choice.apiClassName = parser::wclClassName(specId);
    if (const char* spec = parser::getSpecName(specId)) choice.specName = spec;
    choice.heroTree = heroTree;
    choice.content = content;
    return choice;
}

std::string zipName(const Choice& choice) {
    // The package builder names the file; ask it with a stand-in fight
    awow::analysis::PackageRequest request;
    request.type = awow::analysis::PackageType::BaselineSample;
    std::vector<awow::analysis::FightData> fights(1);
    fights[0].info.specId = choice.specId;
    return awow::analysis::packageFileName(request, fights);
}

std::vector<SeasonEncounterChoice> seasonEncounters(Content content) {
    std::vector<SeasonEncounterChoice> out;
    const std::string zonesJson = readFile(seasonZonesFile());
    if (zonesJson.empty()) return out;
    for (const auto& zone : warcraftlogs::parseSeasonZones(zonesJson, zoneKindFor(content))) {
        for (const auto& encounter : zone.encounters) out.push_back({encounter.id, encounter.name});
    }
    return out;
}

Plan plan(const Choice& choice) {
    Plan out;
    const std::filesystem::path zonesPath = seasonZonesFile();
    const std::string zonesJson = readFile(zonesPath);
    if (zonesJson.empty()) return out;
    out.haveSeason = true;
    std::error_code error;
    const auto written = std::filesystem::last_write_time(zonesPath, error);
    if (!error) {
        out.seasonListAtMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                 std::chrono::clock_cast<std::chrono::system_clock>(written).time_since_epoch())
                                 .count();
    }

    const auto zones = warcraftlogs::parseSeasonZones(zonesJson, zoneKindFor(choice.content));
    if (zones.empty()) return out;
    out.seasonName = zones.front().name;

    warcraftlogs::RankingSample sample;
    for (const auto& zone : zones) {
        for (const auto& encounter : zone.encounters) {
            if (choice.encounterId != 0 && encounter.id != choice.encounterId) continue;
            ++out.encounters;
            const std::string json = readFile(rankingsFile(choice, encounter.id));
            if (json.empty()) {
                // Not fetched yet: assume the usual three, none of them saved
                out.pulls += static_cast<int>(kPullsPerEncounter);
                continue;
            }
            ++out.rankingsSaved;
            (void)warcraftlogs::parseRankingReply(json, encounter.id, sample);
        }
    }
    const warcraftlogs::ResponseCache cache(kWclCacheDir);
    for (const auto* pull : choosePulls(sample)) {
        ++out.pulls;
        if (cache.hasCachedReport(pull->reportCode)) ++out.pullsSaved;
    }
    out.points = (out.pulls - out.pullsSaved) * kPointsPerPull;
    return out;
}

// --- The run ----------------------------------------------------------------------

Run::~Run() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
}

void Run::start(const Choice& choice, const std::string& folder, const std::string& token) {
    if (thread_.joinable()) thread_.join();
    stop_ = false;
    done_ = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        progress_ = Progress{};
        ++version_;
    }
    thread_ = std::thread(&Run::work, this, choice, folder, token);
}

bool Run::poll(Progress& out) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (version_ == seen_) return false;
    seen_ = version_;
    const int points = progress_.pointsSpent;
    progress_.pointsSpent = 0;
    out = progress_;
    out.pointsSpent = points;
    return true;
}

void Run::work(Choice choice, std::string folder, std::string token) {
    const auto finish = [this](Failure failure, std::string detail = {}) {
        update([&](Progress& p) {
            p.finished = true;
            p.failure = failure;
            p.detail = std::move(detail);
        });
        done_ = true;
    };

    // Its own session: nothing here touches the one the replay flows use
    warcraftlogs::WarcraftLogsSession session;
    session.setCacheEnabled(true, kWclCacheDir);
    if (!token.empty()) session.setUserAccessToken(token);

    // 1. The season list, from disk when it is recent
    std::string zonesJson;
    bool wasFresh = false;
    const std::string zonesError = session.loadWorldZones(seasonZonesPath().string(), false, zonesJson, &wasFresh);
    // No copy fetched and none to be had: the shipped listing names the season
    // as well, and the rankings step reports a sign-in problem itself
    if (!zonesError.empty()) zonesJson = readFile(shippedSeasonZonesPath());
    if (zonesJson.empty()) {
        AWOW_LOG_ERROR("BASELINE", zonesError);
        finish(awow::isSignInError(zonesError) ? Failure::SignIn : Failure::Network, zonesError);
        return;
    }
    const auto zones = warcraftlogs::parseSeasonZones(zonesJson, zoneKindFor(choice.content));
    if (zones.empty()) {
        finish(Failure::NoSeason);
        return;
    }
    int encounters = 0;
    for (const auto& zone : zones) {
        for (const auto& encounter : zone.encounters) {
            if (choice.encounterId == 0 || encounter.id == choice.encounterId) ++encounters;
        }
    }
    update([&](Progress& p) {
        p.seasonFromDisk = wasFresh;
        p.seasonName = zones.front().name;
        p.encounters = encounters;
        p.step = Step::Rankings;
    });

    // 2. Ranking lists. Class and spec go to the server; the hero tree is
    // recorded in the notes, as the query has no argument for it.
    std::filesystem::create_directories(std::filesystem::path("wcl_cache") / "rankings");
    warcraftlogs::RankingSample sample;
    for (const auto& zone : zones) {
        for (const auto& encounter : zone.encounters) {
            if (choice.encounterId != 0 && encounter.id != choice.encounterId) continue;
            if (stop_) return finish(Failure::Stopped);
            update([&](Progress& p) { p.currentEncounter = encounter.name; });
            const auto path = rankingsFile(choice, encounter.id);
            bool wasCached = false;
            const std::string error = session.loadCharacterRankings(
                encounter.id, choice.apiClassName, choice.specName, difficultyFor(choice.content), path.string(),
                &wasCached);
            if (!error.empty()) {
                AWOW_LOG_WARNING("BASELINE", encounter.name + ": " + error);
                if (awow::isSignInError(error)) return finish(Failure::SignIn, error);
                update([&](Progress& p) {
                    ++p.rankingsDone;
                    p.skipped.push_back({SkipReason::NoRankingList, encounter.name, {}, error});
                });
                continue;
            }
            const std::string parseError = warcraftlogs::parseRankingReply(readFile(path), encounter.id, sample);
            if (!parseError.empty()) AWOW_LOG_WARNING("BASELINE", encounter.name + ": " + parseError);
            update([&](Progress& p) {
                ++p.rankingsDone;
                if (wasCached) ++p.rankingsSaved;
            });
        }
    }

    const auto chosen = choosePulls(sample);
    if (chosen.empty()) return finish(Failure::NoRankings);
    update([&](Progress& p) {
        p.step = Step::Pulls;
        p.pullsTotal = static_cast<int>(chosen.size());
    });

    // 3. The pulls, one player's events each
    namespace pkg = awow::analysis;
    std::vector<ExtractedData> fetched;
    fetched.reserve(chosen.size());   // FightData points into these
    std::vector<pkg::FightData> fights;
    size_t index = 0;
    int batchSpent = 0;
    // This batch's share is used: stop, saying when the points refill
    const auto pause = [&]() {
        const int64_t resetAt = session.userPointsResetAt();
        update([&](Progress& p) {
            p.resumeAt = resetAt > 0 ? resetAt : static_cast<int64_t>(std::time(nullptr)) + 3600;
        });
        finish(Failure::Paused);
    };
    for (const auto* pull : chosen) {
        if (stop_) return finish(Failure::Stopped);
        ++index;
        update([&](Progress& p) {
            p.currentEncounter = pull->encounterName;
            p.currentPlayer = pull->playerName;
        });
        const auto skip = [&](SkipReason reason, std::string detail = {}) {
            update([&](Progress& p) {
                ++p.pullsDone;
                p.skipped.push_back({reason, pull->encounterName, pull->playerName, std::move(detail)});
            });
        };

        const bool reportSaved = warcraftlogs::ResponseCache(kWclCacheDir).hasCachedReport(pull->reportCode);
        if (!reportSaved && batchSpent + kPointsPerPull > kBatchPoints) return pause();
        if (!session.initialize(pull->reportCode) || !session.fetchReport()) {
            const std::string error = session.getLastError();
            if (awow::isUserPointsError(error)) {
                update([&](Progress& p) { p.pointsResetAt = session.userPointsResetAt(); });
                return finish(Failure::PointsSpent, error);
            }
            if (awow::isSignInError(error)) return finish(Failure::SignIn, error);
            skip(SkipReason::ReportUnreadable, error);
            continue;
        }
        if (!reportSaved) warcraftlogs::ResponseCache(kWclCacheDir).markSampled(pull->reportCode);

        // The ranked player among the report's actors, so the fetch is one
        // player's events rather than the whole raid's forty pages. The
        // difficulty is the report's, converted from WCL's numbering.
        int32_t actorId = 0;
        uint32_t difficulty = 0;
        int32_t keystoneLevel = 0;
        if (const auto* metadata = session.getReportMetadata()) {
            for (const auto& actor : metadata->actors) {
                if (actor.name == pull->playerName) {
                    actorId = actor.id;
                    break;
                }
            }
            for (const auto& fight : metadata->fights) {
                if (fight.id == pull->fightId) {
                    difficulty = warcraftlogs::wclDifficultyToWow(fight.difficulty);
                    keystoneLevel = fight.keystoneLevel;
                    break;
                }
            }
        }
        if (actorId == 0) {
            skip(SkipReason::NotInReport);
            continue;
        }

        const bool eventsSaved = session.isFightCached(pull->fightId);
        if (!eventsSaved && batchSpent + 1 > kBatchPoints) return pause();
        ExtractedData data;
        try {
            data = session.loadFight(pull->fightId, nullptr, actorId);
        } catch (const std::exception& e) {
            const std::string error = e.what();
            if (awow::isUserPointsError(error)) {
                update([&](Progress& p) { p.pointsResetAt = session.userPointsResetAt(); });
                return finish(Failure::PointsSpent, error);
            }
            skip(SkipReason::Failed, error);
            continue;
        }
        const int spent = (reportSaved ? 0 : 2) + (eventsSaved ? 0 : 1);
        batchSpent += spent;
        update([&](Progress& p) {
            p.pointsSpent += spent;
            if (session.userPointsResetAt() > 0) p.pointsResetAt = session.userPointsResetAt();
        });
        if (data.combatEvents.empty()) {
            skip(SkipReason::EmptyDownload);
            continue;
        }

        std::string playerGuid;
        for (const auto& [guid, name] : data.guidToNameMap) {
            if (name == pull->playerName) {
                playerGuid = guid;
                break;
            }
        }
        fetched.push_back(std::move(data));
        const ExtractedData& stored = fetched.back();

        pkg::FightData fight;
        fight.data = &stored;
        fight.info.fightKey = std::to_string(index) + "_" + std::to_string(pull->encounterId);
        fight.info.sourceName = pull->reportCode;
        fight.info.fightId = static_cast<uint32_t>(pull->fightId);
        fight.info.encounterId = static_cast<uint32_t>(pull->encounterId);
        fight.info.encounterName = pull->encounterName;
        fight.info.difficultyId = difficulty;
        fight.info.kill = true;   // a ranked pull is a kill by definition
        fight.info.durationMs = static_cast<int32_t>(pull->durationMs);
        fight.info.playerGuid = playerGuid;
        fight.info.playerName = pull->playerName;
        fight.info.specId = choice.specId;
        fight.info.heroTree = choice.heroTree;   // only its pulls were sampled; empty for every tree
        // The ranking's bracket is the item level on a raid boss and the key's
        // level in a dungeon; what the player wore comes first
        for (const auto& info : stored.combatantInfoEvents) {
            if (info.player_guid == playerGuid) fight.info.itemLevel = std::max<uint32_t>(fight.info.itemLevel, info.item_level);
        }
        if (choice.content == Content::Dungeon) {
            fight.info.keystoneLevel = static_cast<uint32_t>(std::max(keystoneLevel > 0 ? keystoneLevel : pull->bracket, 0));
        } else if (choice.content == Content::Raid && fight.info.itemLevel == 0) {
            fight.info.itemLevel = static_cast<uint32_t>(std::max(pull->bracket, 0));
        }
        fights.push_back(std::move(fight));
        update([&](Progress& p) {
            ++p.pullsDone;
            if (reportSaved && eventsSaved) ++p.pullsSaved;
        });
    }
    if (fights.empty()) return finish(Failure::NoFights);
    if (stop_) return finish(Failure::Stopped);

    // 4. The zip. Spell names come from the shipped database so packages from
    // every source read the same; the page draws no spell names meanwhile.
    update([&](Progress& p) {
        p.step = Step::Zip;
        p.currentEncounter.clear();
        p.currentPlayer.clear();
    });
    auto& spellDb = SpellNameDatabase::instance();
    for (const auto& data : fetched) spellDb.loadSpellIds(data.collectAllSpellIds());

    pkg::PackageRequest request;
    request.type = pkg::PackageType::BaselineSample;
    request.source = pkg::PackageSource::Wcl;
    request.notes = choice.className + " " + choice.specName +
                    (choice.heroTree.empty() ? "" : " / " + choice.heroTree) + " baseline from " + zones.front().name;
    request.sampling.present = true;
    request.sampling.rankingMetric = "dps";
    request.sampling.stratum = contentStratum(choice.content);
    request.resolveSpellName = [](uint32_t id) -> std::string_view {
        auto& db = SpellNameDatabase::instance();
        return db.hasSpellName(id) ? std::string_view(db.getSpellName(id)) : std::string_view();
    };

    const auto result = pkg::buildPackage(folder, request, fights);
    if (!result.ok) {
        AWOW_LOG_ERROR("BASELINE", "Package not written: " + result.error);
        return finish(Failure::Write, result.error);
    }
    AWOW_LOG_INFO("BASELINE", "Baseline written: " + result.zipPath);
    update([&](Progress& p) {
        p.step = Step::Done;
        p.zipPath = result.zipPath;
        p.fileCount = result.fileCount;
        p.zipBytes = result.zipBytes;
        p.fights = static_cast<int>(fights.size());
    });
    finish(Failure::None);
}

}  // namespace awow::baseline
