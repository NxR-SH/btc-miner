#pragma once

// Hardware sensors for the dashboard:
//   - GPU temperature / power / utilization: NVML (loaded dynamically)
//   - CPU temperature: WMI on Windows, hwmon/thermal on Linux
//   - CPU utilization: system counters (GetSystemTimes / /proc/stat)
//   - CPU power: estimated as utilization x configured TDP
// Missing readings are reported as "n/a" (available == false) and never
// break the build or the miner.

#include <string>

#include "btcminer/nvml_api.hpp"

namespace btcminer {

struct SensorSample {
    bool cpu_temp_ok = false;
    double cpu_temp_c = 0.0;
    bool gpu_temp_ok = false;
    double gpu_temp_c = 0.0;
    bool cpu_power_ok = false;
    double cpu_power_w = 0.0;   // estimated (usage x TDP)
    bool gpu_power_ok = false;
    double gpu_power_w = 0.0;   // measured by NVML
    bool cpu_usage_ok = false;
    double cpu_usage = 0.0;     // 0..1
    bool gpu_usage_ok = false;
    double gpu_usage = 0.0;     // 0..1
    std::string gpu_name;       // empty when no NVML device
};

class Sensors {
public:
    Sensors();

    // `cpu_tdp_w` scales the CPU power estimate. Callers should keep a
    // ~2 s interval between calls so CPU usage deltas are meaningful.
    SensorSample sample(double cpu_tdp_w);

private:
    NvmlApi nvml_;
    bool cpu_usage_primed_ = false;
    uint64_t prev_idle_ = 0;
    uint64_t prev_total_ = 0;
};

}  // namespace btcminer
