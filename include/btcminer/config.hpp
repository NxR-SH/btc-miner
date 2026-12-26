#pragma once

#include <cstddef>
#include <string>

namespace btcminer {

// Runtime configuration, loaded from a simple `key = value` file.
struct Config {
    // Pool connection (Stratum V1)
    std::string pool_host = "stratum.example.org";
    uint16_t pool_port = 3333;
    std::string pool_user = "";       // wallet or pool account
    std::string pool_pass = "x";
    bool pool_tls = false;            // TLS transport (stratum+ssl://, --tls)
    bool pool_tls_verify = true;      // verify the pool certificate chain

    // Mining
    std::size_t threads = 0;          // 0 = auto-detect (see threads_auto)
    bool threads_auto = true;         // true when the user did not pin a count
    bool use_gpu = true;              // OpenCL backend (falls back silently)
    unsigned gpu_batch = 1u << 20;    // nonces per kernel launch
    bool version_rolling = true;      // BIP320 nVersion rolling (--no-version-rolling)

    // Dashboard (see dashboard.hpp): 0 = disabled.
    //   --dashboard [PORT]   host the web dashboard (default port 8080)
    //   --report-to URL      push telemetry to a remote dashboard instead
    int dashboard_port = 0;           // 0 = do not host a dashboard
    std::string report_to;            // e.g. "http://192.168.1.10:8080"
    std::string machine_id;           // empty → hostname
    double cpu_tdp_w = 65.0;          // TDP used to estimate CPU power

    // Behaviour / debug
    std::string log_level = "info";
    int submit_timeout_ms = 10000;    // share round-trip watchdog (reconnect)

    // Loads `key = value` pairs; unknown keys are reported as warnings.
    // Returns false if the file could not be opened.
    bool load_file(const std::string& path, std::string* error = nullptr);

    // Applies CLI overrides, e.g. `--threads 4`. Returns false on bad usage.
    bool parse_args(int argc, char** argv, std::string* error = nullptr);
};

}  // namespace btcminer
