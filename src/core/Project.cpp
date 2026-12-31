#include "ProjectFormat.h"
#include <QStandardPaths>
#include <QDir>
#include <QDataStream>
#include <QtEndian>
#include <QFileInfo>
#include <QCryptographicHash>
#include "ProjectDigest.h"
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QtEndian>
#include <algorithm>
#include <climits>
#include <cmath>
namespace wb {
QJsonObject projectMetadata(const World &w, bool inlinePayload) {
    QJsonArray heights, cells;
    if (inlinePayload && w.heights.dense)
        for (int h : *w.heights.dense)
            heights.append(h);
    if (inlinePayload) {
        std::vector<std::pair<uint64_t, Block>> ordered(w.overrides.begin(), w.overrides.end());
        std::sort(ordered.begin(), ordered.end());
        for (auto [k, v] : ordered)
            cells.append(w.terrainOverrideKeys.contains(k) ? QJsonArray{double(k), int(v), true}
                                                           : QJsonArray{double(k), int(v)});
    }
    QJsonArray palette, paths;
    for (const auto &state : w.palette) {
        QJsonObject props;
        for (auto p = state.properties.begin(); p != state.properties.end(); ++p)
            props[p.key()] = p.value();
        palette.append(QJsonObject{{"name", state.name}, {"properties", props}});
    }
    for (const auto &path : w.resourcePaths)
        paths.append(path);
    QJsonArray layers;
    for (const auto &l : w.heights.layers) {
        QJsonArray edits;
        if (inlinePayload)
            for (auto [i, h] : *l.deltas)
                edits.append(QJsonArray{i, h});
        layers.append(QJsonObject{{"id", l.id}, {"name", l.name}, {"enabled", l.enabled}, {"deltas", edits}});
    }
    const bool libraryTerrain = std::any_of(w.heights.instances.begin(), w.heights.instances.end(),
                                           [](const auto &t) { return t.libraryOnly; });
    QJsonArray terrainEdits;
    auto appendEdits = [&](const QString &id, const std::shared_ptr<const TerrainEdits> &edits) {
        if (!edits) return;
        QJsonArray deltas, voxels;
        if (inlinePayload) {
            for (const auto &[index, value] : edits->heights) deltas.append(QJsonArray{index, value});
            for (const auto &[key, block] : edits->cells) voxels.append(QJsonArray{double(key), int(block)});
        }
        terrainEdits.append(QJsonObject{{"id", id}, {"width", edits->width}, {"depth", edits->depth},
            {"heightCount", double(edits->heights.size())}, {"cellCount", double(edits->cells.size())},
            {"heights", deltas}, {"cells", voxels}});
    };
    appendEdits("terrain-foundation", w.heights.foundation);
    for (const auto &i : w.heights.instances) appendEdits(i.id, i.edits);
    QJsonObject root{{"format", (inlinePayload ? 8 : 9) + (libraryTerrain ? 2 : 0)},
                     {"environment", saveEnvironment(w.environment)},
                     {"surfaceTheme", saveTheme(w.theme)},
                     {"sculptLayers", layers},
                     {"activeLayer", w.heights.activeLayer},
                     {"width", w.width},
                     {"depth", w.depth},
                     {"terrain", QJsonObject{{"baseHeight", w.heights.baseHeight},
                                             {"variation", w.heights.variation},
                                             {"flat", w.heights.flat}}},
                     {"terrainInstances", saveTerrain(w.heights.instances, inlinePayload)},
                     {"originX", w.originX},
                     {"originZ", w.originZ},
                     {"seed", w.seed},
                     {"seaLevel", w.seaLevel},
                     {"heights", heights},
                     {"overrides", cells},
                     {"palette", palette},
                     {"resources", paths},
                     {"resourceVersion", w.resourceVersion}};
    root["creation"] = saveCreation(w.creation);
    if (!terrainEdits.isEmpty()) {
        root["format"] = inlinePayload ? 12 : 13;
        root["terrainEditLayers"] = terrainEdits;
        root["activeTerrainTarget"] = w.heights.activeTarget;
    }
    if (!w.heights.dense && !w.heights.flat && w.heights.variation && w.heights.generator == 1) {
        root["format"] = inlinePayload ? 14 : 15;
        auto terrain = root["terrain"].toObject();
        terrain["generator"] = "perlin-fbm-v1";
        root["terrain"] = terrain;
        root["terrainEditLayers"] = terrainEdits;
        root["activeTerrainTarget"] = w.heights.activeTarget;
    }
    if (!w.layout.isEmpty()) {
        root["naturalSculptWater"] = true;
        root["format"] = inlinePayload ? 16 : 17;
        root["layout"] = w.layout;
        root["terrainEditLayers"] = terrainEdits;
        root["activeTerrainTarget"] = w.heights.activeTarget;
    }
    if (!w.savedCamera.isEmpty()) root["camera"] = w.savedCamera;
    return root;
}
bool loadLegacyProject(const QString &path, World &world, QString &error) {
    auto fail = [&](QString msg) {
        error = msg;
        return false;
    };
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return fail(f.errorString());
    if (f.size() > 16 * 1024 * 1024 || f.size() < 44)
        return fail("工程大小不合法或文件损坏");
    const QByteArray b = f.readAll();
    if (b.left(8) != "WBENCH01")
        return fail("不支持的工程格式");
    const uint32_t size = qFromBigEndian<uint32_t>(b.constData() + 40);
    if (size > 64 * 1024 * 1024)
        return fail("解压后工程超过首版上限");
    QByteArray data;
    if (!unpackProjectBlock(b.mid(40), 64 * 1024 * 1024, data) || uint32_t(data.size()) != size ||
        QCryptographicHash::hash(data, QCryptographicHash::Sha256) != b.mid(8, 32))
        return fail("工程校验失败，未替换当前世界");
    QJsonParseError parse;
    auto doc = QJsonDocument::fromJson(data, &parse);
    if (parse.error != QJsonParseError::NoError || !doc.isObject())
        return fail("工程 JSON 无效");
    return decodeProjectMetadata(doc.object(), world, error);
}
namespace {
// Cache only derived, palette-indexed surface data. The validated manifest digest
// covers terrain, layers, graph, palette, and every input chunk. Never trust paths
// from a document. Rebuild scatter and collision reservations on every load.
constexpr qint64 MaxCacheBytes=768ll<<20;
QString paintFile(const QByteArray &stamp) {
    if(stamp.size()!=32)return {};
    const auto base=QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if(base.isEmpty())return {};
    QDir dir(base+"/paint-v2-quart");
    if(!dir.exists() && !dir.mkpath("."))return {};
    return dir.filePath(QString::fromLatin1(stamp.toHex())+".bin");
}
bool restorePaint(World &w,const QString &path) {
    if(path.isEmpty())return false;
    QFile f(path);
    if(!f.open(QIODevice::ReadOnly) || f.size()<40 || f.size()>MaxCacheBytes)return false;
    const auto expected=f.read(32);
    if(projectDigest(f)!=expected||!f.seek(32))return false;
    auto data=std::make_shared<GeneratedCreation>(w.width,w.depth);
    data->materialRuns=std::make_shared<const std::vector<GeneratedCreation::MaterialRun>>();
    QDataStream in(&f);
    quint32 count=0;
    in>>count;
    if(!count || count>65536)return false;
    for(quint32 n=0;n<count;++n) {
        quint32 id=0,layers=0,colors=0;
        in>>id>>layers>>colors;
        if(in.status()!=QDataStream::Ok || id>=65536 || (id%256)*64>=uint32_t(w.width) ||
            (id/256)*64>=uint32_t(w.depth) || data->paint.contains(id) || layers>4194304 ||
            (colors && colors!=4096) || 16640ll+16ll*layers+4ll*colors>f.bytesAvailable())return false;
        auto tile=std::make_shared<GeneratedCreation::PaintTile>();
        if(in.readRawData(reinterpret_cast<char*>(tile->heads.data()),16384)!=16384)return false;
        if(in.readRawData(reinterpret_cast<char*>(tile->biomes.data()),256)!=256)return false;
        for(auto v:tile->biomes)if(v>=std::size(World::Biomes))return false;
        for(auto v:tile->heads)if(v>layers)return false;
        tile->layers.resize(layers);
        static_assert(sizeof(GeneratedCreation::PaintTile::Layer)==16);
        if(in.readRawData(reinterpret_cast<char*>(tile->layers.data()),16*layers)!=16*layers)return false;
        for(quint32 j=0;j<layers;++j) {
            const auto &a=tile->layers[j];
            if(a.previous>j || a.top<World::MinY || a.top>=World::MaxY || a.depth<1 || a.depth>64 ||
               a.surface>=w.palette.size() || a.under>=w.palette.size())return false;
        }
        if(colors) {
            tile->baseColors.resize(colors);
            if(in.readRawData(reinterpret_cast<char*>(tile->baseColors.data()),4*colors)!=4*colors)return false;
        }
        data->paint.emplace(id,std::move(tile));
    }
    if(!f.atEnd() || in.status()!=QDataStream::Ok)return false;
    w.generated=data;
    return true;
}
void storePaint(const World &w,const QString &path) {
    if(path.isEmpty()||!w.generated||w.generated->paint.empty()||
       !w.generated->materialRuns||!w.generated->materialRuns->empty())return;
    QSaveFile f(path);
    if(!f.open(QIODevice::WriteOnly)||f.write(QByteArray(32,0))!=32)return;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    auto put=[&](QByteArrayView bytes){
        if(f.pos()+bytes.size()>MaxCacheBytes)return false;
        hash.addData(bytes);
        return f.write(bytes.data(),bytes.size())==bytes.size();
    };
    auto number=[&](quint32 i){i=qToBigEndian(i);return put(QByteArrayView(reinterpret_cast<char*>(&i),4));};
    if(!number(quint32(w.generated->paint.size())))return;
    for(const auto &[id,tile]:w.generated->paint) {
        const auto colors=tile->baseColors.size();
        if((colors && colors!=4096) || !number(id) || !number(quint32(tile->layers.size())) || !number(quint32(colors)) ||
           !put(QByteArrayView(reinterpret_cast<const char*>(tile->heads.data()),16384)) ||
           !put(QByteArrayView(reinterpret_cast<const char*>(tile->biomes.data()),256)) ||
           !put(QByteArrayView(reinterpret_cast<const char*>(tile->layers.data()),qsizetype(tile->layers.size()*16))) ||
           (colors && !put(QByteArrayView(reinterpret_cast<const char*>(tile->baseColors.data()),qsizetype(colors*4)))))return;
    }
    if(!f.seek(0)||f.write(hash.result())!=32||!f.commit())return;
    auto old=QFileInfo(path).dir().entryInfoList({"*.bin"},QDir::Files|QDir::NoSymLinks,QDir::Time);
    qint64 size=0;
    for(const auto &file:old) {
        size+=file.size();
        if(size>(2ll<<30) && file.fileName().size()==68 && file.absoluteFilePath()!=path)
            QFile::remove(file.absoluteFilePath());
    }
}
}
bool decodeProjectMetadata(const QJsonObject &o, World &world, QString &error, ProjectPayload *payload) {
    auto fail = [&](QString message) {
        error = message;
        return false;
    };
    World w;
    const auto camera = o["camera"].toObject();
    const auto position = camera["position"].toArray();
    auto finite = [](const QJsonValue &v, double limit) {
        return v.isDouble() && std::isfinite(v.toDouble()) && std::abs(v.toDouble()) <= limit;
    };
    if (position.size() == 3 && finite(position[0], 1000000) && finite(position[1], 1000000) &&
        finite(position[2], 1000000) && finite(camera["yaw"], 360000) && finite(camera["pitch"], 89))
        w.savedCamera = {{"position", position}, {"yaw", camera["yaw"]}, {"pitch", camera["pitch"]}};
    auto integer = [&](const QJsonValue &v, int lo, int hi) {
        return v.isDouble() && v.toDouble() == v.toInt(INT_MIN) && v.toInt() >= lo && v.toInt() <= hi;
    };
    const int format = o["format"].toInt();
    if (!integer(o["format"], 1, 17) || (format == 9 || format == 11 || format == 13 || format == 15 || format == 17) != bool(payload))
        return fail("不支持的工程版本");
    const auto widthValue = o[format >= 3 ? "width" : "size"];
    const auto depthValue = format >= 3 ? o["depth"] : widthValue;
    if (!integer(widthValue, 32, format >= 3 ? 16384 : 256) ||
        !integer(depthValue, 32, format >= 3 ? 16384 : 256))
        return fail("工程长宽越界");
    w.width = widthValue.toInt();
    w.depth = depthValue.toInt();
    w.overrides = VoxelPages<Block>(w.width, w.depth);
    w.terrainOverrideKeys = VoxelPages<uint8_t>(w.width, w.depth);
    w.layerCells = VoxelPages<Block>(w.width, w.depth);
    if (!integer(o["originX"], -1000000, 1000000) || !integer(o["originZ"], -1000000, 1000000) ||
        o["originX"].toInt() % 16 || o["originZ"].toInt() % 16 ||
        !integer(o["seaLevel"], World::MinY, World::MaxY - 1) || !integer(o["seed"], -1000000, 1000000))
        return fail("工程坐标或参数不合法");
    w.originX = o["originX"].toInt();
    w.originZ = o["originZ"].toInt();
    w.seed = o["seed"].toInt();
    w.seaLevel = o["seaLevel"].toInt();
    WorldOptions options{w.width, w.seed, w.seaLevel, 0, 0, true, w.depth};
    options.generator = 0; // Files predating v14 keep the exact original sine field.
    if (format >= 3) {
        const auto t = o["terrain"].toObject();
        if (!integer(t["baseHeight"], -63, 318) || !integer(t["variation"], 0, 128) || !t["flat"].isBool())
            return fail("基础地形参数无效");
        options.baseHeight = t["baseHeight"].toInt();
        options.variation = t["variation"].toInt();
        options.flat = t["flat"].toBool();
        if (format >= 14 && (format < 16 || t.contains("generator"))) {
            if (t["generator"].toString() != "perlin-fbm-v1") return fail("不支持的地形生成算法");
            options.generator = 1;
        } else if (t.contains("generator")) return fail("地形生成算法与工程版本不匹配");
    }
    w.heights.configure(options, w.originX, w.originZ);
    if (format >= 16) {
        if (!o["layout"].isObject() || o["layout"].toObject().isEmpty()) return fail("场景缺少分区布局");
        if (!w.restoreLayout(o["layout"].toObject(),error)) return false;
    } else if (o.contains("layout")) return fail("场景布局与工程版本不匹配");
    if (!o["heights"].isArray())
        return fail("高度基底数据无效");
    const auto hs = o["heights"].toArray();
    if (format < 3 || !hs.isEmpty()) {
        if (hs.size() != w.width * w.depth)
            return fail("高度数据数量错误");
        std::vector<int16_t> values;
        values.reserve(hs.size());
        for (auto h : hs) {
            if (!integer(h, World::MinY + 1, World::MaxY - 2))
                return fail("高度越界");
            values.push_back(int16_t(h.toInt()));
        }
        w.heights.assign(std::move(values));
    }
    if (payload) {
        if (!hs.isEmpty() || payload->deltas.size() != size_t(o["sculptLayers"].toArray().size()))
            return fail("分块工程元数据与负载不一致");
        if (payload->dense) {
            if (payload->dense->size() != size_t(w.width) * w.depth)
                return fail("分块高度基底大小错误");
            for (int h : *payload->dense)
                if (h < -63 || h > 318)
                    return fail("分块高度基底越界");
            w.heights.dense = payload->dense;
            w.imported = payload->imported;
        }
    }
    if (format >= 4 && !loadTerrain(o["terrainInstances"].toObject(), w.heights.instances, error,
                                    payload ? &payload->images : nullptr))
        return false;
    if (format < 7 && std::any_of(
                          w.heights.instances.begin(), w.heights.instances.end(),
                          [](const auto &i) { return i.blend == 4; }))
        return fail("智能混合需要工程格式 v7");
    if (format == 3 || format == 4) {
        if (!o["heightChanges"].isArray())
            return fail("缺少高度差量");
        std::set<int> seen;
        for (const auto &v : o["heightChanges"].toArray()) {
            auto a = v.toArray();
            if (a.size() != 2 || !integer(a[0], 0, w.width * w.depth - 1) || !integer(a[1], -63, 318) ||
                !seen.insert(a[0].toInt()).second)
                return fail("高度差量无效");
            w.heights.restore(a[0].toInt(), a[1].toInt(), true);
        }
    }
    if (format >= 5) {
        if (!o["sculptLayers"].isArray() || o["sculptLayers"].toArray().isEmpty() ||
            o["sculptLayers"].toArray().size() > 32)
            return fail("地形层列表无效");
        std::set<QString> ids;
        w.heights.layers.clear();
        for (auto value : o["sculptLayers"].toArray()) {
            auto l = value.toObject();
            SculptLayer layer;
            layer.id = l["id"].toString();
            layer.name = l["name"].toString();
            layer.enabled = l["enabled"].toBool();
            if (layer.id.isEmpty() || layer.id == "terrain-foundation" || layer.id.size() > 80 || layer.name.isEmpty() ||
                layer.name.size() > 128 || !ids.insert(layer.id).second || !l["enabled"].isBool() ||
                !l["deltas"].isArray())
                return fail("地形层参数无效");
            for (const auto &instance : w.heights.instances)
                if (instance.id == layer.id)
                    return fail("场景标识重复");
            std::set<int> seenDeltas;
            if (payload && !l["deltas"].toArray().isEmpty())
                return fail("分块工程含重复内联差量");
            for (auto edit : l["deltas"].toArray()) {
                auto a = edit.toArray();
                if (a.size() != 2 || !integer(a[0], 0, w.width * w.depth - 1) ||
                    !integer(a[1], -1000000, 1000000) || !seenDeltas.insert(a[0].toInt()).second)
                    return fail("地形层差量无效");
                layer.deltas->set(a[0].toInt(), a[1].toInt());
            }
            if (payload)
                layer.deltas = payload->deltas[w.heights.layers.size()];
            w.heights.layers.push_back(std::move(layer));
        }
        if (w.heights.layers.front().id != "terrain-base-1")
            return fail("缺少基础地形层");
        w.heights.activeLayer = o["activeLayer"].toString();
        if (w.heights.layerIndex(w.heights.activeLayer) < 0)
            return fail("活动地形层无效");
    }
    if (format >= 2) {
        const auto states = o["palette"].toArray();
        if (states.size() < BlockCount || states.size() > 65536)
            return fail("方块调色板大小错误");
        const QRegularExpression id("^[a-z0-9_.-]+:[a-z0-9_./-]+$"), prop("^[a-z0-9_]+$");
        const auto defaults = w.palette;
        w.palette.clear();
        w.models.clear();
        for (int i = 0; i < states.size(); ++i) {
            const auto object = states[i].toObject();
            BlockState s{object["name"].toString(), {}};
            if (s.name.size() > 256 || !id.match(s.name).hasMatch() || !object["properties"].isObject())
                return fail("方块标识无效");
            const auto props = object["properties"].toObject();
            if (props.size() > 32)
                return fail("方块属性过多");
            for (auto p = props.begin(); p != props.end(); ++p) {
                if (p.key().size() > 64 || !prop.match(p.key()).hasMatch() || !p.value().isString() ||
                    p.value().toString().size() > 64 || !prop.match(p.value().toString()).hasMatch())
                    return fail("方块属性无效");
                s.properties[p.key()] = p.value().toString();
            }
            if (i < BlockCount && !(s == defaults[i]))
                return fail("基础方块调色板不匹配");
            w.palette.push_back(s);
            w.models.push_back(fallbackModel(i, s));
        }
        auto paths = o["resources"].toArray();
        if (paths.size() > 8)
            return fail("资源来源数量过多");
        for (const auto &path : paths) {
            if (!path.isString() || path.toString().size() > 4096)
                return fail("资源路径无效");
            w.resourcePaths << path.toString();
        }
        w.resourceVersion = o["resourceVersion"].toString();
    }
    if (format >= 6 && !loadTheme(o["surfaceTheme"].toObject(), w.theme, w.palette.size(), error))
        return false;
    if (!o["overrides"].isArray())
        return fail("缺少体素差量");
    for (auto v : o["overrides"].toArray()) {
        auto a = v.toArray();
        if ((a.size() != 2 && !(a.size() == 3 && a[2].isBool())) ||
            (!a[0].isDouble() || !std::isfinite(a[0].toDouble()) || a[0].toDouble() < 0 ||
             a[0].toDouble() != std::floor(a[0].toDouble()) ||
             a[0].toDouble() >= double(w.width) * w.depth * (World::MaxY - World::MinY)) ||
            !integer(a[1], 0, int(w.palette.size()) - 1))
            return fail("体素差量无效");
        if (a[0].toDouble() < double(w.width) * w.depth)
            return fail("基岩保护层不允许包含体素差量");
        if (!w.overrides.emplace(uint64_t(a[0].toDouble()), Block(a[1].toInt())).second)
            return fail("重复的体素键");
        if (a.size() == 3 && a[2].toBool())
            w.terrainOverrideKeys.insert(uint64_t(a[0].toDouble()));
    }
    if (payload) {
        if (!o["overrides"].toArray().isEmpty())
            return fail("分块工程含重复内联体素");
        for (auto [key, block] : payload->overrides)
            if (key < uint64_t(w.width) * w.depth || key >= uint64_t(w.width) * w.depth * 384 ||
                block >= w.palette.size())
                return fail("分块体素差量越界");
        for (const auto &[key, block] : payload->overrides) w.overrides[key] = block;
        for (const auto key : payload->terrainOverrideKeys) w.terrainOverrideKeys.insert(key);
    }
    if (format >= 8 && !loadEnvironment(o["environment"].toObject(), w.environment, error))
        return false;
    if (o.contains("creation") && !loadCreation(o["creation"].toObject(), w.creation, error))
        return false;
    if (format >= 12) {
        if (!o["terrainEditLayers"].isArray() || o["terrainEditLayers"].toArray().size() > 33)
            return fail("实例修改列表无效");
        QSet<QString> targets;
        uint64_t totalCells = 0, totalBytes = 0;
        for (const auto &value : o["terrainEditLayers"].toArray()) {
            const auto entry = value.toObject(); const auto id = entry["id"].toString();
            const auto at = std::find_if(w.heights.instances.begin(), w.heights.instances.end(), [&](const auto &i) { return i.id == id; });
            if (id.isEmpty() || targets.contains(id) || (id != "terrain-foundation" && (at == w.heights.instances.end() || at->tiled())) ||
                !integer(entry["width"], 1, 16384) || !integer(entry["depth"], 1, 16384) ||
                !integer(entry["heightCount"], 0, 16384 * 16384) || !integer(entry["cellCount"], 0, 4 * 1024 * 1024) ||
                !entry["heights"].isArray() || !entry["cells"].isArray()) return fail("实例修改目标或尺寸无效");
            targets.insert(id);
            auto e = std::make_shared<TerrainEdits>(entry["width"].toInt(), entry["depth"].toInt());
            if (id == "terrain-foundation" && (e->width != w.width || e->depth != w.depth)) return fail("基础实例修改尺寸错误");
            if (payload) {
                if (!entry["heights"].toArray().isEmpty() || !entry["cells"].toArray().isEmpty() || !payload->terrainEdits.contains(id))
                    return fail("实例修改负载重复或缺失");
                e = payload->terrainEdits[id];
                if (e->width != entry["width"].toInt() || e->depth != entry["depth"].toInt()) return fail("实例修改负载尺寸错误");
            } else {
                for (const auto &item : entry["heights"].toArray()) {
                    const auto pair = item.toArray();
                    if (pair.size() != 2 || !integer(pair[0], 0, e->width * e->depth - 1) ||
                        !integer(pair[1], -1000000, 1000000) || pair[1].toInt() == 0 ||
                        !e->heights.insert(pair[0].toInt(), pair[1].toInt())) return fail("实例高度修改无效");
                }
                for (const auto &item : entry["cells"].toArray()) {
                    const auto pair = item.toArray();
                    if (pair.size() != 2) return fail("实例方块修改无效");
                    const double key = pair[0].toDouble(-1);
                    if (!std::isfinite(key) || key != std::floor(key) || key < double(e->width) * e->depth ||
                        key >= double(e->width) * e->depth * 384 || !integer(pair[1], 0, int(w.palette.size()) - 1) ||
                        !e->cells.emplace(uint64_t(key), Block(pair[1].toInt())).second) return fail("实例方块修改无效");
                }
            }
            if (e->heights.size() != size_t(entry["heightCount"].toInt()) || e->cells.size() != size_t(entry["cellCount"].toInt()))
                return fail("实例修改分块不完整");
            for (const auto &[key, block] : e->cells)
                if (key < uint64_t(e->width) * e->depth || key >= uint64_t(e->width) * e->depth * 384 || block >= w.palette.size())
                    return fail("实例修改超出本地范围或方块表");
            totalCells += e->cells.size(); totalBytes += e->heights.allocatedBytes();
            if (totalCells > 4 * 1024 * 1024 || totalBytes > 512ull * 1024 * 1024) return fail("实例修改超出驻留预算");
            e->updateBounds();
            if (id == "terrain-foundation") w.heights.foundation = e;
            else at->edits = e;
        }
        w.heights.activeTarget = o["activeTerrainTarget"].toString();
        if (w.heights.activeTarget != "terrain-foundation" && w.heights.layerIndex(w.heights.activeTarget) < 0 &&
            std::none_of(w.heights.instances.begin(), w.heights.instances.end(), [&](const auto &i) { return !i.libraryOnly && i.id == w.heights.activeTarget; }))
            return fail("活动绘制目标无效");
    }
    // pre.1/pre.2 flatten/smooth could persist an uninterrupted air run
    // starting immediately above the lowered foundation. Restrict repair
    // to old flat partition maps and the local brush payload. Never touch
    // world overrides, below-bed cells, imports or a suspended cavity.
    if (format>=16 && !o.contains("naturalSculptWater") && w.heights.flat &&
        !w.imported && !w.heights.dense && w.heights.foundation &&
        !w.heights.foundation->cells.empty()) {
        const auto &source=*w.heights.foundation;
        std::shared_ptr<TerrainEdits> repaired;
        for (const auto &[index,delta]:source.heights) {
            if (delta>=0) continue;
            const int bed=w.heights.baseHeight+delta;
            const int end=std::min(w.seaLevel,int(w.heights.baseHeight));
            if (bed<World::MinY+1 || bed>=end) continue;
            const int x=w.originX+index%w.width, z=w.originZ+index/w.width;
            for (int y=bed+1;y<=end;++y) {
                const auto key=w.key(x,y,z);
                const auto *cell=source.cells.get(key);
                if (!cell || *cell!=Air) break;
                if (!repaired) repaired=std::make_shared<TerrainEdits>(source);
                repaired->cells.erase(key);
            }
        }
        if (repaired) w.heights.foundation=std::move(repaired);
    }
    try { w.refreshTerrainCells(); }
    catch (const std::exception &e) { return fail(QString::fromUtf8(e.what())); }
    // Old surface caches may contain paint influenced by the removed network.
    QString cache;
    if (payload && !w.creation.volumes.empty()) {
        auto stamp = payload->manifestDigest;
        if (!w.creation.archivedNetworks.value("roadEdges").toArray().isEmpty())
            stamp = projectDigest(stamp + "/no-network");
        // Earlier builds left holes in surface tiles at every raised road column.
        // Keep the cache for projects whose surface evaluation is unchanged.
        if (!w.creation.roadEdges.empty())
            stamp = projectDigest(stamp + "/road-surface-v1");
        // A client predating polygonal volumes could have cached the same
        // manifest after painting its enclosing box. Never share those tiles.
        if (std::any_of(w.creation.volumes.begin(), w.creation.volumes.end(),
                        [](const auto &v) { return !v.polygon.empty(); }))
            stamp = projectDigest(stamp + "/volume-polygon-v1");
        // Legacy river depth outputs reserved painted columns for generated water.
        for (const auto &t:w.heights.instances) {
            if (!t.libraryOnly && t.namedMasks.contains(QStringLiteral("RiverDepth"))) {
                stamp=projectDigest(stamp + "/depth-data-only");
                break;
            }
        }
        // Earlier paint tiles used order-dependent colour mixing and old terrain rules.
        if (stamp.size()==32) cache = paintFile(projectDigest(stamp + "/surface-color-v7"));
    }
    const size_t paletteCount=w.palette.size();
    const bool reused=restorePaint(w,cache);
    if (!w.rebuildCreation(error,{},reused))
        return false;
    if(!reused && w.palette.size()==paletteCount)storePaint(w,cache);
    world = std::move(w);
    return true;
}
} // namespace wb
