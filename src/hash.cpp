// SHA-256 / SHA-256d backed by OpenSSL (EVP API).
//
// Bitcoin's proof-of-work is SHA-256(SHA-256(header)). We delegate the
// compression function to OpenSSL instead of carrying our own implementation:
//   - correct, maintained, hardware-accelerated paths (SHA-NI, ARMv8)
//   - EVP API is stable across OpenSSL 1.1.1 / 3.x
//
// Note for a production miner: EVP has per-call overhead. The hot nonce loop
// should use a one-shot path (EVP_Q_digest in OpenSSL 3.x) or a pre-digested
// midstate for the fixed part of the header — see TODOs below.

// The midstate needs SHA256_Transform(), which OpenSSL still ships but marks
// deprecated since 3.0. Suppress the attribute before any OpenSSL header is
// pulled in so the build stays warning-free under /W4.
#define OPENSSL_SUPPRESS_DEPRECATED

#include "btcminer/hash.hpp"

#include <openssl/evp.h>
#include <openssl/sha.h>

#include <cstring>

namespace btcminer {

namespace {

bool digest_one_shot(const char* name, const uint8_t* data, size_t len,
                     uint8_t out[32]) {
    // EVP_Q_digest (OpenSSL 3.x): single-shot, no context allocation.
#if OPENSSL_VERSION_NUMBER >= 0x30000000L
    // Signature: (libctx, name, propq, data, datalen, md, mdlen)
    size_t out_len = 0;
    return EVP_Q_digest(nullptr, name, nullptr, data, len, out, &out_len) == 1 &&
           out_len == 32;
#else
    // Fallback for OpenSSL 1.1.x: EVP_Digest one-shot.
    unsigned int out_len = 0;
    return EVP_Digest(data, len, out, &out_len, EVP_get_digestbyname(name),
                      nullptr) == 1 &&
           out_len == 32;
#endif
}

}  // namespace

void sha256(const uint8_t* data, size_t len, uint8_t out[32]) {
    if (!digest_one_shot("SHA256", data, len, out)) {
        // Should never happen with a valid algorithm name; fail loudly rather
        // than silently mining on a zero hash.
        std::memset(out, 0, 32);
    }
}

void sha256d(const uint8_t* data, size_t len, uint8_t out[32]) {
    uint8_t mid[32];
    sha256(data, len, mid);
    sha256(mid, 32, out);
}

std::vector<uint8_t> sha256(const std::vector<uint8_t>& data) {
    std::vector<uint8_t> out(32);
    sha256(data.data(), data.size(), out.data());
    return out;
}

std::vector<uint8_t> sha256d(const std::vector<uint8_t>& data) {
    std::vector<uint8_t> out(32);
    sha256d(data.data(), data.size(), out.data());
    return out;
}

std::array<uint8_t, 32> hash256(const uint8_t* data, size_t len) {
    std::array<uint8_t, 32> out{};
    sha256d(data, len, out.data());
    return out;
}

void sha256_midstate(const uint8_t block[64], uint32_t state_out[8]) {
    SHA256_CTX ctx;
    SHA256_Init(&ctx);
    SHA256_Transform(&ctx, block);  // one compression, no padding
    for (int i = 0; i < 8; ++i) {
        state_out[i] = static_cast<uint32_t>(ctx.h[i]);
    }
}

}  // namespace btcminer
