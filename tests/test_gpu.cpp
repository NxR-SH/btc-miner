// GPU backend sanity test.
//
// Strategy: scan a range with an "always true" target (all 0xFF) so every
// nonce becomes a candidate, then cross-check the GPU digest of the first
// candidate against the CPU (OpenSSL) sha256d. This proves the kernel's
// SHA-256, header serialization and result plumbing all agree.
//
// Exits 0 with a message when no OpenCL device is available (not a failure).

#include <cstdio>
#include <cstring>

#include "btcminer/gpu_backend.hpp"
#include "btcminer/hash.hpp"
#include "btcminer/job.hpp"

int main() {
    using namespace btcminer;

    std::string why;
    if (!GpuBackend::available(&why)) {
        std::printf("[SKIP] no OpenCL device: %s\n", why.c_str());
        return 0;
    }

    GpuBackend gpu;
    std::string error;
    if (!gpu.init(&error)) {
        std::printf("[FAIL] init: %s\n", error.c_str());
        return 1;
    }

    // Header template with recognizable fields.
    Job job;
    job.version = 0x20000000;
    job.prev_hash.fill(0x11);
    job.ntime = 0x60000000;
    job.nbits = 0x1d00ffff;
    std::array<uint8_t, 32> root{};
    root.fill(0x22);
    const auto header = serialize_header(job, root, job.version, 0);
    std::array<uint32_t, 8> midstate{};
    std::array<uint8_t, 16> tail{};
    header_midstate(header, midstate, tail);

    // Max target: every hash matches.
    std::array<uint8_t, 32> target;
    target.fill(0xFF);

    std::vector<GpuCandidate> candidates;
    const uint32_t base = 12345;
    const uint32_t count = 4096;
    const uint64_t scanned =
        gpu.scan(midstate, tail, target, base, count, candidates, &error);
    if (scanned != count) {
        std::printf("[FAIL] scan returned %llu (expected %u): %s\n",
                    static_cast<unsigned long long>(scanned), count, error.c_str());
        return 1;
    }
    if (candidates.empty()) {
        std::printf("[FAIL] no candidates with a max target\n");
        return 1;
    }
    std::printf("[ OK ] scanned %u nonces, %zu candidate(s) collected\n", count,
                candidates.size());

    // Cross-check the first candidate against the CPU implementation.
    const GpuCandidate& first = candidates[0];
    auto gpu_header = header;
    gpu_header[76] = static_cast<uint8_t>(first.nonce);
    gpu_header[77] = static_cast<uint8_t>(first.nonce >> 8);
    gpu_header[78] = static_cast<uint8_t>(first.nonce >> 16);
    gpu_header[79] = static_cast<uint8_t>(first.nonce >> 24);
    const auto cpu_hash = hash256(gpu_header.data(), gpu_header.size());

    if (std::memcmp(cpu_hash.data(), first.hash.data(), 32) != 0) {
        std::printf("[FAIL] GPU/CPU hash mismatch for nonce %u\n", first.nonce);
        std::printf("  gpu: ");
        for (int i = 0; i < 32; ++i) std::printf("%02x", first.hash[i]);
        std::printf("\n  cpu: ");
        for (int i = 0; i < 32; ++i) std::printf("%02x", cpu_hash[i]);
        std::printf("\n");
        return 1;
    }
    std::printf("[ OK ] GPU digest matches OpenSSL sha256d (nonce %u)\n",
                first.nonce);

    // Nonces must be inside the requested window.
    for (const auto& candidate : candidates) {
        if (candidate.nonce < base || candidate.nonce >= base + count) {
            std::printf("[FAIL] nonce %u outside window\n", candidate.nonce);
            return 1;
        }
    }
    std::printf("[ OK ] all nonces inside [%u, %u)\n", base, base + count);

    gpu.shutdown();
    std::printf("\ngpu tests passed\n");
    return 0;
}
