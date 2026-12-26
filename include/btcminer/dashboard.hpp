#pragma once

// Web dashboard: registry of mining machines (local + remote reporters),
// command queue (pause / resume / stop / restart delivered inside the
// telemetry POST response) and the embedded HTML page.
//
// Topology (push):
//   - one machine runs `--dashboard [PORT]` and hosts this server
//   - every machine (including the host) pushes a MachineReport every few
//     seconds; the HTTP response carries the next command to execute

#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <string>

#include "btcminer/http_server.hpp"

namespace btcminer {

// One telemetry push from a machine (built by main.cpp from Stats, Miner
// and Sensors).
struct MachineReport {
    std::string id;            // machine-id or hostname
    std::string address;       // BTC address being mined
    std::string status;        // "running" / "paused" / "stopped"
    std::string gpu_name;      // "" when CPU-only
    double hashrate = 0.0;     // H/s, total
    double cpu_hashrate = 0.0;
    double gpu_hashrate = 0.0;
    bool cpu_temp_ok = false;
    double cpu_temp_c = 0.0;
    bool gpu_temp_ok = false;
    double gpu_temp_c = 0.0;
    bool cpu_power_ok = false;
    double cpu_power_w = 0.0;
    bool gpu_power_ok = false;
    double gpu_power_w = 0.0;
    bool cpu_usage_ok = false;
    double cpu_usage = 0.0;    // 0..1
    bool gpu_usage_ok = false;
    double gpu_usage = 0.0;    // 0..1
    unsigned threads = 0;
    uint64_t total_hashes = 0;
    uint64_t accepted = 0;
    uint64_t rejected = 0;
    uint64_t uptime_s = 0;
    int64_t last_seen_ms = 0;  // filled by Dashboard::report
};

// Serializes a report as the JSON body pushed to /api/report.
std::string to_json(const MachineReport& report);

class Dashboard {
public:
    // `defined_address`: the BTC address from the host's config; the page
    // opens on it and lists every machine reporting for it.
    explicit Dashboard(std::string defined_address);
    ~Dashboard();

    Dashboard(const Dashboard&) = delete;
    Dashboard& operator=(const Dashboard&) = delete;

    bool start(uint16_t port, std::string* error = nullptr);
    void stop();

    // Stores a report and returns the next pending command for that machine
    // ("" when there is none). Used by both the local pusher and the remote
    // /api/report endpoint.
    std::string report(const MachineReport& report);

    // Queues a command from the web UI. Returns false for unknown machines
    // or invalid commands.
    bool enqueue_command(const std::string& machine_id,
                         const std::string& command);

    const std::string& defined_address() const { return address_; }

private:
    HttpResponse handle(const HttpRequest& request);
    std::string machines_json() const;
    static std::string html_page();

    mutable std::mutex mtx_;
    std::map<std::string, MachineReport> machines_;
    std::map<std::string, std::deque<std::string>> commands_;
    std::string address_;
    HttpServer server_;
};

}  // namespace btcminer
