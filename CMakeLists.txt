cmake_minimum_required(VERSION 3.16)
project(btcminer VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()

option(BTCMINER_BUILD_TESTS "Build unit tests" ON)

find_package(Threads REQUIRED)
find_package(OpenSSL REQUIRED)   # SHA-256 backend (libcrypto)

# ---------------------------------------------------------------------------
# Embed the OpenCL kernel as a raw string header (regenerated when the .cl
# changes, via CMAKE_CONFIGURE_DEPENDS).
# ---------------------------------------------------------------------------
set(BTCMINER_KERNEL_FILE "${CMAKE_CURRENT_SOURCE_DIR}/kernels/sha256d_nonce.cl")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${BTCMINER_KERNEL_FILE}")
file(READ "${BTCMINER_KERNEL_FILE}" BTCMINER_KERNEL_SOURCE)
set(BTCMINER_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(WRITE "${BTCMINER_GENERATED_DIR}/sha256_kernel.hpp"
     "inline constexpr const char kSha256dKernel[] = R\"CLC(\n${BTCMINER_KERNEL_SOURCE})CLC\";\n")

# ---------------------------------------------------------------------------
# Core library (everything except main)
# ---------------------------------------------------------------------------
add_library(btcminer_core
    src/logger.cpp
    src/config.cpp
    src/json.cpp
    src/hash.cpp
    src/job.cpp
    src/platform.cpp
    src/stats.cpp
    src/stratum_client.cpp
    src/opencl_api.cpp
    src/gpu_backend.cpp
    src/miner.cpp
    src/nvml_api.cpp
    src/sensors.cpp
    src/http_server.cpp
    src/http_client.cpp
    src/dashboard.cpp
)

target_include_directories(btcminer_core
    PUBLIC include
    PRIVATE "${BTCMINER_GENERATED_DIR}"
)
target_compile_definitions(btcminer_core PUBLIC
    BTCMINER_VERSION="${PROJECT_VERSION}"
)
target_link_libraries(btcminer_core
    PUBLIC Threads::Threads OpenSSL::Crypto OpenSSL::SSL
)

if(WIN32)
    # ws2_32: sockets; ole32/oleaut32/wbemuuid: WMI CPU temperature.
    target_link_libraries(btcminer_core PUBLIC ws2_32 ole32 oleaut32 wbemuuid)
else()
    target_link_libraries(btcminer_core PUBLIC ${CMAKE_DL_LIBS})  # dlopen
endif()

if(MSVC)
    target_compile_options(btcminer_core PRIVATE /W4 /permissive-)
else()
    target_compile_options(btcminer_core PRIVATE -Wall -Wextra)
endif()

# ---------------------------------------------------------------------------
# Executable
# ---------------------------------------------------------------------------
add_executable(btcminer src/main.cpp)
target_link_libraries(btcminer PRIVATE btcminer_core)

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
if(BTCMINER_BUILD_TESTS)
    enable_testing()
    add_executable(btcminer_tests tests/test_hash.cpp)
    target_link_libraries(btcminer_tests PRIVATE btcminer_core)
    add_test(NAME hash_tests COMMAND btcminer_tests)

    # GPU kernel correctness: scans with a max target and cross-checks the
    # first candidate against the CPU implementation. Skips when no OpenCL
    # device is present.
    add_executable(btcminer_gpu_tests tests/test_gpu.cpp)
    target_include_directories(btcminer_gpu_tests PRIVATE "${BTCMINER_GENERATED_DIR}")
    target_link_libraries(btcminer_gpu_tests PRIVATE btcminer_core)
    add_test(NAME gpu_tests COMMAND btcminer_gpu_tests)
endif()
