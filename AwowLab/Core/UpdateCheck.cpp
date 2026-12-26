#include "Core/UpdateCheck.h"

#include "AwowLabBuildOptions.h"
#include "Core/CompareVersions.h"
#include "Core/Version.h"

#include <HttpClient.h>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <mutex>
#include <stdexcept>
#include <thread>

namespace awow::update_check {

namespace {

std::mutex gUpdateMutex;
Status gUpdateStatus;
std::thread gUpdateThread;

std::string askGitHub() {
    warcraftlogs::http::HttpClient client;
    client.setConnectTimeouts(4000, 5000);
    client.setTimeout(8000);
    const auto response = client.get(
        "github.com", "/" AWOWLAB_UPDATE_REPO_OWNER "/" AWOWLAB_UPDATE_REPO_NAME "/releases/latest");
    for (const auto& [name, value] : response.headers) {
        const bool location = std::ranges::equal(name, std::string_view("location"), [](char a, char b) {
            return std::tolower(static_cast<unsigned char>(a)) == b;
        });
        if (location) return value;
    }
    throw std::runtime_error("GitHub named no release, status " + std::to_string(response.statusCode));
}

bool sameContents(const std::filesystem::path& a, const std::filesystem::path& b) {
    std::error_code error;
    if (std::filesystem::file_size(a, error) != std::filesystem::file_size(b, error) || error) return false;
    std::ifstream left(a, std::ios::binary);
    std::ifstream right(b, std::ios::binary);
    if (!left || !right) return false;
    return std::equal(std::istreambuf_iterator<char>(left), {}, std::istreambuf_iterator<char>(right), {});
}

}  // namespace

std::string versionFromReleaseUrl(std::string_view url) {
    constexpr std::string_view kTag = "/releases/tag/";
    const size_t at = url.find(kTag);
    if (at == std::string_view::npos) return {};
    std::string_view tag = url.substr(at + kTag.size());
    tag = tag.substr(0, tag.find_first_of("/?#"));
    if (tag.starts_with('v')) tag.remove_prefix(1);
    if (tag.empty() || !std::isdigit(static_cast<unsigned char>(tag.front()))) return {};
    return std::string(tag);
}

Status answerFor(const std::string& installed, const std::function<std::string()>& latestUrl) {
    try {
        std::string latest = versionFromReleaseUrl(latestUrl());
        if (latest.empty()) return {State::NoAnswer, {}};
        if (compareVersions(latest, installed) > 0) return {State::Newer, std::move(latest)};
        return {State::Newest, {}};
    } catch (const std::exception&) {
        return {State::NoAnswer, {}};
    }
}

void start() {
    const std::lock_guard lock(gUpdateMutex);
    if (gUpdateStatus.state == State::Checking) return;
    if (gUpdateThread.joinable()) gUpdateThread.join();   // it has given its answer
    gUpdateStatus = {State::Checking, {}};
    gUpdateThread = std::thread([] {
        Status answer = answerFor(VERSION, askGitHub);
        const std::lock_guard answered(gUpdateMutex);
        gUpdateStatus = std::move(answer);
    });
}

Status status() {
    const std::lock_guard lock(gUpdateMutex);
    return gUpdateStatus;
}

void finish() {
    std::thread running;
    {
        const std::lock_guard lock(gUpdateMutex);
        running.swap(gUpdateThread);
    }
    if (running.joinable()) running.join();
}

bool renewInstaller(const std::filesystem::path& appFolder, std::error_code& error) {
    error.clear();
    const std::filesystem::path installer = appFolder / "AwowLabUpdater.exe";
    const std::filesystem::path current = appFolder / "updater" / "AwowLabUpdater.exe";
    std::error_code missing;
    if (!std::filesystem::is_regular_file(installer, missing) ||
        !std::filesystem::is_regular_file(current, missing) || sameContents(installer, current)) {
        return false;
    }
    // Copied beside it first, so it is never half written
    const std::filesystem::path fresh = appFolder / "AwowLabUpdater.exe.new";
    std::filesystem::copy_file(current, fresh, std::filesystem::copy_options::overwrite_existing, error);
    if (!error) std::filesystem::rename(fresh, installer, error);
    if (error) {
        std::error_code ignored;
        std::filesystem::remove(fresh, ignored);
        return false;
    }
    return true;
}

}  // namespace awow::update_check
