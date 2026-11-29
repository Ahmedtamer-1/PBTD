#pragma once

#include "minimake/task.hpp"
#include <cstdint>
#include <string>

namespace minimake {

enum class DagTopology {
    WideForkJoin,     // Root -> many parallel branches -> join sink
    LayeredDiamond,   // Multi-stage build pipeline with alternating wide/narrow layers
    RandomIrregular,  // Random DAG with irregular edges and uneven task durations
    BalancedTree,     // Reduction tree (e.g., compile -> static libs -> link)
    DeepChain         // Mostly sequential chain (tests critical-path bottleneck)
};

struct DagGenConfig {
    DagTopology topology = DagTopology::LayeredDiamond;
    size_t num_tasks = 100;
    double min_work_ms = 5.0;
    double max_work_ms = 25.0;
    WorkloadType workload_type = WorkloadType::CpuWork;
    uint32_t seed = 42;
    double edge_density = 0.08; // Used by RandomIrregular
    size_t layers = 5;          // Used by LayeredDiamond
};

class DagGenerator {
public:
    static TaskGraph generate(const DagGenConfig& config);
    static std::string topology_name(DagTopology topo);
    static void save_as_json(const TaskGraph& graph, const std::string& filepath);
};

} // namespace minimake
