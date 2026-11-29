#include "modules.hpp"
#include <sstream>

namespace demo_proj {

uint64_t aggregate_all(int n) {
    uint64_t sum = 0;
    sum ^= compute_module_01(n) + 1ULL;
    sum ^= compute_module_02(n) + 2ULL;
    sum ^= compute_module_03(n) + 3ULL;
    sum ^= compute_module_04(n) + 4ULL;
    sum ^= compute_module_05(n) + 5ULL;
    sum ^= compute_module_06(n) + 6ULL;
    sum ^= compute_module_07(n) + 7ULL;
    sum ^= compute_module_08(n) + 8ULL;
    sum ^= compute_module_09(n) + 9ULL;
    sum ^= compute_module_10(n) + 10ULL;
    sum ^= compute_module_11(n) + 11ULL;
    sum ^= compute_module_12(n) + 12ULL;
    sum ^= compute_module_13(n) + 13ULL;
    sum ^= compute_module_14(n) + 14ULL;
    sum ^= compute_module_15(n) + 15ULL;
    sum ^= compute_module_16(n) + 16ULL;
    return sum;
}

std::string project_summary() {
    std::ostringstream oss;
    oss << "Demo C++ Project (16 parallel modules)";
    return oss.str();
}

} // namespace demo_proj
