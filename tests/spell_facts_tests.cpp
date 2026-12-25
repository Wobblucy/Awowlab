#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "AnnotationManager/include/NoteIconPlacement.h"
#include "Encounter/SpellFacts.h"

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace spell_facts;
using Catch::Matchers::WithinAbs;

namespace {

std::string shippedFile() { return std::string(HASTE_BUFFS_DIR) + "/enemy_spell_facts.json"; }

}  // namespace

TEST_CASE("an enemy spell's facts are read, with what a difficulty changes", "[spell-facts]") {
    const auto path = std::filesystem::temp_directory_path() / "awowlab_spell_facts_test.json";
    std::ofstream(path) << R"({"build":"x","spells":{
        "10":{"school":32,"castMs":2500,"dispel":"magic","radius":7.5,"does":["stuns"],"marks":["mythic"],
              "flags":["interruptible","somethingNew"],"then":[11,12],"aims":{"players":3,"within":7.5},
              "at":{"16":{"school":32,"castMs":2000}}},
        "0":{"school":1}, "11":7}})";
    Store store;
    std::vector<std::string> unknown;
    REQUIRE(store.load(path.string(), &unknown));
    CHECK(store.size() == 1);
    CHECK(unknown == std::vector<std::string>{"somethingNew"});

    const Spell* spell = store.find(10);
    REQUIRE(spell);
    CHECK(spell->marked(Mark::Mythic));
    CHECK_FALSE(spell->marked(Mark::Deadly));
    CHECK(spell->then == std::vector<uint32_t>{11, 12});
    CHECK(store.followUps() == std::unordered_set<uint32_t>{11, 12});
    const Facts& heroic = spell->on(15);
    CHECK(heroic.castMs == 2500);
    CHECK(heroic.dispel == Dispel::Magic);
    CHECK(heroic.has(Flag::Interruptible));
    CHECK_FALSE(heroic.has(Flag::Channel));
    CHECK(heroic.does(Effect::Stuns));
    CHECK_THAT(heroic.radius, WithinAbs(7.5, 0.01));
    // On Mythic it is another cast that can't be interrupted
    CHECK(spell->on(16).castMs == 2000);
    CHECK_FALSE(spell->on(16).has(Flag::Interruptible));

    CHECK(spell->aims.players == 3);
    CHECK_THAT(spell->aims.within, WithinAbs(7.5, 0.01));
    CHECK_FALSE(spell->aims.tank);
    CHECK_FALSE(spell->aims.everyone);

    CHECK(store.find(99) == nullptr);
    CHECK_FALSE(store.load("no such file.json"));
    CHECK(store.size() == 0);
    std::filesystem::remove(path);
}

TEST_CASE("the shipped facts are all ones the app can show", "[spell-facts][shipped]") {
    Store store;
    std::vector<std::string> unknown;
    REQUIRE(store.load(shippedFile(), &unknown));
    CHECK(unknown.empty());
    CHECK(store.size() > 2000);

    // As combat logs showed them: interrupted 142 times of 174; dodged and
    // parried; dispelled; immune to nothing
    const Spell* curse = store.find(1300238);
    REQUIRE(curse);
    CHECK(curse->base.has(Flag::Interruptible));
    const Spell* strike = store.find(1294572);
    REQUIRE(strike);
    CHECK(strike->base.has(Flag::Dodge));
    CHECK(strike->base.has(Flag::Parry));
    const Spell* axe = store.find(266191);
    REQUIRE(axe);
    CHECK(axe->base.dispel == Dispel::Bleed);
    CHECK_FALSE(axe->base.has(Flag::Dodge));

    // Blocked 19 times by players who can; another melee spell has the flag
    // against it and never was, in 767 hits
    const Spell* blocked = store.find(1267894);
    REQUIRE(blocked);
    CHECK(blocked->base.has(Flag::Block));
    const Spell* unblockable = store.find(1310755);
    REQUIRE(unblockable);
    CHECK_FALSE(unblockable->base.has(Flag::Block));
    // Cast again within half a second of being interrupted, 526 times over
    const Spell* again = store.find(1286399);
    REQUIRE(again);
    CHECK(again->base.has(Flag::RecastsAtOnce));
    // Logged as deflected, where others are reflected
    const Spell* deflected = store.find(1297876);
    REQUIRE(deflected);
    CHECK(deflected->base.has(Flag::ReflectProtects));
    CHECK_FALSE(deflected->base.has(Flag::Reflectable));

    // Marks one player each time, and hit 20 of 26 when it landed; a tank hit, 21 of 21
    const Spell* marks = store.find(1308158);
    REQUIRE(marks);
    CHECK(marks->aims.players == 1);
    CHECK(marks->aims.within == 10.0f);
    const Spell* onTank = store.find(1317329);
    REQUIRE(onTank);
    CHECK(onTank->aims.tank);
    // Whoever is near, never the whole raid, though a spell of the boss's that could be its own reaches everyone
    const Spell* crush = store.find(1306935);
    REQUIRE(crush);
    CHECK_FALSE(crush->aims.everyone);
}

TEST_CASE("a note's icon stays off the unit it is about", "[spell-facts][map-notes]") {
    Annotation note;
    MotionState at{10.0f, 20.0f, 0.0f, true};
    const auto spot = [&] { return map_notes::iconSpot(note, at, 0.0f, -1.0f); };

    // At a circle's near edge, but never far out on one as big as the room
    note.shape = AnnotationShape::Circle;
    note.dimensions = {6.0f, 0.5f, 0.0f, 0.0f};
    CHECK_THAT(spot().second, WithinAbs(14.0, 0.01));
    note.dimensions[0] = 60.0f;
    CHECK_THAT(spot().second, WithinAbs(20.0 - map_notes::kIconReach, 0.01));

    // In a cone, along the way it points: +Y when it isn't turned
    note.shape = AnnotationShape::Cone;
    note.dimensions = {10.0f, 60.0f, 0.5f, 0.0f};
    CHECK_THAT(spot().first, WithinAbs(10.0, 0.01));
    CHECK_THAT(spot().second, WithinAbs(26.0, 0.01));
    // Aimed from its caster at a player to the east
    note.hasSourcePosition = true;
    note.sourceX = 0.0f;
    note.sourceY = 20.0f;
    CHECK_THAT(spot().first, WithinAbs(6.0, 0.01));
    CHECK_THAT(spot().second, WithinAbs(20.0, 0.01));

    // Half way along a beam
    note.shape = AnnotationShape::Line;
    CHECK_THAT(spot().first, WithinAbs(5.0, 0.01));
}
