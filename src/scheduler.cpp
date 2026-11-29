#include "minimake/scheduler.hpp"
#include "minimake/validator.hpp"
#include "minimake/workload.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <iostream>
#include <memory>
#include <mutex>
#include <queue>
#include <stdexcept>
#include <thread>
#include <unordered_set>

namespace minimake {

namespace {

// Compute bottom-level (longest remaining path from node u to any sink)
// Used by Critical-Path (Hu / HEFT-style) priority scheduling to prioritize bottleneck chains.
std::vector<double> compute_bottom_levels(const TaskGraph& graph,
                                          const std::vector<size_t>& topo_order) {
    size_t n = graph.size();
    std::vector<double> blevel(n, 0.0);

    for (auto it = topo_order.rbegin(); it != topo_order.rend(); ++it) {
        size_t u = *it;
        double self_weight = graph.tasks[u].estimated_ms > 0.0
                                 ? graph.tasks[u].estimated_ms
                                 : (graph.tasks[u].workload_ms > 0.0 ? graph.tasks[u].workload_ms : 1.0);
        double max_child = 0.0;
        for (size_t v : graph.dependents[u]) {
            if (blevel[v] > max_child) max_child = blevel[v];
        }
        blevel[u] = self_weight + max_child;
    }
    return blevel;
}

} // namespace

TaskGraph ParallelScheduler::extract_target_subgraph(const TaskGraph& graph,
                                                     const std::string& target_name) {
    auto it = graph.name_to_index.find(target_name);
    if (it == graph.name_to_index.end()) {
        throw std::runtime_error("Target not found in build graph: '" + target_name + "'");
    }

    // BFS backwards along dependencies from target_name
    std::unordered_set<size_t> needed;
    std::queue<size_t> q;
    q.push(it->second);
    needed.insert(it->second);

    while (!q.empty()) {
        size_t v = q.front();
        q.pop();
        for (const auto& dep_name : graph.tasks[v].dependencies) {
            auto dep_it = graph.name_to_index.find(dep_name);
            if (dep_it != graph.name_to_index.end() && needed.insert(dep_it->second).second) {
                q.push(dep_it->second);
            }
        }
    }

    TaskGraph sub;
    sub.project_name = graph.project_name + " [target: " + target_name + "]";
    for (size_t i = 0; i < graph.size(); ++i) {
        if (needed.count(i) > 0) {
            sub.add_task(graph.tasks[i]);
        }
    }
    sub.build_edges();
    return sub;
}

ExecutionResult ParallelScheduler::run_sequential(const TaskGraph& graph,
                                                  const SchedulerConfig& config) {
    ExecutionResult result;
    result.threads_used = 1;
    result.policy_name = "sequential";
    size_t n = graph.size();
    result.records.resize(n);

    if (n == 0) {
        return result;
    }

    TaskGraph copy = graph;
    ValidationResult val = GraphValidator::validate(copy);
    if (!val.valid) {
        result.success = false;
        result.error_message = val.format_errors();
        return result;
    }

    // Pre-calibrate CPU kernel outside timing window if any task uses CpuWork
    for (const auto& t : copy.tasks) {
        if (t.workload_type == WorkloadType::CpuWork) {
            WorkloadExecutor::calibrate_cpu_kernel();
            break;
        }
    }

    for (size_t i = 0; i < n; ++i) {
        result.records[i].task_index = i;
        result.records[i].task_name = copy.tasks[i].name;
        result.records[i].worker_id = 0;
        result.records[i].status = TaskStatus::Pending;
    }

    std::vector<bool> skipped(n, false);
    auto wall_start = std::chrono::steady_clock::now();

    for (size_t u : val.topological_order) {
        if (skipped[u]) {
            result.records[u].status = TaskStatus::Skipped;
            result.skipped_count++;
            continue;
        }

        const Task& task = copy.tasks[u];
        auto t0 = std::chrono::steady_clock::now();
        WorkloadResult wr = WorkloadExecutor::execute(task, config.dry_run, config.capture_output);
        auto t1 = std::chrono::steady_clock::now();

        auto& rec = result.records[u];
        rec.worker_id = 0;
        rec.start_ms = std::chrono::duration<double, std::milli>(t0 - wall_start).count();
        rec.end_ms = std::chrono::duration<double, std::milli>(t1 - wall_start).count();
        rec.duration_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        rec.exit_code = wr.exit_code;
        rec.output = std::move(wr.output);
        result.total_task_work_ms += rec.duration_ms;

        if (wr.exit_code == 0) {
            rec.status = TaskStatus::Completed;
            result.completed_count++;
            if (config.verbose) {
                std::cout << "[Seq] DONE " << task.name << " (" << rec.duration_ms << " ms)\n";
            }
        } else {
            rec.status = TaskStatus::Failed;
            result.failed_count++;
            result.success = false;
            if (result.error_message.empty()) {
                result.error_message = "Task '" + task.name + "' failed with exit code " +
                                       std::to_string(wr.exit_code);
            }
            if (config.verbose) {
                std::cerr << "[Seq] FAIL " << task.name << " (exit " << wr.exit_code << ")\n";
            }

            if (!config.keep_going) {
                for (size_t idx = 0; idx < n; ++idx) {
                    if (result.records[idx].status == TaskStatus::Pending) {
                        result.records[idx].status = TaskStatus::Skipped;
                        result.skipped_count++;
                    }
                }
                break;
            } else {
                // Mark transitive dependents of failed task as skipped
                std::queue<size_t> sq;
                for (size_t dep : copy.dependents[u]) {
                    if (!skipped[dep]) {
                        skipped[dep] = true;
                        sq.push(dep);
                    }
                }
                while (!sq.empty()) {
                    size_t curr = sq.front();
                    sq.pop();
                    for (size_t nxt : copy.dependents[curr]) {
                        if (!skipped[nxt]) {
                            skipped[nxt] = true;
                            sq.push(nxt);
                        }
                    }
                }
            }
        }
    }

    auto wall_end = std::chrono::steady_clock::now();
    result.total_wall_ms = std::chrono::duration<double, std::milli>(wall_end - wall_start).count();
    return result;
}

ExecutionResult ParallelScheduler::run_parallel(const TaskGraph& graph,
                                                const SchedulerConfig& config) {
    int num_threads = std::max(1, config.num_threads);
    ExecutionResult result;
    result.threads_used = num_threads;
    result.policy_name = (config.policy == SchedulingPolicy::CriticalPath)
                             ? "parallel-critical-path"
                             : "parallel-fifo";

    size_t n = graph.size();
    result.records.resize(n);
    if (n == 0) {
        return result;
    }

    TaskGraph copy = graph;
    ValidationResult val = GraphValidator::validate(copy);
    if (!val.valid) {
        result.success = false;
        result.error_message = val.format_errors();
        return result;
    }

    // Pre-calibrate CPU kernel outside timing window if any task uses CpuWork
    for (const auto& t : copy.tasks) {
        if (t.workload_type == WorkloadType::CpuWork) {
            WorkloadExecutor::calibrate_cpu_kernel();
            break;
        }
    }

    for (size_t i = 0; i < n; ++i) {
        result.records[i].task_index = i;
        result.records[i].task_name = copy.tasks[i].name;
        result.records[i].status = TaskStatus::Pending;
    }

    // Compute bottom-level priorities for Critical-Path scheduling
    std::vector<double> blevel = compute_bottom_levels(copy, val.topological_order);

    // Atomic in-degree table (one atomic int per task node)
    auto in_degree = std::make_unique<std::atomic<int>[]>(n);
    for (size_t i = 0; i < n; ++i) {
        in_degree[i].store(static_cast<int>(copy.prerequisites[i].size()), std::memory_order_relaxed);
    }

    // Thread-safe ready queue (supports both FIFO and Critical-Path priority queue)
    struct PriorityItem {
        double priority;
        size_t index;
        bool operator<(const PriorityItem& other) const {
            if (priority != other.priority) return priority < other.priority;
            return index > other.index; // Deterministic tie-break
        }
    };

    std::queue<size_t> fifo_queue;
    std::priority_queue<PriorityItem> prio_queue;
    bool use_priority = (config.policy == SchedulingPolicy::CriticalPath);

    auto push_ready_unlocked = [&](size_t idx) {
        if (use_priority) {
            prio_queue.push(PriorityItem{blevel[idx], idx});
        } else {
            fifo_queue.push(idx);
        }
    };

    auto ready_empty_unlocked = [&]() -> bool {
        return use_priority ? prio_queue.empty() : fifo_queue.empty();
    };

    auto pop_ready_unlocked = [&]() -> size_t {
        if (use_priority) {
            size_t idx = prio_queue.top().index;
            prio_queue.pop();
            return idx;
        }
        size_t idx = fifo_queue.front();
        fifo_queue.pop();
        return idx;
    };

    // Seed ready queue with all tasks whose initial in-degree is 0
    for (size_t i = 0; i < n; ++i) {
        if (in_degree[i].load(std::memory_order_relaxed) == 0) {
            push_ready_unlocked(i);
        }
    }

    std::mutex queue_mutex;
    std::mutex log_mutex;
    std::condition_variable cv;
    bool done = false;

    std::atomic<size_t> remaining_tasks{n};
    std::atomic<bool> abort_requested{false};
    std::vector<bool> marked_skipped(n, false);

    auto wall_start = std::chrono::steady_clock::now();

    auto worker_fn = [&](int worker_id) {
        while (true) {
            size_t u = 0;
            {
                std::unique_lock<std::mutex> lock(queue_mutex);
                cv.wait(lock, [&]() { return !ready_empty_unlocked() || done; });

                if (done || (abort_requested.load(std::memory_order_acquire) && !config.keep_going)) {
                    return;
                }
                if (ready_empty_unlocked()) {
                    continue;
                }
                u = pop_ready_unlocked();
            }

            const Task& task = copy.tasks[u];
            auto t0 = std::chrono::steady_clock::now();
            WorkloadResult wr = WorkloadExecutor::execute(task, config.dry_run, config.capture_output);
            auto t1 = std::chrono::steady_clock::now();

            // Each task index u is executed by at most one worker -> safe write to result.records[u]
            auto& rec = result.records[u];
            rec.worker_id = worker_id;
            rec.start_ms = std::chrono::duration<double, std::milli>(t0 - wall_start).count();
            rec.end_ms = std::chrono::duration<double, std::milli>(t1 - wall_start).count();
            rec.duration_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
            rec.exit_code = wr.exit_code;
            rec.output = std::move(wr.output);

            if (wr.exit_code == 0) {
                rec.status = TaskStatus::Completed;
                if (config.verbose) {
                    std::lock_guard<std::mutex> lg(log_mutex);
                    std::cout << "[W" << worker_id << "] DONE " << task.name
                              << " (" << rec.duration_ms << " ms)\n";
                }

                // Atomically decrement in-degree of all dependent child tasks
                std::vector<size_t> newly_ready;
                for (size_t v : copy.dependents[u]) {
                    int prev = in_degree[v].fetch_sub(1, std::memory_order_acq_rel);
                    if (prev == 1) {
                        newly_ready.push_back(v);
                    }
                }

                size_t rem_after = remaining_tasks.fetch_sub(1, std::memory_order_acq_rel) - 1;

                if (!newly_ready.empty() || rem_after == 0) {
                    std::lock_guard<std::mutex> lock(queue_mutex);
                    if (!done) {
                        for (size_t v : newly_ready) {
                            if (!marked_skipped[v]) {
                                push_ready_unlocked(v);
                            }
                        }
                        if (rem_after == 0) {
                            done = true;
                            cv.notify_all();
                        } else if (newly_ready.size() == 1) {
                            cv.notify_one();
                        } else {
                            cv.notify_all();
                        }
                    }
                }
            } else {
                rec.status = TaskStatus::Failed;
                if (config.verbose) {
                    std::lock_guard<std::mutex> lg(log_mutex);
                    std::cerr << "[W" << worker_id << "] FAIL " << task.name
                              << " (exit " << wr.exit_code << ")\n";
                }

                std::lock_guard<std::mutex> lock(queue_mutex);
                result.success = false;
                if (result.error_message.empty()) {
                    result.error_message = "Task '" + task.name + "' failed with exit code " +
                                           std::to_string(wr.exit_code);
                }

                if (!config.keep_going) {
                    abort_requested.store(true, std::memory_order_release);
                    done = true;
                    cv.notify_all();
                    return;
                } else {
                    // Mark all transitive descendants as skipped so remaining_tasks reaches 0 cleanly
                    size_t newly_skipped_count = 0;
                    std::queue<size_t> sq;
                    for (size_t dep : copy.dependents[u]) {
                        if (!marked_skipped[dep]) {
                            marked_skipped[dep] = true;
                            result.records[dep].status = TaskStatus::Skipped;
                            newly_skipped_count++;
                            sq.push(dep);
                        }
                    }
                    while (!sq.empty()) {
                        size_t curr = sq.front();
                        sq.pop();
                        for (size_t nxt : copy.dependents[curr]) {
                            if (!marked_skipped[nxt]) {
                                marked_skipped[nxt] = true;
                                result.records[nxt].status = TaskStatus::Skipped;
                                newly_skipped_count++;
                                sq.push(nxt);
                            }
                        }
                    }
                    size_t dec = 1 + newly_skipped_count;
                    size_t rem_after = remaining_tasks.fetch_sub(dec, std::memory_order_acq_rel) - dec;
                    if (rem_after == 0) {
                        done = true;
                        cv.notify_all();
                    }
                }
            }
        }
    };

    // Spawn worker thread pool
    std::vector<std::thread> workers;
    workers.reserve(static_cast<size_t>(num_threads));
    for (int w = 0; w < num_threads; ++w) {
        workers.emplace_back(worker_fn, w);
    }
    for (auto& th : workers) {
        th.join();
    }

    auto wall_end = std::chrono::steady_clock::now();
    result.total_wall_ms = std::chrono::duration<double, std::milli>(wall_end - wall_start).count();

    // Aggregate final counts and total task work
    for (auto& rec : result.records) {
        if (rec.status == TaskStatus::Pending) {
            rec.status = TaskStatus::Skipped;
        }
        if (rec.status == TaskStatus::Completed) {
            result.completed_count++;
            result.total_task_work_ms += rec.duration_ms;
        } else if (rec.status == TaskStatus::Failed) {
            result.failed_count++;
            result.total_task_work_ms += rec.duration_ms;
        } else if (rec.status == TaskStatus::Skipped) {
            result.skipped_count++;
        }
    }

    return result;
}

} // namespace minimake
