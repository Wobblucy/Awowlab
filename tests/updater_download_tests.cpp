// What the updater does when a download breaks off, stalls or comes back
// wrong. A stand-in for GitHub answers from a script; nothing here opens a
// connection or really waits.

#include <catch2/catch_test_macros.hpp>

#include "HashVerifier.h"
#include "ResumingDownload.h"

#include <algorithm>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

using namespace awow::updater;
namespace fs = std::filesystem;

namespace {

constexpr size_t kEverything = static_cast<size_t>(-1);

// How one GET goes wrong. Left as it is, nothing does.
struct Answer {
    int status = 0;                     // 0: 200 or 206, whichever fits
    size_t bytes = kEverything;         // sent before the answer ends
    bool lost = true;                   // the connection breaks there, rather than ending quietly
    bool ignoresRange = false;
    uint64_t skips = 0;                 // starts this much later than it was asked to
    int retryAfter = 0;
    std::string insteadOf;              // sends this file rather than the right one
};

const Answer kNoConnection{.status = -1};

struct GitHub {
    std::map<std::string, std::string> files;
    std::deque<Answer> script;          // one per GET; once it is used up, all goes well
    bool scriptRepeats = false;         // the last answer stays
    std::vector<uint64_t> askedFrom;
    int secondsSlept = 0;
    std::vector<DownloadState> reports;
    std::function<bool(const DownloadState&)> cancelWhen;

    DownloadHooks hooks() {
        return {
            .get = [this](const std::string& url, uint64_t firstByte, const auto& onReply, const auto& onData) {
                return answer(url, firstByte, onReply, onData);
            },
            .report = [this](const DownloadState& state) {
                reports.push_back(state);
                return !cancelWhen || !cancelWhen(state);
            },
            .sleepOneSecond = [this] { ++secondsSlept; },
        };
    }

    auto timesArrived(uint64_t bytes) const {
        return std::count_if(reports.begin(), reports.end(),
                             [&](const DownloadState& state) { return state.arrived == bytes; });
    }

private:
    std::string answer(const std::string& url, uint64_t firstByte,
                       const std::function<bool(const HttpReply&)>& onReply,
                       const std::function<bool(const char*, size_t)>& onData) {
        REQUIRE(askedFrom.size() < 1000);   // a loop that never ends
        askedFrom.push_back(firstByte);

        Answer now;
        if (!script.empty()) {
            now = script.front();
            if (!scriptRepeats || script.size() > 1) script.pop_front();
        }
        if (now.status == -1) return "no connection";

        HttpReply reply;
        reply.retryAfterSeconds = now.retryAfter;
        const std::string& body = now.insteadOf.empty() ? files[url] : now.insteadOf;
        if (now.status != 0) {
            reply.status = now.status;
        } else if (!files.contains(url) || files[url].empty()) {
            reply.status = 404;
        } else if (firstByte > 0 && !now.ignoresRange) {
            reply.status = firstByte < body.size() ? 206 : 416;
            reply.firstByte = firstByte + now.skips;
            reply.totalBytes = body.size();
        } else {
            reply.status = 200;
            reply.totalBytes = body.size();
        }
        if (!onReply(reply)) return "";

        size_t at = static_cast<size_t>(reply.firstByte);
        const size_t end = now.bytes == kEverything ? body.size() : std::min(body.size(), at + now.bytes);
        while (at < end) {
            const size_t piece = std::min<size_t>(700, end - at);
            if (!onData(body.data() + at, piece)) return "";
            at += piece;
        }
        return now.bytes != kEverything && now.lost ? "broke off" : "";
    }
};

std::string someFile(size_t size, unsigned seed) {
    std::string body(size, '\0');
    for (char& c : body) {
        seed = seed * 1103515245u + 12345u;
        c = static_cast<char>(seed >> 16);
    }
    return body;
}

std::string sha256Of(const std::string& body) {
    return HashVerifier::hashData(reinterpret_cast<const uint8_t*>(body.data()), body.size());
}

std::string readAll(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}

// A release of two files, and an empty folder to fetch them into.
struct Release {
    GitHub github;
    fs::path root = fs::temp_directory_path() /
                    ("awowlab-download-test-" + std::to_string(GetCurrentProcessId()));
    const std::string exe = someFile(5000, 1);
    const std::string icons = someFile(9000, 2);
    std::vector<Download> wanted = {
        {"AwowLab.exe", "https://x/AwowLab.exe", sha256Of(exe), exe.size()},
        {"Icons part 1", "https://x/icons.zip", sha256Of(icons), icons.size()},
    };

    Release() {
        fs::remove_all(root);
        fs::create_directories(root);
        github.files = {{"https://x/AwowLab.exe", exe}, {"https://x/icons.zip", icons}};
    }
    ~Release() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }

    // Each run of the updater starts with a new one of these.
    DownloadFolder folder() { return DownloadFolder((root / "downloads").string(), github.hooks()); }
    std::string onDisk(const Download& download) { return readAll(folder().pathOf(download.sha256)); }

    std::vector<Download> exeOnly() const { return {wanted[0]}; }

    void leavePart(const Download& download, const std::string& bytes) {
        fs::create_directories(root / "downloads");
        std::ofstream(folder().pathOf(download.sha256), std::ios::binary) << bytes;
    }
};

using Asked = std::vector<uint64_t>;

} // namespace

TEST_CASE("Content-Range is read strictly", "[updater][download]") {
    uint64_t first = 0;
    uint64_t total = 0;
    REQUIRE(parseContentRange("bytes 1000-1999/12543488", first, total));
    CHECK(first == 1000);
    CHECK(total == 12543488);
    REQUIRE(parseContentRange("bytes 7-9/*", first, total));
    CHECK(first == 7);
    CHECK(total == 0);

    for (const char* bad : {"", "bytes", "bytes */5000", "items 0-1/2", "bytes 5-1/9", "bytes 1-2",
                            "bytes 1-2/", "bytes 1-2/3x", "bytes -1-2/3", "bytes 99999999999999999999-1/3"}) {
        CAPTURE(bad);
        CHECK_FALSE(parseContentRange(bad, first, total));
    }
}

TEST_CASE("Tries that gain nothing wait longer and then give up", "[updater][download]") {
    RetryPolicy retry(100);

    SECTION("nothing gained") {
        for (int wait : {2, 4, 8, 16, 32, 60, 60}) CHECK(retry.waitAfter(100, 0) == wait);
        CHECK_FALSE(retry.waitAfter(100, 0));
    }
    SECTION("any gain starts the count again") {
        for (int i = 0; i < 7; ++i) REQUIRE(retry.waitAfter(100, 0));
        CHECK(retry.waitAfter(101, 0) == 1);
        CHECK(retry.waitAfter(101, 0) == 2);
    }
    SECTION("getting back to where it already was is no gain") {
        CHECK(retry.waitAfter(50, 0) == 2);
        CHECK(retry.waitAfter(100, 0) == 4);
    }
    SECTION("a server that names a time gets it, within reason") {
        CHECK(retry.waitAfter(100, 90) == 90);
        CHECK(retry.waitAfter(100, 1) == 4);
        CHECK_FALSE(retry.waitAfter(100, 3600));
    }
}

TEST_CASE("A dropped download goes on from the byte it had", "[updater][download]") {
    Release release;
    release.github.script = {{.bytes = 1000}, kNoConnection, {.bytes = 1500}};

    REQUIRE(release.folder().fetchAll(release.wanted));
    CHECK(release.github.askedFrom == Asked{0, 1000, 1000, 2500, 0});
    CHECK(release.onDisk(release.wanted[0]) == release.exe);
    CHECK(release.onDisk(release.wanted[1]) == release.icons);
    CHECK(release.github.secondsSlept == 1 + 2 + 1);
}

TEST_CASE("A download that keeps moving is never given up", "[updater][download]") {
    Release release;
    release.github.script.assign(499, {.bytes = 10});
    REQUIRE(release.folder().fetchAll(release.exeOnly()));
    CHECK(release.github.askedFrom.size() == 500);
    CHECK(release.onDisk(release.wanted[0]) == release.exe);
}

TEST_CASE("After giving up, the next run goes on where it stopped", "[updater][download]") {
    Release release;
    release.github.script = {{}, {.bytes = 3000}, kNoConnection};
    release.github.scriptRepeats = true;

    DownloadFolder first = release.folder();
    CHECK_FALSE(first.fetchAll(release.wanted));
    CHECK(first.getLastError() == "Could not download Icons part 1: GitHub can't be reached (no connection)");
    CHECK(first.getArrived() == 8000);
    CHECK(first.getTotal() == 14000);
    CHECK(release.github.askedFrom.size() == 2 + RetryPolicy::kTriesWithoutGain);

    // The first file is all there, so only the rest of the second is asked for.
    release.github.script.clear();
    release.github.askedFrom.clear();
    release.github.reports.clear();
    DownloadFolder second = release.folder();
    second.removeAllBut(release.wanted);
    REQUIRE(second.fetchAll(release.wanted));
    CHECK(release.github.askedFrom == Asked{3000});
    CHECK(release.github.reports.front().arrived == 8000);
    CHECK(release.github.reports.back().arrived == 14000);
    CHECK(release.onDisk(release.wanted[1]) == release.icons);
}

TEST_CASE("A server that sends the whole file whatever it is asked", "[updater][download]") {
    Release release;

    SECTION("starts over cleanly") {
        release.github.script = {{.bytes = 1000}, {.ignoresRange = true}};
        REQUIRE(release.folder().fetchAll(release.exeOnly()));
        CHECK(release.github.askedFrom == Asked{0, 1000});
        CHECK(release.onDisk(release.wanted[0]) == release.exe);
    }
    SECTION("and always breaks off at the same place is given up") {
        release.github.script = {{.bytes = 1000, .ignoresRange = true}};
        release.github.scriptRepeats = true;
        CHECK_FALSE(release.folder().fetchAll(release.exeOnly()));
        CHECK(release.github.askedFrom.size() == 1 + RetryPolicy::kTriesWithoutGain);
        CHECK(release.onDisk(release.wanted[0]) == release.exe.substr(0, 1000));
    }
}

TEST_CASE("A body shorter than promised is not the end of the file", "[updater][download]") {
    Release release;
    release.github.script = {{.bytes = 1200, .lost = false}};

    SECTION("size known from the manifest") {}
    SECTION("size known from the server only") { release.wanted[0].size = 0; }

    REQUIRE(release.folder().fetchAll(release.exeOnly()));
    CHECK(release.github.askedFrom == Asked{0, 1200});
    CHECK(release.onDisk(release.wanted[0]) == release.exe);
}

TEST_CASE("416 for a part that doesn't fit starts the file over", "[updater][download]") {
    Release release;

    SECTION("the server says so") {
        release.leavePart(release.wanted[0], release.exe.substr(0, 800));
        release.github.script = {{.status = 416}};
        REQUIRE(release.folder().fetchAll(release.exeOnly()));
        CHECK(release.github.askedFrom == Asked{800, 0});
    }
    SECTION("the part was complete, only its size wasn't known") {
        release.wanted[0].size = 0;
        release.leavePart(release.wanted[0], release.exe);
        REQUIRE(release.folder().fetchAll(release.exeOnly()));
        CHECK(release.github.askedFrom == Asked{5000});
    }
    CHECK(release.onDisk(release.wanted[0]) == release.exe);
}

TEST_CASE("A file that changed between tries is never mixed", "[updater][download]") {
    Release release;
    const std::string sameSize = someFile(release.exe.size(), 3);
    const std::string otherSize = someFile(release.exe.size() + 1, 4);

    SECTION("same size: the hash tells, and one more copy is fetched") {
        release.github.script = {{.bytes = 1000, .insteadOf = sameSize}};
        REQUIRE(release.folder().fetchAll(release.exeOnly()));
        CHECK(release.github.askedFrom == Asked{0, 1000, 0});
        CHECK(release.onDisk(release.wanted[0]) == release.exe);
    }
    SECTION("other size: noticed before any of it is fetched") {
        release.github.script = {{.bytes = 1000}, {.insteadOf = otherSize}};
        REQUIRE(release.folder().fetchAll(release.exeOnly()));
        CHECK(release.github.askedFrom == Asked{0, 1000, 0});
        CHECK(release.onDisk(release.wanted[0]) == release.exe);
        CHECK(release.github.timesArrived(1700) == 0);      // one piece after the first 1000
    }
    SECTION("bytes from another place than asked for: not taken either") {
        release.github.script = {{.bytes = 1000}, {.skips = 100}};
        REQUIRE(release.folder().fetchAll(release.exeOnly()));
        CHECK(release.github.askedFrom == Asked{0, 1000, 0});
        CHECK(release.onDisk(release.wanted[0]) == release.exe);
        CHECK(release.github.timesArrived(1700) == 0);
    }
    SECTION("still wrong the second time: fails, and keeps nothing of it") {
        release.github.script = {{.insteadOf = sameSize}};
        release.github.scriptRepeats = true;
        DownloadFolder folder = release.folder();
        CHECK_FALSE(folder.fetchAll(release.wanted));
        CHECK(release.github.askedFrom == Asked{0, 0});
        CHECK(folder.getLastError().find("not the file this release lists") != std::string::npos);
        CHECK(folder.getArrived() == 0);
        CHECK(fs::is_empty(release.root / "downloads"));
    }
}

TEST_CASE("A part gone bad on disk is thrown away and fetched again", "[updater][download]") {
    Release release;
    SECTION("damaged") { release.leavePart(release.wanted[0], std::string(1000, 'x')); }
    SECTION("complete but damaged") { release.leavePart(release.wanted[0], std::string(5000, 'x')); }
    SECTION("longer than the file") { release.leavePart(release.wanted[0], release.exe + "x"); }

    REQUIRE(release.folder().fetchAll(release.exeOnly()));
    CHECK(release.github.askedFrom.back() == 0);
    CHECK(release.onDisk(release.wanted[0]) == release.exe);
}

TEST_CASE("A busy GitHub is asked again, a missing file is not", "[updater][download]") {
    Release release;

    for (int status : {403, 408, 429, 500, 502, 503, 504}) {
        CAPTURE(status);
        release.github.script = {{.bytes = 1000}, {.status = status, .retryAfter = 45}};
        release.github.askedFrom.clear();
        release.github.secondsSlept = 0;
        DownloadFolder folder = release.folder();
        folder.removeAllBut({});
        REQUIRE(folder.fetchAll(release.exeOnly()));
        CHECK(release.github.askedFrom == Asked{0, 1000, 1000});
        CHECK(release.github.secondsSlept == 1 + 45);
        CHECK(release.onDisk(release.wanted[0]) == release.exe);
    }

    // One file that isn't there: the update stops, and what arrived stays.
    release.github.files.erase("https://x/icons.zip");
    release.github.askedFrom.clear();
    DownloadFolder folder = release.folder();
    CHECK_FALSE(folder.fetchAll(release.wanted));
    CHECK(release.github.askedFrom == Asked{0});
    CHECK(folder.getLastError() == "Could not download Icons part 1: GitHub answered with error 404");
    CHECK(release.onDisk(release.wanted[0]) == release.exe);
}

TEST_CASE("Cancelling keeps what has arrived", "[updater][download]") {
    Release release;

    SECTION("while bytes come in") {
        release.github.cancelWhen = [](const DownloadState& state) { return state.arrived >= 2000; };
        DownloadFolder folder = release.folder();
        CHECK_FALSE(folder.fetchAll(release.wanted));
        CHECK(release.onDisk(release.wanted[0]) == release.exe.substr(0, 2100));
    }
    SECTION("while waiting for the next try") {
        release.github.script = {{.bytes = 1000}, kNoConnection};
        release.github.scriptRepeats = true;
        release.github.cancelWhen = [](const DownloadState& state) { return state.secondsToRetry == 3; };
        CHECK_FALSE(release.folder().fetchAll(release.wanted));
        CHECK(release.github.secondsSlept == 1 + 2 + 1);    // the third wait is 4 s long
        CHECK(release.onDisk(release.wanted[0]) == release.exe.substr(0, 1000));
    }

    release.github.cancelWhen = nullptr;
    release.github.script.clear();
    REQUIRE(release.folder().fetchAll(release.wanted));
    CHECK(release.onDisk(release.wanted[0]) == release.exe);
}

TEST_CASE("Parts are tied to their file and cleared once nobody wants them", "[updater][download]") {
    Release release;
    release.github.script = {{.bytes = 1000}, kNoConnection};
    release.github.scriptRepeats = true;
    CHECK_FALSE(release.folder().fetchAll(release.exeOnly()));
    std::ofstream(release.root / "downloads" / "notes.txt") << "not ours";

    // The next release has another AwowLab.exe under the same name.
    release.github.script.clear();
    release.github.askedFrom.clear();
    const std::string newer = someFile(5000, 9);
    release.github.files["https://x/AwowLab.exe"] = newer;
    const std::vector<Download> next = {{"AwowLab.exe", "https://x/AwowLab.exe", sha256Of(newer), 5000}};

    DownloadFolder folder = release.folder();
    folder.removeAllBut(next);
    CHECK_FALSE(fs::exists(folder.pathOf(release.wanted[0].sha256)));
    REQUIRE(folder.fetchAll(next));
    CHECK(release.github.askedFrom == Asked{0});
    CHECK(release.onDisk(next[0]) == newer);

    folder.removeAllBut({});
    CHECK_FALSE(fs::exists(folder.pathOf(next[0].sha256)));
    CHECK(fs::exists(release.root / "downloads" / "notes.txt"));

    fs::remove(release.root / "downloads" / "notes.txt");
    folder.removeAllBut({});
    CHECK_FALSE(fs::exists(release.root / "downloads"));
}

TEST_CASE("A hash that isn't one never becomes a file name", "[updater][download][path]") {
    Release release;
    release.wanted[0].sha256 = "..\\..\\evil";
    CHECK_FALSE(release.folder().fetchAll(release.wanted));
    CHECK(release.github.askedFrom.empty());
}

TEST_CASE("Two updaters at once don't write into the same part", "[updater][download]") {
    Release release;
    release.leavePart(release.wanted[0], release.exe.substr(0, 1000));
    DownloadFolder folder = release.folder();
    HANDLE other = CreateFileA(folder.pathOf(release.wanted[0].sha256).c_str(), GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
    REQUIRE(other != INVALID_HANDLE_VALUE);
    CHECK_FALSE(folder.fetchAll(release.exeOnly()));
    CloseHandle(other);
    CHECK(folder.getLastError().find("another update running") != std::string::npos);
    CHECK(release.onDisk(release.wanted[0]) == release.exe.substr(0, 1000));
}

TEST_CASE("The manifest is fetched whole or not at all", "[updater][download]") {
    GitHub github;
    github.files = {{"https://x/manifest.json", "{\"version\": \"2.0.3\"}"}};
    std::string text;
    std::string error;

    SECTION("tried again after every kind of break") {
        github.script = {kNoConnection, {.bytes = 5}, {.bytes = 5, .lost = false}, {.status = 503}};
        REQUIRE(fetchText("https://x/manifest.json", github.hooks(), text, error));
        CHECK(text == github.files["https://x/manifest.json"]);
        CHECK(github.askedFrom == Asked{0, 0, 0, 0, 0});
    }
    SECTION("gives up in the end") {
        github.script = {kNoConnection};
        github.scriptRepeats = true;
        CHECK_FALSE(fetchText("https://x/manifest.json", github.hooks(), text, error));
        CHECK(error == "GitHub can't be reached (no connection)");
        CHECK(github.askedFrom.size() == RetryPolicy::kTriesWithoutGain);
    }
    SECTION("one that isn't there fails at once") {
        CHECK_FALSE(fetchText("https://x/manifest.json.sig", github.hooks(), text, error));
        CHECK(error == "GitHub answered with error 404");
        CHECK(github.secondsSlept == 0);
    }
}

TEST_CASE("The window says how much has arrived and when it tries again", "[updater][download]") {
    constexpr uint64_t kMb = 1024 * 1024;
    CHECK(describe({}) == "Checking for updates...");
    CHECK(describe({"AwowLab.exe", 43 * kMb + kMb / 4, 92 * kMb, "", 0}) ==
          "Downloading AwowLab.exe...\n43.2 of 92.0 MB have arrived.");
    CHECK(describe({"AwowLab.exe", 43 * kMb + kMb / 4, 92 * kMb, "The connection was lost", 8}) ==
          "The connection was lost. Trying again in 8 s.\n43.2 of 92.0 MB have arrived and are kept.");
    CHECK(describe({"", 0, 0, "GitHub can't be reached", 2}) ==
          "GitHub can't be reached. Trying again in 2 s.");
}
