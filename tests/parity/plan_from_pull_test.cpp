// Hidden: plans made of cached fights, against what the replay shows of the same pull. Give a cache in AWL_PLAN_CACHE. It
// prints no names: players are numbers.
#include "Animation/ActorPositionInterpolator.h"
#include "Core/Plan/PlanCheck.h"
#include "Core/Plan/PlanDesk.h"
#include "Core/Plan/PlanFromPull.h"
#include "Core/SpellNameDatabase.h"
#include "Database/Encounter/SpellFacts.h"
#include "Planner/PullGuide.h"
#include "Settings/WclSettings.h"
#include "UnifiedSettings.h"
#include "WarcraftLogsSession.h"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>

namespace fs = std::filesystem;
using namespace fight_plan;

namespace {

// Where the replay draws somebody, from the middle of the arena
std::optional<Spot> replayed(const std::map<std::string_view, std::vector<ActorEvent>>& events, std::string_view guid, double t, const FightPlan& plan) {
    const auto its = events.find(guid);
    if (its == events.end()) return std::nullopt;
    ActorPositionInterpolator interpolator;
    const auto now = static_cast<int32_t>(std::lround(t * 1000));
    std::vector<ActorEvent> window;
    for (const ActorEvent& e : its->second) {
        if (std::abs(e.timestamp_ms - now) <= 5000) window.push_back(e);
    }
    const auto where = interpolator.interpolatePositions(window, now);
    const auto it = where.find(guid);
    if (it == where.end()) return std::nullopt;
    return Spot{plan.middleY - it->second.y, it->second.x - plan.middleX};
}

}  // namespace

// Puts pulls into that cache: "report:fight report:fight" in AWL_PLAN_FETCH, with the sign-in the app has in this folder
TEST_CASE("pulls for plans, into the cache", "[.plan-fetch]") {
    const char *root = std::getenv("AWL_PLAN_CACHE"), *wanted = std::getenv("AWL_PLAN_FETCH");
    if (!root || !wanted) SKIP("no cache in AWL_PLAN_CACHE, or no pulls in AWL_PLAN_FETCH");
    SettingsCache::instance().initialize();
    const std::string token = WclSettings::readFrom(SettingsCache::instance().get()).accessToken;
    if (token.empty()) SKIP("not signed in");
    SpellNameDatabase::instance().setDataDirectory(SPELL_NAMES_DIR);
    std::istringstream list(wanted);
    for (std::string one; list >> one;) {
        const size_t colon = one.find(':');
        REQUIRE(colon != std::string::npos);
        warcraftlogs::WarcraftLogsSession session;
        session.setCacheEnabled(true, root);
        session.setUserAccessToken(token);
        session.setRequestTimeout(120000);
        REQUIRE(session.initialize(one.substr(0, colon)));
        REQUIRE(session.fetchReport());
        const int32_t fight = std::stoi(one.substr(colon + 1));
        if (!session.isFightCached(fight)) session.loadFight(fight);
        CHECK(session.isFightCached(fight));
    }
}

TEST_CASE("plans made of cached fights", "[.plan-from-pull]") {
    const char* root = std::getenv("AWL_PLAN_CACHE");
    if (!root) SKIP("no cache in AWL_PLAN_CACHE");
    const char* only = std::getenv("AWL_PLAN_ONLY");          // an encounter
    const char* out = std::getenv("AWL_PLAN_OUT");            // a folder for the plans, with stand-ins for names
    const fs::path data = SEASON_DATA_DIR;
    SpellNameDatabase::instance().setDataDirectory(SPELL_NAMES_DIR);
    spell_facts::Store facts;
    REQUIRE(facts.load((data / "enemy_spell_facts.json").string()));
    int count = 0;
    std::map<uint32_t, std::pair<FightPlan, PullSketch>> others;      // the last pull of each boss
    for (const auto& report : fs::directory_iterator(root)) {
        warcraftlogs::WarcraftLogsSession session;
        session.setCacheEnabled(true, root);
        if (!session.initialize(report.path().filename().string()) || !session.fetchReport()) continue;
        for (const auto& fight : session.getFights()) {
            if (fight.encounterID == 0 || !session.isFightCached(fight.id)) continue;
            if (only && std::atoi(only) != fight.encounterID % 50000) continue;
            const ExtractedData pull = session.loadFight(fight.id);
            const double seconds = fight.duration() / 1000.0;
            const auto began = std::chrono::steady_clock::now();
            const PullInfo info = planner::guideTo(data, pull, static_cast<uint32_t>(fight.encounterID % 50000), static_cast<uint16_t>(fight.difficulty == 5 ? 16 : fight.difficulty == 4 ? 15 : 14), seconds, fight.name, facts);
            const auto guided = std::chrono::steady_clock::now();
            const PullSketch sketch = sketchOf(pull, info);
            const auto read = std::chrono::steady_clock::now();
            FightPlan plan = planFrom(sketch, 0, seconds, "Pull");
            for (size_t i = 0; i < plan.players.size(); ++i) plan.players[i].name = "Player " + std::to_string(i + 1);
            const std::string text = writePlan(plan);
            const auto again = readPlan(text);
            const std::string wrong = again ? std::string() : again.error();
            CAPTURE(plan.encounterName, wrong);
            CHECK(again);
            if (out) std::ofstream(fs::path(out) / (std::to_string(plan.encounter) + "-" + std::to_string(count++) + ".awplan"), std::ios::binary) << text;
            if (!again) continue;
            const auto made = std::chrono::steady_clock::now();
            const PlannedFight played = playPlan(*again);
            const PlanSheet sheet(*again, played);
            const auto acted = std::chrono::steady_clock::now();
            const auto ms = [](auto a, auto b) { return std::chrono::duration_cast<std::chrono::milliseconds>(b - a).count(); };
            std::cout << "\n===== " << plan.encounterName << " " << plan.difficulty << " " << plan.seconds << " s, " << plan.players.size() << " players, " << plan.casts.size()
                      << " casts, " << plan.jobs.size() << " jobs, " << plan.moves.size() << " key frames; ms guide " << ms(began, guided) << " read " << ms(guided, read) << " plan "
                      << ms(read, made) << " play " << ms(made, acted) << "\n";
            const auto tell = [](const char* what, const FightPlan& by, const PullSketch& pulled) {
                const PlanCheck check = checkPull(by, PlanSheet(by, playPlan(by)), pulled);
                std::map<Verdict::Is, int> sums;
                for (const Verdict& one : check.verdicts) ++sums[one.is];
                const auto casts = matchCasts(by, pulled);
                std::cout << "  check " << what << ": casts matched " << std::ranges::count_if(casts, [](const auto& c) { return c.has_value(); }) << " of " << casts.size() << ", skipped "
                          << check.skipped.size() << "; there " << sums[Verdict::Is::There] << ", late " << sums[Verdict::Is::Late] << ", away " << sums[Verdict::Is::Away] << ", dead "
                          << sums[Verdict::Is::Dead] << ", unknown " << sums[Verdict::Is::Unknown] << "\n";
                return check;
            };
            FightPlan own = planFrom(sketch, 0, seconds, "Pull");
            std::vector<double> gaps;            // seconds without a word from somebody, when they had to be somewhere
            for (const Verdict& one : checkPull(own, PlanSheet(own, playPlan(own)), sketch).verdicts) {
                const PullSketch::Track& track = sketch.people[one.person].track;
                const auto next = std::ranges::lower_bound(track, one.at, {}, &PullSketch::Point::t);
                if (one.is != Verdict::Is::Dead && next != track.begin() && next != track.end()) gaps.push_back(next->t - std::prev(next)->t);
            }
            std::ranges::sort(gaps);
            if (!gaps.empty()) std::cout << "  position gaps, " << gaps.size() << ": median " << gaps[gaps.size() / 2] << ", 9 of 10 under " << gaps[gaps.size() * 9 / 10] << ", longest " << gaps.back() << "\n";
            for (const Verdict& one : tell("itself", own, sketch).verdicts) {
                if (one.missed()) std::cout << "    " << own.jobs[one.job].id << " does " << static_cast<int>(own.jobs[one.job].does) << " at " << one.at << " away " << one.away << "\n";
            }
            if (const auto before = others.find(plan.encounter); before != others.end()) tell("the pull before it by this plan", own, before->second.second);
            others.insert_or_assign(plan.encounter, std::pair(own, sketch));
            for (const PullSketch::Thrown& one : sketch.thrown) std::cout << "  thrown " << one.from << " to " << one.until << "\n";
            for (const FightStage& s : plan.stages) std::cout << "  stage " << s.at.seconds << " " << s.name << " (" << s.phase << ")\n";

            std::map<std::string_view, std::vector<ActorEvent>> events;
            for (const ActorEvent& e : pull.actorEvents) events[e.source_guid].push_back(e);
            std::map<std::string, std::string> guids;             // by id in the plan
            size_t person = 0;
            for (const Player& p : plan.players) guids[p.id] = sketch.people[person++].guid;
            const PlanLookup lookup(*again);
            // Every place against the replay
            int near_ = 0, far_ = 0, unknown = 0, reached = 0, missed = 0;
            double worst = 0;
            for (size_t m = 0; m < again->moves.size(); ++m) {
                const Move& move = again->moves[m];
                if (!move.rough) continue;
                const double at = lookup.secondsOf(move.at);
                const auto who = lookup.membersOf(move.who, at);
                if (who.size() != 1 || !guids.contains(who.front())) continue;
                const auto real = replayed(events, guids[who.front()], at, *again);
                if (!real) {
                    ++unknown;
                    continue;
                }
                double off = std::hypot(real->east - move.to.spot.east, real->north - move.to.spot.north);
                // Somebody who comes to stand in something is still on their way when it gets them; the plan has where they stayed
                if (off > 1 && move.until && lookup.jobCalled(move.who.front())->does == Does::Soak) {
                    if (const auto later = replayed(events, guids[who.front()], (at + lookup.secondsOf(*move.until)) / 2, *again)) {
                        off = std::hypot(later->east - move.to.spot.east, later->north - move.to.spot.north);
                    }
                }
                worst = (std::max)(worst, off);
                (off <= 1 ? near_ : far_)++;
                const Spot there = sheet.whereIs(who.front(), at);
                (std::hypot(there.east - move.to.spot.east, there.north - move.to.spot.north) <= 1.5 ? reached : missed)++;
            }
            std::cout << "  places within 1 yd of the replay: " << near_ << ", further: " << far_ << " (worst " << worst << "), not in the replay then: " << unknown
                      << "; players there in the plan: " << reached << ", not: " << missed << "\n";
            // From one stage into the next, on its own: the same casts by the same number, each with what it brings
            for (size_t s = 1; s < sketch.stages.size(); ++s) {
                const double change = sketch.stages[s].at, from = (std::max)(0.0, change - 20), until = (std::min)(seconds, change + 30);
                const FightPlan part = planFrom(sketch, from, until, "Change");
                CHECK(readPlan(writePlan(part)));
                size_t begun = 0;
                for (const PullSketch::Cast& cast : sketch.casts) {
                    if (cast.at < from - 1e-6 || cast.at >= until) continue;
                    REQUIRE(begun < part.casts.size());
                    const Cast& its = part.casts[begun++];
                    CHECK(its.nth == cast.nth);
                    CHECK(std::abs(its.at.seconds - (cast.at - from)) < 0.11);
                }
                CHECK(begun == part.casts.size());
                REQUIRE_FALSE(part.stages.empty());
                CHECK(part.stages.back().at.seconds <= until - from);
                CHECK(std::ranges::any_of(part.stages, [&](const FightStage& stage) { return stage.name == sketch.stages[s].name && std::abs(stage.at.seconds - (change - from)) < 0.11; }));
                for (const Job& job : part.jobs) CHECK(castCalled(part, job.cast));
                std::cout << "  into " << sketch.stages[s].name << ": " << part.casts.size() << " casts, " << part.jobs.size() << " jobs, stages at";
                for (const FightStage& stage : part.stages) std::cout << " " << stage.at.seconds;
                std::cout << "\n";
            }
            for (const SheetAbility& ability : sheet.abilities()) {
                std::cout << "  " << ability.name << "\n";
                for (const SheetTurn& turn : ability.turns) {
                    std::cout << "    " << std::lround(turn.begins);
                    std::string kind;
                    for (const size_t j : turn.jobs) {
                        if (const std::string title = sheet.kindTitle(j); title != kind) std::cout << " | " << (kind = title) << ":";
                        const Job& job = *sheet.jobs()[j].job;
                        const auto frame = std::ranges::find(again->moves, std::vector<std::string>{job.id}, &Move::who);
                        std::cout << " " << sheet.jobs()[j].number;
                        if (frame == again->moves.end()) std::cout << "(no spot)";
                        else std::cout << "(" << std::lround(frame->to.spot.east) << "," << std::lround(frame->to.spot.north) << " by " << frame->at.seconds << ")";
                    }
                    std::cout << "\n";
                }
            }
        }
    }
}
