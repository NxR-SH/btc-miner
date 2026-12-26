#pragma once

// Shared work state + CPU worker threads.

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "btcminer/gpu_backend.hpp"
#include "btcminer/job.hpp"
#include "btcminer/stats.hpp"

namespace btcminer {

// Holds the current job / extranonce / target, shared between the network
// thread (writer) and the mining workers (readers).
class JobManager {
public:
    struct Snapshot {
        std::shared_ptr<const Job> job;
        std::string extranonce1;
        std::string extranonce2;
        long double target = 0.0L;
        uint64_t version = 0;   // bumps on every change, for cheap change detection
        uint32_t version_mask = 0;  // BIP320 bits the pool granted (0 = no rolling)
    };

    void set_job(std::shared_ptr<const Job> job);
    void set_extranonce(std::string en1, unsigned en2_size);
    void set_target(long double target);
    void set_target_from_difficulty(double difficulty);
    void set_version_mask(uint32_t mask);

    // Advances extranonce2 by one step (workers scan the nonce space inside a
    // fixed extranonce2). Returns false when the space is exhausted.
    bool advance_extranonce2();

    Snapshot snapshot() const;

private:
    mutable std::mutex mtx_;
    std::shared_ptr<const Job> job_;
    std::string extranonce1_;
    std::string extranonce2_ = "00000000";
    unsigned extranonce2_size_ = 4;
    long double target_ = 0.0L;
    uint64_t version_ = 0;
    uint32_t version_mask_ = 0;
};

// CPU miner: one thread per configured core, nonce scanning + share submit.
// When a GpuBackend is attached, an extra worker drives kernel launches —
// CPU and GPU contribute to the same Stats counters concurrently.
//
// Lifecycle: start() spawns the workers, set_paused(true/false) idles them
// without tearing them down, stop() joins them. restart() is stop()+start().
class Miner {
public:
    using SubmitFn = std::function<void(const Share&)>;

    Miner(JobManager& jobs, std::size_t threads, Stats& stats, SubmitFn submit,
          GpuBackend* gpu = nullptr, unsigned gpu_batch = 1u << 20);
    ~Miner();

    void start();
    void stop();
    void restart();

    // Dashboard control surface: "running" / "paused" / "stopped".
    void set_paused(bool paused);
    bool paused() const { return paused_.load(); }
    bool active() const { return running_.load(); }
    std::string status() const;

private:
    void worker(std::size_t index);
    void gpu_worker();

    JobManager& jobs_;
    Stats& stats_;
    SubmitFn submit_;
    std::size_t thread_count_;
    GpuBackend* gpu_;           // may be null (CPU-only mode)
    unsigned gpu_batch_;
    std::atomic<uint32_t> gpu_nonce_{0};
    std::atomic<uint32_t> version_roll_{0};
    std::atomic<bool> running_{false};
    std::atomic<bool> paused_{false};
    std::vector<std::thread> workers_;
};

}  // namespace btcminer
