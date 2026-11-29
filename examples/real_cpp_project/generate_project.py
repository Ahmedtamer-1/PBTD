#!/usr/bin/env python3
"""
Generates a real multi-file C++20 project (16 computation modules + aggregator + main)
and corresponding Mini-Make build graphs (build_msvc.json for Windows MSVC and
build_gcc.json for GCC/Clang) to benchmark genuine parallel C++ compilation.
"""

import json
import os

ROOT = os.path.dirname(os.path.abspath(__file__))
INC_DIR = os.path.join(ROOT, "include")
SRC_DIR = os.path.join(ROOT, "src")
NUM_MODULES = 16


def main():
    os.makedirs(INC_DIR, exist_ok=True)
    os.makedirs(SRC_DIR, exist_ok=True)

    # Shared header
    header_lines = [
        "#pragma once",
        "#include <cstdint>",
        "#include <string>",
        "#include <vector>",
        "",
        "namespace demo_proj {",
        "",
    ]
    for i in range(1, NUM_MODULES + 1):
        header_lines.append(f"uint64_t compute_module_{i:02d}(int n);")
    header_lines += [
        "uint64_t aggregate_all(int n);",
        "std::string project_summary();",
        "",
        "} // namespace demo_proj",
        "",
    ]
    with open(os.path.join(INC_DIR, "modules.hpp"), "w", encoding="utf-8") as f:
        f.write("\n".join(header_lines))

    # 16 real C++ modules with non-trivial STL template instantiation so compilation is authentic
    for i in range(1, NUM_MODULES + 1):
        cpp = f"""#include "modules.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numeric>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace demo_proj {{

namespace {{

template <typename T, size_t K>
T poly_fold(const std::vector<T>& data, T seed) {{
    std::array<T, K> coeffs{{}};
    for (size_t j = 0; j < K; ++j) {{
        coeffs[j] = static_cast<T>((j + {i}) * 31 + 7);
    }}
    T acc = seed;
    for (const auto& v : data) {{
        T term = v;
        for (size_t j = 0; j < K; ++j) {{
            acc ^= (term * coeffs[j]) + (acc << 5) + (acc >> 2);
            term = (term * 131) + static_cast<T>(j + 1);
        }}
    }}
    return acc;
}}

}} // namespace

uint64_t compute_module_{i:02d}(int n) {{
    std::vector<uint64_t> vals(static_cast<size_t>(std::max(1, n)));
    std::iota(vals.begin(), vals.end(), static_cast<uint64_t>({i} * 100));
    std::transform(vals.begin(), vals.end(), vals.begin(), [](uint64_t x) {{
        return (x * x + {i * 17}) ^ (x >> 3);
    }});
    std::sort(vals.begin(), vals.end());

    std::unordered_map<uint64_t, uint64_t> hist;
    for (auto v : vals) {{
        hist[v % 97] += v;
    }}

    std::map<std::string, uint64_t> ordered;
    for (const auto& [k, v] : hist) {{
        std::ostringstream oss;
        oss << "m{i:02d}_" << k;
        ordered[oss.str()] = v;
    }}

    uint64_t total = poly_fold<uint64_t, {(i % 5) + 4}>(vals, {i * 997});
    for (const auto& [key, val] : ordered) {{
        total ^= val + static_cast<uint64_t>(key.size());
    }}
    return total;
}}

}} // namespace demo_proj
"""
        with open(os.path.join(SRC_DIR, f"mod_{i:02d}.cpp"), "w", encoding="utf-8") as f:
            f.write(cpp)

    # Aggregator module
    agg_calls = "\n".join([f"    sum ^= compute_module_{i:02d}(n) + {i}ULL;" for i in range(1, NUM_MODULES + 1)])
    agg_cpp = f"""#include "modules.hpp"
#include <sstream>

namespace demo_proj {{

uint64_t aggregate_all(int n) {{
    uint64_t sum = 0;
{agg_calls}
    return sum;
}}

std::string project_summary() {{
    std::ostringstream oss;
    oss << "Demo C++ Project ({NUM_MODULES} parallel modules)";
    return oss.str();
}}

}} // namespace demo_proj
"""
    with open(os.path.join(SRC_DIR, "aggregator.cpp"), "w", encoding="utf-8") as f:
        f.write(agg_cpp)

    # Main entry point
    main_cpp = """#include "modules.hpp"
#include <iostream>

int main() {
    uint64_t checksum = demo_proj::aggregate_all(64);
    std::cout << demo_proj::project_summary() << " | checksum=" << checksum << "\\n";
    return 0;
}
"""
    with open(os.path.join(SRC_DIR, "main.cpp"), "w", encoding="utf-8") as f:
        f.write(main_cpp)

    # Generate MSVC build_msvc.json (paths relative to repo root so it can run cleanly from repo root)
    rel_base = "examples\\real_cpp_project"
    out_dir = f"{rel_base}\\build_out"
    msvc_tasks = [
        {
            "name": "prepare_out_dir",
            "description": "Create build output directory",
            "workload_type": "command",
            "command": f"if not exist {out_dir} mkdir {out_dir}",
            "deps": [],
            "estimated_ms": 15,
        }
    ]
    obj_files = []
    compile_task_names = []
    for i in range(1, NUM_MODULES + 1):
        tname = f"compile_mod_{i:02d}"
        obj = f"{out_dir}\\mod_{i:02d}.obj"
        obj_files.append(obj)
        compile_task_names.append(tname)
        msvc_tasks.append({
            "name": tname,
            "workload_type": "command",
            "command": f"cl /nologo /std:c++20 /O2 /EHsc /c /I{rel_base}\\include {rel_base}\\src\\mod_{i:02d}.cpp /Fo{obj}",
            "deps": ["prepare_out_dir"],
            "estimated_ms": 220,
        })

    for extra in ["aggregator", "main"]:
        tname = f"compile_{extra}"
        obj = f"{out_dir}\\{extra}.obj"
        obj_files.append(obj)
        compile_task_names.append(tname)
        msvc_tasks.append({
            "name": tname,
            "workload_type": "command",
            "command": f"cl /nologo /std:c++20 /O2 /EHsc /c /I{rel_base}\\include {rel_base}\\src\\{extra}.cpp /Fo{obj}",
            "deps": ["prepare_out_dir"],
            "estimated_ms": 180,
        })

    msvc_tasks.append({
        "name": "link_demo_app",
        "description": "Link all compiled object files into executable",
        "workload_type": "command",
        "command": f"link /nologo /OUT:{out_dir}\\demo_app.exe " + " ".join(obj_files),
        "deps": compile_task_names,
        "estimated_ms": 120,
    })
    msvc_tasks.append({
        "name": "run_smoke_test",
        "description": "Execute compiled binary to verify build output",
        "workload_type": "command",
        "command": f"{out_dir}\\demo_app.exe",
        "deps": ["link_demo_app"],
        "estimated_ms": 30,
    })

    with open(os.path.join(ROOT, "build_msvc.json"), "w", encoding="utf-8") as f:
        json.dump({
            "project": "Real 18-Module C++20 Build (MSVC)",
            "tasks": msvc_tasks
        }, f, indent=2)

    # Generate POSIX GCC/Clang build_gcc.json as well for cross-platform reproducibility
    rel_posix = "examples/real_cpp_project"
    out_posix = f"{rel_posix}/build_out"
    gcc_tasks = [
        {
            "name": "prepare_out_dir",
            "workload_type": "command",
            "command": f"mkdir -p {out_posix}",
            "deps": [],
            "estimated_ms": 10,
        }
    ]
    gcc_objs = []
    for i in range(1, NUM_MODULES + 1):
        tname = f"compile_mod_{i:02d}"
        obj = f"{out_posix}/mod_{i:02d}.o"
        gcc_objs.append(obj)
        gcc_tasks.append({
            "name": tname,
            "workload_type": "command",
            "command": f"g++ -std=c++20 -O2 -I{rel_posix}/include -c {rel_posix}/src/mod_{i:02d}.cpp -o {obj}",
            "deps": ["prepare_out_dir"],
            "estimated_ms": 220,
        })
    for extra in ["aggregator", "main"]:
        tname = f"compile_{extra}"
        obj = f"{out_posix}/{extra}.o"
        gcc_objs.append(obj)
        gcc_tasks.append({
            "name": tname,
            "workload_type": "command",
            "command": f"g++ -std=c++20 -O2 -I{rel_posix}/include -c {rel_posix}/src/{extra}.cpp -o {obj}",
            "deps": ["prepare_out_dir"],
            "estimated_ms": 180,
        })
    gcc_tasks.append({
        "name": "link_demo_app",
        "workload_type": "command",
        "command": f"g++ -O2 " + " ".join(gcc_objs) + f" -o {out_posix}/demo_app",
        "deps": compile_task_names,
        "estimated_ms": 100,
    })
    gcc_tasks.append({
        "name": "run_smoke_test",
        "workload_type": "command",
        "command": f"./{out_posix}/demo_app",
        "deps": ["link_demo_app"],
        "estimated_ms": 20,
    })
    with open(os.path.join(ROOT, "build_gcc.json"), "w", encoding="utf-8") as f:
        json.dump({
            "project": "Real 18-Module C++20 Build (GCC)",
            "tasks": gcc_tasks
        }, f, indent=2)

    print(f"Generated {NUM_MODULES + 2} C++ source files + build_msvc.json + build_gcc.json")


if __name__ == "__main__":
    main()
