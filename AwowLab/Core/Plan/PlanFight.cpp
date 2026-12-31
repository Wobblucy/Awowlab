#include "Core/Plan/PlanFight.h"
#include "AnnotationManager/include/AutoAnnotationTriggerManager.h"
#include "Core/Plan/PlanCharacters.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <numbers>
#include <unordered_map>

namespace fight_plan {

namespace {

constexpr double kStep = 0.1;                    // seconds
constexpr int kStepsStill = 10;                  // somebody who stands still is written down this often
constexpr double kPlayerHealth = 1'000'000;
constexpr double kEnemyHealth = 100'000'000;
constexpr const char* kUnseen = "0xa18";         // the flags of somebody the replay doesn't draw
constexpr uint32_t kFloorNpc = 990040;           // no such creature in the game, so nothing is drawn for it
constexpr double kShownRadius = 8;               // yards, for a note whose plan gives none
constexpr Spot kStart{0, -20};                   // where players the plan hasn't placed yet wait

// Of FightPlan::between
constexpr double kMovedOn = 3;                   // yards the boss goes before whoever was put somewhere comes along
constexpr double kInReach = 20;                  // yards from the boss, within which somebody placed at the start is in the fight
constexpr double kWaits = 5;                     // seconds until they are needed again that nobody goes back for
constexpr double kNearEnough = 2;                // yards from their place at the boss
constexpr double kStacked = 3;                   // yards, how far out they stand there
constexpr double kPace = 7;                      // yards a second
constexpr double kAmong = 8;                     // yards: a boss this close to the ranged isn't turned
constexpr double kTurns = 0.45;                  // radians: it isn't turned for less either

int32_t msOf(double seconds) {
    return static_cast<int32_t>(std::lround(seconds * 1000));
}

double distance(Spot a, Spot b) {
    return std::hypot(a.east - b.east, a.north - b.north);
}

// Who comes first: one of them at 1, one at 0, the others in between
std::vector<double> earliness(const std::vector<std::string>& who, uint32_t number) {
    std::vector<double> early(who.size(), 0);
    if (who.size() < 2) return early;
    for (size_t k = 0; k < who.size(); ++k) early[k] = chanceOf(who[k] + "/" + std::to_string(number));
    const auto [least, most] = std::ranges::minmax(early);
    for (double& e : early) e = most > least ? (e - least) / (most - least) : 0;
    return early;
}

// A move as one unit has it
struct Order {
    double at;
    double until;
    const Move* move;
    Spot offset;                                 // its place in the formation
    double due = 0;                              // the key frame's own moment
    double arrives = 0;                          // when they stand there, if any key frame says "there by"
    double lands() const { return at + (std::max)(kStep, until - at); }   // of a knock
    mutable bool begun = false;                  // in the walk that is written down: they set off for it,
    mutable bool done = false;                   // and got there or gave up
    bool waits = false;                          // they stay there when it is over: they are needed again soon
    bool jumps = false;                          // it is in the next room, as that begins: nobody walks there
    mutable int left = -1;                       // the step at which the boss had left the place it had then

    Told told() const { return {.from = at, .until = until, .ends = move->until.has_value(), .back = move->back, .due = due}; }
};

struct Body {
    std::string_view guid;
    std::string_view name;
    UnitFlags flags;
    ActorType type = ActorType::Creature;
    double health = 0;
    double from = 0;
    double until = 0;
    std::vector<std::pair<double, double>> away;  // from a death to its battle res
    std::vector<Order> orders;                    // by when they start
    struct Landing {                              // of a knock, from where they stood when it hit them
        const Move* knock;
        int step;
        Spot at;
        double speed;
    };
    std::vector<Landing> landings;
    struct Drift {                                // of a spot on the floor
        Spot from, to;
        double begins, ends;
    };
    std::optional<Drift> drift;
    Spot at;
    double facing = 0;                            // radians, clockwise from north
    Spot written;
    double writtenFacing = 0;
    int still = 0;                                // steps since it was written down
    bool wasThere = false;
    bool arrived = false;                         // at the last step, where its order sends it
    const Order* doing = nullptr;                 // the one it had then
    const Between* between = nullptr;             // what they do when no key frame counts,
    Spot own;                                     // their own way from where that is,
    bool rests = false;                           // and whether they did at the last step

    bool thereAt(double t) const {
        if (t < from || t >= until) return false;
        return std::ranges::none_of(away, [&](const auto& gap) { return t >= gap.first && t < gap.second; });
    }

    const Order* orderAt(double t) const {
        return countsAt(orders, t, [](const Order& order) { return order.told(); });
    }
};

class Stage {
public:
    explicit Stage(const FightPlan& plan) : plan_(plan), lookup_(plan) {
        out_.names = std::make_unique<std::deque<std::string>>();
        out_.data = std::make_unique<ExtractedData>();
    }

    PlannedFight act() {
        addPeople();
        addBetween();
        addDeaths();
        addOrders();
        aimAtOpenJobs();
        startOver();
        addCasts();
        addMarks();
        rehearse();
        walk();
        addHealth();
        sortByTime();
        out_.notes = AutoAnnotationTriggerManager::serializeTriggersToJson(notes_, nullptr, plan_.encounterName);
        return std::move(out_);
    }

private:
    ExtractedData& data() { return *out_.data; }

    std::string_view keep(std::string text) { return out_.names->emplace_back(std::move(text)); }

    std::string creatureGuid(uint32_t npc) {
        char text[64];
        std::snprintf(text, sizeof(text), "Creature-0-1-1-1-%u-%010X", npc, ++creatures_);
        return text;
    }

    Body& addBody(std::string guid, const std::string& name, std::string_view flags, ActorType type, double health) {
        Body body;
        body.guid = keep(std::move(guid));
        body.name = keep(name);
        body.flags = UnitFlags::parse(flags);
        body.type = type;
        body.health = health;
        body.until = plan_.seconds + 1;
        data().guidToNameMap[std::string(body.guid)] = name;
        return bodies_.emplace_back(std::move(body));
    }

    Body& bodyOf(const std::string& id) { return bodies_[byId_.at(id)]; }

    void addPeople() {
        for (const Enemy& e : plan_.enemies) {
            byId_[e.id] = bodies_.size();
            // An enemy of no kind the game knows is a coloured dot. One with art on it looks like that.
            const bool isArt = e.npc == 0 && e.bodies.empty() && std::ranges::any_of(plan_.marks, [&](const Mark& m) { return m.shows && std::ranges::contains(m.on, e.id); });
            Body& body = addBody(creatureGuid(e.npc), e.name, isArt ? kUnseen : e.friendly ? "0xa28" : "0x10a48", ActorType::Creature, kEnemyHealth);
            body.at = e.at;
            body.facing = std::numbers::pi;
            body.from = secondsOf(e.from);
            if (e.until) body.until = secondsOf(*e.until);
            if (!e.friendly) data().hostileGuids.emplace(body.guid);
            for (const EnemyBody& one : e.bodies) out_.bodies[std::string(body.guid)].push_back({msOf(secondsOf(one.from)), one.body, static_cast<float>(one.size)});
            if (e.boss && e.npc != 0) data().bossNpcIds.insert(e.npc);
            out_.guids[e.id] = body.guid;
        }
        for (size_t i = 0; i < plan_.players.size(); ++i) {
            const Player& p = plan_.players[i];
            byId_[p.id] = bodies_.size();
            char guid[32];
            std::snprintf(guid, sizeof(guid), "Player-1-%08X", static_cast<unsigned>(i + 1));
            Body& body = addBody(guid, p.name, i == 0 ? "0x511" : "0x514", ActorType::Player, kPlayerHealth);
            const Spot place = placeIn({.shape = Shape::Spread, .size = 10}, i, plan_.players.size());
            body.at = {kStart.east + place.east, kStart.north + place.north};
            out_.guids[p.id] = body.guid;
            CombatantInfoEvent info;
            info.player_guid = guid;
            info.spec_id = p.spec;
            data().combatantInfoEvents.push_back(std::move(info));
        }
        const auto goTo = [&](double t, uint16_t room, uint16_t id) {
            MapChangeEvent map{};
            map.timestamp_ms = msOf(t);
            map.map_id = id != 0 ? id : plan_.map;
            map.map_name = plan_.encounterName;
            map.room = room;
            data().mapChangeEvents.push_back(std::move(map));
        };
        const bool rooms = std::ranges::any_of(plan_.stages, [](const FightStage& stage) { return stage.room != 1 || stage.map != 0; });
        if (!rooms && plan_.map != 0) goTo(0, 0, 0);
        if (rooms && secondsOf(plan_.stages.front().at) > 0) goTo(0, 1, 0);
        for (size_t i = 0; rooms && i < plan_.stages.size(); ++i) goTo(secondsOf(plan_.stages[i].at), plan_.stages[i].room, plan_.stages[i].map);
    }

    double secondsOf(const Moment& moment) const { return lookup_.secondsOf(moment); }

    using Frame = std::pair<double, const Move*>;

    // By the key frames' own moments, so what somebody does before one is known when it is their turn
    void addOrders() {
        std::vector<Frame> moves;
        for (const Move& move : plan_.moves) moves.emplace_back(secondsOf(move.at), &move);
        std::ranges::stable_sort(moves, {}, &Frame::first);
        const bool planned = !plan_.between.empty() || std::ranges::any_of(plan_.moves, &Move::thereBy);
        for (const Body& body : bodies_) starts_.push_back({body.at, body.facing});
        for (const auto& [due, move] : moves) {
            giveOut(*move, due, planned);
            for (const Job* job : lookup_.jobsOf(move->who, due)) frames_[job].emplace_back(due, move);
        }
        for (const auto& [id, index] : byId_) {
            std::vector<Told>& told = out_.told[id];
            for (const Order& order : bodies_[index].orders) {
                told.push_back(order.told());
                told.back().move = static_cast<size_t>(order.move - plan_.moves.data());
            }
        }
    }

    // After everybody walked unseen
    void startOver() {
        forget(0);
        for (size_t i = 0; i < starts_.size(); ++i) bodies_[i].facing = starts_[i].facing;
    }

    // A cast at a job nobody has goes to where the plan wants that one when it lands: the last key frame for the job up
    // to then, or else its first. Jobs without any wait in a row beside the caster.
    void aimAtOpenJobs() {
        for (const Cast& c : plan_.casts) {
            const double at = secondsOf(c.at), lands = at + c.seconds;
            aimBetween(c, at, lands);
            if (c.goesOut() && !c.turns.empty()) {
                for (const Place& target : c.targets) {
                    if (target.unit.empty()) continue;
                    for (const std::string& id : lookup_.membersOf({target.unit}, at)) lineSpots_[{&c, byId_.at(id)}] = whereAt(bodyOf(id), lands);
                }
            }
            for (const Place& target : c.targets) {
                const Job* job = lookup_.jobCalled(target.unit);
                if (!job || !lookup_.membersOf({target.unit}, at).empty()) continue;
                const auto before = std::ranges::count_if(plan_.jobs.data(), job, [&](const Job& j) { return j.cast == job->cast; });
                Place place{c.by, {10 + 5.0 * static_cast<double>(before), -10}};
                if (const auto frames = frames_.find(job); frames != frames_.end()) {
                    const auto later = std::ranges::upper_bound(frames->second, lands, {}, &Frame::first);
                    place = (later == frames->second.begin() ? later : std::prev(later))->second->to;
                }
                const Spot from = place.unit.empty() ? Spot{} : whereAt(bodyOf(place.unit), lands);
                openSpots_[&target] = {from.east + place.spot.east + target.spot.east, from.north + place.spot.north + target.spot.north};
            }
        }
    }

    // One that goes in the middle of its targets, as they stand when the last of them has to be there
    void aimBetween(const Cast& c, double at, double lands) {
        if (c.goes != Cast::Goes::Middle) return;
        for (const Place& target : c.targets) {
            const auto frames = frames_.find(lookup_.jobCalled(target.unit));
            if (frames != frames_.end() && !frames->second.empty()) lands = (std::max)(lands, frames->second.back().first);
        }
        Spot sum;
        size_t count = 0;
        for (const Place& target : c.targets) {
            const auto add = [&](Spot spot) {
                sum = {sum.east + spot.east, sum.north + spot.north};
                ++count;
            };
            if (target.unit.empty()) add(target.spot);
            else for (const std::string& id : lookup_.membersOf({target.unit}, at)) add(whereAt(bodyOf(id), lands));
        }
        if (count > 0) between_[&c] = {sum.east / static_cast<double>(count), sum.north / static_cast<double>(count)};
    }

    // Whether the fight goes to another room at that moment
    bool entersRoom(double t) const {
        for (size_t i = 1; i < plan_.stages.size(); ++i) {
            const FightStage &before = plan_.stages[i - 1], &now = plan_.stages[i];
            if (std::abs(secondsOf(now.at) - t) < kStep && (now.room != before.room || now.map != before.map)) return true;
        }
        return false;
    }

    void giveOut(const Move& move, double due, bool planned) {
        const std::vector<std::string> who = lookup_.membersOf(move.who, due);
        const std::vector<double> early = earliness(who, move.number);
        // Whoever has a key frame at the very start is already there, all of them
        const bool atStart = due <= kStep / 2;
        const bool jumps = !atStart && move.thrown <= 0 && entersRoom(due);
        const double spread = atStart || jumps ? 0 : move.spread;
        double first = plan_.seconds;
        std::vector<Order> orders;
        stayUntil(who, due);
        for (size_t k = 0; k < who.size(); ++k) {
            Order order{due, plan_.seconds + 1, &move, placeIn(move, k, who.size()), due, due};
            if (move.thrown > 0) {
                order.until = move.until ? secondsOf(*move.until) : due + kFlies;
                order.arrives = order.lands();
                orders.push_back(order);
                first = (std::min)(first, due);
                continue;
            }
            if (move.until) order.until = secondsOf(*move.until) + move.spread * early[k];
            if (!move.thereBy) order.at = due + spread * early[k];
            else if (atStart) order.at = 0;
            order.jumps = jumps;
            if (planned && !atStart && !jumps) {
                const Body& body = bodyOf(who[k]);
                if (move.thereBy) order.at = leaves(body, order, due - spread * early[k]);
                order.arrives = order.at + walkFrom(body, order, order.at);
            }
            first = (std::min)(first, order.at);
            orders.push_back(order);
        }
        for (size_t k = 0; k < who.size(); ++k) addOrder(bodyOf(who[k]).orders, orders[k]);
        forget(stepAt(first));
    }

    // Whoever hasn't set off for the one before by then, or is still on the way, turns to this one
    static void addOrder(std::vector<Order>& orders, const Order& next) {
        bool sorted = true;
        // A knock ends whatever kept somebody where they were
        for (Order& before : orders) {
            if (next.move->thrown > 0 && before.at <= next.at) before.until = (std::min)(before.until, next.at);
        }
        for (Order& before : orders) {
            if (before.move->until.has_value() != next.move->until.has_value()) continue;
            before.arrives = (std::min)(before.arrives, next.at);
            if (before.at <= next.at) continue;
            before.at = next.at;
            sorted = false;
        }
        if (!sorted) std::ranges::stable_sort(orders, {}, &Order::at);
        const auto placed = orders.insert(std::ranges::upper_bound(orders, next.at, {}, &Order::at), next);
        for (auto later = std::next(placed); later != orders.end() && next.move->thrown <= 0; ++later) {
            if (later->move->thrown > 0) placed->until = (std::min)(placed->until, later->at);
        }
    }

    // Whoever is done with something shortly before this doesn't go back to the boss in between
    void stayUntil(const std::vector<std::string>& who, double due) {
        double from = due;
        for (const std::string& id : who) {
            Body& body = bodyOf(id);
            if (!body.between) continue;
            for (Order& before : body.orders) {
                if (!before.move->until || before.waits || before.until > due || due - before.until >= kWaits) continue;
                before.waits = true;
                from = (std::min)(from, before.until);
            }
        }
        if (from < due) forget(stepAt(from));
    }

    static int stepAt(double t) { return static_cast<int>(std::floor(t / kStep + 1e-6)); }

    // Everybody walks unseen, with the key frames given out so far, up to this step
    void walkTo(int step) {
        for (int i = static_cast<int>(been_.size()); i <= (std::min)(step, steps()); ++i) {
            this->step(i);
            std::vector<Spot>& now = been_.emplace_back();
            for (const Body& body : bodies_) now.push_back(body.at);
        }
    }

    // From this step on somebody has something else to do
    void forget(int step) {
        if (static_cast<size_t>(step) >= been_.size()) return;
        been_.resize(step);
        for (Body& body : bodies_) {
            std::erase_if(body.landings, [&](const Body::Landing& one) { return one.step >= step; });
            for (const Order& order : body.orders) {
                if (order.left >= step) order.left = -1;
            }
        }
        for (size_t i = 0; i < starts_.size(); ++i) bodies_[i].at = been_.empty() ? starts_[i].at : been_.back()[i];
    }

    Spot whereAt(const Body& body, double t) {
        const size_t index = &body - bodies_.data();
        const int before = std::clamp(static_cast<int>(std::floor(t / kStep + 1e-4)), 0, steps());
        const int after = (std::min)(before + 1, steps());
        walkTo(after);
        const double part = std::clamp(t / kStep - before, 0.0, 1.0);
        const Spot a = been_[before][index], b = been_[after][index];
        return {a.east + (b.east - a.east) * part, a.north + (b.north - a.north) * part};
    }

    // Seconds to where the order sends them, from where they are at `t`
    double walkFrom(const Body& body, const Order& order, double t) {
        const Spot at = whereAt(body, t);
        Spot goal = order.move->to.spot;
        if (const std::string& unit = order.move->to.unit; !unit.empty()) {
            const Body& other = bodyOf(unit);
            if (&other == &body) return 0;
            // Units walk one after the other, so whoever comes later in the plan is a step behind
            const double then = order.move->thereBy ? order.due : t;
            const Spot there = whereAt(other, (std::round(then / kStep) - (&other > &body)) * kStep);
            goal = {goal.east + there.east, goal.north + there.north};
        }
        goal = {goal.east + order.offset.east, goal.north + order.offset.north};
        return distance(at, goal) / order.move->speed;
    }

    // The last moment they can leave to be there by `due`, but not before they are done with what they had to do earlier
    double leaves(const Body& body, const Order& order, double due) {
        double free = 0;
        for (const Order& before : body.orders) {
            if (before.due >= order.due - kStep / 2) continue;
            const bool holds = before.move->until && !order.move->until;
            free = (std::max)(free, holds ? before.until : before.arrives);
        }
        if (free >= order.due) return order.due;
        due = (std::max)(due, free);
        int step = stepAt(due);
        while (step * kStep >= free - 1e-6 && step * kStep + walkFrom(body, order, step * kStep) > due + kStep / 2) --step;
        if (step * kStep < free - 1e-6) step = static_cast<int>(std::floor(free / kStep + 0.5));
        // Whoever stands somewhere at the start is seen there before they go, or they would begin at the other end
        const bool stood = std::ranges::any_of(body.orders, [](const Order& before) { return before.due <= kStep / 2; });
        return (std::max)(step, stood ? 1 : 0) * kStep;
    }

    void addDeaths() {
        const auto die = [&](const Body& body, double at) {
            DeathEvent death;
            death.actor_guid = body.guid;
            death.actor_name = body.name;
            death.actor_type = body.type;
            death.timestamp_ms = msOf(at);
            data().deathEvents.push_back(std::move(death));
        };
        for (const Death& d : plan_.deaths) {
            Body& body = bodyOf(d.who);
            const double at = secondsOf(d.at);
            const double back = d.back ? secondsOf(*d.back) : plan_.seconds + 1;
            body.away.emplace_back(at, back);
            die(body, at);
            if (d.back) {
                ResurrectEvent res;
                res.actor_guid = body.guid;
                res.actor_name = body.name;
                res.timestamp_ms = msOf(back);
                data().resurrectEvents.push_back(std::move(res));
            }
        }
        for (const Enemy& e : plan_.enemies) {
            if (e.until && !e.friendly) die(bodyOf(e.id), secondsOf(*e.until));
        }
    }

    // One rule for each thing that is drawn; the longest and widest of its uses counts
    void show(uint32_t spell, TriggerTiming timing, TriggerAnchor anchor, double seconds, double lead, double radius,
              EffectHalf half = EffectHalf::Any, const std::string& name = {}) {
        const auto same = std::ranges::find_if(notes_, [&](const AutoAnnotationTrigger& n) {
            return n.spell_id == spell && n.timing == timing && n.anchor == anchor && n.effectHalf == half;
        });
        AutoAnnotationTrigger& note = same != notes_.end() ? *same : notes_.emplace_back();
        const bool first = note.id == 0;
        note.id = first ? notes_.size() : note.id;
        note.spell_id = spell;
        note.timing = timing;
        note.anchor = anchor;
        note.drawAs = NoteDrawAs::Effect;
        note.effectHalf = half;
        note.effectName = name;
        note.leadTimeMs = (std::max)(first ? 0 : note.leadTimeMs, msOf(lead));
        note.durationMs = (std::max)(first ? 0 : note.durationMs, msOf(seconds));
        note.dimensions[0] = (std::max)(first ? 0.0f : note.dimensions[0], static_cast<float>(radius > 0 ? radius : kShownRadius));
    }

    void nameSpell(uint32_t spell, const std::string& name) {
        if (!name.empty()) data().spellNameMap.try_emplace(spell, name);
    }

    // A spot on the floor is somebody nobody can see, for the effect to stand on
    size_t floorAt(Spot spot, double from, double until) {
        Body& floor = addBody(creatureGuid(kFloorNpc), "Floor", kUnseen, ActorType::Creature, 1);
        floor.at = spot;
        floor.from = from;
        floor.until = until;
        return bodies_.size() - 1;
    }

    // Somebody a cast is aimed at, and the job that is for, if any
    struct Aimed {
        size_t body = 0;
        const Job* job = nullptr;
    };

    std::vector<Aimed> targetsOf(const Cast& c, double at) {
        constexpr double kCarried = 20;      // a debuff may be on it for longer than the cast shows
        const double from = (std::max)(at - 1, 0.0), until = at + c.seconds + c.shows + kCarried;
        std::vector<Aimed> targets;
        for (const Place& target : c.targets) {
            const Job* job = lookup_.jobCalled(target.unit);
            const auto open = openSpots_.find(&target);
            if (open != openSpots_.end() || target.unit.empty()) {
                const Spot spot = open != openSpots_.end() ? open->second : target.spot;
                targets.push_back({floorAt(spot, from, until), job});
            } else {
                for (const std::string& id : lookup_.membersOf({target.unit}, at)) targets.push_back({byId_.at(id), job});
            }
        }
        return targets;
    }

    // Lines that go their own way, not away from the caster: each lands on a spot that looks along it
    std::vector<Aimed> alongLines(const Cast& c, const std::vector<Aimed>& people, double at) {
        std::vector<Aimed> lines;
        for (size_t i = 0; i < people.size(); ++i) {
            const auto stood = lineSpots_.find({&c, people[i].body});
            const Spot spot = stood != lineSpots_.end() ? stood->second : bodies_[people[i].body].at;
            for (size_t ray = 0; ray < (std::max<size_t>)(c.rays, 1); ++ray) {
                const size_t floor = floorAt(spot, (std::max)(at - 1, 0.0), at + c.seconds + c.shows);
                bodies_[floor].facing = turnOf(c, i, ray);
                lines.push_back({floor, people[i].job});
            }
        }
        return lines;
    }

    void addCasts() {
        for (const Cast& c : plan_.casts) {
            const double at = secondsOf(c.at);
            const size_t caster = byId_.at(c.by);
            SpellCastEvent event;
            event.actor_guid = bodies_[caster].guid;
            event.spell_id = c.spell;
            event.start_timestamp_ms = msOf(at);
            event.end_timestamp_ms = msOf(at + c.seconds);
            // Casts of one spell share a note, which lasts as long as the longest of them
            event.gone_ms = msOf(at + c.seconds + (isKicked(plan_, c) ? 0 : c.shows));
            // At several people it is as many casts at once: the replay draws one on each target, and one cast bar
            const std::vector<Aimed> people = targetsOf(c, at);
            const auto middle = between_.find(&c);
            std::vector<Aimed> targets = middle == between_.end() ? people : std::vector<Aimed>{{floorAt(middle->second, (std::max)(at - 1, 0.0), at + c.seconds + c.shows), nullptr}};
            const bool turned = c.goesOut() && !c.turns.empty() && !c.atCaster() && !c.drifts;
            if (turned) targets = alongLines(c, targets, at);
            for (const auto& [target, job] : targets) {
                event.target_guid = bodies_[target].guid;
                data().spellCastEvents.push_back(event);
                looks_.push_back({caster, target, at, at + (std::max)(c.seconds + (c.atCaster() ? c.shows : 0), 1.0),
                                  at + c.seconds, c.atCaster(), {}});
            }
            if (targets.empty()) data().spellCastEvents.push_back(std::move(event));
            // Its lines go their own way, so it looks along the first of them while they are there
            if (targets.empty() && c.rays > 0 && !c.turns.empty()) looks_.push_back({caster, caster, at, at + c.seconds + c.shows, at + c.seconds, false, {}, &c});
            nameSpell(c.spell, c.name);
            const bool kicked = isKicked(plan_, c);
            if (kicked) addKick(c, caster, at + c.seconds);
            // The debuff is on them however the cast is drawn
            const bool carried = !kicked && carry(c, people, at);
            if (c.shows <= 0 || (kicked && c.seconds <= 0)) continue;
            // An instant has no start in a log
            show(c.spell, c.seconds > 0 ? TriggerTiming::OnCastStart : TriggerTiming::OnCastSuccess, TriggerAnchor::CasterFacing,
                 c.seconds + (kicked ? 0 : c.shows), 0, c.radius, c.atCaster() ? EffectHalf::Alone : EffectHalf::Boss, c.name);
            // A cast's art stays where it lands. One that moves is worn by the spot it moves with, as a debuff is.
            if (!kicked && c.drifts && !people.empty() && c.targets.front().unit.empty()) {
                Body& floor = bodies_[people.front().body];
                const double lands = at + c.seconds;
                floor.drift = Body::Drift{floor.at, *c.drifts, lands, lands + c.shows};
                wear(floor, bodies_[caster].guid, c.spell, c.name, lands, (std::min)(lands + c.shows, plan_.seconds));
                show(c.spell, TriggerTiming::DuringDebuff, TriggerAnchor::SourceToTarget, c.shows, 0, c.radius, EffectHalf::Landing, c.name);
            }
            if (!kicked && !c.atCaster() && (!carried || middle != between_.end()) && !c.drifts) {
                show(c.spell, TriggerTiming::OnCastSuccess, turned ? TriggerAnchor::TargetFacing : TriggerAnchor::SourceToTarget, c.seconds + c.shows, c.seconds, c.radius, EffectHalf::Landing, c.name);
            }
        }
    }

    void wear(const Body& body, std::string_view by, uint32_t spell, const std::string& name, double from, double until, bool buff = false) {
        AuraEvent aura;
        aura.target_guid = body.guid;
        aura.source_guid = by;
        aura.spell_id = spell;
        aura.spell_name = name;
        aura.aura_type = buff ? AuraType::BUFF : AuraType::DEBUFF;
        aura.stacks = 1;
        aura.event_type = AuraEventType::Applied;
        aura.timestamp_ms = msOf(from);
        data().auraEvents.push_back(aura);
        aura.event_type = AuraEventType::Removed;
        aura.timestamp_ms = msOf(until);
        data().auraEvents.push_back(std::move(aura));
    }

    // By whoever is first in line for it
    void addKick(const Cast& c, size_t caster, double at) {
        for (const Job& job : plan_.jobs) {
            if (job.does != Does::Kick || job.cast != c.id) continue;
            const std::vector<std::string> who = lookup_.membersOf({job.id}, at);
            if (who.empty()) continue;
            const Body& by = bodyOf(who.front());
            DispelInterruptEvent event;
            event.source_guid = by.guid;
            event.source_name = by.name;
            event.target_guid = bodies_[caster].guid;
            event.target_name = bodies_[caster].name;
            event.timestamp_ms = msOf(at);
            event.extra_spell_id = c.spell;
            event.extra_spell_name = c.name;
            event.event_type = DispelInterruptEvent::EventType::Interrupt;
            data().dispelInterruptEvents.push_back(std::move(event));
            return;
        }
    }

    // A debuff known by its spell is on whoever has it until it goes off, which is when they have to be there. False when
    // the cast brings none.
    bool carry(const Cast& c, const std::vector<Aimed>& people, double at) {
        constexpr double kUsual = 4;
        const double ends = at + c.seconds;
        bool any = false;
        for (const auto& [target, job] : people) {
            if (!job || (job->does != Does::Debuff && job->does != Does::Linked) || job->debuff == 0) continue;
            double until = ends + c.shows;
            for (const Move& move : plan_.moves) {
                if (std::ranges::contains(move.who, job->id)) until = secondsOf(move.at);
            }
            until = std::clamp(until, at, plan_.seconds);
            const double from = (std::max)(at, job->lasts > 0 ? until - job->lasts : until > ends + 1 ? ends : until - kUsual);
            if (until - from < 0.1) continue;
            wear(bodies_[target], bodyOf(c.by).guid, job->debuff, c.name, from, until);
            nameSpell(job->debuff, c.name);
            show(job->debuff, TriggerTiming::DuringDebuff, TriggerAnchor::SourceToTarget, until - from, 0, c.radius, EffectHalf::Landing, c.name);
            any = true;
        }
        return any;
    }

    void addMarks() {
        const auto boss = std::ranges::find_if(plan_.enemies, &Enemy::boss);
        for (const Mark& m : plan_.marks) {
            const double at = secondsOf(m.at);
            const std::string by = !m.by.empty() ? m.by : boss != plan_.enemies.end() ? boss->id : std::string();
            for (const std::string& id : lookup_.membersOf(m.on, at)) {
                const Body& body = bodyOf(id);
                wear(body, by.empty() ? std::string_view() : bodyOf(by).guid, m.spell, m.name, at, (std::min)({at + m.seconds, plan_.seconds, body.until}), m.buff);
            }
            nameSpell(m.spell, m.name);
            if (m.shows) {
                show(m.spell, m.buff ? TriggerTiming::DuringBuff : TriggerTiming::DuringDebuff, TriggerAnchor::Target,
                     m.seconds, 0, m.radius);
            }
        }
    }

    Spot goalOf(const Body& body, const Order& order) const {
        const Place& to = order.move->to;
        Spot middle = to.spot;
        if (!to.unit.empty()) {
            const Body& other = bodies_[byId_.at(to.unit)];
            if (&other == &body) return body.at;     // everyone on the tank: the tank stays
            middle = {other.at.east + to.spot.east, other.at.north + to.spot.north};
        }
        return {middle.east + order.offset.east, middle.north + order.offset.north};
    }

    const Body::Landing& landingOf(Body& body, const Order& order, int step) {
        const auto known = std::ranges::find(body.landings, order.move, &Body::Landing::knock);
        if (known != body.landings.end()) return *known;
        const Move& knock = *order.move;
        Spot from = knock.to.spot;
        if (!knock.to.unit.empty()) {
            const Spot unit = bodies_[byId_.at(knock.to.unit)].at;
            from = {from.east + unit.east, from.north + unit.north};
        }
        // Whoever stands in the very middle goes somewhere of their own
        const double way = distance(from, body.at) > 0.1 ? towards(from, body.at) : static_cast<double>(&body - bodies_.data()) * 2.399963;
        const Spot to{body.at.east + knock.thrown * std::sin(way), body.at.north + knock.thrown * std::cos(way)};
        return body.landings.emplace_back(&knock, step, to, knock.thrown / (order.lands() - order.at));
    }

    static double towards(Spot from, Spot to) { return std::atan2(to.east - from.east, to.north - from.north); }

    void turn(Body& body, size_t index, double t) {
        if (body.type == ActorType::Player) {
            // Everyone faces the first enemy that is there
            for (size_t i = 0; i < plan_.enemies.size(); ++i) {
                if (!plan_.enemies[i].friendly && bodies_[i].thereAt(t) && distance(body.at, bodies_[i].at) > 0.5) {
                    body.facing = towards(body.at, bodies_[i].at);
                    return;
                }
            }
            return;
        }
        if (index >= plan_.enemies.size()) return;
        for (const Look& look : looks_) {
            if (look.by != index || t < look.from || t >= look.until) continue;
            if (look.along) {
                const double over = std::clamp((t - look.lands) / (std::max)(look.until - look.lands, 0.1), 0.0, 1.0);
                body.facing = turnOf(*look.along, 0, 0) + look.along->spins * over * std::numbers::pi / 180;
                return;
            }
            const Spot at = look.aims ? look.aim : bodies_[look.at].at;
            if (distance(body.at, at) > 0.5) body.facing = towards(body.at, at);
            return;
        }
        // Otherwise an enemy looks at the nearest tank
        const Body* nearest = nullptr;
        for (const size_t tank : tanks_) {
            const Body& other = bodies_[tank];
            if (other.thereAt(t) && (!nearest || distance(body.at, other.at) < distance(body.at, nearest->at))) nearest = &other;
        }
        if (nearest && distance(body.at, nearest->at) > 0.5) body.facing = towards(body.at, nearest->at);
    }

    void write(Body& body, double t) {
        ActorEvent event;
        event.source_guid = body.guid;
        event.source_actor = body.name;
        event.actor_type = body.type;
        event.flags = body.flags;
        event.timestamp_ms = msOf(t);
        // The game's x runs north and its y west; facing counts from north towards west
        event.x_loc = static_cast<float>(plan_.middleX + body.at.north);
        event.y_loc = static_cast<float>(plan_.middleY - body.at.east);
        event.map_id = plan_.map;
        constexpr double kRound = 2 * std::numbers::pi;
        const double facing = std::fmod(std::fmod(-body.facing, kRound) + kRound, kRound);
        event.facing_radians = static_cast<uint16_t>(facing * 10000);
        data().actorEvents.push_back(event);
        body.written = body.at;
        body.writtenFacing = body.facing;
        body.still = 0;
    }

    // ---- Between key frames ----

    void addBetween() {
        if (plan_.between.empty()) return;
        const size_t enemies = plan_.enemies.size();
        std::map<const Between*, std::vector<size_t>> alike;   // those who stand together share their formation
        std::vector<size_t> ranged, others;
        for (const std::string_view role : {"tanks", "healers", "melee", "ranged"}) {
            const auto what = plan_.between.find(role);
            const Between* mine = what == plan_.between.end() ? nullptr : &what->second;
            const Between* first = mine;
            for (const auto& [other, one] : plan_.between) {
                if (mine && one == *mine) {
                    first = &one;
                    break;
                }
            }
            for (const std::string& id : lookup_.membersOf({std::string(role)}, 0)) {
                const size_t index = byId_.at(id);
                bodies_[index].between = mine;
                if (mine) alike[first].push_back(index);
                if (role == "tanks") holders_.push_back(index);
                else (role != "melee" && (!mine || mine->is == Between::Is::Loose) ? ranged : others).push_back(index);
            }
        }
        for (const auto& [what, people] : alike) {
            const Move formation{.shape = Shape::Spread, .size = what->is == Between::Is::Loose ? what->yards / 3 : kStacked};
            for (size_t k = 0; k < people.size(); ++k) bodies_[people[k]].own = placeIn(formation, k, people.size());
        }
        far_ = ranged.empty() ? others : ranged;
        fronts_.assign(enemies, {});
        walks_.assign(bodies_.size(), {});
    }

    bool isBoss(size_t index, double t) const { return plan_.enemies[index].boss && !plan_.enemies[index].friendly && bodies_[index].thereAt(t); }

    std::optional<size_t> nearestBoss(Spot at, double t) const {
        std::optional<size_t> nearest;
        for (size_t i = 0; i < plan_.enemies.size(); ++i) {
            if (isBoss(i, t) && (!nearest || distance(at, bodies_[i].at) < distance(at, bodies_[*nearest].at))) nearest = i;
        }
        return nearest;
    }

    std::optional<size_t> followedBy(const Body& body, double t) const {
        if (!body.between->with.empty()) {
            const size_t enemy = byId_.at(body.between->with);
            if (bodies_[enemy].thereAt(t)) return enemy;
        }
        return nearestBoss(body.at, t);
    }

    // Whether no key frame has them anywhere, with this boss there. The same whenever it is asked for a step, for
    // everybody walks more than once.
    bool isFree(const Body& body, const Order* order, size_t boss, int step) const {
        if (!order) return true;
        const Move& move = *order->move;
        const double t = timeOf(step);
        if (move.thrown > 0) return t >= order->lands();
        if (move.until) return t >= order->until && !order->waits;
        if (!move.to.unit.empty()) return false;
        const int there = stepAt((std::max)({order->at, order->arrives, order->due}));
        if (step <= there) return false;
        if (order->left >= 0) return true;
        const Between::Is is = body.between ? body.between->is : Between::Is::Loose;
        // Where somebody waits for the pull isn't where they fight
        const bool waited = there == 0 && is != Between::Is::Loose && distance(goalOf(body, *order), trails_[boss][0]) > kInReach;
        if (!waited && bodies_[boss].from <= timeOf(there) && distance(trails_[boss][there], bodies_[boss].at) <= kMovedOn) return false;
        order->left = step;
        return true;
    }

    // Once the enemies have made this step: where they are, and which way each boss is turned, radians clockwise from north
    void turnBosses(int step) {
        trails_.resize(plan_.enemies.size());
        for (size_t i = 0; i < plan_.enemies.size(); ++i) {
            trails_[i].resize(step);
            fronts_[i].resize(step);
            trails_[i].push_back(bodies_[i].at);
            const std::optional<double> before = step > 0 ? std::optional(fronts_[i].back()) : std::nullopt;
            const bool followed = bodies_[i].thereAt(timeOf(step)) && std::ranges::contains(plan_.between, plan_.enemies[i].id, [](const auto& one) { return one.second.with; });
            fronts_[i].push_back(followed || isBoss(i, timeOf(step)) ? frontOf(i, step, before) : before.value_or(0));
        }
    }

    double frontOf(size_t boss, int step, std::optional<double> before) const {
        const double t = timeOf(step);
        const Spot at = bodies_[boss].at;
        // A tank somebody put there has it turned that way
        for (const size_t index : holders_) {
            const Body& tank = bodies_[index];
            if (!tank.thereAt(t)) continue;
            const Order* order = tank.orderAt(t);
            if (tank.between ? !order || order->move->until || order->move->thrown > 0 || isFree(tank, order, boss, step) : false) continue;
            const Spot spot = order && !order->move->until && order->move->thrown <= 0 ? goalOf(tank, *order) : tank.at;
            if (const double away = distance(at, spot); away > 0.5 && (!tank.between || away <= kInReach)) return towards(at, spot);
        }
        // Where most of them stand: those who run out with something don't turn the boss, unless everybody does
        std::vector<double> easts, norths;
        for (const bool all : {false, true}) {
            for (const size_t index : far_) {
                const Body& one = bodies_[index];
                if (!one.thereAt(t)) continue;
                if (const Order* order = all ? nullptr : one.orderAt(t); order && order->move->until) continue;
                easts.push_back(one.at.east);
                norths.push_back(one.at.north);
            }
            if (easts.size() * 3 >= far_.size()) break;
            easts.clear(), norths.clear();
        }
        const auto median = [](std::vector<double>& of) {
            if (of.empty()) return 0.0;
            const auto half = of.begin() + static_cast<std::ptrdiff_t>(of.size() / 2);
            std::ranges::nth_element(of, half);
            return of.size() % 2 ? *half : (*half + *std::max_element(of.begin(), half)) / 2;
        };
        const Spot middle{median(easts), median(norths)};
        if (easts.empty() || distance(middle, at) < (before ? kAmong : 0.5)) return before.value_or(0);
        const double away = towards(middle, at);
        return before && std::abs(std::remainder(away - *before, 2 * std::numbers::pi)) < kTurns ? *before : away;
    }

    Spot restOf(const Body& body, size_t boss, bool atOnce, bool walking) const {
        const Between& what = *body.between;
        const Spot at = bodies_[boss].at;
        const double front = fronts_[boss].back();
        const auto beside = [&](double yards) { return Spot{at.east + yards * std::sin(front) + body.own.east, at.north + yards * std::cos(front) + body.own.north}; };
        // No farther than to within so many yards of it
        const auto upTo = [&](Spot goal, double within) {
            const double way = distance(body.at, goal);
            if (atOnce) return goal;
            if (way <= within) return body.at;
            return Spot{std::lerp(body.at.east, goal.east, 1 - within / way), std::lerp(body.at.north, goal.north, 1 - within / way)};
        };
        if (what.is == Between::Is::Front) return upTo(beside(what.yards), kNearEnough);
        if (what.is == Between::Is::Behind) return upTo(beside(-what.yards), kNearEnough);
        const double way = distance(body.at, at);
        if (atOnce || way < what.yards / 3) return beside(-what.yards * 2 / 3);
        if (way <= what.yards && !walking) return body.at;
        // Each up to a middle of their own near the boss, so they don't bunch up, and well into reach once they go at all
        return upTo({at.east + body.own.east, at.north + body.own.north}, what.yards * 2 / 3);
    }

    // Whether that is what they do now
    bool rest(Body& body, const Order* order, int step) {
        body.rests = false;
        if (!body.between) return false;
        std::vector<bool>& walks = walks_[&body - bodies_.data()];
        walks.resize(step, false);
        walks.push_back(false);
        if (step == 0 && order) return false;
        const auto boss = followedBy(body, timeOf(step));
        if (!boss || !isFree(body, order, *boss, step)) return false;
        body.rests = true;
        body.arrived = true;
        const Spot goal = restOf(body, *boss, step == 0, step > 0 && walks[step - 1]);
        const double left = distance(body.at, goal), stride = kPace * kStep;
        walks.back() = left > 0.01;
        if (left > 0.2) body.facing = towards(body.at, goal);
        const double part = step == 0 || left <= stride ? 1 : stride / left;
        body.at = {std::lerp(body.at.east, goal.east, part), std::lerp(body.at.north, goal.north, part)};
        return true;
    }

    int steps() const { return static_cast<int>(std::ceil(plan_.seconds / kStep)); }
    double timeOf(int step) const { return (std::min)(step * kStep, plan_.seconds); }

    void step(int i) {
        const double t = timeOf(i);
        for (size_t index = 0; index < bodies_.size(); ++index) {
            Body& body = bodies_[index];
            if (index == plan_.enemies.size() && !plan_.between.empty()) turnBosses(i);
            if (!body.thereAt(t)) continue;
            if (const auto& drift = body.drift) {
                const double part = std::clamp((t - drift->begins) / (std::max)(0.1, drift->ends - drift->begins), 0.0, 1.0);
                body.at = {std::lerp(drift->from.east, drift->to.east, part), std::lerp(drift->from.north, drift->to.north, part)};
            }
            const Order* order = body.orderAt(t);
            if (rest(body, order, i) || !order) continue;
            const Body::Landing* landing = order->move->thrown > 0 ? &landingOf(body, *order, i) : nullptr;
            const Spot goal = landing ? landing->at : goalOf(body, *order);
            const double left = distance(body.at, goal), stride = (landing ? landing->speed : order->move->speed) * kStep;
            // Whoever has an order from the very start is already there
            if (i == 0 || left <= stride || (order->jumps && t < order->at + 1.5 * kStep)) {
                if (i != 0 && left > 0.2 && !landing) body.facing = towards(body.at, goal);
                body.at = goal;
                body.arrived = true;
            } else {
                body.arrived = false;
                body.facing = landing ? towards(goal, body.at) : towards(body.at, goal);   // knocked over backwards
                body.at.east += (goal.east - body.at.east) * stride / left;
                body.at.north += (goal.north - body.at.north) * stride / left;
            }
        }
    }

    // The replay takes a beam's direction once, as its cast starts. So everybody walks through the fight unseen first,
    // for the caster to know where its target will be when it lands.
    void rehearse() {
        if (std::ranges::none_of(looks_, &Look::aims)) return;
        const std::vector<Body> places = bodies_;
        for (int i = 0; i <= steps(); ++i) {
            step(i);
            for (Look& look : looks_) {
                if (i == 0 || timeOf(i) <= look.lands + kStep / 2) look.aim = bodies_[look.at].at;
            }
        }
        bodies_ = places;
    }

    // When they set off for a key frame and got there, the first time they had it. Whoever is still on the way when the
    // plan is over is as late as whoever has to go on to the next
    void time(Body& body, double t, bool over) {
        const Order* order = body.orderAt(t);
        const bool began = order && !order->begun;
        const auto walkOf = [&](const Order& o) -> Walk& { return out_.walks[o.move - plan_.moves.data()]; };
        const auto done = [&](const Order& o) {
            o.done = true;
            if (!o.move->thereBy || t <= o.due + 1.5 * kStep) return;
            walkOf(o).late = true;
            ++walkOf(o).latecomers;
        };
        if (body.doing != order) {
            if (body.doing && !body.doing->done) done(*body.doing);
            body.doing = order;
            if (began) {
                order->begun = true;
                walkOf(*order).leaves = (std::min)(walkOf(*order).leaves, order->at);
            }
        }
        if (!order || order->done) return;
        // Away for something else, or dead, when it was due: they come when that is over, which isn't late
        if (began && t > (std::max)(order->due, order->at) + 1.5 * kStep) {
            order->done = true;
            return;
        }
        Walk& walk = walkOf(*order);
        walk.there = (std::max)(walk.there, began && body.arrived ? order->at : t);
        if (body.arrived || over) done(*order);
    }

    void walk() {
        for (const std::string& id : lookup_.membersOf({"tanks"}, 0)) tanks_.push_back(byId_.at(id));
        for (const Move& move : plan_.moves) {
            const double at = secondsOf(move.at);
            out_.walks.push_back({at, move.thereBy ? 0 : at});
        }
        const int steps = this->steps();
        for (int i = 0; i <= steps; ++i) {
            const double t = timeOf(i);
            step(i);
            for (size_t k = 0; k < bodies_.size(); ++k) {
                Body& body = bodies_[k];
                if (!body.thereAt(t)) {
                    body.wasThere = false;
                    continue;
                }
                time(body, t, i == steps);
                if (body.between) noteRest(k, t, i == steps);
                const bool walked = distance(body.at, body.written) > 0.02;
                if (!walked || !body.wasThere || body.type != ActorType::Player) turn(body, k, t);
                const bool turned = std::abs(std::remainder(body.facing - body.writtenFacing, 2 * std::numbers::pi)) > 0.05;
                // Just before setting off too, or the replay would have them drift there since they were last written down
                if (walked && body.wasThere && body.still > 0) {
                    Body before = body;
                    before.at = body.written;
                    before.facing = body.writtenFacing;
                    write(before, t - kStep);
                }
                if (!body.wasThere || walked || turned || ++body.still >= kStepsStill || i == steps) write(body, t);
                body.wasThere = true;
            }
        }
        for (Walk& walk : out_.walks) walk.there = (std::max)(walk.there, walk.leaves);
        // Nobody walks when they are thrown: what matters is the moment it hits them
        for (size_t i = 0; i < plan_.moves.size(); ++i) {
            if (plan_.moves[i].thrown <= 0) continue;
            const double hits = secondsOf(plan_.moves[i].at);
            out_.walks[i] = {.leaves = hits, .there = hits};
        }
    }

    void noteRest(size_t body, double t, bool over) {
        auto& rests = out_.rests[plan_.players[body - plan_.enemies.size()].id];
        const bool resting = !rests.empty() && rests.back().second < 0;
        // One of the ranged who is still where a key frame left them stands there for it
        const bool stayed = bodies_[body].between->is == Between::Is::Loose && distance(bodies_[body].at, bodies_[body].written) <= 0.02;
        if (bodies_[body].rests && !resting && !stayed) rests.emplace_back(t, -1.0);
        if (!bodies_[body].rests && resting) rests.back().second = t;
        if (over && !rests.empty() && rests.back().second < 0) rests.back().second = plan_.seconds + 1;
    }

    void addHealth() {
        const auto say = [&](const Body& body, double t, double share) {
            ResourceEvent event;
            event.actor_guid = body.guid;
            event.actor_type = body.type;
            event.flags = body.flags;
            event.timestamp_ms = msOf(t);
            event.max_health = static_cast<uint64_t>(body.health);
            event.current_health = static_cast<uint64_t>(std::lround(body.health * share));
            data().resourceEvents.push_back(std::move(event));
        };
        for (const Player& p : plan_.players) {
            const Body& body = bodyOf(p.id);
            say(body, 0, 1);
            for (const auto& [gone, back] : body.away) {
                say(body, gone, 0);
                if (back <= plan_.seconds) say(body, back, 1);
            }
        }
        for (const Enemy& e : plan_.enemies) {
            const Body& body = bodyOf(e.id);
            if (e.health.empty()) {
                say(body, body.from, 1);
                continue;
            }
            std::vector<std::pair<double, double>> line;
            for (const auto& [at, percent] : e.health) line.emplace_back(secondsOf(at), percent);
            const double end = (std::min)(body.until, plan_.seconds);
            for (double t = body.from; t <= end; t += 1) {
                say(body, t, healthOn(line, t) / 100);
            }
        }
    }

    void sortByTime() {
        const auto sort = [](auto& events) {
            std::ranges::stable_sort(events, {}, [](const auto& e) { return e.timestamp_ms; });
        };
        sort(data().actorEvents);
        sort(data().auraEvents);
        sort(data().resourceEvents);
        sort(data().deathEvents);
        sort(data().dispelInterruptEvents);
        sort(data().resurrectEvents);
        std::ranges::stable_sort(data().spellCastEvents, {}, &SpellCastEvent::end_timestamp_ms);
    }

    struct Start {
        Spot at;
        double facing;
    };

    struct Look {
        size_t by;
        size_t at;
        double from;
        double until;
        double lands;
        bool aims;                               // at where the target will be, `aim`, not at the target
        Spot aim;
        const Cast* along = nullptr;             // of its lines
    };

    const FightPlan& plan_;
    const PlanLookup lookup_;
    PlannedFight out_;
    std::vector<Body> bodies_;                   // the plan's enemies in its order, then players, then spots on the floor
    std::unordered_map<std::string, size_t> byId_;
    std::vector<size_t> tanks_;
    std::vector<Look> looks_;
    std::vector<size_t> holders_, far_;          // tanks, and those a boss is turned away from
    std::vector<std::vector<Spot>> trails_;      // where each enemy was, by step,
    std::vector<std::vector<double>> fronts_;    // and which way a boss was turned
    std::vector<std::vector<bool>> walks_;       // whether each player went after the boss
    std::vector<Start> starts_;
    std::vector<std::vector<Spot>> been_;        // where everybody is at each step, while key frames are given out
    std::unordered_map<const Job*, std::vector<Frame>> frames_;   // the key frames for each job, by time
    std::unordered_map<const Place*, Spot> openSpots_;   // of targets that are a job nobody has
    std::map<std::pair<const Cast*, size_t>, Spot> lineSpots_;   // where somebody a line goes through is when it lands
    std::unordered_map<const Cast*, Spot> between_;      // where one in the middle of its targets goes
    std::vector<AutoAnnotationTrigger> notes_;
    unsigned creatures_ = 0;
};

}  // namespace

PlannedFight playPlan(const FightPlan& plan) {
    return Stage(plan).act();
}

Spot placeIn(const Move& move, size_t k, size_t n) {
    if (n < 2) return {};
    if (k < move.places.size()) return move.places[k];
    const double turn = move.turn * std::numbers::pi / 180;
    switch (move.shape) {
        case Shape::Stack:
        case Shape::Spread: {
            // Evenly over a disc, as sunflower seeds sit
            const double angle = static_cast<double>(k) * 2.399963;
            const double out = move.size * std::sqrt((static_cast<double>(k) + 0.5) / static_cast<double>(n));
            return {out * std::sin(angle), out * std::cos(angle)};
        }
        case Shape::Line: {
            const double along = (static_cast<double>(k) / static_cast<double>(n - 1) - 0.5) * move.size;
            return {along * std::sin(turn), along * std::cos(turn)};
        }
        case Shape::Ring: {
            const double angle = turn + 2 * std::numbers::pi * static_cast<double>(k) / static_cast<double>(n);
            return {move.size * std::sin(angle), move.size * std::cos(angle)};
        }
    }
    return {};
}

double chanceOf(std::string_view text) {
    uint32_t hash = 2166136261;
    for (const char c : text) hash = (hash ^ static_cast<uint8_t>(c)) * 16777619;
    hash = (hash ^ (hash >> 15)) * 0x2c1b3c6d;
    hash ^= hash >> 12;
    return hash / 4294967296.0;
}

}  // namespace fight_plan
