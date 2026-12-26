// Known-answer tests for the OpenSSL-backed SHA-256 layer.
// Run via `ctest` after building.

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "btcminer/hash.hpp"
#include "btcminer/job.hpp"
#include "btcminer/util.hpp"

namespace {
int g_failures = 0;

void check(const char* name, const std::string& got, const std::string& want) {
    if (got == want) {
        std::printf("[ OK ] %s\n", name);
    } else {
        std::printf("[FAIL] %s\n       got:  %s\n       want: %s\n", name,
                    got.c_str(), want.c_str());
        ++g_failures;
    }
}
}  // namespace

int main() {
    using namespace btcminer;

    // FIPS 180-2 test vector: SHA256("abc")
    {
        const std::string input = "abc";
        uint8_t out[32];
        sha256(reinterpret_cast<const uint8_t*>(input.data()), input.size(), out);
        check("sha256(abc)", to_hex(out, 32),
              "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    }

    // FIPS 180-2 test vector: SHA256("")
    {
        uint8_t out[32];
        sha256(nullptr, 0, out);
        check("sha256(empty)", to_hex(out, 32),
              "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    }

    // Double-SHA256 of empty input (Bitcoin's hash256).
    {
        uint8_t out[32];
        sha256d(nullptr, 0, out);
        check("sha256d(empty)", to_hex(out, 32),
              "5df6e0e2761359d30a8275058e299fcc0381534545f55cf43e41983f5d4c9456");
    }

    // Hex helpers round-trip.
    {
        std::vector<uint8_t> bytes = {0x00, 0xde, 0xad, 0xbe, 0xef, 0xff};
        check("hex round-trip", to_hex(from_hex(to_hex(bytes))), to_hex(bytes));
        check("hex invalid rejected",
              from_hex("zz").empty() ? "empty" : "invalid", "empty");
    }

    // Difficulty-1 target = 0x00000000FFFF0000 * 2^192 (well-known constant).
    {
        long double t = target_from_difficulty(1.0);
        long double want = ldexpl(static_cast<long double>(0xFFFF0000u), 192);
        check("difficulty 1 target", t == want ? "match" : "diff", "match");
        check("difficulty scaling",
              target_from_difficulty(1024.0) < t ? "lower" : "higher", "lower");
    }

    if (g_failures == 0) {
        std::printf("\nall tests passed\n");
        return 0;
    }
    std::printf("\n%d test(s) failed\n", g_failures);
    return 1;
}
