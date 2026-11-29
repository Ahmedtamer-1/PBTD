#pragma once

#include "minimake/task.hpp"
#include <stdexcept>
#include <string>

namespace minimake {

class BuildParseError : public std::runtime_error {
public:
    explicit BuildParseError(const std::string& msg) : std::runtime_error(msg) {}
};

class BuildParser {
public:
    // Auto-detects format by extension (.json vs Makefile-like) or content inspection
    static TaskGraph parse_file(const std::string& filepath);

    // Explicitly parse JSON build specification
    static TaskGraph parse_json_string(const std::string& content);

    // Explicitly parse Makefile-like specification (Minifile)
    // Syntax:
    //   VAR = value              (variable definition, expanded via $(VAR))
    //   target: dep1 dep2        (task rule)
    //       <shell command>      (indented with tab or 2+ spaces)
    //       @cpu 50              (optional CPU-bound simulated workload in ms)
    //       @sleep 50            (optional sleep workload in ms)
    //       @est 50              (optional estimated duration hint in ms)
    //       @desc Description    (optional human description)
    static TaskGraph parse_minifile_string(const std::string& content);
};

} // namespace minimake
