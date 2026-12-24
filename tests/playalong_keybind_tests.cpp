// Play Along's keybind file, and its ignored spells, which are the spells
// the replay's GCD history leaves out

#include <catch2/catch_test_macros.hpp>
#include "PlayAlong/PlayAlongKeybindSettings.h"
#include "UI/SpellPlaces.h"
#include <imgui.h>
#include <filesystem>
#include <fstream>
#include <string>

// Play Along keybind file loading

namespace {

// Writes a keybind file where load() looks for it, under a spec id no real
// spec uses, and removes it again afterwards
struct KeybindFile {
    static constexpr uint16_t kSpecId = 9999;
    std::filesystem::path path;

    explicit KeybindFile(const std::string& json) {
        auto dir = std::filesystem::current_path() / "User Settings" / "Playalong";
        std::filesystem::create_directories(dir);
        path = dir / ("unknown-" + std::to_string(kSpecId) + "-keybinds.json");
        std::ofstream out(path, std::ios::binary);
        out << json;
    }
    ~KeybindFile() {
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }
};

std::string keyEntry(const std::string& spellId, int key) {
    return "\"" + spellId + "\": {\"key\": " + std::to_string(key) + "}";
}

}  // namespace

TEST_CASE("keybind load skips spell ids that are not numbers", "[playalong][keybinds]") {
    KeybindFile file("{\"keybinds\": {" +
                     keyEntry("12345", ImGuiKey_Q) + "," +
                     keyEntry("fireball", ImGuiKey_W) + "," +
                     keyEntry("678x", ImGuiKey_E) + "," +
                     keyEntry("", ImGuiKey_R) + "}}");

    PlayAlong::PlayAlongKeybindSettings settings;
    REQUIRE(settings.load(KeybindFile::kSpecId));

    REQUIRE(settings.getAllKeybinds().size() == 1);
    REQUIRE(settings.getKeybind(12345).imguiKey == ImGuiKey_Q);
}

TEST_CASE("keybind load drops keys ImGui does not know", "[playalong][keybinds]") {
    KeybindFile file("{\"keybinds\": {" +
                     keyEntry("1", ImGuiKey_A) + "," +
                     keyEntry("2", 7) + "," +
                     keyEntry("3", 99999) + "," +
                     keyEntry("4", -5) + "," +
                     keyEntry("5", ImGuiKey_NamedKey_END) + "}}");

    PlayAlong::PlayAlongKeybindSettings settings;
    REQUIRE(settings.load(KeybindFile::kSpecId));

    REQUIRE(settings.getAllKeybinds().size() == 1);
    REQUIRE(settings.hasKeybind(1));
}

TEST_CASE("every keybind spec has a display name", "[playalong][keybinds]") {
    using PlayAlong::PlayAlongKeybindSettings;
    REQUIRE(PlayAlongKeybindSettings::specDisplayName(1480) == "Devourer Demon Hunter");
    REQUIRE(PlayAlongKeybindSettings::specDisplayName(102) == "Balance Druid");
    REQUIRE(PlayAlongKeybindSettings::specDisplayName(9999).empty());
}

// One ignore list

namespace {

// Clears the GCD exclusions a test made under the made-up spec
struct ExclusionsCleared {
    std::vector<uint32_t> spells;
    ~ExclusionsCleared() {
        auto& shared = spell_places::SpellPlaces::instance();
        for (uint32_t spell : spells) shared.setRecentHidden(KeybindFile::kSpecId, spell, false);
    }
};

}  // namespace

TEST_CASE("a spell the GCD history leaves out is ignored in Play Along", "[playalong][keybinds]") {
    ExclusionsCleared cleared{{880001}};
    spell_places::SpellPlaces::instance().setRecentHidden(KeybindFile::kSpecId, 880001, true);
    KeybindFile file("{\"keybinds\": {}}");

    PlayAlong::PlayAlongKeybindSettings settings;
    REQUIRE(settings.load(KeybindFile::kSpecId));
    REQUIRE(settings.isSpellIgnored(880001));
    REQUIRE_FALSE(settings.isSpellIgnored(880002));
}

TEST_CASE("an ignore made in the keybind setup waits for save", "[playalong][keybinds]") {
    ExclusionsCleared cleared{{880003}};
    KeybindFile file("{\"keybinds\": {}}");
    auto& shared = spell_places::SpellPlaces::instance();

    PlayAlong::PlayAlongKeybindSettings settings;
    REQUIRE(settings.load(KeybindFile::kSpecId));
    settings.setKeybind(880003, {ImGuiKey_Q});
    settings.ignoreSpell(880003);
    REQUIRE(settings.isSpellIgnored(880003));
    REQUIRE_FALSE(settings.hasKeybind(880003));

    // Cancelled: nothing reaches the GCD history
    REQUIRE_FALSE(shared.recentHidden(KeybindFile::kSpecId, 880003));

    REQUIRE(settings.save());
    REQUIRE(shared.recentHidden(KeybindFile::kSpecId, 880003));

    // And taking it back off goes through the same way
    settings.unignoreSpell(880003);
    REQUIRE(shared.recentHidden(KeybindFile::kSpecId, 880003));
    REQUIRE(settings.save());
    REQUIRE_FALSE(shared.recentHidden(KeybindFile::kSpecId, 880003));
}

TEST_CASE("ignores from an older keybind file move to the GCD history's list", "[playalong][keybinds]") {
    ExclusionsCleared cleared{{880004}};
    KeybindFile file("{\"keybinds\": {}, \"ignored_spells\": [880004]}");
    auto& shared = spell_places::SpellPlaces::instance();

    PlayAlong::PlayAlongKeybindSettings settings;
    REQUIRE(settings.load(KeybindFile::kSpecId));
    REQUIRE(settings.isSpellIgnored(880004));
    REQUIRE(settings.save());
    REQUIRE(shared.recentHidden(KeybindFile::kSpecId, 880004));

    // The file no longer keeps its own list
    std::ifstream in(file.path);
    const std::string saved((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    REQUIRE(saved.find("ignored_spells") == std::string::npos);
}
