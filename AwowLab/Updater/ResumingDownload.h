#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace awow::updater {

// Downloads that survive a bad connection. What to do after each try is
// decided here, away from WinHTTP, so it can be tested without a network.

// What a server says before the body of its answer.
struct HttpReply {
    int status = 0;
    uint64_t firstByte = 0;     // where in the file the body starts; only a 206 can start past 0
    uint64_t totalBytes = 0;    // size of the whole file, 0 if the server doesn't say
    int retryAfterSeconds = 0;  // 0 if the server doesn't say
};

// Sends one GET for the bytes of url from firstByte to its end. onReply says
// from the headers whether the body is wanted; onData then gets it piece by
// piece. Either returns false to stop there. Returns what went wrong with the
// connection, or empty if nothing did.
using HttpGet = std::function<std::string(const std::string& url, uint64_t firstByte,
                                          const std::function<bool(const HttpReply&)>& onReply,
                                          const std::function<bool(const char* data, size_t size)>& onData)>;

struct DownloadState {
    std::string name;           // what is being fetched; empty while looking for an update
    uint64_t arrived = 0;       // of everything this update fetches, earlier runs included
    uint64_t total = 0;
    std::string trouble;        // why the last try stopped, while waiting for the next one
    int secondsToRetry = 0;
};

// The text the progress window shows for it.
std::string describe(const DownloadState& state);

// "43.2 of 92.9 MB have arrived"
std::string describeArrived(uint64_t arrived, uint64_t total);

struct DownloadHooks {
    HttpGet get;
    std::function<bool(const DownloadState&)> report;   // false once the user has cancelled
    std::function<void()> sleepOneSecond;
};

// How long to wait after a try that didn't finish. A try that got further than
// any before it is followed by the next one almost at once, however often that
// happens; tries that gain nothing wait longer each time, and then give up.
class RetryPolicy {
public:
    static constexpr int kTriesWithoutGain = 8;     // about three minutes of waiting
    static constexpr int kLongestWait = 60;
    static constexpr int kLongestRetryAfter = 300;  // asked to wait longer: give up, the next run goes on

    explicit RetryPolicy(uint64_t startsAt) : furthest_(startsAt) {}

    // Seconds, or nullopt to give up. reached is how far into the file the try got.
    std::optional<int> waitAfter(uint64_t reached, int retryAfterSeconds);

private:
    uint64_t furthest_;
    int triesWithoutGain_ = 0;
};

// Reads "bytes 1000-1999/5000" into where the body starts and the size of the
// whole file (0 for "*"). False if it is anything else.
bool parseContentRange(std::string_view header, uint64_t& firstByte, uint64_t& totalBytes);

// Fetches something small, whole or not at all, such as the manifest.
bool fetchText(const std::string& url, const DownloadHooks& hooks, std::string& text, std::string& error);

struct Download {
    std::string name;
    std::string url;
    std::string sha256;
    uint64_t size = 0;          // 0 if the manifest doesn't say
};

// The folder downloads are kept in until all of them are there. A file is
// named after the SHA-256 it has to end up with, so a later run can tell what
// its parts belong to and never goes on with another file's.
class DownloadFolder {
public:
    DownloadFolder(std::string folder, DownloadHooks hooks);

    std::string pathOf(const std::string& sha256) const;

    // Fetches what isn't there yet, in order, and stops at the first file that
    // can't be had. If true, every file is there and matches its hash; if not,
    // or if the user cancelled, what did arrive stays for the next run.
    bool fetchAll(const std::vector<Download>& wanted);

    // Deletes what a run left behind that isn't wanted any more, and the
    // folder itself once it is empty.
    void removeAllBut(const std::vector<Download>& wanted) const;

    const std::string& getLastError() const { return lastError_; }

    // Bytes on disk and bytes wanted, as the last report had them.
    uint64_t getArrived() const { return state_.arrived; }
    uint64_t getTotal() const { return state_.total; }

private:
    bool fetch(const Download& wanted, uint64_t arrivedOfOthers);
    bool fetchBytes(const Download& wanted, uint64_t arrivedOfOthers);

    std::string folder_;
    DownloadHooks hooks_;
    DownloadState state_;
    std::string lastError_;
};

} // namespace awow::updater
