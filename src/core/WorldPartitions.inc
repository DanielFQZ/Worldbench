// Included by World.cpp so all headless, MCP and GUI targets use the same
// validation and migration. No QObject or editor state is accessed here.
#include "MapMarkers.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace wb {
namespace {
bool partitionTable(const QJsonObject &data, const QRect &fallback,
                    std::shared_ptr<const WorldPartitions> &result, QString &error) {
    auto fail = [&](const QString &s) { error = s; return false; };
    const auto outside = data.value("outside").toString("void");
    if ((data.contains("outside") && !data.value("outside").isString()) ||
        (outside != "ocean" && outside != "void" && outside != "vanilla"))
        return fail("外围生成方式无效");
    if (data.contains("seed64")) {
        bool valid = false;
        data.value("seed64").toString().toLongLong(&valid);
        if (!valid) return fail("世界种子必须是有符号 64 位整数");
    }
    if (data.contains("markers") && !data.value("markers").isArray())
        return fail("场景标记列表无效");
    if (data.value("markers").toArray().size() > 65536 ||
        QJsonDocument(data).toJson(QJsonDocument::Compact).size() > 8 * 1024 * 1024)
        return fail("场景分区和标记超过存储预算");
    if (!validateMapMarkers(data,error)) return false;
    if (!data.contains("regions")) {
        result.reset();
        return true;
    }
    const auto regions = data.value("regions").toArray();
    if (regions.isEmpty() || regions.size() > 16384)
        return fail("场景必须包含 1 至 16384 个分区");
    auto next = std::make_shared<WorldPartitions>();
    QSet<QString> ids;
    qint64 occupied = 0;
    for (const auto &v : regions) {
        const auto obj = v.toObject();
        auto number = [&](const char *key) { return obj.value(key).toInt(std::numeric_limits<int>::min()); };
        const auto id = obj.value("id").toString();
        const int x = number("x"), z = number("z"), w = number("width"), d = number("depth");
        if (id.trimmed().isEmpty() || id.size() > 128 || ids.contains(id) ||
            (obj.contains("name") && (!obj["name"].isString() || obj["name"].toString().size() > 256)) ||
            (obj.contains("extend") && !obj["extend"].isBool()) ||
            (obj.contains("unloaded") && !obj["unloaded"].isBool()))
            return fail("分区编号重复或属性无效");
        ids.insert(id);
        // An old single rectangular project may have partial east/south
        // chunks. Preserve those bounds when merely adding metadata.
        if (x < -1000000 || x > 1000000 || z < -1000000 || z > 1000000 ||
            w < 16 || w > 16384 || d < 16 || d > 16384 || x % 16 || z % 16 ||
            ((w % 16 || d % 16) && (regions.size() != 1 || QRect(x,z,w,d) != fallback)))
            return fail("分区必须对齐 16 格网格，坐标或尺寸超出支持范围");
        const QRect r(x,z,w,d);
        next->bounds |= r;
        if (next->bounds.width() > 16384 || next->bounds.height() > 16384)
            return fail("所有分区的总跨度不能超过 16384 格");
        occupied += qint64(w)*d;
        if (occupied > 16384ll*16384) return fail("分区面积超出地图范围");
        const bool extend = obj.value("extend").toBool(true), unloaded = obj.value("unloaded").toBool();
        next->regions.push_back({id,r,extend,unloaded});
        next->restrictExtension |= !extend;
        next->sparse |= unloaded;
    }
    next->bounds.setWidth(std::max(next->bounds.width(),32));
    next->bounds.setHeight(std::max(next->bounds.height(),32));
    next->sparse |= occupied != qint64(next->bounds.width())*next->bounds.height();
    next->stride = (next->bounds.width()+15)/16;
    next->owners.resize(size_t(next->stride)*((next->bounds.height()+15)/16));
    uint16_t index = 0;
    for (const auto &item : next->regions) {
        ++index;
        const auto r = item.area.translated(-next->bounds.topLeft());
        for (int z = r.top(); z <= r.bottom(); z += 16)
            for (int x = r.left(); x <= r.right(); x += 16) {
                auto &owner = next->owners[size_t(z/16)*next->stride + x/16];
                if (owner) return fail("分区存在重叠，请调整位置或尺寸");
                owner = index;
            }
    }
    result = std::move(next);
    return true;
}
} // namespace

bool World::restoreLayout(const QJsonObject &next, QString &error) {
    std::shared_ptr<const WorldPartitions> index;
    const QRect bounds(originX,originZ,width,depth);
    if (!partitionTable(next,bounds,index,error)) return false;
    if (index && index->bounds != bounds) {
        error = "分区边界与场景范围不一致";
        return false;
    }
    heights.partitions = std::move(index);
    layout = next;
    refreshBiomeMarkers();
    return true;
}

bool World::applyLayout(const QJsonObject &next, QString &error) {
    try {
        const QRect oldBounds(originX,originZ,width,depth);
        std::shared_ptr<const WorldPartitions> target;
        if (!partitionTable(next,oldBounds,target,error)) return false;
        if (layout.value("regions") == next.value("regions") &&
            bool(target) == bool(heights.partitions)) {
            layout = next;
            refreshBiomeMarkers();
            return true;
        }
        auto source = heights.partitions;
        const QRect bounds = target ? target->bounds : oldBounds;
        if (!source && target && oldBounds == bounds && !target->sparse && !target->restrictExtension) {
            // Initial subdivision of the legacy rectangle retains every
            // world-coordinate key and the entire derived layer.
            layout = next;
            heights.partitions = std::move(target);
            refreshBiomeMarkers();
            return true;
        }
        if (!source && target && std::any_of(target->regions.cbegin(),target->regions.cend(),
                    [](const auto &r) {return r.id == "legacy";})) {
            const QJsonObject legacy{{"id","legacy"},{"x",originX},{"z",originZ},{"width",width},{"depth",depth}};
            if (!partitionTable({{"regions", QJsonArray{legacy}}},oldBounds,source,error)) return false;
        }
        World w = *this;
        w.width = w.heights.width = bounds.width();
        w.depth = w.heights.depth = bounds.height();
        w.originX = w.heights.originX = bounds.x();
        w.originZ = w.heights.originZ = bounds.y();
        w.heights.partitions = target;
        w.layout = next;
        w.biomeMarkers.reset();
        w.refreshBiomeMarkers();
        w.generated.reset();
        w.bedPreview.clear();
        // Associate existing cells with the same stable owner on moves. When
        // a rectangle is resized, retain its world-coordinate intersection.
        QHash<QString,int> ids;
        if (target)
            for (size_t i = 0; i < target->regions.size(); ++i)
                ids.insert(target->regions[i].id,int(i));
        struct Shift { int owner; QPoint offset; };
        std::vector<Shift> shifts;
        bool remap = bounds != oldBounds;
        if (source && target) {
            for (auto &region : source->regions) {
                const int owner = ids.value(region.id,-1);
                QPoint shift;
                if (owner >= 0) {
                    const auto area = target->regions[owner].area;
                    if (area.size() == region.area.size()) shift = area.topLeft() - region.area.topLeft();
                    remap |= region.area != area;
                } else remap = true;
                shifts.push_back({owner,shift});
            }
        } else remap |= bool(target) || bool(source);
        if (!remap && source && target && !source->restrictExtension && !target->restrictExtension &&
            source->regions.size() == target->regions.size()) {
            // Name and editor visibility do not affect generated world data.
            layout = next;
            heights.partitions = std::move(target);
            refreshBiomeMarkers();
            return true;
        }
        auto destination = [&](QPoint &at) {
            if (source && target) {
                const int old = source->owner(at.x(),at.y());
                if (old < 0 || shifts[old].owner < 0) return false;
                at += shifts[old].offset;
                return target->owner(at.x(),at.y()) == shifts[old].owner;
            }
            return hasPartition(at.x(),at.y()) && w.hasPartition(at.x(),at.y());
        };
        auto remapDeltas = [&](const HeightDeltas &from, HeightDeltas &to) {
            for (auto [index,value] : from) {
                QPoint at(originX + index % width,originZ + index / width);
                if (destination(at)) to.set(w.column(at.x(),at.y()),value);
            }
        };
        auto remapCells = [&](const auto &from, auto &to) {
            for (auto [index,value] : from) {
                int x,y,z;
                decode(index,x,y,z);
                QPoint at(x,z);
                if (destination(at)) to[w.key(at.x(),y,at.y())] = value;
            }
        };
        if (remap) {
            w.overrides = VoxelPages<Block>(w.width,w.depth);
            w.terrainOverrideKeys = VoxelPages<uint8_t>(w.width,w.depth);
            remapCells(overrides,w.overrides);
            remapCells(terrainOverrideKeys,w.terrainOverrideKeys);
            uint64_t bytes = 0;
            for (auto &layer : w.heights.layers) {
                if (layer.deltas->empty()) continue;
                auto data = std::make_shared<HeightDeltas>();
                remapDeltas(*layer.deltas,*data);
                bytes += data->allocatedBytes();
                if (bytes > (512ull << 20)) {
                    error = "调整分区会使雕刻数据超过 512 MiB 预算";
                    return false;
                }
                layer.deltas = std::move(data);
            }
            if (heights.foundation) {
                auto edits = std::make_shared<TerrainEdits>(w.width,w.depth);
                remapDeltas(heights.foundation->heights,edits->heights);
                remapCells(heights.foundation->cells,edits->cells);
                edits->updateBounds();
                w.heights.foundation = std::move(edits);
            }
            if (heights.dense) {
                if (imported && w.heights.size() > ImportedMap::MaxColumns) {
                    error = "导入存档扩图超过 4096² 列容量";
                    return false;
                }
                auto data = std::make_shared<std::vector<int16_t>>(w.heights.size(),int16_t(heights.baseHeight));
                std::shared_ptr<ImportedMap> map;
                if (imported) {
                    map = std::make_shared<ImportedMap>();
                    map->report = imported->report;
                    map->columns.resize(w.heights.size(), ImportedMap::Column{0,0,-65,0});
                    // Newly occupied cells in an expanded import use the same
                    // flat foundation as a new project. Leave old air columns
                    // alone by initializing the destination before remapping.
                    const int h = std::clamp(heights.baseHeight,MinY+1,MaxY-2);
                    std::vector<ImportedMap::Run> fill{{MinY, Bedrock}};
                    if (h > MinY+1) fill.push_back({int16_t(h-1),Stone});
                    fill.push_back({int16_t(h),uint16_t(h <= w.seaLevel+1 ? Sand : Grass)});
                    if (w.seaLevel > h) fill.push_back({int16_t(w.seaLevel),Water});
                    map->runs = fill;
                    const ImportedMap::Column initial{0,uint16_t(fill.size()),fill.back().top,0};
                    for (int i=0; i<int(w.heights.size()); ++i)
                        if (w.hasPartition(w.originX+i%w.width,w.originZ+i/w.width)) map->columns[i] = initial;
                }
                for (int i = 0; i < int(heights.size()); ++i) {
                    QPoint at(originX+i%width,originZ+i/width);
                    if (!destination(at)) continue;
                    const int out = w.column(at.x(),at.y());
                    (*data)[out] = (*heights.dense)[i];
                    if (map) {
                        auto c = imported->columns[i];
                        const auto start = imported->runs.begin()+c.start;
                        c.start = uint32_t(map->runs.size());
                        map->runs.insert(map->runs.end(),start,start+c.count);
                        map->columns[out] = c;
                    }
                }
                w.heights.dense = std::move(data);
                if (map) {
                    size_t runCount = 0;
                    for (const auto &col : map->columns) runCount += col.count;
                    if (runCount > ImportedMap::MaxRuns) {
                        error = "扩图后导入存档数据超过容量";
                        return false;
                    }
                    w.imported = std::move(map);
                }
            }
            auto translation = [&](int x,int z) {
                QPoint p(x,z);
                return destination(p) ? p-QPoint(x,z) : QPoint();
            };
            auto move = [&](const QVector3D &p) {
                const auto d = translation(int(std::floor(p.x())),int(std::floor(p.z())));
                return QVector3D(float(d.x()),0,float(d.y()));
            };
            for (auto &t : w.heights.instances) if (!t.libraryOnly) {
                const auto d = translation(t.domainX()+t.domainWidth()/2,t.domainZ()+t.domainDepth()/2);
                t.x += d.x(); t.z += d.y();
            }
            for (auto &p : w.creation.presets) p.position += move(p.position);
            for (auto &node : w.creation.roadNodes) node.position += move(node.position);
            for (auto &node : w.creation.waterNodes) node.position += move(node.position);
            for (auto &volume : w.creation.volumes) {
                const auto d = move((volume.min+volume.max)*.5f);
                volume.min += d; volume.max += d;
            }
            w.creation.bedEdits.clear();
            for (auto it = creation.bedEdits.cbegin(); it != creation.bedEdits.cend(); ++it) {
                QPoint at(it.key().first,it.key().second);
                if (destination(at)) w.creation.bedEdits.insert({at.x(),at.y()},it.value());
            }
        }
        if (!validateTerrain(w.heights.instances,error) || !validateCreation(w.creation,error)) return false;
        w.layerCells = VoxelPages<Block>(w.width,w.depth);
        w.refreshTerrainCells();
        if (!w.rebuildCreation(error)) return false;
        *this = std::move(w);
        return true;
    } catch (const std::exception &e) {
        error = QString("分区调整失败，场景保持原样。%1").arg(QString::fromUtf8(e.what()));
        return false;
    }
}
} // namespace wb
