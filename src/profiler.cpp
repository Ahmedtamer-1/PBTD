#include "minimake/profiler.hpp"
#include "minimake/json_parser.hpp"
#include "minimake/validator.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <unordered_set>

namespace minimake {

namespace {

CriticalPathInfo compute_cp_with_weights(const TaskGraph& graph,
                                         const std::vector<double>& weights) {
    CriticalPathInfo cp;
    size_t n = graph.size();
    if (n == 0) return cp;

    TaskGraph copy = graph;
    ValidationResult val = GraphValidator::validate(copy);
    if (!val.valid) return cp;

    std::vector<double> dist(n, 0.0);
    std::vector<int> parent(n, -1);

    for (size_t u : val.topological_order) {
        double best_pred = 0.0;
        int best_parent = -1;
        for (size_t p : copy.prerequisites[u]) {
            if (dist[p] > best_pred || (best_parent == -1 && dist[p] >= best_pred)) {
                best_pred = dist[p];
                best_parent = static_cast<int>(p);
            }
        }
        dist[u] = best_pred + weights[u];
        parent[u] = best_parent;
    }

    size_t end_node = 0;
    for (size_t i = 1; i < n; ++i) {
        if (dist[i] > dist[end_node]) end_node = i;
    }

    cp.length_ms = dist[end_node];
    int curr = static_cast<int>(end_node);
    while (curr != -1) {
        cp.task_indices.push_back(static_cast<size_t>(curr));
        curr = parent[static_cast<size_t>(curr)];
    }
    std::reverse(cp.task_indices.begin(), cp.task_indices.end());
    for (size_t idx : cp.task_indices) {
        cp.task_names.push_back(copy.tasks[idx].name);
    }
    return cp;
}

} // namespace

CriticalPathInfo ExecutionProfiler::compute_critical_path(const TaskGraph& graph,
                                                          const ExecutionResult& result) {
    size_t n = graph.size();
    std::vector<double> weights(n, 0.0);
    for (size_t i = 0; i < n && i < result.records.size(); ++i) {
        weights[i] = result.records[i].duration_ms;
    }
    return compute_cp_with_weights(graph, weights);
}

CriticalPathInfo ExecutionProfiler::compute_static_critical_path(const TaskGraph& graph) {
    size_t n = graph.size();
    std::vector<double> weights(n, 0.0);
    for (size_t i = 0; i < n; ++i) {
        weights[i] = graph.tasks[i].workload_ms > 0.0
                         ? graph.tasks[i].workload_ms
                         : (graph.tasks[i].estimated_ms > 0.0 ? graph.tasks[i].estimated_ms : 1.0);
    }
    return compute_cp_with_weights(graph, weights);
}

PerformanceSummary ExecutionProfiler::analyze(const TaskGraph& graph,
                                              const ExecutionResult& result,
                                              double measured_seq_ms) {
    PerformanceSummary s;
    s.threads = std::max(1, result.threads_used);
    s.wall_time_ms = result.total_wall_ms;
    s.total_work_ms = result.total_task_work_ms;
    s.baseline_seq_ms = (measured_seq_ms > 0.0) ? measured_seq_ms : result.total_task_work_ms;

    s.critical_path = compute_critical_path(graph, result);
    s.critical_path_ms = s.critical_path.length_ms;

    if (s.critical_path_ms > 1e-9) {
        s.theoretical_max_speedup = s.total_work_ms / s.critical_path_ms;
    }
    if (s.wall_time_ms > 1e-9) {
        s.speedup_vs_work = s.total_work_ms / s.wall_time_ms;
        s.speedup_vs_seq = s.baseline_seq_ms / s.wall_time_ms;
        s.avg_parallelism = s.speedup_vs_work;
        s.efficiency = s.speedup_vs_seq / static_cast<double>(s.threads);
    }

    // Per-worker utilization statistics
    s.worker_stats.resize(static_cast<size_t>(s.threads));
    for (int w = 0; w < s.threads; ++w) {
        s.worker_stats[static_cast<size_t>(w)].worker_id = w;
    }
    for (const auto& rec : result.records) {
        if (rec.status == TaskStatus::Completed || rec.status == TaskStatus::Failed) {
            if (rec.worker_id >= 0 && rec.worker_id < s.threads) {
                auto& ws = s.worker_stats[static_cast<size_t>(rec.worker_id)];
                ws.tasks_executed++;
                ws.busy_ms += rec.duration_ms;
            }
        }
    }
    for (auto& ws : s.worker_stats) {
        ws.utilization_pct = (s.wall_time_ms > 1e-9) ? (100.0 * ws.busy_ms / s.wall_time_ms) : 0.0;
    }

    return s;
}

void ExecutionProfiler::print_ascii_gantt(const ExecutionResult& result,
                                          std::ostream& out,
                                          int width) {
    if (result.records.empty() || result.total_wall_ms <= 1e-9) return;
    int threads = std::max(1, result.threads_used);
    width = std::max(24, width);

    out << "\n=== Execution Timeline (ASCII Gantt Chart) ===\n";
    out << "Time: 0.0 ms" << std::string(static_cast<size_t>(std::max(1, width - 18)), ' ')
        << std::fixed << std::setprecision(1) << result.total_wall_ms << " ms\n";

    std::string symbols = "#=*+@%&ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";

    for (int w = 0; w < threads; ++w) {
        std::string row(static_cast<size_t>(width), '.');
        for (const auto& rec : result.records) {
            if (rec.worker_id != w) continue;
            if (rec.status != TaskStatus::Completed && rec.status != TaskStatus::Failed) continue;
            int c0 = static_cast<int>(std::floor((rec.start_ms / result.total_wall_ms) * width));
            int c1 = static_cast<int>(std::ceil((rec.end_ms / result.total_wall_ms) * width));
            c0 = std::clamp(c0, 0, width - 1);
            c1 = std::clamp(c1, c0 + 1, width);
            char sym = (rec.status == TaskStatus::Failed)
                           ? '!'
                           : symbols[rec.task_index % symbols.size()];
            for (int c = c0; c < c1; ++c) {
                row[static_cast<size_t>(c)] = sym;
            }
        }
        out << "Worker " << std::setw(2) << w << " |" << row << "|\n";
    }
    out << "Legend: '.' = idle, '!' = failed, other chars = active tasks\n";
}

void ExecutionProfiler::print_summary(const TaskGraph& graph,
                                      const ExecutionResult& result,
                                      const PerformanceSummary& summary,
                                      std::ostream& out,
                                      bool show_task_table,
                                      bool show_gantt) {
    out << std::fixed << std::setprecision(2);
    out << "\n====================================================================\n";
    out << "  Mini-Make (PBTD) Execution Profile: " << graph.project_name << "\n";
    out << "====================================================================\n";
    out << "  Status                  : " << (result.success ? "SUCCESS" : "FAILED") << "\n";
    out << "  Policy / Threads        : " << result.policy_name << " (" << summary.threads << " thread"
        << (summary.threads > 1 ? "s" : "") << ")\n";
    out << "  Tasks                   : " << result.completed_count << " completed, "
        << result.failed_count << " failed, " << result.skipped_count << " skipped (total "
        << graph.size() << ")\n";
    out << "--------------------------------------------------------------------\n";
    out << "  Wall-Clock Time (T_p)   : " << summary.wall_time_ms << " ms\n";
    out << "  Total Task Work (T_1)   : " << summary.total_work_ms << " ms\n";
    out << "  Critical Path (T_inf)   : " << summary.critical_path_ms << " ms\n";
    out << "  Actual Speedup (S_p)    : " << summary.speedup_vs_seq << "x\n";
    out << "  Theoretical Limit (Smax): " << summary.theoretical_max_speedup << "x  (T_1 / T_inf)\n";
    out << "  Parallel Efficiency (Ep): " << (summary.efficiency * 100.0) << "%  (S_p / p)\n";
    out << "--------------------------------------------------------------------\n";

    // Critical path chain
    out << "  Critical Path (" << summary.critical_path.task_names.size() << " tasks):\n    ";
    for (size_t i = 0; i < summary.critical_path.task_names.size(); ++i) {
        if (i > 0) out << " -> ";
        if (i == 12 && summary.critical_path.task_names.size() > 16) {
            out << "... (" << (summary.critical_path.task_names.size() - 14) << " more) -> ";
            i = summary.critical_path.task_names.size() - 3;
            continue;
        }
        out << summary.critical_path.task_names[i];
    }
    out << "\n";

    // Worker utilization
    out << "\n=== Worker Thread Load Balance ===\n";
    for (const auto& ws : summary.worker_stats) {
        out << "  Worker " << std::setw(2) << ws.worker_id
            << " | Tasks: " << std::setw(4) << ws.tasks_executed
            << " | Busy: " << std::setw(8) << ws.busy_ms << " ms"
            << " | Utilization: " << std::setw(6) << ws.utilization_pct << "%\n";
    }

    if (show_task_table && result.records.size() <= 40) {
        // Order by start time for readability
        std::vector<size_t> order(result.records.size());
        for (size_t i = 0; i < order.size(); ++i) order[i] = i;
        std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
            return result.records[a].start_ms < result.records[b].start_ms;
        });

        std::unordered_set<size_t> cp_set(summary.critical_path.task_indices.begin(),
                                          summary.critical_path.task_indices.end());

        out << "\n=== Task Execution Table ===\n";
        out << "  " << std::left << std::setw(22) << "Task"
            << std::setw(8) << "Status"
            << std::right << std::setw(6) << "Wrk"
            << std::setw(11) << "Start(ms)"
            << std::setw(11) << "End(ms)"
            << std::setw(10) << "Dur(ms)"
            << "  CP\n";
        out << "  " << std::string(72, '-') << "\n";
        for (size_t idx : order) {
            const auto& r = result.records[idx];
            out << "  " << std::left << std::setw(22) << r.task_name.substr(0, 21)
                << std::setw(8) << task_status_to_string(r.status)
                << std::right << std::setw(6) << r.worker_id
                << std::setw(11) << r.start_ms
                << std::setw(11) << r.end_ms
                << std::setw(10) << r.duration_ms
                << (cp_set.count(idx) ? "  *" : "") << "\n";
        }
    }

    if (show_gantt) {
        print_ascii_gantt(result, out, 64);
    }

    if (!result.error_message.empty()) {
        out << "\n[ERROR] " << result.error_message << "\n";
    }
    out << "====================================================================\n";
}

void ExecutionProfiler::export_json_report(const std::string& filepath,
                                           const TaskGraph& graph,
                                           const ExecutionResult& result,
                                           const PerformanceSummary& summary) {
    std::ofstream ofs(filepath);
    if (!ofs.is_open()) return;

    ofs << std::fixed << std::setprecision(3);
    ofs << "{\n";
    ofs << "  \"project\": \"" << json_escape(graph.project_name) << "\",\n";
    ofs << "  \"success\": " << (result.success ? "true" : "false") << ",\n";
    ofs << "  \"policy\": \"" << json_escape(result.policy_name) << "\",\n";
    ofs << "  \"threads\": " << summary.threads << ",\n";
    ofs << "  \"metrics\": {\n";
    ofs << "    \"wall_time_ms\": " << summary.wall_time_ms << ",\n";
    ofs << "    \"total_work_ms\": " << summary.total_work_ms << ",\n";
    ofs << "    \"critical_path_ms\": " << summary.critical_path_ms << ",\n";
    ofs << "    \"speedup\": " << summary.speedup_vs_seq << ",\n";
    ofs << "    \"theoretical_max_speedup\": " << summary.theoretical_max_speedup << ",\n";
    ofs << "    \"parallel_efficiency\": " << summary.efficiency << "\n";
    ofs << "  },\n";

    ofs << "  \"critical_path\": [";
    for (size_t i = 0; i < summary.critical_path.task_names.size(); ++i) {
        if (i > 0) ofs << ", ";
        ofs << "\"" << json_escape(summary.critical_path.task_names[i]) << "\"";
    }
    ofs << "],\n";

    ofs << "  \"workers\": [\n";
    for (size_t i = 0; i < summary.worker_stats.size(); ++i) {
        const auto& ws = summary.worker_stats[i];
        ofs << "    {\"worker_id\": " << ws.worker_id
            << ", \"tasks_executed\": " << ws.tasks_executed
            << ", \"busy_ms\": " << ws.busy_ms
            << ", \"utilization_pct\": " << ws.utilization_pct << "}";
        if (i + 1 < summary.worker_stats.size()) ofs << ",";
        ofs << "\n";
    }
    ofs << "  ],\n";

    ofs << "  \"tasks\": [\n";
    for (size_t i = 0; i < result.records.size(); ++i) {
        const auto& r = result.records[i];
        ofs << "    {\"name\": \"" << json_escape(r.task_name)
            << "\", \"status\": \"" << task_status_to_string(r.status)
            << "\", \"worker_id\": " << r.worker_id
            << ", \"start_ms\": " << r.start_ms
            << ", \"end_ms\": " << r.end_ms
            << ", \"duration_ms\": " << r.duration_ms
            << ", \"exit_code\": " << r.exit_code << "}";
        if (i + 1 < result.records.size()) ofs << ",";
        ofs << "\n";
    }
    ofs << "  ]\n";
    ofs << "}\n";
}

void ExecutionProfiler::export_chrome_trace(const std::string& filepath,
                                            const ExecutionResult& result) {
    std::ofstream ofs(filepath);
    if (!ofs.is_open()) return;

    ofs << std::fixed << std::setprecision(1);
    ofs << "{\"traceEvents\": [\n";
    bool first = true;
    for (const auto& r : result.records) {
        if (r.status != TaskStatus::Completed && r.status != TaskStatus::Failed) continue;
        if (!first) ofs << ",\n";
        first = false;
        ofs << "  {\"name\": \"" << json_escape(r.task_name)
            << "\", \"cat\": \"task\", \"ph\": \"X\", \"pid\": 1, \"tid\": " << r.worker_id
            << ", \"ts\": " << (r.start_ms * 1000.0)
            << ", \"dur\": " << (r.duration_ms * 1000.0) << "}";
    }
    ofs << "\n]}\n";
}

void ExecutionProfiler::export_dot(const std::string& filepath,
                                   const TaskGraph& graph,
                                   const CriticalPathInfo* critical_path) {
    std::ofstream ofs(filepath);
    if (!ofs.is_open()) return;

    std::unordered_set<size_t> cp_nodes;
    if (critical_path) {
        for (size_t idx : critical_path->task_indices) cp_nodes.insert(idx);
    }

    TaskGraph copy = graph;
    copy.build_edges();

    ofs << "digraph MiniMakeDAG {\n";
    ofs << "  rankdir=LR;\n";
    ofs << "  node [shape=box, style=\"rounded,filled\", fontname=\"Helvetica\"];\n";

    for (size_t i = 0; i < copy.size(); ++i) {
        bool is_cp = cp_nodes.count(i) > 0;
        ofs << "  n" << i << " [label=\"" << json_escape(copy.tasks[i].name) << "\"";
        if (is_cp) {
            ofs << ", fillcolor=\"#ffcccc\", color=\"#cc0000\", penwidth=2.0";
        } else {
            ofs << ", fillcolor=\"#e8f1fa\", color=\"#336699\"";
        }
        ofs << "];\n";
    }

    for (size_t u = 0; u < copy.size(); ++u) {
        for (size_t v : copy.dependents[u]) {
            bool is_cp_edge = (cp_nodes.count(u) > 0 && cp_nodes.count(v) > 0);
            ofs << "  n" << u << " -> n" << v;
            if (is_cp_edge) {
                ofs << " [color=\"#cc0000\", penwidth=2.0]";
            }
            ofs << ";\n";
        }
    }
    ofs << "}\n";
}

} // namespace minimake
