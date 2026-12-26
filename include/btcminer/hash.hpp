#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace btcminer {

// --- SHA-256 primitives -----------------------------------------------------

void sha256(const uint8_t* data, size_t len, uint8_t out[32]);

// Hash256 = SHA-256(SHA-256(x)) — the double hash used by Bitcoin.
void sha256d(const uint8_t* data, size_t len, uint8_t out[32]);

std::vector<uint8_t> sha256(const std::vector<uint8_t>& data);
std::vector<uint8_t> sha256d(const std::vector<uint8_t>& data);

// --- Bitcoin-specific helpers -----------------------------------------------

// Hash a byte range with sha256d.
std::array<uint8_t, 32> hash256(const uint8_t* data, size_t len);

// SHA-256 midstate: the chaining value after compressing exactly one full
// 64-byte block, with no padding and no length suffix. Used to precompute the
// nonce-independent first block of the Bitcoin header on the host.
void sha256_midstate(const uint8_t block[64], uint32_t state_out[8]);

}  // namespace btcminer
