#pragma once

// Stratum V1 client (mining.* JSON-RPC over a TCP line stream).
//
// Implemented:
//   - TCP + optional TLS transport (stratum+ssl://, OpenSSL loaded via CMake)
//   - mining.configure / version rolling (BIP320): mask negotiation,
//     mining.set_version_mask, 6th mining.submit parameter
//   - mining.subscribe extranonce1 forwarding, mining.set_extranonce
//   - submit <-> response correlation with a round-trip watchdog
//   - automatic reconnection with exponential backoff (maintenance())

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>

#include "btcminer/config.hpp"
#include "btcminer/job.hpp"

// Forward declaration: keeps OpenSSL out of this header.
typedef struct ssl_st SSL;
typedef struct ssl_ctx_st SSL_CTX;

namespace btcminer {

class StratumClient {
public:
    // Called when a new job arrives (and `clean` may invalidate old work).
    using JobCallback = std::function<void(const Job&)>;
    // Called on mining.set_difficulty.
    using DifficultyCallback = std::function<void(double)>;
    // Called on mining.set_extranonce (and on the subscribe result).
    using ExtranonceCallback = std::function<void(const std::string& extranonce1_hex,
                                                  unsigned extranonce2_size)>;
    // Called when a submit gets an accepted/rejected response.
    using SubmitResultCallback = std::function<void(const Share&, bool accepted)>;
    // Called when the pool grants (or changes) the BIP320 version mask.
    using VersionMaskCallback = std::function<void(uint32_t mask)>;

    explicit StratumClient(Config config);
    ~StratumClient();

    StratumClient(const StratumClient&) = delete;
    StratumClient& operator=(const StratumClient&) = delete;

    void on_job(JobCallback cb) { on_job_ = std::move(cb); }
    void on_difficulty(DifficultyCallback cb) { on_difficulty_ = std::move(cb); }
    void on_extranonce(ExtranonceCallback cb) { on_extranonce_ = std::move(cb); }
    void on_submit_result(SubmitResultCallback cb) { on_submit_result_ = std::move(cb); }
    void on_version_mask(VersionMaskCallback cb) { on_version_mask_ = std::move(cb); }

    // TCP (+TLS) connect + mining.configure + mining.subscribe +
    // mining.authorize, then starts the reader thread. Returns false on
    // connection/handshake failure (maintenance() will keep retrying while
    // the client is running).
    bool connect_and_subscribe();

    // Permanently stops the client: closes the socket, joins the reader.
    void disconnect();

    // Called from the main loop: sweeps timed-out submits and, when the
    // connection dropped, reconnects with exponential backoff.
    void maintenance();

    bool running() const { return running_; }
    bool connected() const { return connected_; }
    bool authorized() const { return authorized_; }
    uint32_t version_mask() const { return version_mask_.load(); }

    // Sends `mining.submit` for a share found by a worker. The share is
    // parked in the pending map until the pool answers (or it times out).
    void submit(const Share& share);

private:
    void reader_loop();
    void handle_line(const std::string& line);
    bool send_line(const std::string& line);
    bool net_send(const char* data, size_t len);
    int net_recv(char* buf, size_t len);
    void close_socket();          // closes fd/SSL without touching running_
    bool start_reader();
    void sweep_timeouts();        // pending submit watchdog

    // Returns false when the pool did not grant version rolling.
    bool send_configure();
    bool send_subscribe();
    bool send_authorize();

    // One connection attempt: DNS + TCP + optional TLS + handshake + reader.
    bool do_connect();

    Config config_;

    int fd_ = -1;                 // socket handle (SOCKET on Windows, int elsewhere)
    SSL* ssl_ = nullptr;          // non-null when pool_tls
    SSL_CTX* ssl_ctx_ = nullptr;  // one context per client
    std::thread reader_;
    std::atomic<bool> running_{false};
    std::atomic<bool> connected_{false};
    std::atomic<bool> authorized_{false};
    std::atomic<uint32_t> version_mask_{0};
    std::mutex write_mtx_;

    int request_id_ = 1;              // JSON-RPC id counter
    int configure_id_ = -1;           // id of the in-flight mining.configure
    int subscribe_id_ = -1;           // id of the in-flight mining.subscribe
    int authorize_id_ = -1;           // id of the in-flight mining.authorize
    unsigned extranonce2_size_ = 4;   // bytes, from mining.subscribe result

    // Submit correlation: request id -> share + send time (for the watchdog).
    struct PendingShare {
        Share share;
        std::chrono::steady_clock::time_point sent;
    };
    std::map<int, PendingShare> pending_;
    std::mutex pending_mtx_;

    // Reconnection backoff.
    std::chrono::steady_clock::time_point next_retry_{};
    std::chrono::milliseconds backoff_{1000};

    JobCallback on_job_;
    DifficultyCallback on_difficulty_;
    ExtranonceCallback on_extranonce_;
    SubmitResultCallback on_submit_result_;
    VersionMaskCallback on_version_mask_;
};

}  // namespace btcminer
