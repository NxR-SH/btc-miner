#pragma once

// Block template / Stratum job handling: merkle root computation, 80-byte
// block header serialization and share target checks.

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace btcminer {

// A work unit received via `mining.notify`.
struct Job {
    std::string job_id;
    uint32_t version = 0;
    std::array<uint8_t, 32> prev_hash{};                 // header byte order
    std::vector<std::array<uint8_t, 32>> merkle_branch;
    std::vector<uint8_t> coinbase1;                      // coinbase prefix
    std::vector<uint8_t> coinbase2;                      // coinbase suffix
    uint32_t ntime = 0;
    uint32_t nbits = 0;
    bool clean = true;
};

// A candidate solution found by a worker, ready for `mining.submit`.
struct Share {
    std::string job_id;
    std::string extranonce2;   // hex
    uint32_t ntime = 0;
    uint32_t nonce = 0;
    // BIP320: the version bits this share was found with. Sent as the 6th
    // mining.submit parameter when version rolling was negotiated; 0 when it
    // was not (the pool then uses the job's own version).
    uint32_t version_bits = 0;
    std::string hash_hex;      // sha256d(header), big-endian hex (for logs)
};

// --- Version rolling (BIP320) -------------------------------------------------

// Bits 13..28 of nVersion are reserved for general purpose use; this is the
// mask BIP320 defines and the one miners offer in mining.configure.
inline constexpr uint32_t kBip320Mask = 0x1fffe000u;

// Final nVersion: fixed bits come from the job, rollable bits from the miner.
// `mask` is the intersection granted by the pool (0 → job version unchanged).
inline uint32_t roll_version(uint32_t job_version, uint32_t version_bits,
                             uint32_t mask) {
    return (job_version & ~mask) | (version_bits & mask);
}

// coinbase = coinbase1 || extranonce1 || extranonce2 || coinbase2,
// then fold the stratum merkle branches on top (double-SHA each step).
std::array<uint8_t, 32> merkle_root(const Job& job,
                                    const std::string& extranonce1_hex,
                                    const std::string& extranonce2_hex);

// 80-byte block header: version | prev_hash | merkle_root | ntime | nbits | nonce.
// `version` is the final nVersion (job version with BIP320 bits already
// applied) — the pool recomputes it from job_version and our version_bits.
std::array<uint8_t, 80> serialize_header(const Job& job,
                                         const std::array<uint8_t, 32>& merkle_root,
                                         uint32_t version, uint32_t nonce);

// Splits an 80-byte header into the two parts the GPU kernel needs:
//   - midstate: SHA-256 state after compressing bytes 0..63 (nonce- and
//     version-dependent, so it is recomputed on the host once per batch)
//   - tail:     bytes 64..79, whose last four bytes are the nonce slot
// Only two compressions remain per candidate instead of three.
void header_midstate(const std::array<uint8_t, 80>& header,
                     std::array<uint32_t, 8>& midstate,
                     std::array<uint8_t, 16>& tail);

// --- Target / difficulty -----------------------------------------------------

// Difficulty 1 target (0x00000000FFFF0000...) expressed in the same unit as
// hash_as_number(), divided by `difficulty`.
long double target_from_difficulty(double difficulty);

// Big-endian 256-bit hash as a long double (relative precision ~1e-19,
// plenty for share checking — the pool is authoritative anyway).
long double hash_as_number(const uint8_t hash[32]);

inline bool meets_target(const uint8_t hash[32], long double target) {
    return hash_as_number(hash) <= target;
}

// Serializes a long double target into the 32-byte big-endian form used by the
// GPU kernel comparison (bytes below the 64-bit mantissa precision are zeroed,
// which can only make the target stricter by ~2^-128 — irrelevant in practice).
std::array<uint8_t, 32> target_to_bytes(long double target);

}  // namespace btcminer
