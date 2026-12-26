#include "btcminer/platform.hpp"

#include <chrono>
#include <cstdio>
#include <sstream>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <errno.h>
#include <sched.h>
#include <string.h>
#include <cstring>
#include <unistd.h>
#endif

namespace btcminer::platform {

uint64_t steady_now_ms() {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

unsigned hardware_threads() {
    // 1) C++ runtime — accurate and portable.
    const unsigned stl = std::thread::hardware_concurrency();
    if (stl > 0) return stl;

#ifdef _WIN32
    // 2) Windows: every processor group, then the current group.
    const DWORD total = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    if (total > 0) return static_cast<unsigned>(total);
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    if (info.dwNumberOfProcessors > 0) {
        return static_cast<unsigned>(info.dwNumberOfProcessors);
    }
#else
    // 2) POSIX: online CPUs (honours cpuset / affinity masks).
    const long online = sysconf(_SC_NPROCESSORS_ONLN);
    if (online > 0) return static_cast<unsigned>(online);
#endif

    return 1;
}

unsigned recommended_cpu_threads(bool gpu_enabled) {
    const unsigned cores = hardware_threads();
    unsigned reserved = 1;        // Stratum reader + main loop
    if (gpu_enabled) ++reserved;  // GPU worker (buffer staging, kernel build)

    const unsigned workers = (cores > reserved) ? (cores - reserved) : 0u;
    return workers > 0 ? workers : 1u;
}

#ifdef _WIN32

bool set_thread_affinity(std::size_t index) {
    const DWORD_PTR mask = static_cast<DWORD_PTR>(1) << (index % (sizeof(DWORD_PTR) * 8));
    return SetThreadAffinityMask(GetCurrentThread(), mask) != 0;
}

void set_thread_priority_high() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
}

std::string last_error() {
    const DWORD code = GetLastError();
    if (code == 0) return "no error";
    LPSTR buffer = nullptr;
    const DWORD len = FormatMessageA(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
            FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, code, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPSTR>(&buffer), 0, nullptr);
    std::string message = (len && buffer) ? std::string(buffer, len) : "error " + std::to_string(code);
    if (buffer) LocalFree(buffer);
    while (!message.empty() && (message.back() == '\r' || message.back() == '\n')) {
        message.pop_back();
    }
    return message;
}

std::string hostname() {
    char buffer[MAX_COMPUTERNAME_LENGTH + 1] = {0};
    DWORD size = sizeof(buffer);
    if (GetComputerNameA(buffer, &size) && size > 0) return buffer;
    return "rig";
}

#else  // POSIX

bool set_thread_affinity(std::size_t index) {
    cpu_set_t set;
    CPU_ZERO(&set);
    const long cpus = sysconf(_SC_NPROCESSORS_ONLN);
    if (cpus <= 0) return false;
    CPU_SET(static_cast<size_t>(index) % static_cast<size_t>(cpus), &set);
    return sched_setaffinity(0, sizeof(set), &set) == 0;
}

void set_thread_priority_high() {
    // Best effort: may require privileges, silently ignored otherwise.
    errno = 0;
    nice(-5);
    (void)errno;
}

std::string last_error() {
    return std::strerror(errno);
}

std::string hostname() {
    char buffer[256] = {0};
    if (gethostname(buffer, sizeof(buffer) - 1) == 0 && buffer[0] != '\0') {
        return buffer;
    }
    return "rig";
}

#endif

std::string format_hashrate(double hps) {
    char buffer[64];
    if (hps < 1000.0) {
        std::snprintf(buffer, sizeof(buffer), "%.0f H/s", hps);
    } else if (hps < 1000000.0) {
        std::snprintf(buffer, sizeof(buffer), "%.2f kH/s", hps / 1e3);
    } else if (hps < 1000000000.0) {
        std::snprintf(buffer, sizeof(buffer), "%.2f MH/s", hps / 1e6);
    } else if (hps < 1000000000000.0) {
        std::snprintf(buffer, sizeof(buffer), "%.2f GH/s", hps / 1e9);
    } else {
        std::snprintf(buffer, sizeof(buffer), "%.2f TH/s", hps / 1e12);
    }
    return buffer;
}

}  // namespace btcminer::platform
