// OAuth callback server tests: the local server that receives the browser
// redirect during WarcraftLogs sign-in. Everything here talks to 127.0.0.1
// only; no request leaves the machine.

#include <catch2/catch_test_macros.hpp>

#include "Auth/Site.h"
#include "HttpClient.h"
#include "LocalHttpServer.h"

#include <boost/asio.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>

#include <chrono>
#include <string>
#include <thread>
#include <vector>

namespace beast = boost::beast;
namespace bhttp = beast::http;
namespace net = boost::asio;
using tcp = net::ip::tcp;

using warcraftlogs::http::LocalHttpServer;

namespace {

// First free port in a range unlikely to clash with the real sign-in ports
int findFreePort(LocalHttpServer& server) {
    for (int port = 47810; port < 47860; ++port) {
        if (server.tryBind(port)) {
            return port;
        }
    }
    FAIL("No free port for the callback server");
    return 0;
}

tcp::socket connectTo(net::io_context& ioc, int port) {
    tcp::socket socket(ioc);
    socket.connect(tcp::endpoint(net::ip::make_address("127.0.0.1"),
                                 static_cast<unsigned short>(port)));
    return socket;
}

void sendGet(tcp::socket& socket, const std::string& target) {
    std::string request = "GET " + target + " HTTP/1.1\r\nHost: localhost\r\n\r\n";
    net::write(socket, net::buffer(request));
}

std::string readBody(tcp::socket& socket) {
    beast::flat_buffer buffer;
    bhttp::response<bhttp::string_body> res;
    beast::error_code ec;
    bhttp::read(socket, buffer, res, ec);
    return res.body();
}

bool waitForComplete(const LocalHttpServer& server, std::chrono::seconds limit) {
    auto deadline = std::chrono::steady_clock::now() + limit;
    while (!server.isComplete() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return server.isComplete();
}

} // namespace

TEST_CASE("A client that sends nothing does not block the callback", "[oauth][server]") {
    LocalHttpServer server;
    int port = findFreePort(server);
    REQUIRE(server.startAsync(port, 30));

    net::io_context ioc;
    tcp::socket silent = connectTo(ioc, port);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    tcp::socket browser = connectTo(ioc, port);
    sendGet(browser, "/callback?code=abc&state=xyz");

    bool complete = waitForComplete(server, std::chrono::seconds(5));
    beast::error_code ec;
    silent.close(ec);
    CHECK(complete);

    server.stop();
    auto result = server.getResult();
    REQUIRE(result.has_value());
    CHECK(result->code == "abc");
    CHECK(result->state == "xyz");
}

TEST_CASE("A silent client cannot keep the server past its deadline", "[oauth][server]") {
    LocalHttpServer server;
    int port = findFreePort(server);
    REQUIRE(server.startAsync(port, 2));

    net::io_context ioc;
    tcp::socket silent = connectTo(ioc, port);

    bool complete = waitForComplete(server, std::chrono::seconds(6));
    beast::error_code ec;
    silent.close(ec);
    CHECK(complete);

    server.stop();
    auto result = server.getResult();
    REQUIRE(result.has_value());
    CHECK_FALSE(result->isSuccess());
}

TEST_CASE("Requests for other paths do not end the wait", "[oauth][server]") {
    LocalHttpServer server;
    int port = findFreePort(server);
    REQUIRE(server.startAsync(port, 30));

    net::io_context ioc;
    bool callbackDelivered = false;
    try {
        tcp::socket favicon = connectTo(ioc, port);
        sendGet(favicon, "/favicon.ico");
        readBody(favicon);

        tcp::socket browser = connectTo(ioc, port);
        sendGet(browser, "/callback?code=abc&state=xyz");
        readBody(browser);
        callbackDelivered = true;
    } catch (const std::exception&) {
        // Connection refused: the server stopped after the first request
    }

    CHECK(waitForComplete(server, std::chrono::seconds(5)));
    server.stop();

    CHECK(callbackDelivered);
    auto result = server.getResult();
    REQUIRE(result.has_value());
    CHECK(result->code == "abc");
}

TEST_CASE("A callback from somewhere else doesn't end the sign-in", "[oauth][server]") {
    LocalHttpServer server;
    const int port = findFreePort(server);
    server.expectState("mine");
    REQUIRE(server.startAsync(port, 30));

    net::io_context ioc;
    for (const char* wrong : {"/callback?error=access_denied&state=other", "/callback?code=evil", "/callback"}) {
        tcp::socket page = connectTo(ioc, port);
        sendGet(page, wrong);
        readBody(page);
        CHECK_FALSE(server.isComplete());
    }
    tcp::socket browser = connectTo(ioc, port);
    sendGet(browser, "/callback?code=abc&state=mine");
    readBody(browser);
    CHECK(waitForComplete(server, std::chrono::seconds(5)));
    server.stop();
    const auto result = server.getResult();
    REQUIRE(result.has_value());
    CHECK(result->code == "abc");
    CHECK(result->error.empty());
}

TEST_CASE("The error page does not echo markup from the request", "[oauth][server]") {
    LocalHttpServer server;
    int port = findFreePort(server);
    REQUIRE(server.startAsync(port, 30));

    net::io_context ioc;
    tcp::socket browser = connectTo(ioc, port);
    sendGet(browser, "/callback?error=access_denied&error_description=%3Cscript%3Ealert(1)%3C%2Fscript%3E");
    std::string body = readBody(browser);

    CHECK(waitForComplete(server, std::chrono::seconds(5)));
    server.stop();

    CHECK_FALSE(body.empty());
    CHECK(body.find("<script>") == std::string::npos);

    auto result = server.getResult();
    REQUIRE(result.has_value());
    CHECK(result->error == "access_denied");
}

// --- Connections that go quiet ---------------------------------------------

namespace {

// How long a request to a port on this PC took to fail, and how it failed
struct FailedRequest {
    bool threw = false;
    bool unreachable = false;
    std::string message;
    std::chrono::milliseconds took{0};
};

FailedRequest failingRequest(int port) {
    warcraftlogs::http::HttpClient client;
    client.setPort(port);
    client.setConnectTimeouts(400, 400);
    client.setTimeout(400);

    FailedRequest result;
    const auto start = std::chrono::steady_clock::now();
    try {
        (void)client.post("127.0.0.1", "/api/v2/user", "{}");
    } catch (const warcraftlogs::http::HttpException& e) {
        result.threw = true;
        result.unreachable = e.unreachable();
        result.message = e.what();
    }
    result.took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
    return result;
}

// Puts the choice of address back after a test
struct SiteChoice {
    bool before = warcraftlogs::site::chinaChosen();
    explicit SiteChoice(bool china) { warcraftlogs::site::chinaChosen() = china; }
    ~SiteChoice() { warcraftlogs::site::chinaChosen() = before; }
};

}  // namespace

TEST_CASE("A server that accepts and then says nothing doesn't hold a request forever", "[http][timeout]") {
    net::io_context ioc;
    tcp::acceptor silent(ioc, tcp::endpoint(net::ip::make_address("127.0.0.1"), 0));
    silent.listen();

    const FailedRequest result = failingRequest(silent.local_endpoint().port());
    INFO(result.message);
    CHECK(result.threw);
    CHECK(result.unreachable);
    // awow::isConnectionError() knows a failure to connect by these words
    CHECK(result.message.find("Network error during") != std::string::npos);
    CHECK(result.took >= std::chrono::milliseconds(300));
    CHECK(result.took < std::chrono::seconds(5));
}

TEST_CASE("A port nobody listens on fails as unreachable", "[http][timeout]") {
    int port = 0;
    {
        net::io_context ioc;
        tcp::acceptor closed(ioc, tcp::endpoint(net::ip::make_address("127.0.0.1"), 0));
        port = closed.local_endpoint().port();
    }
    const FailedRequest result = failingRequest(port);
    INFO(result.message);
    CHECK(result.threw);
    CHECK(result.unreachable);
    CHECK(result.took < std::chrono::seconds(5));
}

TEST_CASE("The other WarcraftLogs address is used when one can't be reached", "[http][site]") {
    using warcraftlogs::http::HttpException;
    using warcraftlogs::http::HttpResponse;
    namespace site = warcraftlogs::site;
    std::vector<std::string> asked;

    SECTION("the main one is blocked") {
        SiteChoice choice(false);
        const auto send = [&](const char* host) -> HttpResponse {
            asked.push_back(host);
            if (asked.back() == site::kMainHost) throw HttpException("blocked", 0, true);
            return {200, "ok", {}};
        };
        CHECK(site::request(send).body == "ok");
        CHECK(asked == std::vector<std::string>{site::kMainHost, site::kChinaHost});
        // The next request goes straight to the one that answered
        CHECK(site::request(send).body == "ok");
        CHECK(asked.back() == site::kChinaHost);
        CHECK(asked.size() == 3);
    }
    SECTION("the Chinese one is blocked") {
        SiteChoice choice(true);
        const auto send = [&](const char* host) -> HttpResponse {
            asked.push_back(host);
            if (asked.back() == site::kChinaHost) throw HttpException("blocked", 0, true);
            return {200, "ok", {}};
        };
        CHECK(site::request(send).body == "ok");
        CHECK(std::string(site::host()) == site::kMainHost);
    }
    SECTION("neither answers: the choice stays as it was") {
        SiteChoice choice(false);
        CHECK_THROWS_AS(site::request([&](const char* host) -> HttpResponse {
            asked.push_back(host);
            throw HttpException("blocked", 0, true);
        }), HttpException);
        CHECK(asked.size() == 2);
        CHECK(std::string(site::host()) == site::kMainHost);
    }
    SECTION("a request that was sent isn't sent twice") {
        SiteChoice choice(false);
        CHECK_THROWS_AS(site::request([&](const char* host) -> HttpResponse {
            asked.push_back(host);
            throw HttpException("dropped half way", 0, false);
        }), HttpException);
        CHECK(asked.size() == 1);
    }
}
