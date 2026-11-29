#include "modules.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numeric>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace demo_proj {

namespace {

template <typename T, size_t K>
T poly_fold(const std::vector<T>& data, T seed) {
    std::array<T, K> coeffs{};
    for (size_t j = 0; j < K; ++j) {
        coeffs[j] = static_cast<T>((j + 12) * 31 + 7);
    }
    T acc = seed;
    for (const auto& v : data) {
        T term = v;
        for (size_t j = 0; j < K; ++j) {
            acc ^= (term * coeffs[j]) + (acc << 5) + (acc >> 2);
            term = (term * 131) + static_cast<T>(j + 1);
        }
    }
    return acc;
}

} // namespace

uint64_t compute_module_12(int n) {
    std::vector<uint64_t> vals(static_cast<size_t>(std::max(1, n)));
    std::iota(vals.begin(), vals.end(), static_cast<uint64_t>(12 * 100));
    std::transform(vals.begin(), vals.end(), vals.begin(), [](uint64_t x) {
        return (x * x + 204) ^ (x >> 3);
    });
    std::sort(vals.begin(), vals.end());

    std::unordered_map<uint64_t, uint64_t> hist;
    for (auto v : vals) {
        hist[v % 97] += v;
    }

    std::map<std::string, uint64_t> ordered;
    for (const auto& [k, v] : hist) {
        std::ostringstream oss;
        oss << "m12_" << k;
        ordered[oss.str()] = v;
    }

    uint64_t total = poly_fold<uint64_t, 6>(vals, 11964);
    for (const auto& [key, val] : ordered) {
        total ^= val + static_cast<uint64_t>(key.size());
    }
    return total;
}

} // namespace demo_proj
