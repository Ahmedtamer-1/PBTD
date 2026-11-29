#include "minimake/workload.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <sstream>
#include <thread>

#ifndef _WIN32
#include <sys/wait.h>
#endif

namespace minimake {

namespace {

std::once_flag g_calibrate_flag;
double g_iters_per_ms = 250000.0;
std::atomic<uint64_t> g_compute_sink{0};

inline uint64_t compute_kernel_iters(uint64_t iterations, uint64_t seed) {
    uint64_t x = seed ^ 0x517cc1b727220a95ULL;
    uint64_t y = seed + 0x9e3779b97f4a7c15ULL;
    for (uint64_t i = 0; i < iterations; ++i) {
        // Branchless integer mixing + rotation (cannot be folded to constant time)
        x ^= x >> 12;
        x ^= x << 25;
        x ^= x >> 27;
        x *= 0x2545F4914F6CDD1DULL;
        y += x ^ (i * 0x9E3779B97F4A7C15ULL);
        y = (y << 13) | (y >> 51);
    }
    return x ^ y;
}

WorkloadResult run_shell_command(const std::string& command, bool capture_output) {
    WorkloadResult res;
    if (command.empty()) {
        res.exit_code = 0;
        return res;
    }

    if (!capture_output) {
        int raw_code = std::system(command.c_str());
#ifdef _WIN32
        res.exit_code = raw_code;
#else
        if (WIFEXITED(raw_code)) res.exit_code = WEXITSTATUS(raw_code);
        else res.exit_code = raw_code;
#endif
        return res;
    }

#ifdef _WIN32
    std::string wrapped = "(" + command + ") 2>&1";
    FILE* pipe = _popen(wrapped.c_str(), "r");
#else
    std::string wrapped = "{ " + command + "; } 2>&1";
    FILE* pipe = popen(wrapped.c_str(), "r");
#endif

    if (!pipe) {
        res.exit_code = -1;
        res.output = "Failed to spawn shell process for command: " + command;
        return res;
    }

    char buffer[512];
    std::ostringstream oss;
    while (std::fgets(buffer, sizeof(buffer), pipe) != nullptr) {
        oss << buffer;
    }
    res.output = oss.str();

#ifdef _WIN32
    res.exit_code = _pclose(pipe);
#else
    int status = pclose(pipe);
    if (WIFEXITED(status)) res.exit_code = WEXITSTATUS(status);
    else res.exit_code = status;
#endif

    return res;
}

} // namespace

void WorkloadExecutor::calibrate_cpu_kernel() {
    std::call_once(g_calibrate_flag, []() {
        // Warmup
        uint64_t sink = compute_kernel_iters(500000, 1);

        // Measure until we accumulate at least 25ms for accurate calibration
        uint64_t test_iters = 2000000;
        double elapsed_ms = 0.0;
        while (elapsed_ms < 25.0) {
            auto t0 = std::chrono::steady_clock::now();
            sink ^= compute_kernel_iters(test_iters, sink + 7);
            auto t1 = std::chrono::steady_clock::now();
            elapsed_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
            if (elapsed_ms < 25.0) {
                test_iters *= 2;
            }
        }
        g_iters_per_ms = static_cast<double>(test_iters) / elapsed_ms;
        g_compute_sink.store(sink, std::memory_order_relaxed);
    });
}

double WorkloadExecutor::iterations_per_ms() {
    calibrate_cpu_kernel();
    return g_iters_per_ms;
}

uint64_t WorkloadExecutor::run_cpu_work(double duration_ms, uint64_t seed) {
    if (duration_ms <= 0.0) return 0;
    calibrate_cpu_kernel();
    uint64_t iters = static_cast<uint64_t>(duration_ms * g_iters_per_ms);
    if (iters < 1000) iters = 1000;
    uint64_t val = compute_kernel_iters(iters, seed);
    g_compute_sink.store(val, std::memory_order_relaxed);
    return val;
}

WorkloadResult WorkloadExecutor::execute(const Task& task, bool dry_run, bool capture_output) {
    WorkloadResult res;
    if (dry_run) {
        res.exit_code = 0;
        res.output = "[DRY-RUN] " + (task.command.empty()
                                         ? (workload_type_to_string(task.workload_type) + " " +
                                            std::to_string(task.workload_ms) + "ms")
                                         : task.command);
        return res;
    }

    switch (task.workload_type) {
        case WorkloadType::Command: {
            res = run_shell_command(task.command, capture_output);
            break;
        }
        case WorkloadType::CpuWork: {
            uint64_t seed = 0x9e3779b97f4a7c15ULL;
            for (char c : task.name) seed = seed * 131ULL + static_cast<unsigned char>(c);
            run_cpu_work(task.workload_ms, seed);
            res.exit_code = 0;
            break;
        }
        case WorkloadType::Sleep: {
            if (task.workload_ms > 0.0) {
                auto dur = std::chrono::duration<double, std::milli>(task.workload_ms);
                std::this_thread::sleep_for(dur);
            }
            res.exit_code = 0;
            break;
        }
    }

    return res;
}

} // namespace minimake
