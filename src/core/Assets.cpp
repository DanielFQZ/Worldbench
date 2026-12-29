#include "Assets.h"
#include "BlockLight.h"
#include "Search.h"
#include "World.h"
#include <QBuffer>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMatrix4x4>
#include <QPainter>
#include <QRegularExpression>
#include <QtMath>
#include <algorithm>
#include <cmath>
#include <utility>
#include <private/qzipreader_p.h>

// Explicit initialization keeps the resource object linked from the static core library.
static void initializeBlockNames() {
    static const bool initialized = [] {
        Q_INIT_RESOURCE(block_names);
        return true;
    }();
    Q_UNUSED(initialized);
}

namespace wb {
namespace {
const QStringList directions{"east", "west", "up", "down", "south", "north"};
const QVector3D normals[] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
const float corners[6][4][3] = {
    {{1, 0, 0}, {1, 1, 0}, {1, 1, 1}, {1, 0, 1}}, {{0, 0, 1}, {0, 1, 1}, {0, 1, 0}, {0, 0, 0}},
    {{0, 1, 1}, {1, 1, 1}, {1, 1, 0}, {0, 1, 0}}, {{0, 0, 0}, {1, 0, 0}, {1, 0, 1}, {0, 0, 1}},
    {{1, 0, 1}, {1, 1, 1}, {0, 1, 1}, {0, 0, 1}}, {{0, 0, 0}, {0, 1, 0}, {1, 1, 0}, {1, 0, 0}}};
QString qualified(QString s) {
    return s.contains(':') ? s : "minecraft:" + s;
}
BlockModel::OpticalCube opticalMaterial(const QString &name) {
    if (name.endsWith(":ice") || name.endsWith(":frosted_ice"))
        return BlockModel::OpticalCube::Ice;
    if (name.endsWith(":glass") || name.endsWith("_glass"))
        return BlockModel::OpticalCube::Glass;
    return BlockModel::OpticalCube::None;
}
QVector3D vec(const QJsonValue &v, QVector3D def = {}) {
    const auto a = v.toArray();
    if (a.size() != 3)
        return def;
    return {float(a[0].toDouble()), float(a[1].toDouble()), float(a[2].toDouble())};
}
bool match(const QJsonObject &when, const QMap<QString, QString> &props) {
    for (auto it = when.begin(); it != when.end(); ++it) {
        if (it.key() == "OR" || it.key() == "AND") {
            bool any = false, all = true;
            for (const auto &v : it.value().toArray()) {
                bool m = match(v.toObject(), props);
                any |= m;
                all &= m;
            }
            if (it.key() == "OR" ? !any : !all)
                return false;
        } else if (!it.value().toString().split('|').contains(props.value(it.key())))
            return false;
    }
    return true;
}
void collectOptions(const QJsonObject &o, QMap<QString, QStringList> &options) {
    for (auto it = o.begin(); it != o.end(); ++it) {
        if (it.key() == "OR" || it.key() == "AND") {
            for (const auto &v : it.value().toArray())
                collectOptions(v.toObject(), options);
        } else
            for (const auto &value : it.value().toString().split('|'))
                if (!options[it.key()].contains(value))
                    options[it.key()].append(value);
    }
}
QJsonObject variantCondition(const QString &s) {
    QJsonObject o;
    for (const auto &entry : s.split(',', Qt::SkipEmptyParts)) {
        const auto pair = entry.split('=');
        if (pair.size() == 2)
            o[pair[0]] = pair[1];
    }
    return o;
}
QJsonObject first(const QJsonValue &v) {
    return v.isArray() ? v.toArray().first().toObject() : v.toObject();
}
QString choose(const QString &key, const QStringList &values) {
    const QMap<QString, QString> prefs{{"facing", "north"}, {"axis", "y"},           {"half", "lower"},
                                       {"type", "bottom"},  {"shape", "straight"},   {"hinge", "left"},
                                       {"face", "floor"},   {"attachment", "floor"}, {"part", "foot"},
                                       {"mode", "compare"}};
    for (const auto &v : QStringList{prefs.value(key), "false", "none", "0", "bottom", "single"})
        if (values.contains(v))
            return v;
    auto sorted = values;
    std::sort(sorted.begin(), sorted.end());
    return sorted.value(0);
}
} // namespace
QString BlockState::label() const {
    QStringList p;
    for (auto i = properties.begin(); i != properties.end(); ++i)
        p << i.key() + "=" + i.value();
    return name + (p.isEmpty() ? QString() : "[" + p.join(',') + "]");
}
QImage whiteAtlas() {
    QImage i(1, 1, QImage::Format_RGBA8888);
    i.fill(Qt::white);
    return i;
}
// Blockstate JSON describes geometry, not the game's light level. Resolve
// state-dependent lights once per palette entry, never inside the voxel loop.
static float emissionFor(const BlockState &state) {
    if (!state.name.startsWith("minecraft:"))
        return 0;
    const auto id = QStringView(state.name).mid(10);
    const auto &p = state.properties;
    if (id == u"lava" || id == u"lava_cauldron" || id == u"glowstone" || id == u"sea_lantern" ||
        id == u"lantern" || id == u"shroomlight" || id == u"jack_o_lantern" || id == u"fire" ||
        id == u"end_gateway" || id == u"end_portal" || id == u"beacon" || id == u"conduit" ||
        id == u"ochre_froglight" || id == u"pearlescent_froglight" || id == u"verdant_froglight")
        return 1.f;
    if (id == u"torch" || id == u"wall_torch" || id == u"end_rod") return 14.f / 15;
    if (id == u"soul_lantern" || id == u"soul_torch" || id == u"soul_wall_torch" ||
        id == u"soul_fire" || id == u"crying_obsidian") return 10.f / 15;
    if (id == u"magma_block") return 3.f / 15;
    if (id == u"nether_portal") return 11.f / 15;
    if (id == u"light") return std::clamp(p.value("level","15").toInt(),0,15)/15.f;
    if (id == u"enchanting_table" || id == u"ender_chest") return 7.f / 15;
    if (id == u"glow_lichen") {
        for (auto key : {"up","down","east","west","north","south"})
            if (p.value(key) == "true") return 7.f / 15;
        return 0;
    }
    if (id == u"sculk_catalyst") return 6.f / 15;
    if (id == u"large_amethyst_bud") return 4.f / 15;
    if (id == u"medium_amethyst_bud") return 2.f / 15;
    if (id == u"small_amethyst_bud" || id == u"brown_mushroom" || id == u"brewing_stand" ||
        id == u"end_portal_frame" || id == u"dragon_egg" || id == u"sculk_sensor" ||
        id == u"calibrated_sculk_sensor") return 1.f / 15;
    if (id == u"amethyst_cluster") return 5.f / 15;
    if (id == u"cave_vines" || id == u"cave_vines_plant") return p.value("berries") == "true" ? 14.f / 15 : 0;
    if (id == u"sea_pickle" && p.value("waterlogged","true") == "true")
        return (3 * std::clamp(p.value("pickles").toInt(), 1, 4) + 3) / 15.f;
    if (id == u"respawn_anchor") {
        const int charges = std::clamp(p.value("charges").toInt(), 0, 4);
        return int(charges * 15 / 4) / 15.f;
    }
    if (id == u"redstone_torch" || id == u"redstone_wall_torch")
        return p.value("lit") == "false" ? 0 : 7.f / 15;
    if (p.value("lit", (id == u"campfire" || id == u"soul_campfire") ? "true" : "false") != "true") return 0;
    if (id == u"redstone_lamp" || id == u"campfire") return 1.f;
    if (id == u"soul_campfire") return 10.f / 15;
    if (id == u"furnace" || id == u"blast_furnace" || id == u"smoker") return 13.f / 15;
    if (id == u"redstone_ore" || id == u"deepslate_redstone_ore") return 9.f / 15;
    if (id == u"candle" || id.endsWith(u"_candle") || id.endsWith(u"candle_cake"))
        return std::clamp(p.value("candles").toInt(), 1, 4) * .2f;
    return 0;
}
bool validSnow(const BlockState &s) {
    if (s.name == "minecraft:snow_block") return s.properties.isEmpty();
    if (s.name != "minecraft:snow" || s.properties.size() != 1) return false;
    const auto layers = s.properties.value("layers");
    return layers.size() == 1 && layers.front() >= '1' && layers.front() <= '8';
}
const QMap<QString, CatalogBlock> &supplementalBlocks() {
    static const auto blocks = [] {
        QMap<QString, CatalogBlock> entries;
        for (const auto &name : QStringList{"minecraft:snow_block", "minecraft:snow",
             "minecraft:terracotta","minecraft:orange_terracotta","minecraft:red_terracotta",
             "minecraft:sandstone","minecraft:red_sand","minecraft:stone_bricks","minecraft:gravel"}) {
            auto &entry = entries[name];
            entry.name = entry.defaults.name = name;
            entry.title = bundledBlockTitle(name);
            if (name == "minecraft:snow") {
                entry.defaults.properties["layers"] = "1";
                for (int i = 1; i <= 8; ++i) entry.options["layers"].append(QString::number(i));
            }
            entry.searchTerms = searchKeys(name, entry.title);
            entry.preview = fallbackModel(BlockCount, entry.defaults);
        }
        return entries;
    }();
    return blocks;
}
std::shared_ptr<const BlockModel> fallbackModel(int b, const BlockState &state) {
    auto m = std::make_shared<BlockModel>();
    if (b == Air)
        return m;
    const auto &c = info(Block(b));
    m->emission = emissionFor(state);
    if (state.name == "minecraft:light") return m;
    m->magma = state.name == "minecraft:magma_block";
    const bool snow = validSnow(state);
    const float height = snow ? state.properties.value("layers", "8").toInt() / 8.f : b == Slab ? .5f : 1.f;
    m->full = height == 1.f;
    m->opticalCube = b == Glass ? BlockModel::OpticalCube::Glass : opticalMaterial(state.name);
    m->translucent = m->opticalCube != BlockModel::OpticalCube::None || b == Water;
    m->fallback = b >= BlockCount && !snow;
    for (int f = 0; f < 6; ++f) {
        ModelFace face;
        face.normal = normals[f];
        if(b==Grass && f==2)face.tint=BiomeTint::Grass;
        face.cull = (!m->full && f == 2) ? -1 : f;
        face.color = b < BlockCount ? QVector4D(c.r, c.g, c.b, c.a) : QVector4D(1, 0.1f, 0.8f, 1);
        if (m->opticalCube == BlockModel::OpticalCube::Ice)
            face.color = {.61f, .81f, .98f, .65f};
        else if (m->opticalCube == BlockModel::OpticalCube::Glass)
            face.color = {.66f, .85f, .9f, .30f};
        else if (snow)
            face.color = {.93f, .97f, 1.f, 1.f};
        else if (state.name == "minecraft:lava")
            face.color = {.85f, .41f, .1f, 1};
        else if (m->fallback && m->emission>0)
            face.color=QVector4D(BlockLight{0,BlockLight::tint(state.name)}.color(),1.f);
        else if (state.name == "minecraft:blackstone")face.color={.18f,.15f,.19f,1};
        else if (state.name == "minecraft:obsidian")face.color={.10f,.07f,.16f,1};
        else if (state.name == "minecraft:cobblestone")face.color={.47f,.47f,.47f,1};
        else if (state.name == "minecraft:stone_bricks")face.color={.47f,.47f,.48f,1};
        else if (state.name == "minecraft:gravel")face.color={.52f,.49f,.48f,1};
        else if (state.name == "minecraft:terracotta")face.color={.62f,.39f,.28f,1};
        else if (state.name == "minecraft:red_terracotta")face.color={.57f,.23f,.18f,1};
        else if (state.name == "minecraft:orange_terracotta")face.color={.69f,.33f,.16f,1};
        else if (state.name == "minecraft:red_sand")face.color={.77f,.43f,.19f,1};
        else if (state.name == "minecraft:sandstone")face.color={.85f,.79f,.61f,1};
        for (int p = 0; p < 4; ++p) {
            face.points[p] = {corners[f][p][0], corners[f][p][1] * height, corners[f][p][2]};
            face.uv[p] = {0, 0};
        }
        m->faces.push_back(face);
    }
    if (m->fallback)
        m->diagnostic = "未找到可渲染的 JSON 模型（可能使用游戏专用渲染器）";
    return m;
}
static const QJsonObject &blockTranslations() {
    static const QJsonObject bundledChinese = [] {
        initializeBlockNames();
        QFile f(":/translations/zh_cn_blocks_1.20.1.json");
        if (!f.open(QIODevice::ReadOnly))
            return QJsonObject{};
        return QJsonDocument::fromJson(f.readAll()).object();
    }();
    return bundledChinese;
}
QString bundledBlockTitle(const QString &id) {
    return blockTranslations().value("block."+QString(id).replace(':','.')).toString();
}
std::shared_ptr<AssetLibrary> AssetLibrary::load(const QStringList &paths, QString &error,
                                                 Progress progress) {
    auto lib = std::make_shared<AssetLibrary>();
    lib->sources = paths;
    auto report = [&](int percent, const QString &message) {
        if (progress)
            progress(percent, message);
    };
    report(0, "开始解析资源");
    const auto &bundledChinese=blockTranslations();
    QJsonObject english, chinese;
    QMap<QString, QImage> images;
    QImage grassMap,foliageMap;
    std::vector<QJsonObject> definitions(std::size(World::Biomes));
    qint64 budget = 0;
    int loadedEntries = 0;
    auto fail = [&](QString s) -> std::shared_ptr<AssetLibrary> {
        error = s;
        return {};
    };
    auto skip = [&](const QString &source, const QString &entry, const QString &reason) {
        ++lib->skippedEntries;
        if (lib->warnings.size() < 80)
            lib->warnings << QFileInfo(source).fileName() + " / " + entry + "：" + reason;
    };
    if (paths.isEmpty() || paths.size() > 8)
        return fail("请选择 1–8 个资源来源");
    const QRegularExpression safe("^[a-z0-9_./-]+$");
    for (int sourceIndex = 0; sourceIndex < paths.size(); ++sourceIndex) {
        const QString path = paths[sourceIndex];
        if (QFileInfo(path).size() > 512 * 1024 * 1024)
            return fail("资源文件超过 512 MiB");
        report(sourceIndex * 70 / paths.size(), "打开来源：" + QFileInfo(path).fileName());
        QZipReader zip(path);
        if (!zip.isReadable())
            return fail("无法读取 ZIP/JAR：" + path);
        const auto entries = zip.fileInfoList();
        if (entries.size() > 100000)
            return fail("压缩包条目过多");
        int scanned = 0;
        for (const auto &e : entries) {
            if ((scanned++ % 128) == 0)
                report((sourceIndex * 70 + 70 * scanned / std::max(1, int(entries.size()))) / paths.size(),
                       QString("扫描 %1：%2 / %3 条目")
                           .arg(QFileInfo(path).fileName())
                           .arg(scanned)
                           .arg(entries.size()));
            const auto &n = e.filePath;
            if (n == "version.json" && sourceIndex == 0 && e.size >= 0 && e.size < 65536)
                lib->version = QJsonDocument::fromJson(zip.fileData(n)).object()["id"].toString();
            // Read only the named vanilla climate entries. No user data packs or
            // executable definitions are needed to interpret existing markers.
            if (sourceIndex==0 && e.isFile && n.startsWith("data/minecraft/worldgen/biome/") &&
                n.endsWith(".json") && e.size>0 && e.size<1024*1024) {
                const auto id="minecraft:"+n.section('/',-1).chopped(5);
                const auto pos=std::find(std::begin(World::Biomes),std::end(World::Biomes),id);
                if(pos!=std::end(World::Biomes) && n.count('/')==4) {
                    if((budget+=e.size)>256*1024*1024)return fail("资源总解压预算超过 256 MiB");
                    const auto raw=zip.fileData(n);
                    if(raw.size()==e.size)definitions[pos-std::begin(World::Biomes)]=QJsonDocument::fromJson(raw).object();
                }
                continue;
            }
            if (!e.isFile || !n.startsWith("assets/"))
                continue;
            const auto parts = n.split('/');
            if (n.contains('\\') || parts.contains("..") || parts.contains(".") || parts.contains("") ||
                !safe.match(n).hasMatch()) {
                skip(path, n, "跳过不合法的资源路径");
                continue;
            }
            if (parts.size() < 4)
                continue;
            const auto ns = parts[1], type = parts[2];
            if (type == "optifine") {
                ++lib->unsupportedEntries;
                continue;
            }
            const bool texture = type == "textures" && n.endsWith(".png");
            const bool model = type == "models" && n.endsWith(".json");
            const bool state = type == "blockstates" && n.endsWith(".json");
            const bool lang =
                type == "lang" && (parts.last() == "zh_cn.json" || parts.last() == "en_us.json");
            if (!texture && !model && !state && !lang)
                continue;
            if (e.size < 0 || e.size > 16 * 1024 * 1024) {
                skip(path, n, "条目超过 16 MiB 读取上限");
                continue;
            }
            if ((budget += e.size) > 256 * 1024 * 1024)
                return fail("资源总解压预算超过 256 MiB");
            const auto data = zip.fileData(n);
            if (data.size() != e.size || zip.status() != QZipReader::NoError) {
                skip(path, n, "条目无法解压");
                continue;
            }
            const auto id = ns + ":" + parts.mid(3).join('/').chopped(texture ? 4 : 5);
            if (texture) {
                QBuffer buffer;
                buffer.setData(data);
                buffer.open(QIODevice::ReadOnly);
                QImageReader reader(&buffer, "png");
                const auto sz = reader.size();
                if (sz.width() < 1 || sz.height() < 1 ||
                    qint64(sz.width()) * sz.height() > 16 * 1024 * 1024) {
                    skip(path, n, "PNG 尺寸无效或超过预算");
                    continue;
                }
                auto image = reader.read();
                if (image.isNull()) {
                    skip(path, n, "PNG 解码失败");
                    continue;
                }
                if(id=="minecraft:colormap/grass" || id=="minecraft:colormap/foliage") {
                    if(image.size()==QSize(256,256))
                        (id.endsWith("/grass")?grassMap:foliageMap)=image;
                    else skip(path,n,"群系色图必须为 256 × 256");
                    continue;
                }
                const int side = std::min(image.width(), image.height());
                images[id] = image.copy(0, 0, side, side)
                                 .scaled(32, 32, Qt::IgnoreAspectRatio, Qt::FastTransformation);
            } else {
                QJsonParseError parse;
                const auto doc = QJsonDocument::fromJson(data, &parse);
                if (parse.error != QJsonParseError::NoError || !doc.isObject()) {
                    skip(path, n, "JSON 无效，保留下层同名资源");
                    continue;
                }
                const auto object = doc.object();
                if (lang) {
                    auto &target = parts.last() == "zh_cn.json" ? chinese : english;
                    for (auto i = object.begin(); i != object.end(); ++i)
                        if (i.value().isString())
                            target[i.key()] = i.value();
                } else if (model)
                    lib->m_models[id] = object;
                else {
                    lib->m_states[id] = object;
                    // Only the base source defines available blocks; overlays cannot add a registry.
                    if (sourceIndex == 0)
                        lib->catalog[id].name = id;
                }
            }
            ++loadedEntries;
        }
    }
    if (!loadedEntries)
        return fail("压缩包中没有可用的 Minecraft 纹理/模型/方块状态或语言资源；不合法条目已跳过。");
    for(const auto &definition:definitions) {
        BiomeColors colors;
        if(definition.contains("temperature") && definition.contains("downfall")) {
            const auto effects=definition["effects"].toObject();
            const float temperature=std::clamp(float(definition["temperature"].toDouble()),0.f,1.f);
            const float rain=std::clamp(float(definition["downfall"].toDouble()),0.f,1.f);
            const int u=int((1.-temperature)*255.),v=int((1.-double(temperature)*rain)*255.);
            auto lookup=[&](const char *key,const QImage &map) {
                const int fixed=effects[key].toInt(-1);
                if(fixed>=0 && fixed<=0xffffff)return fixed;
                return map.isNull()?-1:int(map.pixel(u,v)&0xffffff);
            };
            colors.grass=lookup("grass_color",grassMap);
            colors.foliage=lookup("foliage_color",foliageMap);
            colors.water=lookup("water_color",{});
            const auto modifier=effects["grass_color_modifier"].toString();
            colors.swamp=modifier=="swamp";
            if(modifier=="dark_forest" && colors.grass>=0)
                colors.grass=((colors.grass&0xfefefe)+0x28340a)>>1;
        }
        lib->biomeColors.push_back(colors);
    }
    auto lang = english;
    for (auto i = bundledChinese.begin(); i != bundledChinese.end(); ++i)
        lang[i.key()] = i.value();
    for (auto i = chinese.begin(); i != chinese.end(); ++i)
        lang[i.key()] = i.value();
    if (images.size() > 6000)
        return fail("贴图数量超过 6000");
    report(70, QString("构建纹理图集：%1 张纹理").arg(images.size()));
    int side = 1, grid = int(std::ceil(std::sqrt(images.size() + 2.0)));
    while (side < grid * 32)
        side *= 2;
    lib->atlas = QImage(side, side, QImage::Format_RGBA8888);
    lib->atlas.fill(Qt::white);
    QPainter painter(&lib->atlas);
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    int tile = 1;
    for (auto it = images.begin(); it != images.end(); ++it, ++tile) {
        int x = (tile % grid) * 32, y = (tile / grid) * 32;
        painter.drawImage(x, y, it.value());
        // Each 32px tile remains independent down to a single texel at mip 5.
        // The inset keeps UVs exactly on a model edge inside that tile.
        lib->m_uv[it.key()] = QRectF((x + .01) / side, (y + .01) / side, 31.98 / side, 31.98 / side);
    }
    painter.end();
    // QRhi mip generation averages straight RGBA channels independently.
    // Give transparent texels the tile's visible color instead of letting
    // black or white transparent pixels darken/bleach distant grass.
    for (const auto &rect : std::as_const(lib->m_uv)) {
        const int x0 = int(rect.x() * side), y0 = int(rect.y() * side);
        int sum[3]{}, weight = 0;
        for (int y = y0; y < y0 + 32; ++y) {
            auto p = lib->atlas.constScanLine(y) + x0 * 4;
            for (int x = 0; x < 32; ++x, p += 4) {
                weight += p[3];
                for (int i = 0; i < 3; ++i) sum[i] += p[i] * p[3];
            }
        }
        if (!weight || weight == 255 * 32 * 32) continue;
        for (int i = 0; i < 3; ++i) sum[i] /= weight;
        for (int y = y0; y < y0 + 32; ++y) {
            auto p = lib->atlas.scanLine(y) + x0 * 4;
            for (int x = 0; x < 32; ++x, p += 4)
                if (!p[3])
                    for (int i = 0; i < 3; ++i) p[i] = uchar(sum[i]);
        }
    }
    // Match the warm-cache path, including RGB under fully transparent pixels.
    for (auto it = lib->m_uv.cbegin(); it != lib->m_uv.cend(); ++it)
        lib->thumbnails[it.key()] = lib->atlas.copy(int(it->x() * side), int(it->y() * side), 32, 32);
    for (auto it = lib->catalog.begin(); it != lib->catalog.end(); ++it) {
        auto &b = it.value();
        b.defaults.name = it.key();
        b.title = lang.value("block." + QString(it.key()).replace(':', '.')).toString(it.key());
        auto o = lib->m_states.value(it.key());
        auto variants = o["variants"].toObject();
        for (auto v = variants.begin(); v != variants.end(); ++v)
            collectOptions(variantCondition(v.key()), b.options);
        for (const auto &v : o["multipart"].toArray())
            collectOptions(v.toObject()["when"].toObject(), b.options);
        for (auto p = b.options.begin(); p != b.options.end(); ++p) {
            if (p.value().contains("true") && !p.value().contains("false"))
                p.value() << "false";
            b.defaults.properties[p.key()] = choose(p.key(), p.value());
        }
    }
    int prepared = 0;
    for (auto it = lib->catalog.begin(); it != lib->catalog.end(); ++it) {
        if ((prepared++ % 32) == 0)
            report(75 + 20 * prepared / std::max(1, int(lib->catalog.size())),
                   QString("准备方块模型与搜索目录：%1 / %2").arg(prepared).arg(lib->catalog.size()));
        auto &entry = it.value();
        entry.searchTerms = searchKeys(entry.name, entry.title);
        entry.preview = lib->model(entry.defaults);
        const auto img = lib->thumbnails.value(entry.preview->thumbnail);
        if (!img.isNull()) {
            QByteArray png;
            QBuffer buffer(&png);
            buffer.open(QIODevice::WriteOnly);
            img.save(&buffer, "PNG");
            entry.thumbnailData = "data:image/png;base64," + QString::fromLatin1(png.toBase64());
        }
    }
    report(100,
           QString("解析完成：%1 个目录项，跳过 %2 项").arg(lib->catalog.size()).arg(lib->skippedEntries));
    if (lib->catalog.isEmpty() && lib->version.isEmpty())
        lib->warnings << "资源包未包含方块状态；仅覆盖已有基础材质。";
    return lib;
}
QJsonObject AssetLibrary::inherited(const QString &name, QStringList chain) const {
    if (chain.size() > 32 || chain.contains(name))
        return {};
    chain << name;
    auto child = m_models.value(name);
    QJsonObject result;
    if (child.contains("parent"))
        result = inherited(qualified(child["parent"].toString()), chain);
    auto textures = result["textures"].toObject();
    auto own = child["textures"].toObject();
    for (auto i = own.begin(); i != own.end(); ++i)
        textures[i.key()] = i.value();
    for (auto i = child.begin(); i != child.end(); ++i)
        result[i.key()] = i.value();
    result["textures"] = textures;
    return result;
}
bool AssetLibrary::validate(const BlockState &state, QString &error) const {
    initializeBlockNames(); // Disk-cache restores do not pass through the ZIP loader.
    if (state.name == "minecraft:snow" || state.name == "minecraft:snow_block") {
        if (validSnow(state)) return true;
        error = "无效雪方块状态：" + state.label();
        return false;
    }
    auto it = catalog.find(state.name);
    if (it == catalog.end()) {
        error = "方块不在已加载目录中：" + state.name;
        return false;
    }
    static const QJsonObject gameplay = [] {
        QFile f(":/translations/block_properties_1.20.1.json");
        if (!f.open(QIODevice::ReadOnly))
            return QJsonObject{};
        return QJsonDocument::fromJson(f.readAll()).object();
    }();
    const auto known = version == "1.20.1" ? gameplay[state.name].toObject() : QJsonObject{};
    for (auto p = state.properties.begin(); p != state.properties.end(); ++p) {
        if (known.contains(p.key())) {
            if (!known[p.key()].toArray().contains(p.value())) {
                error = "无效游戏方块状态：" + state.label();
                return false;
            }
            continue;
        }
        if (it->options.contains(p.key()) && !it->options[p.key()].contains(p.value())) {
            error = "无效方块状态：" + state.label();
            return false;
        }
        if (!it->options.contains(p.key()) &&
            !(p.key() == "waterlogged" && (p.value() == "false" || p.value() == "true")) &&
            !(state.name == "minecraft:water" && p.key() == "level" && p.value() == "0")) {
            error = "资源中没有该状态属性：" + p.key();
            return false;
        }
    }
    return true;
}
std::shared_ptr<const BlockModel> AssetLibrary::model(const BlockState &state) const {
    auto cached = catalog.constFind(state.name);
    if (cached != catalog.cend() && cached->preview && cached->defaults == state)
        return cached->preview;
    if (state.name == "minecraft:air" || state.name.endsWith(":cave_air") || state.name.endsWith(":void_air"))
        return std::make_shared<BlockModel>();
    auto m = std::make_shared<BlockModel>();
    m->emission = emissionFor(state);
    if (state.name == "minecraft:light") return m;
    m->magma = state.name == "minecraft:magma_block";
    const auto bs = m_states.value(state.name);
    QList<QJsonObject> applied;
    auto props = catalog.value(state.name).defaults.properties;
    for (auto i = state.properties.begin(); i != state.properties.end(); ++i)
        props[i.key()] = i.value();
    auto variants = bs["variants"].toObject();
    for (auto i = variants.begin(); i != variants.end(); ++i)
        if (match(variantCondition(i.key()), props)) {
            applied << first(i.value());
            break;
        }
    for (const auto &part : bs["multipart"].toArray()) {
        auto o = part.toObject();
        if (match(o["when"].toObject(), props))
            applied << first(o["apply"]);
    }
    // Texture-only packs can still re-skin the built-in cube materials.
    if (applied.isEmpty() && bs.isEmpty()) {
        QString path = state.name;
        path.insert(path.indexOf(':') + 1, "block/");
        if (m_models.contains(path))
            applied << QJsonObject{{"model", path}};
    }
    if (applied.isEmpty() && bs.isEmpty() && state.name != "minecraft:water") {
        for (int b = 0; b < BlockCount; ++b)
            if (state.name == QString::fromUtf8(info(b).minecraft)) {
                auto basic = std::make_shared<BlockModel>(*fallbackModel(b));
                for (int face = 0; face < int(basic->faces.size()); ++face) {
                    QString tex = state.name;
                    tex.insert(tex.indexOf(':') + 1, "block/");
                    if (b == Slab)
                        tex = "minecraft:block/oak_planks";
                    if (b == Grass)
                        tex = face == 2   ? "minecraft:block/grass_block_top"
                              : face == 3 ? "minecraft:block/dirt"
                                          : "minecraft:block/grass_block_side";
                    const auto rect = m_uv.value(tex);
                    if (rect.isEmpty())
                        continue;
                    auto &f = basic->faces[face];
                    f.color = {1, 1, 1, b == Glass ? .65f : 1};
                    if (b == Grass && face == 2) {
                        f.tint=BiomeTint::Grass;
                        f.color = {.55f, .78f, .35f, 1};
                    }
                    for (int p = 0; p < 4; ++p)
                        f.uv[p] = {float(rect.x() + ((p == 2 || p == 3) ? 1 : 0) * rect.width()),
                                   float(rect.y() + ((p == 0 || p == 3) ? 1 : 0) * rect.height())};
                    if (basic->thumbnail.isEmpty())
                        basic->thumbnail = tex;
                }
                return basic;
            }
    }
    const bool water = state.name == "minecraft:water" || state.name == "minecraft:lava";
    if (water) {
        auto f = std::make_shared<BlockModel>(*fallbackModel(state.name.endsWith(":water") ? Water : Stone, state));
        auto tex = state.name.endsWith(":water") ? QString("minecraft:block/water_still")
                                                 : QString("minecraft:block/lava_still");
        auto rect = m_uv.value(tex);
        f->thumbnail = tex;
        if (!rect.isEmpty())
            for (auto &face : f->faces) {
                for (int i = 0; i < 4; ++i)
                    face.uv[i] = {float(rect.x() + ((i == 2 || i == 3) ? 1 : 0) * rect.width()),
                                  float(rect.y() + ((i == 0 || i == 3) ? 1 : 0) * rect.height())};
                face.color =
                    state.name.endsWith(":water") ? QVector4D(.3f, .55f, 1, .72f) : QVector4D(1, 1, 1, 1);
            }
        return f;
    }
    const auto optical = opticalMaterial(state.name);
    m->translucent = optical != BlockModel::OpticalCube::None ||
                     (state.name.contains("glass") && !state.name.contains("pane")) ||
                     state.name.contains("slime") ||
                     state.name.contains("honey_block");
    for (const auto &application : applied) {
        auto model = inherited(qualified(application["model"].toString()));
        auto textures = model["textures"].toObject();
        auto resolve = [&](QString tex) {
            for (int i = 0; i < 32 && tex.startsWith('#'); ++i)
                tex = textures[tex.mid(1)].toString();
            return qualified(tex);
        };
        const auto particle = resolve(textures["particle"].toString());
        if (m->thumbnail.isEmpty() && m_uv.contains(particle))
            m->thumbnail = particle;
        QMatrix4x4 blockRotation;
        blockRotation.translate(.5f, .5f, .5f);
        blockRotation.rotate(float(-(application["y"].toInt() % 360)), 0, 1, 0);
        blockRotation.rotate(float(-(application["x"].toInt() % 360)), 1, 0, 0);
        blockRotation.translate(-.5f, -.5f, -.5f);
        for (const auto &ev : model["elements"].toArray()) {
            if (m->faces.size() > 8192) {
                m->diagnostic = "模型面数超过预算";
                break;
            }
            const auto e = ev.toObject();
            auto lo = vec(e["from"]) / 16.f, hi = vec(e["to"]) / 16.f;
            if (!std::isfinite(lo.lengthSquared()) || !std::isfinite(hi.lengthSquared()) || lo.length() > 8 ||
                hi.length() > 8)
                continue;
            QMatrix4x4 transform;
            auto rot = e["rotation"].toObject();
            if (!rot.isEmpty()) {
                auto origin = vec(rot["origin"]) / 16.f;
                const QString axis = rot["axis"].toString();
                const float angle = float(std::clamp(rot["angle"].toDouble(), -45., 45.));
                transform.translate(origin);
                transform.rotate(angle, axis == "x", axis == "y", axis == "z");
                if (rot["rescale"].toBool()) {
                    float s = 1.f / std::max(.5f, std::abs(std::cos(qDegreesToRadians(angle))));
                    transform.scale(axis == "x" ? 1 : s, axis == "y" ? 1 : s, axis == "z" ? 1 : s);
                }
                transform.translate(-origin);
            }
            transform = blockRotation * transform;
            const auto faces = e["faces"].toObject();
            for (int f = 0; f < 6; ++f) {
                if (!faces.contains(directions[f]))
                    continue;
                const auto face = faces[directions[f]].toObject();
                // QRhi and the CPU renderer already draw both sides. Opposite
                // copies of a zero-thickness plant fight in depth and mirror
                // the cutout. Preserve intentionally different front/back art.
                const bool paired = lo[f / 2] == hi[f / 2] && !face.contains("cullface") &&
                                    faces.value(directions[f ^ 1]) == QJsonValue(face);
                if (paired && (f & 1))
                    continue;
                ModelFace out;
                out.doubleSided = paired;
                out.unshaded = paired && !e.value("shade").toBool(true);
                auto tex = resolve(face["texture"].toString());
                auto rect = m_uv.value(tex);
                if (m->thumbnail.isEmpty() && !rect.isEmpty())
                    m->thumbnail = tex;
                if (rect.isEmpty()) {
                    out.color = {1, .05f, .8f, 1};
                    m->diagnostic = "部分纹理缺失";
                }
                if (face["tintindex"].toInt(-1)>=0) {
                    out.color = {.55f, .78f, .35f, 1};
                    const auto &id=state.name;
                    if(id=="minecraft:grass_block" || id=="minecraft:grass" || id=="minecraft:short_grass" ||
                       id=="minecraft:tall_grass" || id=="minecraft:fern" || id=="minecraft:large_fern" ||
                       id=="minecraft:potted_fern" || id=="minecraft:sugar_cane" || id=="minecraft:pink_petals")
                        out.tint=BiomeTint::Grass;
                    else if(id=="minecraft:spruce_leaves")out.tint=BiomeTint::Spruce;
                    else if(id=="minecraft:birch_leaves")out.tint=BiomeTint::Birch;
                    else if(id=="minecraft:lily_pad")out.tint=BiomeTint::Lily;
                    else if(id=="minecraft:cherry_leaves" || id.endsWith("azalea_leaves"))out.tint=BiomeTint::Untinted;
                    else if(id.endsWith("_leaves") || id=="minecraft:vine")out.tint=BiomeTint::Foliage;
                }
                if (state.name.contains("glass") && m->translucent)
                    out.color.setW(.65f);
                auto uv = face["uv"].toArray();
                float u0 = 0, v0 = 0, u1 = 16, v1 = 16;
                if (f == 0) {
                    u0 = (1 - hi.z()) * 16;
                    u1 = (1 - lo.z()) * 16;
                    v0 = (1 - hi.y()) * 16;
                    v1 = (1 - lo.y()) * 16;
                }
                if (f == 1) {
                    u0 = lo.z() * 16;
                    u1 = hi.z() * 16;
                    v0 = (1 - hi.y()) * 16;
                    v1 = (1 - lo.y()) * 16;
                }
                if (f == 2) {
                    u0 = lo.x() * 16;
                    u1 = hi.x() * 16;
                    v0 = lo.z() * 16;
                    v1 = hi.z() * 16;
                }
                if (f == 3) {
                    u0 = lo.x() * 16;
                    u1 = hi.x() * 16;
                    v0 = (1 - hi.z()) * 16;
                    v1 = (1 - lo.z()) * 16;
                }
                if (f == 4) {
                    u0 = lo.x() * 16;
                    u1 = hi.x() * 16;
                    v0 = (1 - hi.y()) * 16;
                    v1 = (1 - lo.y()) * 16;
                }
                if (f == 5) {
                    u0 = (1 - hi.x()) * 16;
                    u1 = (1 - lo.x()) * 16;
                    v0 = (1 - hi.y()) * 16;
                    v1 = (1 - lo.y()) * 16;
                }
                if (uv.size() == 4) {
                    u0 = float(uv[0].toDouble());
                    v0 = float(uv[1].toDouble());
                    u1 = float(uv[2].toDouble());
                    v1 = float(uv[3].toDouble());
                }
                // Face vertices run bottom-left, top-left, top-right, bottom-right in model space.
                QVector2D coords[4] = {{u1, v1}, {u1, v0}, {u0, v0}, {u0, v1}};
                if (f == 2 || f == 3) {
                    coords[0] = {u0, v1};
                    coords[1] = {u1, v1};
                    coords[2] = {u1, v0};
                    coords[3] = {u0, v0};
                }
                int turn = ((face["rotation"].toInt() / 90) % 4 + 4) % 4;
                for (int p = 0; p < 4; ++p) {
                    out.points[p] = transform.map(lo + QVector3D(corners[f][p][0] * (hi.x() - lo.x()),
                                                                 corners[f][p][1] * (hi.y() - lo.y()),
                                                                 corners[f][p][2] * (hi.z() - lo.z())));
                    auto c = coords[(p + turn) % 4] / 16.f;
                    if (application["uvlock"].toBool()) {
                        const QVector3D axisU[] = {{0, 0, -1}, {0, 0, 1}, {1, 0, 0},
                                                   {1, 0, 0},  {1, 0, 0}, {-1, 0, 0}};
                        const QVector3D axisV[] = {{0, -1, 0}, {0, -1, 0}, {0, 0, 1},
                                                   {0, 0, -1}, {0, -1, 0}, {0, -1, 0}};
                        auto n = blockRotation.mapVector(normals[f]);
                        int target = f;
                        for (int d = 0; d < 6; ++d)
                            if (QVector3D::dotProduct(n, normals[d]) > .999f)
                                target = d;
                        auto u = blockRotation.mapVector(axisU[f]), v = blockRotation.mapVector(axisV[f]);
                        auto centered = c - QVector2D(.5f, .5f);
                        c = {.5f + QVector3D::dotProduct(u, axisU[target]) * centered.x() +
                                 QVector3D::dotProduct(v, axisU[target]) * centered.y(),
                             .5f + QVector3D::dotProduct(u, axisV[target]) * centered.x() +
                                 QVector3D::dotProduct(v, axisV[target]) * centered.y()};
                    }
                    out.uv[p] = {float(rect.x() + c.x() * rect.width()),
                                 float(rect.y() + c.y() * rect.height())};
                }
                out.normal =
                    QVector3D::crossProduct(out.points[1] - out.points[0], out.points[2] - out.points[0])
                        .normalized();
                auto expected = transform.mapVector(normals[f]).normalized();
                if (QVector3D::dotProduct(out.normal, expected) < 0)
                    out.normal = -out.normal;
                int cull = directions.indexOf(face["cullface"].toString());
                if (cull >= 0) {
                    auto n = blockRotation.mapVector(normals[cull]);
                    for (int d = 0; d < 6; ++d)
                        if (QVector3D::dotProduct(n, normals[d]) > .999f)
                            out.cull = d;
                }
                m->faces.push_back(out);
            }
            if (lo == QVector3D(0, 0, 0) && hi == QVector3D(1, 1, 1) && rot.isEmpty() && faces.size() == 6)
                m->full = true;
        }
    }
    if (m->faces.empty()) {
        auto fallback = std::make_shared<BlockModel>(*fallbackModel(BlockCount, state));
        fallback->thumbnail = m->thumbnail;
        return fallback;
    }
    m->leafCube = m->full && state.name.endsWith("_leaves");
    if (m->full && m->faces.size() == 6 && optical != BlockModel::OpticalCube::None) {
        // Some packs omit cullface even on a unit cube. Only infer it
        // when all six normals map to distinct axis-aligned directions.
        int mask = 0;
        int axes[6]{};
        for (int i = 0; i < 6; ++i)
            for (int d = 0; d < 6; ++d)
                if ((m->faces[i].normal - normals[d]).lengthSquared() < 1e-8f) {
                    axes[i] = d;
                    mask |= 1 << d;
                }
        if (mask == 63) {
            m->opticalCube = optical;
            for (int i = 0; i < 6; ++i)
                m->faces[i].cull = axes[i];
        }
    }
    // Alpha-cutout textures (leaves, plants, glass panes) cannot occlude adjacent blocks.
    if (state.name.contains("leaves") || state.name.contains("glass") || m->translucent)
        m->full = false;
    return m;
}
} // namespace wb
