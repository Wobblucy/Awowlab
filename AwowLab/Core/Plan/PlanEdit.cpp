#include "Core/Plan/PlanEdit.h"
#include "Core/Plan/PlanMoments.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <unordered_set>

namespace fight_plan {

namespace {

constexpr double kLongest = 3600;        // seconds, as readPlan has it
constexpr double kShortest = 0.5;        // seconds that something with an end lasts at least when it had to be put right
constexpr double kAtStart = 0.05;
constexpr double kAway = 5;              // seconds a group can't call back whoever is sent off alone, or for a job whose cast doesn't say
constexpr double kJustThere = 0.25;      // seconds after they have arrived that a key frame is still the one meant

// Never under `value`, and short in the file
double roundedUp(double value) { return std::ceil(value * 1e6 - 1e-3) / 1e6; }

bool isOwnGroup(std::string_view name) { return std::ranges::contains(ownGroups(), name); }

}  // namespace

std::string roleGroup(const FightPlan& plan, const std::string& id) {
    const Player* player = playerCalled(plan, id);
    switch (player ? roleOf(player->spec) : Role::Melee) {
        case Role::Tank: return "tanks";
        case Role::Healer: return "healers";
        case Role::Melee: return "melee";
        case Role::Ranged: return "ranged";
    }
    return "everyone";
}

double tenth(double value) {
    const double rounded = std::round(value * 10) / 10;
    return rounded == 0 ? 0 : rounded;       // and never -0
}

void tidy(FightPlan& plan) {
    const PlanLookup lookup(plan);           // looks at the casts as they are at the moment
    double last = 0;
    const auto inside = [&](Moment& moment) {
        double seconds = lookup.secondsOf(moment);
        if (seconds < 0) moment.seconds = moment.cast.empty() ? 0 : roundedUp(moment.seconds - seconds);
        if (seconds > kLongest) moment.seconds = moment.cast.empty() ? kLongest : -roundedUp(-(moment.seconds - seconds + kLongest));
        seconds = lookup.secondsOf(moment);
        last = (std::max)(last, seconds);
        return seconds;
    };
    // Moving a cast moves those tied to it, which may have been fine before
    for (size_t round = 0; round <= plan.casts.size(); ++round) {
        const auto before = plan.casts;
        for (Cast& cast : plan.casts) inside(cast.at);
        if (before == plan.casts) break;
    }
    last = 0;
    eachMoment(plan, [&](Moment& moment) { inside(moment); });

    const auto after = [&](std::optional<Moment>& later, const Moment& earlier) {
        if (!later) return;
        const double begins = lookup.secondsOf(earlier), ends = lookup.secondsOf(*later);
        if (ends < begins + 0.1) later->seconds = tenth(later->seconds + begins + kShortest - ends);
        if (inside(*later) <= begins) later.reset();     // at the very end of the longest fight there is
    };
    for (Move& move : plan.moves) after(move.until, move.at);
    for (Death& death : plan.deaths) after(death.back, death.at);
    for (WorldMarker& marker : plan.markers) after(marker.until, marker.at);

    std::ranges::stable_sort(plan.stages, {}, [&](const FightStage& stage) { return lookup.secondsOf(stage.at); });
    for (size_t i = 1; i < plan.stages.size(); ++i) {
        const double before = lookup.secondsOf(plan.stages[i - 1].at), at = lookup.secondsOf(plan.stages[i].at);
        if (at <= before) plan.stages[i].at.seconds = tenth(plan.stages[i].at.seconds + before + kShortest - at);
        inside(plan.stages[i].at);
    }
    for (Enemy& enemy : plan.enemies) {
        std::ranges::stable_sort(enemy.health, {}, [&](const auto& point) { return lookup.secondsOf(point.first); });
        const auto same = std::ranges::unique(enemy.health, {}, [&](const auto& point) { return lookup.secondsOf(point.first); });
        enemy.health.erase(same.begin(), same.end());
        std::ranges::stable_sort(enemy.bodies, {}, [&](const EnemyBody& body) { return lookup.secondsOf(body.from); });
        const auto twice = std::ranges::unique(enemy.bodies, {}, [&](const EnemyBody& body) { return lookup.secondsOf(body.from); });
        enemy.bodies.erase(twice.begin(), twice.end());
    }
    if (last > plan.seconds) plan.seconds = (std::min)(kLongest, std::ceil(last));
}

void nameCasts(FightPlan& plan) {
    for (Cast& cast : plan.casts) {
        if (cast.id.empty()) cast.id = newId(plan, "cast");
    }
}

// ---- Who ------------------------------------------------------------------------------------------------------------

const Player* playerCalled(const FightPlan& plan, std::string_view id) {
    const auto it = std::ranges::find(plan.players, id, &Player::id);
    return it == plan.players.end() ? nullptr : &*it;
}

const Enemy* enemyCalled(const FightPlan& plan, std::string_view id) {
    const auto it = std::ranges::find(plan.enemies, id, &Enemy::id);
    return it == plan.enemies.end() ? nullptr : &*it;
}

const Cast* castCalled(const FightPlan& plan, std::string_view id) {
    const auto it = std::ranges::find(plan.casts, id, &Cast::id);
    return it == plan.casts.end() || id.empty() ? nullptr : &*it;
}

const Job* jobCalled(const FightPlan& plan, std::string_view id) {
    const auto it = std::ranges::find(plan.jobs, id, &Job::id);
    return it == plan.jobs.end() ? nullptr : &*it;
}

Names groupsOf(const FightPlan& plan) {
    std::set<std::string> names;
    for (const auto& [name, people] : plan.groups) names.insert(name);
    for (const FightStage& stage : plan.stages) {
        for (const auto& [name, people] : stage.groups) names.insert(name);
    }
    return {names.begin(), names.end()};
}

bool sameNames(Names a, Names b) {
    std::ranges::sort(a);
    std::ranges::sort(b);
    return a == b;
}


bool isLoose(const Names& who) { return who.size() > 1; }

const Job* onlyJob(const FightPlan& plan, const Names& who) { return who.size() == 1 ? jobCalled(plan, who.front()) : nullptr; }

Names asGroup(const FightPlan& plan, Names ids, double t) {
    if (ids.size() < 2) return ids;
    const PlanLookup lookup(plan);
    for (const std::string_view own : ownGroups()) {
        if (sameNames(lookup.membersOf({std::string(own)}, t), ids)) return {std::string(own)};
    }
    for (const std::string& group : groupsOf(plan)) {
        if (sameNames(lookup.membersOf({group}, t), ids)) return {group};
    }
    return ids;
}

bool isAlone(const FightPlan& plan, const Names& who) { return who.size() == 1 && playerCalled(plan, who.front()); }

Names whoMovesWith(const FightPlan& plan, const PlanSheet& sheet, const std::string& id, double t) {
    if (!playerCalled(plan, id)) {
        // An enemy that is held somewhere for a cast, or is to be
        for (size_t i = 0; i < sheet.jobs().size(); ++i) {
            const SheetJob& its = sheet.jobs()[i];
            const auto who = plan.assigned.find(its.job->id);
            if (who == plan.assigned.end() || who->second != Names{id}) continue;
            if (its.placed ? frameAt(plan, sheet, {its.job->id}, t).has_value() : its.job->does != Does::Other && sheet.jobOn(i, t)) return {its.job->id};
        }
        return {id};
    }
    const std::optional<size_t> frame = sheet.doing(id, t + 1e-4);
    const Move* move = frame ? &plan.moves[*frame] : nullptr;
    const PlanLookup lookup(plan);
    const bool over = move && move->until && t >= lookup.secondsOf(*move->until);
    if (!move || !move->until || over) {
        // Whoever a job is shown with stands for all who may get it
        for (size_t i = 0; i < sheet.jobs().size(); ++i) {
            const SheetJob& job = sheet.jobs()[i];
            if (job.job->whoever.empty() || !sheet.jobOn(i, t)) continue;
            if (std::ranges::any_of(job.people, [&](size_t p) { return plan.players[p].id == id; })) return {job.job->id};
        }
    }
    if (!move || move->who == Names{"everyone"}) return {roleGroup(plan, id)};
    // The people it was made for, when the group has others by now
    Names then = lookup.membersOf(move->who, lookup.secondsOf(move->at));
    // Who still stands where a job left them goes on without it
    if (over && onlyJob(plan, move->who)) return then.size() == plan.players.size() ? Names{roleGroup(plan, id)} : then;
    return sameNames(lookup.membersOf(move->who, t), then) ? move->who : then;
}

Names justThis(const FightPlan& plan, const PlanSheet& sheet, const std::string& id, double t) {
    const Names with = whoMovesWith(plan, sheet, id, t);
    return onlyJob(plan, with) && membersOf(plan, with, t).size() <= 1 ? with : Names{id};
}

Names groupAround(const FightPlan& plan, const PlanSheet& sheet, const std::string& id, double t) {
    if (!playerCalled(plan, id)) return {id};
    const Names with = whoMovesWith(plan, sheet, id, t);
    if (membersOf(plan, with, t).size() > 1) return with;
    const Names role{roleGroup(plan, id)};
    return membersOf(plan, role, t).size() > 1 ? role : Names{id};
}

std::optional<size_t> frameAt(const FightPlan& plan, const PlanSheet& sheet, const Names& who, double t) {
    const PlanLookup lookup(plan);
    std::optional<size_t> best;
    double when = 0;
    for (size_t i = 0; i < plan.moves.size(); ++i) {
        const Move& move = plan.moves[i];
        if (!sameNames(move.who, who)) continue;
        const double at = lookup.secondsOf(move.at);
        const Walk& walk = sheet.frame(i).walk;
        // Whoever stays where a cast needs them is there for all of it
        const Job* job = move.until ? nullptr : onlyJob(plan, who);
        const Cast* cast = job ? lookup.castCalled(job->cast) : nullptr;
        const double needed = cast ? lookup.secondsOf(cast->at) + cast->seconds : 0;
        const double from = (std::min)(walk.leaves, at), until = move.until ? lookup.secondsOf(*move.until) : (std::max)({walk.there + kJustThere, at + kJustThere, needed});
        if (t < from - kAtStart || (move.until ? t >= until : t > until)) continue;
        if (!sameNames(lookup.membersOf(who, at), lookup.membersOf(who, t))) continue;   // other people by the same name
        if (best && at < when) continue;
        best = i;
        when = at;
    }
    return best;
}

std::vector<std::pair<std::string, size_t>> heldElsewhere(const FightPlan& plan, const PlanSheet& sheet, size_t frame) {
    const PlanLookup lookup(plan);
    const double at = lookup.secondsOf(plan.moves[frame].at);
    const double then = (std::min)((std::max)(sheet.frame(frame).walk.there, at), plan.seconds);
    std::vector<std::pair<std::string, size_t>> held;
    for (const std::string& id : lookup.membersOf(plan.moves[frame].who, at)) {
        const std::optional<size_t> doing = sheet.doing(id, then);
        if (doing && *doing != frame && plan.moves[*doing].until && then < lookup.secondsOf(*plan.moves[*doing].until)) held.emplace_back(id, *doing);
    }
    return held;
}

// ---- Key frames -----------------------------------------------------------------------------------------------------

double usualSpread(size_t people) { return people > 5 ? 3 : people > 2 ? 2 : people > 1 ? 1 : 0; }

double shapeSize(Shape shape, size_t people) {
    const auto n = static_cast<double>(people);
    switch (shape) {
        case Shape::Stack: return (std::max)(usualSize(shape), tenth(std::sqrt(n) * 1.6));
        case Shape::Ring: return (std::min)(usualSize(shape), (std::max)(4.0, tenth(n * 1.2)));
        default: return usualSize(shape);
    }
}

size_t frameFor(FightPlan& plan, const PlanSheet& sheet, const Names& who, double t) {
    if (const auto frame = frameAt(plan, sheet, who, t)) return *frame;
    const PlanLookup lookup(plan);
    const Names ids = lookup.membersOf(who, t);
    const Job* job = onlyJob(plan, who);

    Move move;
    move.who = who;
    Spot middle;
    for (const std::string& id : ids) {
        const Spot at = sheet.whereIs(id, t);
        middle.east += at.east / static_cast<double>(ids.size());
        middle.north += at.north / static_cast<double>(ids.size());
    }
    if (ids.empty() && job) middle = sheet.where(sheet.placeOf(job - plan.jobs.data(), t), t);
    move.to.spot = {tenth(middle.east), tenth(middle.north)};

    // The formation they have from their key frame before, or else how they stand
    const Move* before = nullptr;
    double when = 0;
    for (const Move& m : plan.moves) {
        const double at = lookup.secondsOf(m.at);
        if (!sameNames(m.who, who) || at > t || (before && at < when)) continue;
        before = &m;
        when = at;
    }
    if (before && before->to.unit.empty() && !ids.empty() &&
        std::ranges::all_of(ids, [&](const std::string& id) { return sheet.doing(id, t + 1e-4) == static_cast<size_t>(before - plan.moves.data()); })) {
        move.to = before->to;
    }
    // Whoever went along with the boss stands some other way by now
    const bool resting = std::ranges::any_of(ids, [&](const std::string& id) { return sheet.rests(id, t + 1e-4); });
    if (ids.size() > 1 && before && !resting) {
        move.shape = before->shape;
        move.size = before->size;
        move.turn = before->turn;
        move.places = before->places;
    } else {
        move.size = usualSize(move.shape);
        if (ids.size() > 1) {
            for (const std::string& id : ids) {
                const Spot at = sheet.whereIs(id, t);
                move.places.push_back({tenth(at.east - move.to.spot.east), tenth(at.north - move.to.spot.north)});
            }
        }
    }

    if (t > kAtStart) {
        move.at.seconds = tenth(t);
        move.thereBy = true;
        move.spread = usualSpread(ids.size());
        if (isAlone(plan, who)) move.until = Moment{{}, tenth(t + kAway)};     // what their group does meanwhile is without them
        if (job) {
            // Done when its cast is over
            const Cast* cast = lookup.castCalled(job->cast);
            const double over = cast ? lookup.secondsOf(cast->at) + cast->seconds + cast->shows : 0;
            move.until = Moment{{}, tenth(over > t + kShortest ? over : t + kAway)};
            // The first one for it is there when it matters, and goes with the cast
            const bool first = std::ranges::none_of(plan.moves, [&](const Move& m) { return std::ranges::contains(lookup.jobsOf(m.who, lookup.secondsOf(m.at)), job); });
            if (cast && job->does != Does::Other && first) {
                move.at = dueFor(plan, *job);
                move.until = Moment{cast->id, (std::max)(tenth(cast->seconds + cast->shows), tenth(move.at.seconds + kShortest))};
                if (job->does == Does::Boss || job->does == Does::Add) move.until.reset();
                move.number = nextNumber(plan);
                plan.moves.push_back(std::move(move));
                return plan.moves.size() - 1;
            }
        }
        if (move.until && move.until->seconds > plan.seconds) move.until->seconds = plan.seconds;
        if (move.until && move.until->seconds < move.at.seconds + kShortest) move.until.reset();
    }
    move.number = nextNumber(plan);
    plan.moves.push_back(std::move(move));
    return plan.moves.size() - 1;
}

void moveBy(Move& move, Spot by) {
    move.to.spot = {tenth(move.to.spot.east + by.east), tenth(move.to.spot.north + by.north)};
}

void turnBy(Move& move, size_t people, double degrees) {
    if (people < 2) return;
    if (move.places.empty() && (move.shape == Shape::Line || move.shape == Shape::Ring)) {
        move.turn = std::fmod(move.turn + degrees + 720, 360);
        return;
    }
    std::vector<Spot> places;
    for (size_t k = 0; k < people; ++k) {
        const Spot at = turned(placeIn(move, k, people), degrees);
        places.push_back({tenth(at.east), tenth(at.north)});
    }
    move.places = std::move(places);
}

void setShape(Move& move, Shape shape, size_t people) {
    if (shape == Shape::Line && move.shape != Shape::Line) move.turn = 90;
    if (shape != Shape::Line && shape != Shape::Ring) move.turn = 0;
    move.shape = shape;
    move.places.clear();
    move.size = shapeSize(shape, people);
}

void setMoveTime(FightPlan& plan, size_t frame, Moment at) {
    Move& move = plan.moves[frame];
    move.rough = false;
    if (move.until) {
        const PlanLookup lookup(plan);
        const double later = lookup.secondsOf(at) - lookup.secondsOf(move.at);
        if (move.at.cast == at.cast) {
            move.until->seconds = tenth(move.until->seconds + later);
        } else {
            const double ends = lookup.secondsOf(*move.until) + later;
            move.until = Moment{at.cast, tenth(ends - lookup.secondsOf({at.cast, 0}))};
        }
    }
    move.at = std::move(at);
}

void setThereBy(const PlanSheet& sheet, FightPlan& plan, size_t frame, bool thereBy) {
    Move& move = plan.moves[frame];
    if (move.thereBy == thereBy) return;
    const Walk& walk = sheet.frame(frame).walk;
    const double at = secondsOf(plan, move.at);
    // When it is over stays as it is
    move.at.seconds = tenth(move.at.seconds + (thereBy ? walk.there : walk.leaves) - at);
    move.thereBy = thereBy;
    move.rough = false;
}

void setBack(FightPlan& plan, size_t frame, std::optional<double> after) {
    Move& move = plan.moves[frame];
    move.rough = false;
    move.back = after.has_value();
    // Jobs and people of their own still aren't called away before it is over
    if (!after && !onlyJob(plan, move.who) && !isAlone(plan, move.who)) move.until.reset();
    if (after) move.until = Moment{move.at.cast, tenth(move.at.seconds + (std::max)(kShortest, *after))};
}

void removeMove(FightPlan& plan, size_t frame) { plan.moves.erase(plan.moves.begin() + static_cast<std::ptrdiff_t>(frame)); }

void standAt(FightPlan& plan, const std::string& id, Spot spot) {
    const auto enemy = std::ranges::find(plan.enemies, id, &Enemy::id);
    if (enemy != plan.enemies.end()) enemy->at = {tenth(spot.east), tenth(spot.north)};
}

void looksLike(FightPlan& plan, const std::string& id, uint32_t body, double t) {
    const auto enemy = std::ranges::find(plan.enemies, id, &Enemy::id);
    if (enemy == plan.enemies.end()) return;
    std::erase_if(enemy->bodies, [&](const EnemyBody& one) { return std::abs(secondsOf(plan, one.from) - t) < 0.05; });
    const auto later = std::ranges::find_if(enemy->bodies, [&](const EnemyBody& one) { return secondsOf(plan, one.from) > t; });
    enemy->bodies.insert(later, {.from = {{}, tenth(t)}, .body = body});
}

Moment freeMoment(const FightPlan& plan, const Moment& moment) {
    return moment.cast.empty() ? moment : Moment{{}, tenth(secondsOf(plan, moment))};
}

Moment tiedTo(const FightPlan& plan, const Moment& moment, const std::string& cast) {
    const PlanLookup lookup(plan);
    return {cast, tenth(lookup.secondsOf(moment) - lookup.secondsOf({cast, 0}))};
}

Moment atSeconds(const FightPlan& plan, const Moment& moment, double seconds) {
    return moment.cast.empty() ? Moment{{}, tenth(seconds)} : tiedTo(plan, {{}, seconds}, moment.cast);
}

bool waitsFor(const FightPlan& plan, const Moment& moment, std::string_view cast) {
    const Moment* at = &moment;
    for (size_t i = 0; i <= plan.casts.size() && !at->cast.empty(); ++i) {
        if (at->cast == cast) return true;
        const Cast* next = castCalled(plan, at->cast);
        if (!next) return false;
        at = &next->at;
    }
    return false;
}

void setDeath(FightPlan& plan, const std::string& player, double t) {
    removeDeath(plan, player);
    plan.deaths.push_back({player, {{}, tenth((std::max)(0.1, t))}, std::nullopt});
}

void removeDeath(FightPlan& plan, const std::string& player) {
    std::erase_if(plan.deaths, [&](const Death& death) { return death.who == player; });
}

// ---- World markers --------------------------------------------------------------------------------------------------

std::vector<size_t> markersAt(const FightPlan& plan, double t) {
    std::vector<size_t> there;
    if (plan.markers.empty()) return there;
    constexpr double kSame = 1e-6;
    const PlanLookup lookup(plan);
    const uint16_t room = roomAt(plan, t).first;
    std::array<std::optional<size_t>, WorldMarker::kKinds> last;     // to be put down here
    std::array<double, WorldMarker::kKinds> since{};
    for (size_t i = 0; i < plan.markers.size(); ++i) {
        const auto kind = static_cast<size_t>(plan.markers[i].is);
        const double at = lookup.secondsOf(plan.markers[i].at);
        if (at > t + kSame || (last[kind] && at < since[kind]) || plan.markers[i].room != room) continue;
        last[kind] = i;
        since[kind] = at;
    }
    for (const auto& i : last) {
        if (i && (!plan.markers[*i].until || t < lookup.secondsOf(*plan.markers[*i].until) - kSame)) there.push_back(*i);
    }
    return there;
}

std::optional<size_t> markerAt(const FightPlan& plan, WorldMarker::Is is, double t) {
    for (const size_t i : markersAt(plan, t)) {
        if (plan.markers[i].is == is) return i;
    }
    return std::nullopt;
}

size_t putMarker(FightPlan& plan, WorldMarker::Is is, Spot spot, double t) {
    spot = {tenth(spot.east), tenth(spot.north)};
    if (const auto there = markerAt(plan, is, t)) {
        plan.markers[*there].spot = spot;
        return *there;
    }
    WorldMarker marker{is, spot, roomAt(plan, t).first};
    // One that was there and is gone by now stays as it was
    if (std::ranges::any_of(plan.markers, [&](const WorldMarker& m) { return m.is == is && m.room == marker.room && secondsOf(plan, m.at) <= t; })) marker.at = {{}, tenth(t)};
    plan.markers.push_back(std::move(marker));
    return plan.markers.size() - 1;
}

size_t moveMarkerFrom(FightPlan& plan, size_t marker, Spot spot, double t) {
    spot = {tenth(spot.east), tenth(spot.north)};
    WorldMarker next = plan.markers[marker];
    if (tenth(t) <= secondsOf(plan, next.at) + 0.05) {
        plan.markers[marker].spot = spot;
        return marker;
    }
    next.spot = spot;
    next.at = {{}, tenth(t)};
    plan.markers.push_back(std::move(next));
    return plan.markers.size() - 1;
}

// ---- Groups and stages ----------------------------------------------------------------------------------------------

bool nameIsFree(const FightPlan& plan, const std::string& name) {
    return !name.empty() && !isOwnGroup(name) && !playerCalled(plan, name) && !enemyCalled(plan, name) && !jobCalled(plan, name);
}

void swapPeople(FightPlan& plan, const std::string& one, const std::string& other) {
    const auto a = std::ranges::find(plan.players, one, &Player::id), b = std::ranges::find(plan.players, other, &Player::id);
    if (a == plan.players.end() || b == plan.players.end()) return;
    std::swap(a->name, b->name);
    std::swap(a->spec, b->spec);
}

void renameGroup(FightPlan& plan, const std::string& was, const std::string& now) {
    const auto in = [&](Names& names) { std::ranges::replace(names, was, now); };
    const auto key = [&](Groups& groups) {
        if (auto node = groups.extract(was)) {
            node.key() = now;
            groups.insert(std::move(node));
        }
        for (auto& [name, people] : groups) in(people);
    };
    key(plan.groups);
    for (FightStage& stage : plan.stages) key(stage.groups);
    for (Cast& cast : plan.casts) in(cast.spares);
    for (Job& job : plan.jobs) in(job.whoever), in(job.instead);
    for (auto& [job, people] : plan.assigned) in(people);
    for (Mark& mark : plan.marks) in(mark.on);
    for (Move& move : plan.moves) in(move.who);
}

int stageOf(const FightPlan& plan, double t) {
    const PlanLookup lookup(plan);
    int stage = -1;
    for (const FightStage& s : plan.stages) stage += lookup.secondsOf(s.at) <= t + 1e-6;
    return stage;
}

void setGroup(FightPlan& plan, const std::string& name, Names people, double t) {
    const PlanLookup lookup(plan);
    const int stage = stageOf(plan, t);
    const double from = stage >= 0 ? lookup.secondsOf(plan.stages[stage].at) : 0;
    const bool last = stage + 1 >= static_cast<int>(plan.stages.size());
    const double until = last ? 2 * kLongest : lookup.secondsOf(plan.stages[stage + 1].at);
    // Their key frames so far are the group's now
    for (Move& move : plan.moves) {
        const double at = lookup.secondsOf(move.at);
        if (at >= from - 0.01 && at < until && sameNames(move.who, people)) move.who = {name};
    }
    const bool atStage = stage > 0 || (stage == 0 && plan.stages[0].groups.contains(name));
    (atStage ? plan.stages[stage].groups : plan.groups)[name] = std::move(people);
}

void splitSides(FightPlan& plan, double t) {
    if (std::ranges::all_of(kSides, [&](const char* side) { return !membersOf(plan, {side}, t).empty() && membersOf(plan, {side}, t) != Names{side}; })) return;
    Names sides[2];
    size_t next = 0;
    for (const char* role : {"healers", "melee", "ranged"}) {
        for (std::string& id : membersOf(plan, {role}, t)) sides[next++ % 2].push_back(std::move(id));
    }
    if (sides[1].empty()) return;
    for (size_t i = 0; i < 2; ++i) setGroup(plan, kSides[i], std::move(sides[i]), t);
}

void splitWithTanks(FightPlan& plan, double t) {
    splitSides(plan, t);
    Names tanks = membersOf(plan, {"tanks"}, t);
    Names sides[2];
    for (size_t i = 0; i < 2; ++i) {
        sides[i] = membersOf(plan, {kSides[i]}, t);
        if (sides[i].empty() || sides[i] == Names{kSides[i]}) return;
    }
    const auto tanksOn = [&](const Names& side) { return std::ranges::count_if(side, [&](const std::string& id) { return std::ranges::contains(tanks, id); }); };
    if (tanksOn(sides[0]) > 0 && tanksOn(sides[1]) > 0) return;
    for (const std::string& tank : tanks) {
        if (std::ranges::contains(sides[0], tank) || std::ranges::contains(sides[1], tank)) continue;
        Names& side = sides[tanksOn(sides[1]) < tanksOn(sides[0]) ? 1 : 0];
        side.insert(side.begin(), tank);
    }
    for (size_t i = 0; i < 2; ++i) setGroup(plan, kSides[i], std::move(sides[i]), t);
}

void putInGroup(FightPlan& plan, const std::string& group, const std::string& player, bool in, double t) {
    const auto put = [&](const std::string& name, bool there) {
        Names people = membersOf(plan, {name}, t);
        if (std::ranges::contains(people, player) == there) return;
        if (there) people.push_back(player);
        else std::erase(people, player);
        if (!people.empty()) setGroup(plan, name, std::move(people), t);
    };
    const auto side = std::ranges::find(kSides, group);
    const Names own = groupsOf(plan);
    if (side != std::end(kSides)) {
        const std::string other = kSides[1 - (side - std::begin(kSides))];
        // The last one stays, or there would be no side any more
        if (std::ranges::contains(own, other)) {
            if (membersOf(plan, {in ? other : group}, t) == Names{player}) return;
            put(other, !in);
        }
    }
    put(group, in);
}

void addStage(FightPlan& plan, const std::string& name, const std::string& first, double t) {
    if (plan.stages.empty()) plan.stages.push_back({first, 0, {}, {}});
    // It goes on in the room they are in
    const FightStage now = plan.stages[(std::max)(0, stageOf(plan, t))];
    // Whoever came in for the stage before leaves with it, but for the boss
    const double begins = secondsOf(plan, now.at);
    const auto boss = std::ranges::find_if(plan.enemies, &Enemy::boss);
    for (Enemy& enemy : plan.enemies) {
        const double comes = secondsOf(plan, enemy.from);
        if (enemy.until || comes <= 0 || comes < begins || comes >= t || (enemy.npc == boss->npc && enemy.name == boss->name)) continue;
        enemy.until = Moment{{}, tenth(t)};
        if (enemy.boss && enemy.health.empty()) enemy.health = {{enemy.from, 100}, {*enemy.until, 0}};
    }
    plan.stages.push_back({name, 0, {{}, tenth(t)}, {}, now.room, now.map});
    tidy(plan);
}

std::pair<uint16_t, uint16_t> roomAt(const FightPlan& plan, double t) {
    const int stage = stageOf(plan, t);
    if (stage < 0) return {uint16_t{1}, plan.map};
    const FightStage& now = plan.stages[stage];
    return {now.room, now.map != 0 ? now.map : plan.map};
}

void moveStage(FightPlan& plan, size_t stage, double to) {
    if (stage == 0 || stage >= plan.stages.size()) return;
    const FightPlan was = plan;
    const PlanLookup before(was);
    constexpr double kAlmost = 0.05;
    const double from = before.secondsOf(was.stages[stage].at) - kAlmost;
    to = tenth((std::max)(to, before.secondsOf(was.stages[stage - 1].at) + 1));
    const double by = to - (from + kAlmost);
    if (std::abs(by) < kAlmost) return;
    const auto gone = [&](const Moment& moment) { const double at = before.secondsOf(moment); return at >= to - kAlmost && at < from; };
    Names casts;
    for (const Cast& cast : was.casts) {
        if (gone(cast.at)) casts.push_back(cast.id);
    }
    // People who go somewhere then without a cast to do it for
    std::erase_if(plan.moves, [&](const Move& move) { return move.at.cast.empty() && !onlyJob(was, move.who) && gone(move.at); });
    for (const std::string& cast : casts) removeCast(plan, cast);
    eachMoment(plan, [&](Moment& moment) {
        if (moment.cast.empty() && moment.seconds >= from) moment.seconds = tenth(moment.seconds + by);
    });
    plan.seconds = tenth(plan.seconds + by);
    tidy(plan);
}

void setLength(FightPlan& plan, double seconds) {
    const PlanLookup lookup(plan);
    double least = 1;
    for (const Cast& cast : plan.casts) least = (std::max)(least, lookup.secondsOf(cast.at) + cast.seconds);
    for (const Move& move : plan.moves) least = (std::max)(least, lookup.secondsOf(move.at));
    for (const FightStage& stage : plan.stages) least = (std::max)(least, lookup.secondsOf(stage.at) + 1);
    plan.seconds = tenth(std::clamp(seconds, (std::min)(least, kLongestFight), kLongestFight));
}

void removeStage(FightPlan& plan, size_t stage) {
    if (stage == 0 || stage >= plan.stages.size()) return;
    const Groups groups = std::move(plan.stages[stage].groups);
    plan.stages.erase(plan.stages.begin() + static_cast<std::ptrdiff_t>(stage));
    // A group that was only made there is one from the start now, or its key frames would name nobody
    const Names left = groupsOf(plan);
    for (const auto& [name, people] : groups) {
        if (!std::ranges::contains(left, name)) plan.groups[name] = people;
    }
}

}  // namespace fight_plan
