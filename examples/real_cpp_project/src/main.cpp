#include "modules.hpp"
#include <iostream>

int main() {
    uint64_t checksum = demo_proj::aggregate_all(64);
    std::cout << demo_proj::project_summary() << " | checksum=" << checksum << "\n";
    return 0;
}
