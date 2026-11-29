#include "minimake/build_parser.hpp"
#include "minimake/json_parser.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>
#include <unordered_map>

namespace minimake {

namespace {

std::string trim(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) ++start;
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
    return s.substr(start, end - start);
}

std::string to_lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::vector<std::string> split_whitespace(const std::string& s) {
    std::istringstream iss(s);
    std::vector<std::string> tokens;
    std::string tok;
    while (iss >> tok) tokens.push_back(tok);
    return tokens;
}

std::string expand_variables(const std::string& line,
                             const std::unordered_map<std::string, std::string>& vars) {
    std::string result;
    result.reserve(line.size());
    for (size_t i = 0; i < line.size(); ++i) {
        if (line[i] == '$' && i + 1 < line.size() && line[i + 1] == '(') {
            size_t close = line.find(')', i + 2);
            if (close != std::string::npos) {
                std::string key = line.substr(i + 2, close - (i + 2));
                auto it = vars.find(key);
                if (it != vars.end()) {
                    result += it->second;
                }
                i = close;
                continue;
            }
        }
        result.push_back(line[i]);
    }
    return result;
}

WorkloadType parse_workload_type(const std::string& s) {
    std::string low = to_lower(s);
    if (low == "cpu" || low == "cpu_work" || low == "compute") return WorkloadType::CpuWork;
    if (low == "sleep" || low == "sim" || low == "simulated") return WorkloadType::Sleep;
    if (low == "command" || low == "cmd" || low == "shell") return WorkloadType::Command;
    throw BuildParseError("Unknown workload_type: '" + s + "' (expected 'command', 'cpu', or 'sleep')");
}

} // namespace

TaskGraph BuildParser::parse_file(const std::string& filepath) {
    std::ifstream ifs(filepath);
    if (!ifs.is_open()) {
        throw BuildParseError("Cannot open build file: " + filepath);
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    std::string content = oss.str();

    std::string low_path = to_lower(filepath);
    bool looks_json = (low_path.size() >= 5 && low_path.substr(low_path.size() - 5) == ".json");
    if (!looks_json) {
        std::string trimmed = trim(content);
        if (!trimmed.empty() && trimmed.front() == '{') {
            looks_json = true;
        }
    }

    if (looks_json) {
        return parse_json_string(content);
    }
    return parse_minifile_string(content);
}

TaskGraph BuildParser::parse_json_string(const std::string& content) {
    JsonValue root;
    try {
        root = parse_json(content);
    } catch (const JsonParseError& e) {
        throw BuildParseError(std::string("JSON syntax error: ") + e.what());
    }

    if (!root.is_object()) {
        throw BuildParseError("Build JSON root must be an object");
    }

    TaskGraph graph;
    if (root.has_key("project") && root.at("project").is_string()) {
        graph.project_name = root.at("project").as_string();
    } else if (root.has_key("name") && root.at("name").is_string()) {
        graph.project_name = root.at("name").as_string();
    }

    // Optional variable substitution map in JSON
    std::unordered_map<std::string, std::string> vars;
    if (root.has_key("variables") && root.at("variables").is_object()) {
        for (const auto& [k, v] : root.at("variables").as_object()) {
            if (v.is_string()) vars[k] = v.as_string();
        }
    }

    if (!root.has_key("tasks")) {
        throw BuildParseError("Build JSON must contain a 'tasks' array or object");
    }

    const JsonValue& tasks_val = root.at("tasks");

    auto parse_task_object = [&](const std::string& fallback_name, const JsonValue& obj) {
        if (!obj.is_object()) {
            throw BuildParseError("Each task definition must be a JSON object");
        }
        Task t;
        if (obj.has_key("name") && obj.at("name").is_string()) {
            t.name = obj.at("name").as_string();
        } else if (obj.has_key("id") && obj.at("id").is_string()) {
            t.name = obj.at("id").as_string();
        } else {
            t.name = fallback_name;
        }

        if (t.name.empty()) {
            throw BuildParseError("Task is missing a non-empty 'name'");
        }
        if (graph.name_to_index.count(t.name) > 0) {
            throw BuildParseError("Duplicate task definition: '" + t.name + "'");
        }

        if (obj.has_key("description") && obj.at("description").is_string()) {
            t.description = obj.at("description").as_string();
        }

        // Dependencies: supports "deps" or "dependencies"
        const JsonValue* deps_val = nullptr;
        if (obj.has_key("deps")) deps_val = &obj.at("deps");
        else if (obj.has_key("dependencies")) deps_val = &obj.at("dependencies");

        if (deps_val != nullptr) {
            if (!deps_val->is_array()) {
                throw BuildParseError("Task '" + t.name + "' dependencies must be an array of strings");
            }
            for (const auto& d : deps_val->as_array()) {
                if (!d.is_string()) {
                    throw BuildParseError("Task '" + t.name + "' has non-string dependency");
                }
                t.dependencies.push_back(d.as_string());
            }
        }

        if (obj.has_key("command") && obj.at("command").is_string()) {
            t.command = expand_variables(obj.at("command").as_string(), vars);
        } else if (obj.has_key("cmd") && obj.at("cmd").is_string()) {
            t.command = expand_variables(obj.at("cmd").as_string(), vars);
        }

        if (obj.has_key("workload_ms") && obj.at("workload_ms").is_number()) {
            t.workload_ms = obj.at("workload_ms").as_number();
        }
        if (obj.has_key("estimated_ms") && obj.at("estimated_ms").is_number()) {
            t.estimated_ms = obj.at("estimated_ms").as_number();
        }

        if (obj.has_key("workload_type") && obj.at("workload_type").is_string()) {
            t.workload_type = parse_workload_type(obj.at("workload_type").as_string());
        } else if (t.command.empty() && t.workload_ms > 0.0) {
            t.workload_type = WorkloadType::CpuWork;
        } else {
            t.workload_type = WorkloadType::Command;
        }

        if (t.estimated_ms <= 0.0 && t.workload_ms > 0.0) {
            t.estimated_ms = t.workload_ms;
        }

        graph.add_task(std::move(t));
    };

    if (tasks_val.is_array()) {
        for (const auto& item : tasks_val.as_array()) {
            parse_task_object("", item);
        }
    } else if (tasks_val.is_object()) {
        for (const auto& [name, item] : tasks_val.as_object()) {
            parse_task_object(name, item);
        }
    } else {
        throw BuildParseError("'tasks' must be a JSON array or object");
    }

    return graph;
}

TaskGraph BuildParser::parse_minifile_string(const std::string& content) {
    TaskGraph graph;
    graph.project_name = "Minifile Build";

    std::unordered_map<std::string, std::string> vars;
    std::istringstream iss(content);
    std::string raw_line;
    int line_num = 0;

    bool has_current = false;
    Task current_task;
    std::vector<std::string> current_cmds;

    auto flush_current = [&]() {
        if (!has_current) return;
        if (!current_cmds.empty()) {
            std::ostringstream joined;
            for (size_t i = 0; i < current_cmds.size(); ++i) {
                if (i > 0) joined << " && ";
                joined << current_cmds[i];
            }
            current_task.command = joined.str();
        }
        if (current_task.estimated_ms <= 0.0 && current_task.workload_ms > 0.0) {
            current_task.estimated_ms = current_task.workload_ms;
        }
        if (graph.name_to_index.count(current_task.name) > 0) {
            throw BuildParseError("Duplicate target '" + current_task.name + "' in Minifile");
        }
        graph.add_task(std::move(current_task));
        current_task = Task{};
        current_cmds.clear();
        has_current = false;
    };

    while (std::getline(iss, raw_line)) {
        ++line_num;
        if (!raw_line.empty() && raw_line.back() == '\r') {
            raw_line.pop_back();
        }

        // Check for recipe / indented line BEFORE trimming
        bool is_indented = (!raw_line.empty() && (raw_line[0] == '\t' ||
                            (raw_line.size() >= 2 && raw_line[0] == ' ' && raw_line[1] == ' ')));

        std::string trimmed = trim(raw_line);
        if (trimmed.empty()) continue;

        // Comment or project metadata comment
        if (trimmed[0] == '#') {
            std::string meta = trim(trimmed.substr(1));
            if (meta.rfind("@project", 0) == 0) {
                graph.project_name = trim(meta.substr(8));
            }
            continue;
        }

        if (is_indented) {
            if (!has_current) {
                throw BuildParseError("Indented recipe on line " + std::to_string(line_num) +
                                      " without a preceding target rule");
            }
            std::string expanded = expand_variables(trimmed, vars);
            if (expanded.rfind("@cpu", 0) == 0) {
                std::string val = trim(expanded.substr(4));
                current_task.workload_type = WorkloadType::CpuWork;
                current_task.workload_ms = std::stod(val);
            } else if (expanded.rfind("@sleep", 0) == 0) {
                std::string val = trim(expanded.substr(6));
                current_task.workload_type = WorkloadType::Sleep;
                current_task.workload_ms = std::stod(val);
            } else if (expanded.rfind("@est", 0) == 0) {
                std::string val = trim(expanded.substr(4));
                current_task.estimated_ms = std::stod(val);
            } else if (expanded.rfind("@desc", 0) == 0) {
                current_task.description = trim(expanded.substr(5));
            } else {
                current_task.workload_type = WorkloadType::Command;
                current_cmds.push_back(expanded);
            }
            continue;
        }

        // Non-indented line: either variable assignment (VAR = value) or target rule (target: dep1 dep2)
        size_t colon_pos = trimmed.find(':');
        size_t eq_pos = trimmed.find('=');

        if (eq_pos != std::string::npos && (colon_pos == std::string::npos || eq_pos < colon_pos)) {
            flush_current();
            std::string var_name = trim(trimmed.substr(0, eq_pos));
            std::string var_val = expand_variables(trim(trimmed.substr(eq_pos + 1)), vars);
            if (var_name.empty()) {
                throw BuildParseError("Empty variable name on line " + std::to_string(line_num));
            }
            vars[var_name] = var_val;
            continue;
        }

        if (colon_pos != std::string::npos) {
            flush_current();
            std::string target_name = trim(expand_variables(trimmed.substr(0, colon_pos), vars));
            std::string deps_str = trim(expand_variables(trimmed.substr(colon_pos + 1), vars));
            if (target_name.empty()) {
                throw BuildParseError("Empty target name on line " + std::to_string(line_num));
            }
            current_task = Task{};
            current_task.name = target_name;
            current_task.dependencies = split_whitespace(deps_str);
            has_current = true;
            continue;
        }

        throw BuildParseError("Unrecognized syntax on line " + std::to_string(line_num) + ": " + trimmed);
    }

    flush_current();
    return graph;
}

} // namespace minimake
