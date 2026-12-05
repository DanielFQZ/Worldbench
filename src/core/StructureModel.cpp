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
QJsonObject StructurePart::toJson(bool includeBlocks) const {
    QJsonArray b, e;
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
            {"position", vec(position)},
            {"rotation", vec(rotation)},
            {"scale", vec(scale)},
            {"visible", visible},
            {"subtract", subtract},
            {"blocks", b},
            {"entities", e}};
}
bool StructurePart::fromJson(const QJsonObject &o, StructurePart &out, QString &error) {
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
    if (p.blocks.empty())
        return {p.position, p.position};
    QVector3D localLo(1e9, 1e9, 1e9), localHi(-1e9, -1e9, -1e9);
    for (auto &b : p.blocks) {
        QVector3D v(b.x, b.y, b.z);
        for (int k = 0; k < 3; ++k) {
            localLo[k] = std::min(localLo[k], v[k]);
            localHi[k] = std::max(localHi[k], v[k] + 1);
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
    if (!a.parts.empty())
        return;
    StructurePart p;
    p.id =
        "source-" + QString::fromLatin1(
                        QCryptographicHash::hash(a.id.toUtf8(), QCryptographicHash::Sha256).toHex().left(24));
    p.name = "原始结构";
    p.blocks = a.blocks;
    p.entities = a.entities;
    p.position = a.modelOrigin;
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
bool composeParts(StructureAsset &a, QString &error) try {
    if (!validModel(a, error))
        return false;
    using Key = std::tuple<int, int, int>;
    std::map<Key, StructureBlock> cells;
    SharedValues<StructureEntity> entities;
    size_t visits = 0;
    QVector3D low(1e9, 1e9, 1e9), high(-1e9, -1e9, -1e9);
    for (auto &p : a.parts) {
        if (!p.visible || (p.blocks.empty() && p.entities.empty()))
            continue;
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
        for (auto &b : p.blocks) {
            BlockState state;
            if (!parseCreationBlock(b.state, state, error))
                return false;
            if ((p.rotation.x() != 0 || p.rotation.z() != 0) &&
                (!state.properties.isEmpty() || !b.nbt.isEmpty())) {
                error = "带方向属性或NBT的方块暂不支持倾倒；请使用Y轴90°旋转";
                return false;
            }
            if ((sx != 1 || sy != 1 || sz != 1) && (pairedOffset(state) || !b.nbt.isEmpty())) {
                error = "门、床及带NBT的方块不能整数放大；请用复制或阵列保持配对结构";
                return false;
            }
            state = transformStructureState(state, (int(std::lround(-p.rotation.y() / 90)) + 4) % 4,
                                            p.scale.x() < 0, p.scale.z() < 0);
            for (int y = 0; y < sy; ++y)
                for (int z = 0; z < sz; ++z)
                    for (int x = 0; x < sx; ++x) {
                        auto v = matrix.map(
                            QVector3D(b.x + (x + .5f) / sx, b.y + (y + .5f) / sy, b.z + (z + .5f) / sz));
                        int xx = int(std::floor(v.x() + .0001f)), yy = int(std::floor(v.y() + .0001f)),
                            zz = int(std::floor(v.z() + .0001f));
                        Key key{xx, yy, zz};
                        if (p.subtract)
                            cells.erase(key);
                        else if (!voxelAir(b.state))
                            cells[key] = {xx, yy, zz, state.label(), b.nbt};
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
    for (auto &[key, b] : cells) {
        BlockState state;
        if (!parseCreationBlock(b.state, state, error))
            return false;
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
               StructurePart &out, QString &error) {
    if (!QStringList{"cuboid", "cylinder", "ellipsoid", "slope", "stairs", "block"}.contains(shape)) {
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
    if (double(size.x()) * size.y() * size.z() > ModelBlockLimit || thickness < 1 || thickness > 128) {
        error = "形状超出单次200万格预算或壁厚无效";
        return false;
    }
    auto contains = [&](int x, int y, int z) {
        if (x < 0 || y < 0 || z < 0 || x >= size.x() || y >= size.y() || z >= size.z())
            return false;
        double nx = (x + .5) / size.x() * 2 - 1, ny = (y + .5) / size.y() * 2 - 1,
               nz = (z + .5) / size.z() * 2 - 1;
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
} // namespace wb
