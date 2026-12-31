// The example that comes with the app was written by a script. Here it is made again from an empty plan with what the
// planner's menus do and nothing else: whatever they can't do shows up as a difference.
#include <catch2/catch_test_macros.hpp>
#include "Core/Plan/NewPlan.h"
#include "Core/Plan/PlanAreas.h"
#include "Core/Plan/PlanCharacters.h"
#include "Core/Plan/PlanDuties.h"
#include "Core/Plan/PlanEdit.h"
#include "Core/Plan/PlanFight.h"
#include "Core/Plan/PlanFile.h"
#include "Core/Plan/PlanSpells.h"
#include "Core/SpellNameDatabase.h"
#include "Planner/BossBook.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <set>

using namespace fight_plan;
using planner::BossBook;

namespace {

BossBook bookOf(uint32_t encounter) {
    SpellNameDatabase::instance().setDataDirectory(SPELL_NAMES_DIR);
    static spell_facts::Store facts;
    static const bool read = facts.load(std::string(HASTE_BUFFS_DIR) + "/enemy_spell_facts.json");
    REQUIRE(read);
    return BossBook::read(HASTE_BUFFS_DIR, encounter, 16, facts);
}

const BossBook::Entry& entryOf(const BossBook& book, const std::string& name) {
    for (const BossBook::Stage& stage : book.stages) {
        for (const BossBook::Entry& entry : stage.entries) {
            if (entry.ability.name == name) return entry;
        }
    }
    FAIL("no ability is called " << name);
    std::abort();
}

FightPlan emptyPlan(uint32_t encounter) {
    NewPlan wanted;
    wanted.boss = *std::ranges::find(raidBosses(), encounter, &RaidBoss::encounter);
    wanted.bossName = wanted.boss.name;
    wanted.difficulty = 16;
    wanted.tanks = 2, wanted.healers = 4, wanted.melee = 6, wanted.ranged = 8;
    return startEmpty(wanted);
}

std::vector<const Enemy*> called(const FightPlan& plan, const std::string& name) {
    std::vector<const Enemy*> all;
    for (const Enemy& enemy : plan.enemies) {
        if (enemy.name == name) all.push_back(&enemy);
    }
    return all;
}

}  // namespace

TEST_CASE("a spell that summons somebody brings them into the plan", "[fight-plan][characters]") {
    const BossBook book = bookOf(3547);
    FightPlan plan = emptyPlan(3547);
    plan.seconds = 300;
    addStage(plan, "Stage Two", "Stage One", 100);
    addStage(plan, "Intermission", "Stage One", 180);

    const std::string memory = addCast(plan, entryOf(book, "Memory of the Beguiled").ability, 110);
    REQUIRE(called(plan, "Queen Ansurek").size() == 1);
    const std::string ansurek = called(plan, "Queen Ansurek").front()->id;
    const auto her = [&] { return enemyCalled(plan, ansurek); };
    CHECK(her()->boss);
    CHECK_FALSE(her()->friendly);
    CHECK(her()->from.cast == memory);
    REQUIRE(her()->bodies.size() == 1);
    CHECK(her()->bodies.front().body == 147741);
    // Dead by the end of the stage, in a straight line
    REQUIRE(her()->until);
    CHECK(secondsOf(plan, *her()->until) == 180);
    CHECK(diesInIt(plan, *her()));
    const double comes = secondsOf(plan, her()->from);
    CHECK(std::abs(healthAt(plan, *her(), (comes + 180) / 2) - 50) < 0.01);

    // Her spells are hers, and she isn't brought twice
    const std::string webs = addCast(plan, entryOf(book, "Web Blades").ability, 130);
    CHECK(castCalled(plan, webs)->by == ansurek);
    addCast(plan, entryOf(book, "Memory of the Beguiled").ability, 140);
    CHECK(called(plan, "Queen Ansurek").size() == 1);

    // A spell a moment before somebody comes is theirs when they are there, and brings no other
    const std::string devoured = addCast(plan, entryOf(book, "Memory of the Devoured").ability, 112);
    const std::string stars = addCast(plan, entryOf(book, "Extinguish the Stars").ability, 114.5);
    REQUIRE(called(plan, "Dimensius").size() == 1);
    const Enemy* him = called(plan, "Dimensius").front();
    CHECK(him->from.cast == devoured);
    CHECK(castCalled(plan, stars)->by == him->id);
    CHECK(secondsOf(plan, castCalled(plan, stars)->at) == secondsOf(plan, him->from));

    // Alleria's memory is one of the old bosses, and the real one is a friend
    addCast(plan, entryOf(book, "Memory of the Unbridled").ability, 145);
    addCast(plan, entryOf(book, "One True Arrow").ability, 170);
    const auto both = called(plan, "Alleria Windrunner");
    REQUIRE(both.size() == 2);
    CHECK(both[0]->boss != both[1]->boss);
    CHECK(both[0]->friendly != both[1]->friendly);

    // Nobody summons Arator: he is there for what he does, stays for the stage and doesn't die
    const std::string hammer = addCast(plan, entryOf(book, "Twilight Execution").ability, 200);
    const Enemy* arator = enemyCalled(plan, castCalled(plan, hammer)->by);
    REQUIRE(arator);
    CHECK(arator->name == "Arator");
    CHECK(arator->friendly);
    CHECK(arator->health.empty());
    CHECK(secondsOf(plan, arator->from) == 199);

    // Two eyes, that share what the eyes do, drawn as the effect they are
    addCast(plan, entryOf(book, "Eyes of Midnight").ability, 5);
    const auto eyes = called(plan, "Eye of Midnight");
    REQUIRE(eyes.size() == 2);
    REQUIRE(plan.marks.size() == 1);
    CHECK(plan.marks.front().on == Names{eyes[0]->id, eyes[1]->id});
    const std::string first = addCast(plan, entryOf(book, "Obliterate").ability, 20), second = addCast(plan, entryOf(book, "Obliterate").ability, 20);
    CHECK(castCalled(plan, first)->by != castCalled(plan, second)->by);
    CHECK(called(plan, "Eye of Midnight").size() == 2);

    // Four copies tell the truth or don't, and are gone with it
    const std::string lie = addCast(plan, entryOf(book, "False Promises").ability, 30);
    CHECK(called(plan, "Projection of Xal'atath").size() == 4);
    std::set<std::string> by;
    for (int i = 0; i < 4; ++i) by.insert(castCalled(plan, addCast(plan, entryOf(book, "Entrap").ability, 33))->by);
    CHECK(by.size() == 4);
    CHECK(called(plan, "Projection of Xal'atath").size() == 4);

    // She looks another way in stage three
    addStage(plan, "Stage Three", "Stage One", 250);
    // Those who helped until then leave with the stage before it, and she stays
    REQUIRE(enemyCalled(plan, castCalled(plan, hammer)->by)->until);
    CHECK(secondsOf(plan, *enemyCalled(plan, castCalled(plan, hammer)->by)->until) == 250);
    CHECK_FALSE(plan.enemies.front().until);
    addCast(plan, entryOf(book, "Armageddon").ability, 255);
    REQUIRE(plan.enemies.front().bodies.size() == 1);
    CHECK(plan.enemies.front().bodies.front().body == 146537);

    // It can be moved, and she comes along; without it she goes, but not while she has something else to do
    moveCast(plan, memory, {{}, 115});
    CHECK(std::abs(secondsOf(plan, her()->from) - comes - 5) < 0.01);
    removeCast(plan, memory);
    CHECK(her());
    CHECK(canRemove(plan, ansurek));
    removeEnemy(plan, ansurek);
    CHECK_FALSE(her());
    CHECK_FALSE(castCalled(plan, webs));
    CHECK(std::ranges::any_of(plan.enemies, &Enemy::boss));
    (void)lie;
    tidy(plan);
    CHECK(readPlan(writePlan(plan)).has_value());
}

TEST_CASE("somebody is dead by the time that is said", "[fight-plan][characters]") {
    FightPlan plan = emptyPlan(3547);
    plan.seconds = 200;
    const std::string id = bringIn(plan, {.name = "Arator"}, {{}, 20}, Spot{3, 4}).front();
    const auto one = [&] { return enemyCalled(plan, id); };
    CHECK(one()->at == Spot{3, 4});
    CHECK_FALSE(one()->until);
    setDeadBy(plan, id, {{}, 120});
    CHECK(healthAt(plan, *one(), 20) == 100);
    CHECK(std::abs(healthAt(plan, *one(), 70) - 50) < 0.01);
    CHECK(healthAt(plan, *one(), 120) == 0);
    setComes(plan, id, {{}, 60});
    CHECK(std::abs(healthAt(plan, *one(), 90) - 50) < 0.01);
    setDeadBy(plan, id, {{}, 100});
    CHECK(std::abs(healthAt(plan, *one(), 80) - 50) < 0.01);
    setLeaves(plan, id, Moment{{}, 90});
    CHECK_FALSE(diesInIt(plan, *one()));
    CHECK(healthAt(plan, *one(), 89) == 100);
    setLeaves(plan, id, std::nullopt);
    CHECK_FALSE(one()->until);
    setKind(plan, id, Character::Is::Friend);
    CHECK(one()->friendly);
    // There is always a boss
    setKind(plan, "boss", Character::Is::Friend);
    CHECK(enemyCalled(plan, "boss")->boss);
    CHECK_FALSE(canRemove(plan, "boss"));
    // The boss is pushed
    setHealth(plan, "boss", 100, 60);
    CHECK(std::abs(healthAt(plan, *enemyCalled(plan, "boss"), 50) - 80) < 0.01);
    CHECK(readPlan(writePlan(plan)).has_value());
}

TEST_CASE("the summons of every boss are of the season's own", "[fight-plan][characters]") {
    const bool list = std::getenv("AWL_LIST_BOOK") != nullptr;
    for (const RaidBoss& boss : raidBosses()) {
        const BossBook book = bookOf(boss.encounter);
        INFO("encounter " << boss.encounter);
        for (const BossBook::Stage& stage : book.stages) {
            for (const BossBook::Entry& entry : stage.entries) {
                const auto& by = entry.ability.by;
                if (by) CHECK_FALSE(by->name.empty());
                if (list && (by || !entry.ability.brings.empty())) {
                    std::cout << boss.encounter << " " << stage.name << " | " << entry.ability.name << " by " << (by ? by->name + " " + std::to_string(by->body) : "-");
                    for (const Character& one : entry.ability.brings) std::cout << " brings " << one.count << " " << one.name << " " << one.body << " kind " << static_cast<int>(one.is);
                    std::cout << "\n";
                }
                FightPlan plan = emptyPlan(boss.encounter);
                const std::string id = addCast(plan, entry.ability, 20);
                CHECK(enemyCalled(plan, castCalled(plan, id)->by));
                CHECK(readPlan(writePlan(plan)).has_value());
            }
        }
    }
}

// Every step here is one that a menu, a field or a click on the map does; see PlanView's lines
TEST_CASE("the example can be built with the planner's own menus", "[fight-plan][characters][rebuild]") {
    std::ifstream file(std::string(HASTE_BUFFS_DIR) + "/example_plans/xalatath-mythic.awplan", std::ios::binary);
    const auto read = readPlan(std::string(std::istreambuf_iterator<char>(file), {}));
    REQUIRE(read.has_value());
    // They are there before the casts here, so what comes with a cast comes at its time
    FightPlan was = *read;
    for (Enemy& enemy : was.enemies) {
        const auto timed = [&](Moment& moment) { moment = freeMoment(*read, moment); };
        timed(enemy.from);
        if (enemy.until) timed(*enemy.until);
        for (EnemyBody& body : enemy.bodies) timed(body.from);
        for (auto& [at, percent] : enemy.health) timed(at);
    }
    const BossBook book = bookOf(3547);
    FightPlan plan = emptyPlan(3547);
    plan.moves.clear();
    plan.seconds = was.seconds;
    plan.between = was.between;
    int clicks = 0;
    std::map<std::string, std::string> now;      // the example's ids, and the ones here
    const auto moment = [&](const Moment& at) {
        Moment m = at;
        if (const auto it = now.find(at.cast); it != now.end()) m.cast = it->second;
        return m;
    };
    const auto names = [&](Names who) {
        for (std::string& name : who) {
            if (const auto it = now.find(name); it != now.end()) name = it->second;
        }
        return who;
    };

    // The raid: a name, then who swaps with whom
    REQUIRE(plan.players.size() == was.players.size());
    for (size_t i = 0; i < was.players.size(); ++i) {
        now[was.players[i].id] = plan.players[i].id;
        plan.players[i].name = was.players[i].name;
        plan.players[i].spec = was.players[i].spec;
    }
    // New stage from here on, its name and its room
    for (size_t i = 0; i < was.stages.size(); ++i) {
        if (i > 0) addStage(plan, was.stages[i].name, was.stages[0].name, secondsOf(was, was.stages[i].at));
    }
    for (size_t i = 0; i < was.stages.size(); ++i) {
        const double at = secondsOf(was, was.stages[i].at);
        const auto stage = std::ranges::find_if(plan.stages, [&](const FightStage& one) { return std::abs(secondsOf(plan, one.at) - at) < 0.05; });
        REQUIRE(stage != plan.stages.end());
        stage->name = was.stages[i].name;
        stage->room = was.stages[i].room;
        stage->phase = was.stages[i].phase;
        clicks += 5;
    }
    // The groups at the pull, then those a stage changes
    for (const auto& [name, people] : was.groups) setGroup(plan, name, names(people), 0);
    for (size_t i = 0; i < was.stages.size(); ++i) {
        for (const auto& [name, people] : was.stages[i].groups) setGroup(plan, name, names(people), secondsOf(was, was.stages[i].at));
    }

    // Whoever the boss's data knows comes from the list, or with what they cast. Then when they come and go.
    const auto characterFor = [&](const Enemy& enemy) {
        for (const Character& one : book.characters) {
            if (one.name == enemy.name && (enemy.bodies.empty() || one.body == 0 || one.body == enemy.bodies.front().body)) return one;
        }
        for (const Character& one : book.characters) {
            if (!enemy.bodies.empty() && one.body == enemy.bodies.front().body) return one;
        }
        return Character{.name = enemy.name};
    };
    for (size_t i = 0; i < was.enemies.size(); ++i) {
        const Enemy& enemy = was.enemies[i];
        std::string id = plan.enemies.front().id;
        if (i > 0) {
            Character one = characterFor(enemy);
            one.lasts = 0, one.count = 1;
            one.art = 0;                     // put on both at once below
            id = bringIn(plan, one, enemy.from, enemy.at).front();
        }
        now[enemy.id] = id;
        standAt(plan, id, enemy.at);
        std::ranges::find(plan.enemies, id, &Enemy::id)->name = enemy.name;
        setKind(plan, id, kindOf(enemy));
        setComes(plan, id, enemy.from);
        if (diesInIt(was, enemy)) setDeadBy(plan, id, *enemy.until);
        else setLeaves(plan, id, enemy.until);
        if (enemy.npc != 0) {
            for (const auto& [at, percent] : enemy.health) setHealth(plan, id, secondsOf(was, at), percent);
        }
        for (const EnemyBody& body : enemy.bodies) looksLike(plan, id, body.body, secondsOf(was, body.from));
        clicks += 8;
    }

    // The casts, each from the list of what the boss and the others do
    std::set<std::string> missing;
    size_t just = 0;
    for (const Cast& cast : was.casts) {
        const BossBook::Entry* entry = book.entryFor(cast.spell, cast.name);
        // One that somebody gave a name of their own: the pencil beside it
        if (!entry) entry = book.entryFor(0, cast.name.substr(0, cast.name.find(',')));
        if (!entry) {
            missing.insert(cast.name);
            continue;
        }
        BossAbility ability = entry->ability;
        ability.by.reset(), ability.brings.clear(), ability.needs = Needs::Nobody, ability.forEveryone = false, ability.onTheSpot = false;
        const std::string id = addCast(plan, ability, secondsOf(was, cast.at));
        now[cast.id] = id;
        aimAtNobody(plan, id);           // it comes as the last one was set up
        castBy(plan, id, now.at(cast.by));
        setCastSeconds(plan, id, cast.seconds);
        Cast& made = *std::ranges::find(plan.casts, id, &Cast::id);
        made.shows = cast.shows;
        made.name = cast.name;
        // "in a line across, 6 yards wide, 40 long, turns by, hits whoever is in it except"
        made.radius = cast.radius, made.goes = cast.goes, made.hits = cast.hits, made.drifts = cast.drifts;
        made.width = cast.width, made.arc = cast.arc, made.length = cast.length;
        made.turns = cast.turns, made.rays = cast.rays, made.spins = cast.spins, made.crowd = cast.crowd;
        clicks += 4;
        for (const Place& target : cast.targets) {
            const Job* job = jobCalled(was, target.unit);
            if (job) continue;               // aimed at when the job is added
            if (target.unit.empty()) aimAtFloorToo(plan, id, target.spot);
            else if (enemyCalled(was, target.unit)) aimAtEnemy(plan, id, now.at(target.unit));
            else {
                addJob(plan, id, {}, {now.at(target.unit)});     // "add a job", for somebody in particular
                ++just;
            }
            ++clicks;
        }
    }
    CHECK(missing.empty());
    for (const std::string& name : missing) UNSCOPED_INFO(name);

    // Whom they need: "add a job", who does it, and what is said about it
    for (const Job& job : was.jobs) {
        const Cast& its = *castCalled(was, job.cast);
        const Cast aimed = *castCalled(plan, now.at(job.cast));
        const std::string id = addSlot(plan, aimed.id, job.does);
        // It goes somewhere else, and they only have to be there
        if (atPeople(job.does) && !std::ranges::contains(its.targets, job.id, &Place::unit)) {
            aimAtNobody(plan, aimed.id);
            for (const Place& target : aimed.targets) {
                if (target.unit.empty()) aimAtFloorToo(plan, aimed.id, target.spot);
                else if (enemyCalled(plan, target.unit)) aimAtEnemy(plan, aimed.id, target.unit);
            }
        }
        REQUIRE(jobCalled(plan, id));
        now[job.id] = id;
        Job& made = *std::ranges::find(plan.jobs, id, &Job::id);
        made.name = job.name, made.lasts = job.lasts, made.rest = job.rest, made.crowd = job.crowd;
        made.whoever = names(job.whoever);
        if (const auto who = was.assigned.find(job.id); who != was.assigned.end()) giveJob(plan, id, names(who->second));
        clicks += 4;
    }
    for (const Cast& cast : was.casts) std::ranges::find(plan.casts, now.at(cast.id), &Cast::id)->spares = names(cast.spares);
    for (const Mark& mark : was.marks) {
        const BossBook::Entry* entry = book.entryFor(mark.spell, mark.name);
        if (!entry) {
            UNSCOPED_INFO(mark.name);
            CHECK(entry);
            continue;
        }
        putEffect(plan, names(mark.on), entry->ability.spell, entry->ability.name, secondsOf(was, mark.at), mark.seconds);
        clicks += 4;
    }
    // Where everybody goes
    for (const Move& move : was.moves) {
        // As sendTo and paste make one
        Move& made = plan.moves.emplace_back();
        made.who = names(move.who), made.number = static_cast<uint32_t>(plan.moves.size());
        made.at = moment(move.at), made.thereBy = move.thereBy, made.until = move.until ? std::optional(moment(*move.until)) : std::nullopt;
        made.back = move.back, made.to.spot = move.to.spot, made.shape = move.shape, made.size = move.size, made.turn = move.turn;
        made.places = move.places, made.speed = move.speed, made.spread = move.spread;
        clicks += 3;
    }

    const auto again = readPlan(writePlan(plan));
    if (!again) FAIL(again.error());
    CHECK(plan.casts.size() == was.casts.size());
    CHECK(plan.jobs.size() == was.jobs.size() + just);
    // Everything happens when it did, by whom it did and at as many
    for (const Cast& cast : was.casts) {
        const Cast& made = *castCalled(plan, now.at(cast.id));
        INFO(cast.id << " " << cast.name);
        CHECK(std::abs(secondsOf(plan, made.at) - secondsOf(was, cast.at)) < 0.06);
        CHECK(made.by == now.at(cast.by));
        CHECK(made.targets.size() == cast.targets.size());
    }
    CHECK(plan.enemies.size() == was.enemies.size());
    CHECK(plan.marks.size() == was.marks.size());
    CHECK(plan.moves.size() == was.moves.size());
    // Everybody stands where they stood, all through the fight. Who is first on the way there is for each plan to say.
    const PlannedFight thenFight = playPlan(was), nowFight = playPlan(plan);
    const PlanSheet before(was, thenFight), after(plan, nowFight);
    size_t apart = 0, looked = 0;
    for (double t = 1; t < was.seconds; t += 2.5) {
        for (const auto& [old, id] : now) {
            if (!playerCalled(was, old) && !enemyCalled(was, old)) continue;
            if (before.isThere(old, t) != after.isThere(id, t)) {
                ++apart;
                continue;
            }
            const Spot a = before.whereIs(old, t), b = after.whereIs(id, t);
            ++looked;
            if (std::hypot(a.east - b.east, a.north - b.north) > 1.5 && ++apart < 6) UNSCOPED_INFO(old << " at " << t << ": " << a.east << "," << a.north << " and " << b.east << "," << b.north);
        }
    }
    INFO(apart << " of " << looked << " are somewhere else, " << clicks << " clicks");
    CHECK(apart * 50 < looked);
    if (const char* out = std::getenv("AWL_REBUILT")) std::ofstream(out, std::ios::binary) << writePlan(plan);
    if (std::getenv("AWL_LIST_BOOK")) std::cout << clicks << " clicks\n";
}

TEST_CASE("every look the example has can be picked for a cast", "[fight-plan][looks]") {
    std::ifstream file(std::string(HASTE_BUFFS_DIR) + "/example_plans/xalatath-mythic.awplan", std::ios::binary);
    const auto read = readPlan(std::string(std::istreambuf_iterator<char>(file), {}));
    REQUIRE(read);
    const FightPlan& example = *read;
    const BossBook book = bookOf(3547);
    std::set<std::string> missing;
    for (const Cast& cast : example.casts) {
        const planner::BossBook::Words* words = book.wordsFor(cast.spell, cast.name);
        const bool there = words && (words->spell == cast.spell || std::ranges::contains(words->looks, cast.spell, &planner::BossBook::Words::Look::spell) || std::ranges::any_of(book.stages, [&](const auto& stage) { return std::ranges::contains(stage.entries, cast.spell, [](const auto& e) { return e.ability.spell; }); }));
        // Her copies' cones are drawn as Entrap itself; these two numbers have no art
        if (there || cast.spell == 1335367 || cast.spell == 1335313) continue;
        std::string found = cast.name + " " + std::to_string(cast.spell) + (SpellNameDatabase::instance().hasSpellName(cast.spell) ? std::string(" ") + SpellNameDatabase::instance().getSpellName(cast.spell) : std::string(" no name")) + ", part of";
        for (const BossBook::Words& other : book.words) {
            if (std::ranges::contains(other.parts, cast.spell)) found += " " + other.name;
        }
        missing.insert(found);
    }
    std::string says;
    for (const std::string& one : missing) says += one + "\n";
    if (std::getenv("AWL_LOOKS")) {
        std::ofstream out(std::getenv("AWL_LOOKS"));
        for (const auto& words : book.words) {
            out << words.spell << "\t" << words.name;
            for (const auto& look : words.looks) out << "\t" << look.spell << "=" << look.name;
            out << "\n";
        }
    }
    INFO(says);
    CHECK(missing.empty());
}

TEST_CASE("a spell comes as it was set up the last time", "[fight-plan][again]") {
    const BossBook book = bookOf(3547);
    FightPlan plan = emptyPlan(3547);
    plan.seconds = 200;
    const auto cast = [&](const std::string& id) -> Cast& { return *std::ranges::find(plan.casts, id, &Cast::id); };
    const std::string first = addCast(plan, entryOf(book, "Obliterate").ability, 10);
    addSlot(plan, first, Does::Debuff);
    cast(first).arc = 60, cast(first).length = 42, cast(first).hits = Cast::Hits::Inside, cast(first).shows = 1.2;
    cast(first).spares = {"tanks", "p5"}, cast(first).note = "only here";
    const std::string second = addCast(plan, entryOf(book, "Obliterate").ability, 40);
    CHECK(cast(second).at.seconds == 40);
    CHECK(cast(second).arc == 60);
    CHECK(cast(second).length == 42);
    CHECK(cast(second).hits == Cast::Hits::Inside);
    CHECK(cast(second).shows == 1.2);
    CHECK(cast(second).spares == Names{"tanks"});
    CHECK(cast(second).note.empty());
    CHECK(std::ranges::count(plan.jobs, second, &Job::cast) == 2);
    CHECK(cast(second).targets.size() == 2);

    // What is for everyone is so again, and doesn't keep anybody from a soak
    const std::string all = addCast(plan, entryOf(book, "Maw of Infinity").ability, 150), again = addCast(plan, entryOf(book, "Maw of Infinity").ability, 170);
    const auto everyones = std::ranges::find(plan.jobs, again, &Job::cast);
    REQUIRE(everyones != plan.jobs.end());
    CHECK(everyones->does == Does::Everyone);
    CHECK(membersOf(plan, {everyones->id}, 170).size() == plan.players.size());
    const std::string soak = addSlot(plan, addCast(plan, entryOf(book, "Conquer").ability, 170), Does::Soak);
    const FightPlan now = plan;
    const PlannedFight fight = playPlan(now);
    giveToFree(plan, PlanSheet(now, fight), {soak});
    CHECK(membersOf(plan, {soak}, 170).size() == 1);
    // nor the game from picking different people
    const std::string marks = addCast(plan, entryOf(book, "Forgotten Stars").ability, 172);
    std::set<std::string> picked;
    for (int i = 0; i < 6; ++i) {
        const std::string mark = addSlot(plan, marks, Does::Debuff);
        giveToWhoever(plan, mark, {"healers", "melee", "ranged"});
        picked.insert(membersOf(plan, {mark}, 172).front());
    }
    CHECK(picked.size() == 6);

    // Where its art goes is not forgotten while it isn't aimed at anything
    for (const bool caster : {false, true}) {
        FightPlan other = plan;
        std::ranges::find(other.casts, second, &Cast::id)->fromCaster = caster;
        aimAtNobody(other, second);
        other = *readPlan(writePlan(other));
        CHECK(std::ranges::find(other.casts, second, &Cast::id)->atCaster());
        aimAtFloor(other, second, {5, 5});
        CHECK(std::ranges::find(other.casts, second, &Cast::id)->atCaster() == caster);
    }

    // On the floor there, on the floor here: where is for the planner to say
    aimAtFloor(plan, second, {5, 5});
    const std::string third = addCast(plan, entryOf(book, "Obliterate").ability, 70);
    CHECK(cast(third).targets.empty());
    CHECK(std::ranges::count(plan.jobs, third, &Job::cast) == 0);
    CHECK(landsOnFloor(cast(second)));

    // A piece of the spell stays that piece; one with a name of its own is something else
    cast(third).spell = 1335400;
    CHECK(cast(addCast(plan, entryOf(book, "Obliterate").ability, 80)).spell == 1335400);
    cast(plan.casts.back().id).name = "Obliterate, the lie";
    cast(plan.casts.back().id).arc = 90;
    CHECK(cast(addCast(plan, entryOf(book, "Obliterate").ability, 90)).arc != 90);
    CHECK(readPlan(writePlan(plan)).has_value());
}

TEST_CASE("whoever a cast hits can be moved clear of it", "[fight-plan][areas]") {
    FightPlan plan = emptyPlan(3547);
    plan.seconds = 200;
    const BossBook book = bookOf(3547);
    const auto hitsOf = [&](const std::string& id) {
        const PlannedFight fight = playPlan(plan);
        const PlanSheet sheet(plan, fight);
        return hitBy(plan, sheet, static_cast<size_t>(std::ranges::find(sheet.casts(), id, [](const SheetCast& c) { return c.cast->id; }) - sheet.casts().begin()));
    };
    const auto clear = [&](const std::string& id) { return moveClear(plan, id); };
    // A pool under everybody for ten seconds
    const std::string pool = addCast(plan, entryOf(book, "Maw of Infinity").ability, 40);
    Cast* cast = &*std::ranges::find(plan.casts, pool, &Cast::id);
    cast->targets = {{{}, {0, 0}}};
    cast->radius = 14, cast->hits = Cast::Hits::Inside, cast->shows = 10;
    REQUIRE(hitsOf(pool).size() > 4);
    REQUIRE(clear(pool));
    CHECK(hitsOf(pool).empty());
    CHECK(plan.moves.back().at.cast == pool);
    CHECK_FALSE(clear(pool));                // nobody is left to move
    CHECK(readPlan(writePlan(plan)));

    // The one place that is safe is where they go then
    const std::string safe = addCast(plan, entryOf(book, "Maw of Infinity").ability, 100);
    cast = &*std::ranges::find(plan.casts, safe, &Cast::id);
    cast->targets = {{{}, {20, 10}}};
    cast->radius = 12, cast->hits = Cast::Hits::Outside, cast->seconds = 4, cast->shows = 4, cast->spares = {"tanks"};   // time to walk there
    REQUIRE(clear(safe));
    CHECK(hitsOf(safe).empty());

    // Whoever stands in it for a job stays
    const std::string more = addCast(plan, entryOf(book, "Maw of Infinity").ability, 150);
    cast = &*std::ranges::find(plan.casts, more, &Cast::id);
    cast->targets = {{{}, {0, 0}}};
    cast->radius = 14, cast->hits = Cast::Hits::Inside, cast->shows = 6;
    const std::string soak = addSlot(plan, addCast(plan, entryOf(book, "Conquer").ability, 150), Does::Soak);
    giveJob(plan, soak, {plan.players.back().id});
    {
        const FightPlan now = plan;
        const PlannedFight fight = playPlan(now);
        sendTo(plan, PlanSheet(now, fight), {soak}, {}, {0, 0});
    }
    // and those who soak something together don't hit each other
    const std::string both = addCast(plan, entryOf(book, "Conquer").ability, 180);
    const std::string one = addSlot(plan, both, Does::Soak), two = addSlot(plan, both, Does::Soak);
    giveJob(plan, one, {plan.players[8].id}), giveJob(plan, two, {plan.players[9].id});
    {
        const FightPlan now = plan;
        const PlannedFight fight = playPlan(now);
        sendTogether(plan, PlanSheet(now, fight), {one, two}, {25, 25});
    }
    Cast& conquer = *std::ranges::find(plan.casts, both, &Cast::id);
    conquer.radius = 6, conquer.hits = Cast::Hits::Inside;
    CHECK(hitsOf(both).empty());
    REQUIRE(clear(more));
    CHECK_FALSE(std::ranges::contains(plan.moves.back().who, plan.players.back().id));
}

TEST_CASE("nobody sets off for the next room before it is there", "[fight-plan][areas]") {
    FightPlan plan = emptyPlan(3547);
    plan.seconds = 200;
    addStage(plan, "Two", "One", 100);
    plan.stages.back().room = 5;
    Move& move = plan.moves.emplace_back();
    move.who = {"ranged"}, move.at = {{}, 100}, move.thereBy = true, move.to.spot = {80, 0}, move.spread = 3;
    move.number = static_cast<uint32_t>(plan.moves.size());
    const PlannedFight fight = playPlan(plan);
    const PlanSheet sheet(plan, fight);
    const std::string one = membersOf(plan, {"ranged"}, 100).front();
    CHECK(std::abs(sheet.whereIs(one, 99.5).east) < 30);
    CHECK(std::abs(sheet.whereIs(one, 100.5).east - 80) < 12);
    CHECK_FALSE(fight.walks.back().late);
    CHECK(fight.walks.back().leaves >= 99.7);

    // In the same room they walk, and set off in time for it
    plan.stages.back().room = plan.stages.front().room;
    const PlannedFight walked = playPlan(plan);
    CHECK(walked.walks.back().leaves < 95);
}

TEST_CASE("a debuff nobody has to move for is planned once somebody says so", "[fight-plan][steps]") {
    FightPlan plan = emptyPlan(3547);
    plan.seconds = 100;
    const std::string cast = addCast(plan, entryOf(bookOf(3547), "Maw of Infinity").ability, 40);
    std::erase_if(plan.jobs, [](const Job&) { return true; });
    const std::string job = addSlot(plan, cast, Does::Debuff);
    const auto state = [&] {
        const PlannedFight fight = playPlan(plan);
        const PlanSheet sheet(plan, fight);
        return std::ranges::find(sheet.steps(), cast, &Step::id)->state;
    };
    giveToWhoever(plan, job, {"ranged"});
    CHECK(state() == Step::State::Open);
    ignoreCast(plan, cast, true, false);
    CHECK(state() == Step::State::Done);
    // but not while nobody has it
    giveJob(plan, job, {});
    CHECK(state() == Step::State::Open);
}

// Not a test: AWL_PLAN=file database_tests "[plan-says]" lists who is hit by what in a plan, and who comes too late
TEST_CASE("what a plan does to its people", "[.][plan-says]") {
    const char* path = std::getenv("AWL_PLAN");
    REQUIRE(path);
    std::ifstream file(path, std::ios::binary);
    const auto plan = readPlan(std::string(std::istreambuf_iterator<char>(file), {}));
    REQUIRE(plan);
    const PlannedFight fight = playPlan(*plan);
    const PlanSheet sheet(*plan, fight);
    for (size_t i = 0; i < sheet.casts().size(); ++i) {
        const Cast& cast = *sheet.casts()[i].cast;
        const std::vector<size_t> hit = hitBy(*plan, sheet, i);
        if (hit.empty()) continue;
        std::cout << secondsOf(*plan, cast.at) << " " << sheet.casts()[i].title << " hits " << hit.size() << ":";
        for (const size_t p : hit) {
            const std::string& id = plan->players[p].id;
            const auto does = sheet.doing(id, sheet.casts()[i].lands);
            const Spot at = sheet.whereIs(id, sheet.casts()[i].lands);
            std::cout << " " << plan->players[p].name << std::format(" ({:.0f} {:.0f}{})", at.east, at.north, does && !sheet.rests(id, sheet.casts()[i].lands) ? ", " + sheet.titleOf(plan->moves[*does].who).substr(0, 24) + std::format(" due {:.1f}", secondsOf(*plan, plan->moves[*does].at)) : "") << ",";
        }
        std::cout << "\n";
    }
    for (const Step& step : sheet.steps()) {
        if (step.state == Step::State::Open) std::cout << step.at << " " << (step.casts.empty() ? std::string("movement") : sheet.casts()[step.casts.front()].title) << " is open: " << saysOf(*plan, sheet, step) << "\n";
    }
    for (size_t i = 0; i < fight.walks.size(); ++i) {
        if (fight.walks[i].late) std::cout << secondsOf(*plan, plan->moves[i].at) << " " << sheet.titleOf(plan->moves[i].who) << ": " << fight.walks[i].latecomers << " too far away\n";
    }
}
