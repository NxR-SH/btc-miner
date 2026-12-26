#include "btcminer/job.hpp"

#include <cmath>
#include <cstring>

#include "btcminer/hash.hpp"
#include "btcminer/util.hpp"

namespace btcminer {

std::array<uint8_t, 32> merkle_root(const Job& job,
                                    const std::string& extranonce1_hex,
                                    const std::string& extranonce2_hex) {
    // coinbase = coinbase1 || extranonce1 || extranonce2 || coinbase2
    std::vector<uint8_t> coinbase;
    coinbase.reserve(job.coinbase1.size() + extranonce1_hex.size() / 2 +
                     extranonce2_hex.size() / 2 + job.coinbase2.size());

    auto append_hex = [&coinbase](const std::string& hex) {
        auto bytes = from_hex(hex);
        coinbase.insert(coinbase.end(), bytes.begin(), bytes.end());
    };

    coinbase.insert(coinbase.end(), job.coinbase1.begin(), job.coinbase1.end());
    append_hex(extranonce1_hex);
    append_hex(extranonce2_hex);
    coinbase.insert(coinbase.end(), job.coinbase2.begin(), job.coinbase2.end());

    auto root = hash256(coinbase.data(), coinbase.size());

    // Fold the stratum merkle branches over the coinbase hash.
    std::vector<uint8_t> buf(64);
    for (const auto& branch : job.merkle_branch) {
        std::memcpy(buf.data(), root.data(), 32);
        std::memcpy(buf.data() + 32, branch.data(), 32);
        root = hash256(buf.data(), 64);
    }
    return root;
}

std::array<uint8_t, 80> serialize_header(const Job& job,
                                         const std::array<uint8_t, 32>& root,
                                         uint32_t version, uint32_t nonce) {
    std::array<uint8_t, 80> header{};

    auto put_u32_le = [](uint8_t* p, uint32_t v) {
        p[0] = static_cast<uint8_t>(v);
        p[1] = static_cast<uint8_t>(v >> 8);
        p[2] = static_cast<uint8_t>(v >> 16);
        p[3] = static_cast<uint8_t>(v >> 24);
    };

    put_u32_le(header.data() + 0, version);
    std::memcpy(header.data() + 4, job.prev_hash.data(), 32);
    std::memcpy(header.data() + 36, root.data(), 32);
    put_u32_le(header.data() + 68, job.ntime);
    put_u32_le(header.data() + 72, job.nbits);
    put_u32_le(header.data() + 76, nonce);
    return header;
}

void header_midstate(const std::array<uint8_t, 80>& header,
                     std::array<uint32_t, 8>& midstate,
                     std::array<uint8_t, 16>& tail) {
    // Bytes 0..63 carry version, prev_hash and the first 28 bytes of the
    // merkle root: everything but the nonce. Compress them once on the host.
    sha256_midstate(header.data(), midstate.data());
    // Bytes 64..79 = last 4 of merkle root | ntime | nbits | nonce.
    std::memcpy(tail.data(), header.data() + 64, 16);
}

long double target_from_difficulty(double difficulty) {
    if (difficulty <= 0.0) difficulty = 1.0;
    // Difficulty-1 target = 0x00000000FFFF0000 * 2^192.
    const long double diff1 = ldexpl(static_cast<long double>(0xFFFF0000u), 192);
    return diff1 / static_cast<long double>(difficulty);
}

long double hash_as_number(const uint8_t hash[32]) {
    long double value = 0.0L;
    for (int i = 0; i < 32; ++i) {
        value = value * 256.0L + static_cast<long double>(hash[i]);
    }
    return value;
}

std::array<uint8_t, 32> target_to_bytes(long double target) {
    std::array<uint8_t, 32> out{};
    if (target <= 0.0L) return out;
    // Peel off one big-endian byte at a time from the most significant side.
    long double remaining = target;
    for (int i = 0; i < 32; ++i) {
        const long double scale = ldexpl(1.0L, 8 * (31 - i));
        const long double quotient = floorl(remaining / scale);
        long double byte_value = quotient;
        // Modulo 256 without fmodl precision surprises on huge values.
        byte_value -= floorl(byte_value / 256.0L) * 256.0L;
        if (byte_value < 0.0L) byte_value = 0.0L;
        if (byte_value > 255.0L) byte_value = 255.0L;
        out[static_cast<size_t>(i)] = static_cast<uint8_t>(byte_value);
        remaining -= quotient * scale;
    }
    return out;
}

}  // namespace btcminer
