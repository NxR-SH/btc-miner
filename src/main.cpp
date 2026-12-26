// btcminer — Stratum V1 mining client skeleton.
//
// Wiring only: config → stratum → job manager → worker threads → submit.

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <mutex>
#include <thread>

#include "btcminer/config.hpp"
#include "btcminer/dashboard.hpp"
#include "btcminer/gpu_backend.hpp"
#include "btcminer/http_client.hpp"
#include "btcminer/json.hpp"
#include "btcminer/logger.hpp"
#include "btcminer/miner.hpp"
#include "btcminer/platform.hpp"
#include "btcminer/sensors.hpp"
#include "btcminer/stats.hpp"
#include "btcminer/stratum_client.hpp"
#include "btcminer/version.hpp"

namespace {
std::atomic<bool> g_shutdown{false};

void on_signal(int) { g_shutdown.store(true); }
}  // namespace

int main(int argc, char** argv) {
    using namespace btcminer;

    Config config;
    std::string error;
    if (!config.parse_args(argc, argv, &error)) {
        std::cerr << error << std::endl;
        return (error.rfind("usage:", 0) == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
    }

    if (config.log_level == "debug") Logger::instance().set_level(LogLevel::Debug);
    else if (config.log_level == "warn") Logger::instance().set_level(LogLevel::Warn);
    else if (config.log_level == "error") Logger::instance().set_level(LogLevel::Error);
    else Logger::instance().set_level(LogLevel::Info);

    LOG_INFO << BTCMINER_NAME " " BTCMINER_VERSION " starting "
             << "(threads=" << config.threads
             << (config.threads_auto ? " auto" : "") << ", pool="
             << config.pool_host << ":" << config.pool_port << ")";

    if (config.pool_user.empty()) {
        LOG_WARN << "no pool user configured — set pool_user in the config file "
                    "or pass --user";
    }

    std::signal(SIGINT, on_signal);
#ifdef SIGTERM
    std::signal(SIGTERM, on_signal);
#endif

    JobManager jobs;
    jobs.set_target_from_difficulty(1.0);  // placeholder until set_difficulty
    Stats stats;

    // --- GPU backend (optional, degrades silently to CPU-only) ---------------
    GpuBackend gpu;
    GpuBackend* gpu_ptr = nullptr;
    if (config.use_gpu) {
        std::string gpu_error;
        if (gpu.init(&gpu_error)) {
            gpu_ptr = &gpu;
        } else {
            LOG_WARN << "GPU disabled: " << gpu_error << " (CPU only)";
        }
    }

    if (config.threads_auto) {
        LOG_INFO << "thread auto-detection: " << platform::hardware_threads()
                 << " logical core(s) -> " << config.threads
                 << " CPU worker(s) (" << (gpu_ptr ? 1 : 0)
                 << " GPU worker + 1 network thread reserved)";
    }

    StratumClient stratum(config);
    stratum.on_job([&jobs](const Job& job) {
        jobs.set_job(std::make_shared<Job>(job));
    });
    stratum.on_difficulty([&jobs](double diff) {
        jobs.set_target_from_difficulty(diff);
    });
    stratum.on_extranonce([&jobs](const std::string& en1, unsigned en2_size) {
        jobs.set_extranonce(en1, en2_size);
    });
    stratum.on_version_mask([&jobs](uint32_t mask) {
        jobs.set_version_mask(mask);
    });
    stratum.on_submit_result([&stats](const Share&, bool accepted) {
        if (accepted) {
            stats.add_accepted();
        } else {
            stats.add_rejected();
        }
    });

    Miner miner(jobs, config.threads, stats,
                [&stratum](const Share& share) { stratum.submit(share); }, gpu_ptr,
                config.gpu_batch);

    // --- Dashboard / telemetry ----------------------------------------------
    // One machine runs --dashboard [PORT]; every machine (host included)
    // pushes a MachineReport every 3 s and applies the command returned in
    // the response (pause / resume / stop / restart).
    Sensors sensors;
    const auto started_at = std::chrono::steady_clock::now();
    const std::string machine_id =
        config.machine_id.empty() ? platform::hostname() : config.machine_id;

    std::unique_ptr<Dashboard> dashboard;
    if (config.dashboard_port > 0) {
        dashboard = std::make_unique<Dashboard>(config.pool_user);
        std::string dash_error;
        if (!dashboard->start(static_cast<uint16_t>(config.dashboard_port),
                              &dash_error)) {
            LOG_ERROR << "dashboard disabled: " << dash_error;
            dashboard.reset();
        } else {
            LOG_INFO << "dashboard for machine '" << machine_id
                     << "' (address " << (config.pool_user.empty() ? "n/a" : config.pool_user)
                     << ")";
        }
    }

    // Sensors hold non-thread-safe usage counters: serialize sampling.
    std::mutex sensors_mtx;
    auto build_report = [&]() -> MachineReport {
        SensorSample sample;
        {
            std::lock_guard<std::mutex> lock(sensors_mtx);
            sample = sensors.sample(config.cpu_tdp_w);
        }
        MachineReport report;
        report.id = machine_id;
        report.address = config.pool_user;
        report.status = miner.status();
        report.gpu_name = sample.gpu_name;
        report.hashrate = stats.hashrate();
        report.cpu_hashrate = stats.cpu_hashrate();
        report.gpu_hashrate = stats.gpu_hashrate();
        report.cpu_temp_ok = sample.cpu_temp_ok;
        report.cpu_temp_c = sample.cpu_temp_c;
        report.gpu_temp_ok = sample.gpu_temp_ok;
        report.gpu_temp_c = sample.gpu_temp_c;
        report.cpu_power_ok = sample.cpu_power_ok;
        report.cpu_power_w = sample.cpu_power_w;
        report.gpu_power_ok = sample.gpu_power_ok;
        report.gpu_power_w = sample.gpu_power_w;
        report.cpu_usage_ok = sample.cpu_usage_ok;
        report.cpu_usage = sample.cpu_usage;
        report.gpu_usage_ok = sample.gpu_usage_ok;
        report.gpu_usage = sample.gpu_usage;
        report.threads = static_cast<unsigned>(config.threads);
        report.total_hashes = stats.total_hashes();
        report.accepted = stats.accepted();
        report.rejected = stats.rejected();
        report.uptime_s = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::steady_clock::now() - started_at)
                .count());
        return report;
    };

    auto apply_command = [&miner](const std::string& command) {
        if (command.empty()) return;
        LOG_INFO << "dashboard command received: " << command;
        if (command == "pause") {
            miner.set_paused(true);
        } else if (command == "resume") {
            miner.set_paused(false);
        } else if (command == "stop") {
            miner.stop();
        } else if (command == "restart") {
            miner.restart();
        } else {
            LOG_WARN << "unknown dashboard command: " << command;
        }
    };

    if (!stratum.connect_and_subscribe()) {
        // Not fatal: the main loop keeps calling maintenance(), which
        // reconnects with exponential backoff until the pool is reachable.
        LOG_WARN << "pool unreachable at startup — will retry automatically";
    }
    miner.start();

    // Local pusher: feeds the hosted dashboard (and applies commands the UI
    // queued for this machine).
    std::thread telemetry_thread;
    if (dashboard) {
        telemetry_thread = std::thread([&] {
            while (!g_shutdown) {
                apply_command(dashboard->report(build_report()));
                for (int i = 0; i < 30 && !g_shutdown; ++i) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                }
            }
        });
    }

    // Remote reporter: pushes to another machine's --dashboard endpoint.
    std::thread reporter_thread;
    if (!config.report_to.empty()) {
        reporter_thread = std::thread([&] {
            std::string endpoint = config.report_to;
            while (!endpoint.empty() && endpoint.back() == '/') endpoint.pop_back();
            endpoint += "/api/report";
            LOG_INFO << "reporting telemetry to " << endpoint << " as "
                     << machine_id;
            int failures = 0;
            while (!g_shutdown) {
                std::string body, err;
                if (http_post_json(endpoint, to_json(build_report()), &body, &err)) {
                    failures = 0;
                    bool ok = false;
                    json::Value reply = json::parse(body, &ok);
                    if (ok && reply.is_object() && !reply["command"].is_null()) {
                        apply_command(reply["command"].as_string());
                    }
                } else if (++failures <= 3 || failures % 20 == 0) {
                    // First few failures logged immediately, then 1 in 20.
                    LOG_WARN << "telemetry push failed: " << err;
                }
                for (int i = 0; i < 30 && !g_shutdown; ++i) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                }
            }
        });
    }

    // Main loop: 1 s tick driving reconnection + share watchdogs, periodic
    // hashrate report every 5 s until Ctrl+C.
    int tick = 0;
    while (!g_shutdown) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        stratum.maintenance();
        if (++tick % 5 != 0) continue;
        double hr = stats.hashrate_interval();
        if (hr > 0.0) {
            std::string detail = "cpu=" + platform::format_hashrate(stats.cpu_hashrate());
            if (stats.gpu_hashes() > 0) {
                detail += ", gpu=" + platform::format_hashrate(stats.gpu_hashrate());
            }
            LOG_INFO << "hashrate=" << platform::format_hashrate(hr) << " (" << detail
                     << ", total=" << stats.total_hashes()
                     << ", accepted=" << stats.accepted()
                     << ", rejected=" << stats.rejected() << ")";
        }
    }

    if (telemetry_thread.joinable()) telemetry_thread.join();
    if (reporter_thread.joinable()) reporter_thread.join();
    if (dashboard) dashboard->stop();
    miner.stop();
    stratum.disconnect();
    gpu.shutdown();
    LOG_INFO << "bye";
    return EXIT_SUCCESS;
}
