#include "minimake/build_parser.hpp"
#include "minimake/dag_generator.hpp"
#include "minimake/profiler.hpp"
#include "minimake/scheduler.hpp"
#include "minimake/validator.hpp"
#include "minimake/workload.hpp"

#include <algorithm>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

struct BenchmarkRow {
    std::string suite_name;
    std::string topology;
    size_t num_tasks = 0;
    std::string policy;
    int threads = 1;
    double wall_ms = 0.0;
    double seq_ms = 0.0;
    double total_work_ms = 0.0;
    double critical_path_ms = 0.0;
    double speedup = 1.0;
    double theoretical_max_speedup = 1.0;
    double efficiency_pct = 100.0;
};

std::vector<int> parse_thread_list(const std::string& s) {
    std::vector<int> out;
    std::stringstream ss(s);
    std::string item;
    while (std::getline(ss, item, ',')) {
        if (!item.empty()) {
            int v = std::stoi(item);
            if (v >= 1) out.push_back(v);
        }
    }
    if (out.empty()) out = {1, 2, 4, 8};
    return out;
}

} // namespace

int main(int argc, char** argv) {
    using namespace minimake;

    std::string csv_path = "benchmark_results.csv";
    std::string real_build_file;
    std::vector<int> thread_counts = {1, 2, 4, 8};
    int repeats = 2;
    bool quick_mode = false;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--csv" && i + 1 < argc) {
            csv_path = argv[++i];
        } else if (arg == "--threads" && i + 1 < argc) {
            thread_counts = parse_thread_list(argv[++i]);
        } else if (arg == "--real-build" && i + 1 < argc) {
            real_build_file = argv[++i];
        } else if (arg == "--repeats" && i + 1 < argc) {
            repeats = std::max(1, std::stoi(argv[++i]));
        } else if (arg == "--quick") {
            quick_mode = true;
        } else if (arg == "-h" || arg == "--help") {
            std::cout
                << "Mini-Make Benchmark Suite\n"
                << "Usage: mini-make-bench [options]\n"
                << "  --csv <file>           Output CSV path (default: benchmark_results.csv)\n"
                << "  --threads 1,2,4,8      Comma-separated thread counts (default: 1,2,4,8)\n"
                << "  --real-build <file>    Also benchmark a real build file (.json / Minifile)\n"
                << "  --repeats <N>          Runs per configuration (takes median/best; default: 2)\n"
                << "  --quick                Shorter task durations for fast verification\n";
            return 0;
        }
    }

    unsigned int hw_threads = std::max(1u, std::thread::hardware_concurrency());
    std::cout << "=========================================================================\n";
    std::cout << "  Mini-Make (PBTD) Parallel Benchmark Suite\n";
    std::cout << "  Hardware Logical Cores: " << hw_threads << "\n";
    std::cout << "=========================================================================\n";
    std::cout << "Calibrating deterministic CPU compute kernel...\n";
    WorkloadExecutor::calibrate_cpu_kernel();
    std::cout << "Calibrated: " << std::fixed << std::setprecision(0)
              << WorkloadExecutor::iterations_per_ms() << " compute iterations/ms per core.\n\n";

    double scale = quick_mode ? 0.35 : 1.0;

    struct SuiteSpec {
        std::string name;
        DagGenConfig gen;
        SchedulingPolicy policy;
    };

    std::vector<SuiteSpec> suites = {
        {"WideForkJoin_100",
         DagGenConfig{DagTopology::WideForkJoin, 100, 8.0 * scale, 20.0 * scale, WorkloadType::CpuWork, 101, 0.08, 5},
         SchedulingPolicy::CriticalPath},
        {"LayeredDiamond_150",
         DagGenConfig{DagTopology::LayeredDiamond, 150, 6.0 * scale, 16.0 * scale, WorkloadType::CpuWork, 202, 0.08, 6},
         SchedulingPolicy::CriticalPath},
        {"RandomIrregular_250_CP",
         DagGenConfig{DagTopology::RandomIrregular, 250, 4.0 * scale, 14.0 * scale, WorkloadType::CpuWork, 303, 0.12, 5},
         SchedulingPolicy::CriticalPath},
        {"RandomIrregular_250_FIFO",
         DagGenConfig{DagTopology::RandomIrregular, 250, 4.0 * scale, 14.0 * scale, WorkloadType::CpuWork, 303, 0.12, 5},
         SchedulingPolicy::FIFO},
        {"BalancedTree_127",
         DagGenConfig{DagTopology::BalancedTree, 127, 6.0 * scale, 16.0 * scale, WorkloadType::CpuWork, 404, 0.08, 5},
         SchedulingPolicy::CriticalPath},
        {"LargeScale_500",
         DagGenConfig{DagTopology::LayeredDiamond, 500, 3.0 * scale, 8.0 * scale, WorkloadType::CpuWork, 505, 0.08, 7},
         SchedulingPolicy::CriticalPath},
        {"DeepChain_60",
         DagGenConfig{DagTopology::DeepChain, 60, 6.0 * scale, 12.0 * scale, WorkloadType::CpuWork, 606, 0.08, 5},
         SchedulingPolicy::CriticalPath},
    };

    std::vector<BenchmarkRow> rows;

    auto run_benchmark_for_graph = [&](const std::string& suite_name,
                                       const std::string& topo_name,
                                       const TaskGraph& graph,
                                       SchedulingPolicy policy,
                                       int run_repeats) {
        std::cout << ">>> Suite: " << suite_name << " (" << graph.size() << " tasks, policy="
                  << (policy == SchedulingPolicy::CriticalPath ? "CP" : "FIFO") << ")\n";
        std::cout << "  " << std::left << std::setw(9) << "Threads"
                  << std::right << std::setw(12) << "T_p (ms)"
                  << std::setw(12) << "T_inf (ms)"
                  << std::setw(11) << "S_p"
                  << std::setw(11) << "S_max"
                  << std::setw(12) << "E_p (%)" << "\n";
        std::cout << "  " << std::string(67, '-') << "\n";

        double seq_baseline_ms = -1.0;

        // Ensure 1 thread runs first to establish T_1 sequential baseline
        std::vector<int> ordered_threads = thread_counts;
        if (std::find(ordered_threads.begin(), ordered_threads.end(), 1) == ordered_threads.end()) {
            ordered_threads.insert(ordered_threads.begin(), 1);
        } else {
            std::sort(ordered_threads.begin(), ordered_threads.end());
        }

        for (int p : ordered_threads) {
            SchedulerConfig cfg;
            cfg.num_threads = p;
            cfg.policy = policy;
            cfg.capture_output = true;

            double best_wall = 1e18;
            ExecutionResult best_res;
            for (int r = 0; r < run_repeats; ++r) {
                ExecutionResult res = (p == 1)
                                          ? ParallelScheduler::run_sequential(graph, cfg)
                                          : ParallelScheduler::run_parallel(graph, cfg);
                if (!res.success) {
                    std::cerr << "  [ERROR] Benchmark failed on " << suite_name
                              << " (" << p << " threads): " << res.error_message << "\n";
                    return;
                }
                if (res.total_wall_ms < best_wall) {
                    best_wall = res.total_wall_ms;
                    best_res = std::move(res);
                }
            }

            if (p == 1) {
                seq_baseline_ms = best_res.total_wall_ms;
            }

            PerformanceSummary summary = ExecutionProfiler::analyze(graph, best_res, seq_baseline_ms);

            BenchmarkRow row;
            row.suite_name = suite_name;
            row.topology = topo_name;
            row.num_tasks = graph.size();
            row.policy = (policy == SchedulingPolicy::CriticalPath) ? "CriticalPath" : "FIFO";
            row.threads = p;
            row.wall_ms = summary.wall_time_ms;
            row.seq_ms = seq_baseline_ms;
            row.total_work_ms = summary.total_work_ms;
            row.critical_path_ms = summary.critical_path_ms;
            row.speedup = summary.speedup_vs_seq;
            row.theoretical_max_speedup = summary.theoretical_max_speedup;
            row.efficiency_pct = summary.efficiency * 100.0;
            rows.push_back(row);

            std::cout << std::fixed << std::setprecision(2)
                      << "  " << std::left << std::setw(9) << p
                      << std::right << std::setw(12) << row.wall_ms
                      << std::setw(12) << row.critical_path_ms
                      << std::setw(10) << row.speedup << "x"
                      << std::setw(10) << row.theoretical_max_speedup << "x"
                      << std::setw(11) << row.efficiency_pct << "%\n";
        }
        std::cout << "\n";
    };

    // 1. Synthetic DAG Suites
    for (const auto& spec : suites) {
        TaskGraph g = DagGenerator::generate(spec.gen);
        run_benchmark_for_graph(spec.name, DagGenerator::topology_name(spec.gen.topology),
                                g, spec.policy, repeats);
    }

    // 2. Optional Real Compilation Workload Suite
    if (!real_build_file.empty()) {
        try {
            TaskGraph real_graph = BuildParser::parse_file(real_build_file);
            ValidationResult val = GraphValidator::validate(real_graph);
            if (!val.valid) {
                std::cerr << "Real build file validation failed:\n" << val.format_errors() << "\n";
                return 1;
            }
            run_benchmark_for_graph("RealCppBuild", "RealCompilation",
                                    real_graph, SchedulingPolicy::CriticalPath, 1);
        } catch (const std::exception& e) {
            std::cerr << "Failed to benchmark real build file '" << real_build_file
                      << "': " << e.what() << "\n";
            return 1;
        }
    }

    // 3. Export CSV
    std::ofstream ofs(csv_path);
    if (ofs.is_open()) {
        ofs << "suite,topology,tasks,policy,threads,wall_ms,seq_ms,total_work_ms,"
               "critical_path_ms,speedup,theoretical_max_speedup,efficiency_pct\n";
        ofs << std::fixed << std::setprecision(3);
        for (const auto& r : rows) {
            ofs << r.suite_name << ","
                << r.topology << ","
                << r.num_tasks << ","
                << r.policy << ","
                << r.threads << ","
                << r.wall_ms << ","
                << r.seq_ms << ","
                << r.total_work_ms << ","
                << r.critical_path_ms << ","
                << r.speedup << ","
                << r.theoretical_max_speedup << ","
                << r.efficiency_pct << "\n";
        }
        std::cout << "Saved benchmark CSV -> " << csv_path << "\n";
    } else {
        std::cerr << "Warning: Could not open CSV output path: " << csv_path << "\n";
    }

    return 0;
}
