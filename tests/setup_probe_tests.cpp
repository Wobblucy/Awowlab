#include <catch2/catch_all.hpp>
#include "../AwowLab/Core/LastRaid.h"
#include "../AwowLab/Core/SetupProbe.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

namespace {

namespace fs = std::filesystem;

// A WoW install's _retail_ folder with a Logs folder, in its own temp folder
struct FakeInstall {
    fs::path root;
    fs::path logs;

    FakeInstall() {
        root = fs::temp_directory_path() / ("awowlab-setup-probe-" + std::to_string(std::chrono::steady_clock::now()
                                                                                        .time_since_epoch().count()));
        logs = root / "Logs";
        fs::create_directories(logs);
    }
    ~FakeInstall() {
        std::error_code error;
        fs::remove_all(root, error);
    }

    void log(const char* name, const char* text) const { std::ofstream(logs / name) << text; }
};

}  // namespace

TEST_CASE("Setup probe reads Advanced Combat Logging from the newest log", "[setup-probe]") {
    FakeInstall install;

    SECTION("on") {
        install.log("WoWCombatLog-110126_194502.txt",
                    "11/1/2026 19:45:02.123-4  COMBAT_LOG_VERSION,22,ADVANCED_LOG_ENABLED,1,BUILD_VERSION,12.1.0\n");
        CHECK(probeSetup(install.logs).advancedLogging == SetupProbe::Logging::On);
    }
    SECTION("off") {
        install.log("WoWCombatLog-110126_194502.txt",
                    "11/1/2026 19:45:02.123-4  COMBAT_LOG_VERSION,22,ADVANCED_LOG_ENABLED,0,BUILD_VERSION,12.1.0\n");
        CHECK(probeSetup(install.logs).advancedLogging == SetupProbe::Logging::Off);
    }
    SECTION("only the newest log counts") {
        install.log("WoWCombatLog-103126_210311.txt",
                    "10/31/2026 21:03:11.000-4  COMBAT_LOG_VERSION,22,ADVANCED_LOG_ENABLED,0,BUILD_VERSION,12.1.0\n");
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        install.log("WoWCombatLog-110126_194502.txt",
                    "11/1/2026 19:45:02.123-4  COMBAT_LOG_VERSION,22,ADVANCED_LOG_ENABLED,1,BUILD_VERSION,12.1.0\n");
        CHECK(probeSetup(install.logs).advancedLogging == SetupProbe::Logging::On);
    }
    SECTION("unknown with no log yet") {
        CHECK(probeSetup(install.logs).advancedLogging == SetupProbe::Logging::Unknown);
    }
    SECTION("unknown when the first line isn't a header") {
        install.log("WoWCombatLog-110126_194502.txt", "");
        CHECK(probeSetup(install.logs).advancedLogging == SetupProbe::Logging::Unknown);
    }
}

TEST_CASE("Setup probe finds the newest combat log", "[setup-probe]") {
    FakeInstall install;
    install.log("WoWCombatLog-103126_210311.txt", "older");
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    install.log("WoWCombatLog-110126_194502.txt", "newer log");
    install.log("notes.txt", "not a log");

    const SetupProbe probe = probeSetup(install.logs);
    CHECK(probe.folderFound);
    CHECK(probe.newestLog.filename() == "WoWCombatLog-110126_194502.txt");
    CHECK(probe.newestSize == 9);
    CHECK(probe.newestModifiedMs > 0);
}

TEST_CASE("Setup probe with no Logs folder", "[setup-probe]") {
    const SetupProbe missing = probeSetup(fs::temp_directory_path() / "awowlab-no-such-folder" / "Logs");
    CHECK_FALSE(missing.folderFound);
    CHECK(missing.newestLog.empty());

    const SetupProbe unset = probeSetup({});
    CHECK_FALSE(unset.folderFound);
    CHECK(unset.advancedLogging == SetupProbe::Logging::Unknown);
}

TEST_CASE("the raid of the latest pull is found from the end of the log", "[setup][last-raid]") {
    const FakeInstall install;
    CHECK(awow::lastRaidIn(install.logs).empty());
    CHECK(awow::lastRaidIn(install.root / "nowhere").empty());
    // A pull: who was there with their spec, and then what they do
    const auto pull = [](const std::string& starts, const std::vector<std::pair<std::string, int>>& people) {
        std::string text = "9/24/2026 21:39:16.505-6  ENCOUNTER_START," + starts + "\n";
        int number = 0;
        for (const auto& [name, spec] : people) {
            text += "9/24/2026 21:39:16.505-6  COMBATANT_INFO,Player-1-" + std::to_string(number++) + ",1,275,420,42065,3369,0,0,0,0,994,994,994,76,0,1034,1034,1034,37,842,230,230,230,676," +
                    std::to_string(spec) + ",[(62085,80141,1)],(0,0,0,0),[],[],1,2,3,4\n";
        }
        number = 0;
        for (const auto& [name, spec] : people) {
            text += "9/24/2026 21:39:17.000-6  SPELL_CAST_SUCCESS,Player-1-" + std::to_string(number++) + ",\"" + name + "-Somerealm-US\",0x514,0x0,0000000000000000,nil,0x80000000,0x80000000,1,\"Spell\",0x1\n";
        }
        return text;
    };
    const std::vector<std::pair<std::string, int>> first{{"Old", 71}, {"Older", 65}, {"Oldest", 62}, {"Elder", 66}, {"Eldest", 70}};
    const std::vector<std::pair<std::string, int>> second{{"Ana", 73}, {"Bo", 257}, {"Cy", 64}, {"Dee", 254}, {"Eve", 105}};
    const std::string filler(20u << 20, 'x');          // more than is read at once
    const std::string text = pull("3540,\"First, Boss\",15,20,2705", first) + pull("3541,\"Second\",16,20,2706", second) + filler + "\n" +
                             pull("2652,\"Of a dungeon\",8,5,2652", first) + "9/24/2026 21:50:00.000-6  ENCOUNTER_START,3541,\"Sec";
    install.log("WoWCombatLog-092426_211948.txt", text.c_str());
    const auto people = awow::lastRaidIn(install.logs);
    REQUIRE(people.size() == 5);
    CHECK(people[0].name.starts_with("Ana"));
    CHECK(people[0].specId == 73);
    // A newer log without a raid in it doesn't hide it
    install.log("WoWCombatLog-092526_211948.txt", pull("2652,\"Of a dungeon\",8,5,2652", first).c_str());
    CHECK(awow::lastRaidIn(install.logs).size() == 5);
    CHECK(awow::lastRaidIn(install.logs)[0].name.starts_with("Ana"));
    // The log a boss was last pulled in
    CHECK(awow::lastLogWith(install.logs, 3540).filename() == "WoWCombatLog-092426_211948.txt");
    CHECK(awow::lastLogWith(install.logs, 0).filename() == "WoWCombatLog-092426_211948.txt");
    CHECK(awow::lastLogWith(install.logs, 3547).empty());
    CHECK(awow::lastLogWith(install.logs, 2652).empty());
}
