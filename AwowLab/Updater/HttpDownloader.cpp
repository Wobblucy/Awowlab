#include "HttpDownloader.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <winhttp.h>
#include <algorithm>
#include <cctype>
#include <charconv>
#include <memory>
#include <vector>

#pragma comment(lib, "winhttp.lib")

namespace awow::updater {

namespace {

constexpr size_t kReadBufferSize = 64 * 1024;

// For connecting, and for a connection that has gone silent. A try that is
// given up costs little, since the next one goes on from the same byte.
constexpr int kTimeoutMs = 30000;

struct WinHttpCloser {
    void operator()(HINTERNET handle) const { WinHttpCloseHandle(handle); }
};
using WinHttpHandle = std::unique_ptr<void, WinHttpCloser>;

// A header of the answer, or empty if it isn't there.
std::string headerText(HINTERNET request, DWORD header) {
    DWORD size = 0;
    WinHttpQueryHeaders(request, header, WINHTTP_HEADER_NAME_BY_INDEX,
                        nullptr, &size, WINHTTP_NO_HEADER_INDEX);
    if (size == 0) {
        return {};
    }

    std::wstring wide(size / sizeof(wchar_t), L'\0');
    WinHttpQueryHeaders(request, header, WINHTTP_HEADER_NAME_BY_INDEX,
                        wide.data(), &size, WINHTTP_NO_HEADER_INDEX);

    // The headers asked for are ASCII, so narrowing each character is enough.
    std::string text;
    text.reserve(wide.size());
    for (wchar_t wc : wide) {
        if (wc == L'\0') break;
        text.push_back(static_cast<char>(wc));
    }
    return text;
}

// 0 if the header isn't there or isn't a number.
template <typename Number>
Number headerNumber(HINTERNET request, DWORD header) {
    const std::string text = headerText(request, header);
    Number number = 0;
    auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), number);
    return ec == std::errc() && end == text.data() + text.size() ? number : 0;
}

HttpReply readReply(HINTERNET request) {
    HttpReply reply;
    reply.status = headerNumber<int>(request, WINHTTP_QUERY_STATUS_CODE);
    reply.retryAfterSeconds = headerNumber<int>(request, WINHTTP_QUERY_RETRY_AFTER);
    if (reply.status == 206) {
        parseContentRange(headerText(request, WINHTTP_QUERY_CONTENT_RANGE), reply.firstByte, reply.totalBytes);
    } else {
        reply.totalBytes = headerNumber<uint64_t>(request, WINHTTP_QUERY_CONTENT_LENGTH);
    }
    return reply;
}

} // namespace

HttpDownloader::HttpDownloader() = default;
HttpDownloader::~HttpDownloader() = default;

bool HttpDownloader::parseUrl(const std::string& url, UrlParts& parts) {
    // Update traffic is https-only; plain http would let anyone on the
    // network path tamper with downloads, so refuse it outright.
    std::string lower = url;
    std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    if (lower.starts_with("https://")) {
        parts.port = 443;
    } else {
        lastError_ = "URL must start with https://";
        return false;
    }

    size_t schemeEnd = url.find("://");
    std::string rest = url.substr(schemeEnd + 3);

    size_t pathStart = rest.find('/');
    if (pathStart == std::string::npos) {
        parts.host = rest;
        parts.path = "/";
    } else {
        parts.host = rest.substr(0, pathStart);
        parts.path = rest.substr(pathStart);
    }

    size_t colonPos = parts.host.find(':');
    if (colonPos != std::string::npos) {
        std::string portText = parts.host.substr(colonPos + 1);
        unsigned int port = 0;
        auto [end, ec] = std::from_chars(portText.data(), portText.data() + portText.size(), port);
        if (ec != std::errc() || end != portText.data() + portText.size() ||
            port == 0 || port > 65535) {
            lastError_ = "Invalid port in URL: " + portText;
            return false;
        }
        parts.port = static_cast<uint16_t>(port);
        parts.host = parts.host.substr(0, colonPos);
    }

    return true;
}

bool HttpDownloader::failed(const std::string& what) {
    lastError_ = what + ", error " + std::to_string(GetLastError());
    return false;
}

bool HttpDownloader::get(const std::string& url, uint64_t firstByte,
                         const ReplyHandler& onReply, const DataHandler& onData) {
    UrlParts parts;
    if (!parseUrl(url, parts)) {
        return false;
    }
    return performRequest(parts, firstByte, onReply, onData);
}

bool HttpDownloader::performRequest(const UrlParts& parts, uint64_t firstByte,
                                    const ReplyHandler& onReply, const DataHandler& onData,
                                    int redirectsLeft) {
    std::wstring wideHost(parts.host.begin(), parts.host.end());
    std::wstring widePath(parts.path.begin(), parts.path.end());

    WinHttpHandle session(WinHttpOpen(
        L"AwowLabUpdater/1.0",
        WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0
    ));

    if (!session) {
        return failed("Failed to open WinHTTP session");
    }

    WinHttpSetTimeouts(session.get(), kTimeoutMs, kTimeoutMs, kTimeoutMs, kTimeoutMs);

    WinHttpHandle connection(WinHttpConnect(session.get(), wideHost.c_str(), parts.port, 0));
    if (!connection) {
        return failed("Failed to connect to " + parts.host);
    }

    WinHttpHandle request(WinHttpOpenRequest(
        connection.get(),
        L"GET",
        widePath.c_str(),
        nullptr,
        WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,
        WINHTTP_FLAG_SECURE
    ));

    if (!request) {
        return failed("Failed to create HTTP request");
    }

    if (firstByte > 0) {
        const std::wstring range = L"Range: bytes=" + std::to_wstring(firstByte) + L"-";
        if (!WinHttpAddRequestHeaders(request.get(), range.c_str(), static_cast<DWORD>(-1),
                                      WINHTTP_ADDREQ_FLAG_ADD)) {
            return failed("Failed to create HTTP request");
        }
    }

    if (!WinHttpSendRequest(request.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) {
        return failed("Failed to send HTTP request to " + parts.host);
    }

    if (!WinHttpReceiveResponse(request.get(), nullptr)) {
        return failed("Failed to receive HTTP response from " + parts.host);
    }

    const HttpReply reply = readReply(request.get());

    // GitHub release downloads redirect to a CDN.
    if (reply.status >= 300 && reply.status < 400) {
        std::string redirectUrl = headerText(request.get(), WINHTTP_QUERY_LOCATION);
        if (!redirectUrl.empty()) {
            // Closed before following, so a chain of redirects doesn't keep
            // a connection open for every hop.
            request.reset();
            connection.reset();
            session.reset();

            if (redirectsLeft <= 0) {
                lastError_ = "Too many redirects";
                return false;
            }

            UrlParts redirectParts;
            if (parseUrl(redirectUrl, redirectParts)) {
                return performRequest(redirectParts, firstByte, onReply, onData, redirectsLeft - 1);
            }
            lastError_ = "Invalid redirect URL";
            return false;
        }
    }

    if (!onReply(reply)) {
        return true;
    }

    std::vector<char> buffer(kReadBufferSize);

    while (true) {
        DWORD bytesAvailable = 0;
        if (!WinHttpQueryDataAvailable(request.get(), &bytesAvailable)) {
            // A dropped connection mid-body lands here; treating it as the
            // end of the data would hand back a truncated download.
            return failed("Failed to read HTTP data");
        }

        if (bytesAvailable == 0) {
            break;
        }

        DWORD toRead = std::min(bytesAvailable, static_cast<DWORD>(buffer.size()));
        DWORD bytesRead = 0;
        if (!WinHttpReadData(request.get(), buffer.data(), toRead, &bytesRead)) {
            return failed("Failed to read HTTP data");
        }

        if (bytesRead == 0 || !onData(buffer.data(), bytesRead)) {
            break;
        }
    }

    return true;
}

} // namespace awow::updater
