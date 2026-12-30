#include "WorldCreation.h"
#include "MapMarkerData.h"
#include "StructureModel.h"
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>
#include <cmath>

namespace wb {
QMatrix4x4 placementMatrix(const AssetPreset &p) {
    QMatrix4x4 m;
    m.translate(p.position + QVector3D(.5, .5, .5));
    m.rotate(-p.rotation.y(), 0, 1, 0);
    m.scale(p.scale.x() < 0 ? -1 : 1, 1, p.scale.z() < 0 ? -1 : 1);
    m.translate(-.5, -.5, -.5);
    m.scale(std::abs(p.scale.x()), p.scale.y(), std::abs(p.scale.z()));
    return m;
}

namespace {
QJsonArray vec3(const QVector3D &v) {
    return {v.x(), v.y(), v.z()};
}
bool readVec3(const QJsonValue &value, QVector3D &out) {
    const auto a = value.toArray();
    if (a.size() != 3)
        return false;
    for (const auto &v : a)
        if (!v.isDouble() || !std::isfinite(v.toDouble()) || std::abs(v.toDouble()) > 1e9)
            return false;
    out = {float(a[0].toDouble()), float(a[1].toDouble()), float(a[2].toDouble())};
    return true;
}
bool readInteger(const QJsonValue &value, int &out, int low, int high) {
    const double n = value.toDouble();
    if (!value.isDouble() || !std::isfinite(n) || n != std::floor(n) || n < low || n > high)
        return false;
    out = int(n);
    return true;
}
bool id(const QString &s) {
    return !s.isEmpty() && s.size() <= 96 && !s.contains(QRegularExpression("[^A-Za-z0-9_.-]"));
}
double hash01(double x, double z, uint32_t seed) {
    uint64_t n = uint64_t(std::llround(x * 4096)) * 0x9e3779b185ebca87ull ^
                 uint64_t(std::llround(z * 4096)) * 0xc2b2ae3d27d4eb4full ^ seed;
    n ^= n >> 30;
    n *= 0xbf58476d1ce4e5b9ull;
    n ^= n >> 27;
    n *= 0x94d049bb133111ebull;
    n ^= n >> 31;
    return double(n & 0x1fffffull) / double(0x200000);
}
QJsonObject base(const QString &idValue, const QString &name) {
    return {{"id", idValue}, {"name", name}};
}
bool text(const QJsonObject &o, const char *key, QString &out, bool required = true) {
    if (!o.contains(key))
        return !required;
    if (!o[key].isString() || o[key].toString().size() > 4096)
        return false;
    out = o[key].toString();
    return true;
}
} // namespace

QJsonObject ColorMapping::toJson() const {
    return {{"id",id},{"name",name},{"parameters",parameters}};
}
bool ColorMapping::validate(QString &error) const {
    // Reuse exactly the evaluator's validation, including mixture and block state checks.
    if(name.trimmed().isEmpty() || name.size()>128 || parameters.contains("mappingId") ||
       parameters.contains("uiX") || parameters.contains("uiY") || parameters["paletteGroup"].toInt()!=6) {
        error="颜色映射需要名称和独立的候选表";
        return false;
    }
    PcgGraph graph;
    graph.id=id;
    graph.surfaceMaterial=true;
    graph.version=2;
    graph.nodes.push_back({"sample","color_blocks",parameters});
    return graph.validate(error);
}
QJsonObject mappingSnapshot(const QJsonObject &parameters,const QJsonObject &node,const QString &id) {
    auto copy=parameters;
    copy.remove("mappingId");
    for(auto key:{"uiX","uiY"}) {
        copy.remove(key);
        if(node.contains(key))copy[key]=node.value(key);
    }
    if(!id.isEmpty())copy["mappingId"]=id;
    return copy;
}
QStringList mappingReferences(const PcgGraph &graph) {
    QStringList ids;
    for(const auto &node:graph.nodes)if(node.type=="color_blocks") {
        const auto id=node.parameters["mappingId"].toString();
        if(!id.isEmpty() && !ids.contains(id))ids.append(id);
    }
    return ids;
}
const ColorMapping *colorMapping(const CreationState &s,const QString &id) {
    for(const auto &m:s.mappings)if(m.id==id)return &m;
    return nullptr;
}
bool resolveMappings(CreationState &state) {
    bool changed=false;
    for(auto &graph:state.graphs)for(auto &n:graph.nodes) {
        if(n.type!="color_blocks" || !n.parameters.contains("mappingId"))continue;
        const auto id=n.parameters.value("mappingId").toString();
        const auto *m=colorMapping(state,id);
        if(!m)continue; // Portable graphs keep the last known colour table.
        const auto next=mappingSnapshot(m->parameters,n.parameters,id);
        if(n.parameters!=next){n.parameters=next;changed=true;}
    }
    return changed;
}

bool PcgGraph::validate(QString &error) const {
    PcgPlan plan;
    return compileGraph(*this, plan, error);
}
double PcgGraph::evaluate(double x, double z, double height, double slope, uint32_t seed,
                          QString *error) const {
    PcgPlan p;
    QString e;
    if (!compileGraph(*this, p, e)) {
        if (error)
            *error = e;
        return 0;
    }
    return p.evaluate({x, z, height, height, slope, 0, 0, 1, seed});
}

QJsonObject PcgGraph::toJson() const {
    QJsonArray ns, cs;
    for (const auto &n : nodes)
        ns.append(QJsonObject{{"id", n.id}, {"type", n.type}, {"parameters", n.parameters}});
    for (const auto &c : connections)
        cs.append(QJsonObject{
            {"fromNode", c.fromNode}, {"fromPort", c.fromPort}, {"toNode", c.toNode}, {"toPort", c.toPort}});
    return {{"id", id},           {"name", name}, {"version", version}, {"surfaceMaterial", surfaceMaterial},
            {"enabled", enabled}, {"nodes", ns},  {"connections", cs}};
}
bool PcgGraph::fromJson(const QJsonObject &o, PcgGraph &out, QString &error) {
    if (!text(o, "id", out.id) || !text(o, "name", out.name, false) || !o["nodes"].isArray() ||
        !o["connections"].isArray()) {
        error = "PCG 图数据无效";
        return false;
    }
    out.version = o["version"].toInt(1);
    out.enabled = o["enabled"].toBool(true);
    out.surfaceMaterial = o["surfaceMaterial"].toBool();
    out.nodes.clear();
    out.connections.clear();
    for (const auto &v : o["nodes"].toArray()) {
        const auto n = v.toObject();
        PcgNode node{n["id"].toString(), n["type"].toString(), n["parameters"].toObject()};
        out.nodes.push_back(node);
    }
    for (const auto &v : o["connections"].toArray()) {
        const auto c = v.toObject();
        out.connections.push_back({c["fromNode"].toString(), c["fromPort"].toString(), c["toNode"].toString(),
                                   c["toPort"].toString()});
    }
    if (out.version == 1) {
        const auto has = [&](QStringView type) {
            return std::any_of(out.nodes.begin(), out.nodes.end(),
                               [&](const auto &n) { return n.type == type; });
        };
        bool material = has(u"output_surface"), scatter = has(u"output_scatter");
        if (material != scatter)
            out.surfaceMaterial = material;
    }
    return out.validate(error);
}

std::vector<QPointF> PcgVolume::polygonPoints() const {
    if (polygon.empty())
        return {{min.x(), min.z()}, {max.x(), min.z()}, {max.x(), max.z()}, {min.x(), max.z()}};
    std::vector<QPointF> points;
    points.reserve(polygon.size());
    for (auto p : polygon)
        points.emplace_back(std::lerp(double(min.x()), double(max.x()), p.x()),
                            std::lerp(double(min.z()), double(max.z()), p.y()));
    return points;
}

bool PcgVolume::validPolygon(QString &error) const {
    if (polygon.empty()) return true;
    if (polygon.size() < 3 || polygon.size() > MaxPolygonPoints) {
        error = "范围轮廓需要 3 至 256 个顶点";
        return false;
    }
    // Reuse the marker topology checks on a fixed-point lattice. Even the
    // worst 256-vertex shoelace sum fits in qint64. Sampling keeps full precision.
    std::vector<QPoint> lattice;
    lattice.reserve(polygon.size());
    bool left = false, right = false, top = false, bottom = false;
    for (auto p : polygon) {
        if (!(p.x() >= 0 && p.x() <= 1 && p.y() >= 0 && p.y() <= 1)) {
            error = "范围轮廓的局部坐标必须在 0 至 1 之间";
            return false;
        }
        left |= p.x() == 0;
        right |= p.x() == 1;
        top |= p.y() == 0;
        bottom |= p.y() == 1;
        lattice.emplace_back(qRound(p.x() * 1e8), qRound(p.y() * 1e8));
    }
    if (!left || !right || !top || !bottom || !mapdata::simplePolygon(lattice)) {
        error = "范围轮廓须与包围盒一致，不能自交、重叠或缺少面积";
        return false;
    }
    return true;
}

bool PcgVolume::setPolygon(const std::vector<QPointF> &points, QString &error) {
    if (points.size() < 3 || points.size() > MaxPolygonPoints) {
        error = "范围轮廓需要 3 至 256 个顶点";
        return false;
    }
    double x0 = points.front().x(), x1 = x0, z0 = points.front().y(), z1 = z0;
    for (auto p : points) {
        if (!(std::abs(p.x()) < 1e7 && std::abs(p.y()) < 1e7)) {
            error = "范围轮廓顶点超出有效坐标";
            return false;
        }
        x0 = std::min(x0, p.x()); x1 = std::max(x1, p.x());
        z0 = std::min(z0, p.y()); z1 = std::max(z1, p.y());
    }
    if (float(x0) >= float(x1) || float(z0) >= float(z1)) {
        error = "范围轮廓的宽度和长度必须大于零";
        return false;
    }
    PcgVolume next;
    next.polygon.reserve(points.size());
    // Round-tripping all vertices through world space can perturb the
    // feather far from a dragged corner. Keep unchanged components verbatim.
    const auto original=points.size()==polygon.size() ? polygonPoints() : std::vector<QPointF>{};
    for (size_t k=0;k<points.size();++k) {
        const auto p=points[k];
        const bool sameX=!original.empty() && x0==min.x() && x1==max.x() && p.x()==original[k].x();
        const bool sameZ=!original.empty() && z0==min.z() && z1==max.z() && p.y()==original[k].y();
        next.polygon.emplace_back(sameX ? polygon[k].x() : (p.x()-x0)/(x1-x0),
                                  sameZ ? polygon[k].y() : (p.y()-z0)/(z1-z0));
    }
    if (!next.validPolygon(error)) return false;
    polygon = std::move(next.polygon);
    min = {float(x0), min.y(), float(z0)};
    max = {float(x1), max.y(), float(z1)};
    return true;
}

PcgVolumeMask::PcgVolumeMask(const PcgVolume &v) : lo(v.min), hi(v.max), fade(v.transition) {
    if (v.polygon.empty()) return;
    // Live previews can precede commit-time validation. A collapsed or
    // malformed prism must never turn into its rectangular bounding box.
    if (v.polygon.size() < 3 || v.polygon.size() > PcgVolume::MaxPolygonPoints ||
        !(lo.z() < hi.z()) || !std::isfinite(fade) || fade < 0) {
        lo = hi = {};
        return;
    }
    const auto points = v.polygonPoints();
    // Index by local Z. A column needs only segments that can cross its
    // horizontal ray or reach it through the transition band. No raster mask
    // proportional to the map area is allocated, even for tilted volumes.
    bands.resize(std::min(size_t(128), points.size() * 2));
    rowScale = bands.size() / (double(hi.z()) - lo.z());
    edges.reserve(points.size());
    auto a = points.back();
    for (auto b : points) {
        const auto d = b - a;
        const auto length2 = QPointF::dotProduct(d, d);
        if (!std::isfinite(length2) || length2 <= 0) {
            lo = hi = {};
            return;
        }
        const auto first = band(std::min(a.y(), b.y()) - fade), last = band(std::max(a.y(), b.y()) + fade);
        for (size_t i = first; i <= last; ++i)
            bands[i].push_back(edges.size());
        edges.push_back({a, d, b.y(), 1. / length2,
                         std::min(a.x(), b.x()) - fade, std::max(a.x(), b.x()) + fade});
        a = b;
    }
}

size_t PcgVolumeMask::band(double z) const {
    return size_t(std::clamp((z - lo.z()) * rowScale, 0., double(bands.size() - 1)));
}

double PcgVolumeMask::polygonWeight(double x, double z) const {
    if (!std::isfinite(z)) return 0;
    bool inside = false;
    double distance2 = fade * fade;
    for (const auto index : bands[band(z)]) {
        const auto &e = edges[index];
        if (x > e.right) continue;
        const auto p = QPointF(x,z) - e.start;
        if ((e.start.y() > z) != (e.endZ > z)) {
            const double cross = e.delta.x() * p.y() - e.delta.y() * p.x();
            if ((e.delta.y() > 0) ? cross > 0 : cross < 0) inside = !inside;
        }
        if (fade <= 0 || x < e.left) continue;
        const auto t = std::clamp(QPointF::dotProduct(p, e.delta) * e.invLength2, 0., 1.);
        const auto offset = p - e.delta * t;
        distance2 = std::min(distance2, QPointF::dotProduct(offset, offset));
    }
    if (!inside) return 0;
    return distance2 >= fade * fade ? 1. : std::sqrt(distance2) / fade;
}

QMatrix4x4 PcgVolume::orientation() const {
    QMatrix4x4 m;
    if (!rotation.isNull()) {
        const auto center = (min + max) * .5f;
        m.translate(center);
        m.rotate(rotation.y(), 0, 1, 0);
        m.rotate(rotation.x(), 1, 0, 0);
        m.rotate(rotation.z(), 0, 0, 1);
        m.translate(-center);
    }
    return m;
}
QRectF PcgVolume::footprint() const {
    const auto pose = orientation();
    auto lo = pose.map(min), hi = lo;
    for (int i = 0; i < 8; ++i) {
        auto p = pose.map(
            QVector3D(i & 1 ? max.x() : min.x(), i & 2 ? max.y() : min.y(), i & 4 ? max.z() : min.z()));
        lo.setX(std::min(lo.x(), p.x()));
        lo.setZ(std::min(lo.z(), p.z()));
        hi.setX(std::max(hi.x(), p.x()));
        hi.setZ(std::max(hi.z(), p.z()));
    }
    return {lo.x(), lo.z(), hi.x() - lo.x(), hi.z() - lo.z()};
}
QJsonObject PcgVolume::toJson() const {
    QJsonObject out{{"id", id},
            {"name", name},
            {"graphId", graphId},
            {"min", vec3(min)},
            {"max", vec3(max)},
            {"rotation", vec3(rotation)},
            {"seedDomain", seedDomain},
            {"transition", transition},
            {"seed", double(seed)},
            {"enabled", enabled},
            {"visible", visible},
            {"sourceId", sourceId},
            {"contributionOnly", contributionOnly},
            {"overrides", overrides}};
    if(scope!="polygon") out["scope"]=scope;
    if(strength!=1) out["strength"]=strength;
    if(falloff!=1) out["falloff"]=falloff;
    if(priority!=0) out["priority"]=priority;
    if(excludeVegetation) out["excludeVegetation"]=true;
    if(foundation) out["foundation"]=true;
    if (!polygon.empty()) {
        QJsonArray points;
        for (auto p : polygon) points.append(QJsonArray{p.x(), p.y()});
        out["polygon"] = points;
    }
    return out;
}
bool PcgVolume::fromJson(const QJsonObject &o, PcgVolume &out, QString &error) {
    if (!text(o, "id", out.id) || !text(o, "name", out.name, false) ||
        !text(o, "graphId", out.graphId, false) || !readVec3(o["min"], out.min) ||
        !readVec3(o["max"], out.max) ||
        !readVec3(o.contains("rotation") ? o.value("rotation") : QJsonValue(QJsonArray{0, 0, 0}),
                  out.rotation) ||
        !o["transition"].isDouble()) {
        error = "PCG 范围数据无效";
        return false;
    }
    out.polygon.clear();
    if (o.contains("polygon")) {
        const auto points = o["polygon"].toArray();
        if (!o["polygon"].isArray() || points.size() > qsizetype(MaxPolygonPoints)) {
            error = "范围轮廓格式无效或超过 256 个顶点";
            return false;
        }
        for (const auto p : points) {
            const auto pair = p.toArray();
            if (pair.size() != 2 || !pair.at(0).isDouble() || !pair.at(1).isDouble()) {
                error = "范围轮廓顶点必须包含两个数值";
                return false;
            }
            out.polygon.emplace_back(pair.at(0).toDouble(), pair.at(1).toDouble());
        }
        if (!out.validPolygon(error)) return false;
    }
    out.transition = std::clamp(float(o["transition"].toDouble()), 0.f, 4096.f);
    double seed = o["seed"].toDouble(1);
    if (!std::isfinite(seed) || seed < 0 || seed > 4294967295. || std::floor(seed) != seed) {
        error = "种子必须为0…4294967295的整数";
        return false;
    }
    out.seed = uint32_t(seed);
    out.seedDomain = o["seedDomain"].toString();
    out.overrides = o["overrides"].toObject();
    out.enabled = o["enabled"].toBool(true);
    out.visible = o["visible"].toBool(true);
    out.sourceId = o["sourceId"].toString();
    out.contributionOnly = o["contributionOnly"].toBool(true);
    out.scope=o.value("scope").toString("polygon");
    out.strength=o.value("strength").toDouble(1);
    out.falloff=o.value("falloff").toDouble(1);
    out.priority=o.value("priority").toInt();
    out.excludeVegetation=o.value("excludeVegetation").toBool();
    out.foundation=o.value("foundation").toBool();
    if(!out.validScope() || (o.contains("scope")&&!o["scope"].isString()) ||
       (o.contains("strength")&&!o["strength"].isDouble()) ||
       (o.contains("falloff")&&!o["falloff"].isDouble()) ||
       (o.contains("priority")&&(!o["priority"].isDouble() || o["priority"].toDouble()!=out.priority)) ||
       (o.contains("foundation")&&!o["foundation"].isBool()) ||
       (o.contains("excludeVegetation")&&!o["excludeVegetation"].isBool())) {
        error="请检查范围类型、绑定地形、强度、过渡曲线和优先级";
        return false;
    }
    return true;
}

QJsonObject StructureAsset::toJson(bool includeBlocks) const {
    QJsonArray b, m, entitiesJson, partsJson;
    for (const auto &part : parts) partsJson.append(part.toJson(includeBlocks));
    for (auto &e : entities)
        entitiesJson.append(
            QJsonObject{{"position", vec3(e.position)}, {"nbt", QString::fromLatin1(e.nbt.toBase64())}});
    for (auto &v : markers)
        m.append(v);
    if (includeBlocks)
        for (auto &v : blocks)
            b.append(QJsonObject{{"x", v.x},
                                 {"y", v.y},
                                 {"z", v.z},
                                 {"state", v.state},
                                 {"nbt", QString::fromLatin1(v.nbt.toBase64())}});
    return {{"id", id},
            {"name", name},
            {"sourcePath", sourcePath},
            {"format", format},
            {"width", width},
            {"height", height},
            {"depth", depth},
            {"pivot", vec3(pivot)},
            {"groundBlend", groundBlend},
            {"category", category},
            {"placement", placement},
            {"markers", m},
            {"blocks", b},
            {"entities", entitiesJson},
            {"parts", partsJson},
            {"modelOrigin", vec3(modelOrigin)},
            {"diagnostic", diagnostic},
            {"defaultRotation", vec3(defaultRotation)},
            {"defaultScale", vec3(defaultScale)}};
}
bool StructureAsset::fromJson(const QJsonObject &o, StructureAsset &out, QString &error) {
    if (!text(o, "id", out.id) || !text(o, "name", out.name, false) ||
        !text(o, "sourcePath", out.sourcePath, false) || !text(o, "format", out.format, false) ||
        !readVec3(o["pivot"], out.pivot)) {
        error = "结构资产数据无效";
        return false;
    }
    out.groundBlend = 0;
    if (!readInteger(o["width"], out.width, 0, 4096) ||
        !readInteger(o["height"], out.height, 0, 4096) ||
        !readInteger(o["depth"], out.depth, 0, 4096) ||
        (o.contains("groundBlend") && !readInteger(o["groundBlend"], out.groundBlend, 0, 2)) ||
        !o["blocks"].isArray()) {
        error = "结构尺寸、地基参数或方块列表无效";
        return false;
    }
    out.placement = o["placement"].toString("place");
    out.markers.clear();
    for (const auto &v : o["markers"].toArray())
        out.markers << v.toString();
    out.blocks.clear();
    for (const auto &v : o["blocks"].toArray()) {
        auto b = v.toObject();
        StructureBlock block;
        if (!v.isObject() || !readInteger(b["x"], block.x, 0, out.width - 1) ||
            !readInteger(b["y"], block.y, 0, out.height - 1) ||
            !readInteger(b["z"], block.z, 0, out.depth - 1) || !b["state"].isString()) {
            error = "方块坐标必须是结构范围内的整数，方块状态必须是文本";
            return false;
        }
        block.state = b["state"].toString();
        block.nbt = QByteArray::fromBase64(b["nbt"].toString().toLatin1());
        out.blocks.push_back(std::move(block));
    }
    out.entities.clear();
    for (auto e : o["entities"].toArray()) {
        StructureEntity entity;
        if (!readVec3(e.toObject()["position"], entity.position)) {
            error = "实体坐标无效";
            return false;
        }
        entity.nbt = QByteArray::fromBase64(e.toObject()["nbt"].toString().toLatin1());
        out.entities.push_back(entity);
    }
    out.category = o["category"].toString();
    if (out.category.isEmpty() && std::any_of(out.blocks.begin(), out.blocks.end(), [](const auto &b) {
            return b.state.section('[', 0, 0).endsWith("_leaves");
        }))
        out.category = "plant";
    if (out.category == "plant" || out.category == "building" || out.category == "cave" ||
        out.category.isEmpty())
        out.category = out.isOpen() ? "open" : "closed";
    out.parts.clear();out.modelOrigin={};
    if (o.contains("modelOrigin") && !readVec3(o["modelOrigin"], out.modelOrigin)) { error="建筑原点无效"; return false; }
    if (o.contains("parts") && (!o["parts"].isArray() || o["parts"].toArray().size()>4096)) {error="部件列表无效";return false;}
    for (auto v : o["parts"].toArray()) { StructurePart part; if (!StructurePart::fromJson(v.toObject(), part, error)) return false; out.parts.push_back(std::move(part)); }
    if (!validModel(out,error)) return false;
    out.diagnostic = o["diagnostic"].toString();
    if (o.contains("defaultRotation") && !readVec3(o["defaultRotation"], out.defaultRotation)) {
        error = "资产默认旋转无效";
        return false;
    }
    if (o.contains("defaultScale") && !readVec3(o["defaultScale"], out.defaultScale)) {
        error = "资产默认缩放无效";
        return false;
    }
    return out.width >= 0 && out.width <= 4096 && out.height >= 0 && out.height <= 4096 && out.depth >= 0 &&
           out.depth <= 4096;
}
QJsonObject AssetPreset::toJson() const {
    return {{"id", id},
            {"name", name},
            {"assetId", assetId},
            {"filePath", filePath},
            {"position", vec3(position)},
            {"rotation", vec3(rotation)},
            {"scale", vec3(scale)},
            {"enabled", enabled}};
}
bool AssetPreset::fromJson(const QJsonObject &o, AssetPreset &out, QString &error) {
    if (!text(o, "id", out.id) || !text(o, "name", out.name, false) || !text(o, "assetId", out.assetId) ||
        !readVec3(o["position"], out.position) || !readVec3(o["rotation"], out.rotation) ||
        !readVec3(o["scale"], out.scale)) {
        error = "资产预设数据无效";
        return false;
    }
    out.filePath = o["filePath"].toString();
    out.enabled = o["enabled"].toBool(true);
    return true;
}
int RiverProfile::depthAt(int band) const {
    if (band>=0 && band<int(depths.size())) return depths[band];
    const double d=(2.*band+(width%2?0:1))/width;
    return std::max(1,qRound(depth*(1.-d*d*d)));
}
QJsonObject RiverProfile::toJson() const {
    QJsonArray shape;
    for (int d:depths) shape.append(d);
    QJsonObject cells;
    for (auto it=paint.cbegin();it!=paint.cend();++it) cells[QString::number(it.key())]=it.value();
    return {{"id",id},{"name",name},{"width",width},{"depth",depth},{"bank",bank},
            {"sideWidth",sideWidth},{"bedLayers",bedLayers},{"bed",bed},{"side",side},
            {"shore",shore},{"depths",shape},{"paint",cells}};
}
bool RiverProfile::fromJson(const QJsonObject &o,RiverProfile &r,QString &error) {
    if (!text(o,"id",r.id) || !text(o,"name",r.name) ||
        !readInteger(o["width"],r.width,2,256) || !readInteger(o["depth"],r.depth,1,64) ||
        !readInteger(o["bank"],r.bank,0,24) || !readInteger(o["sideWidth"],r.sideWidth,0,32) ||
        !readInteger(o["bedLayers"],r.bedLayers,1,16) || !o["bed"].isString() ||
        !o["side"].isString() || !o["shore"].isString() ||
        !o["depths"].isArray() || !o["paint"].isObject()) {
        error="河道截面尺寸或材质无效";return false;
    }
    r.bed=o["bed"].toString();r.side=o["side"].toString();r.shore=o["shore"].toString();
    const auto shape=o["depths"].toArray();
    const int bands=(r.width+1)/2;
    if (!shape.isEmpty() && shape.size()!=bands) {error="截面列数与河宽不符";return false;}
    r.depths.clear();r.paint.clear();
    for (const auto d:shape) {
        int h;
        if (!readInteger(d,h,1,r.depth)) {error="截面深度越界";return false;}
        r.depths.push_back(h);
    }
    const auto cells=o["paint"].toObject();
    for (auto it=cells.begin();it!=cells.end();++it) {
        bool ok=false;
        const int k=it.key().toInt(&ok);
        if (!ok || QString::number(k)!=it.key() || k<0 || k/16>=bands ||
            k%16>=r.bedLayers || !it.value().isString() || it.value().toString().isEmpty()) {
            error="截面方块位置或材质无效";return false;
        }
        r.paint[k]=it.value().toString();
    }
    return true;
}
QJsonObject WaterNode::style() const {
    auto o=toJson();
    for (auto k:{"id","name","position","enabled","basin","excludeSea","individual","alternate","fluid","automatic","locked"}) o.remove(k);
    return o;
}
bool WaterNode::applyStyle(const QJsonObject &patch,QString &error) {
    const auto fields=style();
    auto o=toJson();
    for (auto it=patch.begin();it!=patch.end();++it)
        if (fields.contains(it.key())) o[it.key()]=it.value();
    WaterNode next;
    if (!fromJson(o,next,error)) return false;
    *this=std::move(next);
    return true;
}
QJsonObject WaterNode::fluid() const {
    return {{"kind",lava?"lava":"water"},{"viscosity",viscosity},{"speed",speed},{"cooling",cooling},
            {"crust",crust},{"accretion",accretion},{"glow",glow},{"contact",contact}};
}
bool WaterNode::setFluid(QJsonObject changes,QString &error) {
    auto data=fluid();
    for(auto i=changes.constBegin();i!=changes.constEnd();++i) {
        if(!data.contains(i.key())){error="未知流体设置";return false;}
        data[i.key()]=i.value();
    }
    if((data["kind"]!="water"&&data["kind"]!="lava")||
       !readInteger(data["viscosity"],viscosity,0,100)||!readInteger(data["speed"],speed,1,400)||
       !readInteger(data["cooling"],cooling,0,32768)||!readInteger(data["crust"],crust,0,100)||
       !readInteger(data["accretion"],accretion,0,16)||!readInteger(data["glow"],glow,0,100)||
       !readInteger(data["contact"],contact,0,2)) {error="流体参数超出范围";return false;}
    lava=data["kind"]=="lava";
    return true;
}
QJsonObject WaterNode::toJson() const {
    QJsonObject data{{"id",id},{"name",name},{"position",vec3(position)},{"enabled",enabled},
                     {"bed",bed},{"bank",bank},{"basin",basin},{"shore",shore},
                     {"bedGraph",bedGraph},{"shoreGraph",shoreGraph}};
    if (!excludeSea && (lava||fluid()!=WaterNode{}.fluid())) data["fluid"]=fluid();
    if (automatic)data["automatic"]=true;
    if (locked)data["locked"]=true;
    if (excludeSea) data["excludeSea"]=true;
    if (individual) data["individual"]=true;
    if (!alternate.isEmpty()) data["alternate"]=alternate;
    if (!basin) {
        data["profileId"]=profileId;
        data["useProfile"]=useProfile;
        data["width"]=width;
        data["depth"]=depth;
        data["side"]=side;
        data["sideWidth"]=sideWidth;
        data["bedLayers"]=bedLayers;
    }
    return data;
}
bool WaterNode::fromJson(const QJsonObject &o, WaterNode &n, QString &error) {
    if (!text(o,"id",n.id) || !text(o,"name",n.name) || !readVec3(o["position"],n.position) ||
        (o.contains("width") && !readInteger(o["width"],n.width,2,256)) ||
        (o.contains("bank") && !readInteger(o["bank"],n.bank,0,24)) ||
        (o.contains("bed") && !o["bed"].isString()) ||
        (o.contains("basin") && !o["basin"].isBool()) ||
        (o.contains("excludeSea") && !o["excludeSea"].isBool()) ||
        (o.contains("profileId") && !o["profileId"].isString()) ||
        (o.contains("individual") && !o["individual"].isBool()) ||
        (o.contains("alternate") && !o["alternate"].isObject()) ||
        (o.contains("useProfile") && !o["useProfile"].isBool()) ||
        (o.contains("side") && !o["side"].isString()) ||
        (o.contains("sideWidth") && !readInteger(o["sideWidth"],n.sideWidth,0,32)) ||
        (o.contains("bedLayers") && !readInteger(o["bedLayers"],n.bedLayers,1,16)) ||
        (o.contains("shore") && !o["shore"].isString()) ||
        (o.contains("bedGraph") && !o["bedGraph"].isString()) ||
        (o.contains("shoreGraph") && !o["shoreGraph"].isString()) ||
        (o.contains("depth") && !readInteger(o["depth"],n.depth,1,64)) ||
        (o.contains("enabled") && !o["enabled"].isBool()) ||
        (o.contains("followGround") && !o["followGround"].isBool())) {
        error="水源需要有效位置、2–256 格宽度和 1–64 格水深";
        return false;
    }
    n.bed=o["bed"].toString("minecraft:gravel");
    // Early lake placements had no discriminator, just the generated name.
    n.excludeSea=o["excludeSea"].toBool();
    if((o.contains("fluid") && (!o["fluid"].isObject() || n.excludeSea)) ||
       (o.contains("automatic")&&!o["automatic"].isBool()) || (o.contains("locked")&&!o["locked"].isBool())) {
        error="无效的水源类型或锁定状态";return false;
    }
    n.automatic=o["automatic"].toBool();n.locked=o["locked"].toBool();
    if(!n.setFluid(o["fluid"].toObject(),error))return false;
    n.basin=o.contains("basin") ? o["basin"].toBool() : n.name.startsWith("湖泊 · ");
    if (n.basin) { n.width=9; n.depth=3; }
    n.shore=o["shore"].toString();
    n.bedGraph=o["bedGraph"].toString();
    n.shoreGraph=o["shoreGraph"].toString();
    n.individual=o["individual"].toBool();
    n.alternate=o["alternate"].toObject();
    if (!n.basin) {
        n.side=o["side"].toString();
        n.profileId=o["profileId"].toString();
        n.useProfile=o["useProfile"].toBool();
    }
    n.enabled=o["enabled"].toBool(true);
    return true;
}
QJsonObject WaterEdge::toJson() const {
    QJsonObject o{{"id",id},{"from",from},{"to",to},{"mode",mode},{"meander",meander},{"fallAt",fallAt},{"enabled",enabled}};
    if(maxCut!=32)o["maxCut"]=maxCut;
    if(automatic)o["automatic"]=true;
    if(locked)o["locked"]=true;
    return o;
}
bool WaterEdge::fromJson(const QJsonObject &o, WaterEdge &e, QString &error) {
    if (!text(o,"id",e.id) || !text(o,"from",e.from) || !text(o,"to",e.to) ||
        (o.contains("mode") && !o["mode"].isString()) ||
        (o.contains("maxCut") && !readInteger(o["maxCut"],e.maxCut,0,384)) ||
        (o.contains("automatic")&&!o["automatic"].isBool()) || (o.contains("locked")&&!o["locked"].isBool()) ||
        (o.contains("meander") && !readInteger(o["meander"],e.meander,0,100)) ||
        (o.contains("fallAt") && !readInteger(o["fallAt"],e.fallAt,5,95)) ||
        (o.contains("enabled") && !o["enabled"].isBool())) {
        error="水道连接或参数无效";return false;
    }
    e.automatic=o["automatic"].toBool();e.locked=o["locked"].toBool();
    e.mode=o["mode"].toString("auto");
    e.enabled=o["enabled"].toBool(true);
    return true;
}
QJsonObject CaveMarker::toJson() const {
    return {{"id", id},         {"assetId", assetId}, {"kind", kind}, {"position", vec3(position)},
            {"end", vec3(end)}, {"enabled", enabled}, {"name",name}, {"rotation",vec3(rotation)}};
}
bool CaveMarker::fromJson(const QJsonObject &o, CaveMarker &out, QString &error) {
    out.name=o["name"].toString();
    if(o.contains("rotation")&&!readVec3(o["rotation"],out.rotation)){error="开口旋转无效";return false;}
    if (!text(o, "id", out.id) || !text(o, "assetId", out.assetId) || !text(o, "kind", out.kind) ||
        !readVec3(o["position"], out.position)) {
        error = "洞穴标记数据无效";
        return false;
    }
    if (o.contains("end")) {
        if (!readVec3(o["end"], out.end)) {
            error = "洞穴标记终点必须是有效三维数值坐标";
            return false;
        }
    } else
        out.end = out.position;
    out.enabled = o["enabled"].toBool(true);
    return true;
}

QJsonObject saveCreation(const CreationState &s) {
    QJsonArray g, v, a, p, c;
    QJsonArray profiles;
    for (const auto &profile:s.riverProfiles) profiles.append(profile.toJson());
    for (auto &x : s.graphs)
        g.append(x.toJson());
    for (auto &x : s.volumes)
        v.append(x.toJson());
    for (auto &x : s.assets)
        a.append(x.toJson());
    for (auto &x : s.presets)
        p.append(x.toJson());
    QJsonArray waterNodes,waterEdges;
    for (const auto &x:s.waterNodes) waterNodes.append(x.toJson());
    for (const auto &x:s.waterEdges) waterEdges.append(x.toJson());
    QJsonArray beds;
    for (auto it=s.bedEdits.cbegin(); it!=s.bedEdits.cend(); ++it) {
        QJsonArray row{it.key().first,it.key().second,it->owner,it->height,it->material};
        if (it->reference!=-9999) row.append(it->reference);
        beds.append(row);
    }
    for (auto &x : s.caveMarkers)
        c.append(x.toJson());
    QJsonArray library;
    for (const auto &asset : s.pcgAssets)
        library.append(asset.toJson());
    QJsonObject foldersByAsset;
    for (auto it = s.assetFolders.cbegin(); it != s.assetFolders.cend(); ++it)
        foldersByAsset[it.key()] = it.value();
    QJsonObject out{{"folders", QJsonArray::fromStringList(s.folders)},
            {"assetFolders", foldersByAsset},
            {"pcgAssets", library},
            {"version", 1},
            {"graphs", g},
            {"volumes", v},
            {"assets", a},
            {"presets", p},
            {"riverProfiles",profiles},
            {"waterNodes",waterNodes},{"waterEdges",waterEdges},{"bedEdits",beds},
            {"caveMarkers", c}};
    if(!s.mappings.empty()) {
        QJsonArray list;
        for(const auto &m:s.mappings)list.append(m.toJson());
        out["mappings"]=list;
    }
    if (!s.roadNodes.empty() || !s.roadEdges.empty()) {
        QJsonArray nodes, edges;
        for (const auto &n : s.roadNodes) nodes.append(n.toJson());
        for (const auto &e : s.roadEdges) edges.append(e.toJson());
        out["structureRoadNodes"] = nodes;
        out["structureRoadEdges"] = edges;
    }
    for (const auto *key : {"roadStyles", "roadNodes", "roadEdges"})
        if (s.archivedNetworks.contains(key)) out[key] = s.archivedNetworks.value(key);
    return out;
}
bool loadCreation(const QJsonObject &o, CreationState &s, QString &error) {
    if (o.isEmpty()) {
        s = {};
        return true;
    }
    auto arr = [&](const char *k) { return o[k].isArray() && o[k].toArray().size() <= 4096; };
    for (auto k : {"graphs", "volumes", "assets", "presets", "caveMarkers"})
        if (!arr(k)) {
            error = "创作数据数组无效";
            return false;
        }
    s = {};
    for (auto f : o["folders"].toArray())
        s.folders.append(f.toString());
    const auto locations = o["assetFolders"].toObject();
    for (auto it = locations.begin(); it != locations.end(); ++it)
        s.assetFolders.insert(it.key(), it.value().toString());
    if(o.contains("mappings") && !arr("mappings")){error="颜色映射列表无效";return false;}
    for(const auto &v:o["mappings"].toArray()) {
        auto item=v.toObject();
        s.mappings.push_back({item.value("id").toString(),item.value("name").toString(),item.value("parameters").toObject()});
    }
    for (const auto &v : o["graphs"].toArray()) {
        PcgGraph x;
        if (!PcgGraph::fromJson(v.toObject(), x, error))
            return false;
        s.graphs.push_back(std::move(x));
    }
    for (const auto &v : o["volumes"].toArray()) {
        PcgVolume x;
        if (!PcgVolume::fromJson(v.toObject(), x, error))
            return false;
        s.volumes.push_back(std::move(x));
    }
    for (const auto &v : o["assets"].toArray()) {
        StructureAsset x;
        if (!StructureAsset::fromJson(v.toObject(), x, error))
            return false;
        s.assets.push_back(std::move(x));
    }
    for (const auto &v : o["presets"].toArray()) {
        AssetPreset x;
        if (!AssetPreset::fromJson(v.toObject(), x, error))
            return false;
        s.presets.push_back(std::move(x));
    }
    if (o.contains("riverProfiles") && !arr("riverProfiles")) {error="河道截面列表无效";return false;}
    for (const auto &v:o["riverProfiles"].toArray()) {
        RiverProfile x;
        if (!RiverProfile::fromJson(v.toObject(),x,error)) return false;
        s.riverProfiles.push_back(std::move(x));
    }
    for (const auto *key : {"roadStyles", "roadNodes", "roadEdges"}) {
        if (!o.contains(key)) continue;
        if (!arr(key)) {
            error = "旧版场景数据无效";
            return false;
        }
        s.archivedNetworks.insert(key, o.value(key));
    }
    if (o.contains("bedEdits")) {
        const auto beds=o.value("bedEdits").toArray();
        if (!o.value("bedEdits").isArray() || beds.size()>1000000) {
            error="河床编辑数据无效或超过 100 万列";
            return false;
        }
        for (const auto &item:beds) {
            const auto row=item.toArray();
            const int x=row.at(0).toInt(INT_MAX), z=row.at(1).toInt(INT_MAX);
            const int h=row.at(3).toInt(INT_MAX);
            const int reference=row.size()==6?row.at(5).toInt(INT_MAX):-9999;
            if ((row.size()!=5 && row.size()!=6) || (row.size()==6 && (reference < -63 || reference>319)) ||
                x < -10000000 || x>10000000 || z < -10000000 || z>10000000 ||
                h < -63 || h>319 || row.at(2).toString().isEmpty() || !row.at(4).isString() ||
                s.bedEdits.contains({x,z})) {
                error="河床编辑坐标或材质无效";
                return false;
            }
            s.bedEdits.insert({x,z},BedEdit{row.at(2).toString(),h,row.at(4).toString(),reference});
        }
    }
    for (auto key : {"structureRoadNodes", "structureRoadEdges"})
        if (o.contains(key) && !arr(key)) { error = "路网节点或连接列表无效"; return false; }
    for (const auto &v : o["structureRoadNodes"].toArray()) {
        RoadNode n;
        if (!RoadNode::fromJson(v.toObject(), n, error)) return false;
        s.roadNodes.push_back(std::move(n));
    }
    for (const auto &v : o["structureRoadEdges"].toArray()) {
        RoadEdge e;
        if (!RoadEdge::fromJson(v.toObject(), e, error)) return false;
        s.roadEdges.push_back(std::move(e));
    }
    for (auto key:{"waterNodes","waterEdges"})
        if (o.contains(key) && !arr(key)) {error="水系数据列表无效";return false;}
    for (const auto &v:o["waterNodes"].toArray()) {
        WaterNode n;
        if (!WaterNode::fromJson(v.toObject(),n,error)) return false;
        s.waterNodes.push_back(std::move(n));
    }
    for (const auto &v:o["waterEdges"].toArray()) {
        WaterEdge e;
        if (!WaterEdge::fromJson(v.toObject(),e,error)) return false;
        s.waterEdges.push_back(std::move(e));
    }
    for (const auto &v : o["caveMarkers"].toArray()) {
        CaveMarker x;
        if (!CaveMarker::fromJson(v.toObject(), x, error))
            return false;
        s.caveMarkers.push_back(std::move(x));
    }
    if (o.contains("pcgAssets")) {
        if (!arr("pcgAssets")) {
            error = "PCG资产库无效";
            return false;
        }
        QSet<QString> ids;
        for (const auto &value : o["pcgAssets"].toArray()) {
            PcgAsset asset;
            if (!PcgAsset::fromJson(value.toObject(), asset, error))
                return false;
            if (value.toObject()["version"].toInt() == 1 &&
                !indexGraph(s, value.toObject(), asset.volume.graphId, error))
                return false;
            if (ids.contains(asset.id)) {
                error = "PCG资产ID重复";
                return false;
            }
            ids.insert(asset.id);
            s.pcgAssets.push_back(std::move(asset));
        }
    }
    resolveMappings(s);
    return validateCreation(s, error);
}

QJsonObject PcgAsset::toJson() const {
    return {{"type", "pcg-volume"}, {"version", 2}, {"id", id}, {"name", name}, {"volume", volume.toJson()}};
}
bool PcgAsset::fromJson(const QJsonObject &o, PcgAsset &out, QString &error) {
    const int version = o["version"].toInt();
    if (o["type"] != "pcg-volume" || (version != 1 && version != 2) || !text(o, "id", out.id) ||
        !text(o, "name", out.name, false) ||
        !PcgVolume::fromJson(o["volume"].toObject(), out.volume, error) || !out.volume.sourceId.isEmpty()) {
        error = "PCG范围资产无效";
        return false;
    }
    return true;
}
bool importStructureJson(const QString &path, StructureAsset &asset, QString &error) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        error = f.errorString();
        return false;
    }
    QJsonParseError p;
    auto d = QJsonDocument::fromJson(f.readAll(), &p);
    if (p.error != QJsonParseError::NoError || !d.isObject()) {
        error = "结构 JSON 无效；Sponge/WorldEdit NBT 导入将在资产解析器中继续扩展";
        return false;
    }
    if (!StructureAsset::fromJson(d.object(), asset, error))
        return false;
    asset.sourcePath = QFileInfo(path).absoluteFilePath();
    asset.format = "worldbench-structure-json";
    return true;
}

CaveAnalysis analyzeCave(const std::vector<uint8_t> &solid, int width, int height, int depth,
                         const std::vector<QVector3D> &portals, const std::vector<QVector3D> &interiorSeeds) {
    StructureAsset asset;
    asset.id = "analysis";
    asset.width = width;
    asset.height = height;
    asset.depth = depth;
    if (width < 1 || height < 1 || depth < 1 || solid.size() != size_t(width) * height * depth)
        return {};
    for (int y = 0; y < height; ++y)
        for (int z = 0; z < depth; ++z)
            for (int x = 0; x < width; ++x)
                if (solid[(y * depth + z) * width + x])
                    asset.blocks.push_back({x, y, z, "minecraft:stone"});
    std::vector<CaveMarker> markers;
    for (auto p : portals) {
        CaveMarker m;
        m.assetId = asset.id;
        m.kind = "portal";
        m.position = m.end = p;
        markers.push_back(m);
    }
    for (auto p : interiorSeeds) {
        CaveMarker m;
        m.assetId = asset.id;
        m.kind = "interior";
        m.position = m.end = p;
        markers.push_back(m);
    }
    return analyzeAssetCave(asset, markers);
}

} // namespace wb
