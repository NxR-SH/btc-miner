#pragma once

// GPU backend: scans nonce ranges on an OpenCL device using the embedded
// sha256d kernel. Loaded dynamically — no OpenCL SDK required.
//
// The host precomputes the SHA-256 midstate of the nonce-independent first
// header block, so the kernel only runs two compressions per candidate. All
// device buffers are allocated once in init() and reused by every scan().

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace btcminer {

// A candidate found by the GPU (before it becomes a Share).
struct GpuCandidate {
    uint32_t nonce = 0;
    std::array<uint8_t, 32> hash{};
};

class GpuBackend {
public:
    GpuBackend() = default;
    ~GpuBackend();

    GpuBackend(const GpuBackend&) = delete;
    GpuBackend& operator=(const GpuBackend&) = delete;

    // True when an OpenCL loader AND at least one device are present.
    // `why` (optional) receives the reason when false.
    static bool available(std::string* why = nullptr);

    // Loads the library, picks the best device (GPU preferred), builds the
    // kernel and allocates the resident buffers. Returns false with an
    // explanatory error on any failure.
    bool init(std::string* error = nullptr);

    // Scans `count` nonces starting at `base_nonce` against `target`
    // (32 bytes, big-endian), resuming the hash from `midstate` and patching
    // the nonce into `tail`. Candidates are appended to `out`. Returns the
    // number of nonces scanned, or 0 on failure (with `error` filled).
    uint64_t scan(const std::array<uint32_t, 8>& midstate,
                  const std::array<uint8_t, 16>& tail,
                  const std::array<uint8_t, 32>& target, uint32_t base_nonce,
                  uint32_t count, std::vector<GpuCandidate>& out,
                  std::string* error = nullptr);

    bool ready() const { return ready_; }

    const std::string& device_name() const { return device_name_; }
    const std::string& device_vendor() const { return device_vendor_; }
    unsigned compute_units() const { return compute_units_; }
    uint64_t total_scanned() const { return total_scanned_; }

    void shutdown();

private:
    bool ready_ = false;
    bool ctx_ready_ = false;
    std::string device_name_;
    std::string device_vendor_;
    unsigned compute_units_ = 0;
    uint64_t total_scanned_ = 0;

    // Opaque OpenCL handles (typed in the .cpp to keep the header SDK-free).
    // Created once in init(), written in place by every scan().
    void* context_ = nullptr;
    void* queue_ = nullptr;
    void* program_ = nullptr;
    void* kernel_ = nullptr;
    void* buf_tail_ = nullptr;
    void* buf_midstate_ = nullptr;
    void* buf_target_ = nullptr;
    void* buf_nonces_ = nullptr;
    void* buf_hashes_ = nullptr;
    void* buf_counter_ = nullptr;

    static constexpr uint32_t kMaxResults = 64;
};

}  // namespace btcminer
