#include "minimake/build_parser.hpp"
#include "minimake/dag_generator.hpp"
#include "minimake/profiler.hpp"
#include "minimake/scheduler.hpp"
#include "minimake/validator.hpp"
#include "minimake/workload.hpp"

#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace minimake;

namespace {

int g_passed = 0;
int g_failed = 0;

void check(bool cond, const std::string& msg) {
    if (!cond) {
        throw std::runtime_error("Assertion failed: " + msg);
    }
}

template <typename Fn>
void run_test(const std::string& name, Fn fn) {
    try {
        fn();
        ++g_passed;
        std::cout << "  [PASS] " << name << "\n";
    } catch (const std::exception& e) {
        ++g_failed;
        std::cerr << "  [FAIL] " << name << " -> " << e.what() << "\n";
    }
}

void verify_dependency_order(const TaskGraph& graph, const ExecutionResult& res) {
    TaskGraph copy = graph;
    copy.build_edges();
    for (size_t v = 0; v < copy.size(); ++v) {
        check(res.records[v].status == TaskStatus::Completed,
              "Task '" + copy.tasks[v].name + "' did not complete");
        for (size_t u : copy.prerequisites[v]) {
            // Allow tiny steady_clock precision epsilon (0.05 ms), though happens-before guarantees end <= start
            check(res.records[u].end_ms <= res.records[v].start_ms + 0.05,
                  "Dependency order violated: '" + copy.tasks[u].name + "' ended at " +
                      std::to_string(res.records[u].end_ms) + "ms > '" + copy.tasks[v].name +
                      "' started at " + std::to_string(res.records[v].start_ms) + "ms");
        }
    }
}

} // namespace

int main() {
    std::cout << "=== Mini-Make (PBTD) Unit & Concurrency Test Suite ===\n\n";

    // 1. JSON Parser Test
    run_test("BuildParser: JSON format with variables and deps", []() {
        const std::string json = R"({
            "project": "TestJSON",
            "variables": {"CC": "g++", "FLAGS": "-O2"},
            "tasks": [
                {"name": "compile_a", "command": "$(CC) $(FLAGS) -c a.cpp", "deps": [], "estimated_ms": 20},
                {"name": "compile_b", "workload_type": "cpu", "workload_ms": 15, "deps": []},
                {"name": "link", "workload_type": "sleep", "workload_ms": 5, "deps": ["compile_a", "compile_b"]}
            ]
        })";
        TaskGraph g = BuildParser::parse_json_string(json);
        check(g.project_name == "TestJSON", "project name mismatch");
        check(g.size() == 3, "expected 3 tasks");
        check(g.tasks[0].command == "g++ -O2 -c a.cpp", "variable expansion mismatch");
        check(g.tasks[1].workload_type == WorkloadType::CpuWork, "cpu workload type mismatch");
        check(g.tasks[2].dependencies.size() == 2, "link deps count mismatch");
    });

    // 2. Minifile Parser Test
    run_test("BuildParser: Minifile syntax with variables and directives", []() {
        const std::string mf = R"(
# @project MinifileDemo
CC = clang++
CFLAGS = -std=c++20 -O2

init:
    @sleep 5
    @desc Initialize build directory

mod_a: init
    @cpu 10

mod_b: init
    $(CC) $(CFLAGS) -c b.cpp

all: mod_a mod_b
    @sleep 5
)";
        TaskGraph g = BuildParser::parse_minifile_string(mf);
        check(g.project_name == "MinifileDemo", "project metadata comment mismatch");
        check(g.size() == 4, "expected 4 tasks");
        check(g.tasks[2].command == "clang++ -std=c++20 -O2 -c b.cpp", "minifile var expansion failed");
        check(g.tasks[3].dependencies.size() == 2, "all deps mismatch");
    });

    // 3. Cycle Detection: Direct & Transitive Cycles
    run_test("GraphValidator: Detects 3-node circular dependency", []() {
        TaskGraph g;
        g.add_task(Task{"A", "", {"C"}, "", WorkloadType::Sleep, 1, 1});
        g.add_task(Task{"B", "", {"A"}, "", WorkloadType::Sleep, 1, 1});
        g.add_task(Task{"C", "", {"B"}, "", WorkloadType::Sleep, 1, 1});
        ValidationResult v = GraphValidator::validate(g);
        check(!v.valid && v.has_cycle, "should detect cycle");
        check(v.cycle_path.size() >= 4, "cycle path should include closing node");
        check(v.cycle_path.front() == v.cycle_path.back(), "cycle path must start and end on same node");
    });

    // 4. Cycle Detection: Self-loop
    run_test("GraphValidator: Detects self-dependency cycle", []() {
        TaskGraph g;
        g.add_task(Task{"self_node", "", {"self_node"}, "", WorkloadType::Sleep, 1, 1});
        ValidationResult v = GraphValidator::validate(g);
        check(!v.valid && v.has_cycle, "should detect self-loop");
    });

    // 5. Missing Dependency Validation
    run_test("GraphValidator: Detects missing dependency target", []() {
        TaskGraph g;
        g.add_task(Task{"app", "", {"nonexistent_lib"}, "", WorkloadType::Sleep, 1, 1});
        ValidationResult v = GraphValidator::validate(g);
        check(!v.valid && !v.missing_deps.empty(), "should report missing dependency");
    });

    // 6. Strict Dependency Ordering & Concurrency Stress Test (200-node random DAG)
    run_test("ParallelScheduler: Strict topological ordering on 200-node DAG (8 threads)", []() {
        DagGenConfig cfg;
        cfg.topology = DagTopology::RandomIrregular;
        cfg.num_tasks = 200;
        cfg.min_work_ms = 0.5;
        cfg.max_work_ms = 2.0;
        cfg.workload_type = WorkloadType::CpuWork;
        cfg.seed = 777;
        TaskGraph g = DagGenerator::generate(cfg);

        SchedulerConfig sc;
        sc.num_threads = 8;
        sc.policy = SchedulingPolicy::CriticalPath;
        ExecutionResult res = ParallelScheduler::run_parallel(g, sc);
        check(res.success, "parallel execution failed");
        check(res.completed_count == 200, "not all 200 tasks completed");
        verify_dependency_order(g, res);
    });

    // 7. FIFO Policy Correctness
    run_test("ParallelScheduler: FIFO policy correctness on BalancedTree (63 nodes)", []() {
        DagGenConfig cfg;
        cfg.topology = DagTopology::BalancedTree;
        cfg.num_tasks = 63;
        cfg.min_work_ms = 0.5;
        cfg.max_work_ms = 1.5;
        cfg.workload_type = WorkloadType::CpuWork;
        TaskGraph g = DagGenerator::generate(cfg);

        SchedulerConfig sc;
        sc.num_threads = 4;
        sc.policy = SchedulingPolicy::FIFO;
        ExecutionResult res = ParallelScheduler::run_parallel(g, sc);
        check(res.success && res.completed_count == 63, "FIFO run incomplete");
        verify_dependency_order(g, res);
    });

    // 8. Critical Path Exactness Test
    run_test("ExecutionProfiler: Exact critical path length and node chain", []() {
        // A(10) -> B(40) -> E(15)   [path = 65]
        // A(10) -> C(15) -> D(20) -> E(15) [path = 60]
        TaskGraph g;
        g.add_task(Task{"A", "", {}, "", WorkloadType::Sleep, 10, 10});
        g.add_task(Task{"B", "", {"A"}, "", WorkloadType::Sleep, 40, 40});
        g.add_task(Task{"C", "", {"A"}, "", WorkloadType::Sleep, 15, 15});
        g.add_task(Task{"D", "", {"C"}, "", WorkloadType::Sleep, 20, 20});
        g.add_task(Task{"E", "", {"B", "D"}, "", WorkloadType::Sleep, 15, 15});

        CriticalPathInfo cp = ExecutionProfiler::compute_static_critical_path(g);
        check(std::abs(cp.length_ms - 65.0) < 1e-6, "expected critical path length 65.0");
        check(cp.task_names.size() == 3 && cp.task_names[0] == "A" &&
                  cp.task_names[1] == "B" && cp.task_names[2] == "E",
              "expected critical path A -> B -> E");
    });

    // 9. Target Subgraph Extraction
    run_test("ParallelScheduler: Extract target subgraph skips unrelated branches", []() {
        TaskGraph g;
        g.add_task(Task{"base", "", {}, "", WorkloadType::Sleep, 1, 1});
        g.add_task(Task{"needed", "", {"base"}, "", WorkloadType::Sleep, 1, 1});
        g.add_task(Task{"unrelated", "", {}, "", WorkloadType::Sleep, 1, 1});
        g.add_task(Task{"final", "", {"needed"}, "", WorkloadType::Sleep, 1, 1});
        TaskGraph sub = ParallelScheduler::extract_target_subgraph(g, "final");
        check(sub.size() == 3, "subgraph should contain only 3 tasks");
        check(sub.name_to_index.count("unrelated") == 0, "unrelated task should be excluded");
    });

    // 10. Failure Handling (Fail-Fast and Keep-Going without Deadlock)
    run_test("ParallelScheduler: Fail-fast and keep-going terminate cleanly without deadlock", []() {
        TaskGraph g;
        g.add_task(Task{"ok_branch", "", {}, "", WorkloadType::CpuWork, 2, 2});
        g.add_task(Task{"bad_task", "", {}, "exit 1", WorkloadType::Command, 0, 1});
        g.add_task(Task{"child_of_bad", "", {"bad_task"}, "", WorkloadType::CpuWork, 2, 2});
        g.add_task(Task{"grandchild", "", {"child_of_bad"}, "", WorkloadType::CpuWork, 2, 2});

        // Keep-going mode: ok_branch completes, bad_task fails, descendants skipped
        SchedulerConfig sc_kg;
        sc_kg.num_threads = 4;
        sc_kg.keep_going = true;
        ExecutionResult res_kg = ParallelScheduler::run_parallel(g, sc_kg);
        check(!res_kg.success, "keep-going should report failure");
        check(res_kg.failed_count == 1, "expected 1 failed task");
        check(res_kg.skipped_count == 2, "expected 2 skipped descendants");
        check(res_kg.completed_count == 1, "expected ok_branch to complete");

        // Fail-fast mode: terminates cleanly with failure
        SchedulerConfig sc_ff;
        sc_ff.num_threads = 4;
        sc_ff.keep_going = false;
        ExecutionResult res_ff = ParallelScheduler::run_parallel(g, sc_ff);
        check(!res_ff.success, "fail-fast should report failure");
        check(res_ff.failed_count == 1, "expected 1 failed task in fail-fast");
    });

    // 11. Parallel Speedup Verification on Wide Fork-Join CPU Workload
    run_test("ParallelScheduler: Measurable multi-core speedup on CPU-bound Fork-Join DAG", []() {
        DagGenConfig cfg;
        cfg.topology = DagTopology::WideForkJoin;
        cfg.num_tasks = 26; // 1 root + 24 parallel CPU tasks + 1 join
        cfg.min_work_ms = 12.0;
        cfg.max_work_ms = 16.0;
        cfg.workload_type = WorkloadType::CpuWork;
        TaskGraph g = DagGenerator::generate(cfg);

        SchedulerConfig seq_cfg;
        seq_cfg.num_threads = 1;
        ExecutionResult seq = ParallelScheduler::run_sequential(g, seq_cfg);

        SchedulerConfig par_cfg;
        par_cfg.num_threads = 4;
        ExecutionResult par = ParallelScheduler::run_parallel(g, par_cfg);

        double speedup = seq.total_wall_ms / par.total_wall_ms;
        check(seq.success && par.success, "both runs must succeed");
        check(speedup > 1.8, "expected speedup > 1.8x on 4 threads, got " + std::to_string(speedup) + "x");
    });

    std::cout << "\nSummary: " << g_passed << " passed, " << g_failed << " failed.\n";
    return (g_failed == 0) ? 0 : 1;
}
