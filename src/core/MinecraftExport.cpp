#include "MinecraftExport.h"
#include "MapMarkerData.h"
#include <QByteArray>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QUuid>
#include <QtEndian>
#include <array>
#include <bit>
#include <cmath>
#include <map>
#include <stdexcept>

namespace wb {
bool validateMapMarkers(const QJsonObject &layout, QString &error) {
    return mapdata::Markers{}.parse(layout,error);
}
bool validateMapSpawn(const World &world, QString &error) {
    mapdata::Markers m;
    int y=0;
    return m.parse(world.layout,error) && (!m.spawn || mapdata::spawnLocation(world,*m.spawn,y,error));
}
namespace {
using mapdata::Exterior;
enum class Body : uint8_t { Omit, Edited, Ocean, Void };

// One byte per candidate chunk during export (1 MiB at 16K), rather than a
// dense voxel volume. Edited chunks always win, including unloaded regions.
struct Coverage {
    QRect chunks;
    std::vector<Body> bodies;
    int total=0;
    QPoint nearest;
    Body &at(int x,int z) {
        return bodies[size_t(z-chunks.top())*chunks.width()+x-chunks.left()];
    }
    Coverage(const World &w,QRect requested,QRect exported,const mapdata::Markers &marks,std::atomic_bool *cancelled)
        : chunks(exported.x()/16,exported.y()/16,exported.width()/16,exported.height()/16),
          bodies(size_t(chunks.width())*chunks.height(),Body::Omit) {
        // Fill markers round outwards to whole Minecraft chunks. These are
        // restricted to the scene envelope (or the selected export area).
        for (const auto &f:marks.fills) {
            const QRect r=f.bounds.intersected(exported);
            if (r.isEmpty()) continue;
            const auto mode=mapdata::exterior(f.data["mode"].toString());
            const Body body=mode==marks.outside?Body::Omit:mode==Exterior::Ocean?Body::Ocean:Body::Void;
            for (int z=floorDiv(r.top(),16);z<=floorDiv(r.bottom(),16);++z) {
                if (cancelled && cancelled->load()) throw std::runtime_error("导出已取消");
                auto &first=at(floorDiv(r.left(),16),z);
                std::fill_n(&first,floorDiv(r.right(),16)-floorDiv(r.left(),16)+1,body);
            }
        }
        qint64 best=-1;
        const auto center=requested.center();
        for (int cz=chunks.top();cz<=chunks.bottom();++cz) {
            if (cancelled && cancelled->load()) throw std::runtime_error("导出已取消");
            for (int cx=chunks.left();cx<=chunks.right();++cx) {
                auto &b=at(cx,cz);
                if (w.hasPartition(cx*16,cz*16)) {
                    b=Body::Edited;
                    // Keep the old exact center on rectangular maps. Never
                    // choose the ungenerated hole of a ring-shaped project.
                    const auto part=QRect(cx*16,cz*16,16,16).intersected(requested);
                    const QPoint p(std::clamp(center.x(),part.left(),part.right()),
                                   std::clamp(center.y(),part.top(),part.bottom()));
                    const auto v=p-center;
                    const qint64 distance=qint64(v.x())*v.x()+qint64(v.y())*v.y();
                    if (best<0 || distance<best) {
                        best=distance;
                        nearest=p;
                    }
                }
                if (b!=Body::Omit) ++total;
            }
        }
        if (best<0) throw std::runtime_error("导出范围内没有已创建的分区");
    }
};

struct OceanLayers {
    int stone=0, gravel=0, water=0;
    explicit OceanLayers(int seaLevel) {
        // Leave a bedrock floor even if the sea has been lowered to MinY.
        const int available=std::clamp(seaLevel-World::MinY,0,World::MaxY-World::MinY-1);
        water=std::min(32,std::max(available-1,available?1:0));
        gravel=std::min(4,available-water);
        stone=available-water-gravel;
    }
};
struct Nbt {
    QByteArray b;
    void u8(uint8_t v) { b.append(char(v)); }
    void i16(int16_t v) {
        char p[2];
        qToBigEndian(v, p);
        b.append(p, 2);
    }
    void i32(int32_t v) {
        char p[4];
        qToBigEndian(v, p);
        b.append(p, 4);
    }
    void i64(int64_t v) {
        char p[8];
        qToBigEndian(v, p);
        b.append(p, 8);
    }
    void str(const QByteArray &v) {
        i16(int16_t(v.size()));
        b += v;
    }
    void tag(int t, const char *name) {
        u8(uint8_t(t));
        str(name);
    }
    void compound(const char *name) { tag(10, name); }
    void end() { u8(0); }
    void byte(const char *name, int v) {
        tag(1, name);
        u8(uint8_t(v));
    }
    void integer(const char *name, int v) {
        tag(3, name);
        i32(v);
    }
    void lng(const char *name, int64_t v) {
        tag(4, name);
        i64(v);
    }
    void text(const char *name, const QByteArray &v) {
        tag(8, name);
        str(v);
    }
    void list(const char *name, int type, int n) {
        tag(9, name);
        u8(uint8_t(type));
        i32(n);
    }
    void longs(const char *name, const std::vector<uint64_t> &a) {
        tag(12, name);
        i32(int(a.size()));
        for (auto v : a)
            i64(int64_t(v));
    }
};
std::vector<uint64_t> pack(const std::vector<int> &values, int bits) {
    int per = 64 / bits;
    std::vector<uint64_t> out((values.size() + per - 1) / per);
    for (size_t i = 0; i < values.size(); ++i)
        out[i / per] |= uint64_t(values[i]) << ((i % per) * bits);
    return out;
}
uint32_t crc32(const QByteArray &b) {
    uint32_t crc = 0xffffffff;
    for (unsigned char c : b) {
        crc ^= c;
        for (int i = 0; i < 8; ++i)
            crc = (crc >> 1) ^ (0xedb88320u & uint32_t(-int(crc & 1)));
    }
    return ~crc;
}
QByteArray gzip(const QByteArray &raw) {
    const QByteArray z = qCompress(raw, 6).mid(4);
    QByteArray b = QByteArray::fromHex("1f8b0800000000000003");
    b += z.mid(2, z.size() - 6);
    char tail[8];
    qToLittleEndian(crc32(raw), tail);
    qToLittleEndian(uint32_t(raw.size()), tail + 4);
    b.append(tail, 8);
    return b;
}
void write(const QString &path, const QByteArray &b) {
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::NewOnly) || f.write(b) != b.size() || !f.flush())
        throw std::runtime_error(("写入失败: " + path + " " + f.errorString()).toStdString());
}
void paletteEntry(Nbt &n, const BlockState &b) {
    n.text("Name", b.name.toUtf8());
    if (!b.properties.isEmpty()) {
        n.compound("Properties");
        for (auto p = b.properties.begin(); p != b.properties.end(); ++p)
            n.text(p.key().toUtf8().constData(), p.value().toUtf8());
        n.end();
    }
    n.end();
}
QByteArray chunk(const World &w, int cx, int cz, Body body,
                 const std::vector<const mapdata::Shape *> &markers) {
    const bool edited=body==Body::Edited, ocean=body==Body::Ocean;
    const OceanLayers layers(w.seaLevel);
    int columnHeights[16][16];
    if (edited)
        for (int z = 0; z < 16; ++z)
            for (int x = 0; x < 16; ++x)
                columnHeights[z][x] = w.height(cx * 16 + x, cz * 16 + z);
    Nbt n;
    n.compound("");
    n.integer("DataVersion", 3465);
    n.integer("xPos", cx);
    n.integer("zPos", cz);
    n.integer("yPos", -4);
    n.text("Status", "minecraft:full");
    n.lng("LastUpdate", 0);
    n.lng("InhabitedTime", 0);
    n.byte("isLightOn", 0);
    std::vector<uint8_t> biomes;
    std::vector<int> quart;
    for (int z=2;z<16;z+=4)
        for (int x=2;x<16;x+=4) {
            const int wx=cx*16+x, wz=cz*16+z;
            uint8_t id=edited?w.baseBiomeAt(wx,wz):uint8_t(ocean?6:0);
            for (const auto *shape:markers)
                if (shape->contains(wx,wz)) {
                    id=uint8_t(shape->biome);
                    break;
                }
            auto it=std::find(biomes.begin(),biomes.end(),id);
            quart.push_back(int(it-biomes.begin()));
            if (it==biomes.end()) biomes.push_back(id);
        }
    std::vector<int> indices3d;
    for (int y=0;y<4;++y) indices3d.insert(indices3d.end(),quart.begin(),quart.end());
    int biomeBits=1;
    while ((1u<<biomeBits)<biomes.size()) ++biomeBits;
    n.list("sections", 10, 24);
    for (int sy = -4; sy < 20; ++sy) {
        n.byte("Y", sy);
        std::vector<int> indices(w.palette.size(), -1);
        std::vector<Block> palette;
        std::vector<int> values;
        values.reserve(4096);
        if (!edited) {
            for (int y=0;y<16;++y) {
                const int h=sy*16+y-World::MinY;
                const Block b=!ocean?Air:h==0?Bedrock:h<=layers.stone?Stone:
                    h<=layers.stone+layers.gravel?BlockCount:h<=w.seaLevel-World::MinY?Water:Air;
                auto it=std::find(palette.begin(),palette.end(),b);
                const int slot=int(it-palette.begin());
                if (it==palette.end()) palette.push_back(b);
                values.insert(values.end(),256,slot);
            }
        } else for (int y = 0; y < 16; ++y)
            for (int z = 0; z < 16; ++z)
                for (int x = 0; x < 16; ++x) {
                    Block b = w.blockAtHeight(cx * 16 + x, sy * 16 + y, cz * 16 + z, columnHeights[z][x]);
                    if (indices[b] < 0) {
                        indices[b] = int(palette.size());
                        palette.push_back(b);
                    }
                    values.push_back(indices[b]);
                }
        n.compound("block_states");
        n.list("palette", 10, int(palette.size()));
        for (Block b : palette) {
            if (!edited && b==BlockCount) {
                n.text("Name","minecraft:gravel");
                n.end();
            } else paletteEntry(n,w.palette[b]);
        }
        if (palette.size() > 1) {
            int bits = 4;
            while ((1u << bits) < palette.size())
                ++bits;
            n.longs("data", pack(values, bits));
        }
        n.end();
        n.compound("biomes");
        n.list("palette", 8, int(biomes.size()));
        for (auto id:biomes) n.str(World::Biomes[id]);
        if (biomes.size()>1) n.longs("data",pack(indices3d,biomeBits));
        n.end();
        n.end();
    }
    std::vector<int> surface(256), floor(256);
    if (ocean) {
        std::fill(surface.begin(),surface.end(),w.seaLevel-World::MinY+1);
        std::fill(floor.begin(),floor.end(),1+layers.stone+layers.gravel);
    } else if (edited) for (int z = 0; z < 16; ++z)
        for (int x = 0; x < 16; ++x) {
            bool s = false, f = false;
            for (int y = World::MaxY - 1; y >= World::MinY; --y) {
                Block b = w.blockAtHeight(cx * 16 + x, y, cz * 16 + z, columnHeights[z][x]);
                if (!s && b != Air) {
                    surface[z * 16 + x] = y - World::MinY + 1;
                    s = true;
                }
                if (!f && b != Air && b != Water &&
                    (b<BlockCount || (w.palette[b].name!="minecraft:lava" &&
                                      w.palette[b].name!="minecraft:water" && !w.isAir(b)))) {
                    floor[z * 16 + x] = y - World::MinY + 1;
                    f = true;
                }
                if (s && f)
                    break;
            }
        }
    n.compound("Heightmaps");
    n.longs("WORLD_SURFACE", pack(surface, 9));
    n.longs("MOTION_BLOCKING", pack(surface, 9));
    n.longs("MOTION_BLOCKING_NO_LEAVES", pack(surface, 9));
    n.longs("OCEAN_FLOOR", pack(floor, 9));
    n.end();
    std::vector<QByteArray> blockEntities;
    if (edited && w.generated)
        for (auto &[key, raw] : w.generated->blockEntities) {
            int x, y, z;
            w.decode(key, x, y, z);
            if (floorDiv(x, 16) == cx && floorDiv(z, 16) == cz && !w.explicitOverride(key))
                blockEntities.push_back(raw);
        }
    n.list("block_entities", 10, int(blockEntities.size()));
    for (auto &raw : blockEntities)
        n.b += raw;
    n.list("block_ticks", 10, 0);
    n.list("fluid_ticks", 10, 0);
    n.list("PostProcessing", 9, 24);
    for (int i = 0; i < 24; ++i) {
        n.u8(2);
        n.i32(0);
    }
    n.compound("structures");
    n.compound("starts");
    n.end();
    n.compound("References");
    n.end();
    n.end();
    n.end();
    return n.b;
}
QByteArray level(const World &w, const QString &name, QRect area, const Coverage &coverage,
                 const mapdata::Markers &markers) {
    Nbt n;
    n.compound("");
    n.compound("Data");
    n.integer("DataVersion", 3465);
    n.integer("version", 19133);
    n.compound("Version");
    n.integer("Id", 3465);
    n.text("Name", "1.20.1");
    n.text("Series", "main");
    n.byte("Snapshot", 0);
    n.end();
    n.text("LevelName", name.toUtf8());
    n.integer("GameType", 1);
    n.byte("allowCommands", 1);
    n.byte("hardcore", 0);
    n.byte("initialized", 1);
    n.byte("Difficulty", 1);
    n.byte("DifficultyLocked", 0);
    int sx=coverage.nearest.x(), sz=coverage.nearest.y(), spawnY=w.height(sx,sz)+3;
    // A full export must report a stale spawn after its partition is removed.
    const bool manual=markers.spawn && (area==QRect(w.originX,w.originZ,w.width,w.depth) ||
                                        area.contains(markers.spawn->points.front()));
    if (manual) {
        const auto &spawn=*markers.spawn;
        sx=spawn.points.front().x();
        sz=spawn.points.front().y();
        QString error;
        if (!mapdata::spawnLocation(w,spawn,spawnY,error)) throw std::runtime_error(error.toStdString());
        n.tag(5,"SpawnAngle");
        n.i32(std::bit_cast<int32_t>(float(spawn.data["yaw"].toInt())));
    } else for (int y = World::MaxY - 1; y >= World::MinY; --y)
        if (w.block(sx, y, sz) != Air) {
            spawnY = std::min(World::MaxY - 1, y + 3);
            break;
        }
    n.integer("SpawnX", sx);
    n.integer("SpawnY", spawnY);
    n.integer("SpawnZ", sz);
    n.lng("Time", 0);
    n.lng("DayTime", 1000);
    n.lng("LastPlayed", QDateTime::currentMSecsSinceEpoch());
    n.lng("SizeOnDisk", 0);
    n.integer("clearWeatherTime", 6000);
    n.byte("raining", 0);
    n.byte("thundering", 0);
    n.compound("GameRules");
    if (manual) n.text("spawnRadius","0");
    n.text("doMobSpawning", "false");
    n.text("doDaylightCycle", "false");
    n.end();
    n.compound("DataPacks");
    n.list("Enabled", 8, 1);
    n.str("vanilla");
    n.list("Disabled", 8, 0);
    n.end();
    n.compound("WorldGenSettings");
    n.lng("seed", markers.seed);
    n.byte("generate_features", markers.outside==Exterior::Vanilla);
    n.byte("bonus_chest", 0);
    n.compound("dimensions");
    n.compound("minecraft:overworld");
    n.text("type", "minecraft:overworld");
    n.compound("generator");
    if (markers.outside==Exterior::Vanilla) {
        n.text("type","minecraft:noise");
        n.text("settings","minecraft:overworld");
        n.compound("biome_source");
        n.text("type","minecraft:multi_noise");
        n.text("preset","minecraft:overworld");
        n.end();
    } else {
        const bool ocean=markers.outside==Exterior::Ocean;
        n.text("type","minecraft:flat");
        n.compound("settings");
        n.text("biome",ocean?"minecraft:ocean":"minecraft:the_void");
        n.byte("lakes",0);
        n.byte("features",0);
        const OceanLayers layers(w.seaLevel);
        n.list("layers",10,ocean?1+(layers.stone>0)+(layers.gravel>0)+(layers.water>0):1);
        auto layer=[&](const char *id,int height) {
            if (!height) return;
            n.text("block",id);
            n.integer("height",height);
            n.end();
        };
        if (ocean) {
            layer("minecraft:bedrock",1);
            layer("minecraft:stone",layers.stone);
            layer("minecraft:gravel",layers.gravel);
            layer("minecraft:water",layers.water);
        } else layer("minecraft:air",1);
        n.list("structure_overrides",8,0);
        n.end();
    }
    n.end();
    n.end();
    for (bool nether : {true, false}) {
        n.compound(nether ? "minecraft:the_nether" : "minecraft:the_end");
        n.text("type", nether ? "minecraft:the_nether" : "minecraft:the_end");
        n.compound("generator");
        n.text("type", "minecraft:noise");
        n.text("settings", nether ? "minecraft:nether" : "minecraft:end");
        n.compound("biome_source");
        n.text("type", nether ? "minecraft:multi_noise" : "minecraft:the_end");
        if (nether)
            n.text("preset", "minecraft:nether");
        n.end();
        n.end();
        n.end();
    }
    n.end();
    n.end();
    n.end();
    n.end();
    return gzip(n.b);
}
} // namespace
ExportResult exportMinecraft(const World &w, const QString &directory, std::atomic_bool *cancelled,
                             std::function<void(int, int)> progress, QRect area) {
    ExportResult result;
    result.path = QDir::cleanPath(directory);
    QString temp;
    try {
        if (!w.resourceVersion.isEmpty() && w.resourceVersion != "1.20.1")
            throw std::runtime_error("本版只支持导出 1.20.1，资源版本不匹配");
        QSet<Block> checked;
        auto validateMaterial = [&](Block b) {
            if (b >= w.palette.size())
                throw std::runtime_error("工程包含越界的方块索引");
            if (b < BlockCount || checked.contains(b))
                return;
            checked.insert(b);
            // Fixed states used by the water tool are known for Java 1.20.1.
            // Never accept extra properties or arbitrary dynamic blocks here.
            const auto &state=w.palette[b];
            if (validSnow(state)) return;
            if(state.name=="minecraft:lava" && state.properties.size()==1 &&
               state.properties.value("level")=="0")return;
            if(state.properties.isEmpty() && (state.name=="minecraft:blackstone" ||
               state.name=="minecraft:obsidian" || state.name=="minecraft:cobblestone" ||
               state.name=="minecraft:gravel" || state.name=="minecraft:terracotta" ||
               state.name=="minecraft:orange_terracotta" || state.name=="minecraft:red_terracotta" ||
               state.name=="minecraft:stone_bricks" || state.name=="minecraft:sandstone" || state.name=="minecraft:red_sand"))return;
            QString error;
            if (!w.assets || w.assets->version != "1.20.1" || !w.assets->validate(w.palette[b], error))
                throw std::runtime_error(("动态方块需要对应的 1.20.1 客户端资源：" + state.name + " " + error).toUtf8().constData());
        };
        if (w.imported)
            for (const auto &run : w.imported->runs) validateMaterial(run.block);
        for (const auto *store : {&w.overrides, &w.layerCells})
            for (const auto &[key, b] : *store) validateMaterial(b);
        if (w.generated)
            for (auto &[key, b] : w.generated->cells)
                validateMaterial(b);
        if (w.generated)
            for (const auto &[id,tile]:w.generated->paint)
                for (const auto &layer:tile->layers) {
                    validateMaterial(layer.surface);
                    if (layer.depth>1) validateMaterial(layer.under);
                }
        QString themeError;
        if (!validateTheme(w.theme, w.palette.size(), themeError))
            throw std::runtime_error(themeError.toStdString());
        if (w.theme.enabled)
            for (const auto &band : w.theme.bands) {
                validateMaterial(band.surface);
                validateMaterial(band.subsurface);
            }
        if (w.width < 32 || w.width > 16384 || w.depth < 32 || w.depth > 16384 || w.originX % 16 ||
            w.originZ % 16 || w.heights.size() != size_t(w.width) * w.depth)
            throw std::runtime_error("不支持的世界尺寸或区块对齐");
        const QRect bounds(w.originX, w.originZ, w.width, w.depth);
        if (area.isNull())
            area = bounds;
        else if (!area.isValid() || !bounds.contains(area))
            throw std::runtime_error("导出选区越界");
        if (QFile::exists(result.path))
            throw std::runtime_error("目标目录已存在，请使用新的存档名称");
        temp = result.path + ".partial-" + QUuid::createUuid().toString(QUuid::Id128);
        if (!QDir().mkpath(temp + "/region"))
            throw std::runtime_error("无法创建导出目录");
        const int minCX = floorDiv(area.left(), 16), maxCX = floorDiv(area.right(), 16);
        const int minCZ = floorDiv(area.top(), 16), maxCZ = floorDiv(area.bottom(), 16);
        // Blocks and entities use complete chunks, including negative chunks.
        // Keep the requested center for spawn so rectangular maps do not shift it.
        const QRect exportedArea(QPoint(minCX * 16, minCZ * 16),
                     QPoint((maxCX + 1) * 16 - 1, (maxCZ + 1) * 16 - 1));
        mapdata::Markers marks;
        marks.seed=w.seed;
        QString issue;
        if (!marks.parse(w.layout,issue)) throw std::runtime_error(issue.toStdString());
        Coverage coverage(w,area,exportedArea,marks,cancelled);
        const QByteArray levelData=level(w,QFileInfo(result.path).fileName(),area,coverage,marks);
        for (int rz = floorDiv(minCZ, 32); rz <= floorDiv(maxCZ, 32); ++rz)
            for (int rx = floorDiv(minCX, 32); rx <= floorDiv(maxCX, 32); ++rx) {
                QByteArray region(8192, 0);
                std::vector<const mapdata::Shape *> local, nearby;
                for (auto it=marks.biomes.crbegin();it!=marks.biomes.crend();++it)
                    if (it->bounds.intersects(QRect(rx*512,rz*512,512,512))) local.push_back(&*it);
                for (int cz = std::max(minCZ, rz * 32); cz <= std::min(maxCZ, rz * 32 + 31); ++cz)
                    for (int cx = std::max(minCX, rx * 32); cx <= std::min(maxCX, rx * 32 + 31); ++cx) {
                        if (cancelled && cancelled->load())
                            throw std::runtime_error("导出已取消");
                        const auto body=coverage.at(cx,cz);
                        if (body==Body::Omit) continue;
                        nearby.clear();
                        for (auto *shape:local)
                            if (shape->bounds.intersects(QRect(cx*16,cz*16,16,16))) nearby.push_back(shape);
                        const QByteArray data=qCompress(chunk(w,cx,cz,body,nearby),6).mid(4);
                        const int sectors = (int(data.size()) + 5 + 4095) / 4096;
                        if (sectors > 255)
                            throw std::runtime_error("区块超过普通 Region 记录容量");
                        const int offset = int(region.size()) / 4096,
                                  index = (cx - rx * 32) + (cz - rz * 32) * 32;
                        qToBigEndian(uint32_t((offset << 8) | sectors), region.data() + index * 4);
                        qToBigEndian(uint32_t(QDateTime::currentSecsSinceEpoch()),
                                     region.data() + 4096 + index * 4);
                        QByteArray record(sectors * 4096, 0);
                        qToBigEndian(uint32_t(data.size() + 1), record.data());
                        record[4] = 2;
                        std::copy(data.begin(), data.end(), record.begin() + 5);
                        region += record;
                        ++result.chunks;
                        if (progress)
                            progress(result.chunks, coverage.total);
                    }
                if (region.size()>8192)
                    write(temp + QString("/region/r.%1.%2.mca").arg(rx).arg(rz), region);
            }
        if (w.generated && !w.generated->entities.empty()) {
            if (!QDir().mkpath(temp + "/entities"))
                throw std::runtime_error("无法创建实体目录");
            std::map<std::pair<int, int>, std::map<std::pair<int, int>, std::vector<QByteArray>>> regions;
            for (auto &e : w.generated->entities) {
                int x = int(std::floor(e.position.x())), z = int(std::floor(e.position.z()));
                if (!exportedArea.contains(x, z) || !w.hasPartition(x,z))
                    continue;
                int cx = floorDiv(x, 16), cz = floorDiv(z, 16);
                regions[{floorDiv(cx, 32), floorDiv(cz, 32)}][{cx, cz}].push_back(e.nbt);
            }
            for (auto &[r, chunks] : regions) {
                QByteArray region(8192, 0);
                for (auto &[c, entities] : chunks) {
                    if (cancelled && cancelled->load())
                        throw std::runtime_error("导出已取消");
                    Nbt n;
                    n.compound("");
                    n.integer("DataVersion", 3465);
                    n.tag(11, "Position");
                    n.i32(2);
                    n.i32(c.first);
                    n.i32(c.second);
                    n.list("Entities", 10, int(entities.size()));
                    for (auto &raw : entities)
                        n.b += raw;
                    n.end();
                    auto data = qCompress(n.b, 6).mid(4);
                    int sectors = (data.size() + 5 + 4095) / 4096;
                    if (sectors > 255)
                        throw std::runtime_error("实体区块超过Region容量");
                    int index = c.first - r.first * 32 + (c.second - r.second * 32) * 32;
                    int offset = region.size() / 4096;
                    qToBigEndian(uint32_t(offset << 8 | sectors), region.data() + index * 4);
                    QByteArray record(sectors * 4096, 0);
                    qToBigEndian(uint32_t(data.size() + 1), record.data());
                    record[4] = 2;
                    std::copy(data.begin(), data.end(), record.begin() + 5);
                    region += record;
                }
                write(temp + QString("/entities/r.%1.%2.mca").arg(r.first).arg(r.second), region);
            }
        }
        const auto guards=mapdata::regionFile(marks.guards,exportedArea,area!=bounds);
        if (!guards.isEmpty()) {
            if (!QDir().mkpath(temp+"/WorldGuard")) throw std::runtime_error("无法创建 WorldGuard 目录");
            write(temp+"/WorldGuard/regions.yml",guards);
        }
        write(temp+"/level.dat",levelData);
        if (cancelled && cancelled->load())
            throw std::runtime_error("导出已取消");
        if (!QDir().rename(temp, result.path))
            throw std::runtime_error("导出完成但目录发布失败");
        result.ok = true;
    } catch (const std::exception &e) {
        result.error = QString::fromUtf8(e.what());
        if (!temp.isEmpty())
            QDir(temp).removeRecursively();
    }
    return result;
}
} // namespace wb
