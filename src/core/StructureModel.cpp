#include "StructureModel.h"
#include "NbtPayload.h"
#include <QCryptographicHash>
#include <QSet>
#include <QUuid>
#include <cmath>
#include <tuple>

namespace wb {
bool structureSeals(const QString &s) {
    const auto name = s.section('[', 0, 0);
    return name != "minecraft:air" && name != "minecraft:cave_air" && name != "minecraft:void_air" &&
           !(name.endsWith("_slab") && !s.contains("type=double")) && !name.endsWith("_stairs") &&
           !name.endsWith("_door") && !name.endsWith("_trapdoor") && !name.endsWith("_fence") &&
           !name.endsWith("_fence_gate") && !name.endsWith("_wall") && !name.endsWith("glass_pane") &&
           name != "minecraft:iron_bars" && name != "minecraft:water" && name != "minecraft:lava";
}
std::optional<QVector3D> pairedOffset(const BlockState &s) {
    auto half = s.properties.value("half");
    if (half == "lower")
        return QVector3D(0, 1, 0);
    if (half == "upper")
        return QVector3D(0, -1, 0);
    if (s.name.endsWith("_bed")) {
        auto facing = s.properties.value("facing");
        QVector3D direction;
        if (facing == "north")
            direction = {0, 0, -1};
        else if (facing == "south")
            direction = {0, 0, 1};
        else if (facing == "east")
            direction = {1, 0, 0};
        else if (facing == "west")
            direction = {-1, 0, 0};
        if (!direction.isNull())
            return direction * (s.properties.value("part") == "head" ? -1 : 1);
    }
    return {};
}
QMatrix4x4 openingMatrix(const CaveMarker &m) {
    auto center = (m.position + m.end + QVector3D(1, 1, 1)) * .5f;
    QMatrix4x4 pose;
    pose.translate(center);
    pose.rotate(m.rotation.z(), 0, 0, 1);
    pose.rotate(m.rotation.y(), 0, 1, 0);
    pose.rotate(m.rotation.x(), 1, 0, 0);
    pose.translate(-center);
    return pose;
}
std::vector<QVector3D> openingCells(const StructureAsset &a, const CaveMarker &m) {
    std::vector<QVector3D> cells;
    QVector3D lo, hi;
    for (int k = 0; k < 3; ++k) {
        lo[k] = std::min(m.position[k], m.end[k]);
        hi[k] = std::max(m.position[k], m.end[k]) + 1;
    }
    auto pose = openingMatrix(m), inv = pose.inverted();
    QVector3D low(1e9, 1e9, 1e9), high(-1e9, -1e9, -1e9);
    for (int c = 0; c < 8; ++c) {
        auto v =
            pose.map(QVector3D(c & 1 ? hi.x() : lo.x(), c & 2 ? hi.y() : lo.y(), c & 4 ? hi.z() : lo.z()));
        for (int k = 0; k < 3; ++k) {
            low[k] = std::min(low[k], v[k]);
            high[k] = std::max(high[k], v[k]);
        }
    }
    const QVector3D dimensions(a.width, a.height, a.depth);
    for (int k = 0; k < 3; ++k) {
        low[k] = std::clamp(std::floor(low[k]), 0.f, dimensions[k]);
        high[k] = std::clamp(std::ceil(high[k]), 0.f, dimensions[k]);
    }
    for (int y = int(low.y()); y < int(high.y()); ++y)
        for (int z = int(low.z()); z < int(high.z()); ++z)
            for (int x = int(low.x()); x < int(high.x()); ++x) {
                auto p = inv.map(QVector3D(x + .5f, y + .5f, z + .5f));
                bool inside = true;
                for (int k = 0; k < 3; ++k)
                    inside = inside && p[k] >= lo[k] - .0001 && p[k] < hi[k] - .0001;
                if (inside)
                    cells.push_back({float(x), float(y), float(z)});
            }
    return cells;
}
namespace {
QJsonArray vec(QVector3D v) {
    return {v.x(), v.y(), v.z()};
}
bool readVec(QJsonValue value, QVector3D &out, int limit, bool integer = true) {
    auto a = value.toArray();
    if (a.size() != 3)
        return false;
    for (int i = 0; i < 3; ++i) {
        auto n = a[i].toDouble(1e20);
        if (!std::isfinite(n) || std::abs(n) > limit || (integer && n != std::floor(n)))
            return false;
        out[i] = float(n);
    }
    return true;
}
bool voxelAir(const QString &s) {
    return s == "minecraft:air" || s == "minecraft:cave_air" || s == "minecraft:void_air";
}
} // namespace
QJsonObject StructureModifier::toJson() const {
    return {{"id", id},
            {"type", type},
            {"enabled", enabled},
            {"count", count},
            {"relative", relative},
            {"constant", constant},
            {"relativeOffset", vec(relativeOffset)},
            {"constantOffset", vec(constantOffset)}};
}
bool StructureModifier::fromJson(const QJsonObject &o, StructureModifier &out, QString &error) {
    for (auto key : {"enabled", "relative", "constant"}) {
        if (o.contains(key) && !o[key].isBool()) {
            error = "阵列修改器开关必须为布尔值";
            return false;
        }
    }
    StructureModifier m;
    m.id = o["id"].toString();
    m.type = o["type"].toString();
    m.enabled = o["enabled"].toBool(true);
    m.count = o["count"].toInt();
    m.relative = o["relative"].toBool();
    m.constant = o["constant"].toBool();
    if (m.id.isEmpty() || m.id.size() > 128 || m.type != "array" || m.count < 2 || m.count > 128 ||
        !readVec(o["relativeOffset"], m.relativeOffset, 128, false) ||
        !readVec(o["constantOffset"], m.constantOffset, 4096)) {
        error = "阵列修改器参数无效";
        return false;
    }
    out = m;
    return true;
}
QVector3D partPivot(const StructurePart &p) {
    if (p.customPivot)
        return p.pivot;
    if (!p.shape.isEmpty())
        return {std::floor(p.shapeSize.x() / 2), std::floor(p.shapeSize.y() / 2),
                std::floor(p.shapeSize.z() / 2)};
    QVector3D lo(4096, 4096, 4096), hi(-4096, -4096, -4096);
    for (const auto &b : p.blocks)
        for (int k = 0; k < 3; ++k) {
            float n = k == 0 ? b.x : k == 1 ? b.y : b.z;
            lo[k] = std::min(lo[k], n);
            hi[k] = std::max(hi[k], n + 1);
        }
    if (p.blocks.empty())
        return {};
    auto v = (lo + hi) * .5f;
    for (int k = 0; k < 3; ++k)
        v[k] = std::floor(v[k]);
    return v;
}
bool evaluateModifiers(const StructurePart &source, StructurePart &result, QString &error) {
    result = source;
    result.modifiers.clear();
    if (source.modifiers.size() > 8) {
        error = "每个部件最多8个修改器";
        return false;
    }
    QSet<QString> ids;
    for (const auto &m : source.modifiers) {
        StructureModifier checked;
        if (!StructureModifier::fromJson(m.toJson(), checked, error) || ids.contains(m.id)) {
            error = "修改器参数或标识无效";
            return false;
        }
        ids.insert(m.id);
        if (!m.enabled)
            continue;
        if (result.blocks.size() * size_t(m.count) > ModelBlockLimit ||
            result.entities.size() * size_t(m.count) > 16384) {
            error = "阵列超过建筑预算";
            return false;
        }
        auto untransformed = result;
        untransformed.position = {};
        untransformed.rotation = {};
        untransformed.scale = {1, 1, 1};
        auto bounds = partBounds(untransformed);
        auto size = bounds.second - bounds.first;
        QVector3D offset;
        for (int k = 0; k < 3; ++k)
            offset[k] = std::round((m.relative ? size[k] * m.relativeOffset[k] : 0) +
                                   (m.constant ? m.constantOffset[k] : 0));
        auto blocks = result.blocks;
        auto entities = result.entities;
        for (int i = 1; i < m.count; ++i) {
            auto delta = offset * i;
            for (auto b : blocks) {
                b.x += qRound(delta.x());
                b.y += qRound(delta.y());
                b.z += qRound(delta.z());
                if (std::abs(b.x) > 4096 || std::abs(b.y) > 4096 || std::abs(b.z) > 4096) {
                    error = "阵列超出工作区";
                    return false;
                }
                result.blocks.push_back(b);
            }
            for (auto e : entities) {
                e.position += delta;
                result.entities.push_back(e);
            }
        }
        result.shape.clear();
        result.shapeVertices.clear();
    }
    return true;
}
QJsonObject StructurePart::toJson(bool includeBlocks) const {
    QJsonArray b, e, vertices, modifiersJson;
    for (const auto &m : modifiers)
        modifiersJson.append(m.toJson());
    for (auto v : shapeVertices)
        vertices.append(vec(v));
    if (includeBlocks)
        for (auto &v : blocks)
            b.append(QJsonObject{{"x", v.x},
                                 {"y", v.y},
                                 {"z", v.z},
                                 {"state", v.state},
                                 {"nbt", QString::fromLatin1(v.nbt.toBase64())}});
    for (auto &v : entities)
        e.append(QJsonObject{{"position", vec(v.position)}, {"nbt", QString::fromLatin1(v.nbt.toBase64())}});
    return {{"id", id},
            {"name", name},
            {"shape", shape},
            {"shapeSize", vec(shapeSize)},
            {"shapeHollow", shapeHollow},
            {"shapeThickness", shapeThickness},
            {"shapeSides", shapeSides},
            {"shapeFrame", shapeFrame},
            {"partPivot", vec(pivot)},
            {"customPivot", customPivot},
            {"modifiers", modifiersJson},
            {"shapeStepDepth", shapeStepDepth},
            {"shapeVertices", vertices},
            {"position", vec(position)},
            {"rotation", vec(rotation)},
            {"scale", vec(scale)},
            {"visible", visible},
            {"subtract", subtract},
            {"blocks", b},
            {"entities", e}};
}
bool StructurePart::fromJson(const QJsonObject &o, StructurePart &out, QString &error) {
    for (auto key : {"visible", "subtract", "shapeHollow", "shapeFrame", "customPivot"}) {
        if (o.contains(key) && !o[key].isBool()) {
            error = "建筑部件开关必须为布尔值";
            return false;
        }
    }
    StructurePart p;
    p.id = o["id"].toString();
    p.name = o["name"].toString();
    if (p.id.isEmpty() || p.id.size() > 96 || p.name.size() > 256 ||
        !readVec(o["position"], p.position, 4096) || !readVec(o["rotation"], p.rotation, 360) ||
        !readVec(o["scale"], p.scale, 16) || !o["blocks"].isArray() ||
        size_t(o["blocks"].toArray().size()) > ModelBlockLimit) {
        error = "建筑部件数据无效或超过预算";
        return false;
    }
    p.shape = o["shape"].toString();
    if (!p.shape.isEmpty() && !readVec(o["shapeSize"], p.shapeSize, 512)) {
        error = "形状配方尺寸无效";
        return false;
    }
    p.shapeHollow = o["shapeHollow"].toBool();
    p.shapeThickness = o["shapeThickness"].toInt(1);
    p.shapeSides = o["shapeSides"].toInt(6);
    p.shapeFrame = o["shapeFrame"].toBool();
    p.customPivot = o["customPivot"].toBool();
    if (o.contains("partPivot") && !readVec(o["partPivot"], p.pivot, 4096, false)) {
        error = "部件枢轴无效";
        return false;
    }
    if (o.contains("modifiers") && (!o["modifiers"].isArray() || o["modifiers"].toArray().size() > 8)) {
        error = "修改器列表无效";
        return false;
    }
    for (auto value : o["modifiers"].toArray()) {
        StructureModifier m;
        if (!value.isObject() || !StructureModifier::fromJson(value.toObject(), m, error))
            return false;
        p.modifiers.push_back(m);
    }

    p.shapeStepDepth = o["shapeStepDepth"].toInt(2);
    if ((o.contains("shapeVertices") && !o["shapeVertices"].isArray()) ||
        o["shapeVertices"].toArray().size() > 4096 || p.shapeStepDepth < 1 || p.shapeStepDepth > 128) {
        error = "形状控制数据超出范围";
        return false;
    }
    for (auto value : o["shapeVertices"].toArray()) {
        QVector3D v;
        if (!readVec(value, v, 4096, false)) {
            error = "形状控制点无效";
            return false;
        }
        p.shapeVertices.push_back(v);
    }
    // Older pyramids always had four sides, regardless of the unused saved option.
    if (p.shape == "pyramid" && !o.contains("shapeVertices"))
        p.shapeSides = 4;
    if (!p.shape.isEmpty() &&
        (!QStringList{"cuboid", "cylinder", "ellipsoid", "slope", "stairs", "block", "cone", "pyramid",
                      "polygon", "verticalSlope", "dome", "wall", "floor"}
              .contains(p.shape) ||
         p.shapeSize.x() < 1 || p.shapeSize.y() < 1 || p.shapeSize.z() < 1 || p.shapeThickness < 1 ||
         p.shapeThickness > 128 || p.shapeSides < 3 || p.shapeSides > 32)) {
        error = "形状配方无效";
        return false;
    }
    if (!p.shape.isEmpty() && !p.shapeVertices.empty()) {
        auto recipe = p;
        recipe.shapeVertices.clear();
        if (shapeSurface(recipe).vertices.size() != p.shapeVertices.size()) {
            error = "形状控制点数量不匹配";
            return false;
        }
    }
    p.visible = o["visible"].toBool(true);
    p.subtract = o["subtract"].toBool(false);
    for (int i = 0; i < 3; ++i)
        if (int(p.rotation[i]) % 90 || p.scale[i] == 0 || (i == 1 && p.scale[i] < 0)) {
            error = "方块部件旋转必须为90°倍数，缩放为1至16倍整数（X/Z可镜像）";
            return false;
        }
    for (auto v : o["blocks"].toArray()) {
        auto b = v.toObject();
        QVector3D xyz;
        if (!readVec(QJsonArray{b["x"], b["y"], b["z"]}, xyz, 4096) || !b["state"].isString()) {
            error = "部件方块坐标无效";
            return false;
        }
        p.blocks.push_back({int(xyz.x()), int(xyz.y()), int(xyz.z()), b["state"].toString(),
                            QByteArray::fromBase64(b["nbt"].toString().toLatin1())});
    }
    for (auto v : o["entities"].toArray()) {
        StructureEntity e;
        if (!readVec(v.toObject()["position"], e.position, 4096, false)) {
            error = "部件实体坐标无效";
            return false;
        }
        e.nbt = QByteArray::fromBase64(v.toObject()["nbt"].toString().toLatin1());
        p.entities.push_back(e);
    }
    out = std::move(p);
    return true;
}
QMatrix4x4 partMatrix(const StructurePart &p) {
    QMatrix4x4 m;
    m.translate(p.position);
    m.rotate(p.rotation.z(), 0, 0, 1);
    m.rotate(p.rotation.y(), 0, 1, 0);
    m.rotate(p.rotation.x(), 1, 0, 0);
    m.scale(p.scale);
    return m;
}
std::pair<QVector3D, QVector3D> partBounds(const StructurePart &p) {
    if (!p.modifiers.empty()) {
        StructurePart evaluated;
        QString error;
        if (evaluateModifiers(p, evaluated, error))
            return partBounds(evaluated);
    }

    if (p.blocks.empty())
        return {p.position, p.position};
    QVector3D localLo(1e9, 1e9, 1e9), localHi(-1e9, -1e9, -1e9);
    if (p.shape.isEmpty())
        for (auto &b : p.blocks) {
            QVector3D v(b.x, b.y, b.z);
            for (int k = 0; k < 3; ++k) {
                localLo[k] = std::min(localLo[k], v[k]);
                localHi[k] = std::max(localHi[k], v[k] + 1);
            }
        }
    if (!p.shape.isEmpty()) {
        localLo = {};
        localHi = p.shapeSize;
        if (!p.shapeVertices.empty()) {
            localLo = {1e9, 1e9, 1e9};
            localHi = {-1e9, -1e9, -1e9};
            for (auto v : p.shapeVertices)
                for (int k = 0; k < 3; ++k) {
                    localLo[k] = std::min(localLo[k], v[k]);
                    localHi[k] = std::max(localHi[k], v[k]);
                }
        }
    }
    QVector3D lo(1e9, 1e9, 1e9), hi(-1e9, -1e9, -1e9);
    auto m = partMatrix(p);
    for (int c = 0; c < 8; ++c) {
        auto v = m.map(QVector3D(c & 1 ? localHi.x() : localLo.x(), c & 2 ? localHi.y() : localLo.y(),
                                 c & 4 ? localHi.z() : localLo.z()));
        for (int k = 0; k < 3; ++k) {
            lo[k] = std::min(lo[k], v[k]);
            hi[k] = std::max(hi[k], v[k]);
        }
    }
    return {lo, hi};
}
void initializeParts(StructureAsset &a) {
    if (!a.parts.empty()) {
        for (auto &p : a.parts)
            if (!p.customPivot) {
                p.pivot = partPivot(p);
                p.customPivot = true;
            }
        return;
    }
    StructurePart p;
    p.id =
        "source-" + QString::fromLatin1(
                        QCryptographicHash::hash(a.id.toUtf8(), QCryptographicHash::Sha256).toHex().left(24));
    p.name = "原始结构";
    p.blocks = a.blocks;
    p.entities = a.entities;
    p.position = a.modelOrigin;
    p.pivot = partPivot(p);
    p.customPivot = true;
    a.parts.push_back(std::move(p));
}
bool validModel(const StructureAsset &a, QString &error) {
    if (a.parts.size() > 4096) {
        error = "建筑最多包含4096个部件";
        return false;
    }
    for (int k = 0; k < 3; ++k)
        if (!std::isfinite(a.modelOrigin[k]) || std::abs(a.modelOrigin[k]) > 4096 ||
            a.modelOrigin[k] != std::round(a.modelOrigin[k])) {
            error = "建筑原点无效";
            return false;
        }
    size_t count = 0, nbt = 0, entities = 0;
    QSet<QString> ids, states;
    for (auto &p : a.parts) {
        if (p.id.isEmpty() || ids.contains(p.id)) {
            error = "部件标识重复或为空";
            return false;
        }
        ids.insert(p.id);
        for (int k = 0; k < 3; ++k)
            if (!std::isfinite(p.pivot[k]) || std::abs(p.pivot[k]) > 4096) {
                error = "部件枢轴无效";
                return false;
            }
        if (p.modifiers.size() > 8) {
            error = "修改器数量超限";
            return false;
        }

        for (int k = 0; k < 3; ++k)
            if (!std::isfinite(p.position[k]) || std::abs(p.position[k]) > 4096 ||
                p.position[k] != std::round(p.position[k]) || !std::isfinite(p.rotation[k]) ||
                std::abs(p.rotation[k]) > 360 || std::fmod(p.rotation[k], 90) != 0 ||
                !std::isfinite(p.scale[k]) || p.scale[k] == 0 || std::abs(p.scale[k]) > 16 ||
                p.scale[k] != std::round(p.scale[k]) || (k == 1 && p.scale[k] < 0)) {
                error = "部件变换超出整数方块范围";
                return false;
            }
        count += p.blocks.size();
        for (auto &b : p.blocks) {
            if (std::abs(int64_t(b.x)) > 4096 || std::abs(int64_t(b.y)) > 4096 ||
                std::abs(int64_t(b.z)) > 4096) {
                error = "部件局部坐标超限";
                return false;
            }
            if (!states.contains(b.state)) {
                BlockState state;
                if (!parseCreationBlock(b.state, state, error))
                    return false;
                states.insert(b.state);
            }
            nbt += b.nbt.size();
        }
        for (auto &e : p.entities) {
            for (int k = 0; k < 3; ++k)
                if (!std::isfinite(e.position[k]) || std::abs(e.position[k]) > 4096) {
                    error = "部件实体位置无效";
                    return false;
                }
            nbt += e.nbt.size();
        }
        entities += p.entities.size();
        if (entities > 16384) {
            error = "建筑部件最多16384实体";
            return false;
        }
        try {
            for (auto &b : p.blocks)
                if (!b.nbt.isEmpty())
                    patchNbtPayload(b.nbt, {});
            for (auto &e : p.entities)
                patchNbtPayload(e.nbt, {});
        } catch (const std::exception &e) {
            error = QString::fromUtf8(e.what());
            return false;
        }
        if (count > ModelBlockLimit || nbt > 32 * 1024 * 1024) {
            error = "建筑原始部件超过200万方块或32MiB NBT预算";
            return false;
        }
    }
    return true;
}
bool composeParts(StructureAsset &a, QString &error, const QStringList *selectedParts) try {
    if (!validModel(a, error))
        return false;
    using Key = std::tuple<int, int, int>;
    std::map<Key, StructureBlock> cells;
    std::set<Key> selectedCells;
    SharedValues<StructureEntity> entities;
    size_t visits = 0;
    QVector3D low(1e9, 1e9, 1e9), high(-1e9, -1e9, -1e9);
    for (const auto &sourcePart : a.parts) {
        StructurePart p;
        if (!evaluateModifiers(sourcePart, p, error))
            return false;
        if (!p.visible || (p.blocks.empty() && p.entities.empty()))
            continue;
        const bool selected = selectedParts && selectedParts->contains(p.id);
        auto matrix = partMatrix(p);
        int sx = int(std::abs(p.scale.x())), sy = int(p.scale.y()), sz = int(std::abs(p.scale.z()));
        if (p.blocks.size() * size_t(sx) * sy * sz > ModelBlockLimit ||
            (visits += p.blocks.size() * size_t(sx) * sy * sz) > ModelBlockLimit * 4) {
            error = "变换后的方块数量超过建筑预算";
            return false;
        }
        auto bounds = partBounds(p);
        for (int k = 0; k < 3; ++k) {
            low[k] = std::min(low[k], bounds.first[k]);
            high[k] = std::max(high[k], bounds.second[k]);
        }
        if (high.x() - low.x() > 512.01 || high.y() - low.y() > 384.01 || high.z() - low.z() > 512.01 ||
            double(high.x() - low.x()) * (high.y() - low.y()) * (high.z() - low.z()) > 16000000.1) {
            error = "建筑包围范围超过512×384×512或1600万格预算";
            return false;
        }
        QHash<QString, BlockState> parsedStates;
        QHash<QString, QString> transformedStates;
        for (auto &b : p.blocks) {
            if (!parsedStates.contains(b.state)) {
                BlockState parsed;
                if (!parseCreationBlock(b.state, parsed, error))
                    return false;
                parsedStates.insert(b.state, parsed);
            }
            auto state = parsedStates.value(b.state);
            if ((p.rotation.x() != 0 || p.rotation.z() != 0) &&
                (!state.properties.isEmpty() || !b.nbt.isEmpty())) {
                error = "带方向属性或NBT的方块暂不支持倾倒；请使用Y轴90°旋转";
                return false;
            }
            if ((sx != 1 || sy != 1 || sz != 1) && (pairedOffset(state) || !b.nbt.isEmpty())) {
                error = "门、床及带NBT的方块不能整数放大；请用复制或阵列保持配对结构";
                return false;
            }
            if (!transformedStates.contains(b.state))
                transformedStates.insert(
                    b.state, transformStructureState(state, (int(std::lround(-p.rotation.y() / 90)) + 4) % 4,
                                                     p.scale.x() < 0, p.scale.z() < 0)
                                 .label());
            const auto transformed = transformedStates.value(b.state);
            for (int y = 0; y < sy; ++y)
                for (int z = 0; z < sz; ++z)
                    for (int x = 0; x < sx; ++x) {
                        auto v = matrix.map(
                            QVector3D(b.x + (x + .5f) / sx, b.y + (y + .5f) / sy, b.z + (z + .5f) / sz));
                        int xx = int(std::floor(v.x() + .0001f)), yy = int(std::floor(v.y() + .0001f)),
                            zz = int(std::floor(v.z() + .0001f));
                        Key key{xx, yy, zz};
                        if (p.subtract) {
                            cells.erase(key);
                            selectedCells.erase(key);
                        } else if (!voxelAir(b.state)) {
                            cells[key] = {xx, yy, zz, transformed, b.nbt};
                            if (selected)
                                selectedCells.insert(key);
                            else if (selectedParts)
                                selectedCells.erase(key);
                        }
                    }
        }
        if (!p.entities.empty() &&
            (p.rotation.x() != 0 || p.rotation.z() != 0 || sx != 1 || sy != 1 || sz != 1)) {
            error = "含实体的部件只支持移动、水平旋转及X/Z镜像";
            return false;
        }
        size_t entityIndex = 0;
        if (!p.subtract)
            for (auto e : p.entities) {
                e.position = matrix.map(e.position);
                e.nbt = transformEntityNbt(
                    e.nbt, e.position, (int(std::lround(-p.rotation.y() / 90)) + 4) % 4, p.scale.x() < 0,
                    p.scale.z() < 0, p.id.toUtf8() + ":" + QByteArray::number(entityIndex++));
                entities.push_back(e);
            }
        if (cells.size() > ModelBlockLimit) {
            error = "合成建筑超过200万方块预算";
            return false;
        }
    }
    QHash<QString, BlockState> finalStates;
    for (auto &[key, b] : cells) {
        if (!finalStates.contains(b.state)) {
            BlockState parsed;
            if (!parseCreationBlock(b.state, parsed, error))
                return false;
            finalStates.insert(b.state, parsed);
        }
        auto state = finalStates.value(b.state);
        if (auto offset = pairedOffset(state)) {
            auto partner =
                cells.find({b.x + int(offset->x()), b.y + int(offset->y()), b.z + int(offset->z())});
            BlockState other;
            if (partner == cells.end() || !parseCreationBlock(partner->second.state, other, error) ||
                state.name != other.name || pairedOffset(other) != std::optional<QVector3D>(-*offset)) {
                error = "门、床或双格植物缺少匹配的另一半；请选择完整配对后编辑";
                return false;
            }
        }
    }
    if (cells.empty()) {
        low = {0, 0, 0};
        high = {1, 1, 1};
    }
    for (int k = 0; k < 3; ++k) {
        low[k] = std::floor(low[k] + .001f);
        high[k] = std::ceil(high[k] - .001f);
    }
    SharedValues<StructureBlock> blocks;
    blocks.reserve(cells.size());
    for (auto &[key, b] : cells) {
        if (selectedParts && !selectedCells.contains(key))
            continue;
        b.x -= int(low.x());
        b.y -= int(low.y());
        b.z -= int(low.z());
        if (!b.nbt.isEmpty())
            b.nbt = patchNbtPayload(
                b.nbt, {{"x", nbtInt("x", b.x)}, {"y", nbtInt("y", b.y)}, {"z", nbtInt("z", b.z)}});
        blocks.push_back(std::move(b));
    }
    SharedValues<StructureEntity> normalized;
    for (auto e : entities) {
        e.position -= low;
        e.nbt = patchNbtPayload(e.nbt, {{"Pos", nbtVector("Pos", e.position)}});
        normalized.push_back(e);
    }
    auto pivot = a.pivot + a.modelOrigin - low;
    a.blocks = std::move(blocks);
    a.entities = std::move(normalized);
    a.modelOrigin = low;
    a.pivot = pivot;
    a.width = std::max(1, int(high.x() - low.x()));
    a.height = std::max(1, int(high.y() - low.y()));
    a.depth = std::max(1, int(high.z() - low.z()));
    return true;
} catch (const std::exception &e) {
    error = QString::fromUtf8(e.what());
    return false;
}
bool shapePart(const QString &shape, QVector3D size, const QString &state, bool hollow, int thickness,
               StructurePart &out, QString &error, int sides) {
    if (!QStringList{"cuboid", "cylinder", "ellipsoid", "slope", "stairs", "block", "cone", "pyramid",
                     "polygon", "verticalSlope", "dome", "wall", "floor"}
             .contains(shape)) {
        error = "未知建筑形状";
        return false;
    }
    BlockState parsed;
    if (!parseCreationBlock(state, parsed, error))
        return false;
    if (pairedOffset(parsed)) {
        error = "配对方块请导入完整门/床部件后复制，不能以单方块形状生成";
        return false;
    }
    for (int k = 0; k < 3; ++k)
        if (!std::isfinite(size[k]) || size[k] < 1 || size[k] > 512 || size[k] != std::floor(size[k])) {
            error = "形状尺寸须为1至512的整数";
            return false;
        }
    if (double(size.x()) * size.y() * size.z() > ModelBlockLimit || thickness < 1 || thickness > 128 ||
        sides < 3 || sides > 32) {
        error = "形状超出单次200万格预算或壁厚无效";
        return false;
    }
    if (shape == "floor")
        size.setY(1);
    if (shape == "wall")
        size.setZ(1);
    auto contains = [&](int x, int y, int z) {
        if (x < 0 || y < 0 || z < 0 || x >= size.x() || y >= size.y() || z >= size.z())
            return false;
        double nx = (x + .5) / size.x() * 2 - 1, ny = (y + .5) / size.y() * 2 - 1,
               nz = (z + .5) / size.z() * 2 - 1;
        double level = (y + .5) / size.y(), radius = 1. - level;
        double centerX = int(size.x()) % 2 ? 0. : 1. / size.x(),
               centerZ = int(size.z()) % 2 ? 0. : 1. / size.z();
        if (shape == "cone")
            return nx * nx + nz * nz <=
                   std::max(radius * radius, centerX * centerX + centerZ * centerZ) + 1e-8;
        if (shape == "pyramid") {
            if (sides == 4)
                return std::max(std::abs(nx), std::abs(nz)) <= std::max({radius, centerX, centerZ}) + 1e-8;
            for (int k = 0; k < sides; ++k) {
                double angle = (k + .5) * 2 * 3.14159265358979323846 / sides;
                if (nx * std::cos(angle) + nz * std::sin(angle) >
                    std::max(radius * std::cos(3.14159265358979323846 / sides), std::max(centerX, centerZ)))
                    return false;
            }
            return true;
        }
        if (shape == "polygon") {
            constexpr double pi = 3.14159265358979323846;
            for (int k = 0; k < sides; ++k) {
                double angle = (k + .5) * 2 * pi / sides;
                if (nx * std::cos(angle) + nz * std::sin(angle) > std::cos(pi / sides))
                    return false;
            }
            return true;
        }
        if (shape == "verticalSlope")
            return (x + .5) / size.x() <= (z + 1.) / size.z();
        if (shape == "dome")
            return nx * nx + nz * nz + level * level <= 1;
        if (shape == "cylinder")
            return nx * nx + nz * nz <= 1;
        if (shape == "ellipsoid")
            return nx * nx + ny * ny + nz * nz <= 1;
        if (shape == "slope")
            return (y + .5) / size.y() <= (z + 1.) / size.z();
        if (shape == "stairs")
            return y < std::ceil((z + 1.) * size.y() / size.z());
        return true;
    };
    const auto material = parsed.label();
    StructurePart p;
    p.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    p.name = shape;
    p.shape = shape;
    p.shapeSize = size;
    p.shapeHollow = hollow;
    p.shapeThickness = thickness;
    p.shapeSides = sides;
    for (int y = 0; y < int(size.y()); ++y)
        for (int z = 0; z < int(size.z()); ++z)
            for (int x = 0; x < int(size.x()); ++x) {
                if (!contains(x, y, z))
                    continue;
                if (hollow && contains(x - thickness, y, z) && contains(x + thickness, y, z) &&
                    contains(x, y - thickness, z) && contains(x, y + thickness, z) &&
                    contains(x, y, z - thickness) && contains(x, y, z + thickness))
                    continue;
                p.blocks.push_back({x, y, z, material});
            }
    out = std::move(p);
    return true;
}

namespace {
using EditKey = std::tuple<int, int, int>;
EditKey editKey(const StructureBlock &b, QVector3D origin) {
    return {b.x + qRound(origin.x()), b.y + qRound(origin.y()), b.z + qRound(origin.z())};
}
bool bakePart(StructurePart &part, QString &error) {
    StructureAsset single;
    single.id = "bake";
    single.name = "bake";
    single.category = "open";
    auto p = part;
    p.visible = true;
    p.subtract = false;
    p.editOperation = false;
    single.parts = {p};
    if (!composeParts(single, error))
        return false;
    auto pivotWorld = partMatrix(part).map(partPivot(part));
    part.modifiers.clear();
    part.position = single.modelOrigin;
    part.pivot = pivotWorld - part.position;
    part.customPivot = true;
    part.rotation = {};
    part.scale = {1, 1, 1};
    part.blocks = single.blocks;
    part.entities = single.entities;
    return true;
}
} // namespace
bool foldModelEdits(StructureAsset &asset, const QString &preferredPart, QString &error) {
    if (std::none_of(asset.parts.begin(), asset.parts.end(), [](const auto &p) { return p.editOperation; }))
        return true;
    auto desired = asset;
    if (!composeParts(desired, error))
        return false;
    auto result = asset;
    std::erase_if(result.parts, [](const auto &p) { return p.editOperation; });
    if (result.parts.empty()) {
        StructurePart p;
        p.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        p.name = "原始结构";
        result.parts.push_back(p);
    }
    if (!composeParts(result, error))
        return false;
    std::map<EditKey, StructureBlock> before, after;
    for (auto b : result.blocks)
        before[editKey(b, result.modelOrigin)] = b;
    for (auto b : desired.blocks)
        after[editKey(b, desired.modelOrigin)] = b;
    std::set<EditKey> removed;
    std::map<EditKey, StructureBlock> added;
    for (auto &[k, b] : before) {
        auto i = after.find(k);
        if (i == after.end() || i->second.state != b.state || i->second.nbt != b.nbt)
            removed.insert(k);
    }
    for (auto &[k, b] : after) {
        auto i = before.find(k);
        if (i == before.end() || i->second.state != b.state || i->second.nbt != b.nbt)
            added[k] = b;
    }
    size_t target = 0;
    bool found = false;
    for (size_t i = 0; i < result.parts.size(); ++i)
        if (result.parts[i].visible && !result.parts[i].subtract) {
            if (!found || result.parts[i].id == preferredPart) {
                target = i;
                found = true;
            }
            if (result.parts[i].id == preferredPart)
                break;
        }
    if (!found && !added.empty()) {
        error = "请先显示一个可编辑部件";
        return false;
    }
    std::map<EditKey, size_t> owners;
    std::vector<StructurePart> baked = result.parts;
    for (size_t i = 0; i < baked.size(); ++i) {
        auto &p = baked[i];
        if (!p.visible)
            continue;
        if (!bakePart(p, error))
            return false;
        if (!p.subtract)
            for (auto &b : p.blocks) {
                auto k = editKey(b, p.position);
                if (added.contains(k))
                    owners[k] = i;
            }
    }
    for (size_t i = 0; i < baked.size(); ++i) {
        auto &p = baked[i];
        if (!p.visible)
            continue;
        SharedValues<StructureBlock> blocks;
        bool changed = false;
        for (auto b : p.blocks) {
            auto k = editKey(b, p.position);
            if ((!p.subtract && removed.contains(k)) || (p.subtract && added.contains(k))) {
                changed = true;
                continue;
            }
            blocks.push_back(b);
        }
        if (!p.subtract)
            for (auto &[k, b] : added)
                if ((owners.contains(k) ? owners[k] : target) == i) {
                    auto [x, y, z] = k;
                    auto cell = b;
                    cell.x = x - qRound(p.position.x());
                    cell.y = y - qRound(p.position.y());
                    cell.z = z - qRound(p.position.z());
                    blocks.push_back(cell);
                    changed = true;
                }
        if (changed) {
            p.blocks = std::move(blocks);
            p.shape.clear();
            result.parts[i] = p;
        }
    }
    if (!composeParts(result, error))
        return false;
    asset = std::move(result);
    return true;
}
bool resizeModelPart(StructurePart &part, QVector3D position, QVector3D size, QString &error) {
    for (int k = 0; k < 3; ++k)
        if (!std::isfinite(position[k]) || std::abs(position[k]) > 4096 ||
            position[k] != std::round(position[k]) || !std::isfinite(size[k]) || size[k] < 1 ||
            size[k] > 512 || size[k] != std::round(size[k])) {
            error = "尺寸须为1至512格，位置须为整数";
            return false;
        }
    if (double(size.x()) * size.y() * size.z() > ModelBlockLimit) {
        error = "调整尺寸超过200万格预算";
        return false;
    }
    auto p = part;
    if (!p.shape.isEmpty() && p.rotation == QVector3D() && p.scale == QVector3D(1, 1, 1)) {
        for (auto &v : p.shapeVertices)
            for (int k = 0; k < 3; ++k)
                v[k] *= size[k] / p.shapeSize[k];
        p.shapeSize = size;
        if (!regenerateShape(p, error))
            return false;
    } else {
        if (!bakePart(p, error))
            return false;
        if (!p.entities.empty() ||
            std::any_of(p.blocks.begin(), p.blocks.end(), [](auto &b) { return !b.nbt.isEmpty(); })) {
            error = "含实体数据的部件请使用原有整数缩放，避免重采样破坏数据";
            return false;
        }
        auto bounds = partBounds(p);
        auto oldSize = bounds.second - bounds.first;
        if (oldSize.x() < 1 || oldSize.y() < 1 || oldSize.z() < 1) {
            error = "空部件不能调整尺寸";
            return false;
        }
        std::map<EditKey, StructureBlock> source;
        for (auto b : p.blocks)
            source[editKey(b, p.position - bounds.first)] = b;
        SharedValues<StructureBlock> blocks;
        for (int x = 0; x < int(size.x()); ++x)
            for (int y = 0; y < int(size.y()); ++y)
                for (int z = 0; z < int(size.z()); ++z) {
                    auto key =
                        EditKey{std::min(int(oldSize.x()) - 1, int((x + .5) * oldSize.x() / size.x())),
                                std::min(int(oldSize.y()) - 1, int((y + .5) * oldSize.y() / size.y())),
                                std::min(int(oldSize.z()) - 1, int((z + .5) * oldSize.z() / size.z()))};
                    auto found = source.find(key);
                    if (found == source.end())
                        continue;
                    auto b = found->second;
                    b.x = x;
                    b.y = y;
                    b.z = z;
                    blocks.push_back(b);
                }
        p.blocks = std::move(blocks);
        p.shape.clear();
    }
    p.position = position;
    p.rotation = {};
    p.scale = {1, 1, 1};
    part = std::move(p);
    return true;
}
} // namespace wb
