#include "World.h"
#include <limits>
#include <stdexcept>

namespace wb {
namespace {
QRect projectedArea(const QMatrix4x4 &matrix, QVector3D low, QVector3D high) {
    double x0 = 1e30, z0 = 1e30, x1 = -1e30, z1 = -1e30;
    for (int c = 0; c < 8; ++c) {
        const auto p =
            matrix.map({c & 1 ? high.x() : low.x(), c & 2 ? high.y() : low.y(), c & 4 ? high.z() : low.z()});
        x0 = std::min(x0, double(p.x()));
        z0 = std::min(z0, double(p.z()));
        x1 = std::max(x1, double(p.x()));
        z1 = std::max(z1, double(p.z()));
    }
    return QRect(QPoint(int(std::floor(x0)) - 1, int(std::floor(z0)) - 1),
                 QPoint(int(std::ceil(x1)) + 1, int(std::ceil(z1)) + 1));
}
QMatrix4x4 editMatrix(const TerrainInstance &i, int width, int depth) {
    auto m = i.localToWorld();
    m.scale(std::max(1, i.width - 1) / float(std::max(1, width - 1)), 1,
            std::max(1, i.depth - 1) / float(std::max(1, depth - 1)));
    return m;
}
} // namespace
std::shared_ptr<const TerrainEdits> World::terrainEdits(const QString &target) const {
    if (target == "terrain-foundation")
        return heights.foundation;
    for (const auto &i : heights.instances)
        if (i.id == target && !i.libraryOnly)
            return i.edits;
    return {};
}
void World::setTerrainEdits(const QString &target, std::shared_ptr<const TerrainEdits> edits) {
    uint64_t cells = 0, bytes = 0;
    auto count = [&](const auto &payload) {
        if (payload) {
            cells += payload->cells.size();
            bytes += payload->heights.allocatedBytes();
        }
    };
    count(target == "terrain-foundation" ? edits : heights.foundation);
    for (const auto &i : heights.instances)
        count(i.id == target ? edits : i.edits);
    if (cells > 4ull * 1024 * 1024 || bytes > 512ull * 1024 * 1024)
        throw std::runtime_error("实例修改超过400万格/512 MiB高度页预算，未写入本次修改");
    if (target == "terrain-foundation") {
        heights.foundation = std::move(edits);
        return;
    }
    for (auto &i : heights.instances)
        if (i.id == target && !i.libraryOnly) {
            i.edits = std::move(edits);
            return;
        }
    throw std::runtime_error("绘制目标已不存在，未转移到其他地形层");
}
void World::refreshTerrainCells(QRect area) {
    const QRect worldArea(originX, originZ, width, depth);
    if (!area.isValid())
        area = worldArea;
    area = area.intersected(worldArea);
    if (area.isEmpty())
        return;
    struct Source {
        const TerrainEdits *edits = nullptr;
        QMatrix4x4 matrix, inverse;
        int minY = 320, maxY = -64;
        float worldMinY = 1e30f, worldMaxY = -1e30f;
    };
    std::vector<Source> sources(heights.instances.size() + 1);
    sources[0].edits = heights.foundation.get();
    sources[0].matrix.translate(float(originX), 0, float(originZ));
    for (size_t n = 0; n < heights.instances.size(); ++n) {
        const auto &i = heights.instances[n];
        if (!i.enabled || i.libraryOnly || (!heights.soloTarget.isEmpty() && heights.soloTarget != i.id))
            continue;
        sources[n + 1].edits = i.edits.get();
        if (i.edits)
            sources[n + 1].matrix = editMatrix(i, i.edits->width, i.edits->depth);
    }
    if (!heights.soloTarget.isEmpty() && heights.soloTarget != "terrain-foundation")
        sources[0].edits = nullptr;
    std::set<int> columns;
    for (auto &source : sources) {
        if (!source.edits || source.edits->cells.empty())
            continue;
        source.inverse = source.matrix.inverted();
        const auto &e = *source.edits;
        for (const auto &[pageId, page] : e.cells.pages()) {
            const int pagesX = (e.width + 15) / 16;
            const int pageX = pageId % pagesX * 16, pageZ = pageId / pagesX * 16;
            if (!projectedArea(
                     source.matrix, {pageX - .5f, -64.5f, pageZ - .5f},
                     {std::min(pageX + 16, e.width) - .5f, 319.5f, std::min(pageZ + 16, e.depth) - .5f})
                     .intersects(area))
                continue;
            int minX = e.width, minZ = e.depth, maxX = 0, maxZ = 0, minY = 320, maxY = -64;
            for (const auto &[key, block] : *page) {
                const int x = int(key % e.width), z = int(key / e.width % e.depth),
                          y = int(key / e.width / e.depth) - 64;
                minX = std::min(minX, x);
                maxX = std::max(maxX, x);
                minZ = std::min(minZ, z);
                maxZ = std::max(maxZ, z);
                minY = std::min(minY, y);
                maxY = std::max(maxY, y);
            }
            source.minY = std::min(source.minY, minY);
            source.maxY = std::max(source.maxY, maxY);
            for (int c = 0; c < 8; ++c) {
                const auto p = source.matrix.map(QVector3D(c & 1 ? maxX + .5f : minX - .5f,
                                                           c & 2 ? maxY + .5f : minY - .5f,
                                                           c & 4 ? maxZ + .5f : minZ - .5f));
                source.worldMinY = std::min(source.worldMinY, p.y());
                source.worldMaxY = std::max(source.worldMaxY, p.y());
            }
            const auto bounds = projectedArea(source.matrix, {minX - .5f, minY - .5f, minZ - .5f},
                                              {maxX + .5f, maxY + .5f, maxZ + .5f})
                                    .intersected(area);
            for (int z = bounds.top(); z <= bounds.bottom(); ++z)
                for (int x = bounds.left(); x <= bounds.right(); ++x) {
                    columns.insert(column(x, z));
                    if (columns.size() > 1048576)
                        throw std::runtime_error(
                            "实例方块投影超过单次100万列预算，请缩小缩放或拆分实例；原修改仍保留");
                }
        }
    }
    // Build a replacement off to the side: budget/allocation failure leaves the old cache intact.
    auto next = layerCells;
    if (area == worldArea)
        next = VoxelPages<Block>(width, depth);
    else {
        std::vector<uint64_t> remove;
        for (const auto &[pageId, page] : next.pages()) {
            const QRect pageArea(originX + pageId % chunksX() * 16, originZ + pageId / chunksX() * 16, 16,
                                 16);
            if (!area.intersects(pageArea))
                continue;
            for (const auto &[key, block] : *page) {
                int x, y, z;
                decode(key, x, y, z);
                if (area.contains(x, z))
                    remove.push_back(key);
            }
        }
        for (auto key : remove)
            next.erase(key);
    }
    for (int index : columns) {
        const int x = index % width + originX, z = index / width + originZ;
        double value =
            heights.rawBase(index) + (heights.foundation ? heights.foundation->heights.get(index) : 0);
        double ownerSurface = value;
        size_t owner = 0;
        if (!heights.soloTarget.isEmpty() && heights.soloTarget != "terrain-foundation")
            value = -63;
        for (size_t n = 0; n < heights.instances.size(); ++n) {
            const auto &i = heights.instances[n];
            if (i.libraryOnly || (!heights.soloTarget.isEmpty() && heights.soloTarget != i.id))
                continue;
            double surface, u, v, alpha;
            if (!i.surface(x, z, surface, u, v, alpha))
                continue;
            const bool owns = heights.soloTarget == i.id || i.blend <= 1 ||
                              (i.blend == 2 && surface >= value) || (i.blend == 3 && surface <= value) ||
                              (i.blend == 4 && surface >= value - i.blendSmoothness);
            if (owns) {
                owner = n + 1;
                ownerSurface = surface;
            }
            value = heights.soloTarget == i.id ? surface : i.apply(value, x, z);
        }
        const auto &source = sources[owner];
        if (!source.edits || source.edits->cells.empty())
            continue;
        const auto &e = *source.edits;
        const double offset = heights[index] - ownerSurface;
        // One column uses one selected owner. A lower layer's hole cannot cut an upper replace/max layer.
        if (source.worldMinY > source.worldMaxY)
            continue;
        const int firstY = std::max(MinY + 1, int(std::floor(source.worldMinY + offset)) - 1);
        const int lastY = std::min(MaxY - 1, int(std::ceil(source.worldMaxY + offset)) + 1);
        for (int y = firstY; y <= lastY; ++y) {
            const auto p = source.inverse.map({float(x), float(y - offset), float(z)});
            const int lx = int(std::lround(p.x())), ly = int(std::lround(p.y())),
                      lz = int(std::lround(p.z()));
            if (lx < 0 || lz < 0 || lx >= e.width || lz >= e.depth || ly < source.minY || ly > source.maxY)
                continue;
            const uint64_t localKey = (uint64_t(ly + 64) * e.depth + lz) * e.width + lx;
            if (const auto *cell = e.cells.get(localKey)) {
                next[key(x, y, z)] = *cell;
                if (next.size() > 4 * 1024 * 1024)
                    throw std::runtime_error("实例方块投影超过400万格预算，请减小缩放；原修改仍保留");
            }
        }
    }
    layerCells = std::move(next);
}
TerrainStroke::TerrainStroke(World &w, const QString &id) : world(w), target(id) {
    if (w.heights.layerIndex(id) >= 0) {
        legacy = true;
        if (!w.heights.layers[w.heights.layerIndex(id)].enabled)
            throw std::runtime_error("目标兼容雕刻层已隐藏");
        w.heights.activeLayer = id;
        stroke = std::make_unique<Stroke>(w);
        return;
    }
    foundation = id == "terrain-foundation";
    if (!foundation) {
        auto at = std::find_if(w.heights.instances.begin(), w.heights.instances.end(),
                               [&](const auto &i) { return i.id == id; });
        if (at == w.heights.instances.end() || at->libraryOnly || !at->enabled || at->opacity == 0)
            throw std::runtime_error("请选择一个可见的场景地形实例；库来源不能直接绘制");
        instance = *at;
    }
    before = w.terrainEdits(id);
    const int width = before ? before->width : foundation ? w.width : instance.width;
    const int depth = before ? before->depth : foundation ? w.depth : instance.depth;
    local.width = width;
    local.depth = depth;
    local.originX = foundation ? w.originX : 0;
    local.originZ = foundation ? w.originZ : 0;
    local.seaLevel = w.seaLevel;
    local.palette = w.palette;
    local.models = w.models;
    local.assets = w.assets;
    local.theme = w.theme;
    if (foundation) {
        local.heights = w.heights;
        local.heights.instances.clear();
        local.heights.foundation.reset();
        local.heights.soloTarget.clear();
        local.heights.layers = {SculptLayer{}};
        local.heights.activeLayer = "terrain-base-1";
    } else {
        local.heights.configure(WorldOptions{width, w.seed, w.seaLevel, -63, 0, true, depth}, 0, 0);
        auto source = instance;
        source.x = source.z = source.y = source.rotationX = source.rotationY = source.rotationZ = 0;
        source.width = width;
        source.depth = depth;
        source.scaleX = source.scaleY = source.scaleZ = 100;
        source.opacity = 100;
        source.feather = source.blend = 0;
        source.mask.reset();
        source.edits.reset();
        local.heights.instances = {std::move(source)};
        matrix = editMatrix(instance, width, depth);
        inverse = matrix.inverted();
    }
    local.overrides = before ? before->cells : VoxelPages<Block>(width, depth);
    local.terrainOverrideKeys = VoxelPages<uint8_t>(width, depth);
    local.layerCells = VoxelPages<Block>(width, depth);
    if (before) {
        local.heights.layers.front().deltas = std::make_shared<HeightDeltas>(before->heights);
        for (const auto &[key, block] : before->cells)
            local.terrainOverrideKeys.insert(key);
    }
    stroke = std::make_unique<Stroke>(local);
}
bool TerrainStroke::stamp(const Hit &hit, int tool, int radius, int strength, Block material, bool reverse,
                          const BrushOptions &options) {
    if (legacy)
        return stroke->stamp(hit, tool, radius, strength, material, reverse, options);
    Hit point = hit;
    auto brush = options;
    if (foundation && (tool == 0 || tool == 1 || tool == 5))
        point.y = local.height(hit.x, hit.z);
    else if (foundation && !options.isolatedTarget)
        point.y -= world.heights[world.column(hit.x, hit.z)] - local.height(hit.x, hit.z);
    if (!foundation) {
        double surface, u, v, alpha;
        if (!instance.surface(hit.x, hit.z, surface, u, v, alpha))
            return false;
        // Project the visible composite contact back onto the selected instance.
        // Covered layers are edited in their own coordinates, never the covering layer.
        const double shift =
            options.isolatedTarget ? 0. : world.heights[world.column(hit.x, hit.z)] - surface;
        const auto p =
            inverse.map({float(hit.x), float(tool == 0 || tool == 1 || tool == 5 ? surface : hit.y - shift),
                         float(hit.z)});
        point.x = int(std::lround(p.x()));
        point.y = int(std::lround(p.y()));
        point.z = int(std::lround(p.z()));
        point.position = p;
        point.normal = inverse.mapVector(hit.normal).normalized();
        brush.selectionEnabled = false;
        brush.targetFilter = [this, options](int x, int y, int z) {
            const auto p = matrix.map({float(x), float(y), float(z)});
            if (!world.contains(int(std::floor(p.x())), int(std::floor(p.y())), int(std::floor(p.z()))))
                return false;
            return !options.selectionEnabled ||
                   (p.x() >= options.selectionMinX && p.x() <= options.selectionMaxX &&
                    p.z() >= options.selectionMinZ && p.z() <= options.selectionMaxZ);
        };
    }
    const auto previousLocalHeights = local.heights;
    const auto previousLocalCells = local.overrides;
    const auto previousLocalKeys = local.terrainOverrideKeys;
    if (!stroke->stamp(point, tool, radius, strength, material, reverse, brush))
        return false;
    auto next = std::make_shared<TerrainEdits>(local.width, local.depth);
    next->heights = *local.heights.layers.front().deltas;
    next->cells = local.overrides;
    next->updateBounds();
    const QRect affected =
        foundation ? QRect(point.x - radius - 2, point.z - radius - 2, radius * 2 + 5, radius * 2 + 5)
                   : projectedArea(matrix, {float(point.x - radius - 2), -64, float(point.z - radius - 2)},
                                   {float(point.x + radius + 2), 320, float(point.z + radius + 2)});
    const auto previous = world.terrainEdits(target);
    try {
        world.setTerrainEdits(target, next);
        world.refreshTerrainCells(affected);
    } catch (...) {
        world.setTerrainEdits(target, previous);
        local.heights = previousLocalHeights;
        local.overrides = previousLocalCells;
        local.terrainOverrideKeys = previousLocalKeys;
        throw;
    }
    area = area.isEmpty() ? affected : area.united(affected);
    if (!foundation)
        instance.edits = next;
    changed = true;
    return true;
}
Command TerrainStroke::finish(const QString &label) {
    if (legacy)
        return stroke->finish(label);
    Command c;
    c.label = label;
    if (changed) {
        c.terrainEditTarget = target;
        c.editsBefore = before;
        c.editsAfter = world.terrainEdits(target);
        c.heightArea = area;
        if ((before && *before == *c.editsAfter) ||
            (!before && c.editsAfter->heights.empty() && c.editsAfter->cells.empty())) {
            world.setTerrainEdits(target, before);
            return Command{};
        }
    }
    return c;
}
} // namespace wb
