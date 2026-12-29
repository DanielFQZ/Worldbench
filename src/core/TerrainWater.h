#pragma once
#include "Heightmap.h"
#include <QJsonArray>
#include <algorithm>

namespace wb {
// Use a normal, inspectable UNORM16 channel. Only the explicit terminal
// in the built graph gives it physical meaning. A draft never moves water.
inline const QString riverDepthName=QStringLiteral("RiverDepth");

inline TerrainInstance::Image riverDepth(const TerrainInstance &t) {
    if (!t.enabled || t.libraryOnly || !t.image || t.inverted || t.rotationX || t.rotationZ)
        return {};
    const auto field=t.namedMasks.value(riverDepthName);
    if (!field) return {};
    for (const QJsonValue n:t.recipe["nodes"].toArray())
        if (n["type"]=="output_water_depth") return field;
    return {};
}

inline bool hasTerrainWater(const std::vector<TerrainInstance> &instances) {
    return std::any_of(instances.begin(),instances.end(),[](const auto &t){return bool(riverDepth(t));});
}
} // namespace wb
