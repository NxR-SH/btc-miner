#include "btcminer/sensors.hpp"

#include <cstdio>
#include <string>
#include <vector>

#include "btcminer/logger.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <combaseapi.h>
#include <oleauto.h>
#include <wbemidl.h>
#else
#include <dirent.h>
#include <fstream>
#include <sstream>
#endif

namespace btcminer {

namespace {

// --- CPU usage ------------------------------------------------------------------

#ifdef _WIN32
bool read_cpu_usage(bool* primed, uint64_t* prev_idle, uint64_t* prev_total,
                    double* out) {
    FILETIME idle, kernel, user;
    if (!GetSystemTimes(&idle, &kernel, &user)) return false;
    auto to_u64 = [](const FILETIME& f) -> uint64_t {
        return (static_cast<uint64_t>(f.dwHighDateTime) << 32) | f.dwLowDateTime;
    };
    const uint64_t idle_t = to_u64(idle);
    const uint64_t total = to_u64(kernel) + to_u64(user);
    if (!*primed) {
        *primed = true;
        *prev_idle = idle_t;
        *prev_total = total;
        return false;  // first call only seeds the counters
    }
    const uint64_t dt = total - *prev_total;
    const uint64_t di = idle_t - *prev_idle;
    *prev_idle = idle_t;
    *prev_total = total;
    if (dt == 0) return false;
    double usage = 1.0 - static_cast<double>(di) / static_cast<double>(dt);
    if (usage < 0.0) usage = 0.0;
    if (usage > 1.0) usage = 1.0;
    *out = usage;
    return true;
}
#else
bool read_cpu_usage(bool* primed, uint64_t* prev_idle, uint64_t* prev_total,
                    double* out) {
    std::ifstream in("/proc/stat");
    if (!in) return false;
    std::string line;
    if (!std::getline(in, line) || line.rfind("cpu ", 0) != 0) return false;
    std::istringstream iss(line.substr(4));
    uint64_t user = 0, nice = 0, system = 0, idle = 0, iowait = 0, irq = 0,
             softirq = 0, steal = 0;
    iss >> user >> nice >> system >> idle >> iowait >> irq >> softirq >> steal;
    const uint64_t idle_t = idle + iowait;
    const uint64_t total = user + nice + system + idle + iowait + irq + softirq + steal;
    if (!*primed) {
        *primed = true;
        *prev_idle = idle_t;
        *prev_total = total;
        return false;
    }
    const uint64_t dt = total - *prev_total;
    const uint64_t di = idle_t - *prev_idle;
    *prev_idle = idle_t;
    *prev_total = total;
    if (dt == 0) return false;
    double usage = 1.0 - static_cast<double>(di) / static_cast<double>(dt);
    if (usage < 0.0) usage = 0.0;
    if (usage > 1.0) usage = 1.0;
    *out = usage;
    return true;
}
#endif

// --- CPU temperature --------------------------------------------------------------

#ifdef _WIN32
// WMI: MSAcpi_ThermalZoneTemperature returns tenths of Kelvin.
// Needs admin rights on some machines; failure just means "n/a".
bool read_cpu_temp(double* out) {
    // RPC_E_CHANGEDMODE (0x80010106): COM already initialized in another
    // apartment mode — not fatal, continue in that mode.
    constexpr HRESULT kChangedMode = static_cast<HRESULT>(0x80010106L);
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool uninit = SUCCEEDED(hr);
    if (hr != kChangedMode && FAILED(hr)) {
        return false;
    }

    bool ok = false;
    IWbemLocator* locator = nullptr;
    hr = CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER,
                          IID_IWbemLocator,
                          reinterpret_cast<void**>(&locator));
    if (SUCCEEDED(hr)) {
        IWbemServices* services = nullptr;
        BSTR ns = SysAllocString(L"ROOT\\CIMV2");
        hr = locator->ConnectServer(ns, nullptr, nullptr, nullptr, 0, nullptr,
                                    nullptr, &services);
        SysFreeString(ns);
        if (SUCCEEDED(hr)) {
            CoSetProxyBlanket(services, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE,
                              nullptr, RPC_C_AUTHN_LEVEL_CALL,
                              RPC_C_IMP_LEVEL_IMPERSONATE, nullptr,
                              EOAC_NONE);
            BSTR wql = SysAllocString(L"WQL");
            BSTR query = SysAllocString(
                L"SELECT CurrentTemperature FROM MSAcpi_ThermalZoneTemperature");
            IEnumWbemClassObject* enumerator = nullptr;
            hr = services->ExecQuery(
                wql, query,
                WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr,
                &enumerator);
            SysFreeString(wql);
            SysFreeString(query);
            if (SUCCEEDED(hr)) {
                IWbemClassObject* object = nullptr;
                ULONG returned = 0;
                if (enumerator->Next(WBEM_INFINITE, 1, &object, &returned) ==
                        S_OK &&
                    returned > 0) {
                    VARIANT value;
                    VariantInit(&value);
                    VARIANT converted;
                    VariantInit(&converted);
                    if (SUCCEEDED(object->Get(L"CurrentTemperature", 0, &value,
                                              nullptr, nullptr)) &&
                        SUCCEEDED(VariantChangeType(&converted, &value, 0,
                                                    VT_R8))) {
                        *out = converted.dblVal / 10.0 - 273.15;
                        ok = (*out > -100.0 && *out < 150.0);
                    }
                    VariantClear(&value);
                    VariantClear(&converted);
                    object->Release();
                }
                enumerator->Release();
            }
            services->Release();
        }
        locator->Release();
    }
    if (uninit) CoUninitialize();
    return ok;
}
#else
// Linux: first valid reading among thermal zones and hwmon chips.
bool read_cpu_temp(double* out) {
    std::vector<std::string> candidates;
    auto collect = [&candidates](const std::string& dir, const std::string& suffix) {
        DIR* d = opendir(dir.c_str());
        if (!d) return;
        while (dirent* e = readdir(d)) {
            const std::string name = e->d_name;
            if (name.rfind("thermal_zone", 0) == 0 ||
                name.rfind("hwmon", 0) == 0) {
                candidates.push_back(dir + "/" + name + "/" + suffix);
            }
        }
        closedir(d);
    };
    collect("/sys/class/thermal", "temp");       // thermal_zoneN/temp
    // hwmon files are named temp1_input, temp2_input, ...
    DIR* hwmon = opendir("/sys/class/hwmon");
    if (hwmon) {
        while (dirent* e = readdir(hwmon)) {
            const std::string name = e->d_name;
            if (name.rfind("hwmon", 0) != 0) continue;
            const std::string base = "/sys/class/hwmon/" + name + "/";
            for (int i = 1; i <= 4; ++i) {
                candidates.push_back(base + "temp" + std::to_string(i) +
                                     "_input");
            }
        }
        closedir(hwmon);
    }

    for (const auto& path : candidates) {
        std::ifstream in(path);
        if (!in) continue;
        double milli = 0;
        in >> milli;
        if (!in || milli == 0) continue;
        const double c = milli / 1000.0;
        if (c > -100.0 && c < 150.0) {
            *out = c;
            return true;
        }
    }
    return false;
}
#endif

}  // namespace

Sensors::Sensors() {
    if (nvml_.load()) {
        // Loaded: per-device names are available from now on.
    } else {
        LOG_DEBUG << "sensors: " << nvml_.last_error()
                  << " (GPU readings will be n/a)";
    }
}

SensorSample Sensors::sample(double cpu_tdp_w) {
    SensorSample s;

    double usage = 0.0;
    if (read_cpu_usage(&cpu_usage_primed_, &prev_idle_, &prev_total_, &usage)) {
        s.cpu_usage_ok = true;
        s.cpu_usage = usage;
    }
    if (s.cpu_usage_ok && cpu_tdp_w > 0.0) {
        s.cpu_power_ok = true;
        s.cpu_power_w = s.cpu_usage * cpu_tdp_w;
    }

    double temp = 0.0;
    if (read_cpu_temp(&temp)) {
        s.cpu_temp_ok = true;
        s.cpu_temp_c = temp;
    }

    if (nvml_.available() && nvml_.device_count() > 0) {
        nvml_.device_name(0, &s.gpu_name);
        double v = 0.0;
        if (nvml_.gpu_temp_c(0, &v)) {
            s.gpu_temp_ok = true;
            s.gpu_temp_c = v;
        }
        if (nvml_.gpu_power_w(0, &v)) {
            s.gpu_power_ok = true;
            s.gpu_power_w = v;
        }
        if (nvml_.gpu_usage_percent(0, &v)) {
            s.gpu_usage_ok = true;
            s.gpu_usage = v / 100.0;
        }
    }
    return s;
}

}  // namespace btcminer
