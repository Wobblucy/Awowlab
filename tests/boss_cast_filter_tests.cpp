// Which enemy casts the band shows: bosses on, trash off, and the user's
// choices on top, kept by npc and spell.
#include <catch2/catch_test_macros.hpp>
#include "UI/BossTimerSettings.h"

namespace {
constexpr uint32_t kBoss = 194181;    // Vexamus
constexpr uint32_t kTrash = 196694;
constexpr uint32_t kOrbs = 385958;
constexpr uint32_t kBolt = 387691;
}  // namespace

TEST_CASE("bosses' casts show and trash casts don't until the user says", "[boss-casts]") {
    BossCastFilter filter;
    CHECK(filter.isShown(kBoss, kOrbs, true));
    CHECK_FALSE(filter.isShown(kTrash, kBolt, false));
    // Melee never shows
    CHECK_FALSE(filter.isShown(kBoss, 1, true));
    CHECK_FALSE(filter.isShown(kBoss, 0, true));

    filter.setShown(kBoss, kOrbs, true, false);
    filter.setShown(kTrash, kBolt, false, true);
    CHECK_FALSE(filter.isShown(kBoss, kOrbs, true));
    CHECK(filter.isShown(kTrash, kBolt, false));
    CHECK(filter.changedCount() == 2);
    // The same spell from another enemy keeps its own default
    CHECK(filter.isShown(kBoss + 1, kOrbs, true));

    // Back to the default is no longer a choice
    filter.setShown(kBoss, kOrbs, true, true);
    CHECK(filter.isDefault(kBoss, kOrbs));
    filter.useDefaults();
    CHECK(filter.changedCount() == 0);
}

TEST_CASE("a hidden boss cast stays hidden after the settings are read again", "[boss-casts]") {
    // Every load used to turn every cast back on; nothing is written at load now
    BossTimerSettings settings;
    settings.casts.setShown(kBoss, kOrbs, true, false);
    settings.groupingWindowMs = 3000;
    settings.nextWithinSeconds = 60.0f;
    settings.showPhases = false;
    const BossTimerSettings read = BossTimerSettings::deserializeFromJson(settings.serializeToJson());
    CHECK_FALSE(read.casts.isShown(kBoss, kOrbs, true));
    CHECK(read.groupingWindowMs == 3000);
    CHECK(read.nextWithinSeconds == 60.0f);
    CHECK_FALSE(read.showPhases);
    CHECK(read.showDeaths);
}

TEST_CASE("an older file's spell list is left behind", "[boss-casts]") {
    // Version 2 kept a list of every spell seen, rewritten at every load
    const BossTimerSettings read = BossTimerSettings::deserializeFromJson(
        R"({"version":2,"enabled":false,"groupingWindowMs":10000,"upcomingWindowSeconds":15.0,
            "enabledSpellIds":[385958,387691]})");
    CHECK_FALSE(read.enabled);
    CHECK(read.groupingWindowMs == 10000);
    CHECK(read.nextWithinSeconds == 15.0f);
    CHECK(read.casts.changedCount() == 0);
    CHECK_FALSE(read.casts.isShown(kTrash, kBolt, false));
}

TEST_CASE("spells that share a name share a line, and its check covers every id", "[boss-casts]") {
    // The key log's trash casts Assimilation and Venom Jet under two ids each
    constexpr uint32_t kJetA = 1001;
    constexpr uint32_t kJetB = 1002;
    constexpr uint32_t kAssimA = 2001;
    constexpr uint32_t kAssimB = 2002;
    constexpr uint32_t kNoName = 3001;
    const auto nameOf = [](uint32_t id) -> std::string {
        if (id == kJetA || id == kJetB) return "Venom Jet";
        if (id == kAssimA || id == kAssimB) return "Assimilation";
        return "";
    };
    const auto lines = BossCastFilter::byName(
        {{kJetA, 9}, {kAssimA, 6}, {kJetB, 4}, {kNoName, 3}, {kAssimB, 2}, {kNoName + 1, 1}}, nameOf);
    REQUIRE(lines.size() == 4);
    CHECK(lines[0].name == "Venom Jet");
    CHECK(lines[0].spellIds == std::vector<uint32_t>{kJetA, kJetB});
    CHECK(lines[0].casts == 13);
    CHECK(lines[1].name == "Assimilation");
    CHECK(lines[1].casts == 8);
    // Spells without a name are not run together
    CHECK(lines[2].spellIds == std::vector<uint32_t>{kNoName});
    CHECK(lines[3].spellIds == std::vector<uint32_t>{kNoName + 1});

    // A choice stored for one id, as an older version kept it, shows as mixed
    BossCastFilter filter;
    filter.setShown(kTrash, kJetA, false, true);
    CHECK(filter.shownCount(kTrash, lines[0].spellIds, false) == 1);
    CHECK(filter.anyChosen(kTrash, lines[0].spellIds));
    CHECK_FALSE(filter.anyChosen(kTrash, lines[1].spellIds));

    // The line's check turns every id on, and each is still kept by npc and spell
    filter.setShown(kTrash, lines[0].spellIds, false, true);
    CHECK(filter.shownCount(kTrash, lines[0].spellIds, false) == 2);
    CHECK(filter.isShown(kTrash, kJetB, false));
    CHECK(filter.changedCount() == 2);
    filter.setShown(kTrash, lines[0].spellIds, false, false);
    CHECK(filter.shownCount(kTrash, lines[0].spellIds, false) == 0);
    CHECK(filter.changedCount() == 0);

    // Use the default on a line clears every id behind it
    filter.setShown(kBoss, lines[1].spellIds, true, false);
    CHECK(filter.changedCount() == 2);
    filter.useDefault(kBoss, lines[1].spellIds);
    CHECK(filter.changedCount() == 0);
}
