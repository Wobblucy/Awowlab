#include "Core/Plan/PlanLinks.h"
#include "Core/Plan/PlanSheet.h"

#include <algorithm>
#include <map>
#include <utility>

namespace fight_plan {

namespace {

constexpr double kStillDrawn = 1;        // seconds after nothing should cross

// Twice the triangle's area: above 0 when c is on the left of the way from a to b
double side(Spot a, Spot b, Spot c) { return (b.east - a.east) * (c.north - a.north) - (b.north - a.north) * (c.east - a.east); }

}  // namespace

size_t linesOf(size_t people) { return people < 2 ? 0 : people == 2 ? 1 : people; }

std::vector<Crossing> crossingsOf(std::span<const Spot> ring) {
    std::vector<Crossing> found;
    const size_t count = linesOf(ring.size());
    for (size_t i = 0; i < count; ++i) {
        // The next one shares an end with it, and so does the last with the first
        for (size_t k = i + 2; k < count; ++k) {
            if (i == 0 && k == count - 1) continue;
            const Spot a = ring[i], b = ring[i + 1], c = ring[k], d = ring[(k + 1) % ring.size()];
            const double atA = side(c, d, a), atB = side(c, d, b);
            if (atA * atB >= 0 || side(a, b, c) * side(a, b, d) >= 0) continue;
            const double part = atA / (atA - atB);
            found.push_back({i, k, {a.east + (b.east - a.east) * part, a.north + (b.north - a.north) * part}});
        }
    }
    return found;
}

std::vector<Ring> ringsOf(const FightPlan& plan, const PlanSheet& sheet) {
    std::map<std::pair<std::string_view, std::string_view>, size_t> known;   // by cast and name
    std::vector<Ring> rings;
    for (size_t j = 0; j < sheet.jobs().size(); ++j) {
        const Job& job = *sheet.jobs()[j].job;
        if (job.does != Does::Linked) continue;
        const auto [it, isNew] = known.try_emplace({job.cast, job.name}, rings.size());
        if (isNew) rings.emplace_back();
        Ring& ring = rings[it->second];
        double due = 0;
        bool said = false;
        for (const Move& move : plan.moves) {
            if (move.who != std::vector<std::string>{job.id}) continue;
            due = secondsOf(plan, move.at);
            said = true;
        }
        const auto cast = std::ranges::find_if(sheet.casts(), [&](const SheetCast& c) { return c.cast->id == job.cast; });
        const double lasts = job.lasts > 0 ? job.lasts : kLinksLast;
        if (!said) due = (cast == sheet.casts().end() ? 0 : cast->lands) + lasts;
        // Somebody's own key frame may be at another time than the others'
        ring.from = ring.jobs.empty() ? due - lasts : (std::min)(ring.from, due - lasts);
        ring.due = (std::max)(ring.due, due);
        ring.until = ring.due + kStillDrawn;
        ring.jobs.push_back(j);
    }
    return rings;
}

std::vector<Spot> spotsOf(const FightPlan& plan, const PlanSheet& sheet, const Ring& ring, double seconds) {
    std::vector<Spot> spots;
    for (const size_t j : ring.jobs) {
        const std::vector<size_t>& people = sheet.jobs()[j].people;
        spots.push_back(people.empty() ? sheet.where(sheet.placeOf(j, seconds), seconds) : sheet.whereIs(plan.players[people.front()].id, seconds));
    }
    return spots;
}

}  // namespace fight_plan
