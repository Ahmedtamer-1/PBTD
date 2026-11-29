#include "minimake/build_parser.hpp"
#include "minimake/dag_generator.hpp"
#include "minimake/profiler.hpp"
#include "minimake/scheduler.hpp"
#include "minimake/validator.hpp"

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <string>
#include <thread>

namespace fs = std::filesystem;

namespace {

void print_usage(const char* prog) {
    std::cout
        << "Mini-Make (PBTD) — Parallel Build & Task Dependency Scheduler\n\n"
        << "Usage:\n"
        << "  " << prog << " [options] [target]\n\n"
        << "Options:\n"
        << "  -f, --file <path>              Build file (.json or Minifile)\n"
        << "  -j, --threads <N>              Worker thread count (default: hardware cores)\n"
        << "  --sequential                   Run single-threaded topological baseline\n"
        << "  --policy <cp|fifo>             Ready-queue policy: cp (critical-path) or fifo\n"
        << "  --compare                      Run sequential + parallel and report exact speedup\n"
        << "  --dry-run                      Validate graph & simulate without executing commands\n"
        << "  -k, --keep-going               Continue independent tasks if one fails\n"
        << "  -v, --verbose                  Print task completions in real time\n"
        << "  --no-gantt                     Suppress ASCII Gantt chart\n"
        << "  --no-table                     Suppress task execution table\n"
        << "  --export-report <path.json>    Export structured JSON execution profile\n"
        << "  --export-trace <path.json>     Export Chrome Trace JSON (ui.perfetto.dev)\n"
        << "  --export-dot <path.dot>        Export Graphviz DOT graph (critical path highlighted)\n"
        << "  --generate-dag <topo> <N> <out.json>\n"
        << "                                 Generate synthetic DAG (wide|diamond|random|tree|chain)\n"
        << "  -h, --help                     Show this help message\n";
}

minimake::DagTopology parse_topo(const std::string& name) {
    if (name == "wide" || name == "forkjoin") return minimake::DagTopology::WideForkJoin;
    if (name == "diamond" || name == "layered") return minimake::DagTopology::LayeredDiamond;
    if (name == "random" || name == "irregular") return minimake::DagTopology::RandomIrregular;
    if (name == "tree" || name == "balanced") return minimake::DagTopology::BalancedTree;
    if (name == "chain" || name == "deep") return minimake::DagTopology::DeepChain;
    throw std::runtime_error("Unknown topology '" + name + "' (expected wide|diamond|random|tree|chain)");
}

} // namespace

int main(int argc, char** argv) {
    using namespace minimake;

    std::string build_file;
    std::string target_name;
    SchedulerConfig config;
    config.num_threads = static_cast<int>(std::max(1u, std::thread::hardware_concurrency()));
    bool run_seq = false;
    bool compare_mode = false;
    bool show_gantt = true;
    bool show_table = true;
    std::string report_path;
    std::string trace_path;
    std::string dot_path;

    try {
        for (int i = 1; i < argc; ++i) {
            std::string arg = argv[i];
            if (arg == "-h" || arg == "--help") {
                print_usage(argv[0]);
                return 0;
            } else if ((arg == "-f" || arg == "--file") && i + 1 < argc) {
                build_file = argv[++i];
            } else if ((arg == "-j" || arg == "--threads") && i + 1 < argc) {
                config.num_threads = std::max(1, std::stoi(argv[++i]));
            } else if (arg == "--sequential") {
                run_seq = true;
            } else if (arg == "--policy" && i + 1 < argc) {
                std::string p = argv[++i];
                if (p == "cp" || p == "critical" || p == "critical-path") {
                    config.policy = SchedulingPolicy::CriticalPath;
                } else if (p == "fifo") {
                    config.policy = SchedulingPolicy::FIFO;
                } else {
                    std::cerr << "Invalid policy: " << p << " (use 'cp' or 'fifo')\n";
                    return 2;
                }
            } else if (arg == "--compare") {
                compare_mode = true;
            } else if (arg == "--dry-run") {
                config.dry_run = true;
            } else if (arg == "-k" || arg == "--keep-going") {
                config.keep_going = true;
            } else if (arg == "-v" || arg == "--verbose") {
                config.verbose = true;
            } else if (arg == "--no-gantt") {
                show_gantt = false;
            } else if (arg == "--no-table") {
                show_table = false;
            } else if (arg == "--export-report" && i + 1 < argc) {
                report_path = argv[++i];
            } else if (arg == "--export-trace" && i + 1 < argc) {
                trace_path = argv[++i];
            } else if (arg == "--export-dot" && i + 1 < argc) {
                dot_path = argv[++i];
            } else if (arg == "--generate-dag" && i + 3 < argc) {
                DagGenConfig gen;
                gen.topology = parse_topo(argv[++i]);
                gen.num_tasks = static_cast<size_t>(std::stoul(argv[++i]));
                std::string out_file = argv[++i];
                TaskGraph g = DagGenerator::generate(gen);
                DagGenerator::save_as_json(g, out_file);
                std::cout << "Generated " << g.project_name << " -> " << out_file << "\n";
                return 0;
            } else if (!arg.empty() && arg[0] != '-') {
                target_name = arg;
            } else {
                std::cerr << "Unknown or incomplete option: " << arg << "\n";
                print_usage(argv[0]);
                return 2;
            }
        }

        // Default build file lookup if none provided
        if (build_file.empty()) {
            if (fs::exists("Minifile")) build_file = "Minifile";
            else if (fs::exists("build.json")) build_file = "build.json";
            else {
                std::cerr << "No build file specified and neither 'Minifile' nor 'build.json' exists.\n";
                print_usage(argv[0]);
                return 2;
            }
        }

        // 1. Parse build file
        TaskGraph graph = BuildParser::parse_file(build_file);

        // 2. Validate full graph (missing deps + 3-color DFS cycle detection)
        ValidationResult val = GraphValidator::validate(graph);
        if (!val.valid) {
            std::cerr << "Build graph validation FAILED for '" << build_file << "':\n"
                      << val.format_errors() << "\n";
            return 1;
        }

        // Optional subgraph extraction if a specific target was requested
        if (!target_name.empty()) {
            graph = ParallelScheduler::extract_target_subgraph(graph, target_name);
        }

        // 3. Execute
        double measured_seq_ms = -1.0;
        ExecutionResult res;

        if (compare_mode) {
            std::cout << "[Compare] Running sequential baseline (1 thread)...\n";
            ExecutionResult seq_res = ParallelScheduler::run_sequential(graph, config);
            measured_seq_ms = seq_res.total_wall_ms;
            std::cout << "[Compare] Sequential wall time T_1 = " << measured_seq_ms << " ms\n";
            std::cout << "[Compare] Running parallel scheduler (" << config.num_threads << " threads)...\n";
            res = ParallelScheduler::run_parallel(graph, config);
        } else if (run_seq) {
            res = ParallelScheduler::run_sequential(graph, config);
        } else {
            res = ParallelScheduler::run_parallel(graph, config);
        }

        // 4. Profile & Critical Path Analysis
        PerformanceSummary summary = ExecutionProfiler::analyze(graph, res, measured_seq_ms);
        ExecutionProfiler::print_summary(graph, res, summary, std::cout, show_table, show_gantt);

        // 5. Optional exports
        if (!report_path.empty()) {
            ExecutionProfiler::export_json_report(report_path, graph, res, summary);
            std::cout << "Exported JSON report -> " << report_path << "\n";
        }
        if (!trace_path.empty()) {
            ExecutionProfiler::export_chrome_trace(trace_path, res);
            std::cout << "Exported Chrome trace -> " << trace_path << "\n";
        }
        if (!dot_path.empty()) {
            ExecutionProfiler::export_dot(dot_path, graph, &summary.critical_path);
            std::cout << "Exported Graphviz DOT -> " << dot_path << "\n";
        }

        // Print failed task output if any
        if (!res.success) {
            for (const auto& rec : res.records) {
                if (rec.status == TaskStatus::Failed && !rec.output.empty()) {
                    std::cerr << "\n--- Output of failed task '" << rec.task_name << "' ---\n"
                              << rec.output << "\n";
                }
            }
            return 1;
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "[FATAL] " << e.what() << "\n";
        return 1;
    }
}
