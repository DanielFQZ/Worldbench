#pragma once
#include <algorithm>
#include <cstdint>

namespace wb {
uint64_t physicalMemoryBytes();
uint64_t graphicsMemoryBudget(void *d3d11Device);
inline uint64_t terrainMemoryBudget(uint64_t physical, int percent) {
    // Detection failure retains a bounded fallback and is shown explicitly in UI.
    if (!physical)
        return 512ull * 1024 * 1024;
    percent = std::clamp(percent, 5, 80);
    return physical / 100 * percent + physical % 100 * percent / 100;
}
} // namespace wb
