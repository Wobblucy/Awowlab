#include "HttpClient.h"

#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/ssl.hpp>
#include <boost/beast/version.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ssl/error.hpp>
#include <boost/asio/ssl/stream.hpp>

#include <sstream>
#include <iomanip>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincrypt.h>
#include <openssl/x509.h>
#endif

namespace beast = boost::beast;
namespace http = beast::http;
namespace net = boost::asio;
namespace ssl = net::ssl;
using tcp = net::ip::tcp;

namespace {

// Long encounters return much more data per page of events than short
// ones, and thirty seconds was not enough for a ten-minute fight.
constexpr int kDefaultTimeoutMs = 120000;

constexpr int kDefaultConnectTimeoutMs = 8000;
constexpr int kDefaultHandshakeTimeoutMs = 15000;
// Saying goodbye isn't worth waiting for; the answer is already here.
constexpr int kShutdownTimeoutMs = 1000;
constexpr int kHttpsPort = 443;

// Beast caps a response body at 8 MB by default. A page of fight events
// is capped at ten thousand events rather than by size, so a long
// encounter can exceed that; raising the cap keeps one page as one query.
constexpr std::uint64_t kMaxResponseBodyBytes = 256ull * 1024 * 1024;

std::optional<std::string> bearerHeader(const std::optional<std::string>& token) {
    if (!token) {
        return std::nullopt;
    }
    return "Bearer " + *token;
}

// Runs one network step to its end, or fails it with beast::error::timeout.
// Beast's time limits only work on asynchronous operations: a blocking read
// ignores them and waits forever on a connection that has gone quiet.
template <class Start>
beast::error_code runStep(net::io_context& ioc, beast::tcp_stream& tcpStream, int limitMs, Start&& start) {
    beast::error_code result = net::error::operation_aborted;
    tcpStream.expires_after(std::chrono::milliseconds(limitMs));
    start([&result](beast::error_code ec, auto&&...) { result = ec; });
    ioc.restart();
    ioc.run();
    tcpStream.expires_never();
    return result;
}

void throwOnError(const beast::error_code& ec) {
    if (ec) {
        throw beast::system_error{ec};
    }
}

#ifdef _WIN32
// OpenSSL can't see the Windows certificate stores on its own
// (set_default_verify_paths() only knows Unix-style CA file paths),
// so copy the system-trusted roots into an OpenSSL store once and
// share it across requests.
X509_STORE* systemTrustStore() {
    static X509_STORE* store = [] {
        X509_STORE* s = X509_STORE_new();
        for (const wchar_t* storeName : { L"ROOT", L"CA" }) {
            HCERTSTORE winStore = CertOpenSystemStoreW(0, storeName);
            if (!winStore) {
                continue;
            }
            PCCERT_CONTEXT cert = nullptr;
            while ((cert = CertEnumCertificatesInStore(winStore, cert)) != nullptr) {
                const unsigned char* encoded = cert->pbCertEncoded;
                X509* x509 = d2i_X509(nullptr, &encoded, static_cast<long>(cert->cbCertEncoded));
                if (x509) {
                    X509_STORE_add_cert(s, x509);
                    X509_free(x509);
                }
            }
            CertCloseStore(winStore, 0);
        }
        return s;
    }();
    return store;
}
#endif

} // namespace

namespace warcraftlogs::http {

HttpClient::HttpClient()
    : m_timeoutMs(kDefaultTimeoutMs)
    , m_connectTimeoutMs(kDefaultConnectTimeoutMs)
    , m_handshakeTimeoutMs(kDefaultHandshakeTimeoutMs)
    , m_port(kHttpsPort)
{
}

HttpClient::~HttpClient() = default;

HttpClient::HttpClient(HttpClient&&) noexcept = default;
HttpClient& HttpClient::operator=(HttpClient&&) noexcept = default;

void HttpClient::setTimeout(int timeoutMs) {
    m_timeoutMs = timeoutMs;
}

int HttpClient::getTimeout() const noexcept {
    return m_timeoutMs;
}

void HttpClient::setConnectTimeouts(int connectMs, int handshakeMs) {
    m_connectTimeoutMs = connectMs;
    m_handshakeTimeoutMs = handshakeMs;
}

void HttpClient::setPort(int port) {
    m_port = port;
}

HttpResponse HttpClient::post(
    const std::string& host,
    const std::string& path,
    const std::string& body,
    const std::string& contentType,
    const std::optional<std::string>& authToken
) {
    return performRequest("POST", host, path, body, contentType, bearerHeader(authToken));
}

HttpResponse HttpClient::get(
    const std::string& host,
    const std::string& path,
    const std::optional<std::string>& authToken
) {
    return performRequest("GET", host, path, "", "", bearerHeader(authToken));
}

HttpResponse HttpClient::postForm(
    const std::string& host,
    const std::string& path,
    const std::map<std::string, std::string>& formData
) {
    std::ostringstream body;
    bool first = true;
    for (const auto& [key, value] : formData) {
        if (!first) body << "&";
        first = false;
        body << urlEncode(key) << "=" << urlEncode(value);
    }

    return performRequest(
        "POST",
        host,
        path,
        body.str(),
        "application/x-www-form-urlencoded",
        std::nullopt
    );
}

HttpResponse HttpClient::performRequest(
    const std::string& method,
    const std::string& host,
    const std::string& path,
    const std::string& body,
    const std::string& contentType,
    const std::optional<std::string>& authHeader
) {
    bool connected = false;
    try {
        net::io_context ioc;
        ssl::context ctx(ssl::context::tlsv12_client);

        // Trust whatever certificate authorities Windows trusts, then
        // require a valid peer certificate. SSL_CTX_set1_cert_store bumps
        // the store's refcount, so the shared store stays valid.
#ifdef _WIN32
        SSL_CTX_set1_cert_store(ctx.native_handle(), systemTrustStore());
#else
        ctx.set_default_verify_paths();
#endif
        ctx.set_verify_mode(ssl::verify_peer);

        // A host has several addresses; the next one is tried when one doesn't answer.
        tcp::resolver resolver(ioc);
        std::optional<beast::tcp_stream> tcpStream;
        beast::error_code connectError = net::error::host_not_found;
        for (const auto& entry : resolver.resolve(host, std::to_string(m_port))) {
            tcpStream.emplace(ioc);
            connectError = runStep(ioc, *tcpStream, m_connectTimeoutMs, [&](auto done) {
                tcpStream->async_connect(entry.endpoint(), std::move(done));
            });
            if (!connectError) {
                break;
            }
        }
        throwOnError(connectError);

        beast::ssl_stream<beast::tcp_stream> stream(std::move(*tcpStream), ctx);
        auto& lowest = beast::get_lowest_layer(stream);

        if (!SSL_set_tlsext_host_name(stream.native_handle(), host.c_str())) {
            beast::error_code ec{static_cast<int>(::ERR_get_error()), net::error::get_ssl_category()};
            throw beast::system_error{ec};
        }

        // Verify the certificate was actually issued for this host;
        // verify_peer alone only checks the chain of trust.
        if (!SSL_set1_host(stream.native_handle(), host.c_str())) {
            beast::error_code ec{static_cast<int>(::ERR_get_error()), net::error::get_ssl_category()};
            throw beast::system_error{ec};
        }

        throwOnError(runStep(ioc, lowest, m_handshakeTimeoutMs, [&](auto done) {
            stream.async_handshake(ssl::stream_base::client, std::move(done));
        }));
        connected = true;

        ::http::verb verb = ::http::verb::get;
        if (method == "POST") {
            verb = ::http::verb::post;
        } else if (method == "PUT") {
            verb = ::http::verb::put;
        } else if (method == "DELETE") {
            verb = ::http::verb::delete_;
        }

        ::http::request<::http::string_body> req{verb, path, 11};
        req.set(::http::field::host, host);
        req.set(::http::field::user_agent, BOOST_BEAST_VERSION_STRING);
        req.set(::http::field::accept, "application/json");

        if (!contentType.empty()) {
            req.set(::http::field::content_type, contentType);
        }

        if (authHeader) {
            req.set(::http::field::authorization, *authHeader);
        }

        if (!body.empty()) {
            req.body() = body;
        }

        req.prepare_payload();

        throwOnError(runStep(ioc, lowest, m_timeoutMs, [&](auto done) {
            ::http::async_write(stream, req, std::move(done));
        }));

        beast::flat_buffer buffer;
        ::http::response_parser<::http::string_body> parser;
        parser.body_limit(kMaxResponseBodyBytes);
        // Piece by piece, so the limit is on silence and a slow download can finish.
        while (!parser.is_done()) {
            throwOnError(runStep(ioc, lowest, m_timeoutMs, [&](auto done) {
                ::http::async_read_some(stream, buffer, parser, std::move(done));
            }));
        }
        auto& res = parser.get();

        HttpResponse response;
        response.statusCode = static_cast<int>(res.result());
        response.body = std::move(res.body());

        for (const auto& field : res) {
            response.headers[std::string(field.name_string())] = std::string(field.value());
        }

        // An error here is normal (stream_truncated) and ignored.
        runStep(ioc, lowest, kShutdownTimeoutMs, [&](auto done) { stream.async_shutdown(std::move(done)); });

        return response;

    } catch (const std::exception& e) {
        std::string errorMsg = "Network error during " + method + " " + host + path + ": " + e.what();
        throw HttpException(errorMsg, 0, !connected);
    } catch (...) {
        // Non-std exceptions, e.g. from OpenSSL.
        std::string errorMsg = "Unknown network error during " + method + " " + host + path;
        throw HttpException(errorMsg, 0, !connected);
    }
}

std::string HttpClient::urlEncode(const std::string& value) {
    std::ostringstream escaped;
    escaped.fill('0');
    escaped << std::hex;

    for (char c : value) {
        // RFC 3986 unreserved characters pass through; the rest are percent-encoded.
        if (isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == '.' || c == '~') {
            escaped << c;
        } else {
            escaped << std::uppercase;
            escaped << '%' << std::setw(2) << static_cast<int>(static_cast<unsigned char>(c));
            escaped << std::nouppercase;
        }
    }

    return escaped.str();
}

} // namespace warcraftlogs::http
