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

TEST_CASE("The shipped tables know which spells hold charges and how long one takes", "[database][charges]") {
    for (const char* version : {"12.1", "12.2"}) {
        awow::SpellDataTable table;
        REQUIRE(table.loadFromBinary(std::string(HASTE_BUFFS_DIR) + "/spell_data_" + version + ".bin"));
        for (uint32_t spell : {kZenith, kStormEarthFire}) {
            INFO(version << " spell " << spell);
            CHECK(int(table.getBaseCharges(spell)) == 2);
            CHECK(table.getBaseCooldown(spell) == 90000);
        }
        CHECK(table.getBaseCooldown(871) == 180000);   // Shield Wall
    }
}
