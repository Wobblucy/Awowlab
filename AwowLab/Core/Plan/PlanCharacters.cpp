#include "Core/Plan/PlanCharacters.h"
#include "Core/Plan/PlanMoments.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace fight_plan {

namespace {

constexpr double kSame = 0.05;           // seconds
constexpr double kNearlySame = 0.15;
constexpr double kBefore = 1;            // seconds somebody is there before they do something
constexpr double kSoon = 5;              // seconds
constexpr double kApart = 4;             // yards
// Around the boss, one after the other
constexpr std::array<Spot, 10> kBeside{{{14, 0}, {-14, 0}, {0, 14}, {0, -14}, {12, -12}, {-12, -12}, {12, 12}, {-12, 12}, {22, 0}, {-22, 0}}};

Enemy* enemyIn(FightPlan& plan, std::string_view id) {
    const auto it = std::ranges::find(plan.enemies, id, &Enemy::id);
    return it == plan.enemies.end() ? nullptr : &*it;
}

Spot freeSpot(const FightPlan& plan, double t) {
    const Enemy* boss = bossAt(plan, t);
    const Spot middle = boss ? boss->at : Spot{};
    for (const Spot& beside : kBeside) {
        const Spot at{tenth(middle.east + beside.east), tenth(middle.north + beside.north)};
        if (std::ranges::none_of(plan.enemies, [&](const Enemy& enemy) {
                return isThereAt(plan, enemy, t) && std::hypot(enemy.at.east - at.east, enemy.at.north - at.north) < kApart;
            })) return at;
    }
    return middle;
}

uint32_t bodyAt(const FightPlan& plan, const Enemy& enemy, double t) {
    uint32_t body = 0;
    for (const EnemyBody& one : enemy.bodies) {
        if (secondsOf(plan, one.from) <= t + kSame) body = one.body;
    }
    return body;
}

}  // namespace

bool isOf(const Enemy& enemy, const Character& who) {
    return enemy.name == who.name && (who.body == 0 || enemy.bodies.empty() || std::ranges::contains(enemy.bodies, who.body, &EnemyBody::body));
}

bool isThereAt(const FightPlan& plan, const Enemy& enemy, double t) {
    return t >= secondsOf(plan, enemy.from) - kSame && (!enemy.until || t < secondsOf(plan, *enemy.until) - kSame);
}

bool isForItsCast(const FightPlan& plan, const Enemy& enemy) {
    const Cast* cast = castCalled(plan, enemy.from.cast);
    return cast && cast->by == enemy.id;
}

const Enemy* bossAt(const FightPlan& plan, double t) {
    const auto first = std::ranges::find_if(plan.enemies, &Enemy::boss);
    if (first == plan.enemies.end()) return nullptr;
    for (const Enemy& enemy : plan.enemies) {
        if (enemy.boss && enemy.npc == first->npc && enemy.name == first->name && isThereAt(plan, enemy, t)) return &enemy;
    }
    return &*first;
}

Names bringIn(FightPlan& plan, const Character& who, const Moment& from, std::optional<Spot> at) {
    const double t = secondsOf(plan, from);
    const Enemy* boss = bossAt(plan, t);
    std::optional<Moment> until;
    if (who.lasts > 0) until = Moment{from.cast, tenth(from.seconds + who.lasts)};
    else if (const auto next = std::ranges::find_if(plan.stages, [&](const FightStage& stage) { return secondsOf(plan, stage.at) > t + kBefore; }); next != plan.stages.end()) until = next->at;
    Names ids;
    for (int i = 0; i < who.count; ++i) {
        Enemy one;
        one.id = newId(plan, "enemy");
        one.name = who.name;
        one.npc = who.theBoss && boss ? boss->npc : 0;
        one.boss = who.theBoss || who.is == Character::Is::Boss;
        one.friendly = who.is == Character::Is::Friend;
        one.at = at && i == 0 ? Spot{tenth(at->east), tenth(at->north)} : freeSpot(plan, t);
        one.from = from;
        one.until = until;
        if (who.body != 0) one.bodies.push_back({.from = from, .body = who.body});
        if (who.dies && !who.theBoss && until && who.is != Character::Is::Friend) one.health = {{from, 100}, {*until, 0}};
        ids.push_back(one.id);
        plan.enemies.push_back(std::move(one));
    }
    if (who.art != 0 && !ids.empty()) {
        const double ends = until ? secondsOf(plan, *until) : plan.seconds;
        plan.marks.push_back({.on = ids, .spell = who.art, .name = who.artName, .at = from, .seconds = tenth((std::max)(1.0, ends - t)), .buff = true, .shows = true});
    }
    return ids;
}

std::string whoDoes(FightPlan& plan, const Character& who, double t, double seconds) {
    if (who.theBoss) {
        const Enemy* boss = bossAt(plan, t);
        if (!boss) return {};
        const std::string id = boss->id;
        if (who.body != 0 && bodyAt(plan, *boss, t) != who.body) looksLike(plan, id, who.body, t);
        return id;
    }
    std::string busy;
    for (const Enemy& enemy : plan.enemies) {
        if (!isOf(enemy, who) || !isThereAt(plan, enemy, t)) continue;
        const bool casts = std::ranges::any_of(plan.casts, [&](const Cast& cast) {
            const double begins = secondsOf(plan, cast.at);
            return cast.by == enemy.id && begins < t + (std::max)(seconds, kSame) && begins + (std::max)(cast.seconds, kSame) > t;
        });
        if (!casts) return enemy.id;
        if (busy.empty()) busy = enemy.id;
    }
    if (!busy.empty()) return busy;
    // Rather one who is about to come than another of the same
    for (const Enemy& enemy : plan.enemies) {
        const double comes = secondsOf(plan, enemy.from);
        if (isOf(enemy, who) && comes > t && comes <= t + kSoon) return enemy.id;
    }
    Character one = who;
    one.count = 1;
    return bringIn(plan, one, {{}, tenth((std::max)(0.0, t - kBefore))}).front();
}

bool canRemove(const FightPlan& plan, const std::string& id) {
    const Enemy* enemy = enemyCalled(plan, id);
    return enemy && (!enemy->boss || std::ranges::count_if(plan.enemies, &Enemy::boss) > 1);
}

void removeEnemy(FightPlan& plan, const std::string& id) {
    if (!canRemove(plan, id)) return;
    Names casts;
    for (const Cast& cast : plan.casts) {
        if (cast.by == id) casts.push_back(cast.id);
    }
    for (const std::string& cast : casts) removeCast(plan, cast);
    forget(plan, {id});
}

Character::Is kindOf(const Enemy& enemy) { return enemy.friendly ? Character::Is::Friend : enemy.boss ? Character::Is::Boss : Character::Is::Enemy; }

void setKind(FightPlan& plan, const std::string& id, Character::Is is) {
    Enemy* enemy = enemyIn(plan, id);
    if (!enemy || (is != Character::Is::Boss && !canRemove(plan, id))) return;
    enemy->boss = is == Character::Is::Boss;
    enemy->friendly = is == Character::Is::Friend;
}

void setComes(FightPlan& plan, const std::string& id, Moment from) {
    Enemy* enemy = enemyIn(plan, id);
    if (!enemy) return;
    const double was = secondsOf(plan, enemy->from);
    enemy->from = std::move(from);
    const double now = secondsOf(plan, enemy->from);
    const bool dies = diesInIt(plan, *enemy);
    if (enemy->until && secondsOf(plan, *enemy->until) < now + kBefore) enemy->until = Moment{enemy->from.cast, tenth(enemy->from.seconds + kBefore)};
    // How they look and how much health they have when they come
    for (EnemyBody& body : enemy->bodies) {
        if (std::abs(secondsOf(plan, body.from) - was) < kSame) body.from = enemy->from;
    }
    for (auto& [at, percent] : enemy->health) {
        if (std::abs(secondsOf(plan, at) - was) < kSame) at = enemy->from;
    }
    if (dies) setDeadBy(plan, id, *enemy->until);
}

void setLeaves(FightPlan& plan, const std::string& id, std::optional<Moment> until) {
    Enemy* enemy = enemyIn(plan, id);
    if (!enemy) return;
    if (until && secondsOf(plan, *until) < secondsOf(plan, enemy->from) + kBefore) until = Moment{enemy->from.cast, tenth(enemy->from.seconds + kBefore)};
    // Whoever only leaves isn't dead
    if (diesInIt(plan, *enemy)) enemy->health.pop_back();
    if (enemy->health.size() == 1 && enemy->health.front().second >= 100) enemy->health.clear();
    enemy->until = std::move(until);
}

bool diesInIt(const FightPlan& plan, const Enemy& enemy) {
    return enemy.until && !enemy.health.empty() && enemy.health.back().second <= 0 && std::abs(secondsOf(plan, enemy.health.back().first) - secondsOf(plan, *enemy.until)) < kNearlySame;
}

void setDeadBy(FightPlan& plan, const std::string& id, Moment until) {
    setLeaves(plan, id, std::move(until));
    Enemy* enemy = enemyIn(plan, id);
    if (!enemy) return;
    const double ends = secondsOf(plan, *enemy->until);
    std::erase_if(enemy->health, [&](const auto& point) { return secondsOf(plan, point.first) > ends - kSame; });
    if (enemy->health.empty()) enemy->health.emplace_back(enemy->from, 100);
    enemy->health.emplace_back(*enemy->until, 0);
}

double healthOn(const std::vector<std::pair<double, double>>& line, double t) {
    if (line.empty()) return 100;
    const auto next = std::ranges::find_if(line, [&](const auto& point) { return point.first >= t; });
    if (next == line.end()) return line.back().second;
    if (next == line.begin()) return line.front().second;
    const auto& [t0, a] = *std::prev(next);
    return a + (next->second - a) * (t - t0) / (next->first - t0);
}

double healthAt(const FightPlan& plan, const Enemy& enemy, double t) {
    std::vector<std::pair<double, double>> line;
    for (const auto& [at, percent] : enemy.health) line.emplace_back(secondsOf(plan, at), percent);
    return healthOn(line, t);
}

std::optional<size_t> healthPointAt(const FightPlan& plan, const Enemy& enemy, double t) {
    for (size_t i = 0; i < enemy.health.size(); ++i) {
        if (std::abs(secondsOf(plan, enemy.health[i].first) - t) < kSame) return i;
    }
    return std::nullopt;
}

void setHealth(FightPlan& plan, const std::string& id, double t, double percent) {
    Enemy* enemy = enemyIn(plan, id);
    if (!enemy) return;
    if (const auto point = healthPointAt(plan, *enemy, t)) {
        enemy->health[*point].second = percent;
        return;
    }
    // It goes down from when they come
    if (enemy->health.empty() && t > secondsOf(plan, enemy->from) + kSame) enemy->health.emplace_back(enemy->from, 100);
    const auto later = std::ranges::find_if(enemy->health, [&](const auto& point) { return secondsOf(plan, point.first) > t; });
    enemy->health.insert(later, {Moment{{}, tenth(t)}, percent});
}

size_t putEffect(FightPlan& plan, const Names& who, uint32_t spell, const std::string& name, double t, double seconds) {
    const bool foes = std::ranges::any_of(who, [&](const std::string& id) { return enemyCalled(plan, id) != nullptr; });
    plan.marks.push_back({.on = who, .spell = spell, .name = name, .at = {{}, tenth(t)}, .seconds = (std::max)(0.1, tenth(seconds)), .buff = foes, .shows = true});
    return plan.marks.size() - 1;
}

std::vector<size_t> effectsOn(const FightPlan& plan, const Names& who, double t) {
    std::vector<size_t> on;
    for (size_t i = 0; i < plan.marks.size(); ++i) {
        const double from = secondsOf(plan, plan.marks[i].at);
        if (t < from - kSame || t > from + plan.marks[i].seconds) continue;
        if (sameNames(plan.marks[i].on, who) || (who.size() == 1 && std::ranges::contains(plan.marks[i].on, who.front()))) on.push_back(i);
    }
    return on;
}

void aimAtEnemy(FightPlan& plan, const std::string& id, const std::string& enemy) {
    const auto cast = std::ranges::find(plan.casts, id, &Cast::id);
    if (cast == plan.casts.end() || !enemyCalled(plan, enemy)) return;
    if (std::erase_if(cast->targets, [&](const Place& target) { return target.unit == enemy; }) > 0) return;
    if (cast->targets.empty() || !enemyCalled(plan, cast->targets.front().unit)) aimAtNobody(plan, id);
    std::ranges::find(plan.casts, id, &Cast::id)->targets.push_back({enemy, {}});
}

void aimAtFloorToo(FightPlan& plan, const std::string& id, Spot spot) {
    const auto cast = std::ranges::find(plan.casts, id, &Cast::id);
    if (cast == plan.casts.end()) return;
    if (cast->targets.empty() || !cast->targets.front().unit.empty()) aimAtFloor(plan, id, spot);
    else cast->targets.push_back({{}, {tenth(spot.east), tenth(spot.north)}});
}

}  // namespace fight_plan
