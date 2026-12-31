#pragma once
#include "Heightmap.h"
#include <algorithm>

namespace wb {
// Legacy graph terminal. This channel is data only, even for old projects.
inline const QString riverDepthName=QStringLiteral("RiverDepth");

inline bool graphTerrainActive(const TerrainInstance &t) {
    return t.enabled && !t.libraryOnly && t.opacity>0 && t.image && !t.recipe.isEmpty();
}
inline bool canCutBelowSea(const TerrainInstance &t,int sea) {
    if (sea<=-63 || !graphTerrainActive(t)) return false;
    if (t.inverted || t.rotationX || t.rotationZ || t.edits) return true;
    // Adding a non-negative field or taking a maximum cannot lower the base.
    if (t.blend==2 || t.blend==4) return false;
    return t.low+t.y < (t.blend==1 ? 0 : sea);
}
inline bool hasGraphTerrain(const std::vector<TerrainInstance> &instances,int sea) {
    return std::any_of(instances.begin(),instances.end(),[sea](const auto &t){return canCutBelowSea(t,sea);});
}
} // namespace wb
