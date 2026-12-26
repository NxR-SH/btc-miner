#pragma once

// Portability helpers: Windows (MSVC/MinGW) and Linux (GCC/Clang).
// Everything here has a single implementation per platform, chosen with the
// usual preprocessor switches — no third-party dependency.

#include <cstddef>
#include <cstdint>
#include <string>

namespace btcminer::platform {

// Monotonic milliseconds (std::chrono::steady_clock based).
uint64_t steady_now_ms();

// Pins the calling thread to logical CPU `index` (wraps around core count).
// Returns true on success. No-op returning false on platforms without support.
bool set_thread_affinity(std::size_t index);

// Raises the calling thread priority one notch (best effort, never fails hard).
void set_thread_priority_high();

// Number of logical processors on this machine. Never returns 0: falls back
// to the OS API when the C++ runtime cannot tell, and to 1 as a last resort.
unsigned hardware_threads();

// Default CPU worker count for automatic multithreading: every logical
// processor, minus one core reserved for the Stratum reader / main loop and
// minus one more for the GPU worker when the GPU backend is enabled (so the
// total thread count never exceeds the core count). Never below 1.
unsigned recommended_cpu_threads(bool gpu_enabled);

// Human readable formatting of a hashrate: 950 H/s, 12.4 kH/s, 1.35 MH/s...
std::string format_hashrate(double hps);

// Returns the last OS error message (GetLastError / errno).
std::string last_error();

// Machine hostname (default dashboard machine-id). Never empty: falls back
// to "rig" when the OS call fails.
std::string hostname();

}  // namespace btcminer::platform
