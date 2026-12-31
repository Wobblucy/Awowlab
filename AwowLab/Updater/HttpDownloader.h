#pragma once

#include "ResumingDownload.h"

#include <string>
#include <functional>
#include <cstdint>

namespace awow::updater {

// HTTPS downloader on WinHTTP, kept free of third-party libraries so the
// updater binary stays small.
class HttpDownloader {
public:
    HttpDownloader();
    ~HttpDownloader();

    HttpDownloader(const HttpDownloader&) = delete;
    HttpDownloader& operator=(const HttpDownloader&) = delete;

    using ReplyHandler = std::function<bool(const HttpReply&)>;
    using DataHandler = std::function<bool(const char* data, size_t size)>;

    // One try at one GET, as HttpGet describes it. False, with getLastError
    // set, if the connection failed or broke off.
    bool get(const std::string& url, uint64_t firstByte,
             const ReplyHandler& onReply, const DataHandler& onData);

    const std::string& getLastError() const { return lastError_; }

    struct UrlParts {
        std::string host;
        uint16_t port = 443;
        std::string path;
    };

    // Fails, with getLastError set, if the URL is not https or the port is
    // not a number from 1 to 65535.
    bool parseUrl(const std::string& url, UrlParts& parts);

    static constexpr int MAX_REDIRECTS = 5;

private:
    bool performRequest(const UrlParts& parts, uint64_t firstByte,
                        const ReplyHandler& onReply, const DataHandler& onData,
                        int redirectsLeft = MAX_REDIRECTS);

    // Sets getLastError from a WinHTTP call that just failed.
    bool failed(const std::string& what);

    std::string lastError_;
};

} // namespace awow::updater
