#pragma once

namespace wb {
class HeightField;

// Keep the discrete placement column and the continuous height used for
// colour matching together. A voxel can sit half a block off the slope.
struct SurfaceElevation {
    double level;
    int block;
};
SurfaceElevation surfaceElevation(const HeightField &field, int index);
} // namespace wb
