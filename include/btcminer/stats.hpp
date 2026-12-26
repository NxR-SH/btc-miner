#pragma once

#include <atomic>
#include <cstdint>

namespace btcminer {

// Lock-free counters shared by all workers, reported once per interval.
// CPU and GPU hashes are tracked separately so both hashrates can be shown.
class Stats {
public:
    Stats();

    void add_hashes(uint64_t n);
    void add_gpu_hashes(uint64_t n);
    void add_accepted();
    void add_rejected();

    uint64_t total_hashes() const;
    uint64_t cpu_hashes() const;
    uint64_t gpu_hashes() const;
    uint64_t accepted() const;
    uint64_t rejected() const;

    // Hashrate over the lifetime of the counter set (H/s).
    double hashrate() const;
    double cpu_hashrate() const;
    double gpu_hashrate() const;
    // Hashrate since the last call (H/s), for periodic reporting.
    double hashrate_interval();

    void reset_interval();

private:
    std::atomic<uint64_t> hashes_{0};       // CPU
    std::atomic<uint64_t> gpu_hashes_{0};
    std::atomic<uint64_t> accepted_{0};
    std::atomic<uint64_t> rejected_{0};

    uint64_t interval_start_hashes_ = 0;
    std::atomic<uint64_t> interval_start_ms_{0};

    // Instant of construction: all hashrates are averaged from here, so the
    // very first report already shows a non-zero cpu/gpu split.
    uint64_t start_ms_ = 0;
};

}  // namespace btcminer
