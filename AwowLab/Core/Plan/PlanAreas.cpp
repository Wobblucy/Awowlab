#include "Core/Plan/PlanAreas.h"
#include "Core/Plan/PlanEdit.h"
#include "Core/Plan/PlanFight.h"
#include "Core/Plan/PlanMoments.h"
#include "Core/Plan/PlanSheet.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <optional>
#include <set>

namespace fight_plan {

namespace {

constexpr double kStillDrawn = 1;        // seconds after it landed, at the least

bool onFloor(const Cast& cast, size_t area) { return cast.rays > 0 || cast.targets[area].unit.empty(); }

// One in the middle of its targets is one, however many they are
size_t areasOf(const Cast& cast) { return cast.rays > 0 ? cast.rays * (std::max<size_t>)(cast.targets.size(), 1) : cast.goes == Cast::Goes::Middle ? (std::min<size_t>)(cast.targets.size(), 1) : cast.targets.size(); }

// A debuff's goes off with the debuff, and what they do together with the last of them
double landsAt(const FightPlan& plan, const SheetCast& cast, size_t target) {
    if (cast.cast->rays > 0) return cast.lands;
    if (cast.cast->goes == Cast::Goes::Middle) {
        SheetCast each = cast;
        Cast alone = *cast.cast;
        alone.goes = Cast::Goes::Each;
        each.cast = &alone;
        double last = cast.lands;
        for (size_t i = 0; i < alone.targets.size(); ++i) last = (std::max)(last, landsAt(plan, each, i));
        return last;
    }
    const auto job = std::ranges::find(plan.jobs, cast.cast->targets[target].unit, &Job::id);
    if (job == plan.jobs.end() || job->does != Does::Debuff) return cast.lands;
    return (std::max)(cast.lands, cast.begins + dueFor(plan, *job).seconds);
}

std::optional<Area> areaOf(const FightPlan& plan, const PlanSheet& sheet, size_t c, size_t i, double t) {
    const SheetCast& when = sheet.casts()[c];
    const Cast& cast = *when.cast;
    Area area{.cast = c, .target = i, .width = cast.width, .radius = cast.width > 0 ? 0 : cast.arc > 0 ? (cast.length > 0 ? cast.length : kWholeRoom) : cast.radius, .arc = cast.arc, .safe = cast.hits == Cast::Hits::Outside};
    const size_t aim = cast.rays > 0 ? i / cast.rays : i;
    area.target = aim;
    auto [at, aimed] = cast.targets.empty() ? PlanSheet::Aimed{sheet.whereIs(cast.by, t), std::nullopt} : sheet.aimedAt(cast.targets[aim], t);
    const double over = when.ends > when.lands ? std::clamp((t - when.lands) / (when.ends - when.lands), 0.0, 1.0) : 0;
    const double spun = cast.spins * over * std::numbers::pi / 180;
    std::vector<size_t> spared;
    if (aimed) spared.push_back(*aimed);
    if (cast.goes == Cast::Goes::Middle) {
        at = {};
        for (const Place& target : cast.targets) {
            const auto one = sheet.aimedAt(target, t);
            at = {at.east + one.at.east / cast.targets.size(), at.north + one.at.north / cast.targets.size()};
        }
        spared.clear();              // it isn't at them: they are hit like everybody else
    }
    if (cast.drifts && !cast.targets.empty() && cast.targets[aim].unit.empty() && when.ends > when.lands) {
        at = {at.east + (cast.drifts->east - at.east) * over, at.north + (cast.drifts->north - at.north) * over};
    }
    const double full = cast.length > 0 ? cast.length : kWholeRoom;
    if (!cast.goesOut()) {
        area.from = area.to = at;
    } else if (cast.rays > 0) {
        const double turn = turnOf(cast, aim, i % cast.rays) + spun;
        area.from = at;
        area.to = {at.east + std::sin(turn) * full, at.north + std::cos(turn) * full};
    } else if (cast.turns.empty()) {
        const bool goesOn = cast.goes == Cast::Goes::Chain && i > 0;
        const PlanSheet::Aimed before = goesOn ? sheet.aimedAt(cast.targets[i - 1], t) : PlanSheet::Aimed{sheet.whereIs(cast.by, t), std::nullopt};
        if (before.player) spared.push_back(*before.player);
        area.from = before.at;
        const double way = std::hypot(at.east - area.from.east, at.north - area.from.north);
        if (way < 0.1) return std::nullopt;
        const double length = cast.goes == Cast::Goes::Chain ? way : full;
        const Spot ahead{(at.east - area.from.east) * length / way, (at.north - area.from.north) * length / way};
        area.to = {area.from.east + ahead.east * std::cos(spun) + ahead.north * std::sin(spun), area.from.north + ahead.north * std::cos(spun) - ahead.east * std::sin(spun)};
    } else {
        const double turn = turnOf(cast, i, 0) + spun;
        const Spot half{std::sin(turn) * full / 2, std::cos(turn) * full / 2};
        const bool cone = cast.arc > 0;                    // starts there, and goes one way
        area.from = cone ? at : Spot{at.east - half.east, at.north - half.north};
        area.to = {at.east + half.east * (cone ? 2 : 1), at.north + half.north * (cone ? 2 : 1)};
    }
    // Those who soak it together are there on purpose
    const auto soaks = [&](const std::string& unit) {
        const auto job = std::ranges::find(plan.jobs, unit, &Job::id);
        return job != plan.jobs.end() && job->does == Does::Soak;
    };
    if (!cast.targets.empty() && soaks(cast.targets[aim].unit)) {
        for (const Place& target : cast.targets) {
            if (const auto one = soaks(target.unit) ? sheet.aimedAt(target, t).player : std::nullopt) spared.push_back(*one);
        }
    }
    const std::vector<std::string> named = cast.spares.empty() ? std::vector<std::string>{} : PlanLookup(plan).membersOf(cast.spares, t);
    for (size_t p = 0; p < plan.players.size(); ++p) {
        const std::string& id = plan.players[p].id;
        if (std::ranges::contains(spared, p) || std::ranges::contains(named, id) || !sheet.isThere(id, t)) continue;
        if (area.has(sheet.whereIs(id, t)) != area.safe) area.hits.push_back(p);
    }
    return area;
}

}  // namespace

bool Area::has(Spot spot) const {
    const double east = to.east - from.east, north = to.north - from.north, length = std::hypot(east, north);
    if (width <= 0) {
        if (std::hypot(spot.east - from.east, spot.north - from.north) > radius) return false;
        const double off = std::remainder(std::atan2(spot.east - from.east, spot.north - from.north) - std::atan2(east, north), 2 * std::numbers::pi);
        return arc <= 0 || std::abs(off) * 180 / std::numbers::pi <= arc / 2;
    }
    const double e = spot.east - from.east, n = spot.north - from.north;
    const double along = (e * east + n * north) / length, beside = std::abs(e * north - n * east) / length;
    return along >= 0 && along <= length && beside <= width / 2;
}

bool hasArea(const Cast& cast) { return cast.rays > 0 ? cast.goesOut() : !cast.targets.empty() && (cast.goesOut() || (cast.radius > 0 && cast.hits != Cast::Hits::NotSaid)); }

bool sameArea(const Cast& a, const Cast& b) {
    return a.goes == b.goes && a.hits == b.hits && a.spares == b.spares && a.width == b.width && a.arc == b.arc && a.length == b.length && a.rays == b.rays && a.spins == b.spins && a.radius == b.radius && a.turns.empty() == b.turns.empty();
}

bool hasAreas(const FightPlan& plan) { return std::ranges::any_of(plan.casts, hasArea); }

std::vector<Area> areasAt(const FightPlan& plan, const PlanSheet& sheet, double seconds) {
    std::vector<Area> areas;
    // One that somebody stops never lands
    for (size_t c = 0; c < sheet.casts().size(); ++c) {
        const SheetCast& cast = sheet.casts()[c];
        if (seconds < cast.begins || !hasArea(*cast.cast) || isKicked(plan, *cast.cast)) continue;
        for (size_t i = 0; i < areasOf(*cast.cast); ++i) {
            const double lands = landsAt(plan, cast, i);
            if (seconds >= (std::max)(cast.ends, lands + kStillDrawn)) continue;
            if (auto area = areaOf(plan, sheet, c, i, onFloor(*cast.cast, i) ? seconds : (std::min)(seconds, lands))) {
                area->since = seconds - lands;
                areas.push_back(std::move(*area));
            }
        }
    }
    return areas;
}

std::vector<size_t> hitBy(const FightPlan& plan, const PlanSheet& sheet, size_t c) {
    const SheetCast& cast = sheet.casts()[c];
    const double kEvery = cast.cast->spins != 0 ? 0.2 : 0.5;     // seconds
    std::set<size_t> hit;
    if (!hasArea(*cast.cast) || isKicked(plan, *cast.cast)) return {};
    for (size_t i = 0; i < areasOf(*cast.cast); ++i) {
        const double lands = landsAt(plan, cast, i), until = onFloor(*cast.cast, i) ? cast.ends : lands;
        for (double t = lands; t <= until + 1e-6; t += kEvery) {
            if (const auto area = areaOf(plan, sheet, c, i, t)) hit.insert(area->hits.begin(), area->hits.end());
        }
    }
    return {hit.begin(), hit.end()};
}

bool moveClear(FightPlan& plan, const std::string& id) {
    constexpr double kInTime = 0.3, kClear = 1, kApart = 1.6, kStep = 0.75, kFar = 60;     // seconds, and yards
    std::vector<std::string> who;
    std::vector<Spot> spots;
    size_t frame = 0;
    // Those who stay stand elsewhere once some have left, so it looks again
    for (int round = 0; round < 5; ++round) {
        const FightPlan now = plan;
        const PlannedFight fight = playPlan(now);
        const PlanSheet sheet(now, fight);
        const auto it = std::ranges::find_if(sheet.casts(), [&](const SheetCast& c) { return c.cast->id == id; });
        if (it == sheet.casts().end()) return false;
        const SheetCast& cast = *it;

        // While it is there: the first moment it hits, and until when
        double from = std::numeric_limits<double>::infinity(), to = 0;
        for (size_t i = 0; i < areasOf(*cast.cast); ++i) {
            const double lands = landsAt(now, cast, i);
            from = (std::min)(from, lands);
            to = (std::max)(to, onFloor(*cast.cast, i) ? cast.ends : lands);
        }
        std::vector<size_t> hit = hitBy(now, sheet, static_cast<size_t>(it - sheet.casts().begin()));
        std::erase_if(hit, [&](size_t p) {
            const std::string& one = now.players[p].id;
            if (std::ranges::contains(who, one)) return true;
            // Where a job took them that is over by now is nothing to stay for, nor is one they only have to be at later
            const auto does = sheet.doing(one, from);
            return does && std::ranges::any_of(now.moves[*does].who, [&](const std::string& each) {
                const auto job = std::ranges::find(now.jobs, each, &Job::id);
                if (job == now.jobs.end()) return false;
                const auto its = std::ranges::find_if(sheet.casts(), [&](const SheetCast& c) { return c.cast->id == job->cast; });
                const double due = secondsOf(now, dueFor(now, *job));
                return its != sheet.casts().end() && due <= from + 1 && (std::max)(its->ends, due) > from + 0.05;
            });
        });
        if (hit.empty()) break;
        // Moved for it before, and still hit: once more, from the start
        if (round == 0) {
            bool again = false;
            for (Move& move : plan.moves) {
                if (move.at.cast != id || !move.thereBy || std::ranges::any_of(move.who, [&](const std::string& one) { return !playerCalled(now, one); })) continue;
                again = true;
                move.who.clear();
            }
            if (again) {
                std::erase_if(plan.moves, [](const Move& move) { return move.who.empty(); });
                continue;
            }
        }

        // One that turns or moves is somewhere else all the time
        const double every = cast.cast->spins != 0 || cast.cast->drifts ? 0.2 : (std::max)(0.5, (to - from) / 4);
        std::vector<Area> areas;
        for (double t = from; t <= to + 1e-6; t += every) {
            for (Area& area : areasAt(now, sheet, t + 1e-6)) {
                if (area.landed()) areas.push_back(std::move(area));
            }
        }
        const auto free = [&](Spot spot) {
            constexpr Spot kAround[] = {{0, 0}, {kClear, 0}, {-kClear, 0}, {0, kClear}, {0, -kClear}};
            return std::ranges::none_of(spots, [&](Spot other) { return std::hypot(other.east - spot.east, other.north - spot.north) < kApart; }) &&
                   std::ranges::all_of(areas, [&](const Area& area) {
                       return std::ranges::all_of(kAround, [&](Spot by) { return area.has({spot.east + by.east, spot.north + by.north}) == area.safe; });
                   });
        };
        const size_t before = who.size();
        for (const size_t p : hit) {
            const Spot at = sheet.whereIs(now.players[p].id, from);
            std::optional<Spot> best;
            for (double out = 0; out <= kFar && !best; out += kStep) {
                const int ways = out == 0 ? 1 : 24;
                for (int k = 0; k < ways && !best; ++k) {
                    const double way = 2 * std::numbers::pi * k / ways;
                    const Spot spot{at.east + std::sin(way) * out, at.north + std::cos(way) * out};
                    if (free(spot)) best = spot;
                }
            }
            if (!best) continue;
            who.push_back(now.players[p].id);
            spots.push_back(*best);
        }
        if (who.size() == before) break;

        Spot middle;
        for (const Spot& spot : spots) middle = {middle.east + spot.east / spots.size(), middle.north + spot.north / spots.size()};
        middle = {tenth(middle.east), tenth(middle.north)};
        if (before == 0) frame = frameFor(plan, sheet, who, (std::max)(0.0, from - kInTime));
        Move& move = plan.moves[frame];
        move.who = who;
        move.at = {id, tenth(from - kInTime - cast.begins)};
        move.thereBy = true;
        move.back = false;
        move.until = plan.between.empty() ? std::nullopt : std::optional(Moment{id, tenth((std::max)(to, from + 1) - cast.begins)});
        move.spread = (std::min)(usualSpread(who.size()), tenth((from - cast.begins) / 4));      // there is no time to lose
        move.to = {{}, middle};
        move.shape = Shape::Stack;
        move.places.clear();
        if (who.size() > 1) {
            for (const Spot& spot : spots) move.places.push_back({tenth(spot.east - middle.east), tenth(spot.north - middle.north)});
        }
    }
    return !who.empty();
}

}  // namespace fight_plan
