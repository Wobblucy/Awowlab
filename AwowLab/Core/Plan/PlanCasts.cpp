// The part of changing a plan that is about the boss's casts and the jobs they bring
#include "Core/Plan/PlanEdit.h"
#include "Core/Plan/PlanMoments.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <numbers>
#include <unordered_map>

namespace fight_plan {

namespace {

constexpr double kBefore = 1;            // seconds a copy of the boss is there before it casts
constexpr double kInStretch = 1e-6;
constexpr double kAtStart = 0.05;
constexpr double kAtCast = 1.5;          // seconds before it a paste is still meant for it

Cast* castIn(FightPlan& plan, std::string_view id) {
    const auto it = std::ranges::find(plan.casts, id, &Cast::id);
    return it == plan.casts.end() || id.empty() ? nullptr : &*it;
}

Job* jobIn(FightPlan& plan, std::string_view id) {
    const auto it = std::ranges::find(plan.jobs, id, &Job::id);
    return it == plan.jobs.end() ? nullptr : &*it;
}

Names jobsOfCast(const FightPlan& plan, std::string_view cast) {
    Names jobs;
    for (const Job& job : plan.jobs) {
        if (job.cast == cast) jobs.push_back(job.id);
    }
    return jobs;
}

// The groups that aren't the same people all along are in this stage who they are in that one
void peopleOf(const FightPlan& plan, size_t like, FightStage& stage) {
    const PlanLookup lookup(plan);
    for (const FightStage& one : plan.stages) {
        for (const auto& [name, people] : one.groups) {
            if (const Names* now = lookup.groupIn(static_cast<int>(like), name)) stage.groups[name] = *now;
        }
    }
}

// The copy of the boss that is only there for this cast
const Enemy* copyFor(const FightPlan& plan, const Cast& cast) {
    const Enemy* by = enemyCalled(plan, cast.by);
    if (!by || by->boss || by->from.cast != cast.id) return nullptr;
    const bool others = std::ranges::any_of(plan.casts, [&](const Cast& c) { return c.id != cast.id && c.by == cast.by; });
    return others ? nullptr : by;
}

double lastsFor(const Cast& cast) { return cast.seconds + cast.shows; }

// While whoever has a job is needed for it
std::pair<double, double> spanOf(const FightPlan& plan, const PlanLookup& lookup, const Job& job) {
    std::pair<double, double> span{1e9, -1e9};
    if (const Cast* cast = lookup.castCalled(job.cast)) {
        span.first = lookup.secondsOf(cast->at);
        span.second = span.first + lastsFor(*cast);
    }
    for (const Move& move : plan.moves) {
        const double at = lookup.secondsOf(move.at);
        if (!std::ranges::contains(lookup.jobsOf(move.who, at), &job)) continue;
        span.first = (std::min)(span.first, at);
        if (move.until) span.second = (std::max)(span.second, lookup.secondsOf(*move.until));
    }
    return span;
}

// By how much the casts moved that these names are jobs of; none when they are for something else too
std::optional<double> movedWith(const FightPlan& plan, const PlanLookup& lookup, const Names& who, double t,
                                const std::unordered_map<std::string, double>& moved, int deep = 0) {
    std::optional<double> by;
    for (const std::string& name : who) {
        std::optional<double> one;
        if (const Job* job = lookup.jobCalled(name)) {
            const auto it = moved.find(job->cast);
            if (it != moved.end()) one = it->second;
        } else if (const Names* people = lookup.groupIn(stageOf(plan, t), name); people && deep < 20) {
            one = movedWith(plan, lookup, *people, t, moved, deep + 1);
        }
        if (!one || (by && std::abs(*by - *one) > 1e-6)) return std::nullopt;
        by = one;
    }
    return by;
}

// Those it is cast at. Whoever soaks it goes on doing that wherever it lands.
void dropTargetJobs(FightPlan& plan, const Cast& cast) {
    Names jobs;
    for (const Place& target : cast.targets) {
        const Job* job = jobCalled(plan, target.unit);
        if (job && job->does != Does::Soak) jobs.push_back(target.unit);
    }
    forget(plan, std::move(jobs));
}

}  // namespace

void forget(FightPlan& plan, Names gone) {
    const auto without = [&](Names& names) { std::erase_if(names, [&](const std::string& n) { return std::ranges::contains(gone, n); }); };
    // An add leaves with its job
    for (const Job& job : plan.jobs) {
        const auto who = plan.assigned.find(job.id);
        if (job.does != Does::Add || !std::ranges::contains(gone, job.id) || who == plan.assigned.end()) continue;
        for (const std::string& name : who->second) {
            const Enemy* add = enemyCalled(plan, name);
            if (add && !add->boss && !std::ranges::contains(plan.casts, name, &Cast::by)) gone.push_back(name);
        }
    }
    while (!gone.empty()) {
        std::erase_if(plan.jobs, [&](const Job& job) { return std::ranges::contains(gone, job.id); });
        for (Cast& cast : plan.casts) without(cast.spares);
        for (Job& job : plan.jobs) without(job.whoever), without(job.instead);
        std::erase_if(plan.assigned, [&](const auto& one) { return std::ranges::contains(gone, one.first); });
        for (auto& [job, people] : plan.assigned) without(people);
        std::erase_if(plan.enemies, [&](const Enemy& enemy) { return std::ranges::contains(gone, enemy.id); });
        for (auto& [role, between] : plan.between) {
            if (std::ranges::contains(gone, between.with)) between.with.clear();
        }
        for (Cast& cast : plan.casts) {
            std::erase_if(cast.targets, [&](const Place& target) { return std::ranges::contains(gone, target.unit); });
        }
        for (Move& move : plan.moves) without(move.who);
        std::erase_if(plan.moves, [&](const Move& move) { return move.who.empty() || std::ranges::contains(gone, move.to.unit); });
        for (Mark& mark : plan.marks) without(mark.on);
        std::erase_if(plan.marks, [&](const Mark& mark) { return mark.on.empty() || std::ranges::contains(gone, mark.by); });
        // Groups that nobody is left in
        Names emptied;
        const auto thin = [&](Groups& groups) {
            for (auto it = groups.begin(); it != groups.end();) {
                const bool had = !it->second.empty();
                without(it->second);
                if (had && it->second.empty()) {
                    emptied.push_back(it->first);
                    it = groups.erase(it);
                } else {
                    ++it;
                }
            }
        };
        thin(plan.groups);
        for (FightStage& stage : plan.stages) thin(stage.groups);
        const Names left = groupsOf(plan);
        std::erase_if(emptied, [&](const std::string& name) { return std::ranges::contains(left, name); });
        gone = std::move(emptied);
    }
}

bool isTaken(const FightPlan& plan, std::string_view id) {
    return std::ranges::contains(ownGroups(), id) || playerCalled(plan, id) || enemyCalled(plan, id) || castCalled(plan, id) ||
           jobCalled(plan, id) || std::ranges::contains(groupsOf(plan), id);
}

std::string newId(const FightPlan& plan, const std::string& prefix) {
    int number = 1;
    while (isTaken(plan, prefix + std::to_string(number))) ++number;
    return prefix + std::to_string(number);
}

uint32_t nextNumber(const FightPlan& plan) {
    uint32_t number = 0;
    for (const Move& move : plan.moves) number = (std::max)(number, move.number);
    return (std::max)(number, static_cast<uint32_t>(plan.moves.size())) + 1;
}

void moveCast(FightPlan& plan, const std::string& id, Moment at) {
    Cast* cast = castIn(plan, id);
    if (!cast || waitsFor(plan, at, id)) return;
    const PlanLookup lookup(plan);
    std::vector<double> casts, moves;
    for (const Cast& c : plan.casts) casts.push_back(lookup.secondsOf(c.at));
    for (const Move& m : plan.moves) moves.push_back(lookup.secondsOf(m.at));
    std::vector<std::optional<double>> ends;
    for (const Move& m : plan.moves) ends.push_back(m.until ? std::optional(lookup.secondsOf(*m.until)) : std::nullopt);

    cast->at = std::move(at);
    std::unordered_map<std::string, double> moved;
    for (size_t i = 0; i < plan.casts.size(); ++i) {
        const double by = lookup.secondsOf(plan.casts[i].at) - casts[i];
        if (std::abs(by) > 1e-6) moved[plan.casts[i].id] = by;
    }
    for (size_t i = 0; i < plan.moves.size(); ++i) {
        Move& move = plan.moves[i];
        const std::optional<double> by = movedWith(plan, lookup, move.who, moves[i], moved);
        if (!by) continue;
        // What is tied to one of those casts has moved already
        if (std::abs(lookup.secondsOf(move.at) - moves[i]) < 1e-6) move.at.seconds = tenth(move.at.seconds + *by);
        if (move.until && std::abs(lookup.secondsOf(*move.until) - *ends[i]) < 1e-6) move.until->seconds = tenth(move.until->seconds + *by);
    }
}

void setCastSeconds(FightPlan& plan, const std::string& id, double seconds) {
    Cast* cast = castIn(plan, id);
    if (!cast) return;
    const double longer = tenth(seconds) - cast->seconds;
    cast->seconds = tenth(seconds);
    // The copy that casts it stays until it is over
    if (const Enemy* copy = copyFor(plan, *cast); copy && copy->until && copy->until->cast == id) {
        std::ranges::find(plan.enemies, copy->id, &Enemy::id)->until->seconds = tenth(copy->until->seconds + longer);
    }
}

void removeCast(FightPlan& plan, const std::string& id) {
    const Cast* cast = castCalled(plan, id);
    if (!cast) return;
    Names gone = jobsOfCast(plan, id);
    if (const Enemy* copy = copyFor(plan, *cast)) gone.push_back(copy->id);
    // Whoever it brought and has nothing else to do
    for (const Enemy& enemy : plan.enemies) {
        if (enemy.from.cast == id && std::ranges::none_of(plan.casts, [&](const Cast& c) { return c.id != id && c.by == enemy.id; }) && !std::ranges::contains(gone, enemy.id)) gone.push_back(enemy.id);
    }
    forget(plan, std::move(gone));
    const PlanLookup lookup(plan);
    std::vector<std::pair<Moment*, double>> free;
    eachMoment(plan, [&](Moment& moment) {
        if (moment.cast == id) free.emplace_back(&moment, lookup.secondsOf(moment));
    });
    for (const auto& [moment, seconds] : free) *moment = {{}, tenth(seconds)};
    std::erase_if(plan.casts, [&](const Cast& c) { return c.id == id; });
}

void castBy(FightPlan& plan, const std::string& id, const std::string& enemy) {
    Cast* cast = castIn(plan, id);
    if (!cast || cast->by == enemy || !enemyCalled(plan, enemy)) return;
    const Enemy* copy = copyFor(plan, *cast);
    const std::string before = copy ? copy->id : std::string();
    cast->by = enemy;
    if (!before.empty()) forget(plan, {before});
}

void castByCopy(FightPlan& plan, const std::string& id, Spot at) {
    Cast* cast = castIn(plan, id);
    const auto boss = std::ranges::find_if(plan.enemies, &Enemy::boss);
    if (!cast || boss == plan.enemies.end()) return;
    at = {tenth(at.east), tenth(at.north)};
    if (const Enemy* copy = copyFor(plan, *cast)) {
        standAt(plan, copy->id, at);
        return;
    }
    Enemy copy;
    copy.id = newId(plan, "copy");
    copy.name = boss->name;
    copy.npc = boss->npc;
    copy.at = at;
    copy.from = {id, -(std::min)(kBefore, tenth(secondsOf(plan, cast->at)))};
    copy.until = Moment{id, tenth((std::max)(1.0, lastsFor(*cast)))};
    cast->by = copy.id;
    plan.enemies.push_back(std::move(copy));
}

void aimAtPlayer(FightPlan& plan, const std::string& id, const std::string& player) {
    Cast* cast = castIn(plan, id);
    if (!cast || !playerCalled(plan, player)) return;
    std::erase_if(cast->targets, [&](const Place& target) { return !jobCalled(plan, target.unit); });
    if (!cast->targets.empty()) {
        giveJob(plan, cast->targets.front().unit, {player});
        return;
    }
    // Somebody has to do something from now on
    addJob(plan, id, {}, {player});
}

void aimAtFloor(FightPlan& plan, const std::string& id, Spot spot) {
    aimAtNobody(plan, id);
    if (Cast* cast = castIn(plan, id)) cast->targets = {{{}, {tenth(spot.east), tenth(spot.north)}}};
}

void aimAtNobody(FightPlan& plan, const std::string& id) {
    const Cast* cast = castCalled(plan, id);
    if (!cast) return;
    dropTargetJobs(plan, Cast(*cast));
    castIn(plan, id)->targets.clear();
}

std::string addJob(FightPlan& plan, const std::string& id, Job job, Names who) {
    Cast* cast = castIn(plan, id);
    if (!cast) return {};
    cast->ignored = false;
    // beam1a, beam1b and so on
    std::string name;
    for (int i = 0; name.empty() || isTaken(plan, name); ++i) name = id + (i < 26 ? std::string(1, static_cast<char>('a' + i)) : "-" + std::to_string(i));
    job.id = name;
    job.cast = id;
    if (atPeople(job.does)) {
        std::erase_if(cast->targets, [](const Place& target) { return target.unit.empty(); });
        cast->targets.push_back({name, {}});
    }
    plan.jobs.push_back(std::move(job));
    if (!who.empty()) plan.assigned[name] = std::move(who);
    return name;
}

void removeJob(FightPlan& plan, const std::string& job) { forget(plan, {job}); }

void giveJob(FightPlan& plan, const std::string& id, Names who) {
    Job* job = jobIn(plan, id);
    if (!job) return;
    job->whoever.clear();
    std::erase_if(job->instead, [&](const std::string& name) { return std::ranges::contains(who, name); });
    if (who.empty()) plan.assigned.erase(id);
    else plan.assigned[id] = std::move(who);
}

bool hasStandIns(const Job& job) { return job.whoever.empty() && (job.does == Does::Soak || job.does == Does::Bait); }

void standIn(FightPlan& plan, const std::string& id, const std::string& player) {
    Job* job = jobIn(plan, id);
    if (!job || !hasStandIns(*job)) return;
    if (std::erase(job->instead, player) == 0) job->instead.push_back(player);
}

void giveToWhoever(FightPlan& plan, const std::string& id, Names pool) {
    Job* job = jobIn(plan, id);
    if (!job || pool.empty()) return;
    job->whoever = std::move(pool);
    job->instead.clear();
    const Cast* cast = castCalled(plan, job->cast);
    if (job->debuff == 0 && cast) job->debuff = cast->spell;
    const PlanLookup lookup(plan);
    const double t = cast ? lookup.secondsOf(cast->at) : 0;
    const Names now = lookup.membersOf({id}, t), may = lookup.membersOf(job->whoever, t);
    if (now.size() != 1 || !std::ranges::contains(may, now.front())) showWithAnother(plan, id);
}

namespace {

// Who has another job while this one lasts
Names busyThen(const FightPlan& plan, const PlanLookup& lookup, const Job& job) {
    const auto [from, to] = spanOf(plan, lookup, job);
    Names busy;
    for (const Job& other : plan.jobs) {
        if (&other == &job || other.does == Does::Everyone) continue;       // that keeps nobody from anything
        const auto [otherFrom, otherTo] = spanOf(plan, lookup, other);
        if (otherFrom >= to - 0.01 || otherTo <= from + 0.01) continue;
        const Names people = lookup.membersOf({other.id}, otherFrom);
        busy.insert(busy.end(), people.begin(), people.end());
    }
    return busy;
}

constexpr double kReach = 60;        // yards; the longest that bosses' spells usually go

bool canReach(const PlanSheet& sheet, const std::string& caster, const std::string& who, double t) {
    const Spot a = sheet.whereIs(caster, t), b = sheet.whereIs(who, t);
    return std::hypot(a.east - b.east, a.north - b.north) <= kReach;
}

}  // namespace

void showWithAnother(FightPlan& plan, const std::string& id) {
    const Job* job = jobCalled(plan, id);
    if (!job || job->whoever.empty()) return;
    const PlanLookup lookup(plan);
    const Cast* cast = lookup.castCalled(job->cast);
    const double t = cast ? lookup.secondsOf(cast->at) : 0;
    Names pool = lookup.membersOf(job->whoever, t);
    if (pool.empty()) return;
    // Always in the same order, so the same clicks give the same plan
    std::ranges::sort(pool, {}, [&](const std::string& who) { return chanceOf(id + "/" + who); });
    const Names elsewhere = busyThen(plan, lookup, *job);
    const Names now = lookup.membersOf({id}, t);
    const auto at = now.empty() ? pool.end() : std::ranges::find(pool, now.front());
    const size_t start = at == pool.end() ? pool.size() - 1 : static_cast<size_t>(at - pool.begin());
    std::string next = pool[(start + 1) % pool.size()];
    for (size_t k = 1; k <= pool.size(); ++k) {
        const std::string& who = pool[(start + k) % pool.size()];
        if (std::ranges::contains(elsewhere, who)) continue;
        next = who;
        break;
    }
    plan.assigned[id] = {next};
}

void pickWithinReach(FightPlan& plan, const FightPlan& was, const PlanSheet& sheet) {
    for (const Job& job : plan.jobs) {
        const auto has = plan.assigned.find(job.id);
        if (has == plan.assigned.end() || has->second.size() != 1) continue;
        const auto had = was.assigned.find(job.id);
        if (had != was.assigned.end() && had->second == has->second) continue;
        const bool tank = job.whoever.empty() && job.does == Does::Other && !jobCalled(was, job.id);
        const Cast* cast = castCalled(plan, job.cast);
        if ((!tank && job.whoever.empty()) || !cast || !enemyCalled(was, cast->by)) continue;
        const PlanLookup lookup(plan);
        const double t = lookup.secondsOf(cast->at);
        if (canReach(sheet, cast->by, has->second.front(), t)) continue;
        Names reached = lookup.membersOf(tank ? Names{"tanks"} : job.whoever, t);
        std::erase_if(reached, [&](const std::string& who) { return !canReach(sheet, cast->by, who, t); });
        if (reached.empty()) continue;
        std::ranges::sort(reached, {}, [&](const std::string& who) { return chanceOf(job.id + "/" + who); });
        const Names busy = busyThen(plan, lookup, job);
        const auto free = std::ranges::find_if(reached, [&](const std::string& who) { return !std::ranges::contains(busy, who); });
        has->second = {free == reached.end() ? reached.front() : *free};
    }
}

namespace {

// A moment of one cast as the same moment of another. What isn't tied to a cast is as long after it as it was.
Moment alongWith(const PlanLookup& was, const Moment& moment, const Cast& from, const std::string& to) {
    return {to, moment.cast == from.id ? moment.seconds : tenth(was.secondsOf(moment) - was.secondsOf(from.at))};
}

void copyMove(FightPlan& plan, const PlanLookup& was, Move move, Names who, const Cast& from, const std::string& to) {
    move.who = std::move(who);
    move.at = alongWith(was, move.at, from, to);
    if (move.until) move.until = alongWith(was, *move.until, from, to);
    move.number = nextNumber(plan);
    plan.moves.push_back(std::move(move));
}

// One job has the people of another, and with `spots` its key frames
void doAs(FightPlan& plan, const FightPlan& was, const PlanLookup& lookup, const std::string& job, const Job& like, bool spots) {
    Job& to = *jobIn(plan, job);
    to.whoever = like.whoever;
    to.instead = like.instead;
    to.rest = like.rest;
    to.crowd = like.crowd;
    to.debuff = like.debuff;
    // Each cast brings adds of its own
    if (like.does != Does::Add) {
        if (const auto who = was.assigned.find(like.id); who != was.assigned.end()) plan.assigned[job] = who->second;
        else plan.assigned.erase(job);
    }
    const Cast* from = lookup.castCalled(like.cast);
    if (!spots || !from || std::ranges::none_of(was.moves, [&](const Move& m) { return m.who == Names{like.id}; })) return;
    std::erase_if(plan.moves, [&](const Move& m) { return m.who == Names{job}; });
    const std::string cast = to.cast;
    for (const Move& move : was.moves) {
        if (move.who == Names{like.id}) copyMove(plan, lookup, move, {job}, *from, cast);
    }
}

}  // namespace

namespace {

// `likeOf` says which other time each time is like
template <class LikeOf>
void fillTurns(FightPlan& plan, const SheetAbility& ability, bool spots, const LikeOf& likeOf) {
    const FightPlan was = plan;
    const PlanLookup lookup(was);
    for (size_t i = 0; i < ability.turns.size(); ++i) {
        const size_t other = likeOf(i);
        if (other == i) continue;
        const std::vector<size_t>& like = ability.turns[other].jobs;
        const std::vector<size_t>& jobs = ability.turns[i].jobs;
        for (size_t k = 0; k < (std::min)(like.size(), jobs.size()); ++k) {
            if (was.jobs[like[k]].does == was.jobs[jobs[k]].does) doAs(plan, was, lookup, was.jobs[jobs[k]].id, was.jobs[like[k]], spots);
        }
    }
}

}  // namespace

void fillIn(FightPlan& plan, const PlanSheet& sheet, uint32_t spell, size_t turns, bool spots) {
    const auto ability = std::ranges::find(sheet.abilities(), spell, &SheetAbility::spell);
    if (ability == sheet.abilities().end() || turns == 0) return;
    fillTurns(plan, *ability, spots, [&](size_t i) { return i % turns; });
}

void fillLike(FightPlan& plan, const PlanSheet& sheet, const std::string& id, bool later, bool spots) {
    const Cast* cast = castCalled(plan, id);
    const auto ability = std::ranges::find(sheet.abilities(), cast ? cast->spell : 0, &SheetAbility::spell);
    if (!cast || ability == sheet.abilities().end()) return;
    const std::optional<size_t> like = sheet.turnOf(*ability, id);
    if (like) fillTurns(plan, *ability, spots, [&](size_t i) { return later && i < *like ? i : *like; });
}

std::vector<std::pair<size_t, size_t>> inBoth(const FightPlan& plan, size_t stage, size_t like) {
    const PlanLookup lookup(plan);
    std::map<uint32_t, std::vector<size_t>> here, there;
    std::vector<size_t> order(plan.casts.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::ranges::stable_sort(order, {}, [&](size_t i) { return lookup.secondsOf(plan.casts[i].at); });
    for (const size_t i : order) {
        const int in = stageOf(plan, lookup.secondsOf(plan.casts[i].at));
        if (in == static_cast<int>(stage)) here[plan.casts[i].spell].push_back(i);
        else if (in == static_cast<int>(like)) there[plan.casts[i].spell].push_back(i);
    }
    std::vector<std::pair<size_t, size_t>> pairs;
    for (const auto& [spell, casts] : here) {
        const std::vector<size_t>& others = there[spell];
        for (size_t k = 0; k < (std::min)(casts.size(), others.size()); ++k) pairs.emplace_back(casts[k], others[k]);
    }
    return pairs;
}

namespace {

// Everything that is done for one cast goes for another
void castAs(FightPlan& plan, const FightPlan& was, const PlanLookup& lookup, const Cast& to, const Cast& from) {
    if (to.id.empty() || from.id.empty()) return;
    // Of several at once the first has the note
    const auto said = [&](const Cast& c) { return !c.note.empty() && c.spell == from.spell && std::abs(lookup.secondsOf(c.at) - lookup.secondsOf(from.at)) < 1; };
    const auto note = std::ranges::find_if(was.casts, said);
    if (Cast* mine = castIn(plan, to.id); mine && mine->note.empty() && note != was.casts.end()) mine->note = note->note;
    std::map<std::pair<Does, std::string>, std::vector<std::string>> has;
    for (const Job& job : was.jobs) {
        if (job.cast == to.id) has[{job.does, job.name}].push_back(job.id);
    }
    std::map<std::pair<Does, std::string>, size_t> count;
    for (const Job& job : was.jobs) {
        if (job.cast != from.id) continue;
        const std::pair kind(job.does, job.name);
        const size_t nth = count[kind]++;
        std::string mine = nth < has[kind].size() ? has[kind][nth] : std::string();
        if (mine.empty()) {
            if (job.does == Does::Add) continue;     // it would need an add as well
            Job one = job;
            one.id.clear();
            mine = addJob(plan, to.id, std::move(one), {});
        }
        doAs(plan, was, lookup, mine, job, true);
    }
    // What groups do for it
    const auto goesWith = [&](const Move& m, const Cast& c) { return m.at.cast == c.id && lookup.jobsOf(m.who, lookup.secondsOf(m.at)).empty(); };
    for (const Move& move : was.moves) {
        if (!goesWith(move, from)) continue;
        std::erase_if(plan.moves, [&](const Move& m) { return m.at.cast == to.id && m.who == move.who; });
    }
    for (const Move& move : was.moves) {
        if (goesWith(move, from)) copyMove(plan, lookup, move, move.who, from, to.id);
    }
}

}  // namespace

void sameAs(FightPlan& plan, size_t stage, size_t like) {
    if (stage == like || stage >= plan.stages.size() || like >= plan.stages.size()) return;
    const FightPlan was = plan;
    const PlanLookup lookup(was);
    for (const auto& [cast, other] : inBoth(was, stage, like)) castAs(plan, was, lookup, was.casts[cast], was.casts[other]);
    peopleOf(was, like, plan.stages[stage]);
}

void asLastTime(FightPlan& plan, const std::string& id) {
    const FightPlan was = plan;
    const Cast *to = castCalled(was, id), *from = lastTime(was, id);
    if (to && from) castAs(plan, was, PlanLookup(was), *to, *from);
}

void showWithOthers(FightPlan& plan, const PlanSheet& sheet, uint32_t spell) {
    const auto ability = std::ranges::find(sheet.abilities(), spell, &SheetAbility::spell);
    if (ability == sheet.abilities().end()) return;
    for (const SheetTurn& turn : ability->turns) {
        for (const size_t job : turn.jobs) showWithAnother(plan, std::string(plan.jobs[job].id));
    }
}

// ---- Assignments ----------------------------------------------------------------------------------------------------

Names assignment(const FightPlan& plan, const Names& who) {
    std::string cast;
    for (const std::string& name : who) {
        const Job* job = jobCalled(plan, name);
        if (!job || job->cast.empty() || (!cast.empty() && job->cast != cast)) return {};
        cast = job->cast;
    }
    return who;
}

Spot turned(Spot spot, double degrees) {
    const double by = degrees * std::numbers::pi / 180;
    return {spot.east * std::cos(by) + spot.north * std::sin(by), spot.north * std::cos(by) - spot.east * std::sin(by)};
}

namespace {

// Its own key frame that is due with it, or a new one
size_t frameOf(FightPlan& plan, const PlanSheet& sheet, const std::string& id) {
    const PlanLookup lookup(plan);
    const double due = lookup.secondsOf(dueFor(plan, *lookup.jobCalled(id)));
    std::optional<size_t> best;
    for (size_t i = 0; i < plan.moves.size(); ++i) {
        if (plan.moves[i].who != Names{id}) continue;
        if (!best || std::abs(lookup.secondsOf(plan.moves[i].at) - due) < std::abs(lookup.secondsOf(plan.moves[*best].at) - due)) best = i;
    }
    return best ? *best : frameFor(plan, sheet, {id}, due);
}

size_t peopleIn(const PlanLookup& lookup, const std::string& job, double t) { return (std::max)(size_t(1), lookup.membersOf({job}, t).size()); }

}  // namespace

Spot middleOf(const FightPlan& plan, const PlanSheet& sheet, const Names& jobs) {
    const PlanLookup lookup(plan);
    Spot sum;
    double count = 0;
    for (const std::string& id : jobs) {
        const Job* job = lookup.jobCalled(id);
        if (!job) continue;
        const double due = lookup.secondsOf(dueFor(plan, *job));
        const Spot at = sheet.where(sheet.placeOf(static_cast<size_t>(job - plan.jobs.data()), due), due);
        const auto people = static_cast<double>(peopleIn(lookup, id, due));
        sum = {sum.east + at.east * people, sum.north + at.north * people};
        count += people;
    }
    return count > 0 ? Spot{sum.east / count, sum.north / count} : Spot{};
}

void moveAssignment(FightPlan& plan, const PlanSheet& sheet, const Names& jobs, Spot by, double degrees) {
    const Spot middle = middleOf(plan, sheet, jobs);
    for (const std::string& id : jobs) {
        const size_t frame = frameOf(plan, sheet, id);
        const PlanLookup lookup(plan);
        Move& move = plan.moves[frame];
        const double at = lookup.secondsOf(move.at);
        const Spot was = sheet.where(move.to, at), now = turned({was.east - middle.east, was.north - middle.north}, degrees);
        moveBy(move, {middle.east + now.east + by.east - was.east, middle.north + now.north + by.north - was.north});
        if (degrees != 0) turnBy(move, peopleIn(lookup, id, at), degrees);
        move.rough = false;
    }
}

void giveToFree(FightPlan& plan, const PlanSheet& sheet, const Names& jobs) {
    const FightPlan was = plan;
    const PlanLookup lookup(was);
    Names given;
    std::map<std::pair<Does, std::string>, size_t> count;
    for (const std::string& id : jobs) {
        const Job* job = lookup.jobCalled(id);
        const Cast* cast = job ? lookup.castCalled(job->cast) : nullptr;
        if (!cast || job->does == Does::Boss || job->does == Does::Add || isOnce(job->does)) continue;
        const size_t index = static_cast<size_t>(job - was.jobs.data()), nth = count[{job->does, job->name}]++;
        const auto ability = std::ranges::find(sheet.abilities(), cast->spell, &SheetAbility::spell);
        if (ability == sheet.abilities().end()) continue;
        // Who had it before, how often, and who the last time
        std::map<std::string, int> had;
        Names last;
        const Job* like = nullptr;
        for (const SheetTurn& turn : ability->turns) {
            if (std::ranges::contains(turn.jobs, index)) break;
            last.clear();
            like = nullptr;
            size_t k = 0;
            for (const size_t other : turn.jobs) {
                const Job& one = was.jobs[other];
                if (one.does != job->does || one.name != job->name) continue;
                for (const std::string& person : lookup.membersOf({one.id}, turn.begins)) {
                    ++had[person];
                    last.push_back(person);
                }
                if (k++ == nth) like = &one;
            }
        }
        const double begins = lookup.secondsOf(cast->at);
        const Names before = lookup.membersOf({like ? like->id : id}, like ? lookup.secondsOf(lookup.castCalled(like->cast)->at) : begins);
        const Names tanks = lookup.membersOf({"tanks"}, begins);
        const auto isTank = [&](const std::string& person) { return std::ranges::contains(tanks, person); };
        const std::vector<size_t> alike = sheet.alike(index);
        const double due = lookup.secondsOf(dueFor(was, *job));
        Names free, again;               // `again` did it the last time
        const bool reaches = std::ranges::any_of(was.players, [&](const Player& p) { return canReach(sheet, cast->by, p.id, begins); });
        for (size_t p = 0; p < was.players.size(); ++p) {
            const std::string& person = was.players[p].id;
            const auto other = sheet.alsoHas(p, index);
            // What this fills as well doesn't count, nor what everybody has
            const bool busy = std::ranges::any_of(other, [&](size_t o) { return was.jobs[o].does != Does::Everyone && !std::ranges::contains(jobs, was.jobs[o].id); });
            const bool tired = job->rest > 0 && std::ranges::any_of(alike, [&](size_t o) {
                return !std::ranges::contains(jobs, was.jobs[o].id) && std::ranges::contains(sheet.jobs()[o].people, p) && std::abs(lookup.secondsOf(dueFor(was, was.jobs[o])) - due) < job->rest - 0.01;
            });
            if (busy || tired || isTank(person) || std::ranges::contains(given, person) || (reaches && !canReach(sheet, cast->by, person, begins))) continue;
            (std::ranges::contains(last, person) ? again : free).push_back(person);
        }
        if (free.empty()) free = std::move(again);
        std::ranges::stable_sort(free, {}, [&](const std::string& person) { return had[person]; });
        const size_t wanted = (std::max)(size_t(1), before.size());
        Names who;
        // As many of each role as there were, then whoever is left
        const auto roleOfPerson = [&](const std::string& person) { return roleOf(playerCalled(was, person)->spec); };
        for (const std::string& person : before) {
            if (!like || !playerCalled(was, person)) continue;
            const auto same = std::ranges::find_if(free, [&](const std::string& f) { return roleOfPerson(f) == roleOfPerson(person); });
            if (same == free.end()) continue;
            who.push_back(*same);
            free.erase(same);
        }
        for (size_t i = 0; i < free.size() && who.size() < wanted; ++i) who.push_back(free[i]);
        if (who.empty()) continue;
        given.insert(given.end(), who.begin(), who.end());
        const bool placed = std::ranges::any_of(was.moves, [&](const Move& m) { return m.who == Names{id}; });
        if (like && !placed) doAs(plan, was, lookup, id, *like, true);
        for (Move& move : plan.moves) {
            if (move.who == Names{id} && move.places.size() != who.size()) move.places.clear();
        }
        giveJob(plan, id, std::move(who));
    }
}

// ---- Again ----------------------------------------------------------------------------------------------------------

std::optional<Clip> copyOf(const FightPlan& plan, const PlanSheet& sheet, const Picked& picked, double t) {
    Clip clip;
    const Names together = picked.kind == Picked::Kind::People && !picked.who.empty() ? assignment(plan, picked.who) : Names{};
    if (picked.kind == Picked::Kind::People && together.empty()) {
        const std::optional<size_t> frame = frameAt(plan, sheet, picked.who, t);
        if (!frame) return std::nullopt;
        clip.move = plan.moves[*frame];
        if (clip.move->until) clip.lasts = secondsOf(plan, *clip.move->until) - secondsOf(plan, clip.move->at);
        return clip;
    }
    const Cast* cast = !together.empty() ? castCalled(plan, jobCalled(plan, together.front())->cast) : picked.kind == Picked::Kind::Cast ? castCalled(plan, picked.who.front()) : nullptr;
    if (!cast) return std::nullopt;
    clip.cast = *cast;
    clip.picked = together.empty() ? jobsOfCast(plan, cast->id) : together;
    const PlanLookup lookup(plan);
    for (const Move& move : plan.moves) {
        if (move.who.size() != 1 || !std::ranges::contains(clip.picked, move.who.front())) continue;
        Move copy = move;
        copy.at = alongWith(lookup, move.at, *cast, {});
        if (move.until) copy.until = alongWith(lookup, *move.until, *cast, {});
        clip.moves.push_back(std::move(copy));
    }
    for (const std::string& id : jobsOfCast(plan, cast->id)) {
        clip.jobs.push_back(*jobCalled(plan, id));
        const auto who = plan.assigned.find(id);
        if (who == plan.assigned.end()) continue;
        clip.assigned[id] = who->second;
        if (clip.jobs.back().does != Does::Add) continue;
        for (const std::string& name : who->second) {
            if (const Enemy* add = enemyCalled(plan, name)) clip.adds.push_back(*add);
        }
    }
    if (const Enemy* copy = copyFor(plan, *cast)) clip.copy = *copy;
    return clip;
}

std::string castFor(const FightPlan& plan, const Clip& clip, const Picked& picked, double t) {
    if (!clip.cast || clip.picked.empty()) return {};
    const auto fits = [&](const Cast* cast) { return cast && !cast->id.empty() && cast->id != clip.cast->id && cast->spell == clip.cast->spell; };
    const Cast* cast = nullptr;
    if (picked.kind == Picked::Kind::Cast) cast = castCalled(plan, picked.who.front());
    else if (picked.kind == Picked::Kind::People && !assignment(plan, picked.who).empty()) cast = castCalled(plan, jobCalled(plan, picked.who.front())->cast);
    if (fits(cast)) return cast->id;
    const PlanLookup lookup(plan);
    for (const Cast& one : plan.casts) {
        const double begins = lookup.secondsOf(one.at);
        if (fits(&one) && t >= begins - kAtCast && t <= begins + lastsFor(one)) return one.id;
    }
    return {};
}

// Each of the clip's jobs with one of those that are picked, when there are as many, or else with the cast's own of that kind
// and name, or with a new one
static Names pasteOnto(FightPlan& plan, const Clip& clip, const std::string& cast, const Names& onto = {}) {
    Names made;
    const Names own = jobsOfCast(plan, cast);
    const bool picked = onto.size() >= clip.picked.size();
    std::map<std::pair<Does, std::string>, size_t> count;
    for (const Job& from : clip.jobs) {
        if (!std::ranges::contains(clip.picked, from.id)) continue;
        const bool called = std::ranges::any_of(own, [&](const std::string& id) { return jobCalled(plan, id)->does == from.does && jobCalled(plan, id)->name == from.name; });
        const auto fits = [&](const std::string& id) {
            const Job& job = *jobCalled(plan, id);
            return job.does == from.does && (picked ? std::ranges::contains(onto, id) : !called || job.name == from.name);
        };
        size_t nth = count[{from.does, picked || !called ? std::string() : from.name}]++;
        std::string mine;
        for (const std::string& id : own) {
            if (fits(id) && nth-- == 0) {
                mine = id;
                break;
            }
        }
        if (mine.empty()) {
            if (from.does == Does::Add || (isOnce(from.does) && std::ranges::any_of(own, [&](const std::string& id) { return jobCalled(plan, id)->does == from.does; }))) continue;
            mine = addJob(plan, cast, from, {});
        }
        Job& job = *jobIn(plan, mine);
        job.whoever = from.whoever;
        job.instead = from.instead;
        job.debuff = from.debuff;
        job.rest = from.rest;
        job.crowd = from.crowd;
        for (Names* names : {&job.whoever, &job.instead}) std::erase_if(*names, [&](const std::string& name) { return !isTaken(plan, name); });
        if (from.does != Does::Add) {
            Names who;
            if (const auto it = clip.assigned.find(from.id); it != clip.assigned.end()) who = it->second;
            std::erase_if(who, [&](const std::string& name) { return !isTaken(plan, name); });
            if (who.empty()) plan.assigned.erase(mine);
            else plan.assigned[mine] = std::move(who);
        }
        const auto itsOwn = [&](const Move& m) { return m.who == Names{from.id} && (m.to.unit.empty() || isTaken(plan, m.to.unit)); };
        if (std::ranges::any_of(clip.moves, itsOwn)) std::erase_if(plan.moves, [&](const Move& m) { return m.who == Names{mine}; });
        for (const Move& move : clip.moves) {
            if (!itsOwn(move)) continue;
            Move copy = move;
            copy.who = {mine};
            copy.at.cast = cast;
            if (copy.until) copy.until->cast = cast;
            copy.number = nextNumber(plan);
            plan.moves.push_back(std::move(copy));
        }
        made.push_back(mine);
    }
    return made;
}

Names pasteJobs(FightPlan& plan, const Clip& clip, const std::string& cast) { return pasteOnto(plan, clip, cast); }

Picked paste(FightPlan& plan, const PlanSheet& sheet, const Clip& clip, double t, const Picked& onto) {
    if (const std::string cast = castFor(plan, clip, onto, t); !cast.empty()) {
        const Names made = pasteOnto(plan, clip, cast, onto.kind == Picked::Kind::People ? assignment(plan, onto.who) : Names{});
        return made.empty() ? Picked{} : onto.kind == Picked::Kind::Cast ? Picked::cast(cast) : Picked::people(made);
    }
    if (clip.move) {
        Move move = *clip.move;
        // Whoever has left the plan since
        std::erase_if(move.who, [&](const std::string& name) { return !isTaken(plan, name); });
        if (move.who.empty() || (!move.to.unit.empty() && !isTaken(plan, move.to.unit))) return {};
        const bool atStart = t <= kAtStart;
        move.at = {{}, atStart ? 0 : tenth(t)};
        move.thereBy = !atStart;
        move.until.reset();
        if (clip.lasts > 0) move.until = Moment{{}, tenth(t + clip.lasts)};
        move.number = nextNumber(plan);
        // In place of the one they have there
        for (size_t i = plan.moves.size(); i-- > 0;) {
            if (sameNames(plan.moves[i].who, move.who) && std::abs(sheet.frame(i).at - t) < kAtStart) removeMove(plan, i);
        }
        const Picked picked = Picked::people(move.who);
        plan.moves.push_back(std::move(move));
        return picked;
    }
    if (!clip.cast) return {};
    Cast cast = *clip.cast;
    const std::string before = cast.id;
    cast.id = newId(plan, before.substr(0, before.find_last_not_of("0123456789") + 1).empty() ? "cast" : before.substr(0, before.find_last_not_of("0123456789") + 1));
    cast.at = {{}, tenth(t)};
    cast.nth = 0;
    // An enemy that is there for the cast, for this one; its id
    const auto another = [&](Enemy enemy, const char* prefix) {
        enemy.id = newId(plan, prefix);
        const auto again = [&](Moment& moment) {
            if (moment.cast == before) moment.cast = cast.id;
        };
        again(enemy.from);
        if (enemy.until) again(*enemy.until);
        for (auto& [at, percent] : enemy.health) again(at);
        for (EnemyBody& body : enemy.bodies) again(body.from);
        // Tied to a cast that is gone
        const auto known = [&](const Moment& moment) { return moment.cast.empty() || moment.cast == cast.id || castCalled(plan, moment.cast); };
        std::erase_if(enemy.health, [&](const auto& point) { return !known(point.first); });
        std::erase_if(enemy.bodies, [&](const EnemyBody& body) { return !known(body.from); });
        if (enemy.until && !known(*enemy.until)) enemy.until.reset();
        if (!known(enemy.from)) enemy.from = {cast.id, 0};
        plan.enemies.push_back(std::move(enemy));
        return plan.enemies.back().id;
    };
    std::map<std::string, std::string> adds;
    for (const Enemy& add : clip.adds) adds[add.id] = another(add, "add");
    if (clip.copy) {
        cast.by = another(*clip.copy, "copy");
    } else if (!enemyCalled(plan, cast.by)) {
        const auto boss = std::ranges::find_if(plan.enemies, &Enemy::boss);
        if (boss == plan.enemies.end()) return {};
        cast.by = boss->id;
    }
    const std::vector<Place> targets = std::move(cast.targets);
    cast.targets.clear();
    const std::string id = cast.id;
    plan.casts.push_back(std::move(cast));
    std::map<std::string, std::string> jobs;
    for (Job job : clip.jobs) {
        const std::string was = job.id;
        const bool aims = atPeople(job.does);
        for (Names* names : {&job.whoever, &job.instead}) std::erase_if(*names, [&](const std::string& name) { return !isTaken(plan, name); });
        Names who;
        if (const auto it = clip.assigned.find(was); it != clip.assigned.end()) who = it->second;
        for (std::string& name : who) {
            if (const auto add = adds.find(name); add != adds.end()) name = add->second;
        }
        std::erase_if(who, [&](const std::string& name) { return !isTaken(plan, name); });
        jobs[was] = addJob(plan, id, std::move(job), std::move(who));
        // Only what the cast was aimed at
        if (aims && std::ranges::none_of(targets, [&](const Place& target) { return target.unit == was; })) plan.casts.back().targets.pop_back();
    }
    for (const Place& target : targets) {
        const bool job = std::ranges::contains(clip.jobs, target.unit, &Job::id);
        if (!job && (target.unit.empty() || playerCalled(plan, target.unit) || enemyCalled(plan, target.unit))) plan.casts.back().targets.push_back(target);
    }
    Names& spares = plan.casts.back().spares;
    for (std::string& name : spares) {
        if (const auto job = jobs.find(name); job != jobs.end()) name = job->second;
    }
    std::erase_if(spares, [&](const std::string& name) { return !isTaken(plan, name); });
    if (const double end = t + lastsFor(plan.casts.back()); end > plan.seconds) plan.seconds = std::ceil(end + 2);
    if (!clip.moves.empty()) pasteOnto(plan, clip, id);
    return Picked::cast(id);
}

InStretch inStretch(const FightPlan& plan, const PlanSheet& sheet, double from, double to) {
    const PlanLookup lookup(plan);
    const auto in = [&](double t) { return t >= from - kInStretch && t < to - kInStretch; };
    InStretch found;
    for (size_t i = 0; i < plan.casts.size(); ++i) {
        if (in(lookup.secondsOf(plan.casts[i].at))) found.casts.push_back(i);
    }
    std::ranges::stable_sort(found.casts, {}, [&](size_t i) { return lookup.secondsOf(plan.casts[i].at); });
    for (size_t i = 0; i < plan.moves.size(); ++i) {
        const double at = lookup.secondsOf(plan.moves[i].at);
        if (at > kAtStart && in(at)) found.moves.push_back(i);
    }

    // Whoever goes somewhere for good in it starts from where they were, unless it begins with putting them there
    for (const size_t i : found.moves) {
        const Move& move = plan.moves[i];
        if (move.until || onlyJob(plan, move.who) || std::ranges::any_of(found.home, [&](const Move& m) { return sameNames(m.who, move.who); })) continue;
        const Move* before = nullptr;
        double when = 0;
        bool placed = false;
        for (const Move& m : plan.moves) {
            const double at = lookup.secondsOf(m.at);
            if (!sameNames(m.who, move.who)) continue;
            placed = placed || (in(at) && at < from + 0.1);
            if (m.until || at > from || (before && at < when)) continue;
            before = &m;
            when = at;
        }
        if (placed) continue;
        const Names ids = lookup.membersOf(move.who, from);
        if (ids.empty() || std::ranges::all_of(ids, [&](const std::string& id) { return sheet.rests(id, from); })) continue;
        Move home;
        home.who = move.who;
        if (before) {
            home.to = before->to;
            home.shape = before->shape;
            home.size = before->size;
            home.turn = before->turn;
            home.places = before->places;
            home.speed = before->speed;
        } else {
            home.size = usualSize(home.shape);
            Spot middle;
            for (const std::string& id : ids) {
                middle.east += sheet.whereIs(id, from).east / static_cast<double>(ids.size());
                middle.north += sheet.whereIs(id, from).north / static_cast<double>(ids.size());
            }
            home.to.spot = {tenth(middle.east), tenth(middle.north)};
            for (const std::string& id : ids) {
                const Spot at = sheet.whereIs(id, from);
                if (ids.size() > 1) home.places.push_back({tenth(at.east - home.to.spot.east), tenth(at.north - home.to.spot.north)});
            }
        }
        home.at.seconds = from;
        home.thereBy = true;
        home.spread = ids.size() < 2 ? 0 : move.spread > 0 ? move.spread : usualSpread(ids.size());
        found.home.push_back(std::move(home));
    }
    return found;
}

namespace {

// A stretch that begins in another stage than the one it comes after, or goes through several, has them again
void addStagesAgain(FightPlan& plan, const FightPlan& was, const Stretch& stretch, double later) {
    for (size_t i = 0; i < was.stages.size(); ++i) {
        const double from = (std::max)(secondsOf(was, was.stages[i].at), stretch.from);
        const double until = i + 1 < was.stages.size() ? secondsOf(was, was.stages[i + 1].at) : std::numeric_limits<double>::max();
        if (from >= stretch.to - kInStretch || until <= stretch.from + kInStretch) continue;
        const double at = tenth(from + later);
        const int now = stageOf(plan, at);
        const auto same = [&](const FightStage& s) { return s.name == was.stages[i].name && s.phase == was.stages[i].phase && s.room == was.stages[i].room; };
        if ((now >= 0 && same(plan.stages[now])) || std::ranges::any_of(plan.stages, [&](const FightStage& s) { return std::abs(secondsOf(plan, s.at) - at) < 0.5; })) continue;
        FightStage again = was.stages[i];
        again.at = {{}, at};
        peopleOf(was, i, again);
        const auto after = std::ranges::find_if(plan.stages, [&](const FightStage& s) { return secondsOf(plan, s.at) > at; });
        plan.stages.insert(after, std::move(again));
    }
}

}  // namespace

void repeat(FightPlan& plan, const PlanSheet& sheet, const Stretch& stretch) {
    const InStretch part = inStretch(plan, sheet, stretch.from, stretch.to);
    const FightPlan was = plan;
    const PlanLookup lookup(was);
    double end = 0;
    for (int time = 1; time <= stretch.times; ++time) {
        const double later = stretch.every * time;
        std::map<std::string, std::string> casts, jobs, copies;
        const auto again = [](const std::map<std::string, std::string>& map, const std::string& name) {
            const auto it = map.find(name);
            return it == map.end() ? name : it->second;
        };
        // What was tied to a cast of the stretch is tied to that one's repetition, everything else has its own time
        const auto moment = [&](const Moment& m) {
            if (const auto it = casts.find(m.cast); it != casts.end()) return Moment{it->second, m.seconds};
            return Moment{{}, tenth(lookup.secondsOf(m) + later)};
        };
        const auto inIt = [&](const Moment& m) {
            const double at = lookup.secondsOf(m);
            return casts.contains(m.cast) || (at >= stretch.from - kInStretch && at < stretch.to - kInStretch && at > kAtStart);
        };
        for (const size_t i : part.casts) {
            const Cast& cast = was.casts[i];
            const std::string stem = cast.id.substr(0, cast.id.find_last_not_of("0123456789") + 1);
            casts[cast.id] = newId(plan, stem.empty() ? "cast" : stem);
            Cast copy = cast;
            copy.id = casts[cast.id];
            copy.nth = 0;
            plan.casts.push_back(std::move(copy));
        }
        for (const Job& job : was.jobs) {
            const auto cast = casts.find(job.cast);
            if (cast == casts.end()) continue;
            Job copy = job;
            copy.cast = cast->second;
            // beam1a becomes beam5a
            copy.id = job.id.starts_with(job.cast) ? cast->second + job.id.substr(job.cast.size()) : std::string();
            if (copy.id.empty() || isTaken(plan, copy.id)) copy.id = newId(plan, "job");
            jobs[job.id] = copy.id;
            if (const auto who = was.assigned.find(job.id); who != was.assigned.end()) plan.assigned[copy.id] = who->second;
            plan.jobs.push_back(std::move(copy));
        }
        for (const Enemy& enemy : was.enemies) {
            if (!casts.contains(enemy.from.cast)) continue;
            Enemy copy = enemy;
            copy.id = newId(plan, "copy");
            copies[enemy.id] = copy.id;
            copy.from = moment(enemy.from);
            if (enemy.until) copy.until = moment(*enemy.until);
            for (auto& [at, percent] : copy.health) at = moment(at);
            for (EnemyBody& body : copy.bodies) body.from = moment(body.from);
            plan.enemies.push_back(std::move(copy));
        }
        for (const auto& [before, now] : jobs) {
            const auto has = plan.assigned.find(now);
            if (has == plan.assigned.end()) continue;
            for (std::string& name : has->second) name = again(copies, name);
        }
        // A group with one of the jobs in it is taken apart: its repetition has the new jobs
        const auto who = [&](const Names& names, double t) {
            Names out;
            const int stage = stageOf(was, t);
            const auto hasJob = [&](const auto& self, const Names& in, int deep) -> bool {
                return std::ranges::any_of(in, [&](const std::string& n) {
                    if (jobs.contains(n)) return true;
                    const Names* people = lookup.jobCalled(n) ? nullptr : lookup.groupIn(stage, n);
                    return people && deep < 20 && self(self, *people, deep + 1);
                });
            };
            const auto add = [&](const auto& self, const std::string& n, int deep) -> void {
                const Names* people = lookup.jobCalled(n) ? nullptr : lookup.groupIn(stage, n);
                if (people && deep < 20 && hasJob(hasJob, *people, 0)) {
                    for (const std::string& one : *people) self(self, one, deep + 1);
                    return;
                }
                const std::string now = again(copies, again(jobs, n));
                if (!std::ranges::contains(out, now)) out.push_back(now);
            };
            for (const std::string& name : names) add(add, name, 0);
            return out;
        };
        for (size_t k = 0; k < part.casts.size(); ++k) {
            const Cast& cast = was.casts[part.casts[k]];
            Cast& copy = plan.casts[plan.casts.size() - part.casts.size() + k];
            copy.at = moment(cast.at);
            copy.by = again(copies, cast.by);
            for (Place& target : copy.targets) target.unit = again(copies, again(jobs, target.unit));
            copy.spares = who(cast.spares, lookup.secondsOf(cast.at));
            end = (std::max)(end, lookup.secondsOf(cast.at) + later + lastsFor(cast));
        }
        for (const Mark& mark : was.marks) {
            if (!inIt(mark.at)) continue;
            Mark copy = mark;
            copy.on = who(mark.on, lookup.secondsOf(mark.at));
            copy.by = again(copies, mark.by);
            copy.at = moment(mark.at);
            plan.marks.push_back(std::move(copy));
        }
        const auto addMove = [&](const Move& move) {
            Move copy = move;
            copy.who = who(move.who, lookup.secondsOf(move.at));
            copy.at = moment(move.at);
            if (move.until) {
                copy.until = moment(*move.until);
                end = (std::max)(end, lookup.secondsOf(*move.until) + later);
            }
            copy.to.unit = again(copies, move.to.unit);
            copy.number = nextNumber(plan);
            end = (std::max)(end, lookup.secondsOf(move.at) + later);
            plan.moves.push_back(std::move(copy));
        };
        for (const Move& move : part.home) addMove(move);
        for (const size_t i : part.moves) addMove(was.moves[i]);
        addStagesAgain(plan, was, stretch, later);
    }
    if (end > plan.seconds) plan.seconds = std::ceil(end + 2);
}

}  // namespace fight_plan
