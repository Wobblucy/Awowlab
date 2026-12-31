#include "Core/Plan/PlanDuties.h"

#include "Core/LocalizationManager.h"

#include <algorithm>
#include <cmath>

namespace fight_plan {

namespace {

constexpr size_t kMostNamed = 4;         // of who a step is for; the others are counted
constexpr double kBeside = 4;            // yards: this close to a world marker is at it

// The key frame that says where a job is done, of FightPlan::moves
std::optional<size_t> frameFor(const FightPlan& plan, const std::string& job) {
    for (size_t m = 0; m < plan.moves.size(); ++m) {
        if (std::ranges::contains(plan.moves[m].who, job)) return m;
    }
    return std::nullopt;
}

bool isHeld(Does does) { return does == Does::Boss || does == Does::Add; }

std::optional<WorldMarker::Is> markerBy(const FightPlan& plan, const PlanSheet& sheet, Spot spot, double at) {
    const uint16_t room = (std::max)(sheet.roomAt(at), uint16_t{1});     // 0: a plan without stages
    std::optional<WorldMarker::Is> best;
    double nearest = kBeside;
    for (const WorldMarker& marker : plan.markers) {
        const double from = secondsOf(plan, marker.at), until = marker.until ? secondsOf(plan, *marker.until) : plan.seconds + 1;
        const double yards = std::hypot(marker.spot.east - spot.east, marker.spot.north - spot.north);
        if (marker.room != room || at < from || at >= until || yards > nearest) continue;
        nearest = yards;
        best = marker.is;
    }
    return best;
}

}  // namespace

std::vector<Duty> dutiesOf(const FightPlan& plan, const PlanSheet& sheet, size_t player) {
    std::vector<Duty> duties;
    if (player >= plan.players.size()) return duties;
    const Player& me = plan.players[player];
    const PlanLookup lookup(plan);
    for (size_t i = 0; i < sheet.steps().size(); ++i) {
        const Step& step = sheet.steps()[i];
        Duty duty;
        duty.step = i;
        duty.at = duty.leaves = step.at;
        std::optional<size_t> frame;             // the first that is theirs
        for (const std::vector<size_t>& kind : step.jobs) {
            for (const size_t j : kind) {
                const SheetJob& job = sheet.jobs()[j];
                const bool mine = job.job->whoever.empty() && (std::ranges::contains(job.people, player) || (isHeld(job.job->does) && !job.enemy.empty() && roleOf(me.spec) == Role::Tank));
                if (mine) {
                    duty.jobs.push_back(j);
                    if (!frame) frame = frameFor(plan, job.job->id);
                }
            }
            const SheetJob& first = sheet.jobs()[kind.front()];
            if (!first.job->whoever.empty() && std::ranges::contains(lookup.membersOf(first.job->whoever, step.at), me.id)) duty.maybe.push_back(kind.front());
        }
        for (const size_t m : step.moves) {
            if (plan.moves[m].thrown > 0 || !std::ranges::contains(sheet.frame(m).people, player)) continue;
            duty.moves.push_back(m);
            if (!frame) frame = m;
        }
        if (frame) {
            const SheetFrame& goes = sheet.frame(*frame);
            duty.at = (std::max)(goes.at, goes.walk.there);
            duty.leaves = (std::min)(goes.walk.leaves, duty.at);
            const bool held = !duty.jobs.empty() && isHeld(sheet.jobs()[duty.jobs.front()].job->does);
            duty.beside = markerBy(plan, sheet, held ? sheet.where(plan.moves[*frame].to, duty.at) : sheet.whereIs(me.id, duty.at), duty.at);
        }
        // For what the game picks people for it is time once they have to be at the spots
        if (const auto spot = frame || duty.maybe.empty() ? std::nullopt : frameFor(plan, sheet.jobs()[duty.maybe.front()].job->id)) duty.at = duty.leaves = sheet.frame(*spot).at;
        if (duty.jobs.empty() && duty.maybe.empty() && duty.moves.empty() && noteOf(plan, sheet, step).empty()) continue;
        duties.push_back(std::move(duty));
    }
    return duties;
}

std::vector<std::string> wordsFor(const FightPlan& plan, const PlanSheet& sheet, const Duty& duty, size_t player) {
    std::vector<std::string> words;
    const Step& step = sheet.steps()[duty.step];
    for (const size_t j : duty.jobs) {
        const SheetJob& job = sheet.jobs()[j];
        const std::string number = job.number > 0 ? " " + std::to_string(job.number) : std::string();
        if (job.job->does == Does::Boss) words.push_back(L("planner.duty_boss"));
        else if (job.job->does == Does::Add) words.push_back(LF("planner.duty_add_fmt", sheet.kindTitle(j).c_str()) + number);
        else if (job.job->does == Does::Other && job.job->name.empty()) words.push_back(L("planner.duty_yours"));
        else words.push_back(sheet.kindTitle(j) + number);
    }
    for (const size_t j : duty.maybe) {
        const auto kind = std::ranges::find_if(step.jobs, [&](const std::vector<size_t>& one) { return one.front() == j; });
        const auto spots = std::ranges::count_if(*kind, [&](size_t one) { return sheet.jobs()[one].placed; });
        std::string says = spots == 0 ? std::string(L("planner.duty_maybe")) : spots == 1 ? std::string(L("planner.duty_maybe_one")) : LF("planner.duty_maybe_fmt", static_cast<int>(spots));
        // Which of several things it is
        if (!sheet.jobs()[j].job->name.empty() || duty.maybe.size() > 1) says = sheet.kindTitle(j) + ": " + says;
        words.push_back(std::move(says));
    }
    for (const size_t m : duty.moves) {
        const Move& move = plan.moves[m];
        const bool alone = move.who.size() == 1 && move.who.front() == plan.players[player].id, start = sheet.frame(m).at <= 0.05;
        if (alone) words.push_back(L(start ? "planner.duty_start" : "planner.duty_move"));
        else words.push_back(LF(start ? "planner.duty_start_fmt" : "planner.duty_move_fmt", sheet.titleOf(move.who).c_str()));
    }
    if (words.empty()) return words;
    if (duty.beside) words.front() += ", " + LF("planner.duty_beside_fmt", L(("ctx.marker." + std::string(nameOf(*duty.beside))).c_str()));
    return words;
}

std::vector<std::pair<double, double>> clipsOf(const FightPlan& plan, const PlanSheet& sheet, double most) {
    constexpr double kBefore = 3;            // so it can be seen coming
    std::vector<double> cuts{0};
    for (const FightStage& stage : plan.stages) {
        if (const double at = secondsOf(plan, stage.at); at > cuts.back() + 1 && at < plan.seconds - 1) cuts.push_back(at);
    }
    cuts.push_back(plan.seconds);
    std::vector<std::pair<double, double>> clips;
    for (size_t i = 0; i + 1 < cuts.size(); ++i) {
        double from = cuts[i];
        const double until = cuts[i + 1];
        for (int parts = static_cast<int>(std::ceil((until - from) / most - 1e-6)); parts > 1; --parts) {
            // About as long as the others, and none of them too long
            const double about = from + (until - from) / parts, first = (std::max)(from + 1, until - (parts - 1) * most), last = from + most;
            double cut = about;
            for (const SheetCast& cast : sheet.casts()) {
                const double at = cast.begins - kBefore;
                if (at >= first && at <= last && (cut == about || std::abs(at - about) < std::abs(cut - about))) cut = at;
            }
            clips.emplace_back(from, cut);
            from = cut;
        }
        clips.emplace_back(from, until);
    }
    return clips;
}

std::string saysOf(const FightPlan& plan, const PlanSheet& sheet, const Step& step) {
    if (step.state == Step::State::Ignored) return L("planner.ignored");
    std::vector<std::string> parts;
    for (const std::vector<size_t>& kind : step.jobs) {
        const SheetJob& first = sheet.jobs()[kind.front()];
        if (first.job->does == Does::Other) {
            parts.push_back(first.people.empty() ? std::string(L("planner.nobody_yet")) : sheet.titleOf(plan.assigned.at(first.job->id)));
        } else {
            parts.push_back(sheet.kindTitle(kind.front()) + (kind.size() > 1 ? " \xC3\x97" + std::to_string(kind.size()) : std::string()));
        }
    }
    for (const size_t move : step.moves) {
        std::string who = sheet.titleOf(plan.moves[move].who);
        if (!std::ranges::contains(parts, who)) parts.push_back(std::move(who));
    }
    if (parts.empty()) return L("planner.nothing_yet");
    std::string says;
    for (size_t i = 0; i < parts.size() && i < kMostNamed; ++i) says += (i ? " \xC2\xB7 " : "") + parts[i];
    if (parts.size() > kMostNamed) says += " +" + std::to_string(parts.size() - kMostNamed);
    return says;
}

}  // namespace fight_plan
