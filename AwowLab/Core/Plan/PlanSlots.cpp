// The part of changing a plan that is about the kinds of jobs a cast brings
#include "Core/LocalizationManager.h"
#include "Core/Plan/PlanEdit.h"
#include "Core/Plan/PlanLinks.h"
#include "Core/Plan/PlanMoments.h"

#include <algorithm>
#include <utility>

namespace fight_plan {

namespace {

constexpr double kShortest = 0.5;        // seconds from a key frame to when they go back
constexpr double kKnock = 20;            // yards, until somebody says how far
constexpr Spot kBesideBoss{8, -8};       // where an add stands that nobody has put anywhere yet

Job* slotCalled(FightPlan& plan, std::string_view id) {
    const auto it = std::ranges::find(plan.jobs, id, &Job::id);
    return it == plan.jobs.end() ? nullptr : &*it;
}

}  // namespace

// Whoever a job of this kind is always for; nobody when somebody has to be chosen
Names alwaysFor(const Cast& cast, Does does) {
    if (does == Does::Boss) return {cast.by};
    if (does == Does::Everyone || does == Does::Knock) return {"everyone"};
    return {};
}

bool atPeople(Does does) { return does == Does::Other || does == Does::Debuff || does == Does::Bait || does == Does::Soak || does == Does::Linked; }

bool canBecome(Does was, Does now) {
    // The boss and an add are something else than people
    const auto forPeople = [](Does does) { return atPeople(does) || does == Does::Everyone; };
    return was == now || (forPeople(was) && forPeople(now) && now != Does::Other);
}

Moment dueFor(const FightPlan& plan, const Job& job) {
    const Cast* cast = castCalled(plan, job.cast);
    if (!cast) return {};
    if (job.does == Does::Bait || job.does == Does::Boss) return {cast->id, 0};
    if (job.does == Does::Add) {
        const auto who = plan.assigned.find(job.id);
        const Enemy* add = who == plan.assigned.end() || who->second.empty() ? nullptr : enemyCalled(plan, who->second.front());
        if (add && add->from.cast == cast->id) return add->from;
    }
    // A debuff goes off when it runs out
    if (job.does == Does::Debuff) return {cast->id, tenth(cast->seconds + cast->shows)};
    // Linked people have as long as the lines are there
    if (job.does == Does::Linked) return {cast->id, tenth(cast->seconds + (job.lasts > 0 ? job.lasts : kLinksLast))};
    return {cast->id, cast->seconds};
}

std::string addSlot(FightPlan& plan, const std::string& id, Does does) {
    const Cast* cast = castCalled(plan, id);
    if (!cast) return {};
    const Job* like = nullptr;
    for (const Job& job : plan.jobs) {
        if (job.cast == id && job.does == does) like = &job;
    }
    if (like && isOnce(does)) return like->id;
    Job job{.does = does, .name = like ? like->name : std::string()};
    if (like) {
        job.crowd = like->crowd;
        job.rest = like->rest;
    }
    if (does == Does::Linked) job.lasts = like ? like->lasts : kLinksLast;
    Names pool = like ? like->whoever : does == Does::Debuff || does == Does::Linked ? Names{"healers", "melee", "ranged"} : Names{};
    if (does != Does::Add) {
        const std::string by = cast->by;
        const double lands = cast->seconds;
        const std::string made = addJob(plan, id, std::move(job), alwaysFor(*cast, does));
        if (does == Does::Knock) {
            Move knock{.who = {made}, .at = {id, lands}, .until = Moment{id, tenth(lands + kFlies)}, .to = {by, {}}, .size = usualSize(Shape::Stack), .number = nextNumber(plan), .thrown = kKnock};
            plan.moves.push_back(std::move(knock));
        }
        if (!pool.empty()) giveToWhoever(plan, made, std::move(pool));
        return made;
    }
    Enemy add;
    add.id = newId(plan, "add");
    const auto before = like ? plan.assigned.find(like->id) : plan.assigned.end();
    const Enemy* same = before == plan.assigned.end() || before->second.empty() ? nullptr : enemyCalled(plan, before->second.front());
    const Enemy* boss = enemyCalled(plan, cast->by);
    add.name = same ? same->name : std::string(L("planner.an_add"));
    add.npc = same ? same->npc : 0;
    const Spot from = same ? same->at : boss ? boss->at : Spot{};
    add.at = {tenth(from.east + kBesideBoss.east), tenth(from.north + kBesideBoss.north)};
    add.from = same ? same->from : Moment{id, cast->seconds};
    const Names who{add.id};
    plan.enemies.push_back(std::move(add));
    return addJob(plan, id, std::move(job), who);
}

void setDoes(FightPlan& plan, const PlanSheet& sheet, const std::string& id, Does does) {
    const auto it = std::ranges::find(sheet.jobs(), id, [](const SheetJob& job) { return job.job->id; });
    if (it == sheet.jobs().end() || !canBecome(it->job->does, does) || it->job->does == does) return;
    Names ids;
    for (const size_t job : sheet.alike(static_cast<size_t>(it - sheet.jobs().begin()))) ids.push_back(sheet.jobs()[job].job->id);
    Names casts;                             // that have one for everyone by now
    for (const std::string& one : ids) {
        Job* job = slotCalled(plan, one);
        Cast* cast = job ? &*std::ranges::find(plan.casts, job->cast, &Cast::id) : nullptr;
        if (!cast) continue;
        if (does == Does::Everyone && std::ranges::contains(casts, cast->id)) {
            removeJob(plan, one);
            continue;
        }
        const Does was = std::exchange(job->does, does);
        if (does == Does::Linked && job->lasts <= 0) job->lasts = kLinksLast;
        casts.push_back(cast->id);
        std::erase_if(cast->targets, [&](const Place& target) { return target.unit == one; });
        if (atPeople(does)) cast->targets.push_back({one, {}});
        if (does == Does::Everyone) {
            job->whoever.clear();
            plan.assigned[one] = {"everyone"};
        } else if (was == Does::Everyone) {
            plan.assigned.erase(one);
        }
        if (does != Does::Debuff) job->crowd = {};
        if (does != Does::Soak) job->rest = 0;
        if (!hasStandIns(*job)) job->instead.clear();
        const Moment due = dueFor(plan, *job);
        for (size_t i = 0; i < plan.moves.size(); ++i) {
            Move& move = plan.moves[i];
            if (move.who != Names{one}) continue;
            if (does == Does::Everyone || was == Does::Everyone) move.places.clear();
            const std::optional<double> ends = move.until ? std::optional(secondsOf(plan, *move.until)) : std::nullopt;
            move.thereBy = true;
            move.at = due;
            // They still go back when they did
            const double begins = secondsOf(plan, {due.cast, 0});
            if (ends) move.until = Moment{due.cast, (std::max)(tenth(*ends - begins), tenth(due.seconds + kShortest))};
        }
        if ((does == Does::Debuff || does == Does::Linked) && was == Does::Everyone) giveToWhoever(plan, one, {"healers", "melee", "ranged"});
    }
}

void renameAlike(FightPlan& plan, const PlanSheet& sheet, const std::string& id, const std::string& name) {
    const auto it = std::ranges::find(sheet.jobs(), id, [](const SheetJob& job) { return job.job->id; });
    if (it == sheet.jobs().end()) return;
    const auto spellOf = [&](const Job& job) {
        const Cast* cast = castCalled(plan, job.cast);
        return cast ? cast->spell : 0;
    };
    // Two of its kinds called the same would be one
    if (std::ranges::any_of(plan.jobs, [&](const Job& job) { return job.does == it->job->does && job.name == name && spellOf(job) == spellOf(*it->job); })) return;
    for (const size_t job : sheet.alike(static_cast<size_t>(it - sheet.jobs().begin()))) slotCalled(plan, sheet.jobs()[job].job->id)->name = name;
}

}  // namespace fight_plan
