#include "btcminer/http_client.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
using socket_t = SOCKET;
static constexpr socket_t kInvalidSocket = INVALID_SOCKET;
#define CLOSE_SOCKET closesocket
#else
#include <netdb.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
using socket_t = int;
static constexpr socket_t kInvalidSocket = -1;
#define CLOSE_SOCKET ::close
#endif

namespace btcminer {

namespace {
#ifdef _WIN32
struct WinsockGuard {
    WinsockGuard() {
        WSADATA data;
        WSAStartup(MAKEWORD(2, 2), &data);
    }
    ~WinsockGuard() { WSACleanup(); }
};
void ensure_winsock() {
    static WinsockGuard guard;
    (void)guard;
}
#else
void ensure_winsock() {}
#endif

struct UrlParts {
    std::string host;
    std::string port = "80";
    std::string path = "/";
};

bool parse_url(const std::string& url, UrlParts* out, std::string* error) {
    const std::string scheme = "http://";
    if (url.rfind(scheme, 0) != 0) {
        if (error) *error = "only http:// URLs are supported: " + url;
        return false;
    }
    std::string rest = url.substr(scheme.size());
    const size_t slash = rest.find('/');
    std::string authority = slash == std::string::npos ? rest : rest.substr(0, slash);
    out->path = slash == std::string::npos ? "/" : rest.substr(slash);
    const size_t colon = authority.rfind(':');
    if (colon != std::string::npos) {
        out->host = authority.substr(0, colon);
        out->port = authority.substr(colon + 1);
    } else {
        out->host = authority;
    }
    if (out->host.empty()) {
        if (error) *error = "URL has no host: " + url;
        return false;
    }
    return true;
}
}  // namespace

bool http_post_json(const std::string& url, const std::string& json,
                    std::string* response_body, std::string* error) {
    ensure_winsock();

    UrlParts parts;
    if (!parse_url(url, &parts, error)) return false;

    struct addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo* res = nullptr;
    if (getaddrinfo(parts.host.c_str(), parts.port.c_str(), &hints, &res) != 0) {
        if (error) *error = "DNS resolution failed for " + parts.host;
        return false;
    }

    socket_t sock = kInvalidSocket;
    for (auto* ai = res; ai != nullptr; ai = ai->ai_next) {
        sock = ::socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (sock == kInvalidSocket) continue;
        // Short timeout so a dead dashboard can never stall the reporter.
#ifdef _WIN32
        DWORD timeout = 5000;
        ::setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO,
                     reinterpret_cast<const char*>(&timeout), sizeof(timeout));
        ::setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO,
                     reinterpret_cast<const char*>(&timeout), sizeof(timeout));
#else
        timeval timeout{5, 0};
        ::setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
        ::setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
#endif
        if (::connect(sock, ai->ai_addr, static_cast<int>(ai->ai_addrlen)) == 0) {
            break;
        }
        CLOSE_SOCKET(sock);
        sock = kInvalidSocket;
    }
    freeaddrinfo(res);

    if (sock == kInvalidSocket) {
        if (error) *error = "cannot connect to " + parts.host + ":" + parts.port;
        return false;
    }

    std::string request = "POST " + parts.path + " HTTP/1.1\r\nHost: " +
                          parts.host + "\r\nContent-Type: application/json\r\n"
                          "Content-Length: " +
                          std::to_string(json.size()) +
                          "\r\nConnection: close\r\n\r\n" + json;

    size_t sent = 0;
    while (sent < request.size()) {
        const int n = ::send(sock, request.data() + sent,
                             static_cast<int>(request.size() - sent), 0);
        if (n <= 0) {
            CLOSE_SOCKET(sock);
            if (error) *error = "send failed";
            return false;
        }
        sent += static_cast<size_t>(n);
    }

    std::string response;
    char buffer[4096];
    for (;;) {
        const int n = ::recv(sock, buffer, sizeof(buffer), 0);
        if (n <= 0) break;
        response.append(buffer, static_cast<size_t>(n));
        if (response.size() > 64 * 1024) break;
    }
    CLOSE_SOCKET(sock);

    const size_t header_end = response.find("\r\n\r\n");
    if (header_end == std::string::npos) {
        if (error) *error = "malformed HTTP response";
        return false;
    }
    const std::string status_line = response.substr(0, response.find("\r\n"));
    // "HTTP/1.1 200 OK"
    const int status = status_line.size() > 12
                           ? std::atoi(status_line.c_str() + 9)
                           : 0;
    if (status < 200 || status >= 300) {
        if (error) *error = "HTTP status " + std::to_string(status);
        return false;
    }
    if (response_body) *response_body = response.substr(header_end + 4);
    return true;
}

}  // namespace btcminer
