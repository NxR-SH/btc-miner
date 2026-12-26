#include "btcminer/nvml_api.hpp"

#include <cstdint>

#include "btcminer/logger.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace btcminer {

namespace {
constexpr int kNvmlSuccess = 0;

void* load_library(const char* name) {
#ifdef _WIN32
    return reinterpret_cast<void*>(::LoadLibraryA(name));
#else
    return ::dlopen(name, RTLD_NOW | RTLD_LOCAL);
#endif
}

void* symbol(void* lib, const char* name) {
#ifdef _WIN32
    return reinterpret_cast<void*>(
        ::GetProcAddress(reinterpret_cast<HMODULE>(lib), name));
#else
    return ::dlsym(lib, name);
#endif
}

void close_library(void* lib) {
#ifdef _WIN32
    if (lib) ::FreeLibrary(reinterpret_cast<HMODULE>(lib));
#else
    if (lib) ::dlclose(lib);
#endif
}
}  // namespace

NvmlApi::~NvmlApi() {
    if (loaded_) {
        if (fn_shutdown_) fn_shutdown_();
        close_library(lib_);
    }
}

bool NvmlApi::load() {
    if (loaded_) return true;

#ifdef _WIN32
    static const char* kNames[] = {"nvml.dll"};
#else
    static const char* kNames[] = {"libnvidia-ml.so.1", "libnvidia-ml.so"};
#endif
    for (const char* name : kNames) {
        lib_ = load_library(name);
        if (lib_) break;
    }
    if (!lib_) {
        last_error_ = "NVML library not found (no NVIDIA driver?)";
        return false;
    }

    fn_init_ = reinterpret_cast<int (*)()>(symbol(lib_, "nvmlInit_v2"));
    if (!fn_init_) fn_init_ = reinterpret_cast<int (*)()>(symbol(lib_, "nvmlInit"));
    fn_shutdown_ =
        reinterpret_cast<int (*)()>(symbol(lib_, "nvmlShutdown"));
    fn_count_ = reinterpret_cast<int (*)(unsigned*)>(
        symbol(lib_, "nvmlDeviceGetCount_v2"));
    fn_handle_by_index_ = reinterpret_cast<int (*)(unsigned, void**)>(
        symbol(lib_, "nvmlDeviceGetHandleByIndex_v2"));
    fn_name_ = reinterpret_cast<int (*)(void*, char*, unsigned)>(
        symbol(lib_, "nvmlDeviceGetName"));
    fn_temp_ = reinterpret_cast<int (*)(void*, unsigned, unsigned*)>(
        symbol(lib_, "nvmlDeviceGetTemperature"));
    fn_power_ = reinterpret_cast<int (*)(void*, unsigned*)>(
        symbol(lib_, "nvmlDeviceGetPowerUsage"));
    fn_util_ = reinterpret_cast<int (*)(void*, unsigned*, unsigned*)>(
        symbol(lib_, "nvmlDeviceGetUtilizationRates"));

    if (!fn_init_ || !fn_count_ || !fn_handle_by_index_) {
        last_error_ = "NVML symbols missing";
        close_library(lib_);
        lib_ = nullptr;
        return false;
    }

    if (fn_init_() != kNvmlSuccess) {
        last_error_ = "nvmlInit failed";
        close_library(lib_);
        lib_ = nullptr;
        return false;
    }
    loaded_ = true;

    unsigned count = 0;
    if (fn_count_(&count) != kNvmlSuccess) count = 0;
    for (unsigned i = 0; i < count; ++i) {
        void* handle = nullptr;
        if (fn_handle_by_index_(i, &handle) == kNvmlSuccess && handle) {
            handles_.push_back(handle);
        }
    }
    if (handles_.empty()) {
        last_error_ = "no NVML device";
        return false;
    }

    std::string names;
    for (size_t i = 0; i < handles_.size(); ++i) {
        std::string name;
        if (device_name(static_cast<unsigned>(i), &name)) {
            if (!names.empty()) names += ", ";
            names += name;
        }
    }
    LOG_INFO << "NVML ready: " << handles_.size() << " device(s): " << names;
    return true;
}

bool NvmlApi::device_name(unsigned index, std::string* out) const {
    if (!loaded_ || !fn_name_ || index >= handles_.size()) return false;
    char buf[96] = {0};
    if (fn_name_(handles_[index], buf, sizeof(buf)) != kNvmlSuccess) return false;
    if (out) *out = buf;
    return true;
}

bool NvmlApi::gpu_temp_c(unsigned index, double* out) const {
    if (!loaded_ || !fn_temp_ || index >= handles_.size()) return false;
    unsigned degrees = 0;
    if (fn_temp_(handles_[index], 0 /* NVML_TEMPERATURE_SENSOR_GPU */,
                 &degrees) != kNvmlSuccess) {
        return false;
    }
    // nvmlDeviceGetTemperature returns whole degrees Celsius.
    if (out) *out = static_cast<double>(degrees);
    return true;
}

bool NvmlApi::gpu_power_w(unsigned index, double* out) const {
    if (!loaded_ || !fn_power_ || index >= handles_.size()) return false;
    unsigned milli_w = 0;
    if (fn_power_(handles_[index], &milli_w) != kNvmlSuccess) return false;
    if (out) *out = static_cast<double>(milli_w) / 1000.0;
    return true;
}

bool NvmlApi::gpu_usage_percent(unsigned index, double* out) const {
    if (!loaded_ || !fn_util_ || index >= handles_.size()) return false;
    unsigned gpu = 0;
    unsigned mem = 0;
    if (fn_util_(handles_[index], &gpu, &mem) != kNvmlSuccess) return false;
    if (out) *out = static_cast<double>(gpu);
    return true;
}

}  // namespace btcminer
