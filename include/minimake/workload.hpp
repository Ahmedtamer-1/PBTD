#pragma once

#include "minimake/task.hpp"
#include <cstdint>
#include <string>

namespace minimake {

struct WorkloadResult {
    int exit_code = 0;
    std::string output;
};

class WorkloadExecutor {
public:
    // Calibrates the deterministic CPU compute kernel once on the current machine
    // so that run_cpu_work(ms) takes approximately `ms` milliseconds on a single core.
    static void calibrate_cpu_kernel();
    static double iterations_per_ms();

    // Runs deterministic CPU-bound computation (hash + trig/arithmetic mix) for ~duration_ms
    static uint64_t run_cpu_work(double duration_ms, uint64_t seed = 0x9e3779b97f4a7c15ULL);

    // Executes a task (Command, CpuWork, or Sleep)
    static WorkloadResult execute(const Task& task, bool dry_run = false, bool capture_output = true);
};

} // namespace minimake
