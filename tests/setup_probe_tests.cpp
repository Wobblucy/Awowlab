#include <catch2/catch_all.hpp>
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
