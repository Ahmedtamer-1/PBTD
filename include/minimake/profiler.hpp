#pragma once

#include "minimake/task.hpp"
#include <ostream>
#include <string>
#include <vector>

namespace minimake {

struct CriticalPathInfo {
    double length_ms = 0.0;                  // Critical path length T_infinity (span)
    std::vector<size_t> task_indices;        // Ordered from source to sink
    std::vector<std::string> task_names;
};

struct WorkerStats {
    int worker_id = 0;
    size_t tasks_executed = 0;
    double busy_ms = 0.0;
    double utilization_pct = 0.0;
};

struct PerformanceSummary {
    int threads = 1;
    double wall_time_ms = 0.0;               // T_p
    double total_work_ms = 0.0;              // T_1 = sum(T_i)
    double baseline_seq_ms = 0.0;            // Measured sequential baseline (if provided, else total_work_ms)
    double critical_path_ms = 0.0;           // T_infinity
    double theoretical_max_speedup = 1.0;    // S_max = T_1 / T_infinity
    double speedup_vs_work = 1.0;            // T_1 / T_p
    double speedup_vs_seq = 1.0;             // T_seq / T_p
    double efficiency = 1.0;                 // E_p = S_p / p
    double avg_parallelism = 1.0;            // T_1 / T_p
    CriticalPathInfo critical_path;
    std::vector<WorkerStats> worker_stats;
};

class ExecutionProfiler {
public:
    // Computes actual critical path using measured execution durations
    static CriticalPathInfo compute_critical_path(const TaskGraph& graph, const ExecutionResult& result);

    // Computes theoretical critical path using declared workload_ms / estimated_ms
    static CriticalPathInfo compute_static_critical_path(const TaskGraph& graph);

    // Computes full speedup, efficiency, critical path, and worker load-balance metrics
    static PerformanceSummary analyze(const TaskGraph& graph,
                                      const ExecutionResult& result,
                                      double measured_seq_ms = -1.0);

    // Pretty-prints structured execution report to stream
    static void print_summary(const TaskGraph& graph,
                              const ExecutionResult& result,
                              const PerformanceSummary& summary,
                              std::ostream& out,
                              bool show_task_table = true,
                              bool show_gantt = true);

    // Renders an ASCII Gantt chart of concurrent worker execution
    static void print_ascii_gantt(const ExecutionResult& result,
                                  std::ostream& out,
                                  int width = 64);

    // Exports structured JSON profiler report
    static void export_json_report(const std::string& filepath,
                                   const TaskGraph& graph,
                                   const ExecutionResult& result,
                                   const PerformanceSummary& summary);

    // Exports Chrome Trace Event Format JSON (viewable in ui.perfetto.dev or chrome://tracing)
    static void export_chrome_trace(const std::string& filepath,
                                    const ExecutionResult& result);

    // Exports Graphviz DOT file with critical path highlighted
    static void export_dot(const std::string& filepath,
                           const TaskGraph& graph,
                           const CriticalPathInfo* critical_path = nullptr);
};

} // namespace minimake
