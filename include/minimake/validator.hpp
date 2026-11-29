#pragma once

#include "minimake/task.hpp"
#include <string>
#include <vector>

namespace minimake {

struct ValidationResult {
    bool valid = true;
    bool has_cycle = false;
    std::vector<std::string> cycle_path;        // e.g. ["A", "B", "C", "A"]
    std::vector<std::string> missing_deps;      // "task -> missing_dep"
    std::vector<std::string> errors;
    std::vector<size_t> topological_order;      // Valid topological order if valid == true

    std::string format_errors() const;
};

class GraphValidator {
public:
    // Validates missing dependencies and runs 3-color DFS cycle detection.
    // Also builds graph edges and produces a topological ordering on success.
    static ValidationResult validate(TaskGraph& graph);
};

} // namespace minimake
