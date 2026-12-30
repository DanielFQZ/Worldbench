#include "World.h"
#include "LiquidSurface.h"
#include "MapMarkerData.h"
#include "WorldPartitions.inc"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace wb {
const BlockInfo &info(Block b) {
    static const BlockInfo types[] = {{"空气", "minecraft:air", 0, 0, 0, 0, false},
                                      {"草方块", "minecraft:grass_block", .36f, .58f, .26f, 1, true},
                                      {"泥土", "minecraft:dirt", .43f, .31f, .21f, 1, true},
                                      {"石头", "minecraft:stone", .51f, .55f, .59f, 1, true},
                                      {"沙子", "minecraft:sand", .78f, .72f, .51f, 1, true},
                                      {"水", "minecraft:water", .19f, .48f, .66f, .72f, true},
                                      {"橡木木板", "minecraft:oak_planks", .62f, .44f, .25f, 1, true},
                                      {"玻璃", "minecraft:glass", .66f, .85f, .9f, .30f, true},
                                      {"橡木半砖", "minecraft:oak_slab", .66f, .49f, .29f, 1, false},
                                      {"基岩", "minecraft:bedrock", .22f, .24f, .27f, 1, true}};
    return types[b < BlockCount ? b : Air];
}
int floorDiv(int v, int d) {
    return v >= 0 ? v / d : -((-v + d - 1) / d);
}
World::World() {
    for (int i = 0; i < BlockCount; ++i) {
        BlockState state{QString::fromUtf8(info(i).minecraft), {}};
        if (i == Grass)
            state.properties["snowy"] = "false";
        if (i == Water)
            state.properties["level"] = "0";
        if (i == Slab) {
            state.properties["type"] = "bottom";
            state.properties["waterlogged"] = "false";
        }
        palette.push_back(state);
        models.push_back(fallbackModel(i));
    }
}
Block World::intern(const BlockState &state) {
    for (size_t i = 0; i < palette.size(); ++i)
        if (palette[i] == state)
            return Block(i);
    if (palette.size() >= 65536)
        throw std::runtime_error("工程方块状态数量超过 65536");
    palette.push_back(state);
    models.push_back(assets ? assets->model(state) : fallbackModel(BlockCount, state));
    return Block(palette.size() - 1);
}
void World::setAssets(std::shared_ptr<const AssetLibrary> library) {
    assets = std::move(library);
    models.clear();
    if (assets) {
        resourcePaths = assets->sources;
        resourceVersion = assets->version;
    } else {
        resourcePaths.clear();
        resourceVersion.clear();
    }
    for (size_t i = 0; i < palette.size(); ++i)
        models.push_back(assets ? assets->model(palette[i]) : fallbackModel(int(i), palette[i]));
}
World World::create(int n, int randomSeed) {
    if (n < 32 || n > 256 || n % 32)
        throw std::invalid_argument("P0 world creation requires size 32..256, aligned to 32");
    World w;
    w.width = w.depth = n;
    w.overrides = VoxelPages<Block>(n, n);
    w.terrainOverrideKeys = VoxelPages<uint8_t>(n, n);
    w.layerCells = VoxelPages<Block>(n, n);
    w.originX = w.originZ = -n / 2;
    w.seed = randomSeed;
    w.heights.configure(WorldOptions{n, randomSeed}, w.originX, w.originZ);
    std::vector<int16_t> legacy(n * n);
    const double phase = (randomSeed % 997) * .009;
    for (int z = 0; z < n; ++z)
        for (int x = 0; x < n; ++x) {
            const double wx = x + w.originX, wz = z + w.originZ;
            const double ridge = 17 * std::exp(-((wx - 12) * (wx - 12) + (wz + 9) * (wz + 9)) / 650.0);
            legacy[z * n + x] =
                int16_t(std::lround(13 + ridge + 4 * std::sin(wx * .075 + phase) * std::cos(wz * .06) -
                                    3 * std::cos(wz * .09 + phase)));
        }
    w.heights.assign(std::move(legacy));
    // Small native-block reference strip exercises partial geometry and alpha passes.
    for (int x = -12; x <= 0; ++x) {
        int y = w.height(x, 4) + 1;
        w.setBlock(x, y, 4, x < -8 ? Planks : x < -4 ? Slab : Glass);
    }
    return w;
}
World World::create(const WorldOptions &o) {
    const int depth = o.depth ? o.depth : o.width;
    if (o.width < 32 || o.width > 16384 || depth < 32 || depth > 16384 || o.seed < -1000000 ||
        o.seed > 1000000 || o.seaLevel < MinY || o.seaLevel >= MaxY || o.baseHeight < MinY + 1 ||
        o.baseHeight > MaxY - 2 || o.variation < 0 || o.variation > 128 || o.generator < 0 || o.generator > 1)
        throw std::invalid_argument("建图参数超出当前支持范围");
    World w;
    w.width = o.width;
    w.depth = depth;
    w.overrides = VoxelPages<Block>(w.width, w.depth);
    w.terrainOverrideKeys = VoxelPages<uint8_t>(w.width, w.depth);
    w.layerCells = VoxelPages<Block>(w.width, w.depth);
    w.originX = -(w.width / 32) * 16;
    w.originZ = -(w.depth / 32) * 16;
    w.seed = o.seed;
    w.seaLevel = o.seaLevel;
    w.heights.configure(o, w.originX, w.originZ);
    return w;
}
bool World::isAir(Block b) const {
    if (b == Air)
        return true;
    if (b >= palette.size())
        return false;
    const auto &n = palette[b].name;
    return n == "minecraft:air" || n == "minecraft:cave_air" || n == "minecraft:void_air";
}
std::set<int> affectedChunks(const World &w, const Command &command) {
    std::set<int> chunks;
    const int n = w.chunksX();
    const int radius = std::any_of(w.models.begin(), w.models.end(), [](const auto &model) {
        return model && model->emission > 0;
    }) ? World::LavaReach : 1;
    if ((command.deltaAfter || command.editsAfter) && command.heightArea.isValid()) {
        const auto area = command.heightArea.adjusted(-radius, -radius, radius, radius)
                              .intersected(QRect(w.originX, w.originZ, w.width, w.depth));
        for (int z = (area.top() - w.originZ) / 16; z <= (area.bottom() - w.originZ) / 16; ++z)
            for (int x = (area.left() - w.originX) / 16; x <= (area.right() - w.originX) / 16; ++x)
                chunks.insert(z * n + x);
    }
    auto add = [&](int x, int z) {
        // A source or an occluder can affect light across a chunk boundary.
        for (int cz = std::max(0, floorDiv(z-radius-w.originZ,16));
             cz <= std::min(w.chunksZ()-1, floorDiv(z+radius-w.originZ,16)); ++cz)
            for (int cx = std::max(0, floorDiv(x-radius-w.originX,16));
                 cx <= std::min(n-1, floorDiv(x+radius-w.originX,16)); ++cx)
                chunks.insert(cz * n + cx);
    };
    for (const auto &h : command.heights)
        add(h.index % w.width + w.originX, h.index / w.width + w.originZ);
    for (const auto &c : command.cells) {
        int x, y, z;
        w.decode(c.key, x, y, z);
        add(x, z);
    }
    return chunks;
}
bool World::contains(int x, int y, int z) const {
    return y >= MinY && y < MaxY && hasPartition(x, z);
}
int World::column(int x, int z) const {
    return (z - originZ) * width + x - originX;
}
const WaterColumn *World::channel(int index) const {
    if (!bedPreview.isEmpty()) {
        auto it=bedPreview.constFind(index);
        if (it!=bedPreview.cend()) return &it.value();
    }
    if (!generated || !generated->channels) return nullptr;
    const auto &surface=generated->channels->surface;
    auto it=surface.find(index);
    return it==surface.end()?nullptr:&it->second;
}
int World::brushHeight(int x,int z) const {
    if (!contains(x,0,z)) return MinY-1;
    const auto i=column(x,z);
    if (const auto *c=channel(i)) return c->bed;
    return heights[i];
}
Block World::brushBlock(int x,int y,int z,int h) const {
    if (y==h && contains(x,y,z)) {
        const auto *c=channel(column(x,z));
        if (c && c->block) return c->block;
    }
    return terrainBlock(x,y,z,h);
}
// Cache one byte per horizontal Java quart. World snapshots share the
// immutable result. Unmarked cells retain the imported or legacy base.
struct BiomeMarkers {
    int left=0,top=0,stride=0;
    std::vector<uint8_t> cells;
    QJsonArray shapes;
};
bool World::refreshBiomeMarkers() {
    QJsonArray shapes;
    for(const auto &value:layout.value("markers").toArray()) {
        const auto m=value.toObject();
        if(m.value("kind")=="biome")
            shapes.append(QJsonArray{m.value("biome"),m.value("points"),m.value("priority").toInt()});
    }
    auto previous=biomeMarkers;
    if(shapes.isEmpty()) {
        biomeMarkers.reset();
        return bool(previous);
    }
    const int x0=floorDiv(originX,4), z0=floorDiv(originZ,4);
    const int stride=floorDiv(originX+width-1,4)-x0+1;
    const size_t count=size_t(stride)*(floorDiv(originZ+depth-1,4)-z0+1);
    if(previous && previous->left==x0 && previous->top==z0 && previous->stride==stride &&
       previous->cells.size()==count && previous->shapes==shapes)return false;
    mapdata::Markers parsed;
    QString error;
    if(!parsed.parse(layout,error))return false;
    auto index=std::make_shared<BiomeMarkers>();
    index->shapes=std::move(shapes);
    index->left=x0;index->top=z0;index->stride=stride;
    index->cells.assign(count,Unmarked);
    const QRect extent(originX-2,originZ-2,width+4,depth+4);
    bool active=false;
    for(const auto &shape:parsed.biomes) {
        const QRect r=extent.intersected(shape.bounds);
        if(r.isEmpty())continue;
        for(int z=std::max(z0,floorDiv(r.top()+1,4));z<=std::min(floorDiv(originZ+depth-1,4),floorDiv(r.bottom()-2,4));++z)
            for(int x=std::max(x0,floorDiv(r.left()+1,4));x<=std::min(x0+stride-1,floorDiv(r.right()-2,4));++x) {
                const int wx=4*x+2,wz=4*z+2;
                if(shape.contains(wx,wz) && hasPartition(std::clamp(wx,originX,originX+width-1),std::clamp(wz,originZ,originZ+depth-1))) {
                    index->cells[(z-z0)*stride+x-x0]=uint8_t(shape.biome);
                    active=true;
                }
            }
    }
    if(!active)index.reset();
    if(previous && index && previous->stride==stride && previous->left==x0 && previous->top==z0 &&
       previous->cells==index->cells)return false;
    biomeMarkers=index;
    return bool(previous) || bool(index);
}
uint8_t World::markedBiomeAt(int x,int z) const {
    if(!biomeMarkers || !contains(x,0,z))return Unmarked;
    const auto &m=*biomeMarkers;
    const int col=floorDiv(x,4)-m.left,row=floorDiv(z,4)-m.top;
    if(col<0 || col>=m.stride || row<0 || size_t(row)*m.stride+col>=m.cells.size())return Unmarked;
    return m.cells[size_t(row)*m.stride+col];
}
uint8_t World::biomeAt(int x,int z) const {
    auto id=markedBiomeAt(x,z);
    return id==Unmarked?baseBiomeAt(x,z):id;
}
uint8_t World::baseBiomeAt(int x, int z) const {
    if (!contains(x,0,z)) return 0;
    x=std::clamp(floorDiv(x,4)*4+2-originX,0,width-1);
    z=std::clamp(floorDiv(z,4)*4+2-originZ,0,depth-1);
    if (generated && !generated->paint.empty()) {
        auto it=generated->paint.find(GeneratedCreation::tileKey(x,z));
        if (it!=generated->paint.end()) {
            auto id=it->second->biomes[((z&63)>>2)*16+((x&63)>>2)];
            if (id) return id;
        }
    }
    return imported ? imported->columns[z*width+x].biome : 0;
}
int World::columnTop(int x,int z,int h) const {
    if(const auto *c=moltenColumn(x,z))return std::max(h,c->curtain);
    if (!imported || !heights.dense || !contains(x,0,z)) return h;
    const auto i=column(x,z);
    return std::clamp(h+imported->columns[i].top-(*heights.dense)[i],h,MaxY-1);
}
QVector4D World::grassColor(QVector4D color,int x,int z) const {
    if(markedBiomeAt(x,z)==Unmarked)return tintGrass(color,baseBiomeAt(x,z));
    return tintFace(color,BiomeTint::Grass,x,z,true);
}
QVector4D World::tintFace(QVector4D color,BiomeTint kind,int x,int z,bool averaged) const {
    if(kind==BiomeTint::None || !biomeMarkers)return color;
    const auto id=markedBiomeAt(x,z);
    if(id==Unmarked)return color;
    const BiomeColors palette=assets && id<assets->biomeColors.size()?assets->biomeColors[id]:BiomeColors{};
    int rgb=-1;
    switch(kind) {
    case BiomeTint::Grass:
        rgb=palette.grass;
        if(palette.swamp) {
            // Two low-frequency swatches with world-space continuity.
            const double field=std::sin(x*.021+std::cos(z*.019))+std::sin(z*.026-std::cos(x*.014));
            rgb=field<-.45?0x4c763c:0x6a7039;
        }
        if(rgb<0)return tintGrass(color,id);
        break;
    case BiomeTint::Foliage:rgb=palette.foliage;break;
    case BiomeTint::Spruce:rgb=0x619961;break;
    case BiomeTint::Birch:rgb=0x80a755;break;
    case BiomeTint::Lily:rgb=0x208030;break;
    case BiomeTint::Water:rgb=palette.water;break;
    case BiomeTint::Untinted:rgb=0xffffff;break;
    default:break;
    }
    if(rgb<0)return color;
    const QVector4D tint(qRed(rgb)/255.f,qGreen(rgb)/255.f,qBlue(rgb)/255.f,color.w());
    if(!averaged || kind==BiomeTint::Water)return tint;
    // Surface pages already include the neutral atlas multiplier.
    const auto base=QVector4D(.55f,.78f,.35f,1);
    return QVector4D(color.toVector3D()*tint.toVector3D()/base.toVector3D(),color.w());
}
QVector4D World::tintSurface(QVector4D color,Block block,int x,int z) const {
    if(block==Water)return tintFace(color,BiomeTint::Water,x,z,true);
    if(!biomeMarkers)return block==Grass?grassColor(color,x,z):color;
    const auto &model=*models[block];
    auto face=std::max_element(model.faces.begin(),model.faces.end(),[](const auto &a,const auto &b) {
        return a.normal.y()<b.normal.y();
    });
    if(face==model.faces.end())return color;
    if(block==Grass && (face->tint==BiomeTint::Grass || !assets))return grassColor(color,x,z);
    return tintFace(color,face->tint,x,z,true);
}
QVector4D World::waterVertex(QVector4D color,int x,int z) const {
    const auto id=markedBiomeAt(x,z);
    if(id==Unmarked || !assets || id>=assets->biomeColors.size() || assets->biomeColors[id].water<0)return color;
    auto result=tintFace(color,BiomeTint::Water,x,z);
    result.setX(-1.f-result.x());
    return result;
}
QVector4D World::tintGrass(QVector4D color,uint8_t id) {
    // Relative to the default atlas tint. Resource packs retain texture detail.
    static const QVector4D tint[]={{1,1,1,1},{.83f,.99f,.98f,1},{.85f,.92f,1.34f,1},
                                    {.91f,.98f,1.14f,1},{.83f,1.04f,1.18f,1},{.72f,.79f,.83f,1}};
    if (id < std::size(tint)) return color*tint[id];
    if (id==16 || id==35 || id==39) return color*QVector4D(.64f,1.12f,.81f,1);
    if (id==7 || id==23 || id==24) return color*QVector4D(1.13f,.93f,.88f,1);
    return color*tint[id==20?1:id==21 || id==12 || id==13?2:0];
}
int World::height(int x, int z) const {
    if (!contains(x, 0, z))
        return MinY - 1;
    const int c = column(x, z);
    if (!bedPreview.isEmpty()) {
        auto it=bedPreview.constFind(c);
        if (it!=bedPreview.cend()) return it->bed;
    }
    if (generated) {
        auto it = generated->heights.find(c);
        if (it != generated->heights.end())
            return it->second;
    }
    return heights[c];
}
bool World::rebuildCreation(QString &error, const CreationProgress &progress, bool reuseMaterials,
                            bool reuseScatter, QRect terrainDirty, const CreationState *previousLayers) {
    auto next = generateCreation(*this, error, progress, reuseMaterials, reuseScatter, terrainDirty, previousLayers);
    if (!next)
        return false;
    generated = std::move(next);
    return true;
}
uint64_t World::key(int x, int y, int z) const {
    return (uint64_t(y - MinY) * depth + (z - originZ)) * width + x - originX;
}
void World::decode(uint64_t k, int &x, int &y, int &z) const {
    x = int(k % width) + originX;
    k /= width;
    z = int(k % depth) + originZ;
    y = int(k / depth) + MinY;
}
Block World::baseBlock(int x, int y, int z) const {
    if (!contains(x, y, z))
        return Air;
    if (y == MinY)
        return imported ? imported->at(column(x,z),y) : Bedrock;
    if (generated) {
        if (const auto *cell = generated->cells.get(key(x, y, z)))
            return *cell;
        if (const auto *paint = generated->paintAt(x-originX,y,z-originZ)) return *paint;
    }
    if (const auto *cell = layerCells.get(key(x, y, z))) return *cell;
    const int h = height(x, z);
    return naturalBlock(x, y, z, h);
}
Block World::block(int x, int y, int z) const {
    if (!contains(x, y, z))
        return Air;
    if (y == MinY)
        return imported ? imported->at(column(x,z),y) : Bedrock;
    if (!bedPreview.isEmpty()) return blockAtHeight(x,y,z,height(x,z));
    const auto k = key(x, y, z);
    auto edit = overrides.find(k);
    if (edit != overrides.end() && generated && generated->caveAir.contains(k))
        return Air;
    if (edit != overrides.end() && (!generated || !terrainOverrideKeys.contains(k)))
        return edit->second;
    if (generated) {
        if (const auto *cell = generated->cells.get(k))
            return *cell;
        if (const auto *paint = generated->paintAt(x-originX,y,z-originZ)) return *paint;
    }
    if (edit != overrides.end()) return edit->second;
    if (const auto *cell = layerCells.get(k)) return *cell;
    return naturalBlock(x, y, z, height(x, z));
}
Block World::blockAtHeight(int x, int y, int z, int h) const {
    return blockAtHeight(x, y, z, h, generated.get());
}
Block World::blockAtHeight(int x, int y, int z, int h, const GeneratedCreation *layer) const {
    if (!contains(x, y, z))
        return Air;
    if (y == MinY)
        return imported ? imported->at(column(x,z),y) : Bedrock;
    if (!bedPreview.isEmpty() && layer==generated.get()) {
        const auto it=bedPreview.constFind(column(x,z));
        if (it!=bedPreview.cend()) {
            if (y==it->bed && it->block) return it->block;
            if (y>it->bed && y<=it->curtain) return it->fluidBlock?it->fluidBlock:Water;
            return terrainBlock(x,y,z,it->bed);
        }
    }
    auto k = key(x, y, z);
    auto edit = overrides.find(k);
    if (edit != overrides.end() && layer && layer->caveAir.contains(k))
        return Air;
    if (layer && (edit == overrides.end() || terrainOverrideKeys.contains(k))) {
        if (const auto *cell = layer->cells.get(k))
            return *cell;
        if (const auto *paint = layer->paintAt(x-originX,y,z-originZ)) return *paint;
    }
    if (edit != overrides.end()) return edit->second;
    if (const auto *cell = layerCells.get(k)) return *cell;
    return naturalBlock(x, y, z, h, layer);
}
Block World::terrainBlock(int x, int y, int z, int h) const {
    if (!contains(x, y, z))
        return Air;
    if (y == MinY)
        return imported ? imported->at(column(x,z),y) : Bedrock;
    auto edit = overrides.find(key(x, y, z));
    if (edit != overrides.end()) return edit->second;
    if (const auto *cell = layerCells.get(key(x, y, z))) return *cell;
    return naturalBlock(x, y, z, h);
}
Block World::naturalBlock(int x, int y, int z, int h) const {
    return naturalBlock(x,y,z,h,generated.get());
}
Block World::naturalBlock(int x,int y,int z,int h,const GeneratedCreation *layer) const {
    if (heights.partitions && !hasPartition(x,z)) return Air;
    // Sea fill is suppressed only on the occupied columns. Layer may be a
    // previous snapshot when comparing terrain changes.
    if(y>h && layer && layer->hasMolten && layer->channels->lavaBounds.contains(x,z)) {
        const auto &surface=layer->channels->surface;
        const auto found=surface.find(column(x,z));
        if(found!=surface.end() && found->second.fluidBlock)return Air;
    }
    // Overrides, channel water and explicit imported blocks have priority.
    const auto sea = [&] {
        return y<=seaLevel && !(layer && layer->excludedSea && layer->excludedSea->contains(x,z));
    };
    if (imported && heights.dense && contains(x,y,z)) {
        const int i=column(x,z);
        const int original=(*heights.dense)[i];
        const int sourceY=y-h+original;
        const auto b=imported->at(i,sourceY);
        if (h!=original && y<=h && sourceY<MinY) return Stone;
        if (b==Water && y>h && imported->columns[i].top==seaLevel)
            return y<=seaLevel ? Water : Air;
        if (b==Air && y>h && y<=seaLevel && h!=original &&
            imported->columns[i].top==seaLevel && imported->at(i,seaLevel)==Water && sea()) return Water;
        return b;
    }
    if (y > h)
        return sea() ? Water : Air;
    if (theme.enabled)
        return theme.block(x, y, z, h, seaLevel);
    if (y == h)
        return h <= seaLevel + 1 ? Sand : Grass;
    return y >= h - 3 ? (h <= seaLevel + 1 ? Sand : Dirt) : Stone;
}
void World::setBlock(int x, int y, int z, Block b) {
    if (!contains(x, y, z) || y == MinY || b >= palette.size())
        return;
    const auto k = key(x, y, z);
    terrainOverrideKeys.erase(k);
    if (b == baseBlock(x, y, z))
        overrides.erase(k);
    else
        overrides[k] = b;
}
static bool boxIntersect(QVector3D o, QVector3D d, QVector3D lo, QVector3D hi, float &t, QVector3D &normal) {
    float nearT = -1e30f, farT = 1e30f;
    QVector3D n;
    for (int a = 0; a < 3; ++a) {
        if (std::abs(d[a]) < 1e-8f) {
            if (o[a] < lo[a] || o[a] > hi[a])
                return false;
            continue;
        }
        float aT = (lo[a] - o[a]) / d[a], bT = (hi[a] - o[a]) / d[a];
        float sign = -1;
        if (aT > bT) {
            std::swap(aT, bT);
            sign = 1;
        }
        if (aT > nearT) {
            nearT = aT;
            n = {};
            n[a] = sign;
        }
        farT = std::min(farT, bT);
        if (nearT > farT)
            return false;
    }
    if (farT < 0)
        return false;
    t = std::max(0.0f, nearT);
    normal = n;
    return true;
}
Hit World::raycast(QVector3D o, QVector3D d, float maxDistance, bool terrainOnly, bool generatedOnly,
                   std::span<const int16_t> terrainCeilings) const {
    if (d.lengthSquared() < 1e-12f || !std::isfinite(d.lengthSquared()) ||
        !std::isfinite(o.lengthSquared()) || !std::isfinite(maxDistance) || maxDistance < 0)
        return {};
    d.normalize();
    const QVector3D modelRayOrigin = o;
    const float modelMaxDistance = maxDistance;
    float start = 0;
    QVector3D norm;
    if (!boxIntersect(o, d, {float(originX), float(MinY), float(originZ)},
                      {float(originX + width), float(MaxY), float(originZ + depth)}, start, norm) ||
        start > maxDistance)
        return {};
    // Rebase at the world AABB so an overview camera tens of thousands of
    // blocks away does not accumulate that distance in every voxel DDA step.
    o += d * start;
    maxDistance -= start;
    QVector3D p = o + d * .002f;
    int c[3] = {int(std::floor(p.x())), int(std::floor(p.y())), int(std::floor(p.z()))};
    c[0] = std::clamp(c[0], originX, originX + width - 1);
    c[1] = std::clamp(c[1], MinY, MaxY - 1);
    c[2] = std::clamp(c[2], originZ, originZ + depth - 1);
    int step[3];
    float next[3], delta[3];
    for (int a = 0; a < 3; ++a) {
        step[a] = d[a] >= 0 ? 1 : -1;
        delta[a] = std::abs(d[a]) < 1e-8 ? 1e30f : std::abs(1 / d[a]);
        next[a] = std::abs(d[a]) < 1e-8 ? 1e30f : ((c[a] + (step[a] > 0 ? 1 : 0)) - o[a]) / d[a];
    }
    // A full-resolution terrain range is an upper bound, not a proxy hit.
    // Above it only the bed height is irrelevant. The ordinary voxel walk still
    // visits water, authored blocks and generated structures. Imported maps
    // and active previews always take the original path.
    const bool bounded = !terrainOnly && !generatedOnly && !imported && bedPreview.isEmpty() &&
                         terrainCeilings.size() == size_t(chunksX()) * chunksZ();
    int lastX = originX - 1, lastZ = originZ - 1, columnHeight = MinY;
    for (int i = 0; i < width + depth + (MaxY - MinY) + 3 &&
         c[0] >= originX && c[0] < originX + width && c[1] >= MinY && c[1] < MaxY &&
         c[2] >= originZ && c[2] < originZ + depth; ++i) {
        // Instance blending and sculpt layers are evaluated once per crossed
        // column, not once per Y cell. Explicit air and model faces remain exact.
        if (c[0] != lastX || c[2] != lastZ) {
            // Far tiles use the last row and column as vertex endpoints.
            // They are not covered by their interior min/max ranges.
            columnHeight = MaxY;
            if (bounded && c[0] < originX + width - 1 && c[2] < originZ + depth - 1) {
                const int page = (c[2] - originZ) / 16 * chunksX() + (c[0] - originX) / 16;
                columnHeight = terrainCeilings[page] - 1;
            }
            // Leave lastX/lastZ unchanged while above the bed so descending
            // through the bound in the same column triggers an exact sample.
            if (!bounded || c[1] <= columnHeight) {
                lastX = c[0];
                lastZ = c[2];
                columnHeight = generatedOnly ? MinY : terrainOnly ? brushHeight(c[0], c[2]) : height(c[0], c[2]);
            }
        }
        const auto sample = [&](int x, int y, int z) -> Block {
            if (!contains(x,y,z) || !heights.visibleAt(x,z)) return Air;
            if (!generatedOnly)
                return terrainOnly ? brushBlock(x,y,z,columnHeight) : blockAtHeight(x,y,z,columnHeight);
            if (!generated) return Air;
            const auto *cell = generated->cells.get(key(x,y,z));
            if (!cell) cell = generated->paintAt(x-originX,y,z-originZ);
            return cell ? *cell : Air;
        };
        const Block b = sample(c[0],c[1],c[2]);
        float closest = modelMaxDistance + 1;
        QVector3D normal;
        if (b != Air && b < models.size() && (!terrainOnly || !isWaterBlock(*this, b))) {
            const float cellHeight = liquidCellHeight(*this, b, c[0], c[1], c[2], sample);
            for (const auto &face : models[b]->faces) {
                const QVector3D cell{float(c[0]), float(c[1]), float(c[2])};
                for (int triangle = 0; triangle < 2; ++triangle) {
                    auto a = cell + face.points[0], edge1 = face.points[triangle + 1] - face.points[0],
                         edge2 = face.points[triangle + 2] - face.points[0];
                    a.setY(cell.y() + face.points[0].y() * cellHeight);
                    edge1.setY(edge1.y() * cellHeight);
                    edge2.setY(edge2.y() * cellHeight);
                    auto h = QVector3D::crossProduct(d, edge2);
                    float det = QVector3D::dotProduct(edge1, h);
                    if (std::abs(det) < 1e-8f)
                        continue;
                    float inv = 1 / det;
                    // JSON elements may protrude beyond the world AABB. Keep
                    // the original model ray even though DDA uses a local origin.
                    auto s = modelRayOrigin - a;
                    float u = inv * QVector3D::dotProduct(s, h);
                    if (u < 0 || u > 1)
                        continue;
                    auto q = QVector3D::crossProduct(s, edge1);
                    float v = inv * QVector3D::dotProduct(d, q);
                    if (v < 0 || u + v > 1)
                        continue;
                    float t = inv * QVector3D::dotProduct(edge2, q);
                    if (t >= 0 && t < closest) {
                        closest = t;
                        normal = face.doubleSided && QVector3D::dotProduct(d, face.normal) > 0
                                     ? -face.normal : face.normal;
                    }
                }
            }
        }
        if (closest <= modelMaxDistance)
            return {true, c[0], c[1], c[2], modelRayOrigin + d * closest, normal, b};
        int a = next[0] < next[1] ? (next[0] < next[2] ? 0 : 2) : (next[1] < next[2] ? 1 : 2);
        if (next[a] > maxDistance)
            break;
        c[a] += step[a];
        next[a] += delta[a];
    }
    return {};
}
void World::apply(const Command &cmd, bool forward) {
    const bool changesTerrain = cmd.editsAfter || cmd.terrainAfter || cmd.layersAfter || cmd.deltaAfter || !cmd.heights.empty();
    const auto previousHeights = heights;
    const auto previousCreation = cmd.creationAfter ? std::make_shared<CreationState>(creation) : nullptr;
    try {
    if (cmd.editsAfter)
        setTerrainEdits(cmd.terrainEditTarget, forward ? cmd.editsAfter : cmd.editsBefore);
    if (cmd.deltaBefore && cmd.deltaAfter) {
        const int index = heights.layerIndex(cmd.heightLayer);
        if (index >= 0)
            heights.layers[index].deltas = forward ? cmd.deltaAfter : cmd.deltaBefore;
    }
    if (cmd.seaBefore && cmd.seaAfter)
        seaLevel = *(forward ? cmd.seaAfter : cmd.seaBefore);
    if (cmd.environmentBefore && cmd.environmentAfter)
        environment = *(forward ? cmd.environmentAfter : cmd.environmentBefore);
    if (cmd.themeBefore && cmd.themeAfter)
        theme = *(forward ? cmd.themeAfter : cmd.themeBefore);
    if (cmd.terrainBefore && cmd.terrainAfter)
        heights.instances = *(forward ? cmd.terrainAfter : cmd.terrainBefore);
    if (cmd.layersBefore && cmd.layersAfter) {
        heights.layers = *(forward ? cmd.layersAfter : cmd.layersBefore);
        if (heights.layerIndex(heights.activeLayer) < 0)
            heights.activeLayer = heights.layers.front().id;
    }
    if (heights.activeTarget != "terrain-foundation" && heights.layerIndex(heights.activeTarget) < 0 &&
        std::none_of(heights.instances.begin(), heights.instances.end(), [&](const auto &i) {
            return !i.libraryOnly && i.id == heights.activeTarget;
        })) heights.activeTarget = "terrain-foundation";
    if (cmd.creationBefore && cmd.creationAfter)
        creation = *(forward ? cmd.creationAfter : cmd.creationBefore);
    for (auto c : cmd.heights)
        heights.restoreDelta(cmd.heightLayer.isEmpty() ? heights.activeLayer : cmd.heightLayer, c.index,
                             forward ? c.after : c.before);
    for (auto c : cmd.cells) {
        const int v = forward ? c.after : c.before;
        if (v < 0)
            overrides.erase(c.key);
        else
            overrides[c.key] = Block(v);
        if (forward ? c.terrainAfter : c.terrainBefore)
            terrainOverrideKeys.insert(c.key);
        else
            terrainOverrideKeys.erase(c.key);
    }
    if (changesTerrain) {
        QRect dirty = cmd.heightArea;
        if (!cmd.terrainAfter && !cmd.layersAfter)
            for (const auto &h : cmd.heights) {
                const QRect point(originX + h.index % width, originZ + h.index / width, 1, 1);
                dirty = dirty.isEmpty() ? point : dirty.united(point);
            }
        refreshTerrainCells(cmd.terrainAfter || cmd.layersAfter ? QRect{} : dirty);
    }
    } catch (...) {
        heights = previousHeights;
        if (previousCreation) creation = *previousCreation;
        for (const auto &c : cmd.cells) {
            const int v = forward ? c.before : c.after;
            if (v < 0) overrides.erase(c.key); else overrides[c.key] = Block(v);
            if (forward ? c.terrainBefore : c.terrainAfter) terrainOverrideKeys.insert(c.key); else terrainOverrideKeys.erase(c.key);
        }
        throw;
    }
}
void Stroke::changeCell(int x, int y, int z, Block b, int h) {
    if (!world.contains(x, y, z) || !world.heights.visibleAt(x,z) || y == World::MinY)
        return;
    if (h == -9999) h = world.heights[world.column(x, z)];
    if (world.terrainBlock(x, y, z, h) == b)
        return;
    const auto k = world.key(x, y, z);
    // Explicit edits of the structure (e.g. MCP) remain above both layers.
    if (world.generated && world.generated->cells.contains(k) && world.explicitOverride(k))
        return;
    if (recordDeltas && !beforeCells.contains(k)) {
        auto it = world.overrides.find(k);
        beforeCells[k] = {it == world.overrides.end() ? -1 : int(it->second),
                          world.terrainOverrideKeys.contains(k)};
    }
    if (world.naturalBlock(x, y, z, h) == b) {
        world.overrides.erase(k);
        world.terrainOverrideKeys.erase(k);
    } else {
        world.overrides[k] = b;
        world.terrainOverrideKeys.insert(k);
    }
    ++changes;
}
void Stroke::changeHeight(int i, int h, int previous) {
    h = std::clamp(h, World::MinY + 1, World::MaxY - 2);
    if (h == previous)
        return;
    if (recordDeltas)
        beforeHeights.try_emplace(i, world.heights.delta(i));
    // An interior, unclipped height on the sole local sculpt layer has
    // already evaluated its source. Reuse it even for procedural instances.
    if (!recordDeltas && previous > World::MinY + 1 && previous < World::MaxY - 2 &&
        world.heights.layers.size() == 1 && world.heights.layers.front().enabled &&
        world.heights.soloTarget.isEmpty())
        world.heights.restoreDelta(layer, i, world.heights.delta(i) + h - previous);
    else
        world.heights.set(i, h);
    ++changes;
}
void Stroke::reshapeSurface(int x, int z, int target, const BrushOptions &o) {
    target = std::clamp(target, World::MinY + 1, World::MaxY - 2);
    const int oldHeight = world.heights[world.column(x, z)];
    // Snapshot the authoritative column before changing the height-derived base.
    // Air overrides are meaningful: retain them below the new cap, never erase a cave.
    std::array<Block, World::MaxY - World::MinY> original;
    std::array<bool, World::MaxY - World::MinY> pinned;
    int upper = std::max(oldHeight, target);
    if (const auto found = m_columnUpper.find(world.column(x, z)); found != m_columnUpper.end())
        upper = std::max(upper, found->second);
    // Below both soil bands, natural material remains stone and existing edits
    // remain pinned. Only an explicit fill-holes request can touch deeper air.
    int lower = std::min(oldHeight, target) - (world.theme.enabled ? 31 : 3);
    if (o.fillHoles) lower = std::min(lower, target - std::clamp(o.fillDepth, 1, 383));
    lower = std::max(World::MinY + 1, lower);
    for (int y = lower; y <= upper; ++y) {
        const auto b = world.terrainBlock(x, y, z, oldHeight);
        original[y - World::MinY] = b;
        pinned[y - World::MinY] = world.overrides.contains(world.key(x, y, z));
        if (!world.isAir(b) && b != Water)
            upper = std::max(upper, y);
    }
    Block cap = original[oldHeight - World::MinY];
    if (world.isAir(cap) || cap == Water || !world.models[cap]->full)
        cap = target <= world.seaLevel + 1 ? Sand : Grass;
    if (!pinned[oldHeight - World::MinY])
        cap = world.naturalBlock(x, target, z, target);
    changeHeight(world.column(x, z), target, oldHeight);
    const int currentHeight = world.heights[world.column(x, z)];
    for (int y = lower; y <= upper; ++y) {
        if (y == target)
            changeCell(x, y, z, cap, currentHeight);
        else if (y < target) {
            const auto b = original[y - World::MinY];
            // Natural soil follows the new height, including newly raised ground.
            // Only explicitly edited material/air is preserved below the cap.
            if (!pinned[y - World::MinY])
                continue;
            changeCell(x, y, z,
                       o.fillHoles && target - y <= std::clamp(o.fillDepth, 1, 383) && world.isAir(b) ? Stone
                                                                                                      : b, currentHeight);
        } else {
            // Lowering a heightfield exposes the natural column. Persisting Air
            // in water would carve a dry shaft and pin a full-detail mesh.
            // Keep explicit air (including cavities) and imported block edits.
            const auto old = original[y - World::MinY];
            if (!world.imported && !pinned[y - World::MinY]) continue;
            const auto cleared = !world.imported && world.naturalBlock(x,y,z,currentHeight)==Water
                               ? Water : Air;
            changeCell(x, y, z, world.isAir(old) ? old : cleared, currentHeight);
        }
    }
}
bool Stroke::stamp(const Hit &hit, int tool, int radius, int strength, Block mat, bool reverse,
                   const BrushOptions &o) {
    if (!hit.valid || tool < 0 || tool > 5 ||
        !bed && (tool == 0 || tool == 1 || tool == 5) &&
            !world.heights.layers.at(world.heights.layerIndex(layer)).enabled)
        return false;
    const auto serial = changes;
    if (flattenHeight == -9999)
        flattenHeight = hit.y;
    radius = std::clamp(radius, 1, 16);
    strength = std::clamp(strength, 1, 4);
    ++stampIndex;
    // Snapshot only the kernel below, before writing any heights. Copying the
    // entire HeightField here would artificially share its delta table, forcing
    // every stamp to detach all touched pages even with no background readers.
    const auto &heights = world.heights;
    const int halo = tool >= 2 && tool <= 4 ? 2 : (tool == 5 || o.filterEnabled ? 1 : 0);
    const int cacheRadius = radius + halo;
    const int cacheX = hit.x - cacheRadius, cacheZ = hit.z - cacheRadius, cacheSide = cacheRadius * 2 + 1;
    m_columnUpper.clear();
    if (!bed && (tool == 1 || tool == 5))
        for (int cz = std::max(0, floorDiv(cacheZ - world.originZ, 16));
             cz <= std::min(world.chunksZ() - 1, floorDiv(cacheZ + cacheSide - 1 - world.originZ, 16)); ++cz)
            for (int cx = std::max(0, floorDiv(cacheX - world.originX, 16));
                 cx <= std::min(world.chunksX() - 1, floorDiv(cacheX + cacheSide - 1 - world.originX, 16)); ++cx)
                if (const auto *page = world.overrides.page(cz * world.chunksX() + cx))
                    for (const auto &[key, block] : *page) {
                        if (world.isAir(block) || block == Water) continue;
                        int x, y, z; world.decode(key, x, y, z);
                        const int column = world.column(x, z);
                        auto [at, added] = m_columnUpper.try_emplace(column, y);
                        if (!added) at->second = std::max(at->second, y);
                    }
    std::array<int, 37 * 37> cachedHeights; // Radius <= 16 plus two cells per edge.
    for (int z = 0; z < cacheSide; ++z)
        for (int x = 0; x < cacheSide; ++x)
        {
            const int i=std::clamp(cacheX+x,world.originX,world.originX+world.width-1);
            const int j=std::clamp(cacheZ+z,world.originZ,world.originZ+world.depth-1);
            cachedHeights[size_t(z)*cacheSide+x]=bed ? world.brushHeight(i,j) : int(heights[world.column(i,j)]);
        }
    auto height = [&](int x, int z) {
        if (x >= cacheX && z >= cacheZ && x < cacheX + cacheSide && z < cacheZ + cacheSide)
            return cachedHeights[size_t(z - cacheZ) * cacheSide + x - cacheX];
        x = std::clamp(x, world.originX, world.originX + world.width - 1);
        z = std::clamp(z, world.originZ, world.originZ + world.depth - 1);
        return int(heights[world.column(x, z)]);
    };
    auto allows = [&](int x, int y, int z) {
        if (!world.contains(x, y, z))
            return false;
        if (o.targetFilter && !o.targetFilter(x, y, z)) return false;
        if (o.selectionEnabled &&
            (x < o.selectionMinX || x > o.selectionMaxX || z < o.selectionMinZ || z > o.selectionMaxZ))
            return false;
        if (!o.filterEnabled)
            return true;
        if (y < o.minHeight || y > o.maxHeight)
            return false;
        const float dx = (height(x + 1, z) - height(x - 1, z)) * .5f,
                    dz = (height(x, z + 1) - height(x, z - 1)) * .5f;
        const float slope = std::atan(std::hypot(dx, dz)) * 180.f / 3.14159265f;
        if (slope < o.minSlope || slope > o.maxSlope)
            return false;
        const bool match = world.palette[bed ? world.brushBlock(x,y,z,height(x,z)) :
                                             world.terrainBlock(x, y, z, height(x, z))].name == o.filterBlock;
        return o.materialFilter == 0 || (o.materialFilter == 1 ? match : !match);
    };
    auto updateBed=[&](int index,int y,bool paint=false) {
        const auto *current=world.channel(index);
        if (!current) return;
        auto next=*current;
        next.bed=current->brushedHeight(std::clamp(y,World::MinY+1,World::MaxY-1));
        if (paint) {
            if (mat>=world.palette.size() || world.isAir(mat) || mat==Water || current->block==mat ||
                world.palette[mat].name=="minecraft:water" || world.palette[mat].name=="minecraft:lava") return;
            next.block=mat;
            next.material=world.palette[mat].label();
            next.painted=true;
        } else if (next.bed==current->bed) return;
        // Keep dry depressions dry until an open path reaches them.
        next.curtain=next.bed;
        if (current->curtain>current->bed && next.bed<current->level)
            next.curtain=current->curtain;
        else if (next.bed<next.level) {
            const int x=world.originX+index%world.width, z=world.originZ+index/world.width;
            for (const QPoint offset : {QPoint(1,0),QPoint(-1,0),QPoint(0,1),QPoint(0,-1)}) {
                const int i=x+offset.x(),j=z+offset.y();
                if (!world.contains(i,0,j)) continue;
                const auto *adjacent=world.channel(world.column(i,j));
                if (adjacent && adjacent->owner==next.owner && adjacent->bed<adjacent->curtain &&
                    (next.curtain==next.bed || adjacent->level<next.curtain))
                    next.curtain=adjacent->level;
            }
            next.curtain=std::max(next.bed,next.curtain);
            if (next.curtain>next.bed) next.level=next.curtain;
        }
        world.bedPreview.insert(index,next);
        ++changes;
    };
    if (tool <= 1 || tool == 5) {
        for (int z = hit.z - radius; z <= hit.z + radius; ++z)
            for (int x = hit.x - radius; x <= hit.x + radius; ++x) {
                if (!world.visiblePartition(x, z))
                    continue;
                const float distance = o.shape == 1
                                           ? float(std::max(std::abs(x - hit.x), std::abs(z - hit.z)))
                                           : std::hypot(float(x - hit.x), float(z - hit.z));
                if (distance > radius)
                    continue;
                const int i = world.column(x, z), h = height(x, z);
                if (!allows(x, h, z))
                    continue;
                const double inner = radius * (1.0 - std::clamp(o.decay, 0.0, 1.0));
                double weight =
                    distance <= inner || o.decay <= 0
                        ? 1.0
                        : std::clamp((radius - distance) / std::max(.001, radius - inner), 0.0, 1.0);
                if (o.falloff == 1)
                    weight = 1;
                if (o.falloff == 2)
                    weight = weight * weight * (3 - 2 * weight);
                if (weight <= 0)
                    continue;
                double &accumulated = m_accumulated[i];
                accumulated += strength * weight;
                const int amount = int(std::floor(accumulated + 1e-9));
                accumulated -= amount;
                if (tool == 0) {
                    const int next=h+(reverse?-amount:amount);
                    if (bed) updateBed(i,next);
                    else changeHeight(i,next,h);
                }
                else {
                    int target = flattenHeight;
                    if (tool == 5) {
                        int sum = 0, samples = 0;
                        const auto *center=bed ? world.channel(i) : nullptr;
                        for (int dz = -1; dz <= 1; ++dz)
                            for (int dx = -1; dx <= 1; ++dx) {
                                if (center && world.contains(x+dx,0,z+dz)) {
                                    const auto *other=world.channel(world.column(x+dx,z+dz));
                                    if (other && std::abs(center->level-other->level)>1) continue;
                                }
                                sum += height(x + dx, z + dz);
                                ++samples;
                            }
                        target = int(std::lround(double(sum) / samples));
                    }
                    if (tool == 1 &&
                        ((o.flattenMode == 1 && target < h) || (o.flattenMode == 2 && target > h)))
                        continue;
                    auto options = o;
                    if (tool == 5)
                        options.fillHoles = false;
                    const int next=h+std::clamp(target-h,-amount,amount);
                    if (bed) updateBed(i,next);
                    else reshapeSurface(x,z,next,options);
                }
            }
    } else {
        const bool add = (tool == 3) ^ reverse;
        QVector3D center(hit.x + .5f, hit.y + .5f, hit.z + .5f);
        if (tool != 4 && add)
            center += hit.normal;
        const int cx = int(std::floor(center.x())), cy = int(std::floor(center.y())),
                  cz = int(std::floor(center.z()));
        for (int z = cz - radius; z <= cz + radius; ++z)
            for (int y = cy - radius; y <= cy + radius; ++y)
                for (int x = cx - radius; x <= cx + radius; ++x) {
                    if (o.shape != 1 &&
                        (QVector3D(x + .5f, y + .5f, z + .5f) - center).length() > radius + .05f)
                        continue;
                    // A bed only has one paintable surface per column. Preserve
                    // traversal order because adjacent channels share curtains.
                    if (bed && (tool != 4 || y != height(x, z)))
                        continue;
                    // Stable density per stamp for paint/volume tools; full
                    // strength preserves the previous solid stamp behavior.
                    if (strength < 4 && !(x == cx && y == cy && z == cz)) {
                        uint32_t hash = uint32_t(x) * 73856093u ^ uint32_t(y) * 19349663u ^
                                        uint32_t(z) * 83492791u ^ stampIndex * 2654435761u;
                        hash ^= hash >> 16;
                        hash *= 0x7feb352du;
                        hash ^= hash >> 15;
                        if (int(hash & 3) >= strength)
                            continue;
                    }
                    // Project into scene coordinates only for samples that can land.
                    if (!allows(x, y, z))
                        continue;
                    const int h = height(x, z);
                    if (bed) {
                        updateBed(world.column(x, z), y, true);
                    } else if (tool == 4) {
                        if (!world.isAir(world.terrainBlock(x, y, z, h)))
                            changeCell(x, y, z, mat, h);
                    } else
                        changeCell(x, y, z, add ? mat : Air, h);
                }
    }
    return changes != serial;
}
Command Stroke::finish(const QString &label) {
    Command c;
    c.label = label;
    c.heightLayer = layer;
    for (auto [i, b] : beforeHeights)
        if (b != world.heights.delta(i))
            c.heights.push_back({i, b, world.heights.delta(i)});
    for (auto [k, b] : beforeCells) {
        auto it = world.overrides.find(k);
        int a = it == world.overrides.end() ? -1 : int(it->second);
        const bool terrain = world.terrainOverrideKeys.contains(k);
        if (a != b.first || b.second != terrain)
            c.cells.push_back({k, b.first, a, b.second, terrain});
    }
    return c;
}
} // namespace wb
