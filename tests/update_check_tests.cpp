// Whether a newer version is out, and keeping the installer beside the app
// from going stale.
#include <catch2/catch_test_macros.hpp>

#include "Core/UpdateCheck.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace uc = awow::update_check;
namespace fs = std::filesystem;

namespace {

const std::string kReleases = "https://github.com/Wobblucy/Awowlab/releases";

uc::Status answered(const std::string& installed, const std::string& latest) {
    return uc::answerFor(installed, [&] { return latest; });
}

void put(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}

std::string contents(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

}  // namespace

TEST_CASE("the newest version is read from GitHub's address", "[update]") {
    CHECK(uc::versionFromReleaseUrl(kReleases + "/tag/v2.0.3") == "2.0.3");
    CHECK(uc::versionFromReleaseUrl(kReleases + "/tag/2.1") == "2.1");
    CHECK(uc::versionFromReleaseUrl(kReleases + "/tag/v2.0.3?x=1") == "2.0.3");
    CHECK(uc::versionFromReleaseUrl(kReleases).empty());          // nothing released
    CHECK(uc::versionFromReleaseUrl(kReleases + "/tag/").empty());
    CHECK(uc::versionFromReleaseUrl(kReleases + "/tag/assets-v7").empty());
    CHECK(uc::versionFromReleaseUrl("").empty());
}

TEST_CASE("only a newer version counts as an update", "[update]") {
    const auto newer = answered("2.0.2", kReleases + "/tag/v2.0.10");
    CHECK(newer.state == uc::State::Newer);
    CHECK(newer.version == "2.0.10");

    CHECK(answered("2.0.3", kReleases + "/tag/v2.0.3").state == uc::State::Newest);
    // A build that isn't out yet is not offered the older release
    CHECK(answered("2.1.0", kReleases + "/tag/v2.0.3").state == uc::State::Newest);

    CHECK(answered("2.0.3", kReleases).state == uc::State::NoAnswer);
    const auto offline = uc::answerFor("2.0.3", []() -> std::string { throw std::runtime_error("offline"); });
    CHECK(offline.state == uc::State::NoAnswer);
    CHECK(offline.version.empty());
}

TEST_CASE("an old installer beside the app is replaced by the current one", "[update]") {
    const fs::path app = fs::temp_directory_path() / "awowlab_update_check_test";
    fs::remove_all(app);
    std::error_code error;

    SECTION("replaced once, then left alone") {
        put(app / "AwowLabUpdater.exe", "from March");
        put(app / "updater" / "AwowLabUpdater.exe", "current");
        CHECK(uc::renewInstaller(app, error));
        CHECK_FALSE(error);
        CHECK(contents(app / "AwowLabUpdater.exe") == "current");
        CHECK(contents(app / "updater" / "AwowLabUpdater.exe") == "current");
        CHECK_FALSE(fs::exists(app / "AwowLabUpdater.exe.new"));
        CHECK_FALSE(uc::renewInstaller(app, error));
        CHECK_FALSE(error);
    }
    SECTION("the same size doesn't mean the same file") {
        put(app / "AwowLabUpdater.exe", "aaaa");
        put(app / "updater" / "AwowLabUpdater.exe", "bbbb");
        CHECK(uc::renewInstaller(app, error));
        CHECK(contents(app / "AwowLabUpdater.exe") == "bbbb");
    }
    SECTION("never added where the user has none") {
        put(app / "updater" / "AwowLabUpdater.exe", "current");
        CHECK_FALSE(uc::renewInstaller(app, error));
        CHECK_FALSE(fs::exists(app / "AwowLabUpdater.exe"));
    }
    SECTION("never lost when there is nothing to replace it with") {
        put(app / "AwowLabUpdater.exe", "from March");
        CHECK_FALSE(uc::renewInstaller(app, error));
        CHECK(contents(app / "AwowLabUpdater.exe") == "from March");
    }
    fs::remove_all(app);
}
