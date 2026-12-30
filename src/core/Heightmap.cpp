#include "Heightmap.h"
#include <QFileInfo>
#include <QImageReader>
#include <QSet>
#include <QUuid>
#include <algorithm>
#include <cmath>
#include <mutex>
namespace wb {
double HeightmapData::sample(double u, double v) const {
    const double px = std::clamp(u, 0.0, 1.0) * (width - 1), pz = std::clamp(v, 0.0, 1.0) * (depth - 1);
    const int x = int(px), z = int(pz), x1 = std::min(x + 1, width - 1), z1 = std::min(z + 1, depth - 1);
    const double a = std::lerp(double(values[z * width + x]), double(values[z * width + x1]), px - x);
    const double b = std::lerp(double(values[z1 * width + x]), double(values[z1 * width + x1]), px - x);
    return std::lerp(a, b, pz - z) / 65535.0;
}
QVector3D TerrainInstance::pivot() const {
    return {float(x + (width - 1) * .5), float(low + y), float(z + (depth - 1) * .5)};
}
QMatrix4x4 TerrainInstance::localToWorld() const {
    QMatrix4x4 m;
    m.translate(pivot());
    m.rotate(float(rotationY), 0, 1, 0);
    m.rotate(float(rotationX), 1, 0, 0);
    m.rotate(float(rotationZ), 0, 0, 1);
    m.scale(scaleX / 100.f, (inverted ? -scaleY : scaleY) / 100.f, scaleZ / 100.f);
    m.translate(-(width - 1) * .5f, -float(low), -(depth - 1) * .5f);
    return m;
}
QRectF TerrainInstance::bounds() const {
    const double pi = 3.14159265358979323846 / 180;
    const double c = std::cos(rotationY * pi), s = std::sin(rotationY * pi), ca = std::cos(rotationX * pi),
                 sa = std::sin(rotationX * pi), cb = std::cos(rotationZ * pi), sb = std::sin(rotationZ * pi);
    const double sx = std::max(1, width - 1) * scaleX / 200., sz = std::max(1, depth - 1) * scaleZ / 200.,
                 sy = std::max(.0001, double(std::max(std::abs(edits ? edits->minimum : 0),
                     std::abs(high - low + (edits ? edits->maximum : 0)))) * scaleY / 100.);
    const double rx = std::abs(c * cb + s * sa * sb) * sx + std::abs(-c * sb + s * sa * cb) * sy +
                      std::abs(s * ca) * sz,
                 rz = std::abs(-s * cb + c * sa * sb) * sx + std::abs(s * sb + c * sa * cb) * sy +
                      std::abs(c * ca) * sz;
    return {x + (width - 1) * .5 - rx, z + (depth - 1) * .5 - rz, 2 * rx, 2 * rz};
}
bool TerrainInstance::surface(int worldX, int worldZ, double &value, double &u, double &v, double &alpha) const {
    if (!enabled || !image || opacity == 0)
        return false;
    // Own the columns [start,end). Derive the UVs and edge fade with exactly
    // the same arithmetic as the unsplit surface. In particular, an odd
    // number of intervals must not round a cut to a neighbouring texel.
    if (tiled() && (worldX<x || worldX>=x+width || worldZ<z || worldZ>=z+depth))
        return false;
    const double sx = std::max(1, domainWidth() - 1) * scaleX / 100., sz = std::max(1, domainDepth() - 1) * scaleZ / 100.;
    const double sy = (high - low) * scaleY / 100.;
    const double cx = domainX() + (domainWidth() - 1) * .5, cz = domainZ() + (domainDepth() - 1) * .5;
    const double pi = 3.14159265358979323846 / 180;
    const double ay = rotationY * pi, c = std::cos(ay), sn = std::sin(ay);
    if (rotationX == 0 && rotationZ == 0) {
        const double dx = worldX - cx, dz = worldZ - cz;
        u = (c * dx - sn * dz) / sx + .5;
        v = (sn * dx + c * dz) / sz + .5;
        if (u < -1e-8 || u > 1 + 1e-8 || v < -1e-8 || v > 1 + 1e-8)
            return false;
        const double relief = sy * image->sample(u, v) + (edits ? edits->sample(u, v) * scaleY / 100. : 0.);
        value = low + y + (inverted ? -relief : relief);
    } else {
        const double ax = rotationX * pi, az = rotationZ * pi, ca = std::cos(ax), sa = std::sin(ax),
                     cb = std::cos(az), sb = std::sin(az);
        // R = Ry * Rx * Rz; inverse transforms a world vertical ray into the sampled surface.
        const double r[3][3] = {{c * cb + sn * sa * sb, -c * sb + sn * sa * cb, sn * ca},
                                {ca * sb, ca * cb, -sa},
                                {-sn * cb + c * sa * sb, sn * sb + c * sa * cb, c * ca}};
        const double vy = scaleY / 100.;
        const double verticalExtent = std::max(std::abs(edits ? edits->minimum : 0),
                                              std::abs(high - low + (edits ? edits->maximum : 0))) * vy;
        const double top =
            low + y + std::abs(r[1][0]) * sx * .5 + std::abs(r[1][2]) * sz * .5 + std::abs(r[1][1]) * verticalExtent + 1;
        const double delta[3] = {worldX - cx, top - low - y, worldZ - cz};
        std::array<double, 3> o{}, d{};
        const double scales[3] = {sx, inverted ? -vy : vy, sz};
        for (int k = 0; k < 3; ++k) {
            o[k] = (r[0][k] * delta[0] + r[1][k] * delta[1] + r[2][k] * delta[2]) / scales[k];
            d[k] = -r[1][k] / scales[k];
        }
        o[0] += .5;
        o[2] += .5;
        double t = 1e30;
        if (!image->raySample(o, d, t, u, v, high - low, edits.get()))
            return false;
        value = top - t;
    }
    alpha = opacity / 100.;
    if (mask)
        alpha *= mask->sample(u, v);
    if (coverage)
        alpha *= coverage->sample(u, v);
    if (blend == 4 && blendEdge > 0) {
        // Fade inside the transformed footprint. Separate axis weights also soften corners.
        auto edge = [&](double coordinate, double span) {
            const double distance = std::max(0., std::min(coordinate, 1 - coordinate)) * span;
            const double t = std::clamp(distance / std::min(double(blendEdge), span * .5), 0., 1.);
            return t * t * (3 - 2 * t);
        };
        alpha *= edge(u, sx) * edge(v, sz);
    } else if (blend != 4 && feather > 0) {
        double t = std::clamp(std::min({u, v, 1 - u, 1 - v}) / (feather / 100.), 0., 1.);
        alpha *= t * t * (3 - 2 * t);
    }
    return alpha > 0;
}
double TerrainInstance::apply(double base, int worldX, int worldZ) const {
    double value, u, v, alpha;
    if (!surface(worldX, worldZ, value, u, v, alpha)) return base;
    const int mode = effectiveBlend();
    double target = mode == 1 ? base + value
                  : mode == 2 ? std::max(base, value)
                  : mode == 3 ? std::min(base, value)
                  : mode == 4 ? (inverted ? std::min(base, value) : std::max(base, value))
                              : value;
    if (mode == 4 && blendSmoothness > 0) {
        const double h = std::max(double(blendSmoothness) - std::abs(base - value), 0.);
        target += (inverted ? -1 : 1) * h * h / (4 * blendSmoothness);
    }
    return std::lerp(base, target, alpha);
}
bool TerrainInstance::operator==(const TerrainInstance &o) const {
    auto same = [](const auto &a, const auto &b) { return a == b || (a && b && *a == *b); };
    for (size_t k=0;k<channels.size();++k) if (!same(channels[k],o.channels[k])) return false;
    if (namedMasks.size()!=o.namedMasks.size()) return false;
    for (auto it=namedMasks.cbegin();it!=namedMasks.cend();++it)
        if (!same(it.value(),o.namedMasks.value(it.key()))) return false;
    return tile==o.tile && sourceVersion==o.sourceVersion && localBaseline==o.localBaseline &&
           boundVolumes==o.boundVolumes && terrainBundle==o.terrainBundle &&
           previewEdge==o.previewEdge && buildEdge==o.buildEdge && sampleX==o.sampleX &&
           sampleZ==o.sampleZ && builtScale==o.builtScale && previewMode==o.previewMode && previewOpacity==o.previewOpacity && same(previewField,o.previewField) &&
           draft==o.draft && id == o.id && librarySourceId == o.librarySourceId && libraryOnly == o.libraryOnly && name == o.name && sourceName == o.sourceName && maskName == o.maskName && x == o.x &&
           z == o.z && width == o.width && depth == o.depth && low == o.low && high == o.high &&
           blend == o.blend && opacity == o.opacity && feather == o.feather &&
           blendSmoothness == o.blendSmoothness && blendEdge == o.blendEdge && enabled == o.enabled && inverted == o.inverted &&
           recipe == o.recipe && same(original, o.original) && same(region, o.region) && same(coverage, o.coverage) &&
           same(snowDepth,o.snowDepth) && same(snowCover,o.snowCover) &&
           std::equal(material.begin(),material.end(),o.material.begin(),same) &&
           same(image, o.image) && same(mask, o.mask) && same(edits, o.edits) && y == o.y && rotationX == o.rotationX &&
           rotationY == o.rotationY && rotationZ == o.rotationZ && scaleX == o.scaleX && scaleY == o.scaleY &&
           scaleZ == o.scaleZ;
}
std::shared_ptr<const HeightmapData> loadHeightmap(const QString &path, QString &error) try {
    auto fail = [&](const QString &message) -> std::shared_ptr<const HeightmapData> {
        error = message;
        return {};
    };
    const QFileInfo file(path);
    if (!file.isFile() || file.size() > 640ll * 1024 * 1024)
        return fail("请选择不超过640 MiB的灰度PNG文件");
    static std::once_flag imageBudget;
    std::call_once(imageBudget, [] { QImageReader::setAllocationLimit(1152); });
    QImageReader reader(path);
    const QSize size = reader.size();
    if (reader.format().toLower() != "png" || size.width() < 1 || size.height() < 1 ||
        size.width() > MaxHeightmapEdge || size.height() > MaxHeightmapEdge ||
        qint64(size.width()) * size.height() > qint64(MaxTerrainPixels))
        return fail("支持8/16位灰度PNG，单边最多16384");
    auto image = reader.read();
    if (image.isNull())
        return fail("高度图读取失败：" + reader.errorString());
    auto data = std::make_shared<HeightmapData>();
    data->width = image.width();
    data->depth = image.height();
    data->values.reserve(size_t(data->width) * data->depth);
    if (image.format() == QImage::Format_Grayscale16) {
        for (int z = 0; z < data->depth; ++z) {
            const auto *line = reinterpret_cast<const quint16 *>(image.constScanLine(z));
            data->values.insert(data->values.end(), line, line + data->width);
        }
    } else if (image.format() == QImage::Format_Grayscale8) {
        for (int z = 0; z < data->depth; ++z) {
            const auto *line = image.constScanLine(z);
            for (int x = 0; x < data->width; ++x)
                data->values.push_back(uint16_t(line[x]) * 257);
        }
    } else {
        // Convert one row, not a second full RGBA64 copy of an 8K image.
        for (int z = 0; z < data->depth; ++z) {
            const QImage row = image.copy(0, z, data->width, 1).convertToFormat(QImage::Format_RGBA64);
            if (row.isNull())
                return fail("高度图像素转换内存不足，工程未改动");
            const auto *line = reinterpret_cast<const QRgba64 *>(row.constScanLine(0));
            for (int x = 0; x < data->width; ++x) {
                if (line[x].red() != line[x].green() || line[x].red() != line[x].blue() ||
                    line[x].alpha() != 65535)
                    return fail("请使用不带透明度的灰度图（R、G、B 相同）；不自动转换彩色图");
                data->values.push_back(line[x].red());
            }
        }
    }
    data->buildBounds();
    return data;
} catch (const std::bad_alloc &) {
    error = "高度图转换内存不足，请关闭其他重型任务或使用较小图像；工程未改动";
    return {};
}
uint64_t terrainMemoryBytes(const std::vector<TerrainInstance> &instances) {
    QSet<const HeightmapData *> seen;
    uint64_t bytes = 0;
    for (const auto &i : instances)
        for (const auto &image : i.rasters())
            if (image && !seen.contains(image.get())) {
                seen.insert(image.get());
                bytes += image->values.capacity() * sizeof(uint16_t) +
                         image->bounds.capacity() * sizeof(HeightmapData::Bounds);
            }
    return bytes;
}
bool sameSceneTerrain(const std::vector<TerrainInstance> &a, const std::vector<TerrainInstance> &b) {
    auto i = a.begin(), j = b.begin();
    for (;;) {
        while (i != a.end() && i->libraryOnly) ++i;
        while (j != b.end() && j->libraryOnly) ++j;
        if (i == a.end() || j == b.end()) return i == a.end() && j == b.end();
        auto aScene=*i,bScene=*j;
        // A display name is saved and undoable, but no terrain or PCG input uses it.
        aScene.name.clear(); bScene.name.clear();
        aScene.draft={}; bScene.draft={};
        // A link, comparison base and group membership by themselves do not
        // affect any sampled height or graph input.
        for(auto *item:{&aScene,&bScene}) {
            item->librarySourceId.clear();
            item->localBaseline.clear();item->sourceVersion.clear();
            item->boundVolumes.clear();
        }
        if (aScene != bScene) return false;
        ++i; ++j;
    }
}
namespace {
bool validGrid(int nx,int nz,int width,int depth) {
    return (nx==1 || nx==2) && (nz==1 || nz==2) && nx*nz>1 &&
           width>=nx*2 && depth>=nz*2 && width<=16384 && depth<=16384;
}
TerrainInstance tileAt(const TerrainInstance &first,int index,const QString &id,const QString &name) {
    TerrainInstance part=first;
    auto &t=part.tile;
    t.column=index%t.columns;
    t.row=index/t.columns;
    const int dx=t.width*t.column/t.columns, dz=t.depth*t.row/t.rows;
    part.x=first.x+dx;
    part.z=first.z+dz;
    part.width=t.width*(t.column+1)/t.columns-dx;
    part.depth=t.depth*(t.row+1)/t.rows-dz;
    part.id=id;
    part.name=name;
    if(index) {
        part.librarySourceId.clear();
        part.localBaseline.clear();
        part.sourceVersion.clear();
        part.boundVolumes.clear();
        part.draft={};
    }
    return part;
}
bool validTiles(const std::vector<TerrainInstance> &list) {
    for(size_t start=0;start<list.size();) {
        const auto &leader=list[start];
        const auto &t=leader.tile;
        if(!leader.tiled()) {
            if(t!=TerrainInstance::Tile{})return false;
            ++start;
            continue;
        }
        if(t.group!=leader.id || t.column || t.row || leader.libraryOnly || leader.edits ||
           leader.rotationX || leader.rotationY || leader.rotationZ ||
           leader.scaleX!=100 || leader.scaleZ!=100 || !validGrid(t.columns,t.rows,t.width,t.depth) ||
           start+t.columns*t.rows>list.size())return false;
        for(int k=0;k<t.columns*t.rows;++k) {
            const auto &i=list[start+k];
            // Raster identity is intentional. A snapshot must carry the
            // whole solve, never a blend of cached and rebuilt fields.
            if(i.rasters()!=leader.rasters() || i!=tileAt(leader,k,i.id,i.name))return false;
        }
        start+=t.columns*t.rows;
    }
    return true;
}
}
bool splitTerrain(std::vector<TerrainInstance> &next,const QString &id,int columns,int rows,int sea,QString &error) {
    error.clear();
    const auto found=std::find_if(next.begin(),next.end(),[&](const auto &t){return t.id==id;});
    if(found==next.end() || found->libraryOnly || found->tiled()) {
        error="请选择尚未分片的场景地形";return false;
    }
    if(!validGrid(columns,rows,found->width,found->depth)) {
        error="请选择两片或四片，每片宽深至少 2 格";return false;
    }
    if(found->rotationX || found->rotationY || found->rotationZ || found->scaleX!=100 || found->scaleZ!=100) {
        error="同域分片需要未旋转且水平缩放为 100% 的地形";return false;
    }
    if(found->edits) {
        error="此实例含局部笔刷记录，已保留原地形，未分片";return false;
    }
    if(!found->draft.isEmpty() || found->scalePending(sea)) {
        error="请先构建完整地形再分片";return false;
    }
    if(!validateTerrain(next,error))return false;
    auto first=*found;
    first.tile={id,first.width,first.depth,columns,rows};
    std::vector<TerrainInstance> result(next.begin(),found);
    for(int k=0;k<columns*rows;++k) {
        auto key=k?"heightmap-"+QUuid::createUuid().toString(QUuid::Id128):first.id;
        auto label=k?first.name.left(116)+QString(" · 分片 %1").arg(k+1):first.name;
        result.push_back(tileAt(first,k,key,label));
    }
    result.insert(result.end(),found+1,next.end());
    if(!validateTerrain(result,error))return false;
    next.swap(result);
    return true;
}
bool mergeTerrainTiles(std::vector<TerrainInstance> &next,const QString &id,QString &error) {
    error.clear();
    if(!validateTerrain(next,error))return false;
    auto result=next;
    auto part=std::find_if(result.begin(),result.end(),[&](const auto &t){return t.id==id;});
    if(part==result.end() || !part->tiled()) {
        error="请选择同域地形分片";return false;
    }
    auto first=part-(part->tile.row*part->tile.columns+part->tile.column);
    const auto tile=first->tile;
    first->width=tile.width;
    first->depth=tile.depth;
    first->tile={};
    result.erase(first+1,first+tile.columns*tile.rows);
    if(!validateTerrain(result,error))return false;
    next.swap(result);
    return true;
}
bool publishTerrainTiles(std::vector<TerrainInstance> &next,const TerrainInstance &baked,QString &error) {
    error.clear();
    auto result=next;
    auto first=std::find_if(result.begin(),result.end(),[&](const auto &t){return t.id==baked.id;});
    if(first==result.end() || first->tile!=baked.tile || (baked.tiled() && baked.tile.group!=baked.id)) {
        error="请从同域分片的首片构建整幅地形";return false;
    }
    if(baked.tiled()) {
        if(!validateTerrain(next,error))return false;
        const auto &t=baked.tile;
        for(int k=1;k<t.columns*t.rows;++k) {
            auto &part=first[k];
            part=tileAt(baked,k,part.id,part.name);
        }
    }
    *first=baked;
    if(!validateTerrain(result,error))return false;
    next.swap(result);
    return true;
}
bool validateTerrain(const std::vector<TerrainInstance> &instances, QString &error) {
    QSet<QString> ids;
    QSet<const HeightmapData *> images;
    size_t pixels = 0;
    if (instances.size() > 512) {
        error = "当前工程最多同时加载 512 个地形实例；共享磁盘库不受此限制";
        return false;
    }
    for (const auto &i : instances) {
        if (i.id.isEmpty() || i.id.size() > 80 || i.id == "terrain-base-1" || i.id == "terrain-foundation" || ids.contains(i.id) ||
            i.librarySourceId.size() > 80 || i.librarySourceId == "terrain-base-1" ||
            i.name.isEmpty() || i.name.size() > 128 || i.sourceName.size() > 256 || i.maskName.size() > 256 ||
            !i.image || i.x < -2000000 || i.x > 2000000 || i.z < -2000000 || i.z > 2000000 || i.width < 1 ||
            i.width > 16384 || i.depth < 1 || i.depth > 16384 || i.low < -63 || i.high > 318 ||
            i.low > i.high || i.blend < 0 || i.blend > 4 || i.opacity < 0 || i.opacity > 100 ||
            i.blendSmoothness < 0 || i.blendSmoothness > 128 || i.blendEdge < 0 || i.blendEdge > 1024 ||
            i.feather < 0 || i.feather > 50 || i.y < -10000 || i.y > 10000 || std::abs(i.rotationX) > 180 ||
            std::abs(i.rotationY) > 180 || std::abs(i.rotationZ) > 180 || i.scaleX < 1 || i.scaleX > 1600 ||
            i.scaleY < 1 || i.scaleY > 1600 || i.scaleZ < 1 || i.scaleZ > 1600 ||
            i.previewEdge<32 || i.previewEdge>2049 || i.buildEdge<0 || i.buildEdge==1 || i.buildEdge>MaxHeightmapEdge ||
            i.sampleX < -2000000 || i.sampleX > 2000000 || i.sampleZ < -2000000 || i.sampleZ > 2000000) {
            error = "地貌实例参数或标识不合法";
            return false;
        }
        if (i.namedMasks.size()>MaxNamedMasks || i.boundVolumes.size()>512 ||
            i.localBaseline.size()>64 || i.sourceVersion.size()>64 ||
            (!i.libraryOnly && !i.terrainBundle.isEmpty())) {
            error="地形资产绑定或蒙版数量无效";
            return false;
        }
        for (auto it=i.namedMasks.cbegin();it!=i.namedMasks.cend();++it) {
            if (!validMaskName(it.key()) || !it.value() || it.value()->width!=i.image->width ||
                it.value()->depth!=i.image->depth) {
                error="地形蒙版名称或分辨率无效";
                return false;
            }
        }
        ids.insert(i.id);
        for (const auto &image : i.rasters()) {
            if (!image || images.contains(image.get()))
                continue;
            if (image->width < 1 || image->depth < 1 || image->width > MaxHeightmapEdge ||
                image->depth > MaxHeightmapEdge ||
                image->values.size() != size_t(image->width) * image->depth) {
                error = "高度图数据不合法";
                return false;
            }
            images.insert(image.get());
            pixels += image->values.size();
        }
    }
    if(!validTiles(instances)) {
        error="同域地形分片必须连续、同源且使用相同变换，请先合并后再单独编辑";
        return false;
    }
    if (images.size()>1024) {
        error="地形栅格超过工程允许的 1024 个独立图像，未提交";
        return false;
    }
    if (pixels > MaxTerrainPixels || terrainMemoryBytes(instances) > MaxTerrainBytes) {
        error = QString("高度图/蒙版资源超出预算：%1M像素，约%2 MiB；上限1536M像素/5 GiB（相同内容导入共享）")
                    .arg(pixels / 1048576., 0, 'f', 1)
                    .arg(terrainMemoryBytes(instances) / 1048576., 0, 'f', 1);
        return false;
    }
    return true;
}
} // namespace wb
