#pragma once

// Minimal NVML wrapper for GPU temperature / power / utilization.
// The library (nvml.dll / libnvidia-ml.so.1, shipped with the NVIDIA
// driver) is loaded dynamically at runtime — no NVML SDK required, and the
// program runs fine on machines without an NVIDIA GPU (available() == false).

#include <string>
#include <vector>

namespace btcminer {

class NvmlApi {
public:
    NvmlApi() = default;
    ~NvmlApi();

    NvmlApi(const NvmlApi&) = delete;
    NvmlApi& operator=(const NvmlApi&) = delete;

    // Loads the library and initializes NVML. Idempotent; false when the
    // library or a GPU is missing (not an error — readings become "n/a").
    bool load();
    bool available() const { return loaded_; }
    unsigned device_count() const { return static_cast<unsigned>(handles_.size()); }

    // All getters return false (and leave `out` untouched) when unavailable.
    bool device_name(unsigned index, std::string* out) const;
    bool gpu_temp_c(unsigned index, double* out) const;
    bool gpu_power_w(unsigned index, double* out) const;   // watts
    bool gpu_usage_percent(unsigned index, double* out) const;  // SM util 0..100

    const std::string& last_error() const { return last_error_; }

private:
    void* lib_ = nullptr;
    bool loaded_ = false;
    std::string last_error_;
    std::vector<void*> handles_;   // nvmlDevice_t (opaque)

    // Resolved function pointers (all optional except the init path).
    int (*fn_init_)() = nullptr;
    int (*fn_shutdown_)() = nullptr;
    int (*fn_count_)(unsigned*) = nullptr;
    int (*fn_handle_by_index_)(unsigned, void**) = nullptr;
    int (*fn_name_)(void*, char*, unsigned) = nullptr;
    int (*fn_temp_)(void*, unsigned, unsigned*) = nullptr;        // sensor 0 = GPU
    int (*fn_power_)(void*, unsigned*) = nullptr;                 // milliwatts
    int (*fn_util_)(void*, unsigned*, unsigned*) = nullptr;       // {gpu, mem}
};

}  // namespace btcminer
