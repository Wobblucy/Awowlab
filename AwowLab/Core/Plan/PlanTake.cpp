#include "Core/Plan/PlanTake.h"

#include "Core/Plan/PlanMoments.h"
#include "Core/Plan/PlanNames.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <utility>

namespace fight_plan {

namespace {

constexpr double kSameMoment = 2;        // seconds: people who only move, at about the same time

// Which of their casts is which here, as places in the two lists of casts
std::map<size_t, size_t> sameCasts(const FightPlan& plan, const FightPlan& theirs) {
    std::map<size_t, size_t> same;
    std::vector<char> taken(plan.casts.size());
    const auto pair = [&](const auto& fits) {
        for (size_t t = 0; t < theirs.casts.size(); ++t) {
            if (same.contains(t)) continue;
            for (size_t m = 0; m < plan.casts.size(); ++m) {
                if (taken[m] || plan.casts[m].spell != theirs.casts[t].spell || !fits(plan.casts[m], theirs.casts[t])) continue;
                same[t] = m;
                taken[m] = 1;
                break;
            }
        }
    };
    pair([](const Cast& mine, const Cast& one) { return !one.id.empty() && mine.id == one.id; });
    // Otherwise the first with the first, and so on
    pair([](const Cast& mine, const Cast& one) { return mine.name == one.name; });
    return same;
}

// What a step says, without what only this one file calls things
struct Said {
    std::vector<std::pair<Job, Names>> jobs;
    std::vector<Move> moves;
    std::vector<std::pair<bool, std::string>> casts;     // ignored, and the note

    bool operator==(const Said&) const = default;
    bool nothing() const {
        return jobs.empty() && moves.empty() && std::ranges::all_of(casts, [](const auto& cast) { return !cast.first && cast.second.empty(); });
    }
};

Said saidIn(const FightPlan& plan, const PlanSheet& sheet, const Step& step) {
    Said said;
    std::map<std::string, std::string> called;           // casts and jobs, by their place in the step
    for (const size_t cast : step.casts) {
        const Cast& one = *sheet.casts()[cast].cast;
        called[one.id] = "cast" + std::to_string(called.size());
        said.casts.emplace_back(one.ignored, one.note);
    }
    for (const Job& job : plan.jobs) {
        if (!called.contains(job.cast) || job.cast.empty()) continue;
        Job copy = job;
        copy.id.clear();
        copy.cast = called[job.cast];
        const auto who = plan.assigned.find(job.id);
        said.jobs.emplace_back(std::move(copy), who == plan.assigned.end() ? Names{} : who->second);
        called[job.id] = "job" + std::to_string(said.jobs.size());
    }
    for (size_t i = 0; i < plan.moves.size(); ++i) {
        const Move& move = plan.moves[i];
        if (!std::ranges::contains(step.moves, i) && !(move.who.size() == 1 && called.contains(move.who.front()))) continue;
        Move copy = move;
        copy.number = 0;
        copy.rough = false;
        for (std::string& who : copy.who) {
            if (const auto it = called.find(who); it != called.end()) who = it->second;
        }
        const auto moment = [&](Moment& at) {
            if (const auto it = called.find(at.cast); it != called.end()) at.cast = it->second;
            at.seconds = tenth(at.seconds);
        };
        moment(copy.at);
        if (copy.until) moment(*copy.until);
        said.moves.push_back(std::move(copy));
    }
    return said;
}

}  // namespace

void sameIds(FightPlan& theirs, const FightPlan& plan) {
    std::map<std::string, std::string> now;
    std::vector<char> taken(plan.players.size());
    const auto pair = [&](const auto& fits) {
        for (size_t t = 0; t < theirs.players.size(); ++t) {
            if (now.contains(theirs.players[t].id)) continue;
            for (size_t m = 0; m < plan.players.size(); ++m) {
                if (taken[m] || !fits(t, m)) continue;
                now[theirs.players[t].id] = plan.players[m].id;
                taken[m] = 1;
                break;
            }
        }
    };
    const auto spec = [&](size_t t, size_t m) { return theirs.players[t].spec == plan.players[m].spec; };
    const auto id = [&](size_t t, size_t m) { return theirs.players[t].id == plan.players[m].id; };
    pair([&](size_t t, size_t m) { return id(t, m) && spec(t, m); });
    pair([&](size_t t, size_t m) { return !theirs.players[t].name.empty() && theirs.players[t].name == plan.players[m].name; });
    pair([&](size_t t, size_t m) { return t == m && spec(t, m); });
    pair(spec);
    pair(id);                                            // somebody plays something else in the other plan
    int others = 0;
    for (const Player& player : theirs.players) {
        if (now.contains(player.id)) continue;
        std::string free;
        do free = "other" + std::to_string(++others);
        while (isTaken(plan, free) || isTaken(theirs, free));
        now[player.id] = free;
    }
    for (const Enemy& enemy : theirs.enemies) {
        const auto mine = std::ranges::find_if(plan.enemies, [&](const Enemy& one) { return one.boss && enemy.boss && one.npc == enemy.npc; });
        if (mine != plan.enemies.end() && !std::ranges::any_of(now, [&](const auto& one) { return one.second == mine->id; })) now[enemy.id] = mine->id;
    }
    std::erase_if(now, [](const auto& one) { return one.first == one.second; });
    renameIds(theirs, now);
}

std::vector<TheirStep> theirSteps(const FightPlan& plan, const PlanSheet& sheet, const FightPlan& theirs, const PlanSheet& their) {
    const std::map<size_t, size_t> same = sameCasts(plan, theirs);
    std::vector<TheirStep> steps;
    std::vector<char> taken(sheet.steps().size());
    for (size_t i = 0; i < their.steps().size(); ++i) {
        const Step& step = their.steps()[i];
        const Said said = saidIn(theirs, their, step);
        if (said.nothing()) continue;
        TheirStep found{i};
        for (size_t m = 0; m < sheet.steps().size() && !found.mine; ++m) {
            const Step& mine = sheet.steps()[m];
            if (taken[m] || mine.casts.empty() != step.casts.empty()) continue;
            if (step.casts.empty()) {
                const auto shares = [&](size_t a) { return std::ranges::any_of(mine.moves, [&](size_t b) { return sameNames(theirs.moves[a].who, plan.moves[b].who); }); };
                if (std::abs(mine.at - step.at) <= kSameMoment && std::ranges::any_of(step.moves, shares)) found.mine = m;
            } else if (const auto it = same.find(static_cast<size_t>(their.casts()[step.casts.front()].cast - theirs.casts.data())); it != same.end()) {
                if (std::ranges::any_of(mine.casts, [&](size_t cast) { return sheet.casts()[cast].cast == &plan.casts[it->second]; })) found.mine = m;
            }
        }
        if (found.mine) {
            taken[*found.mine] = 1;
            const Step& mine = sheet.steps()[*found.mine];
            const Said now = saidIn(plan, sheet, mine);
            if (now == said) continue;
            // Their words or ours: that is for somebody to say
            const std::string& note = noteOf(plan, sheet, mine);
            found.wanted = now.nothing() || (mine.state != Step::State::Done && (note.empty() || note == noteOf(theirs, their, step)));
        } else {
            found.wanted = true;
        }
        steps.push_back(found);
    }
    return steps;
}

void takeSteps(FightPlan& plan, const PlanSheet& sheet, const FightPlan& theirs, const PlanSheet& their, const std::vector<TheirStep>& steps) {
    const std::map<size_t, size_t> same = sameCasts(plan, theirs);
    nameCasts(plan);
    // Their groups, for whatever names one
    const auto bring = [&](const Names& names, double t) {
        for (const std::string& name : names) {
            if (isTaken(plan, name) || !std::ranges::contains(groupsOf(theirs), name)) continue;
            Names people = membersOf(theirs, {name}, t);
            std::erase_if(people, [&](const std::string& id) { return !isTaken(plan, id); });
            if (!people.empty()) plan.groups[name] = std::move(people);
        }
    };
    // First what goes, as long as its places hold
    std::vector<size_t> gone;
    for (const TheirStep& one : steps) {
        if (one.mine) gone.insert(gone.end(), sheet.steps()[*one.mine].moves.begin(), sheet.steps()[*one.mine].moves.end());
    }
    std::ranges::sort(gone, std::greater{});
    for (const size_t move : gone) plan.moves.erase(plan.moves.begin() + static_cast<std::ptrdiff_t>(move));

    for (const TheirStep& one : steps) {
        const Step& step = their.steps()[one.step];
        std::map<std::string, std::string> here;         // what their casts are called here
        for (const size_t c : step.casts) {
            const Cast& cast = *their.casts()[c].cast;
            const std::optional<Clip> clip = copyOf(theirs, their, Picked::cast(cast.id), their.casts()[c].begins);
            if (!clip) continue;
            for (const Job& job : clip->jobs) {
                bring(job.whoever, step.at);
                bring(job.instead, step.at);
                if (const auto who = clip->assigned.find(job.id); who != clip->assigned.end()) bring(who->second, step.at);
            }
            const auto mine = same.find(static_cast<size_t>(&cast - theirs.casts.data()));
            if (mine == same.end()) {
                const Picked made = paste(plan, sheet, *clip, their.casts()[c].begins);
                if (made.kind == Picked::Kind::Cast) here[cast.id] = made.who.front();
                continue;
            }
            const std::string id = here[cast.id] = plan.casts[mine->second].id;
            const Names jobs = pasteJobs(plan, *clip, id);
            Names left;
            for (const Job& job : plan.jobs) {
                if (job.cast == id && job.does != Does::Add && !std::ranges::contains(jobs, job.id)) left.push_back(job.id);
            }
            for (const std::string& job : left) removeJob(plan, job);
            plan.casts[mine->second].ignored = cast.ignored;
            plan.casts[mine->second].note = cast.note;
        }
        for (const size_t m : step.moves) {
            Move move = theirs.moves[m];
            bring(move.who, step.at);
            std::erase_if(move.who, [&](const std::string& name) { return !isTaken(plan, name); });
            if (move.who.empty() || (!move.to.unit.empty() && !isTaken(plan, move.to.unit))) continue;
            const auto moment = [&](Moment& at) {
                if (at.cast.empty()) return;
                if (const auto it = here.find(at.cast); it != here.end()) at.cast = it->second;
                else if (const Cast* cast = castCalled(theirs, at.cast); cast && same.contains(static_cast<size_t>(cast - theirs.casts.data()))) at.cast = plan.casts[same.at(static_cast<size_t>(cast - theirs.casts.data()))].id;
                else at = {{}, tenth(secondsOf(theirs, at))};
            };
            moment(move.at);
            if (move.until) moment(*move.until);
            move.number = nextNumber(plan);
            plan.moves.push_back(std::move(move));
        }
    }
}

}  // namespace fight_plan
