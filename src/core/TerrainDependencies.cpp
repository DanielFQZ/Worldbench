#include "World.h"
#include <cmath>

namespace wb {
bool creationAffectedByTerrain(const World &world, const Command &command) {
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
    QRect area = command.heightArea;
    auto column = [&](int x, int z) {
        const QRect point(x, z, 1, 1);
        area = area.isEmpty() ? point : area.united(point);
    };
    for (const auto &change : command.heights)
        column(world.originX + change.index % world.width, world.originZ + change.index / world.width);
    for (const auto &change : command.cells) {
        // Terrain brush overrides compose below generated objects. Only explicit
        // block edits can change a scatter candidate's collision acceptance.
        if (change.terrainBefore && change.terrainAfter)
            continue;
        if ((change.before < 0 || change.terrainBefore) && (change.after < 0 || change.terrainAfter))
            continue;
        int x, y, z;
        world.decode(change.key, x, y, z);
        column(x, z);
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
                        auto bounds = instance.bounds().toAlignedRect();
                        area = area.isEmpty() ? bounds : area.united(bounds);
                    }
                }
        }
    }
    if (command.layersAfter) {
        for (const auto *list : {command.layersBefore.get(), command.layersAfter.get()})
            if (list)
                for (const auto &layer : *list)
                    for (const auto &[index, value] : *layer.deltas)
                        column(world.originX + index % world.width, world.originZ + index / world.width);
    }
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
        if (volume.footprint()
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
    for (const auto &edge : world.creation.roadEdges) {
        if (!edge.enabled || edge.bridge || edge.tunnel)
            continue;
        for (const auto &p : buildRoadPolyline(world.creation.roadNodes, edge, .5f))
            if (area.intersects(
                    QRectF(p.x() - edge.width, p.z() - edge.width, edge.width * 2 + 1, edge.width * 2 + 1)
                        .toAlignedRect()))
                return true;
    }
    return false;
}
} // namespace wb
