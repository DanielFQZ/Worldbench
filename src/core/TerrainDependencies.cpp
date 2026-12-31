#include "TerrainWater.h"
#include "World.h"
#include <cmath>

namespace wb {
static QRect affectedArea(const World &world, const Command &command) {
    QRect area = command.heightArea;
    auto column = [&](int x, int z) {
        const QRect point(x, z, 1, 1);
        area = area.isEmpty() ? point : area.united(point);
    };
    for (const auto &change : command.heights)
        column(world.originX + change.index % world.width, world.originZ + change.index / world.width);
    for (const auto &change : command.cells) {
        if ((change.before < 0 || change.terrainBefore) && (change.after < 0 || change.terrainAfter))
            continue;
        int x, y, z;
        world.decode(change.key, x, y, z);
        column(x, z);
    }
    if (command.layersAfter && command.layersBefore)
        for (int direction : {0, 1}) {
            const auto &from = direction ? *command.layersAfter : *command.layersBefore;
            const auto &to = direction ? *command.layersBefore : *command.layersAfter;
            for (const auto &layer : from) {
                const auto other = std::find_if(to.begin(), to.end(),
                    [&](const auto &v) { return v.id == layer.id; });
                if (!layer.enabled || (other != to.end() && other->enabled &&
                    (other->deltas == layer.deltas || *other->deltas == *layer.deltas))) continue;
                for (const auto &[index, value] : *layer.deltas)
                    column(world.originX + index % world.width, world.originZ + index / world.width);
            }
        }
    if (command.terrainAfter) {
        for (int direction = 0; direction < 2; ++direction) {
            const auto *list = direction ? command.terrainAfter.get() : command.terrainBefore.get();
            const auto *other = direction ? command.terrainBefore.get() : command.terrainAfter.get();
            if (list)
                for (size_t n = 0; n < list->size(); ++n) {
                    const auto &instance = (*list)[n];
                    if (other && n < other->size() && instance == (*other)[n])
                        continue;
                    if (instance.enabled && !instance.libraryOnly) {
                        // QRect's right and bottom are inclusive. An aligned terrain
                        // can still sample at its maximum local X and Z.
                        auto bounds = instance.bounds().toAlignedRect().adjusted(0, 0, 1, 1);
                        area = area.isEmpty() ? bounds : area.united(bounds);
                    }
                }
        }
    }
    return area;
}
QRect terrainChangeArea(const World &world, const Command &command) {
    if (command.terrainAfter) {
        // Keep the full rebuild for cross-instance dependencies, where the
        // changed terrain's footprint need not bound the affected PCG output.
        const auto &state = world.creation;
        if (command.creationAfter || command.seaAfter || command.themeAfter ||
            !state.waterNodes.empty() || !state.roadNodes.empty() || !state.presets.empty() ||
            std::any_of(state.volumes.begin(), state.volumes.end(),
                        [](const auto &volume) { return !volume.sourceId.isEmpty(); }))
            return {};
    }
    return affectedArea(world, command);
}
bool creationAffectedByTerrain(const World &world, const Command &command) {
    if (hasGraphTerrain(world.heights.instances,world.seaLevel) ||
        (command.terrainBefore && hasGraphTerrain(*command.terrainBefore,world.seaLevel)) ||
        (command.terrainAfter && hasGraphTerrain(*command.terrainAfter,world.seaLevel)))
        return true;
    if (command.seaAfter)
        return true; // Water avoidance and shoreline materials affect generated placement.
    if (command.environmentAfter)
        return false;
    if (command.creationAfter || command.themeAfter)
        return true;
    if (command.editsAfter &&
        (command.editsBefore ? command.editsBefore->heights == command.editsAfter->heights
                             : command.editsAfter->heights.empty()))
        return false; // Instance-owned brush voxels, like legacy terrain voxels, compose below generated
                      // assets.
    QRect area = affectedArea(world, command);
    if (area.isEmpty())
        return false;
    // Slope filters read adjacent heights. A scattered object may sample ground
    // anywhere in its footprint, including beyond its candidate/volume bounds.
    area.adjust(-1, -1, 1, 1);
    for (const auto &volume : world.creation.volumes) {
        if (!volume.enabled || !volume.visible)
            continue;
        const auto *graph = libraryGraph(world.creation, volume.graphId);
        if (!graph || !graph->enabled)
            continue;
        int scatterHalo = 0, maxScale = 1;
        for (const auto &node : graph->nodes)
            if (node.type == "output_scatter") {
                const int low = std::clamp(node.parameters["minScale"].toInt(1), 1, 8);
                maxScale = std::max(maxScale, std::clamp(node.parameters["maxScale"].toInt(1), low, 8));
            }
        const auto referenced = scatterReferences(*graph);
        for (const auto &asset : world.creation.assets)
            if (referenced.contains(asset.id))
                scatterHalo =
                    std::max(scatterHalo,
                             int(std::ceil(maxScale * std::max({std::abs(asset.pivot.x()),
                                                                std::abs(asset.width - asset.pivot.x()),
                                                                std::abs(asset.pivot.z()),
                                                                std::abs(asset.depth - asset.pivot.z())}))) +
                                 2);
        if (volume.scope!="polygon" || volume.footprint()
                .adjusted(-scatterHalo, -scatterHalo, scatterHalo, scatterHalo)
                .intersects(area))
            return true;
    }
    for (const auto &placement : world.creation.presets) {
        if (!placement.enabled)
            continue;
        const auto found = std::find_if(world.creation.assets.begin(), world.creation.assets.end(),
                                        [&](const auto &asset) { return asset.id == placement.assetId; });
        if (found == world.creation.assets.end() || found->placement == "ignore" ||
            (found->placement != "cave" && (found->isOpen() || found->groundBlend == 0)))
            continue;
        QRectF bounds;
        const auto matrix = placementMatrix(placement);
        for (int corner = 0; corner < 8; ++corner) {
            auto local = QVector3D(corner & 1 ? found->width : 0, corner & 2 ? found->height : 0,
                                   corner & 4 ? found->depth : 0) -
                         found->pivot;
            const auto p = matrix.map(local);
            const QRectF point(p.x(), p.z(), .001, .001);
            bounds = bounds.isEmpty() ? point : bounds.united(point);
        }
        if (bounds.adjusted(-1, -1, 1, 1).intersects(area))
            return true;
    }
    for (const auto &n:world.creation.waterNodes) if (n.enabled && (n.basin || n.excludeSea)) return true;
    if (roadAffected(world, area)) return true;
    if (!waterFootprint(world.creation, area).isEmpty()) return true;
    return false;
}
} // namespace wb
