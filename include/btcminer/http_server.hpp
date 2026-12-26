#pragma once

// Minimal blocking HTTP/1.1 server for the dashboard: one accept loop on a
// background thread, requests handled sequentially (they are tiny), socket
// timeouts so a stalled client can never wedge shutdown.

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <thread>

namespace btcminer {

struct HttpRequest {
    std::string method;    // "GET" / "POST"
    std::string path;      // "/api/report"
    std::string query;     // "machine=rig1&cmd=pause"
    std::string body;      // POST payload
};

struct HttpResponse {
    int status = 200;
    std::string content_type = "text/plain; charset=utf-8";
    std::string body;
};

class HttpServer {
public:
    using Handler = std::function<HttpResponse(const HttpRequest&)>;

    HttpServer() = default;
    ~HttpServer();

    HttpServer(const HttpServer&) = delete;
    HttpServer& operator=(const HttpServer&) = delete;

    // Binds `port` on 0.0.0.0 and starts serving on a background thread.
    bool start(uint16_t port, Handler handler, std::string* error = nullptr);
    void stop();

    bool running() const { return running_; }

private:
    void loop();
    void handle_client(int client);

    int listen_fd_ = -1;
    std::thread thread_;
    std::atomic<bool> running_{false};
    Handler handler_;
};

}  // namespace btcminer
