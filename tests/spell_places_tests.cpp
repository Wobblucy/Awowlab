// Where spells show: the defaults that come from roles, the user's
// differences on top of them, and carrying over the old spell display lists.
#include <catch2/catch_test_macros.hpp>
#include "UI/SpellPlaces.h"

using benchmark::AuraRole;
using benchmark::CastRole;
using spell_places::bit;
using spell_places::defaultPlaces;
using spell_places::Place;
using spell_places::RaidCdGroup;
using spell_places::SpellPlaces;

namespace {

// No real spec uses this id, so nothing from the user's own settings lands on it
constexpr uint16_t kSpec = 9999;

bool has(uint8_t places, Place place) {
    return (places & bit(place)) != 0;
}

}  // namespace

TEST_CASE("cast roles give their default places", "[spell-places]") {
    for (CastRole role : {CastRole::MajorCooldown, CastRole::MinorCooldown, CastRole::Trinket, CastRole::Defensive,
                          CastRole::Utility}) {
        const uint8_t places = defaultPlaces(role);
        CHECK(has(places, Place::RaidCds));
        CHECK(has(places, Place::Cooldowns));
        CHECK(has(places, Place::Recent));
    }
    for (CastRole role : {CastRole::Filler, CastRole::ResourceSpender, CastRole::ProcConsumer, CastRole::Cantrip,
                          CastRole::Unclassified}) {
        CHECK(defaultPlaces(role) == bit(Place::Recent));
    }
    CHECK(defaultPlaces(CastRole::Melee) == 0);
    CHECK(defaultPlaces(CastRole::Ignored) == 0);
}

TEST_CASE("aura roles and debuff sources give their default places", "[spell-places]") {
    const uint8_t cooldown = defaultPlaces(AuraRole::CooldownBuff);
    CHECK(has(cooldown, Place::RaidFrames));
    CHECK_FALSE(has(cooldown, Place::Nameplates));
    CHECK(has(cooldown, Place::Buffs));
    CHECK(defaultPlaces(AuraRole::MajorCooldown) == (cooldown | bit(Place::Nameplates)));
    for (AuraRole role : {AuraRole::Proc, AuraRole::Maintenance, AuraRole::Unclassified}) {
        CHECK(defaultPlaces(role) == bit(Place::Buffs));
    }
    CHECK(defaultPlaces(AuraRole::Channel) == 0);
    CHECK(defaultPlaces(AuraRole::Unimportant) == 0);

    using spell_places::DebuffSource;
    using spell_places::defaultDebuffPlaces;
    CHECK(defaultDebuffPlaces(DebuffSource::Boss) == (bit(Place::RaidFrames) | bit(Place::Debuffs)));
    CHECK(defaultDebuffPlaces(DebuffSource::Trash) == bit(Place::Debuffs));
    CHECK(defaultDebuffPlaces(DebuffSource::Player) == bit(Place::Debuffs));
}

TEST_CASE("each raid cooldowns tab gets its own roles", "[spell-places]") {
    // The three panels used to show the major list each
    CHECK(spell_places::groupOf(CastRole::MajorCooldown) == RaidCdGroup::Major);
    CHECK(spell_places::groupOf(CastRole::MinorCooldown) == RaidCdGroup::Minor);
    CHECK(spell_places::groupOf(CastRole::Trinket) == RaidCdGroup::Minor);
    CHECK(spell_places::groupOf(CastRole::Defensive) == RaidCdGroup::Utility);
    CHECK(spell_places::groupOf(CastRole::Utility) == RaidCdGroup::Utility);
    CHECK(spell_places::groupOf(CastRole::Filler) == RaidCdGroup::None);
    CHECK(spell_places::groupOf(CastRole::Unclassified) == RaidCdGroup::None);
}

TEST_CASE("a place the user turned off stays off through a change of role", "[spell-places]") {
    SpellPlaces places;
    const uint8_t major = defaultPlaces(CastRole::MajorCooldown);
    places.setPlace(kSpec, 31884, Place::Cooldowns, false, major);
    CHECK_FALSE(places.shows(kSpec, 31884, Place::Cooldowns, major));
    CHECK(places.shows(kSpec, 31884, Place::RaidCds, major));
    CHECK(places.isYours(kSpec, 31884, major));

    // Re-ruled as a defensive: still off in Cooldowns, on where the role says
    const uint8_t defensive = defaultPlaces(CastRole::Defensive);
    CHECK_FALSE(places.shows(kSpec, 31884, Place::Cooldowns, defensive));
    CHECK(places.shows(kSpec, 31884, Place::RaidCds, defensive));

    // A spell the user never touched follows the role
    CHECK(places.shows(kSpec, 642, Place::Cooldowns, major));
    CHECK_FALSE(places.shows(kSpec, 642, Place::Cooldowns, defaultPlaces(CastRole::Filler)));
    CHECK_FALSE(places.isYours(kSpec, 642, major));
}

TEST_CASE("putting a place back to the role's value is no longer the user's", "[spell-places]") {
    SpellPlaces places;
    const uint8_t filler = defaultPlaces(CastRole::Filler);
    places.setPlace(kSpec, 35395, Place::Cooldowns, true, filler);
    CHECK(places.isYours(kSpec, 35395, filler));
    places.setPlace(kSpec, 35395, Place::Cooldowns, false, filler);
    CHECK_FALSE(places.isYours(kSpec, 35395, filler));
    CHECK(places.overridesFor(kSpec) == nullptr);
}

TEST_CASE("use the role clears one spell, use roles for all clears the spec", "[spell-places]") {
    SpellPlaces places;
    const uint8_t major = defaultPlaces(CastRole::MajorCooldown);
    places.setPlace(kSpec, 1, Place::Recent, false, major);
    places.setPlace(kSpec, 2, Place::Cooldowns, false, major);
    places.setPlace(kSpec, 3, Place::Buffs, false, defaultPlaces(AuraRole::Proc));
    places.setPlace(kSpec + 1, 4, Place::Recent, false, major);

    const uint32_t before = places.version();
    places.useRole(kSpec, 1);
    CHECK(places.version() != before);
    CHECK_FALSE(places.isYours(kSpec, 1, major));
    CHECK(places.isYours(kSpec, 2, major));

    // Only the cast places: the aura's difference stays
    CHECK(places.useRolesForAll(kSpec, spell_places::kCastPlaces) == 1);
    CHECK_FALSE(places.isYours(kSpec, 2, major));
    CHECK(places.isYours(kSpec, 3, defaultPlaces(AuraRole::Proc)));
    // Another spec is left alone
    CHECK(places.isYours(kSpec + 1, 4, major));
}

TEST_CASE("differences survive a save and a load", "[spell-places]") {
    SpellPlaces places;
    const uint8_t major = defaultPlaces(CastRole::MajorCooldown);
    places.setPlace(kSpec, 31884, Place::RaidCds, false, major);
    places.setPlace(kSpec, 853, Place::Cooldowns, true, defaultPlaces(CastRole::Filler));
    SpellPlaces loaded;
    REQUIRE(loaded.fromJson(places.toJson()));
    CHECK_FALSE(loaded.shows(kSpec, 31884, Place::RaidCds, major));
    CHECK(loaded.shows(kSpec, 853, Place::Cooldowns, defaultPlaces(CastRole::Filler)));
    CHECK(loaded.toJson() == places.toJson());
}

TEST_CASE("the old spell display lists come out the same", "[spell-places]") {
    // Version 5: Divine Steed on the major list and the player cooldowns
    // (1 | 4), Lay on Hands on the raid frames only (2, so out of the GCD
    // history), an aura on nameplates (16), and the exclusions
    const std::string old = R"({"version":5,
        "specs":{"9999":{"190784":5,"633":2}},
        "auras":{"9999":{"31884":{"loc":16,"buff":true}}},
        "gcdExclusions":{"9999":[20271]},
        "buffExclusions":{"9999":[465]},
        "debuffExclusions":{"9999":[25771]}})";
    SpellPlaces places;
    REQUIRE(places.fromJson(old));

    // Whatever the roles turn out to be
    for (CastRole role : {CastRole::MajorCooldown, CastRole::Filler, CastRole::Unclassified}) {
        const uint8_t byRole = defaultPlaces(role);
        CHECK(places.places(kSpec, 190784, byRole) == (bit(Place::RaidCds) | bit(Place::Cooldowns)));
        CHECK((places.places(kSpec, 633, byRole) & spell_places::kCastPlaces) == 0);
        CHECK(has(places.places(kSpec, 633, byRole), Place::RaidFrames));
        CHECK_FALSE(places.shows(kSpec, 20271, Place::Recent, byRole));
        CHECK(places.isYours(kSpec, 190784, byRole) == (byRole != places.places(kSpec, 190784, byRole)));
    }
    for (AuraRole role : {AuraRole::CooldownBuff, AuraRole::Proc}) {
        const uint8_t byRole = defaultPlaces(role);
        CHECK(places.shows(kSpec, 31884, Place::Nameplates, byRole));
        CHECK_FALSE(places.shows(kSpec, 31884, Place::RaidFrames, byRole));
        CHECK_FALSE(places.shows(kSpec, 465, Place::Buffs, byRole));
    }
    CHECK_FALSE(places.shows(kSpec, 25771, Place::Debuffs, bit(Place::Debuffs)));
    // A spell the user never listed follows its role
    CHECK(places.shows(kSpec, 642, Place::RaidCds, defaultPlaces(CastRole::MajorCooldown)));

    // Written back in the new form, and read the same from it
    SpellPlaces again;
    REQUIRE(again.fromJson(places.toJson()));
    CHECK(again.toJson() == places.toJson());
}

TEST_CASE("Play Along's ignore is the recent casts turned off", "[spell-places]") {
    SpellPlaces places;
    places.setRecentHidden(kSpec, 1449, true);
    CHECK(places.recentHidden(kSpec, 1449));
    CHECK_FALSE(places.shows(kSpec, 1449, Place::Recent, defaultPlaces(CastRole::Filler)));
    places.setRecentHidden(kSpec, 1449, false);
    CHECK_FALSE(places.recentHidden(kSpec, 1449));
    CHECK(places.overridesFor(kSpec) == nullptr);
}

TEST_CASE("broken settings leave every spell on its role", "[spell-places]") {
    SpellPlaces places;
    CHECK_FALSE(places.fromJson("{not json"));
    CHECK(places.overridesFor(kSpec) == nullptr);
    CHECK(places.fromJson(R"({"version":6,"places":{"abc":{"1":{"on":1}},"9999":{"x":{"on":1},"5":7}}})"));
    CHECK(places.overridesFor(kSpec) == nullptr);
}
