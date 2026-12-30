#include "RegionEdit.h"
#include <new>

namespace wb {
bool validateTerrainHeightRegion(const HeightField &field, QRect area, int offset, QString &error) {
    if (field.layerIndex(field.activeTarget) >= 0) {
        auto local = field; local.activeLayer = field.activeTarget;
        return validateHeightRegion(local, area, offset, error);
    }
    if (!area.isValid() || !QRect(field.originX, field.originZ, field.width, field.depth).contains(area) ||
        int64_t(area.width()) * area.height() > MaxHeightRegionColumns || offset == 0 || offset < -381 || offset > 381) {
        error = "请选择世界范围内不超过1048576列的区域和非零高度偏移（−381…381）"; return false;
    }
    if (field.activeTarget == "terrain-foundation") return true;
    for (const auto &i : field.instances)
        if (i.id == field.activeTarget && !i.libraryOnly && i.enabled && i.opacity > 0 && i.image) {
            if(i.tiled()) {error="请先合并同域分片再修改实例，或在场景图层上绘制";return false;}
            return true;
        }
    error = "请先选择可见的场景地形实例"; return false;
}
HeightRegionResult prepareTerrainHeightRegion(const HeightField &field, QRect area, int offset,
                                               const std::function<bool(int, int)> &progress) {
    HeightRegionResult result;
    if (!validateTerrainHeightRegion(field, area, offset, result.error)) return result;
    if (field.layerIndex(field.activeTarget) >= 0) {
        auto local = field; local.activeLayer = field.activeTarget;
        return prepareHeightRegion(local, area, offset, progress);
    }
    try {
        const bool foundation = field.activeTarget == "terrain-foundation";
        const TerrainInstance *instance = nullptr;
        for (const auto &i : field.instances) if (i.id == field.activeTarget) instance = &i;
        if (!foundation && (!instance || !instance->image)) {
            result.error = "请先选择可见的场景地形实例";
            return result;
        }
        const auto before = foundation ? field.foundation : instance->edits;
        const int width = before ? before->width : foundation ? field.width : instance->width;
        const int depth = before ? before->depth : foundation ? field.depth : instance->depth;
        const auto after = before ? std::make_shared<TerrainEdits>(*before) : std::make_shared<TerrainEdits>(width, depth);
        QRect scan = area;
        QMatrix4x4 matrix;
        if (!foundation) {
            matrix = instance->localToWorld();
            matrix.scale(std::max(1,instance->width-1)/float(std::max(1,width-1)),1,
                         std::max(1,instance->depth-1)/float(std::max(1,depth-1)));
            const auto inverse = matrix.inverted();
            float x0=1e30f,z0=1e30f,x1=-1e30f,z1=-1e30f;
            for(int c=0;c<8;++c){
                const auto p=inverse.map(QVector3D(c&1?area.right()+.5f:area.left()-.5f,c&2?320.f:-64.f,
                                                    c&4?area.bottom()+.5f:area.top()-.5f));
                x0=std::min(x0,p.x());x1=std::max(x1,p.x());z0=std::min(z0,p.z());z1=std::max(z1,p.z());
            }
            scan=QRect(QPoint(int(std::floor(x0))-1,int(std::floor(z0))-1),
                       QPoint(int(std::ceil(x1))+1,int(std::ceil(z1))+1)).intersected(QRect(0,0,width,depth));
            if(int64_t(scan.width())*scan.height()>MaxHeightRegionColumns){
                result.error="选区投影超过1048576个实例局部采样格，请缩小选区";return result;
            }
        }
        auto keepGoing = [&](int n) { return !progress || progress(n, std::max(1,scan.width() * scan.height())); };
        if (!keepGoing(0)) { result.cancelled = true; return result; }
        // Visit native edit samples, not only world-grid intersections: small
        // scaled instances can have many editable samples within one world cell.
        int done = 0;
        for (int z = scan.top(); z <= scan.bottom(); ++z) {
            for (int x = scan.left(); x <= scan.right(); ++x) {
                ++done;
                int index; double base;
                if (foundation && !field.visibleAt(x,z)) continue;
                if (foundation) { index = (z - field.originZ) * width + x - field.originX; base = field.rawBase(index); }
                else {
                    index = z * width + x;
                    base = instance->low + (instance->high - instance->low) *
                        instance->image->sample(width > 1 ? double(x) / (width - 1) : .5, depth > 1 ? double(z) / (depth - 1) : .5);
                    const auto p = matrix.map(QVector3D(float(x),float(base+after->heights.get(index)),float(z)));
                    if (!field.visibleAt(int(std::lround(p.x())), int(std::lround(p.z()))) ||
                        !field.allowsTerrain(*instance, int(std::lround(p.x())), int(std::lround(p.z())))) continue;
                    if(p.y() < -63 || p.y() >= 320 || !area.contains(int(std::lround(p.x())),int(std::lround(p.z())))) continue;
                }
                const int old = std::clamp(int(std::lround(base)) + after->heights.get(index), -63, 318);
                const int target = std::clamp(old + offset, -63, 318);
                result.clipped += old + offset != target;
                if (target != old) { after->heights.set(index, target - int(std::lround(base))); ++result.changed; }
            }
            if (after->heights.allocatedBytes() + (before ? before->heights.allocatedBytes() : 0) > HeightRegionBudget) {
                result.error = "区域高度修改超出256 MiB快照预算，未修改工程"; return result;
            }
            if (!keepGoing(done)) { result.cancelled = true; return result; }
        }
        if (result.changed) {
            after->updateBounds();
            result.command.label = "实例选区高度偏移";
            result.command.terrainEditTarget = field.activeTarget;
            result.command.editsBefore = before; result.command.editsAfter = after;
            result.command.heightArea = area;
            if (!foundation) {
                auto next = *instance; next.edits = after;
                result.command.heightArea = instance->bounds().united(next.bounds()).toAlignedRect();
            }
        }
    } catch (const std::bad_alloc &) { result.command = {}; result.error = "区域修改内存不足，未修改工程"; }
    return result;
}
uint64_t heightRegionWorkspaceBytes(uint64_t residentBytes, QRect area) {
    // Worst-case alignment and group copies; unchanged value pages stay shared.
    const uint64_t pages = (uint64_t(area.width() + 255) / 256 + 1) * area.height();
    return residentBytes +
           pages * (sizeof(HeightDeltas::Page) + 96 + sizeof(HeightDeltas::Group) + 64 * 64 + 96);
}
bool validateHeightRegion(const HeightField &field, QRect area, int offset, QString &error) {
    if (!area.isValid() || !QRect(field.originX, field.originZ, field.width, field.depth).contains(area) ||
        int64_t(area.width()) * area.height() > MaxHeightRegionColumns || offset == 0 || offset < -381 ||
        offset > 381) {
        error = "请选取世界范围内不超过1048576列的区域，输入非零高度偏移（−381…381）";
        return false;
    }
    const int layer = field.layerIndex(field.activeLayer);
    if (layer < 0 || !field.layers[layer].enabled) {
        error = "请先显示当前雕刻层";
        return false;
    }
    if (heightRegionWorkspaceBytes(field.layers[layer].deltas->allocatedBytes(), area) > HeightRegionBudget) {
        error = "本次区域操作的图层快照估算超过256 MiB预算，请缩小范围或使用新的雕刻层";
        return false;
    }
    return true;
}
HeightRegionResult prepareHeightRegion(const HeightField &field, QRect area, int offset,
                                       const std::function<bool(int, int)> &progress) {
    HeightRegionResult result;
    if (!validateHeightRegion(field, area, offset, result.error))
        return result;
    try {
        const auto before = field.layers[field.layerIndex(field.activeLayer)].deltas;
        const int total = area.width() * area.height();
        int done = 0;
        auto keepGoing = [&] { return !progress || progress(done, total); };
        if (!keepGoing()) {
            result.cancelled = true;
            return result;
        }
        auto after = std::make_shared<HeightDeltas>(*before);
        for (int tz = area.top(); tz <= area.bottom(); tz += World::ChunkSize)
            for (int tx = area.left(); tx <= area.right(); tx += World::ChunkSize) {
                for (int z = tz; z <= std::min(tz + World::ChunkSize - 1, area.bottom()); ++z)
                    for (int x = tx; x <= std::min(tx + World::ChunkSize - 1, area.right()); ++x) {
                        const int index = (z - field.originZ) * field.width + x - field.originX;
                        if (!field.visibleAt(x,z)) { ++done; continue; }
                        int other = field.base(index);
                        for (const auto &layer : field.layers)
                            if (layer.enabled && layer.id != field.activeLayer) {
                                other += layer.deltas->get(index);
                            }
                        const int oldDelta = before->get(index);
                        const int height = std::clamp(other + oldDelta, -63, 318);
                        const int raw = height + offset, target = std::clamp(raw, -63, 318);
                        result.clipped += raw != target;
                        if (height != target) {
                            const int delta = std::clamp(target - other, -1000000, 1000000);
                            if (delta != oldDelta) {
                                after->set(index, delta);
                                ++result.changed;
                            }
                        }
                        ++done;
                    }
                if (!keepGoing()) {
                    result.cancelled = true;
                    return result;
                }
            }
        if (result.changed) {
            result.command.label = "分块选区高度偏移";
            result.command.heightLayer = field.activeLayer;
            result.command.heightArea = area;
            result.command.deltaBefore = before;
            result.command.deltaAfter = std::move(after);
        }
    } catch (const std::bad_alloc &) {
        result.command = {};
        result.error = "区域编辑内存不足，未修改工程";
    }
    return result;
}
} // namespace wb
