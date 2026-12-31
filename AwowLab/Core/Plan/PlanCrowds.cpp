#include "Core/Plan/PlanCrowds.h"
#include "Core/Plan/PlanEdit.h"
#include "Core/Plan/PlanSheet.h"

#include <algorithm>
#include <cmath>
#include <optional>

namespace fight_plan {

namespace {

constexpr double kStillShown = 1;        // seconds after it counted

// A debuff goes off when the plan last wants whoever has it to be somewhere; without such a moment when it usually does
double goesOff(const FightPlan& plan, const Job& job) {
    std::optional<double> last;
    for (const Move& move : plan.moves) {
        if (move.thereBy && std::ranges::contains(move.who, job.id)) last = (std::max)(last.value_or(0), secondsOf(plan, move.at));
    }
    return last ? *last : secondsOf(plan, dueFor(plan, job));
}

}  // namespace

bool allows(const Crowd& crowd, size_t people) {
    return crowd.sizes.empty() || std::ranges::any_of(crowd.sizes, [&](const Crowd::Size& size) { return people >= size.fewest && (size.most == 0 || people <= size.most); });
}

std::vector<CrowdCheck> crowdChecks(const FightPlan& plan, const PlanSheet& sheet) {
    std::vector<CrowdCheck> checks;
    for (size_t c = 0; c < sheet.casts().size(); ++c) {
        const SheetCast& cast = sheet.casts()[c];
        // One that somebody stops never lands
        if (isKicked(plan, *cast.cast)) continue;
        if (!cast.cast->crowd.sizes.empty()) checks.push_back({.cast = c, .crowd = &cast.cast->crowd, .from = cast.begins, .due = cast.lands, .until = cast.lands + kStillShown});
        const size_t first = checks.size();
        for (size_t j = 0; j < sheet.jobs().size(); ++j) {
            const Job& job = *sheet.jobs()[j].job;
            if (job.cast != cast.cast->id || job.does != Does::Debuff || job.crowd.sizes.empty()) continue;
            const double due = goesOff(plan, job);
            const auto same = std::find_if(checks.begin() + static_cast<std::ptrdiff_t>(first), checks.end(),
                                           [&](const CrowdCheck& check) { return check.due == due && *check.crowd == job.crowd; });
            if (same != checks.end()) same->jobs.push_back(j);
            else checks.push_back({.cast = c, .jobs = {j}, .crowd = &job.crowd, .from = cast.lands, .due = due, .until = due + kStillShown});
        }
    }
    return checks;
}

std::vector<Huddle> huddlesOf(const FightPlan& plan, const PlanSheet& sheet, const CrowdCheck& check, double seconds) {
    const double t = (std::min)(seconds, check.due);
    std::vector<Spot> at(plan.players.size());
    std::vector<size_t> left;                // whom nobody has reached yet
    for (size_t p = 0; p < plan.players.size(); ++p) {
        if (!sheet.isThere(plan.players[p].id, t)) continue;
        at[p] = sheet.whereIs(plan.players[p].id, t);
        left.push_back(p);
    }
    std::vector<size_t> marked;
    for (const size_t job : check.jobs) marked.append_range(sheet.jobs()[job].people);

    std::vector<Huddle> huddles;
    while (!left.empty()) {
        Huddle huddle{.people = {left.front()}};
        left.erase(left.begin());
        // From one to the next, until nobody else is close to any of them
        for (size_t i = 0; i < huddle.people.size(); ++i) {
            const Spot from = at[huddle.people[i]];
            const auto close = std::ranges::stable_partition(left, [&](size_t p) { return std::hypot(at[p].east - from.east, at[p].north - from.north) > check.crowd->within; });
            huddle.people.insert(huddle.people.end(), close.begin(), close.end());
            left.erase(close.begin(), close.end());
        }
        std::ranges::sort(huddle.people);
        if (!check.jobs.empty() && std::ranges::none_of(huddle.people, [&](size_t p) { return std::ranges::contains(marked, p); })) continue;
        for (const size_t p : huddle.people) huddle.middle = {huddle.middle.east + at[p].east / huddle.people.size(), huddle.middle.north + at[p].north / huddle.people.size()};
        for (const size_t p : huddle.people) huddle.radius = (std::max)(huddle.radius, std::hypot(at[p].east - huddle.middle.east, at[p].north - huddle.middle.north));
        huddle.right = allows(*check.crowd, huddle.people.size());
        huddles.push_back(std::move(huddle));
    }
    return huddles;
}

}  // namespace fight_plan
