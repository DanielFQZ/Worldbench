#pragma once
#include "HeightDeltas.h"
#include "VoxelPages.h"
#include <algorithm>
#include <cmath>

namespace wb {
// Instance-local, immutable-by-sharing payload. The PNG is never modified.
// Grid dimensions are fixed at the first edit; changing the instance footprint
// scales the edit grid together with the source, without resampling its data.
struct TerrainEdits {
    int width, depth;
    HeightDeltas heights;
    VoxelPages<uint32_t> cells;
    int minimum = 0, maximum = 0;
    TerrainEdits(int w, int d) : width(w), depth(d), cells(w, d) {}
    double sample(double u, double v) const {
        const double x = std::clamp(u, 0., 1.) * (width - 1), z = std::clamp(v, 0., 1.) * (depth - 1);
        const int ix = int(x), iz = int(z), nx = std::min(ix + 1, width - 1),
                  nz = std::min(iz + 1, depth - 1);
        return std::lerp(
            std::lerp(double(heights.get(iz * width + ix)), double(heights.get(iz * width + nx)), x - ix),
            std::lerp(double(heights.get(nz * width + ix)), double(heights.get(nz * width + nx)), x - ix),
            z - iz);
    }
    void updateBounds() {
        minimum = heights.minimum();
        maximum = heights.maximum();
    }
    bool operator==(const TerrainEdits &o) const {
        return width == o.width && depth == o.depth && heights == o.heights && cells == o.cells;
    }
};
} // namespace wb
