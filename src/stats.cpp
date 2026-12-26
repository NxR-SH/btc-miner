#include "btcminer/stats.hpp"

#include <chrono>

namespace btcminer {

namespace {
uint64_t now_ms() {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

double rate(uint64_t hashes, uint64_t elapsed_ms) {
    if (elapsed_ms == 0) return 0.0;
    return static_cast<double>(hashes) * 1000.0 / static_cast<double>(elapsed_ms);
}
}  // namespace

Stats::Stats() : start_ms_(now_ms()) {}

void Stats::add_hashes(uint64_t n) { hashes_.fetch_add(n, std::memory_order_relaxed); }

void Stats::add_gpu_hashes(uint64_t n) {
    gpu_hashes_.fetch_add(n, std::memory_order_relaxed);
}

void Stats::add_accepted() { accepted_.fetch_add(1, std::memory_order_relaxed); }

void Stats::add_rejected() { rejected_.fetch_add(1, std::memory_order_relaxed); }

uint64_t Stats::total_hashes() const {
    return cpu_hashes() + gpu_hashes();
}

uint64_t Stats::cpu_hashes() const { return hashes_.load(std::memory_order_relaxed); }

uint64_t Stats::gpu_hashes() const {
    return gpu_hashes_.load(std::memory_order_relaxed);
}

uint64_t Stats::accepted() const { return accepted_.load(std::memory_order_relaxed); }

uint64_t Stats::rejected() const { return rejected_.load(std::memory_order_relaxed); }

double Stats::hashrate() const { return rate(total_hashes(), now_ms() - start_ms_); }

double Stats::cpu_hashrate() const { return rate(cpu_hashes(), now_ms() - start_ms_); }

double Stats::gpu_hashrate() const { return rate(gpu_hashes(), now_ms() - start_ms_); }

double Stats::hashrate_interval() {
    const uint64_t now = now_ms();
    const uint64_t start = interval_start_ms_.load();
    if (start == 0) {
        interval_start_ms_.store(now);
        interval_start_hashes_ = total_hashes();
        return 0.0;
    }
    const uint64_t elapsed = now - start;
    if (elapsed < 500) return 0.0;  // don't spam tiny windows
    const uint64_t hashes = total_hashes() - interval_start_hashes_;
    interval_start_ms_.store(now);
    interval_start_hashes_ = total_hashes();
    return rate(hashes, elapsed);
}

void Stats::reset_interval() {
    interval_start_ms_.store(now_ms());
    interval_start_hashes_ = total_hashes();
}

}  // namespace btcminer
