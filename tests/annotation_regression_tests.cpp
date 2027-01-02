// Regression tests for trigger and annotation files. These are shared between
// players, so the loaders have to cope with whatever is in them.
#include <catch2/catch_all.hpp>
#include "AutoAnnotationTriggerManager.h"
#include "AutoAnnotationTypes.h"
#include "AnnotationLooks.h"
#include "TriggerSentence.h"
#include "TriggerEvaluators/UntilEventEvaluator.h"
#include "../AwowLab/Core/LocalizationManager.h"
#include "../AwowLab/AnnotationManager/src/AnnotationSerializer.h"
#include "../AwowLab/Core/CurrentEncounter.h"
#include "AnnotationManager.h"
#include "AnnotationMotionCalculator.h"
#include "AssetResolver.h"
#include "Core/Utils/OldCodePage.h"
#include "Database/AuraDatabase.h"
#include "Database/EventDatabase.h"
#include "Database/SpellCastDatabase.h"
#include "Core/StringInterner.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <unordered_set>

TEST_CASE("A trail interval of zero is clamped on load", "[annotation][trigger]") {
    // The trail loop steps by this interval, so zero never finishes. Snapshot
    // imports come through this same reader.
    AutoAnnotationTriggerManager manager;
    REQUIRE(manager.deserializeTriggersFromJson(R"({"version":1,"triggers":[
        {"category":"Actor","actorNameFilter":"Void Orb","timing":"ActorTrail","trailIntervalMs":0},
        {"category":"Actor","actorNameFilter":"Void Orb","timing":"ActorTrail","trailIntervalMs":-500}
    ]})"));

    REQUIRE(manager.getTriggers().size() == 2);
    for (const auto& trigger : manager.getTriggers()) {
        CHECK(trigger.trailIntervalMs >= kMinTrailIntervalMs);
    }
}

TEST_CASE("A trigger file cannot claim more stack colours than there are",
          "[annotation][trigger]") {
    // stackColors holds four entries. A count of 200 used to sort 200 of them.
    const std::string encounter = "AwowLab Stack Colour Test";
    std::filesystem::create_directories("triggers");
    const std::filesystem::path file = std::filesystem::path("triggers") / (encounter + ".json");
    {
        std::ofstream out(file, std::ios::binary);
        out << R"({"version":1,"triggers":[{"spell_id":1234,"timing":"OnDebuffApplied",
            "stackColorCount":200,"stackColors":[{"stackCount":1},{"stackCount":3},5]}]})";
    }

    CurrentEncounter::instance().set(encounter);
    AutoAnnotationTriggerManager manager;
    manager.loadFromFile();
    CurrentEncounter::instance().clear();
    std::filesystem::remove(file);
    std::error_code ec;
    std::filesystem::remove("triggers", ec);  // fails harmlessly unless empty

    REQUIRE(manager.getTriggers().size() == 1);
    const auto& trigger = manager.getTriggers()[0];
    CHECK(trigger.stackColorCount <= trigger.stackColors.size());
    CHECK(trigger.stackColors[0].stackCount == 3);
}

TEST_CASE("On Cast Start timing and the Source to Target anchor survive a save",
          "[annotation][trigger]") {
    AutoAnnotationTrigger trigger;
    trigger.id = 1;
    trigger.spell_id = 4321;
    trigger.timing = TriggerTiming::OnCastStart;
    trigger.anchor = TriggerAnchor::SourceToTarget;

    const std::string json =
        AutoAnnotationTriggerManager::serializeTriggersToJson({trigger}, nullptr);
    AutoAnnotationTriggerManager manager;
    REQUIRE(manager.deserializeTriggersFromJson(json));

    REQUIRE(manager.getTriggers().size() == 1);
    CHECK(manager.getTriggers()[0].timing == TriggerTiming::OnCastStart);
    CHECK(manager.getTriggers()[0].anchor == TriggerAnchor::SourceToTarget);
}

namespace {

// Every field away from its default, so a reader that drops one shows up
AutoAnnotationTrigger makeFullyConfiguredTrigger() {
    AutoAnnotationTrigger trigger;
    trigger.id = 1;
    trigger.category = TriggerCategory::Spell;
    trigger.spell_id = 98765;
    trigger.creature_guid = "Creature-0-1-2-3-4-5";
    trigger.creature_name = "Test Boss";
    trigger.sourceFilter = SourceFilter::EnvironmentOnly;
    trigger.actorNameFilter = "Void Orb";
    trigger.trailIntervalMs = 750;
    trigger.deathBehavior = ActorDeathBehavior::FadeOverTime;
    trigger.timing = TriggerTiming::Tether;
    trigger.anchor = TriggerAnchor::CasterFacing;
    trigger.shape = AnnotationShape::Donut;
    trigger.color = {0.25f, 0.5f, 0.75f, 0.125f};
    trigger.dimensions = {12.5f, 3.0f, 45.0f, 0.5f};
    trigger.pointCount = 9;
    trigger.visualStyle = AnnotationVisualStyle::RippleRings;
    trigger.stripeSpacing = 4.5f;
    trigger.rippleSpeed = 7.25f;
    trigger.rippleCount = 2.0f;
    trigger.enableEdgeFade = true;
    trigger.enableGlow = true;
    trigger.enableOutline = true;
    trigger.enableGradient = true;
    trigger.edgeFadeWidth = 0.25f;
    trigger.outlineWidth = 0.125f;
    trigger.glowIntensity = 1.5f;
    trigger.useSecondaryColor = true;
    trigger.useInnerZoneColor = true;
    trigger.secondaryColor = {0.125f, 0.25f, 0.375f, 0.5f};
    trigger.innerZoneColor = {0.5f, 0.625f, 0.75f, 0.875f};
    trigger.durationType = AnnotationDuration::Encounter;
    trigger.durationMs = 4500;
    trigger.leadTimeMs = 1500;
    trigger.castExtendMs = 2500;
    trigger.offsetX = -3.5f;
    trigger.offsetY = 6.25f;
    trigger.minStacks = 2;
    trigger.maxStacks = 8;
    trigger.stackColorCount = 2;
    trigger.stackColors[0] = {5, {1.0f, 0.0f, 0.0f, 1.0f}};
    trigger.stackColors[1] = {3, {0.0f, 1.0f, 0.0f, 1.0f}};
    trigger.motion.type = AnnotationMotionType::Projectile;
    trigger.motion.rotationSpeed_degPerSec = 90.0f;
    trigger.motion.endOffsetX = 10.0f;
    trigger.motion.endOffsetY = -10.0f;
    trigger.motion.travelTime_ms = 1250;
    trigger.motion.endBehavior = ProjectileEndBehavior::Disappear;
    trigger.motion.endMode = ProjectileEndMode::ToTarget;
    trigger.motion.projectileDistance = 22.5f;
    trigger.motion.facingOffset_deg = 15.0f;
    trigger.motion.returnToOrigin = true;
    trigger.motion.dropsPerSecond = 3.0f;
    trigger.motion.dropRadius = 2.5f;
    trigger.motion.dropLifetime_ms = 6000;
    trigger.copies = 3;
    trigger.copiesApart_deg = 17.5f;
    trigger.estimate = true;
    trigger.enabled = false;
    trigger.ignoreEarlyPullCasts = true;
    trigger.isNegation = true;
    trigger.negatesSpellIds = {111, 222};
    trigger.untilSpellId = 333;
    trigger.untilEvent = UntilEvent::AuraApplied;
    trigger.untilMatch = UntilMatch::SameUnit;
    trigger.untilRadius = 7.5f;
    return trigger;
}

} // namespace

TEST_CASE("Every trigger field survives a snapshot round trip", "[annotation][trigger]") {
    const AutoAnnotationTrigger original = makeFullyConfiguredTrigger();
    const std::string json =
        AutoAnnotationTriggerManager::serializeTriggersToJson({original}, nullptr);

    AutoAnnotationTriggerManager manager;
    REQUIRE(manager.deserializeTriggersFromJson(json));
    REQUIRE(manager.getTriggers().size() == 1);
    CHECK(AutoAnnotationTriggerManager::serializeTriggersToJson(manager.getTriggers(), nullptr) == json);
}

TEST_CASE("Every trigger field survives a save to the trigger folder", "[annotation][trigger]") {
    const std::string encounter = "AwowLab Round Trip Test";
    const AutoAnnotationTrigger original = makeFullyConfiguredTrigger();
    const std::string json =
        AutoAnnotationTriggerManager::serializeTriggersToJson({original}, nullptr, encounter);

    std::filesystem::create_directories("triggers");
    const std::filesystem::path file = std::filesystem::path("triggers") / (encounter + ".json");
    {
        std::ofstream out(file, std::ios::binary);
        out << json;
    }

    CurrentEncounter::instance().set(encounter);
    AutoAnnotationTriggerManager manager;
    manager.loadFromFile();
    CurrentEncounter::instance().clear();
    std::filesystem::remove(file);
    std::error_code ec;
    std::filesystem::remove("triggers", ec);

    REQUIRE(manager.getTriggers().size() == 1);
    CHECK(AutoAnnotationTriggerManager::serializeTriggersToJson(manager.getTriggers(), nullptr, encounter) == json);
}

TEST_CASE("Trigger files keep reading the older field spellings", "[annotation][trigger]") {
    const std::string encounter = "AwowLab Legacy Field Test";
    std::filesystem::create_directories("triggers");
    const std::filesystem::path file = std::filesystem::path("triggers") / (encounter + ".json");
    {
        std::ofstream out(file, std::ios::binary);
        out << R"({"version":1,"triggers":[
            {"spell_id":1,"timing":"FixateLine","showUncertainty":true},
            {"timing":"OnDebuffApplied"},
            {"category":"Actor","timing":"ActorSpawn","anchor":"Nowhere"}
        ]})";
    }

    CurrentEncounter::instance().set(encounter);
    AutoAnnotationTriggerManager manager;
    manager.loadFromFile();
    CurrentEncounter::instance().clear();
    std::filesystem::remove(file);
    std::error_code ec;
    std::filesystem::remove("triggers", ec);

    // The spell trigger without a spell id is dropped; actor triggers need none
    REQUIRE(manager.getTriggers().size() == 2);
    CHECK(manager.getTriggers()[0].timing == TriggerTiming::Fixate);
    CHECK(manager.getTriggers()[0].visualStyle == AnnotationVisualStyle::Hatched);
    CHECK(manager.getTriggers()[1].category == TriggerCategory::Actor);
    CHECK(manager.getTriggers()[1].anchor == TriggerAnchor::Target);
}

TEST_CASE("The rule editor keeps rotation in radians and stack colours sorted",
          "[annotation][trigger][mapnotes]") {
    AutoAnnotationTrigger trigger;
    trigger.shape = AnnotationShape::Cone;
    map_notes::setRotationDegrees(trigger, 90.0f);
    CHECK(trigger.dimensions[3] == Catch::Approx(1.5707963f));
    CHECK(map_notes::rotationDegrees(trigger) == Catch::Approx(90.0f));

    // Entered lowest first, and one more than the four slots
    AutoAnnotationTrigger::StackColorThreshold entered[5];
    for (int i = 0; i < 5; ++i) {
        entered[i].stackCount = static_cast<uint8_t>(i + 1);
        entered[i].color = {0.1f * static_cast<float>(i), 0.0f, 0.0f, 1.0f};
    }
    map_notes::setStackColours(trigger, entered, 5);
    REQUIRE(trigger.stackColorCount == 4);
    CHECK(trigger.stackColors[0].stackCount == 4);
    CHECK(trigger.stackColors[3].stackCount == 1);
    CHECK(trigger.getColorForStacks(3) == entered[2].color);
}

TEST_CASE("A wrongly typed annotation field skips that annotation",
          "[annotation][serializer]") {
    std::vector<Annotation> annotations;
    uint64_t maxId = 0;
    REQUIRE(AnnotationSerializer::fromJson(R"({"version":1,"annotations":[
        {"id":1,"shape":"circle","worldX":10.0,"worldY":20.0,"anchorMode":"world"},
        {"id":2,"shape":5},
        {"id":3,"color":["red"]},
        {"id":"4"},
        {"id":5,"visible":"yes"},
        7
    ]})", annotations, maxId));

    REQUIRE(annotations.size() == 1);
    CHECK(annotations[0].id == 1);

    // A bad version is a rejected file, not an assert
    CHECK_FALSE(AnnotationSerializer::fromJson(R"({"version":"1","annotations":[]})",
                                               annotations, maxId));

    const auto shared = AnnotationSerializer::fromShareableJson(R"({"version":1,"annotations":[
        {"x":1.0,"y":2.0},
        {"x":"1","y":2.0}
    ]})");
    CHECK(shared.size() == 1);
}

TEST_CASE("Every look a rule is given reads back as that look", "[annotation][trigger][mapnotes]") {
    for (int i = 0; i < map_notes::kLookCount; ++i) {
        const auto look = static_cast<map_notes::Look>(i);
        AutoAnnotationTrigger trigger;
        trigger.spell_id = 4242;
        trigger.visualStyle = AnnotationVisualStyle::Striped;
        map_notes::applyLook(trigger, look);
        INFO(map_notes::lookId(look));
        REQUIRE(map_notes::lookOf(trigger).has_value());
        CHECK(*map_notes::lookOf(trigger) == look);
        CHECK(trigger.look == map_notes::lookId(look));
        // What the look doesn't decide is left alone
        CHECK(trigger.visualStyle == AnnotationVisualStyle::Striped);
        CHECK(trigger.spell_id == 4242u);
    }
    // Sizes from the log are used, the rest come from the look
    map_notes::LookSizes measured;
    measured.radius = 5.0f;
    AutoAnnotationTrigger soak;
    map_notes::applyLook(soak, map_notes::Look::Soak, &measured);
    CHECK(soak.dimensions[0] == 5.0f);
    CHECK(soak.durationMs == 6000);

    // A star on the caster is no look of ours
    AutoAnnotationTrigger own;
    own.shape = AnnotationShape::Star;
    own.anchor = TriggerAnchor::Caster;
    CHECK_FALSE(map_notes::lookOf(own).has_value());
}

namespace {

bool loadEnglish() {
    return LocalizationManager::instance().loadTranslations(LANG_DIR);
}

bool hasUnfilledSlot(const map_notes::RuleSentence& sentence) {
    for (int i = 0; i < sentence.count(); ++i) {
        if (sentence.runs()[i].text.find('{') != std::string_view::npos) return true;
    }
    return false;
}

}  // namespace

TEST_CASE("Every kind of event reads as a whole sentence", "[annotation][trigger][mapnotes]") {
    REQUIRE(loadEnglish());
    LocalizationManager::instance().setLocale(Locale::en_US);
    const TriggerTiming timings[] = {
        TriggerTiming::OnCastSuccess, TriggerTiming::OnCastStart, TriggerTiming::DuringCast,
        TriggerTiming::OnDamage, TriggerTiming::OnDamageTaken, TriggerTiming::OnDebuffApplied,
        TriggerTiming::DuringDebuff, TriggerTiming::OnDebuffEnd, TriggerTiming::Fixate, TriggerTiming::Tether,
        TriggerTiming::OnBuffApplied, TriggerTiming::DuringBuff, TriggerTiming::OnBuffEnd,
        TriggerTiming::ActorFollow, TriggerTiming::ActorTrail, TriggerTiming::ActorSpawn, TriggerTiming::ActorDeath};
    const AnnotationShape shapes[] = {AnnotationShape::Circle, AnnotationShape::Rectangle, AnnotationShape::Cone,
                                      AnnotationShape::Line, AnnotationShape::Star, AnnotationShape::Donut};
    for (const TriggerTiming timing : timings) {
        for (const AnnotationShape shape : shapes) {
            for (const bool suggestion : {false, true}) {
                AutoAnnotationTrigger trigger;
                trigger.category = AutoAnnotationTrigger::isActorTiming(timing) ? TriggerCategory::Actor
                                                                                 : TriggerCategory::Spell;
                trigger.timing = timing;
                trigger.shape = shape;
                trigger.creature_name = "Ssyrath";
                trigger.actorNameFilter = "Void Orb";
                map_notes::RuleSentence sentence;
                sentence.update(trigger, "Coiling Quake", suggestion);
                INFO(map_notes::ruleTemplateKey(timing, suggestion) << " " << sentence.plain());
                CHECK(sentence.count() > 1);
                CHECK_FALSE(hasUnfilledSlot(sentence));
                CHECK(sentence.plain().find("mapnotes.") == std::string::npos);
            }
        }
    }
    AutoAnnotationTrigger soak;
    map_notes::applyLook(soak, map_notes::Look::Soak);
    soak.creature_name = "Ssyrath";
    map_notes::RuleSentence sentence;
    sentence.update(soak, "Coiling Quake", false);
    CHECK(sentence.plain() == "When Ssyrath casts Coiling Quake, draw a circle of 8 yd on the target for 6 s.");
}

TEST_CASE("Dismissed suggestions and looks are kept in the trigger file", "[annotation][trigger][mapnotes]") {
    AutoAnnotationTriggerManager manager;
    REQUIRE(manager.loadFromJson(R"({"version":1,"triggers":[
        {"spell_id":10,"timing":"OnCastSuccess","look":"soak","suggestedRole":4}
    ],"dismissed":[77,88]})"));
    REQUIRE(manager.getTriggers().size() == 1);
    CHECK(manager.getTriggers()[0].look == "soak");
    CHECK(manager.getTriggers()[0].suggestedRole == 4);
    CHECK(manager.isDismissed(77));
    CHECK(manager.isDismissed(88));
    CHECK_FALSE(manager.isDismissed(10));

    const std::string saved = AutoAnnotationTriggerManager::serializeTriggersToJson(
        manager.getTriggers(), nullptr, "Test", &manager.dismissed());
    AutoAnnotationTriggerManager again;
    REQUIRE(again.loadFromJson(saved));
    CHECK(again.isDismissed(77));
    CHECK(again.getTriggers()[0].look == "soak");

    // An old file has neither and loads as it always did
    AutoAnnotationTriggerManager old;
    REQUIRE(old.loadFromJson(R"({"version":1,"triggers":[{"spell_id":10}]})"));
    CHECK(old.dismissed().empty());
    CHECK(old.getTriggers()[0].look.empty());
    CHECK(old.getTriggers()[0].enabled);
}

TEST_CASE("Every shipped rule loads switched on and reads as a sentence", "[annotation][trigger][mapnotes]") {
    REQUIRE(loadEnglish());
    LocalizationManager::instance().setLocale(Locale::en_US);
    int rules = 0;
    for (const auto& entry : std::filesystem::directory_iterator(TRIGGERS_DIR)) {
        // "-manual.json" holds placed notes, not rules
        if (entry.path().extension() != ".json" || entry.path().filename().string().starts_with("-")) continue;
        std::ifstream in(entry.path(), std::ios::binary);
        const std::string json((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        AutoAnnotationTriggerManager manager;
        INFO(entry.path().filename().string());
        REQUIRE(manager.loadFromJson(json));
        for (const AutoAnnotationTrigger& trigger : manager.getTriggers()) {
            ++rules;
            CHECK(trigger.enabled);
            map_notes::RuleSentence sentence;
            sentence.update(trigger, "", false);
            CHECK_FALSE(hasUnfilledSlot(sentence));
        }
    }
    CHECK(rules > 0);
}

TEST_CASE("A trigger's list name covers every shape and anchor", "[annotation][trigger]") {
    AutoAnnotationTrigger trigger;
    trigger.shape = AnnotationShape::Donut;
    trigger.anchor = TriggerAnchor::SourceToTarget;
    CHECK(trigger.getDisplayName("Soak") == "Soak -> Donut @ Caster to Target");
}

TEST_CASE("Fade Over Time fades a trail mark out after its actor dies", "[annotation][trigger]") {
    CachedAnnotationEvent event{};
    event.isActorTrigger = true;
    event.deathBehavior = ActorDeathBehavior::FadeOverTime;
    event.timestamp_ms = 1000;
    event.eventTimestamp_ms = 1000;
    event.actorDeathTime_ms = 5000;

    // An encounter-long mark ends a fade's length after the death
    auto fade = trigger_eval::deathFadeFor(event, INT32_MAX);
    REQUIRE(fade.fades());
    CHECK(fade.start == 5000);
    CHECK(fade.end == 5000 + trigger_eval::kActorDeathFadeMs);
    CHECK(trigger_eval::deathFadeAlpha(fade, 4000) == 1.0f);
    CHECK(trigger_eval::deathFadeAlpha(fade, 5000 + trigger_eval::kActorDeathFadeMs / 2)
          == Catch::Approx(0.5f));

    // A mark that expires before the death is left alone
    CHECK_FALSE(trigger_eval::deathFadeFor(event, 4000).fades());

    // Persist at Death Spot does not fade
    event.deathBehavior = ActorDeathBehavior::PersistAtDeathSpot;
    CHECK_FALSE(trigger_eval::deathFadeFor(event, INT32_MAX).fades());
}

TEST_CASE("Fade Over Time holds the last follow sample through the fade", "[annotation][trigger]") {
    CachedAnnotationEvent last{};
    last.isActorTrigger = true;
    last.deathBehavior = ActorDeathBehavior::FadeOverTime;
    last.isDuringDebuffSample = true;
    last.actorDeathTime_ms = 5000;
    last.timestamp_ms = 4750;
    last.eventTimestamp_ms = 4750;
    last.sampleDurationMs = 250;

    auto fade = trigger_eval::deathFadeFor(last, 5000);
    REQUIRE(fade.fades());
    CHECK(fade.start == 5000);
    CHECK(fade.end == 5000 + trigger_eval::kActorDeathFadeMs);

    CachedAnnotationEvent earlier = last;
    earlier.timestamp_ms = 4000;
    earlier.eventTimestamp_ms = 4000;
    CHECK_FALSE(trigger_eval::deathFadeFor(earlier, 4250).fades());
}

TEST_CASE("A rule without a later event loads and saves as before", "[annotation][trigger][until]") {
    AutoAnnotationTriggerManager manager;
    REQUIRE(manager.loadFromJson(R"({"version":1,"triggers":[{"spell_id":10,"timing":"OnDebuffEnd"}]})"));
    const AutoAnnotationTrigger& old = manager.getTriggers()[0];
    CHECK_FALSE(old.endsOnEvent());
    CHECK(old.untilEvent == UntilEvent::Hit);
    CHECK(old.untilMatch == UntilMatch::Near);
    const std::string saved = AutoAnnotationTriggerManager::serializeTriggersToJson(manager.getTriggers(), nullptr);
    CHECK(saved.find("until") == std::string::npos);

    // Set, it is written and read back; unknown names and a negative radius are not trusted
    AutoAnnotationTriggerManager set;
    REQUIRE(set.loadFromJson(R"({"version":1,"triggers":[
        {"spell_id":10,"timing":"OnDebuffEnd","untilSpellId":20,"untilEvent":"AuraApplied","untilMatch":"Oldest","untilRadius":6},
        {"spell_id":11,"untilSpellId":"20","untilEvent":"Explodes","untilMatch":3,"untilRadius":-4}
    ]})"));
    const auto& rules = set.getTriggers();
    CHECK(rules[0].untilSpellId == 20u);
    CHECK(rules[0].untilEvent == UntilEvent::AuraApplied);
    CHECK(rules[0].untilMatch == UntilMatch::Oldest);
    CHECK(rules[0].untilRadius == 6.0f);
    CHECK_FALSE(rules[1].endsOnEvent());
    CHECK(rules[1].untilEvent == UntilEvent::Hit);
    CHECK(rules[1].untilMatch == UntilMatch::Near);
    CHECK(rules[1].untilRadius == 0.0f);
    const std::string again = AutoAnnotationTriggerManager::serializeTriggersToJson({rules[0]}, nullptr);
    CHECK(again.find("\"untilSpellId\":20") != std::string::npos);
    CHECK(again.find("\"untilMatch\":\"Oldest\"") != std::string::npos);
}

namespace {

CachedAnnotationEvent dropAt(uint64_t triggerId, int32_t time, float x, float y, const char* unit) {
    CachedAnnotationEvent note{};
    note.triggerId = triggerId;
    note.timestamp_ms = time;
    note.eventTimestamp_ms = time;
    note.worldX = x;
    note.worldY = y;
    note.targetGuid = unit;
    note.negatedAt_ms = INT32_MAX;
    return note;
}

trigger_eval::LaterEvent laterAt(int32_t time, float x, float y, const char* unit) {
    trigger_eval::LaterEvent event;
    event.time_ms = time;
    event.x = x;
    event.y = y;
    event.hasPosition = true;
    event.unit = unit;
    return event;
}

}  // namespace

TEST_CASE("A raid-wide debuff takes away the oldest ball, once per moment", "[annotation][trigger][until]") {
    // Venomous Surge on Mythic Sszorak: each expiring debuff drops a ball;
    // touching one puts Viscous Cyst on the whole raid in the same instant
    AutoAnnotationTrigger rule;
    rule.id = 7;
    rule.timing = TriggerTiming::OnDebuffEnd;
    rule.durationMs = 120000;
    rule.untilSpellId = 1287205;
    rule.untilEvent = UntilEvent::AuraApplied;
    rule.untilMatch = UntilMatch::Oldest;

    std::vector<CachedAnnotationEvent> notes = {
        dropAt(7, 1000, 0.0f, 0.0f, "Player-A"),
        dropAt(7, 3000, 50.0f, 0.0f, "Player-B"),
        dropAt(7, 5000, 20.0f, 0.0f, "Player-C"),
        dropAt(9, 1000, 0.0f, 0.0f, "Player-A"),   // another rule's note is left alone
    };
    const std::vector<trigger_eval::LaterEvent> raid = {
        laterAt(500, 0.0f, 0.0f, "Player-X"),      // before any ball: nothing to take
        laterAt(20000, 9.0f, 9.0f, "Player-D"),    // the first touch, on twenty players
        laterAt(20001, 9.0f, 9.0f, "Player-E"),
        laterAt(20002, 9.0f, 9.0f, "Player-F"),
        laterAt(40000, 9.0f, 9.0f, "Player-G"),    // the second touch
    };
    trigger_eval::endNotesOn(rule, raid, notes);
    CHECK(notes[0].negatedAt_ms == 20000);
    CHECK(notes[1].negatedAt_ms == 40000);
    CHECK(notes[2].negatedAt_ms == INT32_MAX);
    CHECK(notes[3].negatedAt_ms == INT32_MAX);

    // Past its longest time a ball is already gone and nothing takes it away
    std::vector<CachedAnnotationEvent> late = {dropAt(7, 1000, 0.0f, 0.0f, "Player-A")};
    trigger_eval::endNotesOn(rule, {laterAt(121001, 0.0f, 0.0f, "Player-B")}, late);
    CHECK(late[0].negatedAt_ms == INT32_MAX);

    // Without a later event the rule changes nothing
    rule.untilSpellId = 0;
    std::vector<CachedAnnotationEvent> untouched = {dropAt(7, 1000, 0.0f, 0.0f, "Player-A")};
    trigger_eval::endNotesOn(rule, raid, untouched);
    CHECK(untouched[0].negatedAt_ms == INT32_MAX);
}

TEST_CASE("A later event takes away the nearest note within reach", "[annotation][trigger][until]") {
    AutoAnnotationTrigger rule;
    rule.id = 7;
    rule.timing = TriggerTiming::OnDebuffEnd;
    rule.durationMs = 120000;
    rule.untilSpellId = 1287205;
    rule.untilRadius = 8.0f;

    std::vector<CachedAnnotationEvent> notes = {
        dropAt(7, 1000, 0.0f, 0.0f, "Player-A"),
        dropAt(7, 3000, 50.0f, 0.0f, "Player-B"),
    };
    const std::vector<trigger_eval::LaterEvent> hits = {
        laterAt(20000, 30.0f, 0.0f, "Player-D"),   // too far from either
        laterAt(20000, 2.0f, 1.0f, "Player-E"),    // stands on the first
        laterAt(20000, 3.0f, 0.0f, "Player-F"),    // the same hit, the first is gone
        laterAt(40000, 49.0f, 0.0f, "Player-G"),
    };
    trigger_eval::endNotesOn(rule, hits, notes);
    CHECK(notes[0].negatedAt_ms == 20000);
    CHECK(notes[1].negatedAt_ms == 40000);
}

TEST_CASE("A later event on the same player takes away that player's note", "[annotation][trigger][until]") {
    AutoAnnotationTrigger rule;
    rule.id = 3;
    rule.timing = TriggerTiming::OnDebuffApplied;
    rule.durationType = AnnotationDuration::Encounter;
    rule.untilSpellId = 55;
    rule.untilEvent = UntilEvent::AuraApplied;
    rule.untilMatch = UntilMatch::SameUnit;

    std::vector<CachedAnnotationEvent> notes = {
        dropAt(3, 1000, 0.0f, 0.0f, "Player-A"),
        dropAt(3, 2000, 0.0f, 0.0f, "Player-B"),
    };
    CachedAnnotationEvent sample = dropAt(3, 1500, 0.0f, 0.0f, "Player-B");
    sample.isDuringDebuffSample = true;
    notes.push_back(sample);
    trigger_eval::endNotesOn(rule, {laterAt(5000, 100.0f, 100.0f, "Player-B")}, notes);
    CHECK(notes[0].negatedAt_ms == INT32_MAX);
    CHECK(notes[1].negatedAt_ms == 5000);
    CHECK(notes[2].negatedAt_ms == INT32_MAX);
}

TEST_CASE("A rule that ends on a later event says so", "[annotation][trigger][mapnotes][until]") {
    REQUIRE(loadEnglish());
    LocalizationManager::instance().setLocale(Locale::en_US);
    const TriggerTiming timings[] = {
        TriggerTiming::OnCastSuccess, TriggerTiming::OnCastStart, TriggerTiming::OnDamage,
        TriggerTiming::OnDamageTaken, TriggerTiming::OnDebuffApplied, TriggerTiming::OnDebuffEnd,
        TriggerTiming::OnBuffApplied, TriggerTiming::OnBuffEnd, TriggerTiming::ActorSpawn, TriggerTiming::ActorDeath};
    const UntilEvent events[] = {UntilEvent::Hit, UntilEvent::AuraApplied, UntilEvent::CastSuccess};
    const UntilMatch matches[] = {UntilMatch::Near, UntilMatch::SameUnit, UntilMatch::Oldest};
    for (const TriggerTiming timing : timings) {
        for (const UntilEvent event : events) {
            for (const UntilMatch match : matches) {
                AutoAnnotationTrigger trigger;
                trigger.category = AutoAnnotationTrigger::isActorTiming(timing) ? TriggerCategory::Actor
                                                                                 : TriggerCategory::Spell;
                trigger.timing = timing;
                trigger.creature_name = "Sszorak";
                trigger.untilSpellId = 1287205;
                trigger.untilEvent = event;
                trigger.untilMatch = match;
                map_notes::RuleSentence sentence;
                sentence.update(trigger, "Venomous Surge", false, "Viscous Cyst");
                INFO(sentence.plain());
                CHECK_FALSE(hasUnfilledSlot(sentence));
                CHECK(sentence.plain().find("mapnotes.") == std::string::npos);
                CHECK(sentence.plain().find("until") != std::string::npos);
            }
        }
    }
    AutoAnnotationTrigger drop;
    drop.timing = TriggerTiming::OnDebuffEnd;
    drop.dimensions[0] = 4.0f;
    drop.durationMs = 120000;
    drop.untilSpellId = 1287205;
    drop.untilEvent = UntilEvent::AuraApplied;
    drop.untilMatch = UntilMatch::Oldest;
    map_notes::RuleSentence sentence;
    sentence.update(drop, "Venomous Surge", false, "Viscous Cyst");
    CHECK(sentence.plain() == "When Venomous Surge ends on someone, draw a circle of 4 yd where they are until the next "
                              "Viscous Cyst lands, oldest first, at most 120 s.");
}

TEST_CASE("Placed notes save under their boss, and never without one", "[annotation][mapnotes]") {
    const std::string boss = "AwowLab Placed Note Test";
    const std::filesystem::path bossFile = awow::AssetResolver::getUserPath("triggers", boss + "-manual.json");
    const std::filesystem::path blankFile = awow::AssetResolver::getUserPath("triggers", "-manual.json");
    const bool blankExisted = std::filesystem::exists(blankFile);

    {
        AnnotationManager notes;
        notes.createAnnotation(AnnotationShape::Circle, 10.0f, 20.0f, 0);
        notes.saveForEncounter();    // No boss yet: nothing to name the file after
    }
    CHECK(std::filesystem::exists(blankFile) == blankExisted);

    {
        AnnotationManager notes;
        notes.setCurrentEncounter(1, boss, "");
        notes.createAnnotation(AnnotationShape::Circle, 10.0f, 20.0f, 0);
        notes.saveForEncounter();
    }
    CHECK(std::filesystem::exists(bossFile));

    {
        AnnotationManager notes;
        notes.setCurrentEncounter(1, boss, "");
        CHECK(notes.getAnnotationCount() == 1);
    }

    std::error_code ec;
    std::filesystem::remove(bossFile, ec);
    std::filesystem::remove(awow::AssetResolver::getUserPath("manual_annotations", boss + "-manual.json"), ec);
    std::filesystem::remove("manual_annotations", ec);    // Only goes if empty
    std::filesystem::remove(bossFile.parent_path(), ec);
}

TEST_CASE("Shipped rules load from data, and a user's own copy wins", "[annotation][trigger]") {
    const std::string boss = "AwowLab Shipped Rules Test";
    const std::filesystem::path shipped = std::filesystem::path("data") / "triggers" / (boss + ".json");
    const std::filesystem::path own = std::filesystem::path("triggers") / (boss + ".json");
    const auto write = [](const std::filesystem::path& file, const std::string& json) {
        std::filesystem::create_directories(file.parent_path());
        std::ofstream out(file, std::ios::binary);
        out << json;
    };
    const auto ruleCount = [] {
        AutoAnnotationTriggerManager manager;
        manager.loadFromFile();
        return manager.getTriggers().size();
    };

    AutoAnnotationTrigger rule = makeFullyConfiguredTrigger();
    write(shipped, AutoAnnotationTriggerManager::serializeTriggersToJson({rule, rule}, nullptr, boss));
    CurrentEncounter::instance().set(boss);
    const size_t fromData = ruleCount();
    write(own, AutoAnnotationTriggerManager::serializeTriggersToJson({rule}, nullptr, boss));
    const size_t fromOwn = ruleCount();
    CurrentEncounter::instance().clear();

    std::error_code ec;
    std::filesystem::remove(shipped, ec);
    std::filesystem::remove(own, ec);
    std::filesystem::remove("triggers", ec);    // Only go if empty
    std::filesystem::remove(std::filesystem::path("data") / "triggers", ec);
    std::filesystem::remove("data", ec);

    CHECK(fromData == 2);
    CHECK(fromOwn == 1);
}

TEST_CASE("Cast start rules fire for casts with a cast bar only", "[annotation][trigger][cast]") {
    // Every source records an instant as starting when it lands, so a start
    // of 0 never marked one. A cast given up part way did start.
    const std::string_view bossGuid = guidInterner().lookup(guidInterner().intern("Creature-0-0-0-0-77"));
    const std::string boss(bossGuid);
    std::vector<ActorEvent> positions;
    for (int32_t t = 0; t <= 20000; t += 250) {
        ActorEvent e;
        e.source_guid = bossGuid;
        e.source_actor = actorNameInterner().lookup(actorNameInterner().intern("Boss"));
        e.actor_type = ActorType::Creature;
        e.timestamp_ms = t;
        e.x_loc = 10.0f;
        e.y_loc = 20.0f;
        positions.push_back(e);
    }
    EventDatabase eventDb;
    eventDb.loadEvents(positions);

    auto cast = [&](int32_t start, int32_t end, bool cancelled) {
        SpellCastEvent c{};
        c.actor_guid = boss;
        c.spell_id = 4321;
        c.start_timestamp_ms = start;
        c.end_timestamp_ms = end;
        c.cancelled = cancelled;
        return c;
    };
    SpellCastDatabase casts;
    casts.loadSpellCasts({
        cast(2000, 2000, false),    // instant
        cast(5000, 7500, false),    // hard cast
        cast(9000, 10000, true),    // started, then given up
    });

    AutoAnnotationTrigger startRule;
    startRule.id = 1;
    startRule.spell_id = 4321;
    startRule.timing = TriggerTiming::OnCastStart;
    startRule.anchor = TriggerAnchor::Caster;
    AutoAnnotationTrigger successRule = startRule;
    successRule.id = 2;
    successRule.timing = TriggerTiming::OnCastSuccess;

    AutoAnnotationTriggerManager manager;
    REQUIRE(manager.deserializeTriggersFromJson(
        AutoAnnotationTriggerManager::serializeTriggersToJson({startRule, successRule}, nullptr)));
    manager.buildCache(&casts, nullptr, nullptr, &eventDb);

    std::vector<int32_t> starts, successes;
    for (const auto& e : manager.getCachedEvents()) {
        (e.triggerId == 1 ? starts : successes).push_back(e.eventTimestamp_ms);
    }
    std::sort(starts.begin(), starts.end());
    std::sort(successes.begin(), successes.end());
    CHECK(starts == std::vector<int32_t>{5000, 9000});
    // And the given-up cast never went off
    CHECK(successes == std::vector<int32_t>{2000, 7500});
}

TEST_CASE("A line at a mark's end starts where the caster stood before it", "[annotation][trigger]") {
    // Sszorak's Serpent's Fury: the mark comes off as his charge arrives, so
    // by then he stands on the marked player and the line would have no length
    const std::string_view bossGuid = guidInterner().lookup(guidInterner().intern("Creature-0-0-0-0-88"));
    const std::string_view playerGuid = guidInterner().lookup(guidInterner().intern("Player-1-00000088"));
    std::vector<ActorEvent> positions;
    for (int32_t t = 0; t <= 60000; t += 250) {
        ActorEvent e;
        e.source_guid = bossGuid;
        e.source_actor = actorNameInterner().lookup(actorNameInterner().intern("Boss"));
        e.actor_type = ActorType::Creature;
        e.timestamp_ms = t;
        e.x_loc = t < 39500 ? 10.0f : 60.0f;
        e.y_loc = 20.0f;
        positions.push_back(e);
        e.source_guid = playerGuid;
        e.source_actor = actorNameInterner().lookup(actorNameInterner().intern("Marked"));
        e.actor_type = ActorType::Player;
        e.x_loc = 60.0f;
        positions.push_back(e);
    }
    EventDatabase eventDb;
    eventDb.loadEvents(positions);

    auto mark = [&](int32_t at, AuraEventType what) {
        AuraEvent e;
        e.target_guid = std::string(playerGuid);
        e.source_guid = std::string(bossGuid);
        e.spell_id = 1305621;
        e.aura_type = AuraType::DEBUFF;
        e.timestamp_ms = at;
        e.event_type = what;
        e.stacks = 1;
        return e;
    };
    AuraDatabase auras;
    auras.loadFromEvents({mark(1000, AuraEventType::Applied), mark(40000, AuraEventType::Removed)});

    AutoAnnotationTrigger rule;
    rule.id = 1;
    rule.spell_id = 1305621;
    rule.timing = TriggerTiming::OnDebuffEnd;
    rule.anchor = TriggerAnchor::SourceToTarget;
    rule.shape = AnnotationShape::Line;
    rule.leadTimeMs = 3000;
    rule.durationMs = 4000;

    AutoAnnotationTriggerManager manager;
    REQUIRE(manager.deserializeTriggersFromJson(AutoAnnotationTriggerManager::serializeTriggersToJson({rule}, nullptr)));
    manager.buildCache(nullptr, nullptr, &auras, &eventDb);

    REQUIRE(manager.getCachedEvents().size() == 1);
    const CachedAnnotationEvent& line = manager.getCachedEvents().front();
    CHECK(line.timestamp_ms == 37000);
    CHECK(line.worldX == Catch::Approx(60.0f));
    REQUIRE(line.hasSourcePosition);
    CHECK(line.sourceX == Catch::Approx(10.0f));
    CHECK(line.sourceY == Catch::Approx(20.0f));
}

TEST_CASE("A line along a unit's facing starts at the unit", "[annotation][trigger]") {
    // Lines are drawn round their middle, so the middle belongs half the
    // length ahead: at the creature it left half the line behind its back
    const std::string_view bossGuid = guidInterner().lookup(guidInterner().intern("Creature-0-0-0-0-89"));
    std::vector<ActorEvent> positions;
    for (int32_t t = 0; t <= 20000; t += 250) {
        ActorEvent e;
        e.source_guid = bossGuid;
        e.source_actor = actorNameInterner().lookup(actorNameInterner().intern("Boss"));
        e.actor_type = ActorType::Creature;
        e.timestamp_ms = t;
        e.x_loc = 100.0f;
        e.y_loc = 50.0f;
        e.facing_radians = 15708;    // a quarter turn: towards +Y
        positions.push_back(e);
    }
    EventDatabase eventDb;
    eventDb.loadEvents(positions);
    SpellCastEvent cast{};
    cast.actor_guid = std::string(bossGuid);
    cast.spell_id = 4322;
    cast.start_timestamp_ms = 5000;
    cast.end_timestamp_ms = 7000;
    SpellCastDatabase casts;
    casts.loadSpellCasts({cast});

    auto shown = [&](AnnotationShape shape, std::array<float, 4> dimensions) {
        AutoAnnotationTrigger rule;
        rule.id = 1;
        rule.spell_id = 4322;
        rule.timing = TriggerTiming::OnCastSuccess;
        rule.anchor = TriggerAnchor::CasterFacing;
        rule.shape = shape;
        rule.dimensions = dimensions;
        rule.durationMs = 3000;
        AutoAnnotationTriggerManager manager;
        REQUIRE(manager.deserializeTriggersFromJson(AutoAnnotationTriggerManager::serializeTriggersToJson({rule}, nullptr)));
        manager.buildCache(&casts, nullptr, nullptr, &eventDb);
        AnnotationManager notes;
        manager.updateAnnotations(8000, &notes);
        REQUIRE(notes.getAnnotations().size() == 1);
        return std::pair{notes.getAnnotations().front().worldX, notes.getAnnotations().front().worldY};
    };
    const auto line = shown(AnnotationShape::Line, {30.0f, 2.0f, 0.3f, 0.0f});
    CHECK(line.first == Catch::Approx(100.0f).margin(0.01f));
    CHECK(line.second == Catch::Approx(65.0f).margin(0.01f));
    const auto box = shown(AnnotationShape::Rectangle, {4.0f, 20.0f, 0.3f, 0.0f});
    CHECK(box.second == Catch::Approx(60.0f).margin(0.01f));
    // A cone's point is on the unit already
    const auto cone = shown(AnnotationShape::Cone, {30.0f, 70.0f, 0.5f, 0.0f});
    CHECK(cone.second == Catch::Approx(50.0f).margin(0.01f));
}

TEST_CASE("Copies of a note fan out around the facing", "[annotation][trigger]") {
    const std::string_view tail = guidInterner().lookup(guidInterner().intern("Creature-0-0-0-0-90"));
    std::vector<ActorEvent> positions;
    for (int32_t t = 0; t <= 20000; t += 250) {
        ActorEvent e;
        e.source_guid = tail;
        e.source_actor = actorNameInterner().lookup(actorNameInterner().intern("Tail"));
        e.actor_type = ActorType::Creature;
        e.timestamp_ms = t;
        e.x_loc = 0.0f;
        e.y_loc = 0.0f;
        e.facing_radians = 1000;    // a hair past +X, so one copy turns back through zero
        positions.push_back(e);
    }
    EventDatabase eventDb;
    eventDb.loadEvents(positions);
    SpellCastEvent cast{};
    cast.actor_guid = std::string(tail);
    cast.spell_id = 4323;
    cast.start_timestamp_ms = 5000;
    cast.end_timestamp_ms = 7000;
    SpellCastDatabase casts;
    casts.loadSpellCasts({cast});

    AutoAnnotationTrigger rule;
    rule.id = 1;
    rule.spell_id = 4323;
    rule.timing = TriggerTiming::OnCastSuccess;
    rule.anchor = TriggerAnchor::CasterFacing;
    rule.shape = AnnotationShape::Line;
    rule.dimensions = {4.0f, 6.0f, 0.3f, 0.0f};
    rule.durationMs = 5000;
    rule.motion.type = AnnotationMotionType::Projectile;
    rule.motion.endMode = ProjectileEndMode::InFacingDirection;
    rule.motion.projectileDistance = 50.0f;
    rule.copies = 3;
    rule.copiesApart_deg = 20.0f;

    AutoAnnotationTriggerManager manager;
    REQUIRE(manager.deserializeTriggersFromJson(AutoAnnotationTriggerManager::serializeTriggersToJson({rule}, nullptr)));
    manager.buildCache(&casts, nullptr, nullptr, &eventDb);
    AnnotationManager notes;
    manager.updateAnnotations(8000, &notes);
    REQUIRE(notes.getAnnotations().size() == 3);
    const float degree = 3.14159265f / 180.0f;
    for (size_t i = 0; i < 3; ++i) {
        const Annotation& note = notes.getAnnotations()[i];
        const float along = std::atan2(note.motion.endOffsetY, note.motion.endOffsetX);
        CHECK(std::hypot(note.motion.endOffsetX, note.motion.endOffsetY) == Catch::Approx(50.0f).margin(0.05f));
        // It travels the way it points, and starts out from the caster that way too
        CHECK(std::atan2(note.worldY, note.worldX) == Catch::Approx(along).margin(0.002f));
        CHECK(std::remainder(note.dimensions[3] + 1.57079633f - along, 6.28318531f) == Catch::Approx(0.0f).margin(0.002f));
    }
    // One icon for the three, on the one in the middle
    size_t icons = 0;
    for (const Annotation& note : notes.getAnnotations()) {
        if (note.spellId == 0) continue;
        ++icons;
        CHECK(note.spellId == 4323);
        CHECK(std::atan2(note.motion.endOffsetY, note.motion.endOffsetX) == Catch::Approx(0.1f).margin(0.002f));
    }
    CHECK(icons == 1);
    std::vector<float> ways;
    for (const Annotation& note : notes.getAnnotations()) ways.push_back(std::atan2(note.motion.endOffsetY, note.motion.endOffsetX) / degree);
    std::sort(ways.begin(), ways.end());
    CHECK(ways[0] == Catch::Approx(0.1f / degree - 20.0f).margin(0.05f));
    CHECK(ways[1] == Catch::Approx(0.1f / degree).margin(0.05f));
    CHECK(ways[2] == Catch::Approx(0.1f / degree + 20.0f).margin(0.05f));

    // One copy is the note as it always was, and its file says nothing of copies
    rule.copies = 1;
    CHECK(AutoAnnotationTriggerManager::serializeTriggersToJson({rule}, nullptr).find("copies") == std::string::npos);
    // A circle on the target has no facing to fan around
    rule.copies = 3;
    rule.anchor = TriggerAnchor::Target;
    rule.motion.type = AnnotationMotionType::None;
    CHECK_FALSE(rule.fansOut());
}

TEST_CASE("what a note is drawn as is saved only when it isn't its shape", "[annotation]") {
    AutoAnnotationTrigger note;
    note.spell_id = 1308158;
    CHECK(AutoAnnotationTriggerManager::serializeTriggersToJson({note}).find("drawAs") == std::string::npos);
    for (const NoteDrawAs drawAs : {NoteDrawAs::Effect, NoteDrawAs::Both}) {
        note.drawAs = drawAs;
        AutoAnnotationTriggerManager manager;
        manager.setSavingEnabled(false);
        REQUIRE(manager.deserializeTriggersFromJson(AutoAnnotationTriggerManager::serializeTriggersToJson({note})));
        REQUIRE(manager.getTriggers().size() == 1);
        CHECK(manager.getTriggers()[0].drawAs == drawAs);
    }
}

// --- Shipped notes for a pull without a file of its own ------------------------

namespace {

namespace fs = std::filesystem;

// A folder with data/triggers in it, as the app runs in
struct AppFolder {
    fs::path before = fs::current_path();
    fs::path dir = fs::temp_directory_path() / "awowlab_shipped_notes";
    AppFolder() {
        fs::remove_all(dir);
        fs::create_directories(dir / "data" / "triggers");
        fs::current_path(dir);
        rules("First Boss", 101);
        rules("Second Boss", 202);
        rules("Boss Elsewhere", 303);
    }
    ~AppFolder() {
        CurrentEncounter::instance().clear();
        std::error_code ec;
        fs::current_path(before, ec);
        fs::remove_all(dir, ec);
    }
    static void rules(const std::string& boss, uint32_t spell, const std::string& folder = "data/triggers") {
        AutoAnnotationTrigger rule;
        rule.spell_id = spell;
        AutoAnnotationTrigger other;
        other.spell_id = spell + 1;
        fs::create_directories(folder);
        std::ofstream(folder + "/" + boss + ".json")
            << AutoAnnotationTriggerManager::serializeTriggersToJson({rule, other}, nullptr, boss);
    }
};

std::vector<uint32_t> spellsLoaded(const std::string& pull, const std::unordered_set<uint32_t>& enemySpells) {
    CurrentEncounter::instance().set(pull, 1);
    AutoAnnotationTriggerManager manager;
    manager.setSavingEnabled(false);
    manager.loadFromFile(enemySpells);
    std::vector<uint32_t> spells;
    std::unordered_set<uint64_t> ids;
    for (const auto& rule : manager.getTriggers()) {
        spells.push_back(rule.spell_id);
        ids.insert(rule.id);
    }
    CHECK(ids.size() == spells.size());
    return spells;
}

}  // namespace

TEST_CASE("A keystone gets the notes of the bosses met in it", "[annotation][shipped]") {
    AppFolder folder;
    CHECK(spellsLoaded("First Boss", {}) == std::vector<uint32_t>{101, 102});
    // Named after the dungeon: both its bosses, not the one elsewhere
    CHECK(spellsLoaded("The Dungeon", {5, 102, 202}) == std::vector<uint32_t>{101, 102, 202, 203});
    // The same boss, as a Korean game names it
    CHECK(spellsLoaded("\xEB\xB9\x85", {101}) == std::vector<uint32_t>{101, 102});
    CHECK(spellsLoaded("Trash", {5}).empty());
    CHECK(spellsLoaded("Trash", {}).empty());

    // The user's own rules for the dungeon still win
    AppFolder::rules("The Dungeon", 900, "triggers");
    CHECK(spellsLoaded("The Dungeon", {101, 202}) == std::vector<uint32_t>{900, 901});
}

TEST_CASE("Rules saved under a name garbled by an older version are found", "[annotation][shipped]") {
    AppFolder folder;
    const std::string boss = "\xEB\xB9\x85";
    const std::wstring garbled = awow::oldcodepage::read(boss + ".json");
    if (garbled.empty()) SKIP("this PC's code page has no such letters");
    AppFolder::rules("Any", 700, "triggers");
    fs::rename("triggers/Any.json", fs::path("triggers") / garbled);

    CHECK(spellsLoaded(boss, {101}) == std::vector<uint32_t>{700, 701});
    CHECK(fs::exists(fs::path("triggers") / L"\uBE45.json"));
    CHECK_FALSE(fs::exists(fs::path("triggers") / garbled));
}

TEST_CASE("Watching a boss writes no empty notes file", "[annotation][mapnotes]") {
    AppFolder folder;
    const std::string file = awow::AssetResolver::getUserPath("triggers", "Watched Boss-manual.json");
    {
        AnnotationManager notes;
        notes.setCurrentEncounter(1, "Watched Boss", "");
        const uint64_t id = notes.createAnnotation(AnnotationShape::Circle, 1.0f, 2.0f, 0);
        notes.getAnnotationMutable(id)->isAutoGenerated = true;
        notes.saveForEncounter();
    }
    CHECK_FALSE(fs::exists(file));

    // Taking the last note away is a change to keep
    AnnotationManager notes;
    notes.setCurrentEncounter(1, "Watched Boss", "");
    const uint64_t id = notes.createAnnotation(AnnotationShape::Circle, 1.0f, 2.0f, 0);
    notes.saveForEncounter();
    REQUIRE(fs::exists(file));
    notes.deleteAnnotation(id);
    notes.saveForEncounter();
    AnnotationManager again;
    again.setCurrentEncounter(1, "Watched Boss", "");
    CHECK(again.getAnnotationCount() == 0);
}

TEST_CASE("A snapshot's notes show, and never replace the player's own", "[annotation][snapshot]") {
    AppFolder folder;
    CurrentEncounter::instance().set("Shared Boss", 1, 16, 0, 0);

    // The player's own note and rule for the boss
    {
        AnnotationManager own;
        own.setCurrentEncounter(1, "Shared Boss", "");
        own.createAnnotation(AnnotationShape::Circle, 10.0f, 20.0f, 0);
        own.saveForEncounter();
    }
    AppFolder::rules("Shared Boss", 500, "triggers");

    Annotation drawn;
    drawn.shape = AnnotationShape::Line;
    drawn.worldX = 77.0f;
    drawn.isAutoGenerated = false;
    Annotation automatic;
    automatic.isAutoGenerated = true;

    AnnotationManager notes;
    notes.setCurrentEncounter(1, "Shared Boss", "");
    // A snapshot nobody drew on leaves the player's own up
    notes.showSnapshotNotes({automatic});
    CHECK_FALSE(notes.fromSnapshot());
    REQUIRE(notes.getAnnotationCount() == 1);
    CHECK(notes.getAnnotations()[0].worldX == 10.0f);

    notes.showSnapshotNotes({automatic, drawn});
    CHECK(notes.fromSnapshot());
    REQUIRE(notes.getAnnotationCount() == 1);
    CHECK(notes.getAnnotations()[0].worldX == 77.0f);
    notes.createAnnotation(AnnotationShape::Circle, 1.0f, 2.0f, 0);
    notes.saveForEncounter();

    notes.setCurrentEncounter(1, "Shared Boss", "");
    CHECK_FALSE(notes.fromSnapshot());
    REQUIRE(notes.getAnnotationCount() == 1);
    CHECK(notes.getAnnotations()[0].worldX == 10.0f);

    // The rules likewise
    AutoAnnotationTriggerManager rules;
    REQUIRE(rules.deserializeTriggersFromJson(R"({"version":1,"triggers":[{"id":3,"spell_id":901}]})"));
    CHECK(rules.fromSnapshot());
    rules.markDirty();
    rules.saveToFile();
    CHECK(spellsLoaded("Shared Boss", {}) == std::vector<uint32_t>{500, 501});
}

TEST_CASE("A shared trigger can't ask for more than a fight holds", "[annotation][trigger][cast]") {
    const std::string_view bossGuid = guidInterner().lookup(guidInterner().intern("Creature-0-0-0-0-99"));
    std::vector<ActorEvent> positions;
    for (int32_t t = 0; t <= 20000; t += 250) {
        ActorEvent e;
        e.source_guid = bossGuid;
        e.source_actor = actorNameInterner().lookup(actorNameInterner().intern("Boss"));
        e.actor_type = ActorType::Creature;
        e.timestamp_ms = t;
        positions.push_back(e);
    }
    EventDatabase eventDb;
    eventDb.loadEvents(positions);
    SpellCastEvent cast{};
    cast.actor_guid = bossGuid;
    cast.spell_id = 4321;
    cast.start_timestamp_ms = 5000;
    cast.end_timestamp_ms = 7000;
    SpellCastDatabase casts;
    casts.loadSpellCasts({cast});

    AutoAnnotationTriggerManager manager;
    REQUIRE(manager.deserializeTriggersFromJson(R"({"version":1,"triggers":[
        {"spell_id":4321,"timing":"DuringCast","castExtendMs":2147483600,"leadTimeMs":2147483600,"durationMs":2147483600}
    ]})"));
    manager.buildCache(&casts, nullptr, nullptr, &eventDb);
    CHECK_FALSE(manager.getCachedEvents().empty());
    CHECK(manager.getCachedEvents().size() <= 20000 / kMinTrailIntervalMs + 1);
}

TEST_CASE("Rain is never more than can be drawn", "[annotation][motion]") {
    Annotation rain;
    rain.motion.type = AnnotationMotionType::Raindrops;
    rain.creationTimestamp_ms = 0;
    rain.motion.dropLifetime_ms = 2'000'000'000;
    for (const float rate : {1e30f, std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN(), -3.0f}) {
        rain.motion.dropsPerSecond = rate;
        std::vector<RaindropInstance> drops;
        REQUIRE_NOTHROW(drops = AnnotationMotionCalculator::calculateRaindrops(rain, 600'000));
        CHECK(drops.size() <= 40);
        CHECK(drops.empty() == !(rate > 0.0f));
    }
}

TEST_CASE("A file of nothing but brackets is refused", "[annotation][trigger][json]") {
    const std::string deep(300'000, '[');
    AutoAnnotationTriggerManager manager;
    CHECK_FALSE(manager.deserializeTriggersFromJson(deep));
    CHECK_FALSE(manager.loadFromJson(deep));
    std::string objects;
    for (int i = 0; i < 100'000; ++i) objects += "{\"a\":";
    CHECK_FALSE(manager.loadFromJson(objects));
    // Whole, and deep all the same
    CHECK_FALSE(manager.loadFromJson(deep + std::string(300'000, ']')));
}
