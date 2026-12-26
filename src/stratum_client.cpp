#include "btcminer/stratum_client.hpp"

// SSL_set1_host is marked deprecated in OpenSSL 4.0 but remains the
// canonical way to bind a certificate check to a hostname; suppress the
// attribute before any OpenSSL header (same pattern as hash.cpp).
#define OPENSSL_SUPPRESS_DEPRECATED

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>

#include <openssl/err.h>
#include <openssl/ssl.h>

#include "btcminer/json.hpp"
#include "btcminer/logger.hpp"
#include "btcminer/util.hpp"
#include "btcminer/version.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
using socket_t = SOCKET;
static constexpr socket_t kInvalidSocket = INVALID_SOCKET;
#define CLOSE_SOCKET closesocket
#define SHUT_SOCKET SD_BOTH
#else
#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>
using socket_t = int;
static constexpr socket_t kInvalidSocket = -1;
#define CLOSE_SOCKET ::close
#define SHUT_SOCKET SHUT_RDWR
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

// Parses a hex string into a 32-bit mask ("1fffe000" -> 0x1fffe000).
uint32_t parse_hex_mask(const std::string& text) {
    unsigned long value = std::strtoul(text.c_str(), nullptr, 16);
    return static_cast<uint32_t>(value);
}

// mining.notify carries version / nbits / ntime as hex strings ("20000000",
// "6b2f8e2c") on real pools, but some implementations send JSON numbers —
// accept both, otherwise the header fields silently parse as 0.
uint32_t notify_u32(const json::Value& value) {
    if (value.is_string()) {
        const std::string& text = value.as_string();
        if (text.empty()) return 0;
        return static_cast<uint32_t>(std::strtoul(text.c_str(), nullptr, 16));
    }
    return static_cast<uint32_t>(value.as_int());
}

std::string mask_hex(uint32_t mask) {
    char buf[9];
    std::snprintf(buf, sizeof(buf), "%08x", mask);
    return buf;
}
}  // namespace

StratumClient::StratumClient(Config config) : config_(std::move(config)) {}

StratumClient::~StratumClient() { disconnect(); }

// --- Transport -----------------------------------------------------------------

bool StratumClient::send_line(const std::string& line) {
    std::string framed = line + "\n";
    std::lock_guard<std::mutex> lock(write_mtx_);
    if (fd_ == -1) return false;
    if (!net_send(framed.data(), framed.size())) {
        LOG_ERROR << "send() failed, connection lost";
        connected_ = false;
        return false;
    }
    LOG_DEBUG << ">> " << line;
    return true;
}

bool StratumClient::net_send(const char* data, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        int n;
        if (ssl_ != nullptr) {
            n = SSL_write(ssl_, data + sent, static_cast<int>(len - sent));
        } else {
            n = ::send(static_cast<socket_t>(fd_), data + sent,
                       static_cast<int>(len - sent), 0);
        }
        if (n <= 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}

int StratumClient::net_recv(char* buf, size_t len) {
    if (ssl_ != nullptr) {
        return SSL_read(ssl_, buf, static_cast<int>(len));
    }
    return ::recv(static_cast<socket_t>(fd_), buf, static_cast<int>(len), 0);
}

void StratumClient::close_socket() {
    // Caller guarantees the reader thread is joined (or never started), so
    // the SSL object has no concurrent user here.
    std::lock_guard<std::mutex> lock(write_mtx_);
    if (ssl_ != nullptr) {
        SSL_shutdown(ssl_);
        SSL_free(ssl_);
        ssl_ = nullptr;
    }
    if (fd_ != -1) {
        CLOSE_SOCKET(static_cast<socket_t>(fd_));
        fd_ = -1;
    }
}

// --- Connection lifecycle -------------------------------------------------------

bool StratumClient::connect_and_subscribe() {
    ensure_winsock();
    running_ = true;

    bool ok = do_connect();
    if (ok) {
        backoff_ = std::chrono::milliseconds(1000);
    } else {
        // Schedule the next automatic retry (exponential, capped at 60 s).
        next_retry_ = std::chrono::steady_clock::now() + backoff_;
        backoff_ = (std::min)(backoff_ * 2, std::chrono::milliseconds(60000));
    }
    return ok;
}

bool StratumClient::do_connect() {
    struct addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    std::string port = std::to_string(config_.pool_port);
    struct addrinfo* res = nullptr;
    if (getaddrinfo(config_.pool_host.c_str(), port.c_str(), &hints, &res) != 0) {
        LOG_ERROR << "DNS resolution failed for " << config_.pool_host;
        return false;
    }

    socket_t sock = kInvalidSocket;
    for (auto* ai = res; ai != nullptr; ai = ai->ai_next) {
        sock = ::socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (sock == kInvalidSocket) continue;
        if (::connect(sock, ai->ai_addr, static_cast<int>(ai->ai_addrlen)) == 0) break;
        CLOSE_SOCKET(sock);
        sock = kInvalidSocket;
    }
    freeaddrinfo(res);

    if (sock == kInvalidSocket) {
        LOG_ERROR << "cannot connect to pool " << config_.pool_host << ":"
                  << config_.pool_port;
        return false;
    }
    fd_ = static_cast<int>(sock);
    LOG_INFO << "connected to " << (config_.pool_tls ? "stratum+ssl://" : "")
             << config_.pool_host << ":" << config_.pool_port;

    // TLS handshake (stratum+ssl).
    if (config_.pool_tls) {
        if (ssl_ctx_ == nullptr) {
            ssl_ctx_ = SSL_CTX_new(TLS_client_method());
            if (ssl_ctx_ == nullptr) {
                LOG_ERROR << "SSL_CTX_new failed";
                close_socket();
                return false;
            }
            SSL_CTX_set_min_proto_version(ssl_ctx_, TLS1_2_VERSION);
            if (config_.pool_tls_verify) {
                SSL_CTX_set_default_verify_paths(ssl_ctx_);
                SSL_CTX_set_verify(ssl_ctx_, SSL_VERIFY_PEER, nullptr);
            } else {
                SSL_CTX_set_verify(ssl_ctx_, SSL_VERIFY_NONE, nullptr);
            }
        }
        ssl_ = SSL_new(ssl_ctx_);
        if (ssl_ == nullptr || SSL_set_fd(ssl_, static_cast<int>(fd_)) != 1) {
            LOG_ERROR << "SSL setup failed";
            close_socket();
            return false;
        }
        // SNI + hostname check against the certificate.
        SSL_set_tlsext_host_name(ssl_, config_.pool_host.c_str());
        if (config_.pool_tls_verify) {
            SSL_set1_host(ssl_, config_.pool_host.c_str());
        }
        if (SSL_connect(ssl_) != 1) {
            unsigned long e = ERR_get_error();
            char errbuf[256];
            ERR_error_string_n(e, errbuf, sizeof(errbuf));
            LOG_ERROR << "TLS handshake failed: " << errbuf
                      << (config_.pool_tls_verify
                              ? " (use --tls-no-verify for self-signed pools)"
                              : "");
            close_socket();
            return false;
        }
        LOG_INFO << "TLS established: " << SSL_get_version(ssl_) << " / "
                 << SSL_get_cipher_name(ssl_);
    }

    connected_ = true;

    // Handshake order: mining.configure FIRST (BIP310 requires it precedes
    // subscribe), then subscribe, then authorize.
    if (!send_configure()) {
        close_socket();
        connected_ = false;
        return false;
    }
    if (!send_subscribe()) {
        close_socket();
        connected_ = false;
        return false;
    }
    if (!send_authorize()) {
        close_socket();
        connected_ = false;
        return false;
    }

    if (reader_.joinable()) reader_.join();  // previous reader already exited
    return start_reader();
}

bool StratumClient::start_reader() {
    reader_ = std::thread(&StratumClient::reader_loop, this);
    return true;
}

void StratumClient::disconnect() {
    running_ = false;
    // Unblock the reader, then join before freeing the socket/SSL.
    if (fd_ != -1) {
        ::shutdown(static_cast<socket_t>(fd_), SHUT_SOCKET);
    }
    if (reader_.joinable()) reader_.join();
    close_socket();
    connected_ = false;
    if (ssl_ctx_ != nullptr) {
        SSL_CTX_free(ssl_ctx_);
        ssl_ctx_ = nullptr;
    }
}

void StratumClient::maintenance() {
    sweep_timeouts();

    if (!running_ || connected_) return;

    auto now = std::chrono::steady_clock::now();
    if (now < next_retry_) return;

    // The connection dropped: tear down the dead reader/socket, then retry.
    if (fd_ != -1) {
        ::shutdown(static_cast<socket_t>(fd_), SHUT_SOCKET);
    }
    if (reader_.joinable()) reader_.join();
    close_socket();

    LOG_WARN << "reconnecting to " << config_.pool_host << ":" << config_.pool_port
             << " ...";
    if (!connect_and_subscribe()) {
        LOG_WARN << "reconnect failed, next attempt in " << backoff_.count() / 2
                 << " ms";
    }
}

void StratumClient::sweep_timeouts() {
    const auto now = std::chrono::steady_clock::now();
    const auto limit = std::chrono::milliseconds(config_.submit_timeout_ms);
    std::lock_guard<std::mutex> lock(pending_mtx_);
    for (auto it = pending_.begin(); it != pending_.end();) {
        if (now - it->second.sent > limit) {
            LOG_WARN << "share submit timed out (job=" << it->second.share.job_id
                     << " nonce=" << it->second.share.nonce
                     << ") — pool unresponsive, connection may drop";
            it = pending_.erase(it);
        } else {
            ++it;
        }
    }
}

// --- Handshake messages ----------------------------------------------------------

bool StratumClient::send_configure() {
    if (!config_.version_rolling) return true;
    configure_id_ = request_id_++;
    std::ostringstream oss;
    oss << "{\"id\":" << configure_id_
        << ",\"method\":\"mining.configure\",\"params\":[[\"version-rolling\"],"
           "{\"version-rolling.mask\":\""
        << mask_hex(kBip320Mask)
        << "\",\"version-rolling.min-bit-count\":16}]}";
    return send_line(oss.str());
}

bool StratumClient::send_subscribe() {
    subscribe_id_ = request_id_++;
    std::ostringstream oss;
    oss << "{\"id\":" << subscribe_id_
        << ",\"method\":\"mining.subscribe\",\"params\":[\"" BTCMINER_NAME "/"
        << BTCMINER_VERSION "\"]}";
    return send_line(oss.str());
}

bool StratumClient::send_authorize() {
    authorize_id_ = request_id_++;
    std::ostringstream oss;
    oss << "{\"id\":" << authorize_id_
        << ",\"method\":\"mining.authorize\",\"params\":[\"" << config_.pool_user
        << "\",\"" << config_.pool_pass << "\"]}";
    return send_line(oss.str());
}

// --- Reader / protocol handling ---------------------------------------------------

void StratumClient::reader_loop() {
    std::string buffer;
    char chunk[4096];
    while (running_) {
        int n = net_recv(chunk, sizeof(chunk));
        if (n <= 0) {
            if (running_) {
                if (ssl_ != nullptr) {
                    LOG_WARN << "pool closed the connection ("
                             << ERR_reason_error_string(ERR_get_error()) << ")";
                } else {
                    LOG_WARN << "pool closed the connection";
                }
            }
            connected_ = false;
            break;
        }
        buffer.append(chunk, static_cast<size_t>(n));
        size_t nl;
        while ((nl = buffer.find('\n')) != std::string::npos) {
            std::string line = buffer.substr(0, nl);
            buffer.erase(0, nl + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (!line.empty()) handle_line(line);
        }
    }
}

void StratumClient::handle_line(const std::string& line) {
    LOG_DEBUG << "<< " << line;

    bool ok = false;
    json::Value msg = json::parse(line, &ok);
    if (!ok || !msg.is_object()) {
        LOG_WARN << "unparsable stratum message";
        return;
    }

    const std::string method = msg["method"].as_string();
    if (!method.empty()) {
        const json::Value& params = msg["params"];

        if (method == "mining.notify") {
            // params: [job_id, prevhash, coinbase1, coinbase2, merkle_branch,
            //          version, nbits, ntime, clean]
            if (!params.is_array() || params.as_array().size() < 9) {
                LOG_WARN << "malformed mining.notify";
                return;
            }
            const auto& p = params.as_array();
            auto job = std::make_shared<Job>();
            job->job_id = p[0].as_string();
            // Stratum carries prevhash with the bytes of every 32-bit word
            // reversed relative to the block header; undo that here so the
            // header serializer can memcpy it as-is (verified against a real
            // ckpool job: the resulting share hash matches the pool's target).
            {
                const auto bytes = from_hex(p[1].as_string());
                if (bytes.size() == 32) {
                    for (int w = 0; w < 8; ++w) {
                        for (int i = 0; i < 4; ++i) {
                            job->prev_hash[w * 4 + i] = bytes[w * 4 + (3 - i)];
                        }
                    }
                } else {
                    LOG_WARN << "mining.notify: prev_hash is not 32 bytes";
                }
            }
            job->coinbase1 = from_hex(p[2].as_string());
            job->coinbase2 = from_hex(p[3].as_string());
            for (const auto& b : p[4].as_array()) {
                auto bytes = from_hex(b.as_string());
                if (bytes.size() == 32) {
                    std::array<uint8_t, 32> arr{};
                    std::memcpy(arr.data(), bytes.data(), 32);
                    job->merkle_branch.push_back(arr);
                }
            }
            job->version = notify_u32(p[5]);
            job->nbits = notify_u32(p[6]);
            job->ntime = notify_u32(p[7]);
            job->clean = p[8].as_bool(true);

            LOG_INFO << "new job " << job->job_id << " (clean="
                     << (job->clean ? "yes" : "no") << ")";
            if (on_job_) on_job_(*job);
            return;
        }

        if (method == "mining.set_difficulty") {
            if (params.is_array() && !params.as_array().empty()) {
                double diff = params.as_array()[0].as_number(1.0);
                LOG_INFO << "difficulty set to " << diff;
                if (on_difficulty_) on_difficulty_(diff);
            }
            return;
        }

        if (method == "mining.set_extranonce") {
            // params: [extranonce1_hex, extranonce2_size]
            if (params.is_array() && params.as_array().size() >= 2) {
                const auto& p = params.as_array();
                unsigned size = static_cast<unsigned>(p[1].as_int(4));
                extranonce2_size_ = size;
                if (on_extranonce_) on_extranonce_(p[0].as_string(), size);
            }
            return;
        }

        if (method == "mining.set_version_mask") {
            // params: [mask_hex] — the pool changed our BIP320 mask.
            if (params.is_array() && !params.as_array().empty() &&
                params.as_array()[0].is_string()) {
                uint32_t mask = parse_hex_mask(params.as_array()[0].as_string()) &
                                kBip320Mask;
                version_mask_ = mask;
                LOG_INFO << "version mask changed: " << mask_hex(mask);
                if (on_version_mask_) on_version_mask_(mask);
            }
            return;
        }

        if (method == "client.reconnect") {
            LOG_WARN << "pool requested reconnect (client.reconnect)";
            connected_ = false;  // maintenance() picks this up
            return;
        }

        if (method == "client.show_message") {
            if (params.is_array() && !params.as_array().empty()) {
                LOG_INFO << "pool message: " << params.as_array()[0].as_string();
            }
            return;
        }

        LOG_DEBUG << "ignored method " << method;
        return;
    }

    // --- Response to one of our requests (correlated by id) -----------------
    const json::Value& id = msg["id"];
    const json::Value& error = msg["error"];
    if (!id.is_number()) return;

    const int rid = static_cast<int>(id.as_int());
    const json::Value& result = msg["result"];

    // Error present? Stratum uses [code, "message", traceback]; code 0 = no error.
    bool has_error = false;
    std::string error_text;
    if (!error.is_null()) {
        if (error.is_array() && error.as_array().size() >= 2) {
            const double code = error.as_array()[0].as_number(0.0);
            has_error = (code != 0.0);
            error_text = error.as_array()[1].as_string();
        } else if (error.is_bool()) {
            has_error = error.as_bool();
        } else if (error.is_string()) {
            has_error = !error.as_string().empty();
            error_text = error.as_string();
        } else {
            has_error = !error.is_null();
        }
    }
    if (has_error) {
        LOG_WARN << "stratum error (id=" << rid << "): " << error_text;
    }

    if (rid == configure_id_) {
        // BIP310 response: {"result":{"version-rolling":true,
        //   "version-rolling.mask":"1fffe000"}} (or a bare true).
        uint32_t mask = 0;
        if (result.is_object() && result["version-rolling"].as_bool()) {
            mask = kBip320Mask;
            const json::Value& m = result["version-rolling.mask"];
            if (m.is_string() && !m.as_string().empty()) {
                mask = parse_hex_mask(m.as_string());
            }
        } else if (result.is_bool() && result.as_bool()) {
            mask = kBip320Mask;
        }
        mask &= kBip320Mask;  // never touch bits outside BIP320's range
        version_mask_ = mask;
        if (mask != 0) {
            LOG_INFO << "version rolling granted, mask=" << mask_hex(mask);
        } else {
            LOG_INFO << "version rolling not granted by pool";
        }
        if (on_version_mask_) on_version_mask_(mask);
        return;
    }

    if (rid == subscribe_id_) {
        // result: [[subscriptions...], extranonce1_hex, extranonce2_size]
        if (result.is_array()) {
            std::string en1;
            unsigned size = extranonce2_size_;
            for (const auto& item : result.as_array()) {
                if (item.is_string() && en1.empty()) {
                    const std::string& s = item.as_string();
                    if (!s.empty() &&
                        s.find_first_not_of("0123456789abcdefABCDEF") ==
                            std::string::npos) {
                        en1 = s;
                    }
                } else if (item.is_number()) {
                    size = static_cast<unsigned>(item.as_int(4));
                }
            }
            if (!en1.empty()) {
                extranonce2_size_ = size;
                LOG_INFO << "extranonce1=" << en1 << " en2_size=" << size;
                if (on_extranonce_) on_extranonce_(en1, size);
            } else {
                LOG_WARN << "mining.subscribe: no extranonce1 in result";
            }
        } else {
            LOG_WARN << "mining.subscribe failed";
        }
        return;
    }

    if (rid == authorize_id_) {
        if (result.is_bool() && result.as_bool() && !has_error) {
            authorized_ = true;
            LOG_INFO << "authorized on pool as " << config_.pool_user;
        } else {
            LOG_ERROR << "pool rejected credentials for " << config_.pool_user;
        }
        return;
    }

    // mining.submit acknowledgement: correlate with the parked share.
    Share share;
    bool found = false;
    {
        std::lock_guard<std::mutex> lock(pending_mtx_);
        auto it = pending_.find(rid);
        if (it != pending_.end()) {
            share = it->second.share;
            pending_.erase(it);
            found = true;
        }
    }
    if (found) {
        const bool accepted =
            result.is_bool() && result.as_bool() && !has_error;
        LOG_INFO << (accepted ? "share accepted: " : "share rejected: ")
                 << "job=" << share.job_id << " nonce=" << share.nonce;
        if (on_submit_result_) on_submit_result_(share, accepted);
        return;
    }

    LOG_DEBUG << "unmatched stratum response id=" << rid;
}

void StratumClient::submit(const Share& share) {
    if (!connected_) return;

    // Stratum wants fixed-width lowercase hex for ntime / nonce (8 digits).
    char ntime_hex[9];
    char nonce_hex[9];
    std::snprintf(ntime_hex, sizeof(ntime_hex), "%08x", share.ntime);
    std::snprintf(nonce_hex, sizeof(ntime_hex), "%08x", share.nonce);

    const int id = request_id_++;
    {
        std::lock_guard<std::mutex> lock(pending_mtx_);
        pending_[id] = PendingShare{share, std::chrono::steady_clock::now()};
    }

    std::ostringstream oss;
    oss << "{\"id\":" << id << ",\"method\":\"mining.submit\",\"params\":[\""
        << config_.pool_user << "\",\"" << share.job_id << "\",\""
        << share.extranonce2 << "\",\"" << ntime_hex << "\",\"" << nonce_hex << "\"";

    // BIP320: 6th parameter = the version bits this share was found with.
    const uint32_t mask = version_mask_.load();
    if (config_.version_rolling && mask != 0) {
        char version_hex[9];
        std::snprintf(version_hex, sizeof(version_hex), "%08x",
                      share.version_bits & mask);
        oss << ",\"" << version_hex << "\"";
    }
    oss << "]}";

    if (send_line(oss.str())) {
        LOG_INFO << "share submitted: job=" << share.job_id
                 << " nonce=" << nonce_hex;
    } else {
        std::lock_guard<std::mutex> lock(pending_mtx_);
        pending_.erase(id);
    }
}

}  // namespace btcminer
