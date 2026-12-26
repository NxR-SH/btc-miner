#include "btcminer/config.hpp"

#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>

#include "btcminer/logger.hpp"
#include "btcminer/platform.hpp"
#include "btcminer/util.hpp"

namespace btcminer {

namespace {
bool set_key(Config& cfg, const std::string& key, const std::string& value,
             std::string* error) {
    if (key == "pool_host") {
        cfg.pool_host = value;
    } else if (key == "pool_port") {
        cfg.pool_port = static_cast<uint16_t>(std::atoi(value.c_str()));
    } else if (key == "pool_user") {
        cfg.pool_user = value;
    } else if (key == "pool_pass") {
        cfg.pool_pass = value;
    } else if (key == "pool_tls") {
        cfg.pool_tls = (value == "1" || value == "true" || value == "yes");
    } else if (key == "pool_tls_verify") {
        cfg.pool_tls_verify = (value == "1" || value == "true" || value == "yes");
    } else if (key == "version_rolling") {
        cfg.version_rolling = (value == "1" || value == "true" || value == "yes");
    } else if (key == "dashboard_port") {
        cfg.dashboard_port = std::atoi(value.c_str());
    } else if (key == "report_to") {
        cfg.report_to = value;
    } else if (key == "machine_id") {
        cfg.machine_id = value;
    } else if (key == "cpu_tdp_w") {
        cfg.cpu_tdp_w = std::atof(value.c_str());
    } else if (key == "threads") {
        // "auto" (or 0) leaves the count to the automatic detection.
        cfg.threads = (value == "auto")
                          ? 0
                          : static_cast<std::size_t>(std::atoll(value.c_str()));
        cfg.threads_auto = (cfg.threads == 0);
    } else if (key == "use_gpu") {
        cfg.use_gpu = (value == "1" || value == "true" || value == "yes");
    } else if (key == "gpu_batch") {
        cfg.gpu_batch = static_cast<unsigned>(std::atoll(value.c_str()));
        if (cfg.gpu_batch < 1024) cfg.gpu_batch = 1024;
    } else if (key == "log_level") {
        cfg.log_level = value;
    } else if (key == "submit_timeout_ms") {
        cfg.submit_timeout_ms = std::atoi(value.c_str());
    } else {
        if (error) *error = "unknown config key: " + key;
        return false;
    }
    return true;
}
}  // namespace

bool Config::load_file(const std::string& path, std::string* error) {
    std::ifstream in(path);
    if (!in) {
        if (error) *error = "cannot open config file: " + path;
        return false;
    }

    std::string line;
    int lineno = 0;
    while (std::getline(in, line)) {
        ++lineno;
        std::string text = trim(line);
        if (text.empty() || text[0] == '#' || text[0] == ';') continue;

        size_t eq = text.find('=');
        if (eq == std::string::npos) {
            if (error) {
                std::ostringstream oss;
                oss << path << ":" << lineno << ": expected 'key = value'";
                *error = oss.str();
            }
            return false;
        }
        std::string key = trim(text.substr(0, eq));
        std::string value = trim(text.substr(eq + 1));
        std::string err;
        if (!set_key(*this, key, value, &err)) {
            LOG_WARN << path << ":" << lineno << ": " << err;
        }
    }
    return true;
}

bool Config::parse_args(int argc, char** argv, std::string* error) {
    auto need_value = [&](int i) -> const char* {
        if (i + 1 >= argc) {
            if (error) *error = std::string(argv[i]) + " requires a value";
            return nullptr;
        }
        return argv[i + 1];
    };

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            if (error) {
                *error =
                    "usage: btcminer [--config FILE] [--pool HOST:PORT|URL] "
                    "[--user NAME] [--pass PASS] [--threads N|auto] [--no-gpu] "
                    "[--gpu-batch N] [--tls] [--no-version-rolling] "
                    "[--dashboard [PORT]] [--report-to URL] [--machine-id ID] "
                    "[--cpu-tdp W] [--log-level LEVEL]";
            }
            return false;
        }
        const char* v = nullptr;
        if (arg == "--config" || arg == "-c") {
            if (!(v = need_value(i))) return false;
            if (!load_file(v, error)) return false;
            ++i;
        } else if (arg == "--pool") {
            if (!(v = need_value(i))) return false;
            std::string hostport = v;
            // Accept stratum+ssl:// and stratum+tcp:// URL prefixes.
            const std::string kSsl = "stratum+ssl://";
            const std::string kSsls = "stratum+tls://";
            const std::string kTcp = "stratum+tcp://";
            if (hostport.rfind(kSsl, 0) == 0 || hostport.rfind(kSsls, 0) == 0) {
                pool_tls = true;
                hostport = hostport.substr(hostport.find("://") + 3);
            } else if (hostport.rfind(kTcp, 0) == 0) {
                pool_tls = false;
                hostport = hostport.substr(hostport.find("://") + 3);
            }
            size_t colon = hostport.rfind(':');
            if (colon == std::string::npos) {
                pool_host = hostport;
            } else {
                pool_host = hostport.substr(0, colon);
                pool_port = static_cast<uint16_t>(std::atoi(hostport.c_str() + colon + 1));
            }
            ++i;
        } else if (arg == "--tls") {
            pool_tls = true;
        } else if (arg == "--no-tls") {
            pool_tls = false;
        } else if (arg == "--tls-no-verify") {
            pool_tls = true;
            pool_tls_verify = false;
        } else if (arg == "--no-version-rolling") {
            version_rolling = false;
        } else if (arg == "--dashboard") {
            // Optional value: only consume the next argument when it is a port.
            dashboard_port = 8080;
            if (i + 1 < argc && argv[i + 1][0] >= '0' && argv[i + 1][0] <= '9') {
                dashboard_port = std::atoi(argv[i + 1]);
                ++i;
            }
            if (dashboard_port <= 0 || dashboard_port > 65535) {
                if (error) *error = "--dashboard: invalid port";
                return false;
            }
        } else if (arg == "--report-to") {
            if (!(v = need_value(i))) return false;
            report_to = v;
            ++i;
        } else if (arg == "--machine-id") {
            if (!(v = need_value(i))) return false;
            machine_id = v;
            ++i;
        } else if (arg == "--cpu-tdp") {
            if (!(v = need_value(i))) return false;
            cpu_tdp_w = std::atof(v);
            if (cpu_tdp_w <= 0.0) cpu_tdp_w = 65.0;
            ++i;
        } else if (arg == "--user") {
            if (!(v = need_value(i))) return false;
            pool_user = v;
            ++i;
        } else if (arg == "--pass") {
            if (!(v = need_value(i))) return false;
            pool_pass = v;
            ++i;
        } else if (arg == "--threads") {
            if (!(v = need_value(i))) return false;
            if (std::string(v) == "auto") {
                threads = 0;
            } else {
                threads = static_cast<std::size_t>(std::atoll(v));
            }
            threads_auto = (threads == 0);
            ++i;
        } else if (arg == "--no-gpu") {
            use_gpu = false;
        } else if (arg == "--gpu-batch") {
            if (!(v = need_value(i))) return false;
            gpu_batch = static_cast<unsigned>(std::atoll(v));
            if (gpu_batch < 1024) gpu_batch = 1024;
            ++i;
        } else if (arg == "--log-level") {
            if (!(v = need_value(i))) return false;
            log_level = v;
            ++i;
        } else {
            if (error) *error = "unknown argument: " + arg;
            return false;
        }
    }

    // Automatic multithreading: size the CPU worker pool from the machine
    // (one core kept free for the network thread, one more for the GPU
    // worker) unless the user pinned an explicit count.
    if (threads == 0) {
        threads = platform::recommended_cpu_threads(use_gpu);
        threads_auto = true;
    }
    return true;
}

}  // namespace btcminer
