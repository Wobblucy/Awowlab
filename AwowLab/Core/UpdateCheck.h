#pragma once

#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

// Finds out whether a newer AwowLab has been released. It only asks; the
// updater does the installing. Nothing about the user or their PC is sent.
namespace awow::update_check {

enum class State {
    NotAsked,
    Checking,
    Newest,     // this is the newest version
    Newer,      // there is a newer one
    NoAnswer,   // GitHub couldn't be reached
};

struct Status {
    State state = State::NotAsked;
    std::string version;   // the newer version, with State::Newer
};

// Asks in the background, unless it is already asking.
void start();
[[nodiscard]] Status status();
// Waits for a check that is still running. Call it before the program ends.
void finish();

// The version in the address GitHub sends "releases/latest" on to, or "" when
// there is none: ".../releases/tag/v2.0.3" is 2.0.3.
[[nodiscard]] std::string versionFromReleaseUrl(std::string_view url);

// The answer for an installed version. `latestUrl` returns the address
// "releases/latest" leads to, and throws when there is no answer.
[[nodiscard]] Status answerFor(const std::string& installed, const std::function<std::string()>& latestUrl);

// The AwowLabUpdater.exe that installed the app stays beside it, but updates
// only reach the copy in updater\. An old one may not even look in the right
// place, so it is replaced by the other. Returns whether it was. Does nothing
// when either is missing.
bool renewInstaller(const std::filesystem::path& appFolder, std::error_code& error);

}  // namespace awow::update_check
