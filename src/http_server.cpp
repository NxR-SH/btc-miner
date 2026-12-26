#include "btcminer/http_server.hpp"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>

#include "btcminer/logger.hpp"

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
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
using socket_t = int;
static constexpr socket_t kInvalidSocket = -1;
#define CLOSE_SOCKET ::close
#endif

namespace btcminer {

namespace {
constexpr size_t kMaxHeaderBytes = 16 * 1024;
constexpr size_t kMaxBodyBytes = 1024 * 1024;
constexpr int kIoTimeoutMs = 5000;

const char* reason_phrase(int status) {
    switch (status) {
        case 200: return "OK";
        case 204: return "No Content";
        case 400: return "Bad Request";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 500: return "Internal Server Error";
        default: return "OK";
    }
}

std::string url_decode(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 2 < text.size()) {
            char hex[3] = {text[i + 1], text[i + 2], 0};
            out.push_back(static_cast<char>(std::strtol(hex, nullptr, 16)));
            i += 2;
        } else if (text[i] == '+') {
            out.push_back(' ');
        } else {
            out.push_back(text[i]);
        }
    }
    return out;
}
}  // namespace

HttpServer::~HttpServer() { stop(); }

bool HttpServer::start(uint16_t port, Handler handler, std::string* error) {
#ifdef _WIN32
    // Winsock may not be initialized yet if the dashboard starts before the
    // Stratum client connects (WSAStartup is ref-counted, this is safe).
    {
        WSADATA data;
        WSAStartup(MAKEWORD(2, 2), &data);
    }
#endif
    handler_ = std::move(handler);

    listen_fd_ = static_cast<int>(::socket(AF_INET, SOCK_STREAM, 0));
    if (listen_fd_ == static_cast<int>(kInvalidSocket)) {
        if (error) *error = "socket() failed";
        listen_fd_ = -1;
        return false;
    }

    int reuse = 1;
    ::setsockopt(static_cast<socket_t>(listen_fd_), SOL_SOCKET, SO_REUSEADDR,
                 reinterpret_cast<const char*>(&reuse), sizeof(reuse));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);
    if (::bind(static_cast<socket_t>(listen_fd_),
               reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        if (error) *error = "cannot bind port " + std::to_string(port);
        CLOSE_SOCKET(static_cast<socket_t>(listen_fd_));
        listen_fd_ = -1;
        return false;
    }
    if (::listen(static_cast<socket_t>(listen_fd_), 8) != 0) {
        if (error) *error = "listen() failed";
        CLOSE_SOCKET(static_cast<socket_t>(listen_fd_));
        listen_fd_ = -1;
        return false;
    }

    running_ = true;
    thread_ = std::thread(&HttpServer::loop, this);
    LOG_INFO << "dashboard listening on http://0.0.0.0:" << port;
    return true;
}

void HttpServer::stop() {
    if (!running_ && listen_fd_ == -1) return;
    running_ = false;
    if (listen_fd_ != -1) {
        // Closing the listening socket unblocks accept() in the thread.
        CLOSE_SOCKET(static_cast<socket_t>(listen_fd_));
        listen_fd_ = -1;
    }
    if (thread_.joinable()) thread_.join();
}

void HttpServer::loop() {
    while (running_) {
        sockaddr_storage peer{};
        socklen_t peer_len = sizeof(peer);
        socket_t client = ::accept(static_cast<socket_t>(listen_fd_),
                                   reinterpret_cast<sockaddr*>(&peer),
                                   &peer_len);
        if (client == kInvalidSocket) {
            if (!running_) break;
            continue;
        }
        // Never let a slow/stalled client block the server for long.
#ifdef _WIN32
        DWORD timeout = kIoTimeoutMs;
        ::setsockopt(client, SOL_SOCKET, SO_RCVTIMEO,
                     reinterpret_cast<const char*>(&timeout), sizeof(timeout));
        ::setsockopt(client, SOL_SOCKET, SO_SNDTIMEO,
                     reinterpret_cast<const char*>(&timeout), sizeof(timeout));
#else
        timeval timeout{};
        timeout.tv_sec = kIoTimeoutMs / 1000;
        timeout.tv_usec = (kIoTimeoutMs % 1000) * 1000;
        ::setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
        ::setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
#endif
        handle_client(static_cast<int>(client));
        CLOSE_SOCKET(client);
    }
}

void HttpServer::handle_client(int fd) {
    socket_t sock = static_cast<socket_t>(fd);
    std::string buffer;
    char chunk[4096];

    // --- Read headers -------------------------------------------------------
    size_t header_end = std::string::npos;
    while (header_end == std::string::npos) {
        const int n = ::recv(sock, chunk, sizeof(chunk), 0);
        if (n <= 0) return;
        buffer.append(chunk, static_cast<size_t>(n));
        if (buffer.size() > kMaxHeaderBytes) return;
        header_end = buffer.find("\r\n\r\n");
    }

    // --- Parse request line + headers ---------------------------------------
    const std::string head = buffer.substr(0, header_end);
    std::istringstream lines(head);
    std::string request_line;
    if (!std::getline(lines, request_line)) return;
    if (!request_line.empty() && request_line.back() == '\r')
        request_line.pop_back();

    std::istringstream rl(request_line);
    std::string method, target, version;
    rl >> method >> target >> version;
    if (method.empty() || target.empty()) return;

    std::string path = target;
    std::string query;
    const size_t qpos = target.find('?');
    if (qpos != std::string::npos) {
        path = target.substr(0, qpos);
        query = url_decode(target.substr(qpos + 1));
    }

    size_t content_length = 0;
    std::string line;
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t colon = line.find(':');
        if (colon == std::string::npos) continue;
        std::string key = line.substr(0, colon);
        for (auto& c : key) c = static_cast<char>(std::tolower(c));
        if (key == "content-length") {
            content_length = static_cast<size_t>(
                std::strtoul(line.substr(colon + 1).c_str(), nullptr, 10));
        }
    }
    if (content_length > kMaxBodyBytes) content_length = kMaxBodyBytes;

    // --- Read body -----------------------------------------------------------
    std::string body = buffer.substr(header_end + 4);
    while (body.size() < content_length) {
        const int n = ::recv(sock, chunk, sizeof(chunk), 0);
        if (n <= 0) break;
        body.append(chunk, static_cast<size_t>(n));
    }
    if (body.size() > content_length) body.resize(content_length);

    // --- Dispatch ------------------------------------------------------------
    HttpRequest request;
    request.method = method;
    request.path = path;
    request.query = query;
    request.body = std::move(body);

    HttpResponse response;
    try {
        if (handler_) response = handler_(request);
    } catch (const std::exception& ex) {
        response.status = 500;
        response.body = std::string("internal error: ") + ex.what();
        LOG_ERROR << "dashboard handler failed: " << ex.what();
    }

    std::ostringstream out;
    out << "HTTP/1.1 " << response.status << " "
        << reason_phrase(response.status) << "\r\n"
        << "Content-Type: " << response.content_type << "\r\n"
        << "Content-Length: " << response.body.size() << "\r\n"
        << "Cache-Control: no-store\r\n"
        << "Connection: close\r\n"
        << "\r\n"
        << response.body;
    const std::string serialized = out.str();

    size_t sent = 0;
    while (sent < serialized.size()) {
        const int n = ::send(sock, serialized.data() + sent,
                             static_cast<int>(serialized.size() - sent), 0);
        if (n <= 0) break;
        sent += static_cast<size_t>(n);
    }
}

}  // namespace btcminer
