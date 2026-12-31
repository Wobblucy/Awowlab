#include "ResumingDownload.h"
#include "HashVerifier.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <share.h>

namespace awow::updater {

namespace fs = std::filesystem;

namespace {

constexpr const char* kPartSuffix = ".part";

// 0 if the file isn't there.
uint64_t sizeOf(const std::string& path) {
    std::error_code ec;
    const uintmax_t size = fs::file_size(path, ec);
    return ec ? 0 : size;
}

// The hash names a file on disk, so nothing else may stand in its place.
bool isSha256(const std::string& text) {
    return text.size() == 64 &&
           std::all_of(text.begin(), text.end(), [](unsigned char c) { return std::isxdigit(c) != 0; });
}

// 403 is how GitHub answers too many requests, and a download link that ran
// out; each try starts from the original URL, which gives a new link.
bool isWorthAnotherTry(int status) {
    return status == 0 || status == 200 || status == 206 ||
           status == 403 || status == 408 || status == 429 || status >= 500;
}

std::string troubleWith(int status) {
    if (status == 0) {
        return "GitHub can't be reached";
    }
    if (status == 200 || status == 206) {
        return "The connection was lost";
    }
    return "GitHub answered with error " + std::to_string(status);
}

std::string withDetail(const std::string& trouble, const std::string& detail) {
    return detail.empty() ? trouble : trouble + " (" + detail + ")";
}

// False if the user cancelled.
bool waitForNextTry(int seconds, const DownloadHooks& hooks, DownloadState state, const std::string& trouble) {
    state.trouble = trouble;
    for (state.secondsToRetry = seconds; state.secondsToRetry > 0; --state.secondsToRetry) {
        if (!hooks.report(state)) {
            return false;
        }
        hooks.sleepOneSecond();
    }
    state.trouble.clear();
    return hooks.report(state);
}

std::string megabytes(uint64_t bytes) {
    char text[32];
    std::snprintf(text, sizeof(text), "%.1f", static_cast<double>(bytes) / (1024.0 * 1024.0));
    return text;
}

} // namespace

std::string describe(const DownloadState& state) {
    std::string text;
    if (!state.trouble.empty()) {
        text = state.trouble + ". Trying again in " + std::to_string(state.secondsToRetry) + " s.";
    } else if (state.name.empty()) {
        text = "Checking for updates...";
    } else {
        text = "Downloading " + state.name + "...";
    }

    if (state.total > 0) {
        text += "\n" + describeArrived(state.arrived, state.total);
        text += state.trouble.empty() ? "." : " and are kept.";
    }
    return text;
}

std::string describeArrived(uint64_t arrived, uint64_t total) {
    return megabytes(arrived) + " of " + megabytes(total) + " MB have arrived";
}

std::optional<int> RetryPolicy::waitAfter(uint64_t reached, int retryAfterSeconds) {
    if (reached > furthest_) {
        furthest_ = reached;
        triesWithoutGain_ = 0;
    } else if (++triesWithoutGain_ >= kTriesWithoutGain) {
        return std::nullopt;
    }
    if (retryAfterSeconds > kLongestRetryAfter) {
        return std::nullopt;
    }
    return std::max(retryAfterSeconds, std::min(kLongestWait, 1 << triesWithoutGain_));
}

bool parseContentRange(std::string_view header, uint64_t& firstByte, uint64_t& totalBytes) {
    constexpr std::string_view kUnit = "bytes ";
    if (!header.starts_with(kUnit)) {
        return false;
    }
    header.remove_prefix(kUnit.size());

    const auto readNumber = [&header](uint64_t& out) {
        auto [end, ec] = std::from_chars(header.data(), header.data() + header.size(), out);
        if (ec != std::errc()) {
            return false;
        }
        header.remove_prefix(static_cast<size_t>(end - header.data()));
        return true;
    };
    const auto readChar = [&header](char wanted) {
        if (!header.starts_with(wanted)) {
            return false;
        }
        header.remove_prefix(1);
        return true;
    };

    uint64_t first = 0;
    uint64_t last = 0;
    uint64_t total = 0;
    if (!readNumber(first) || !readChar('-') || !readNumber(last) || !readChar('/')) {
        return false;
    }
    if (!readChar('*') && !readNumber(total)) {
        return false;
    }
    if (!header.empty() || last < first) {
        return false;
    }
    firstByte = first;
    totalBytes = total;
    return true;
}

bool fetchText(const std::string& url, const DownloadHooks& hooks, std::string& text, std::string& error) {
    RetryPolicy retry(0);
    while (true) {
        text.clear();
        HttpReply reply;
        const std::string broken = hooks.get(url, 0,
            [&](const HttpReply& r) {
                reply = r;
                return r.status == 200;
            },
            [&](const char* data, size_t size) {
                text.append(data, size);
                return true;
            });

        if (reply.status == 200 && broken.empty() &&
            (reply.totalBytes == 0 || text.size() == reply.totalBytes)) {
            return true;
        }

        const std::string trouble = troubleWith(reply.status);
        error = withDetail(trouble, broken);
        if (!isWorthAnotherTry(reply.status)) {
            return false;
        }
        const auto seconds = retry.waitAfter(0, reply.retryAfterSeconds);
        if (!seconds || !waitForNextTry(*seconds, hooks, {}, trouble)) {
            return false;
        }
    }
}

DownloadFolder::DownloadFolder(std::string folder, DownloadHooks hooks)
    : folder_(std::move(folder)), hooks_(std::move(hooks)) {}

std::string DownloadFolder::pathOf(const std::string& sha256) const {
    return folder_ + "\\" + sha256 + kPartSuffix;
}

bool DownloadFolder::fetchAll(const std::vector<Download>& wanted) {
    std::error_code ec;
    fs::create_directories(folder_, ec);
    if (ec) {
        lastError_ = "Could not create the download folder: " + ec.message();
        return false;
    }

    state_ = {};
    for (const auto& download : wanted) {
        if (!isSha256(download.sha256)) {
            lastError_ = "The release lists no valid hash for " + download.name;
            return false;
        }
        state_.arrived += sizeOf(pathOf(download.sha256));
        state_.total += download.size;
    }

    for (const auto& download : wanted) {
        const uint64_t arrivedOfOthers = state_.arrived - sizeOf(pathOf(download.sha256));
        if (!fetch(download, arrivedOfOthers)) {
            return false;
        }
    }
    return true;
}

bool DownloadFolder::fetch(const Download& wanted, uint64_t arrivedOfOthers) {
    const std::string path = pathOf(wanted.sha256);
    state_.name = wanted.name;

    // Parts of a file that changed in between, or went bad on disk, only show
    // in the hash. So a mismatch gets one more go, from the first byte.
    for (int copy = 1; copy <= 2; ++copy) {
        if (!fetchBytes(wanted, arrivedOfOthers)) {
            return false;
        }
        if (HashVerifier::verifyFile(path, wanted.sha256)) {
            return true;
        }
        std::error_code ec;
        fs::remove(path, ec);
        state_.arrived = arrivedOfOthers;
    }

    lastError_ = wanted.name + " on GitHub is not the file this release lists. "
                 "The release may just be changing; try again later";
    return false;
}

// True means there is nothing more to get. Whether it is the right file is for
// the hash to say.
bool DownloadFolder::fetchBytes(const Download& wanted, uint64_t arrivedOfOthers) {
    const std::string path = pathOf(wanted.sha256);
    uint64_t have = sizeOf(path);
    RetryPolicy retry(have);

    const auto cancelledByUser = [&] {
        lastError_ = "The download was cancelled";
        return false;
    };
    const auto report = [&] {
        state_.arrived = arrivedOfOthers + have;
        return hooks_.report(state_);
    };
    if (!report()) {
        return cancelledByUser();
    }

    while (wanted.size == 0 || have < wanted.size) {
        HttpReply reply;
        std::ofstream part;
        bool otherFile = false;
        bool cancelled = false;
        bool writeFailed = false;

        const std::string broken = hooks_.get(wanted.url, have,
            [&](const HttpReply& r) {
                reply = r;
                if (r.status != 200 && r.status != 206) {
                    otherFile = r.status == 416;    // it ends before the part we have does
                    return false;
                }
                otherFile = (r.status == 206 && r.firstByte != have) ||
                            (wanted.size > 0 && r.totalBytes > 0 && r.totalBytes != wanted.size);
                if (otherFile) {
                    return false;
                }
                if (r.status == 200) {
                    have = 0;   // the server sends the whole file whatever it was asked for
                }
                // Nobody else may write meanwhile: a second updater would mix its bytes in.
                part.open(path, std::ios::binary | (have > 0 ? std::ios::app : std::ios::trunc), _SH_DENYWR);
                writeFailed = !part.is_open();
                return !writeFailed;
            },
            [&](const char* data, size_t size) {
                part.write(data, static_cast<std::streamsize>(size));
                writeFailed = !part;
                if (writeFailed) {
                    return false;
                }
                have += size;
                cancelled = !report();
                return !cancelled;
            });

        if (part.is_open()) {
            // Buffered bytes only reach the disk here, so a full disk can still
            // fail at this point.
            part.close();
            writeFailed = writeFailed || part.fail();
        }
        if (writeFailed) {
            lastError_ = "Could not save " + wanted.name +
                         ". Is the disk full, or another update running?";
            return false;
        }
        if (cancelled) {
            return cancelledByUser();
        }
        if (otherFile) {
            return true;
        }

        const bool answered = reply.status == 200 || reply.status == 206;
        const uint64_t size = wanted.size > 0 ? wanted.size : reply.totalBytes;
        if (answered && have >= size && (size > 0 || broken.empty())) {
            return true;
        }

        const std::string trouble = troubleWith(reply.status);
        lastError_ = "Could not download " + wanted.name + ": " + withDetail(trouble, broken);
        if (!isWorthAnotherTry(reply.status)) {
            return false;
        }
        const auto seconds = retry.waitAfter(have, reply.retryAfterSeconds);
        if (!seconds) {
            return false;
        }
        if (!waitForNextTry(*seconds, hooks_, state_, trouble)) {
            return cancelledByUser();
        }
    }
    return true;
}

void DownloadFolder::removeAllBut(const std::vector<Download>& wanted) const {
    std::error_code ec;
    std::vector<fs::path> unwanted;
    for (fs::directory_iterator it(folder_, ec), end; !ec && it != end; it.increment(ec)) {
        const fs::path& path = it->path();
        const bool isWanted = std::any_of(wanted.begin(), wanted.end(), [&](const Download& download) {
            return path.stem() == download.sha256;
        });
        if (path.extension() == kPartSuffix && !isWanted) {
            unwanted.push_back(path);
        }
    }
    for (const auto& path : unwanted) {
        fs::remove(path, ec);
    }
    fs::remove(folder_, ec);    // does nothing while files are left in it
}

} // namespace awow::updater
