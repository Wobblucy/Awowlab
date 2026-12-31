#include "Core/Plan/NewPlan.h"
#include "Core/Plan/PlanEdit.h"

#include <algorithm>
#include <array>

namespace fight_plan {

namespace {

// The middles are where tools/arena-maps frames the floor pictures
constexpr std::array kRaidBosses{
    RaidBoss{3540, "Azhemoth", 271466, -5268, 1750},
    RaidBoss{3541, "Keth'rezar, Oblivion's Grasp", 266276, -5889, 1224},
    RaidBoss{3542, "Forgewatcher Eccutus", 266404, -6236, 772},
    RaidBoss{3543, "Vixilath", 266400, -5977, 770},
    RaidBoss{3545, "Gemellus Prime", 266913, -5640, 884},
    RaidBoss{3544, "The Oracle", 271479, -5640, 657},
    RaidBoss{3546, "Echo of Archaedas", 272770, -5641, 771},
    RaidBoss{3547, "Xal'atath", 267731, -5774, 405},
    RaidBoss{3549, "Noctinaxx", 265255, 1192, -1077},
};

// Different classes first, so a raid of any size looks like one
constexpr std::array<uint16_t, 4> kTanks{250, 268, 73, 66};
constexpr std::array<uint16_t, 6> kHealers{65, 264, 256, 1468, 105, 270};
constexpr std::array<uint16_t, 8> kMelee{72, 259, 577, 70, 251, 103, 269, 263};
constexpr std::array<uint16_t, 10> kRanged{62, 254, 258, 262, 266, 102, 1467, 253, 64, 267};

constexpr double kSeconds = 60;

}  // namespace

std::span<const RaidBoss> raidBosses() { return kRaidBosses; }

FightPlan startEmpty(const NewPlan& wanted) {
    FightPlan plan;
    plan.name = wanted.stage.empty() ? wanted.bossName : wanted.bossName + ", " + wanted.stage;
    plan.encounter = wanted.boss.encounter;
    plan.encounterName = wanted.bossName;
    plan.difficulty = wanted.difficulty;
    plan.seconds = kSeconds;
    plan.middleX = wanted.boss.middleX;
    plan.middleY = wanted.boss.middleY;

    Enemy boss;
    boss.id = "boss";
    boss.name = wanted.bossName;
    boss.npc = wanted.boss.npc;
    boss.boss = true;
    boss.at = {0, 4};
    plan.enemies.push_back(std::move(boss));
    if (!wanted.stage.empty()) plan.stages.push_back({wanted.stage, wanted.phase, {}, {}});

    const auto add = [&](Role role, std::span<const uint16_t> specs, int count) {
        for (int i = 0; i < count; ++i) {
            const uint16_t spec = specs[static_cast<size_t>(i) % specs.size()];
            const std::string name = wanted.nameOf ? wanted.nameOf(role, spec, i + 1) : std::to_string(plan.players.size() + 1);
            std::string own = name;
            for (int again = 2; std::ranges::contains(plan.players, own, &Player::name); ++again) own = name + " " + std::to_string(again);
            plan.players.push_back({"p" + std::to_string(plan.players.size() + 1), own, spec});
        }
    };
    add(Role::Tank, kTanks, wanted.tanks);
    add(Role::Healer, kHealers, wanted.healers);
    add(Role::Melee, kMelee, wanted.melee);
    add(Role::Ranged, kRanged, wanted.ranged);

    // The tanks have the boss turned away from the others
    const auto place = [&](const char* who, int count, Shape shape, Spot at, double size) {
        if (count == 0) return;
        Move move;
        move.who = {who};
        move.shape = count > 1 ? shape : Shape::Stack;
        move.to.spot = at;
        move.size = count > 1 ? size : usualSize(Shape::Stack);
        if (move.shape == Shape::Line) move.turn = 90;
        move.number = static_cast<uint32_t>(plan.moves.size()) + 1;
        plan.moves.push_back(std::move(move));
    };
    place("tanks", wanted.tanks, Shape::Line, {0, 12}, (wanted.tanks - 1) * 6.0);
    place("healers", wanted.healers, Shape::Line, {0, -10}, wanted.healers * 5.0);
    place("melee", wanted.melee, Shape::Stack, {0, -4}, 4);
    place("ranged", wanted.ranged, Shape::Spread, {0, -17}, 9);
    plan.between = usualBetween();
    return plan;
}

void addTimeline(FightPlan& plan, const FightPlan& timeline, const std::function<std::string(uint32_t)>& nameOf) {
    constexpr double kAlmost = 0.05;
    const PlanLookup lookup(timeline);
    const double phase = plan.stages.empty() ? 0 : plan.stages.front().phase;
    auto first = std::ranges::find(timeline.stages, phase, &FightStage::phase);
    if (first == timeline.stages.end()) first = timeline.stages.begin();
    const double from = first == timeline.stages.end() ? 0 : lookup.secondsOf(first->at);
    const auto later = [&](Moment moment) {
        if (moment.cast.empty()) moment.seconds = tenth((std::max)(0.0, moment.seconds - from));
        return moment;
    };
    plan.seconds = tenth(timeline.seconds - from);
    plan.map = timeline.map;
    if (!timeline.stages.empty()) {
        plan.stages.assign(first, timeline.stages.end());
        for (FightStage& stage : plan.stages) stage.at = later(stage.at);
    }
    Names casts;
    for (Cast cast : timeline.casts) {
        if (lookup.secondsOf(cast.at) < from - kAlmost) continue;
        cast.at = later(cast.at);
        if (std::string name = nameOf ? nameOf(cast.spell) : std::string(); !name.empty()) cast.name = std::move(name);
        casts.push_back(cast.id);
        plan.casts.push_back(std::move(cast));
    }
    for (Enemy enemy : timeline.enemies) {
        if (enemyCalled(plan, enemy.id) || (!enemy.from.cast.empty() && !std::ranges::contains(casts, enemy.from.cast))) continue;
        if (enemy.until && enemy.until->cast.empty() && enemy.until->seconds <= from) continue;
        enemy.from = later(enemy.from);
        if (enemy.until) enemy.until = later(*enemy.until);
        plan.enemies.push_back(std::move(enemy));
    }
    for (const Job& job : timeline.jobs) {
        if (!std::ranges::contains(casts, job.cast)) continue;
        plan.jobs.push_back(job);
        const auto who = timeline.assigned.find(job.id);
        if (who != timeline.assigned.end() && std::ranges::all_of(who->second, [&](const std::string& id) { return id == "everyone" || enemyCalled(plan, id); })) plan.assigned[job.id] = who->second;
    }
    // Whom the game picks is shown with somebody of this raid
    for (size_t i = 0; i < plan.jobs.size(); ++i) {
        if (!plan.jobs[i].whoever.empty()) showWithAnother(plan, plan.jobs[i].id);
    }
}

}  // namespace fight_plan
