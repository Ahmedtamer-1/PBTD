#pragma once

#include "minimake/task.hpp"
#include <string>

namespace minimake {

enum class SchedulingPolicy {
    FIFO,          // Standard ready-queue FIFO order
    CriticalPath   // Bottom-level / longest-remaining-path-first priority queue
};

struct SchedulerConfig {
    int num_threads = 4;
    SchedulingPolicy policy = SchedulingPolicy::CriticalPath;
    bool dry_run = false;
    bool keep_going = false;
    bool verbose = false;
    bool capture_output = true;
};

class ParallelScheduler {
public:
    // Single-threaded topological baseline (no thread pool overhead)
    static ExecutionResult run_sequential(const TaskGraph& graph, const SchedulerConfig& config);

    // Multi-threaded DAG scheduler using std::thread, std::atomic in-degrees,
    // std::mutex, and std::condition_variable
    static ExecutionResult run_parallel(const TaskGraph& graph, const SchedulerConfig& config);

    // Returns the subgraph restricted to reaching a specific target (and all its transitive deps)
    static TaskGraph extract_target_subgraph(const TaskGraph& graph, const std::string& target_name);
};

} // namespace minimake
