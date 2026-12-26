#pragma once

#include "HttpClient.h"

#include <atomic>
#include <string_view>

// Which WarcraftLogs address AwowLab talks to. Both lead to the same service,
// reports and app registration. Players in China use the cn one, and a network
// can block one name and let the other through.
namespace warcraftlogs::site {

inline constexpr const char* kMainHost = "www.warcraftlogs.com";
inline constexpr const char* kChinaHost = "cn.warcraftlogs.com";

inline std::atomic<bool>& chinaChosen() {
    static std::atomic<bool> chosen{false};
    return chosen;
}

inline const char* host() { return chinaChosen() ? kChinaHost : kMainHost; }

// For a cn link and for the Simplified Chinese menus. It stays for the run.
inline void useChina() { chinaChosen() = true; }

// After one address couldn't be reached.
inline void useOther(const char* failedHost) { chinaChosen() = std::string_view(failedHost) != kChinaHost; }

// Sends a request to the chosen address, and once more to the other one when
// no connection could be made. Request takes the host. The other address stays
// chosen only if it answered.
template <class Request>
auto request(Request&& send) {
    const char* const first = host();
    try {
        return send(first);
    } catch (const http::HttpException& e) {
        if (!e.unreachable()) throw;
    }
    const char* const second = std::string_view(first) == kChinaHost ? kMainHost : kChinaHost;
    auto response = send(second);
    useOther(first);
    return response;
}

}  // namespace warcraftlogs::site
