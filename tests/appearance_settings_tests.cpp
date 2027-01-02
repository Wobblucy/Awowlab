#include <catch2/catch_all.hpp>

#include "UI/ActorAppearanceSettings.h"
#include "UI/CameraSettings.h"
#include "UI/FacingIndicatorSettings.h"
#include "UI/NameplateSettings.h"
#include "UI/UISettings.h"
#include "../AwowLab/Core/Settings/ExportableSettingsAdapters.h"
#include "../AwowLab/Core/Settings/SettingsBackup.h"
#include "../AwowLab/Core/Settings/SettingsExportManager.h"
#include "../AwowLab/Core/Version.h"

#include <rapidjson/document.h>

#include <filesystem>
#include <fstream>
#include <sstream>

// What a fresh install would show is counted per row, and settings saved by
// older builds still load: the shapes they could pick are gone.

namespace {

// Appearance settings as an older build wrote them: every role on its spec
// icon (the old default), with role shapes on unless `autoAssign` is "0"
std::string oldAppearance(const char* autoAssign, const char* tank = "ClassIcon") {
    std::string text = "[RoleDefaults]\n";
    text += std::string("autoAssignRoleShapes=") + autoAssign + "\n";
    text += std::string("tankShape=") + tank + "\n";
    text += "healerShape=ClassIcon\nmeleeDPSShape=ClassIcon\nrangedDPSShape=ClassIcon\n";
    text += "unknownPlayerShape=Sphere\ncreatureShape=Sphere\nvehicleShape=Cube\npetShape=Sphere\n";
    text += "defaultScale=1\n\n";
    return text;
}

}  // namespace

TEST_CASE("a fresh install differs from its defaults nowhere, and by one after one change", "[settings]") {
    RoleDefaults roles;
    CHECK(roleDefaultsDifferences(roles) == 0);
    roles.enemyLook = EnemyLook::Plain;
    CHECK(roleDefaultsDifferences(roles) == 1);
    roles.defaultScale = 1.5f;
    CHECK(roleDefaultsDifferences(roles) == 2);

    NameplateSettings nameplates;
    CHECK(nameplateDifferences(nameplates) == 0);
    nameplates.showHealthBars = false;
    CHECK(nameplateDifferences(nameplates) == 1);

    FacingIndicatorSettings facing;
    CHECK(facingDifferences(facing) == 0);
    facing.opacity = 0.2f;   // no row shows it
    CHECK(facingDifferences(facing) == 0);
    facing.enabled = true;
    CHECK(facingDifferences(facing) == 1);

    CameraSettings camera;
    CHECK(cameraDifferences(camera) == 0);
    camera.orthographicMode = true;   // the band's, not Settings'
    CHECK(cameraDifferences(camera) == 0);
    camera.followSpeed = 7.0f;
    CHECK(cameraDifferences(camera) == 1);
}

TEST_CASE("players are their spec's coin, everyone else a ball until a model is found", "[settings]") {
    ActorAppearanceSettings settings;
    const auto shapeOf = [&](const char* guid, ActorType type, uint16_t spec) {
        return settings.resolveAppearance(guid, "Emberlyn", type, UnitReaction::Friendly, spec, 1, 1, 1).shape;
    };
    CHECK(shapeOf("Player-1-0001", ActorType::Player, 64) == ActorShape::ClassIcon);
    CHECK(shapeOf("Player-1-0001", ActorType::Player, 0) == ActorShape::ClassIcon);
    CHECK(shapeOf("Creature-0-1-2-3-5-0000000002", ActorType::Creature, 0) == ActorShape::Sphere);
    CHECK(shapeOf("Vehicle-0-1-2-3-5-0000000002", ActorType::Vehicle, 0) == ActorShape::Sphere);
    CHECK(shapeOf("Pet-0-1-2-3-5-0000000002", ActorType::Pet, 0) == ActorShape::Sphere);
}

TEST_CASE("enemies show their in-game look unless it is turned off", "[settings]") {
    ActorAppearanceSettings settings, read;
    REQUIRE(settings.deserializeFromString(oldAppearance("1")));   // saved before there was a choice
    CHECK(settings.getRoleDefaults().enemyLook == EnemyLook::InGame);
    const int changed = roleDefaultsDifferences(settings.getRoleDefaults());
    settings.getRoleDefaults().enemyLook = EnemyLook::Plain;
    CHECK(roleDefaultsDifferences(settings.getRoleDefaults()) == changed + 1);
    REQUIRE(read.deserializeFromString(settings.serializeToString()));
    CHECK(read.getRoleDefaults().enemyLook == EnemyLook::Plain);
    settings.getRoleDefaults().enemyLook = EnemyLook::InGameStill;
    REQUIRE(read.deserializeFromString(settings.serializeToString()));
    CHECK(read.getRoleDefaults().enemyLook == EnemyLook::InGameStill);
}

TEST_CASE("enemies are as big as in the game where that is known, or sized by their health", "[settings]") {
    const auto path = std::filesystem::temp_directory_path() / "awowlab_creature_sizes_test.csv";
    std::ofstream(path) << "npcId,width,height\n266400,26.0,18.0\nbroken line\n5,0,3\n7,1.3,2.0\n";
    ActorAppearanceSettings settings;
    CHECK_FALSE(settings.loadCreatureSizes((path.string() + ".missing")));
    REQUIRE(settings.loadCreatureSizes(path.string()));
    std::filesystem::remove(path);

    const std::string boss = "Creature-0-1-2-3-266400-0000000001", unknown = "Creature-0-1-2-3-5-0000000002";
    settings.setAveragePlayerHealth(100);
    settings.cacheActorMaxHealth(boss, 100 * 20);
    settings.cacheActorMaxHealth(unknown, 100 * 20);
    const auto look = [&](const std::string& guid, ActorType type, UnitReaction reaction = UnitReaction::Hostile) {
        return settings.resolveAppearance(guid, "Boss", type, reaction, 0, 1, 1, 1);
    };

    // 26 yards is ten times the plain models' width; its health doesn't matter
    CHECK(look(boss, ActorType::Creature).scale == Catch::Approx(10.0f));
    CHECK(look(boss, ActorType::Creature).gameSize == Catch::Approx(10.0f));
    CHECK(look(boss, ActorType::Creature).height == Catch::Approx(18.0f));
    // Bosses that are vehicles, and friendly creatures, too
    CHECK(look("Vehicle-0-1-2-3-266400-0000000001", ActorType::Vehicle).scale == Catch::Approx(10.0f));
    CHECK(look(boss, ActorType::Creature, UnitReaction::Friendly).scale == Catch::Approx(10.0f));
    // Smaller than a plain model works as well
    CHECK(look("Creature-0-1-2-3-7-0000000003", ActorType::Creature).scale == Catch::Approx(0.5f));

    // Not known (a line without a size counts as that): by health, as before
    CHECK(look(unknown, ActorType::Creature).scale == Catch::Approx(2.0f));
    CHECK(look(unknown, ActorType::Creature).gameSize == 1.0f);
    CHECK(look(unknown, ActorType::Creature).height == 0.0f);
    CHECK(look("Player-1-00000001", ActorType::Player).scale == 1.0f);

    // Unit size and a size chosen for one name are times the real one
    settings.getRoleDefaults().defaultScale = 1.5f;
    CHECK(look(boss, ActorType::Creature).scale == Catch::Approx(15.0f));
    AppearanceOverride half;
    half.scale = 0.5f;
    settings.setNameGroupOverride("Boss", half);
    CHECK(look(boss, ActorType::Creature).scale == Catch::Approx(5.0f));
    CHECK(look(boss, ActorType::Creature).height == Catch::Approx(9.0f));
    CHECK(look(boss, ActorType::Creature).gameSize == Catch::Approx(10.0f));
}

TEST_CASE("shapes picked in an older build are dropped, and what was changed beside them stays", "[settings][migration]") {
    std::string text = oldAppearance("1", "Star");
    text += "playerLook=RoleShapes\n\n";
    text += "[GuidOverride:Player-1-0001]\nname=Emberlyn\nshape=Star\n\n";   // nothing but a shape
    text += "[NameGroupOverride:Boss]\nshape=Cube\nscale=1.5\n\n";
    ActorAppearanceSettings settings;
    settings.setDefaultModelAssignments({{5u, "boss_model"}});
    REQUIRE(settings.deserializeFromString(text));
    CHECK(roleDefaultsDifferences(settings.getRoleDefaults()) == 0);
    CHECK_FALSE(settings.hasGuidOverride("Player-1-0001"));
    CHECK(settings.resolveAppearance("Player-1-0001", "Emberlyn", ActorType::Player, UnitReaction::Friendly, 64, 1, 1, 1)
              .shape == ActorShape::ClassIcon);
    // A shape used to hide the boss's own model
    const auto boss = settings.resolveAppearance("Creature-0-1-2-3-5-0000000002", "Boss", ActorType::Creature,
                                                 UnitReaction::Hostile, 0, 1, 1, 1);
    CHECK(boss.customShapeName == "boss_model");
    CHECK(boss.scale == Catch::Approx(1.5f));
    CHECK(settings.serializeToString().find("hape") == std::string::npos);
}

TEST_CASE("older changes by role, class or spec keep applying and are counted", "[settings][migration]") {
    std::string text = oldAppearance("1", "Star");
    text += "[RoleOverride:Tank]\nscale=1.5\n\n";
    text += "[ClassOverride:Mage]\ncolor=0.1,0.2,0.3\n\n";      // a class colour, which Settings shows
    text += "[ClassOverride:Rogue]\nscale=1.2\n\n";             // an older change
    text += "[SpecOverride:64]\nscale=1.4\n\n";
    text += "[GuidOverride:Player-1-0001]\nname=Emberlyn\nscale=9\n\n";
    text += "[Favorites]\nguid=Player-1-0002\n\n";
    ActorAppearanceSettings settings;
    REQUIRE(settings.deserializeFromString(text));
    CHECK(settings.olderChangeCount() == 3);
    CHECK(settings.classColourCount() == 1);
    // A frost mage is still the spec's size
    const auto mage = settings.resolveAppearance("Player-1-0003", "Frost", ActorType::Player, UnitReaction::Friendly,
                                                 64, 1, 1, 1);
    CHECK(mage.scale == Catch::Approx(1.4f));
    // Sizes from before are pulled into the new range, not dropped
    const AppearanceOverride* own = settings.getGuidOverride("Player-1-0001");
    REQUIRE(own);
    CHECK(own->scale.value_or(0.0f) == kUnitSizeMax);
    CHECK(own->unitName == "Emberlyn");

    settings.clearOlderChanges();
    CHECK(settings.olderChangeCount() == 0);
    CHECK(settings.classColourCount() == 1);   // the colour stays
}

TEST_CASE("a settings file records its day and version, and old files still load", "[settings][backup]") {
    auto& manager = SettingsExportManager::instance();
    ActorAppearanceSettings settings;
    ActorAppearanceExporter exporter(&settings);
    manager.registerProvider(&exporter);

    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "awowlab_backup_test";
    std::filesystem::create_directories(folder);
    const std::string saved = (folder / "saved.json").string();
    settings.getRoleDefaults().enemyLook = EnemyLook::Plain;
    REQUIRE(manager.exportToFile(saved, {"actor_appearance"}));
    {
        std::ifstream file(saved);
        std::stringstream text;
        text << file.rdbuf();
        rapidjson::Document doc;
        doc.Parse(text.str().c_str());
        REQUIRE(doc.IsObject());
        REQUIRE(doc.HasMember("savedAt"));
        CHECK(std::string(doc["savedAt"].GetString()).size() == 10);
        REQUIRE(doc.HasMember("appVersion"));
        CHECK(std::string(doc["appVersion"].GetString()) == awow::VERSION);
    }
    const auto summary = manager.readSummary(saved);
    CHECK(summary.problem == SettingsExportManager::FileSummary::Problem::None);
    CHECK(summary.keys.count("actor_appearance") == 1);
    CHECK(summary.appVersion == awow::VERSION);

    // A file from an older build: no day or version of its own, the old
    // appearance text inside. It reads; its shapes are gone.
    const std::string old = (folder / "old.json").string();
    {
        std::ofstream file(old);
        std::string data = oldAppearance("1");
        std::string escaped;
        for (char c : data) escaped += c == '\n' ? std::string("\\n") : std::string(1, c);
        file << R"({"version":1,"exportedAt":"2026-05-01T10:00:00Z","categories":{"actor_appearance":{"data":")"
             << escaped << R"("}}})";
    }
    const auto oldSummary = manager.readSummary(old);
    CHECK(oldSummary.problem == SettingsExportManager::FileSummary::Problem::None);
    CHECK(oldSummary.savedAt == "2026-05-01");

    ActorAppearanceSettings loaded;
    ActorAppearanceExporter loadedExporter(&loaded);
    manager.registerProvider(&loadedExporter);
    std::vector<std::string> failed;
    CHECK(manager.importFromFile(old, {"actor_appearance"}, &failed) == 1);
    CHECK(failed.empty());
    CHECK(roleDefaultsDifferences(loaded.getRoleDefaults()) == 0);

    // Not a settings file, and one from a newer AwowLab
    const std::string notOne = (folder / "notes.json").string();
    std::ofstream(notOne) << "{\"hello\":1}";
    CHECK(manager.readSummary(notOne).problem == SettingsExportManager::FileSummary::Problem::NotSettings);
    std::ofstream(notOne) << std::string(300'000, '[');
    CHECK(manager.readSummary(notOne).problem == SettingsExportManager::FileSummary::Problem::NotSettings);
    const std::string newer = (folder / "newer.json").string();
    std::ofstream(newer) << R"({"version":99,"appVersion":"9.0.0","categories":{}})";
    const auto newerSummary = manager.readSummary(newer);
    CHECK(newerSummary.problem == SettingsExportManager::FileSummary::Problem::Newer);
    CHECK(newerSummary.appVersion == "9.0.0");

    CHECK(settings_backup::displayDate("2026-10-28", "%d %b %Y") == "28 Oct 2026");
    CHECK(settings_backup::displayDate("soon", "%d %b %Y") == "soon");

    manager.unregisterProvider("actor_appearance");
    std::error_code ec;
    std::filesystem::remove_all(folder, ec);
}

TEST_CASE("The replay's open panels are remembered", "[settings][layout]") {
    UISettings saved;
    // Settings from before this was kept leave every panel at its default
    CHECK(saved.serializeToString().find("openPanels") == std::string::npos);
    UISettings older;
    REQUIRE(older.deserializeFromString(saved.serializeToString()));
    CHECK_FALSE(older.openPanels.has_value());

    saved.openPanels = std::vector<std::string>{"meter1", "deaths", "raidCooldowns2"};
    UISettings loaded;
    REQUIRE(loaded.deserializeFromString(saved.serializeToString()));
    CHECK(loaded.openPanels == saved.openPanels);

    // Every one of them closed is not the same as nothing saved
    saved.openPanels->clear();
    UISettings closed;
    REQUIRE(closed.deserializeFromString(saved.serializeToString()));
    REQUIRE(closed.openPanels.has_value());
    CHECK(closed.openPanels->empty());
}
