// The death recap's defensives: only the dead player's own, each used,
// ready or on cooldown when they died.
#include <catch2/catch_test_macros.hpp>
#include "UI/Panels/Combat/DeathDefensives.h"
#include "UI/Panels/Combat/DeathPick.h"

#include <unordered_set>

namespace {

using death_defensives::Line;

constexpr uint32_t kIceBlock = 45438;
constexpr uint32_t kMirrorImage = 55342;
constexpr uint32_t kAlterTime = 342245;
constexpr uint32_t kFrostbolt = 116;
constexpr uint32_t kShieldWall = 871;   // a Warrior's, never the Mage's

SpellCastEvent castOf(uint32_t spellId, int32_t atMs, int32_t cooldownMs) {
    SpellCastEvent cast{};
    cast.spell_id = spellId;
    cast.start_timestamp_ms = 0;
    cast.end_timestamp_ms = atMs;
    cast.cancelled = false;
    cast.cooldown_ms = cooldownMs;
    cast.cooldown_ready_ms = atMs + cooldownMs;
    return cast;
}

const Line* lineFor(const std::vector<Line>& lines, uint32_t spellId) {
    for (const Line& line : lines) {
        if (line.spellId == spellId) return &line;
    }
    return nullptr;
}

}  // namespace

TEST_CASE("the death recap lists the dead player's own defensives and what each was doing", "[death-defensives]") {
    // A Frost Mage dies at 8:36: Ice Block pressed 4s before, Mirror Image
    // pressed a minute earlier (two minute cooldown), Alter Time talented
    // but never pressed
    const std::vector<SpellCastEvent> casts = {
        castOf(kFrostbolt, 400000, 0),
        castOf(kMirrorImage, 456000, 120000),
        castOf(kIceBlock, 512000, 240000),
        castOf(kFrostbolt, 515000, 0),
    };
    const std::unordered_set<uint32_t> defensives = {kIceBlock, kMirrorImage, kAlterTime};
    death_defensives::Inputs in;
    in.casts = &casts;
    in.isDefensive = [&](uint32_t spellId) { return defensives.count(spellId) > 0; };
    in.alsoHas = {kAlterTime, kIceBlock};
    in.deathMs = 516000;
    in.windowMs = 10000;

    const std::vector<Line> lines = death_defensives::linesAt(in);
    REQUIRE(lines.size() == 3);
    // Another class's defensive or a damage spell never shows
    CHECK(lineFor(lines, kShieldWall) == nullptr);
    CHECK(lineFor(lines, kFrostbolt) == nullptr);

    // Used first, then ready, then on cooldown
    CHECK(lines[0].spellId == kIceBlock);
    CHECK(lines[0].state == Line::State::Used);
    CHECK(lines[0].usedAtMs == 512000);
    CHECK(lines[1].spellId == kAlterTime);
    CHECK(lines[1].state == Line::State::Ready);
    CHECK(lines[2].spellId == kMirrorImage);
    CHECK(lines[2].state == Line::State::OnCooldown);

    // A cast after the death says nothing about it; the database's own
    // cooldown check wins over the cast's ready time when given
    const std::vector<SpellCastEvent> later = {castOf(kIceBlock, 530000, 240000)};
    in.casts = &later;
    in.onCooldown = [](uint32_t, int32_t) { return false; };
    const std::vector<Line> afterwards = death_defensives::linesAt(in);
    const Line* iceBlock = lineFor(afterwards, kIceBlock);
    REQUIRE(iceBlock != nullptr);
    CHECK(iceBlock->state == Line::State::Ready);
}

TEST_CASE("The death recap opens on the death at the playhead", "[death]") {
    std::vector<DeathEvent> deaths(2);
    deaths[0].timestamp_ms = 298652;
    deaths[1].timestamp_ms = 543250;
    CHECK(death_view::deathAt(deaths, 0) == 0);        // none yet: the first
    CHECK(death_view::deathAt(deaths, 298652) == 0);
    CHECK(death_view::deathAt(deaths, 543249) == 0);
    CHECK(death_view::deathAt(deaths, 543250) == 1);
    CHECK(death_view::deathAt(deaths, INT32_MAX) == 1);
    CHECK(death_view::deathAt({}, 1000) == SIZE_MAX);
}

TEST_CASE("The death recap's list keeps the killing blow and goes by what landed", "[death]") {
    const auto event = [](int64_t raw, int64_t landed, bool damage) {
        TargetCombatEvent made;
        made.amount = raw;
        made.effective_amount = landed;
        made.is_damage = damage;
        return made;
    };
    // Newest first: a heal that came too late, the hit that killed, one before it
    const std::vector<TargetCombatEvent> events = {event(90000, 0, false), event(900000, 10000, true),
                                                   event(873161, 535994, true), event(103100, 28302, true)};
    CHECK(death_view::lastHit(events) == &events[1]);
    CHECK(death_view::lastHit({}) == nullptr);
    CHECK(death_view::tooSmall(events[1], 1016004, 7.0f));    // kept by lastHit, not by its size
    CHECK_FALSE(death_view::tooSmall(events[2], 1016004, 7.0f));
    CHECK(death_view::tooSmall(events[3], 1016004, 7.0f));    // 10% before armour, 3% landed
    CHECK_FALSE(death_view::tooSmall(events[3], 1016004, 0.0f));
    CHECK_FALSE(death_view::tooSmall(events[3], 0, 7.0f));
}
