# PBTD — Parallel Build & Task Dependency Scheduler (Mini-Make)

**Course:** Parallel Processing  
**Language:** C++20 (`std::thread`, `std::atomic`, `std::mutex`, `std::condition_variable`)

### Team Members
| Name | Student ID |
| :--- | :--- |
| [Name 1] | [ID] |
| [Name 2] | [ID] |
| [Name 3] | [ID] |
| [Name 4] | [ID] |

---

## 1. Overview & Problem Statement

Modern software builds comprise dozens to hundreds of interdependent tasks—code generation, compiling translation units, static linting, asset bundling, linking, and running unit tests. Executing these tasks sequentially wastes multi-core CPU capacity, whereas naive parallel execution breaks strict ordering constraints (for example, linking before all object files finish compiling).

**Mini-Make (PBTD)** is a lightweight, zero-dependency C++20 parallel build and task dependency scheduler that:
1. Parses build graphs from either **JSON** (`.json`) or **Makefile-like** (`Minifile`) specifications with variable expansion.
2. Validates the Directed Acyclic Graph (DAG) via **3-color Depth-First Search (DFS)** to detect circular dependencies and missing targets before running any task.
3. Dispatches ready tasks concurrently across a **CPU Thread Pool** using **atomic in-degree counters** (`std::atomic<int>`) and a thread-safe ready queue supporting both **FIFO** and **Critical-Path Priority (Bottom-Level / Hu-style)** scheduling policies.
4. Profiles execution with high-resolution timestamps, computes the **Critical Path ($T_\infty$)**, **Speedup ($S_p$)**, **Theoretical Critical-Path Limit ($S_{\max} = T_1 / T_\infty$)**, **Parallel Efficiency ($E_p = S_p / p$)**, per-worker load balance, **ASCII Gantt charts**, **Chrome Trace JSON** (`ui.perfetto.dev`), and **Graphviz DOT** exports.

---

## 2. System Architecture

```mermaid
flowchart LR
    A["Build File (.json / Minifile)"] --> B["BuildParser & Graph Builder"]
    B --> C["GraphValidator (3-Color DFS Cycle Detection)"]
    C -- "Cycle / Missing Dep" --> X["Abort Safely with Exact Cycle Path"]
    C -- "Valid DAG" --> D["Atomic In-Degree Table + Bottom-Level Priorities"]
    D --> E["Thread-Safe Ready Queue (Critical-Path / FIFO)"]
    E --> F["CPU Worker Thread Pool (std::thread)"]
    F -- "Task Complete -> atomic fetch_sub(1)" --> D
    F --> G["ExecutionProfiler & Critical Path Analyzer"]
    G --> H["Terminal Summary, ASCII Gantt, JSON / Chrome Trace / DOT"]
```

### Core Modules
| Component | Files | Responsibility |
| :--- | :--- | :--- |
| **JSON & Minifile Parser** | `include/minimake/json_parser.hpp`, `build_parser.hpp`, `src/json_parser.cpp`, `build_parser.cpp` | Zero-dependency JSON & Makefile-like parser with `$(VAR)` expansion and `@cpu` / `@sleep` / `@est` / `@desc` directives. |
| **Graph Validator** | `include/minimake/validator.hpp`, `src/validator.cpp` | Missing dependency checks, duplicate edge deduplication, 3-color DFS cycle detection with full cycle reconstruction, and topological ordering. |
| **Workload Executor** | `include/minimake/workload.hpp`, `src/workload.cpp` | Runs real shell commands (`_popen`/`popen`), calibrated deterministic CPU-bound compute kernels, or sleep workloads. |
| **Parallel DAG Scheduler** | `include/minimake/scheduler.hpp`, `src/scheduler.cpp` | Single-threaded sequential baseline (`run_sequential`) + multi-threaded worker pool (`run_parallel`) with `std::atomic<int>` in-degrees, Critical-Path priority queue or FIFO queue, fail-fast & `--keep-going` without deadlocks. |
| **Profiler & Critical Path** | `include/minimake/profiler.hpp`, `src/profiler.cpp` | Longest-path DP critical path analyzer, speedup/efficiency/utilization metrics, ASCII Gantt chart, JSON report, Chrome Trace, and Graphviz DOT exporter. |
| **Synthetic DAG Generator** | `include/minimake/dag_generator.hpp`, `src/dag_generator.cpp` | Generates 5 parameterized DAG topologies (`WideForkJoin`, `LayeredDiamond`, `RandomIrregular`, `BalancedTree`, `DeepChain`) up to 500+ tasks. |

---

## 3. Building & Running

### Windows (Visual Studio / MSVC Build Tools)
```powershell
powershell -ExecutionPolicy Bypass -File .\build.ps1 -Config Release -RunTests
```
Binaries are produced in `build\Release\`:
- `mini-make.exe` — Main parallel build & task scheduler CLI
- `mini-make-bench.exe` — Automated multi-thread benchmark suite
- `mini-make-tests.exe` — Unit & concurrency test suite (11 tests)

### Linux / macOS (GCC / Clang + CMake)
```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

---

## 4. Usage Examples

### Run a JSON build file and compare against sequential baseline
```bash
./build/Release/mini-make -f examples/sample_build.json --compare -j 4
```

### Run a Makefile-like `Minifile` and export Chrome Trace + Graphviz DOT
```bash
./build/Release/mini-make -f examples/Minifile -j 4 --export-trace trace.json --export-dot dag.dot
```

### Build only a specific target (extracts transitive dependency subgraph)
```bash
./build/Release/mini-make -f examples/sample_build.json -j 4 link_backend
```

### Demonstrate DFS Cycle Detection
```bash
./build/Release/mini-make -f examples/cyclic_build.json
# Output:
# Build graph validation FAILED for 'examples/cyclic_build.json':
#   [ERROR] Circular dependency detected: module_alpha -> module_beta -> module_gamma -> module_alpha
```

### Run a Real 18-Module C++20 Parallel Compilation
```bash
# On Windows (inside Developer Command Prompt / vcvars64):
./build/Release/mini-make -f examples/real_cpp_project/build_msvc.json --compare -j 8

# On Linux/macOS (GCC):
./build/Release/mini-make -f examples/real_cpp_project/build_gcc.json --compare -j 8
```

### CLI Options
```text
-f, --file <path>              Build file (.json or Minifile)
-j, --threads <N>              Worker thread count (default: hardware cores)
--sequential                   Run single-threaded topological baseline
--policy <cp|fifo>             Ready-queue policy: cp (critical-path) or fifo
--compare                      Run sequential + parallel and report exact speedup
--dry-run                      Validate graph & simulate without executing commands
-k, --keep-going               Continue independent tasks if one fails
-v, --verbose                  Print task completions in real time
--export-report <path.json>    Export structured JSON execution profile
--export-trace <path.json>     Export Chrome Trace JSON (viewable in ui.perfetto.dev)
--export-dot <path.dot>        Export Graphviz DOT graph (critical path highlighted)
--generate-dag <topo> <N> <out.json>   Generate synthetic DAG (wide|diamond|random|tree|chain)
```

---

## 5. Build File Formats

### Option A: JSON Format (`examples/sample_build.json`)
```json
{
  "project": "Sample CI/CD Build Pipeline",
  "tasks": [
    { "name": "fetch_deps", "workload_type": "cpu", "workload_ms": 25, "deps": [] },
    { "name": "compile_core", "workload_type": "cpu", "workload_ms": 90, "deps": ["fetch_deps"] },
    { "name": "compile_net", "workload_type": "cpu", "workload_ms": 75, "deps": ["fetch_deps"] },
    { "name": "link_backend", "command": "g++ core.o net.o -o app", "deps": ["compile_core", "compile_net"] }
  ]
}
```

### Option B: Makefile-like Syntax (`examples/Minifile`)
```makefile
# @project Mini-Make Demo Pipeline
CC = g++
CFLAGS = -std=c++20 -O2

setup:
    @cpu 20

compile_parser: setup
    @cpu 80

compile_ir: setup
    @cpu 75

link_compiler: compile_parser compile_ir
    @cpu 40
```

---

## 6. Evaluation & Benchmark Results

All benchmarks were executed on a **12-logical-core x64 CPU** (Windows, MSVC 19.44 Release `/O2`) across **1 (sequential baseline), 2, 4, and 8 CPU worker threads**, covering both **synthetic CPU-bound DAGs (60 to 500 tasks)** and a **real 18-module C++20 compilation workload** invoking `cl.exe` and `link.exe`.

Reproduce benchmarks and charts:
```bash
./build/Release/mini-make-bench --threads 1,2,4,8 --repeats 2 \
    --real-build examples/real_cpp_project/build_msvc.json \
    --csv docs/benchmarks/benchmark_results.csv
python scripts/plot_benchmarks.py docs/benchmarks/benchmark_results.csv docs/benchmarks
```

### Summary Results Table

| Benchmark Suite | Tasks | Policy | $T_1$ (ms) | $T_2$ (ms) | $T_4$ (ms) | $T_8$ (ms) | $S_4$ / $E_4$ | $S_8$ / $E_8$ | $S_{\max} = T_1/T_\infty$ |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| **LargeScale_500** (7-layer DAG) | 500 | CP | 2719.55 | 1415.49 | 734.25 | **389.05** | **3.70x** (92.6%) | **6.99x** (87.4%) | 60.6x |
| **WideForkJoin_100** | 100 | CP | 1493.99 | 782.23 | 393.99 | **224.81** | **3.79x** (94.8%) | **6.65x** (83.1%) | 41.0x |
| **LayeredDiamond_150** | 150 | CP | 1663.16 | 857.65 | 445.51 | **250.00** | **3.73x** (93.3%) | **6.65x** (83.2%) | 23.0x |
| **BalancedTree_127** | 127 | CP | 1409.33 | 735.29 | 395.62 | **257.85** | **3.56x** (89.1%) | **5.47x** (68.3%) | 16.8x |
| **RandomIrregular_250** | 250 | **CP** | 2712.92 | 1372.94 | **721.47** | **566.60** | **3.76x** (94.0%) | **4.79x** (59.9%) | 5.31x |
| **RandomIrregular_250** | 250 | FIFO | 2708.66 | 1405.16 | 768.35 | 585.50 | 3.53x (88.1%) | 4.63x (57.8%) | 5.31x |
| **DeepChain_60** (Span-bound) | 60 | CP | 537.21 | 415.70 | 417.59 | 430.69 | 1.29x (32.2%) | 1.25x (15.6%) | 1.33x |
| **RealCppBuild** (`cl.exe` + `link.exe`) | 21 | CP | 28301.66 | 16145.12 | 9948.46 | **8526.69** | **2.84x** (71.1%) | **3.32x** (41.5%) | 15.4x |

### Visual Performance Analysis

#### 1. Parallel Speedup ($S_p = T_1 / T_p$) vs. Thread Count
![Speedup Comparison](docs/benchmarks/speedup_comparison.png)

#### 2. Execution Time Scaling ($T_p$)
![Execution Time Scaling](docs/benchmarks/execution_time_scaling.png)

#### 3. Parallel Efficiency ($E_p = S_p / p$)
![Parallel Efficiency](docs/benchmarks/parallel_efficiency.png)

### Key Experimental Takeaways
1. **Near-Linear Scaling on Wide & Large DAGs**: On `LargeScale_500` (500 tasks), wall-clock time dropped from **2,720 ms -> 389 ms** (**6.99x speedup, 87.4% parallel efficiency** at 8 threads), confirming minimal synchronization overhead from atomic in-degree tracking.
2. **Critical-Path Priority Outperforms FIFO**: On `RandomIrregular_250` with uneven task durations, bottom-level Critical-Path scheduling beat FIFO by **6.1% at 4 threads** (721 ms vs. 768 ms) and came within **0.2% of the theoretical DAG span lower bound** ($T_8 = 566.6\text{ ms}$ vs. $T_\infty = 565.5\text{ ms}$).
3. **Critical-Path Bound (Amdahl / Span Limit)**: `DeepChain_60` ($S_{\max} = 1.33\times$) plateaus at **1.29x** regardless of added threads, demonstrating why no scheduler can beat $T_p \ge \max(T_1/p, T_\infty)$.
4. **Real Multi-File C++ Compilation**: Compiling 18 real C++20 modules and linking with MSVC dropped from **28.30 s -> 8.53 s** (**3.32x speedup**), with efficiency tapering at 8 threads due to OS process-creation overhead, disk I/O contention, and the serial link barrier.

---

## 7. Project Structure

```text
PBTD/
├── CMakeLists.txt                     # Cross-platform C++20 CMake build
├── build.ps1                          # One-click Windows MSVC build & test script
├── include/minimake/                  # Public C++20 headers
│   ├── task.hpp                       # Task, TaskGraph, ExecutionResult models
│   ├── json_parser.hpp                # Zero-dependency JSON parser
│   ├── build_parser.hpp               # JSON & Minifile parser
│   ├── validator.hpp                  # 3-color DFS cycle detector & validator
│   ├── workload.hpp                   # Command / CPU-kernel / Sleep executor
│   ├── scheduler.hpp                  # Sequential & Parallel DAG schedulers
│   ├── profiler.hpp                   # Critical path DP, Gantt, JSON/Trace/DOT export
│   └── dag_generator.hpp              # Synthetic DAG generator (5 topologies)
├── src/                               # Implementation & CLI/Benchmark entry points
├── tests/test_suite.cpp               # 11 unit & multi-threaded stress tests
├── examples/                          # Sample JSON, Minifile, Cycle demo, & 18-module C++ project
├── scripts/plot_benchmarks.py         # Matplotlib chart generator
└── docs/benchmarks/                   # Raw CSV data, DOT/Trace exports, & PNG charts
```
