#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "Database/ChargeManager.h"
#include "Database/SpellCastEvent.h"
#include "Database/SpellDataTable.h"

namespace fs = std::filesystem;

namespace {

constexpr uint32_t kZenith = 1249625;
constexpr uint32_t kStormEarthFire = 137639;
const std::string kPlayer = "Player-1";

SpellCastEvent castAt(int32_t ms, uint32_t spellId = kZenith) {
    SpellCastEvent cast;
    cast.spell_id = spellId;
    cast.start_timestamp_ms = ms;
    cast.end_timestamp_ms = ms;
    return cast;
}

// Zenith: two charges, 90 seconds each
ChargeManager zenith() {
    const fs::path file = fs::temp_directory_path() / "awl_charge_test.json";
    std::ofstream(file) << R"({"charge_spells":[{"spell_id":1249625,"base_charges":2,"recharge_ms":90000}]})";
    ChargeManager charges;
    REQUIRE(charges.loadFromJson(file.string()));
    fs::remove(file);
    return charges;
}

}  // namespace

TEST_CASE("Two charges used back to back return one after the other", "[database][charges]") {
    const ChargeManager charges = zenith();
    const std::vector<SpellCastEvent> casts = {castAt(0), castAt(16000)};
    const auto ready = [&](int32_t ms) { return int(charges.getAvailableCharges(kPlayer, kZenith, ms, casts)); };
    const auto wait = [&](int32_t ms) { return charges.getTimeUntilNextCharge(kPlayer, kZenith, ms, casts); };

    CHECK(ready(-1) == 2);
    CHECK(ready(10000) == 1);   // the second one is there to press
    CHECK(wait(10000) == 0);
    CHECK(ready(20000) == 0);
    CHECK(wait(20000) == 70000);
    CHECK(ready(90000) == 1);
    CHECK(ready(110000) == 1);   // not both: the second only began at 90 s
    CHECK(ready(179999) == 1);
    CHECK(ready(180000) == 2);
}

TEST_CASE("A charge that returned early doesn't upset the count", "[database][charges]") {
    const ChargeManager charges = zenith();
    // Something sped the recharge up: a third press at 60 s
    const std::vector<SpellCastEvent> casts = {castAt(0), castAt(16000), castAt(60000)};
    CHECK(int(charges.getAvailableCharges(kPlayer, kZenith, 61000, casts)) == 0);
    CHECK(charges.getTimeUntilNextCharge(kPlayer, kZenith, 61000, casts) == 89000);
    // Another spell's casts, and one that never went out, don't use a charge
    SpellCastEvent cancelled = castAt(1000);
    cancelled.cancelled = true;
    CHECK(int(charges.getAvailableCharges(kPlayer, kZenith, 2000, {castAt(500, 1), cancelled})) == 2);
}

TEST_CASE("A charge takes as long as its cast's own cooldown says", "[database][charges]") {
    const fs::path file = fs::temp_directory_path() / "awl_charge_test_own.json";
    std::ofstream(file) << R"({"charge_spells":[{"spell_id":1249625,"base_charges":2}]})";
    ChargeManager charges;
    REQUIRE(charges.loadFromJson(file.string()));
    fs::remove(file);
    awow::SpellDataTable table;
    REQUIRE(table.loadFromBinary(std::string(HASTE_BUFFS_DIR) + "/spell_data_12.2.bin"));
    charges.setSpellDataTable(&table);

    // 90 s in the tables, 60 s after this player's talents and haste
    SpellCastEvent first = castAt(0), second = castAt(10000);
    first.cooldown_ms = second.cooldown_ms = 60000;
    CHECK(charges.getTimeUntilNextCharge(kPlayer, kZenith, 20000, {first, second}) == 40000);
    CHECK(int(charges.getAvailableCharges(kPlayer, kZenith, 119999, {first, second})) == 1);
    CHECK(int(charges.getAvailableCharges(kPlayer, kZenith, 120000, {first, second})) == 2);
}

TEST_CASE("The shipped tables know which spells hold charges and how long one takes", "[database][charges]") {
    for (const char* version : {"12.2"}) {
        awow::SpellDataTable table;
        REQUIRE(table.loadFromBinary(std::string(HASTE_BUFFS_DIR) + "/spell_data_" + version + ".bin"));
        for (uint32_t spell : {kZenith, kStormEarthFire}) {
            INFO(version << " spell " << spell);
            CHECK(int(table.getBaseCharges(spell)) == 2);
            CHECK(table.getBaseCooldown(spell) == 90000);
        }
        CHECK(table.getBaseCooldown(871) == 180000);   // Shield Wall

        // What haste shortens, each checked against the casts of a 12.1 raid log
        for (uint32_t spell : {12294u, 210152u, 185123u, 17364u, 33076u}) {   // Mortal Strike ... Prayer of Mending
            INFO("cooldown of " << spell);
            CHECK(table.isCooldownHasteAffected(spell));
        }
        for (uint32_t spell : {871u, 321507u, 104316u, 470057u}) {   // Touch of the Magi, Dreadstalkers, Voltaic Blaze
            INFO("cooldown of " << spell);
            CHECK_FALSE(table.isCooldownHasteAffected(spell));
        }
        for (uint32_t spell : {12294u, 49998u, 774u, 44425u}) {   // Death Strike, Rejuvenation, Arcane Barrage
            INFO("global cooldown of " << spell);
            CHECK(table.isGCDHasteAffected(spell));
        }
        for (uint32_t spell : {196819u, 53u, 185438u, 192077u, 871u}) {   // rogue attacks, Wind Rush Totem, no global at all
            INFO("global cooldown of " << spell);
            CHECK_FALSE(table.isGCDHasteAffected(spell));
        }
    }
}
