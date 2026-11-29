#include "minimake/validator.hpp"

#include <algorithm>
#include <functional>
#include <sstream>
#include <stdexcept>

namespace minimake {

size_t TaskGraph::add_task(Task task) {
    if (name_to_index.count(task.name) > 0) {
        throw std::runtime_error("Duplicate task name: " + task.name);
    }
    size_t idx = tasks.size();
    name_to_index[task.name] = idx;
    tasks.push_back(std::move(task));
    return idx;
}

void TaskGraph::build_edges() {
    size_t n = tasks.size();
    dependents.assign(n, {});
    prerequisites.assign(n, {});

    for (size_t v = 0; v < n; ++v) {
        for (const auto& dep_name : tasks[v].dependencies) {
            auto it = name_to_index.find(dep_name);
            if (it == name_to_index.end()) continue;
            size_t u = it->second;
            // Deduplicate edges in case a task lists the same dependency twice
            auto& prereqs = prerequisites[v];
            if (std::find(prereqs.begin(), prereqs.end(), u) == prereqs.end()) {
                prereqs.push_back(u);
                dependents[u].push_back(v);
            }
        }
    }
}

std::string ValidationResult::format_errors() const {
    std::ostringstream oss;
    for (size_t i = 0; i < errors.size(); ++i) {
        if (i > 0) oss << "\n";
        oss << "  [ERROR] " << errors[i];
    }
    return oss.str();
}

ValidationResult GraphValidator::validate(TaskGraph& graph) {
    ValidationResult res;
    size_t n = graph.size();

    // 1. Check for missing dependencies
    for (size_t i = 0; i < n; ++i) {
        const auto& task = graph.tasks[i];
        for (const auto& dep : task.dependencies) {
            if (graph.name_to_index.find(dep) == graph.name_to_index.end()) {
                res.valid = false;
                std::string entry = task.name + " -> " + dep;
                res.missing_deps.push_back(entry);
                res.errors.push_back("Missing dependency: task '" + task.name +
                                     "' depends on undefined target '" + dep + "'");
            }
        }
    }

    if (!res.valid) {
        return res;
    }

    // 2. Build adjacency lists
    graph.build_edges();

    // 3. 3-color DFS for Cycle Detection + Topological Sort (post-order)
    // Color: 0 = White (unvisited), 1 = Gray (in current recursion stack), 2 = Black (finished)
    std::vector<int> color(n, 0);
    std::vector<size_t> dfs_stack;
    std::vector<size_t> post_order;
    post_order.reserve(n);

    std::function<bool(size_t)> dfs = [&](size_t u) -> bool {
        color[u] = 1;
        dfs_stack.push_back(u);

        for (size_t v : graph.dependents[u]) {
            if (color[v] == 1) {
                // Back-edge detected: reconstruct exact cycle path v -> ... -> u -> v
                res.valid = false;
                res.has_cycle = true;
                auto it = std::find(dfs_stack.begin(), dfs_stack.end(), v);
                std::ostringstream cycle_str;
                for (; it != dfs_stack.end(); ++it) {
                    res.cycle_path.push_back(graph.tasks[*it].name);
                    cycle_str << graph.tasks[*it].name << " -> ";
                }
                res.cycle_path.push_back(graph.tasks[v].name);
                cycle_str << graph.tasks[v].name;
                res.errors.push_back("Circular dependency detected: " + cycle_str.str());
                return false;
            }
            if (color[v] == 0) {
                if (!dfs(v)) return false;
            }
        }

        dfs_stack.pop_back();
        color[u] = 2;
        post_order.push_back(u);
        return true;
    };

    for (size_t i = 0; i < n; ++i) {
        if (color[i] == 0) {
            if (!dfs(i)) {
                return res;
            }
        }
    }

    // Reverse post-order of dependency-to-dependent edges yields a valid topological order
    std::reverse(post_order.begin(), post_order.end());
    res.topological_order = std::move(post_order);
    return res;
}

} // namespace minimake
