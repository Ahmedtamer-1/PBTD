#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace minimake {

enum class WorkloadType {
    Command,  // Execute an external shell command
    CpuWork,  // Execute deterministic calibrated CPU-bound computation
    Sleep     // Sleep for simulated I/O or timing tests
};

enum class TaskStatus {
    Pending,
    Completed,
    Failed,
    Skipped
};

struct Task {
    std::string name;
    std::string description;
    std::vector<std::string> dependencies;
    std::string command;
    WorkloadType workload_type = WorkloadType::Command;
    double workload_ms = 0.0;     // Duration for CpuWork/Sleep or estimated duration for scheduling
    double estimated_ms = 0.0;    // Optional hint for Critical-Path priority scheduling
};

struct TaskGraph {
    std::string project_name = "Untitled Build";
    std::vector<Task> tasks;
    std::unordered_map<std::string, size_t> name_to_index;

    // Adjacency lists built from dependencies:
    // dependents[u] = list of tasks v that depend on u (edge u -> v)
    std::vector<std::vector<size_t>> dependents;
    // prerequisites[v] = list of tasks u that v depends on
    std::vector<std::vector<size_t>> prerequisites;

    size_t add_task(Task task);
    void build_edges();
    size_t size() const { return tasks.size(); }
    bool empty() const { return tasks.empty(); }
};

struct TaskExecutionRecord {
    size_t task_index = 0;
    std::string task_name;
    int worker_id = 0;           // 0 for sequential, 0..(p-1) for parallel workers
    double start_ms = 0.0;       // Relative to scheduler start
    double end_ms = 0.0;         // Relative to scheduler start
    double duration_ms = 0.0;    // end_ms - start_ms
    int exit_code = 0;
    TaskStatus status = TaskStatus::Pending;
    std::string output;
};

struct ExecutionResult {
    bool success = true;
    int threads_used = 1;
    std::string policy_name = "sequential";
    double total_wall_ms = 0.0;      // Makespan T_p
    double total_task_work_ms = 0.0; // Sum of all executed task durations (sum T_i)
    size_t completed_count = 0;
    size_t failed_count = 0;
    size_t skipped_count = 0;
    std::vector<TaskExecutionRecord> records; // Indexed by task_index
    std::string error_message;
};

inline std::string workload_type_to_string(WorkloadType type) {
    switch (type) {
        case WorkloadType::Command: return "command";
        case WorkloadType::CpuWork: return "cpu";
        case WorkloadType::Sleep:   return "sleep";
    }
    return "command";
}

inline std::string task_status_to_string(TaskStatus status) {
    switch (status) {
        case TaskStatus::Pending:   return "PENDING";
        case TaskStatus::Completed: return "OK";
        case TaskStatus::Failed:    return "FAILED";
        case TaskStatus::Skipped:   return "SKIPPED";
    }
    return "UNKNOWN";
}

} // namespace minimake
