#include "btcminer/miner.hpp"

#include <chrono>
#include <random>

#include "btcminer/hash.hpp"
#include "btcminer/logger.hpp"
#include "btcminer/platform.hpp"
#include "btcminer/util.hpp"

namespace btcminer {

// --- JobManager ---------------------------------------------------------------

void JobManager::set_job(std::shared_ptr<const Job> job) {
    std::lock_guard<std::mutex> lock(mtx_);
    job_ = std::move(job);
    ++version_;
}

void JobManager::set_extranonce(std::string en1, unsigned en2_size) {
    std::lock_guard<std::mutex> lock(mtx_);
    extranonce1_ = std::move(en1);
    extranonce2_size_ = en2_size == 0 ? 4 : en2_size;
    extranonce2_ = std::string(extranonce2_size_ * 2, '0');
    ++version_;
}

void JobManager::set_target(long double target) {
    std::lock_guard<std::mutex> lock(mtx_);
    target_ = target;
    ++version_;
}

void JobManager::set_target_from_difficulty(double difficulty) {
    set_target(target_from_difficulty(difficulty));
}

void JobManager::set_version_mask(uint32_t mask) {
    std::lock_guard<std::mutex> lock(mtx_);
    if (version_mask_ == mask) return;
    version_mask_ = mask;
    ++version_;
}

bool JobManager::advance_extranonce2() {
    std::lock_guard<std::mutex> lock(mtx_);
    // Increment the hex extranonce2 (big-endian counter over `en2_size` bytes).
    for (int i = static_cast<int>(extranonce2_.size()) - 1; i >= 0; --i) {
        char c = extranonce2_[static_cast<size_t>(i)];
        if (c < 'f') {
            extranonce2_[static_cast<size_t>(i)] =
                static_cast<char>(c == '9' ? 'a' : c + 1);
            ++version_;
            return true;
        }
        extranonce2_[static_cast<size_t>(i)] = '0';
    }
    return false;  // space exhausted
}

JobManager::Snapshot JobManager::snapshot() const {
    std::lock_guard<std::mutex> lock(mtx_);
    Snapshot snap;
    snap.job = job_;
    snap.extranonce1 = extranonce1_;
    snap.extranonce2 = extranonce2_;
    snap.target = target_;
    snap.version = version_;
    snap.version_mask = version_mask_;
    return snap;
}

// --- Miner ---------------------------------------------------------------------

Miner::Miner(JobManager& jobs, std::size_t threads, Stats& stats, SubmitFn submit,
             GpuBackend* gpu, unsigned gpu_batch)
    : jobs_(jobs),
      stats_(stats),
      submit_(std::move(submit)),
      thread_count_(threads),
      gpu_(gpu),
      gpu_batch_(gpu_batch == 0 ? (1u << 20) : gpu_batch) {
    if (thread_count_ == 0) thread_count_ = 1;
}

Miner::~Miner() { stop(); }

void Miner::start() {
    if (running_) return;
    running_ = true;
    workers_.reserve(thread_count_ + 1);

    // GPU worker is launched first so kernel scans start immediately; the CPU
    // workers are started right after and run concurrently with it — both
    // contribute to the same Stats counters.
    const bool gpu_active = (gpu_ != nullptr) && gpu_->ready();
    if (gpu_active) {
        workers_.emplace_back(&Miner::gpu_worker, this);
    }
    for (std::size_t i = 0; i < thread_count_; ++i) {
        workers_.emplace_back(&Miner::worker, this, i);
    }

    if (gpu_active) {
        LOG_INFO << "concurrent mining started: " << thread_count_
                 << " CPU thread(s) + 1 GPU worker (" << gpu_->device_name()
                 << ")";
    } else {
        LOG_INFO << "mining started with " << thread_count_ << " CPU thread(s)";
    }
}

void Miner::stop() {
    if (!running_) return;
    running_ = false;
    for (auto& t : workers_) {
        if (t.joinable()) t.join();
    }
    workers_.clear();
    LOG_INFO << "mining stopped (" << stats_.total_hashes() << " hashes)";
}

void Miner::restart() {
    LOG_INFO << "mining restart requested";
    stop();
    paused_ = false;
    start();
}

void Miner::set_paused(bool paused) {
    if (paused == paused_.load()) return;
    paused_ = paused;
    LOG_INFO << (paused ? "mining paused" : "mining resumed");
}

std::string Miner::status() const {
    if (!running_.load()) return "stopped";
    return paused_.load() ? "paused" : "running";
}

void Miner::worker(std::size_t index) {
    // Best-effort pinning + priority (Windows and Linux).
    platform::set_thread_affinity(index);
    platform::set_thread_priority_high();

    // Each worker starts at a different point of the 32-bit nonce space.
    std::mt19937_64 rng(static_cast<uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count() ^
        (index * 0x9E3779B97F4A7C15ull)));
    uint64_t nonce = rng();

    constexpr uint64_t kBatch = 4096;  // re-check job/target every batch
    JobManager::Snapshot snap;
    uint64_t seen_version = 0;

    while (running_) {
        if (paused_) {
            // Idle politely while paused: no hashing, fast wake-up.
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            continue;
        }
        snap = jobs_.snapshot();
        if (!snap.job || snap.target <= 0.0L) {
            // No work yet (not connected / no difficulty): idle politely.
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }
        if (snap.version != seen_version) {
            seen_version = snap.version;
        }

        // TODO: per-worker merkle root cache — it only changes when the job or
        // extranonce2 changes, recomputing it per batch (not per nonce).
        const auto root = merkle_root(*snap.job, snap.extranonce1, snap.extranonce2);

        // BIP320: with a granted mask, each nonce gets its own rollable version
        // bits so two workers rarely collide on the same (version, nonce) pair.
        // Without rolling the job's own version is used as-is.
        const uint32_t mask = snap.version_mask;
        uint32_t bits = static_cast<uint32_t>(rng());

        for (uint64_t i = 0; i < kBatch && running_ && !paused_; ++i, ++nonce) {
            const uint32_t n = static_cast<uint32_t>(nonce);
            uint32_t version = snap.job->version;
            if (mask != 0) {
                bits = (bits + 0x9E3779B9u) & mask;  // stride: avoid collisions
                version = roll_version(snap.job->version, bits, mask);
            }
            const auto header = serialize_header(*snap.job, root, version, n);
            const auto hash = hash256(header.data(), header.size());
            stats_.add_hashes(1);

            if (meets_target(hash.data(), snap.target)) {
                Share share;
                share.job_id = snap.job->job_id;
                share.extranonce2 = snap.extranonce2;
                share.ntime = snap.job->ntime;
                share.nonce = n;
                share.version_bits = mask != 0 ? (version & mask) : 0;
                share.hash_hex = to_hex(hash.data(), hash.size());
                LOG_INFO << "share found: hash=" << share.hash_hex;
                if (submit_) submit_(share);
            }

            // Abort the batch early if the work changed under us.
            if ((nonce & 0x3FF) == 0 && jobs_.snapshot().version != seen_version) {
                break;
            }
        }
    }
}

void Miner::gpu_worker() {
    // Drives the OpenCL backend: one kernel launch per batch, then harvest
    // candidates and convert them into shares.
    platform::set_thread_priority_high();

    std::mt19937 rng(static_cast<uint32_t>(
        std::chrono::steady_clock::now().time_since_epoch().count()));

    while (running_) {
        if (paused_) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            continue;
        }
        const JobManager::Snapshot snap = jobs_.snapshot();
        if (!snap.job || snap.target <= 0.0L) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }

        const auto root = merkle_root(*snap.job, snap.extranonce1, snap.extranonce2);

        // BIP320: one rollable version per batch (the nonce varies inside the
        // batch, so per-nonce bits would require a host midstate per nonce).
        const uint32_t mask = snap.version_mask;
        uint32_t version = snap.job->version;
        uint32_t version_bits = 0;
        if (mask != 0) {
            version_bits = rng() & mask;
            version = roll_version(snap.job->version, version_bits, mask);
        }

        // Header template with the final version and nonce 0: the kernel
        // overwrites bytes 76..79 per candidate. The host compresses the
        // nonce-independent first block once (midstate) — the kernel only
        // runs two compressions per candidate.
        const auto header = serialize_header(*snap.job, root, version, 0);
        std::array<uint32_t, 8> midstate{};
        std::array<uint8_t, 16> tail{};
        header_midstate(header, midstate, tail);

        const auto target_bytes = target_to_bytes(snap.target);

        const uint32_t base = gpu_nonce_.fetch_add(gpu_batch_);
        std::vector<GpuCandidate> candidates;
        std::string error;
        const uint64_t scanned =
            gpu_->scan(midstate, tail, target_bytes, base, gpu_batch_,
                       candidates, &error);

        if (scanned == 0) {
            if (!error.empty()) LOG_WARN << "GPU scan failed: " << error;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            continue;
        }
        stats_.add_gpu_hashes(scanned);

        for (const auto& candidate : candidates) {
            Share share;
            share.job_id = snap.job->job_id;
            share.extranonce2 = snap.extranonce2;
            share.ntime = snap.job->ntime;
            share.nonce = candidate.nonce;
            share.version_bits = version_bits;
            share.hash_hex = to_hex(candidate.hash.data(), candidate.hash.size());
            LOG_INFO << "GPU share found: hash=" << share.hash_hex;
            if (submit_) submit_(share);
        }
    }
}

}  // namespace btcminer
