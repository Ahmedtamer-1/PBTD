#include "minimake/dag_generator.hpp"
#include "minimake/json_parser.hpp"

#include <algorithm>
#include <fstream>
#include <iomanip>
#include <random>
#include <sstream>

namespace minimake {

std::string DagGenerator::topology_name(DagTopology topo) {
    switch (topo) {
        case DagTopology::WideForkJoin:    return "WideForkJoin";
        case DagTopology::LayeredDiamond:  return "LayeredDiamond";
        case DagTopology::RandomIrregular: return "RandomIrregular";
        case DagTopology::BalancedTree:    return "BalancedTree";
        case DagTopology::DeepChain:       return "DeepChain";
    }
    return "Unknown";
}

TaskGraph DagGenerator::generate(const DagGenConfig& config) {
    TaskGraph graph;
    size_t n = std::max<size_t>(3, config.num_tasks);
    graph.project_name = topology_name(config.topology) + " (" + std::to_string(n) + " tasks)";

    std::mt19937 rng(config.seed);
    std::uniform_real_distribution<double> work_dist(config.min_work_ms, config.max_work_ms);

    auto make_task = [&](const std::string& name, double custom_ms = -1.0) {
        Task t;
        t.name = name;
        t.workload_type = config.workload_type;
        t.workload_ms = (custom_ms >= 0.0) ? custom_ms : work_dist(rng);
        t.estimated_ms = t.workload_ms;
        return t;
    };

    switch (config.topology) {
        case DagTopology::WideForkJoin: {
            // 1 setup root -> (n-2) independent parallel branches -> 1 link/package sink
            graph.add_task(make_task("init_env", config.min_work_ms));
            std::vector<std::string> mid_names;
            for (size_t i = 1; i + 1 < n; ++i) {
                std::ostringstream oss;
                oss << "compile_" << std::setw(3) << std::setfill('0') << i;
                Task t = make_task(oss.str());
                t.dependencies.push_back("init_env");
                mid_names.push_back(t.name);
                graph.add_task(std::move(t));
            }
            Task sink = make_task("link_final", config.min_work_ms);
            sink.dependencies = std::move(mid_names);
            graph.add_task(std::move(sink));
            break;
        }

        case DagTopology::LayeredDiamond: {
            // Alternating wide compilation layers and narrow synchronization/module-link stages
            size_t num_layers = std::max<size_t>(3, config.layers);
            std::vector<std::vector<std::string>> layers(num_layers);

            // Distribute tasks across layers: start(1), wide middle layers, end(1)
            layers[0].push_back("configure");
            graph.add_task(make_task("configure", config.min_work_ms));

            size_t remaining = n - 2;
            size_t mid_layers = num_layers - 2;
            size_t task_counter = 1;

            for (size_t L = 1; L <= mid_layers; ++L) {
                size_t count = remaining / (mid_layers - L + 1);
                if (count < 1) count = 1;
                // Make every other layer slightly narrower (e.g., library archive / lint barrier)
                if (mid_layers >= 3 && L % 2 == 0 && count > 8) {
                    count = std::max<size_t>(4, count / 3);
                }
                if (L == mid_layers) count = remaining;
                remaining -= count;

                for (size_t j = 0; j < count; ++j) {
                    std::ostringstream oss;
                    oss << "L" << L << "_task_" << std::setw(3) << std::setfill('0') << task_counter++;
                    Task t = make_task(oss.str());

                    // Connect to 1..3 parents from previous layer
                    const auto& prev = layers[L - 1];
                    if (prev.size() <= 2) {
                        t.dependencies = prev;
                    } else {
                        std::uniform_int_distribution<size_t> pdist(0, prev.size() - 1);
                        size_t k_parents = std::min<size_t>(prev.size(), 2 + (j % 2));
                        for (size_t k = 0; k < k_parents; ++k) {
                            std::string dep = prev[(j + k * 3 + pdist(rng)) % prev.size()];
                            if (std::find(t.dependencies.begin(), t.dependencies.end(), dep) ==
                                t.dependencies.end()) {
                                t.dependencies.push_back(dep);
                            }
                        }
                    }

                    layers[L].push_back(t.name);
                    graph.add_task(std::move(t));
                }
            }

            Task sink = make_task("package_release", config.min_work_ms);
            sink.dependencies = layers[num_layers - 2];
            layers[num_layers - 1].push_back(sink.name);
            graph.add_task(std::move(sink));
            break;
        }

        case DagTopology::RandomIrregular: {
            // Strictly forward edges i -> j (i < j) guarantee acyclicity; uneven durations
            std::bernoulli_distribution edge_dist(std::clamp(config.edge_density, 0.01, 0.5));
            std::uniform_real_distribution<double> skew_dist(0.0, 1.0);

            for (size_t i = 0; i < n; ++i) {
                std::ostringstream oss;
                oss << "job_" << std::setw(3) << std::setfill('0') << i;
                // Bimodal/uneven task durations to stress dynamic load balancing
                double dur = work_dist(rng);
                if (skew_dist(rng) < 0.15) dur *= 2.0; // Occasional heavy compilation unit
                Task t = make_task(oss.str(), dur);

                // Restrict lookback window to keep depth realistic and parallelism meaningful
                size_t window = std::min<size_t>(i, 24);
                size_t start_p = i - window;
                size_t added = 0;
                for (size_t p = start_p; p < i; ++p) {
                    if (edge_dist(rng) && added < 4) {
                        t.dependencies.push_back(graph.tasks[p].name);
                        ++added;
                    }
                }
                graph.add_task(std::move(t));
            }
            break;
        }

        case DagTopology::BalancedTree: {
            // Binary reduction tree (leaves execute in parallel, merge upwards to root sink)
            // Build bottom-up: node i has children 2*i+1 and 2*i+2 as dependencies
            std::vector<Task> nodes(n);
            for (size_t i = 0; i < n; ++i) {
                std::ostringstream oss;
                oss << "node_" << std::setw(3) << std::setfill('0') << i;
                nodes[i] = make_task(oss.str());
            }
            for (size_t i = 0; i < n; ++i) {
                size_t left = 2 * i + 1;
                size_t right = 2 * i + 2;
                if (left < n) nodes[i].dependencies.push_back(nodes[left].name);
                if (right < n) nodes[i].dependencies.push_back(nodes[right].name);
            }
            // Add leaves first for clean readability
            for (size_t i = n; i-- > 0;) {
                graph.add_task(std::move(nodes[i]));
            }
            break;
        }

        case DagTopology::DeepChain: {
            // Long critical chain with small side branches (demonstrates Amdahl/critical-path bound)
            for (size_t i = 0; i < n; ++i) {
                std::ostringstream oss;
                oss << "step_" << std::setw(3) << std::setfill('0') << i;
                Task t = make_task(oss.str());
                if (i > 0) {
                    // 75% strictly chained, 25% short side-branches off previous node
                    if (i % 4 == 3 && i >= 2) {
                        t.dependencies.push_back(graph.tasks[i - 2].name);
                    } else {
                        t.dependencies.push_back(graph.tasks[i - 1].name);
                    }
                }
                graph.add_task(std::move(t));
            }
            break;
        }
    }

    graph.build_edges();
    return graph;
}

void DagGenerator::save_as_json(const TaskGraph& graph, const std::string& filepath) {
    std::ofstream ofs(filepath);
    if (!ofs.is_open()) return;

    ofs << std::fixed << std::setprecision(2);
    ofs << "{\n";
    ofs << "  \"project\": \"" << json_escape(graph.project_name) << "\",\n";
    ofs << "  \"tasks\": [\n";
    for (size_t i = 0; i < graph.tasks.size(); ++i) {
        const auto& t = graph.tasks[i];
        ofs << "    {\n";
        ofs << "      \"name\": \"" << json_escape(t.name) << "\",\n";
        ofs << "      \"workload_type\": \"" << workload_type_to_string(t.workload_type) << "\",\n";
        if (!t.command.empty()) {
            ofs << "      \"command\": \"" << json_escape(t.command) << "\",\n";
        }
        ofs << "      \"workload_ms\": " << t.workload_ms << ",\n";
        ofs << "      \"deps\": [";
        for (size_t j = 0; j < t.dependencies.size(); ++j) {
            if (j > 0) ofs << ", ";
            ofs << "\"" << json_escape(t.dependencies[j]) << "\"";
        }
        ofs << "]\n";
        ofs << "    }";
        if (i + 1 < graph.tasks.size()) ofs << ",";
        ofs << "\n";
    }
    ofs << "  ]\n";
    ofs << "}\n";
}

} // namespace minimake
