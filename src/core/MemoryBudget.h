#pragma once
#include <algorithm>
#include <cstdint>

namespace wb {
uint64_t physicalMemoryBytes();
uint64_t graphicsMemoryBudget(void *d3d11Device);
struct InteropBudget {
    uint64_t geometry, textures;
};
// DXGI usage already includes both renderers, the ray scene and other windows
// in this process. Only divide *additional* headroom. Never evict the current
// complete frame just because Windows revised its budget.
inline InteropBudget interopBudget(uint64_t dedicated, uint64_t budget, uint64_t usage,
                                   uint64_t geometry, uint64_t textures) {
    constexpr uint64_t mib = 1ull << 20;
    if (!budget) {
        const auto conservative = dedicated ? dedicated / 8 : 1536 * mib;
        return {std::max(geometry, std::min(1536 * mib, conservative)),
                std::max(textures, std::min(512 * mib, dedicated ? dedicated / 16 : 512 * mib))};
    }
    const auto capacity = dedicated ? std::min(dedicated, budget) : budget;
    const auto reserve = std::min(1024 * mib, capacity / 8);
    const auto free = capacity - std::min(capacity, usage);
    const auto growth = free - std::min(free, reserve);
    // Keep space for Qt's own complete frame, render targets and acceleration structures.
    const auto texCap = std::min(1536 * mib, capacity / 8);
    const auto texGrowth = std::min(growth / 4, texCap - std::min(texCap, textures));
    const auto geoCap = capacity / 2;
    const auto geoGrowth = std::min(growth - texGrowth, geoCap - std::min(geoCap, geometry));
    return {geometry + geoGrowth, textures + texGrowth};
}
// The live world owns its own rasters. Bound additional immutable versions
// retained for undo, including the smaller, non-raster command payloads.
inline uint64_t terrainHistoryBudget(uint64_t terrainBytes) {
    return std::clamp<uint64_t>(terrainBytes / 32, 32ull << 20, 256ull << 20);
}
inline uint64_t terrainMemoryBudget(uint64_t physical, int percent) {
    // Detection failure retains a bounded fallback and is shown explicitly in UI.
    if (!physical)
        return 512ull * 1024 * 1024;
    percent = std::clamp(percent, 5, 80);
    return physical / 100 * percent + physical % 100 * percent / 100;
}
} // namespace wb
