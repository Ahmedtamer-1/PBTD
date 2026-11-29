#!/usr/bin/env python3
"""
Generates high-DPI benchmark visualization charts from Mini-Make CSV results:
  1. speedup_comparison.png      (Actual Speedup S_p vs Ideal Linear & Theoretical Critical-Path Limit)
  2. execution_time_scaling.png  (Wall-Clock Time T_p across 1, 2, 4, 8 threads)
  3. parallel_efficiency.png     (Parallel Efficiency E_p = S_p / p across workloads)
"""

import csv
import os
import sys
from collections import defaultdict
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt


def load_rows(csv_path):
    suites = defaultdict(list)
    with open(csv_path, "r", newline="", encoding="utf-8") as f:
        reader = csv.DictReader(f)
        for row in reader:
            suites[row["suite"]].append({
                "topology": row["topology"],
                "tasks": int(row["tasks"]),
                "policy": row["policy"],
                "threads": int(row["threads"]),
                "wall_ms": float(row["wall_ms"]),
                "seq_ms": float(row["seq_ms"]),
                "critical_path_ms": float(row["critical_path_ms"]),
                "speedup": float(row["speedup"]),
                "smax": float(row["theoretical_max_speedup"]),
                "efficiency_pct": float(row["efficiency_pct"]),
            })
    for k in suites:
        suites[k].sort(key=lambda r: r["threads"])
    return suites


def main():
    if len(sys.argv) < 3:
        print("Usage: plot_benchmarks.py <benchmark_results.csv> <output_dir>")
        sys.exit(1)

    csv_path = sys.argv[1]
    out_dir = sys.argv[2]
    os.makedirs(out_dir, exist_ok=True)
    suites = load_rows(csv_path)

    plt.style.use("seaborn-v0_8-whitegrid")

    primary_suites = [
        ("WideForkJoin_100", "Wide Fork-Join (100 tasks)", "#1f77b4", "o"),
        ("LayeredDiamond_150", "Layered Diamond (150 tasks)", "#ff7f0e", "s"),
        ("RandomIrregular_250_CP", "Random Irregular (250 tasks, CP)", "#2ca02c", "^"),
        ("BalancedTree_127", "Balanced Tree (127 tasks)", "#9467bd", "D"),
        ("LargeScale_500", "Large-Scale DAG (500 tasks)", "#d62728", "P"),
        ("DeepChain_60", "Deep Chain (60 tasks, CP-bound)", "#7f7f7f", "x"),
        ("RealCppBuild", "Real C++ Compilation (20 units)", "#17becf", "*"),
    ]
    available = [s for s in primary_suites if s[0] in suites]
    all_threads = sorted({r["threads"] for rows in suites.values() for r in rows})

    # 1. Speedup vs Threads (with Ideal Linear reference)
    fig, ax = plt.subplots(figsize=(9.5, 5.8), dpi=160)
    ax.plot(all_threads, all_threads, linestyle="--", color="#222222", linewidth=1.6, label="Ideal Linear Speedup (S_p = p)")

    for key, label, color, marker in available:
        rows = suites[key]
        xs = [r["threads"] for r in rows]
        ys = [r["speedup"] for r in rows]
        smax = rows[0]["smax"]
        ax.plot(xs, ys, marker=marker, linewidth=2.2, markersize=7, color=color,
                label=f"{label}  (S_max={smax:.1f}x)")

    ax.set_title("Mini-Make Parallel Speedup (S_p = T_1 / T_p) vs. Thread Count", fontsize=13, fontweight="bold", pad=12)
    ax.set_xlabel("CPU Worker Threads (p)", fontsize=11)
    ax.set_ylabel("Speedup (S_p)", fontsize=11)
    ax.set_xticks(all_threads)
    ax.set_ylim(bottom=0)
    ax.legend(loc="upper left", fontsize=8.5, frameon=True)
    fig.tight_layout()
    fig.savefig(os.path.join(out_dir, "speedup_comparison.png"))
    plt.close(fig)

    # 2. Execution Time Scaling (grouped bar chart for 1, 2, 4, 8 threads)
    fig, ax = plt.subplots(figsize=(10.5, 5.6), dpi=160)
    bar_suites = [s for s in available if s[0] != "DeepChain_60"]
    n_suites = len(bar_suites)
    n_threads = len(all_threads)
    width = 0.78 / max(1, n_threads)
    colors = ["#4e79a7", "#f28e2b", "#59a14f", "#e15759", "#76b7b2"]

    for ti, p in enumerate(all_threads):
        vals = []
        positions = []
        for si, (key, _, _, _) in enumerate(bar_suites):
            match = [r["wall_ms"] for r in suites[key] if r["threads"] == p]
            vals.append(match[0] if match else 0.0)
            positions.append(si + (ti - (n_threads - 1) / 2.0) * width)
        ax.bar(positions, vals, width=width * 0.92, color=colors[ti % len(colors)], label=f"{p} thread{'s' if p > 1 else ''}")

    ax.set_title("Execution Time (T_p) Across Thread Counts", fontsize=13, fontweight="bold", pad=12)
    ax.set_ylabel("Wall-Clock Time (ms) — Lower is Better", fontsize=11)
    ax.set_xticks(range(n_suites))
    ax.set_xticklabels([s[1].replace(" (", "\n(") for s in bar_suites], fontsize=8.5)
    ax.legend(title="Workers", fontsize=9)
    fig.tight_layout()
    fig.savefig(os.path.join(out_dir, "execution_time_scaling.png"))
    plt.close(fig)

    # 3. Parallel Efficiency (E_p = S_p / p)
    fig, ax = plt.subplots(figsize=(9.5, 5.5), dpi=160)
    ax.axhline(100.0, linestyle="--", color="#333333", linewidth=1.3, label="Ideal Efficiency (100%)")
    for key, label, color, marker in available:
        rows = suites[key]
        xs = [r["threads"] for r in rows]
        ys = [r["efficiency_pct"] for r in rows]
        ax.plot(xs, ys, marker=marker, linewidth=2.2, markersize=7, color=color, label=label)

    ax.set_title("Parallel Efficiency (E_p = S_p / p) Across DAG Topologies", fontsize=13, fontweight="bold", pad=12)
    ax.set_xlabel("CPU Worker Threads (p)", fontsize=11)
    ax.set_ylabel("Parallel Efficiency (%)", fontsize=11)
    ax.set_xticks(all_threads)
    ax.set_ylim(0, 112)
    ax.legend(loc="lower left", fontsize=8.5, frameon=True)
    fig.tight_layout()
    fig.savefig(os.path.join(out_dir, "parallel_efficiency.png"))
    plt.close(fig)

    print(f"Generated 3 charts in {out_dir}")


if __name__ == "__main__":
    main()
