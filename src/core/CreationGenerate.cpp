#include "TerrainWater.h"
#include "StructureModel.h"
#include "GpuPerlin.h"
#include "MemoryBudget.h"
#include "NbtPayload.h"
#include "World.h"
#include "SceneSurface.h"
#include "MappingScan.h"
#include "SurfaceElevation.h"
#include "BlockPalette.h"
#include "TerrainColor.h"
#include <chrono>
#include "WorldCreation.h"
#include <map>
#include <QHash>
#include <QSet>
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <future>
#include <thread>
namespace wb {
static double mappingDistance(const BlockTone &target,const BlockTone &sample,bool rgb,bool resource,bool terrain) {
    if(resource)return MaterialTone::cost(target,sample);
    const double distance=target.distance(sample,terrain && !rgb);
    // Exact channel ties are important for ordered RGB palettes.
    return rgb?std::round(distance*65025.)/65025.:distance;
}
double mappingColorDistance(QRgb target,QRgb sample,int metric) {
    const bool rgb=metric==1;
    return mappingDistance(BlockTone::match(target,rgb),BlockTone::match(sample,rgb),rgb,metric==2,false);
}
// Water is generated before roads, paint, scatter and manual structure stamps.
// Retain only that input-independent stage. Later writes detach individual pages.
struct WaterLayerCache {
    HeightField terrain;
    QRect bounds;
    int seaLevel,seed;
    std::vector<WaterNode> nodes;
    std::vector<WaterEdge> edges;
    std::vector<RiverProfile> profiles;
    QMap<QPair<int,int>,BedEdit> edits;
    std::vector<PcgGraph> graphs;
    std::weak_ptr<const AssetLibrary> assets;
    QStringList resourcePaths;
    QString resourceVersion;
    std::vector<BlockState> palette;
    VoxelPages<uint32_t> cells;
    VoxelPages<uint8_t> geometry;
    std::vector<std::pair<int,int>> heights;
    std::set<int> airPages;
    WaterLayerCache(const World &w,const GeneratedCreation &out,const std::set<int> &pages)
        : terrain(w.heights), bounds(w.originX,w.originZ,w.width,w.depth), seaLevel(w.seaLevel), seed(w.seed),
          nodes(w.creation.waterNodes), edges(w.creation.waterEdges), profiles(w.creation.riverProfiles),
          edits(w.creation.bedEdits), graphs(w.creation.graphs), assets(w.assets),
          resourcePaths(w.resourcePaths), resourceVersion(w.resourceVersion), palette(w.palette),
          cells(out.cells), geometry(out.geometryCells), heights(out.heights.begin(),out.heights.end()),
          airPages(pages) {}
    bool matches(const World &w) const {
        const auto &s=w.creation;
        if (bounds!=QRect(w.originX,w.originZ,w.width,w.depth) || seaLevel!=w.seaLevel || seed!=w.seed ||
            assets.owner_before(w.assets) || w.assets.owner_before(assets) ||
            w.resourcePaths!=resourcePaths || w.resourceVersion!=resourceVersion ||
            palette.size()>w.palette.size() || !std::equal(palette.begin(),palette.end(),w.palette.begin()) ||
            nodes!=s.waterNodes || edges!=s.waterEdges || profiles!=s.riverProfiles || edits!=s.bedEdits ||
            graphs!=s.graphs) return false;
        // Reject changed rasters and edits by identity. HeightField::operator==
        // may scan every column to establish semantic equality after a change.
        const auto &a=terrain,&b=w.heights;
        if (a.width!=b.width || a.depth!=b.depth || a.originX!=b.originX || a.originZ!=b.originZ ||
            a.seed!=b.seed || a.generator!=b.generator || a.baseHeight!=b.baseHeight ||
            a.variation!=b.variation || a.flat!=b.flat || a.dense!=b.dense || a.foundation!=b.foundation ||
            a.soloTarget!=b.soloTarget || a.layers.size()!=b.layers.size() || a.instances.size()!=b.instances.size())
            return false;
        for (size_t i=0;i<a.layers.size();++i) {
            const auto &x=a.layers[i],&y=b.layers[i];
            if (x.id!=y.id || x.enabled!=y.enabled || x.deltas!=y.deltas) return false;
        }
        for (size_t i=0;i<a.instances.size();++i) {
            const auto &x=a.instances[i],&y=b.instances[i];
            if (x.rasters()!=y.rasters() || x.edits!=y.edits || x.previewField!=y.previewField || x!=y) return false;
        }
        return true;
    }
    static bool fits(const GeneratedCreation &out) {
        // Include a conservative allowance for later writes detaching every page.
        const uint64_t bytes=out.heights.size()*8ull + out.cells.size()*144ull +
                             out.cells.pages().size()*512ull;
        const auto budget=terrainMemoryBudget(physicalMemoryBytes(),5);
        return bytes<=std::min<uint64_t>(budget/2,320ull<<20);
    }
};
namespace {
bool air(const QString &s) {
    return s == "minecraft:air" || s == "minecraft:cave_air" || s == "minecraft:void_air";
}
double random01(int x, int z, uint32_t seed) {
    uint64_t n =
        uint64_t(int64_t(x)) * 0x9e3779b185ebca87ull ^ uint64_t(int64_t(z)) * 0xc2b2ae3d27d4eb4full ^ seed;
    n ^= n >> 30;
    n *= 0xbf58476d1ce4e5b9ull;
    n ^= n >> 27;
    n *= 0x94d049bb133111ebull;
    n ^= n >> 31;
    return (n >> 11) * 0x1.0p-53;
}
// Use world coordinates for both the smooth density field and the grid.
// Changing the extent of a volume must not move any of its retained points.
double patchField(double x,double z,double size,uint32_t seed) {
    double u=x/std::max(1.,size),v=z/std::max(1.,size);
    int i=int(std::floor(u)),j=int(std::floor(v));
    auto fade=[](double f){return f*f*(3-2*f);};
    double t=fade(u-i);
    auto row=[&](int r){return std::lerp(random01(i,r,seed),random01(i+1,r,seed),t);};
    return std::lerp(row(j),row(j+1),fade(v-j));
}
// Map a continuous patch field to an approximately uniform probability.
// Interpolation narrows its distribution between lattice points. Compensate
// for that variance so changing the scale does not erase rare accents.
double patchProbability(double x,double z,double size,uint32_t seed) {
    if(size<=1.)return random01(int(x),int(z),seed);
    auto variance=[](double u) {
        u-=std::floor(u);
        const double t=u*u*(3.-2.*u);
        return 1.-2.*t*(1.-t);
    };
    const double var=variance(x/size)*variance(z/size);
    const double v=(patchField(x,z,size,seed)-.5)/std::sqrt(var);
    return std::lerp(.5+.5*std::tanh(2.8*v),std::clamp(.5+v,0.,1.),var);
}

// This field operates only within an already selected swatch. Bend a
// rotated grid in world space to avoid regular, axis-aligned mineral bands.
// Zero preserves the old draw, including its exact seed and weight order.
double mixtureDraw(int x,int z,int size,uint32_t seed) {
    if(size<=1)return random01(x,z,seed);
    const double u=.8*x+.6*z, v=.8*z-.6*x;
    const double scale=size*.72;
    const double du=scale*(patchField(u,v,scale,seed+1)-.5);
    const double dv=scale*(patchField(u,v,scale,seed+2)-.5);
    return patchProbability(u+du,v+dv,size,seed);
}

// These are soft preferences within the user's allowed set. A rock shoulder
// can bridge exposed bedrock and a meadow without extending either across
// the whole slope. Only the explicitly selected terrain rules use this path.
struct SurfaceHabitat {
    double cliff=0, meadow=0, debris=0, soil=0, bank=0, edge=0;
    SurfaceHabitat()=default;
    SurfaceHabitat(const PcgSample &s,int rule,double slope,bool shore,double variation) {
        const auto &c=s.channels;
        auto sat=[](double v){return std::clamp(v,0.,1.);};
        const double erosion=std::max(c[12],c[1]);
        cliff=sat((slope-18.+variation*6.)/28.);
        debris=sat(std::max({c[10],c[14],.45*c[3]})+.25*erosion);
        bank=sat(std::max({c[4],.6*c[0],.6*s.sceneMoisture,shore?.85:0.}))*(1.-cliff);
        soil=sat(std::max(c[13],c[2])+.15*bank)*(1.-cliff);
        meadow=sat(.6+.4*c[9]-debris*.4-soil*.35-erosion*.35+.3*variation)*(1.-cliff);
        edge=sat(4.*cliff*(1.-cliff)+.28*bank+.23*meadow+.42*variation);
        if(rule==8)meadow=std::max(meadow,.85*(1.-cliff));
        if(rule==9)edge=std::max(edge,.8);
        if(rule==10)cliff=std::max(cliff,.8);
        if(rule==11)debris=std::max(debris,.85);
        if(rule==12)soil=std::max(soil,.85);
        if(rule==13)bank=std::max(bank,.85);
    }
    double cost(Habitat h) const {
        switch(h) {
        case Habitat::Grass:return .022*cliff+.006*debris+.004*soil+.002*(1.-meadow);
        case Habitat::Transition:return .006*(1.-edge)+.004*cliff+.002*debris;
        case Habitat::Soil:return .0035*(1.-soil)+.013*cliff;
        case Habitat::Rock:return .007*meadow+.001*(1.-cliff);
        case Habitat::Gravel:return .004*(1.-std::max(debris,soil))+.004*meadow;
        case Habitat::Mud:return .012*(1.-bank)+.008*cliff;
        default:return 0.;
        }
    }
};

QPoint scatterLocation(int gx,int gz,int step,double jitter,uint32_t seed) {
    auto offset=[&](uint32_t salt) {
        const double r=random01(gx,gz,seed+salt);
        // Preserve the original integer rounding even for odd cell sizes.
        if(jitter==.5)return step/4+int(r*step*.5);
        return std::clamp(int(step*(.5+(r-.5)*jitter)),0,step-1);
    };
    return {gx*step+offset(5),gz*step+offset(7)};
}
double selectorValue(double x) {
    return std::clamp(x,0.,std::nextafter(1.,0.));
}
int surfaceDepth(const PcgInstruction &output,const std::vector<double> &values,int depth) {
    return output.b<0?depth:std::max(1,qRound(std::clamp(values[output.b],0.,1.)*depth));
}
double surfaceSelector(const PcgInstruction &output,const std::vector<double> &values,
                       int x,int z,uint32_t seed,double patchSize) {
    if(output.t>=0)return selectorValue(values[output.t]);
    return patchSize>0?patchField(x,z,patchSize,seed+3):random01(x,z,seed+3);
}
} // namespace
BlockState transformStructureState(BlockState state, int turn, bool mx, bool mz) {
    auto dir = [&](QString s) {
        int x = s == "east" ? 1 : s == "west" ? -1 : 0, z = s == "south" ? 1 : s == "north" ? -1 : 0;
        if (x == 0 && z == 0)
            return s;
        if (mx)
            x = -x;
        if (mz)
            z = -z;
        for (int i = 0; i < turn; ++i) {
            int q = x;
            x = -z;
            z = q;
        }
        return x > 0   ? QString("east")
               : x < 0 ? QString("west")
               : z > 0 ? QString("south")
                       : QString("north");
    };
    auto old = state.properties;
    for (auto it = old.begin(); it != old.end(); ++it) {
        if (it.key() == "facing")
            state.properties[it.key()] = dir(it.value());
        if (QStringList{"north", "south", "east", "west"}.contains(it.key())) {
            state.properties.remove(it.key());
        }
    }
    for (auto it = old.begin(); it != old.end(); ++it)
        if (QStringList{"north", "south", "east", "west"}.contains(it.key()))
            state.properties[dir(it.key())] = it.value();
    if (turn % 2 && state.properties.contains("axis")) {
        auto &a = state.properties["axis"];
        if (a == "x")
            a = "z";
        else if (a == "z")
            a = "x";
    }
    if (state.name.endsWith("rail")) {
        const auto shape = state.properties.value("shape");
        if (shape.startsWith("ascending_"))
            state.properties["shape"] = "ascending_" + dir(shape.mid(10));
        else if (!shape.isEmpty()) {
            const auto ends = shape.split('_');
            if (ends.size() == 2) {
                const QSet<QString> directions{dir(ends[0]), dir(ends[1])};
                for (const auto &candidate :
                     {QString("north_south"), QString("east_west"), QString("south_east"),
                      QString("south_west"), QString("north_west"), QString("north_east")}) {
                    const auto pair = candidate.split('_');
                    if (directions == QSet<QString>{pair[0], pair[1]})
                        state.properties["shape"] = candidate;
                }
            }
        }
    }
    if (state.properties.contains("rotation")) {
        int r = state.properties["rotation"].toInt();
        if (mx)
            r = -r;
        if (mz)
            r = 8 - r;
        state.properties["rotation"] = QString::number((r + turn * 4 + 64) % 16);
    }
    if (mx != mz) {
        for (auto k : {"hinge", "type"}) {
            auto v = state.properties.value(k);
            if (v == "left")
                state.properties[k] = "right";
            else if (v == "right")
                state.properties[k] = "left";
        }
        auto shape = state.properties.value("shape");
        if (shape.endsWith("left"))
            shape.replace("left", "right");
        else if (shape.endsWith("right"))
            shape.replace("right", "left");
        if (!shape.isEmpty())
            state.properties["shape"] = shape;
    }
    return state;
}
CaveAnalysis analyzeAssetCave(const StructureAsset &a, const std::vector<CaveMarker> &markers,
                              const std::function<bool()> &keepGoing) {
    CaveAnalysis r;
    auto cancelled = [&] {
        if (!keepGoing || keepGoing()) return false;
        r.cancelled = true;
        r.labels.clear();
        r.diagnostics = {"洞穴分析已取消"};
        return true;
    };
    if (cancelled()) return r;
    r.width = a.width;
    r.height = a.height;
    r.depth = a.depth;
    int64_t count = int64_t(a.width) * a.height * a.depth;
    if (count < 1 || count > 16000000) {
        r.diagnostics << "洞穴分析超过1600万体素预算";
        return r;
    }
    std::vector<uint8_t> solid(size_t(count), 0);
    auto index = [&](int x, int y, int z) { return (y * a.depth + z) * a.width + x; };
    size_t blockIndex = 0;
    for (auto &b : a.blocks) {
        if ((++blockIndex & 4095) == 0 && cancelled()) return r;
        // The viewport cap mask uses this same discrete containment rule.
        if (structureSeals(b.state))
            solid[index(b.x, b.y, b.z)] = 1;
    }
    std::vector<QVector3D> portals, seeds;
    for (auto &m : markers)
        if (m.assetId == a.id && m.enabled) {
            if (m.kind == "interior") {
                seeds.push_back(m.position);
                continue;
            }
            const auto cells=openingCells(a,m);
            if(cells.empty()){r.diagnostics<<"开口未覆盖结构范围内的方格";continue;}
            for(auto p:cells){
                int i=index(int(p.x()),int(p.y()),int(p.z()));
                if(!solid[i]){solid[i]=2;if(m.kind!="seal")portals.push_back(p);}
            }
        }
    // All six boundary faces participate. Virtual caps block flood only, never become blocks.
    std::vector<uint8_t> outside(size_t(count), 0);
    std::vector<int> queue;
    auto push = [&](int x, int y, int z) {
        if (x < 0 || y < 0 || z < 0 || x >= a.width || y >= a.height || z >= a.depth)
            return;
        int i = index(x, y, z);
        if (!solid[i] && !outside[i]) {
            outside[i] = 1;
            queue.push_back(i);
        }
    };
    for (int z = 0; z < a.depth; ++z)
        for (int x = 0; x < a.width; ++x) {
            push(x, 0, z);
            push(x, a.height - 1, z);
        }
    for (int y = 0; y < a.height; ++y)
        for (int x = 0; x < a.width; ++x) {
            push(x, y, 0);
            push(x, y, a.depth - 1);
        }
    for (int y = 0; y < a.height; ++y)
        for (int z = 0; z < a.depth; ++z) {
            push(0, y, z);
            push(a.width - 1, y, z);
        }
    for (size_t k = 0; k < queue.size(); ++k) {
        if ((k & 4095) == 0 && cancelled()) return r;
        int i = queue[k], x = i % a.width, z = i / a.width % a.depth, y = i / (a.width * a.depth);
        push(x - 1, y, z);
        push(x + 1, y, z);
        push(x, y - 1, z);
        push(x, y + 1, z);
        push(x, y, z - 1);
        push(x, y, z + 1);
    }
    r.labels.assign(size_t(count), 0);
    int inside = 0;
    for (size_t i = 0; i < solid.size(); ++i) {
        if ((i & 16383) == 0 && cancelled()) return r;
        if (!solid[i] && !outside[i]) {
            r.labels[i] = 1;
            ++inside;
        }
    }
    for (auto p : portals)
        r.labels[index(int(p.x()), int(p.y()), int(p.z()))] = 2;
    for (auto p : seeds) {
        int x = int(p.x()), y = int(p.y()), z = int(p.z());
        if (x < 0 || y < 0 || z < 0 || x >= a.width || y >= a.height || z >= a.depth) {
            r.diagnostics << "内部种子超出范围";
            continue;
        }
        int i = index(x, y, z);
        if (solid[i])
            r.diagnostics << "内部种子位于实体或封口上";
        else if (outside[i]) {
            r.labels[i] = 3;
            r.diagnostics << "内部种子与外界连通：存在未封闭漏口";
        }
    }
    if (!inside)
        r.diagnostics << "未检测到封闭内部空间，请标记所有入口封口面";
    // Each separate chamber needs a portal or an explicit interior seed.
    // A forgotten sealed pocket is visible in the slice instead of being silently carved.
    std::vector<uint8_t> visited(solid.size(), 0);
    QSet<int> confirmedSeeds;
    for (auto p : seeds)
        if (p.x() >= 0 && p.y() >= 0 && p.z() >= 0 && p.x() < a.width && p.y() < a.height && p.z() < a.depth)
            confirmedSeeds.insert(index(int(p.x()), int(p.y()), int(p.z())));
    for (size_t start = 0; start < r.labels.size(); ++start) {
        if ((start & 16383) == 0 && cancelled()) return r;
        if (r.labels[start] != 1 || visited[start])
            continue;
        ++r.chambers;
        std::vector<int> chamber{int(start)};
        visited[start] = 1;
        bool confirmed = !a.parts.empty();
        for (size_t n = 0; n < chamber.size(); ++n) {
            if ((n & 4095) == 0 && cancelled()) return r;
            const int i = chamber[n], x = i % a.width, z = i / a.width % a.depth, y = i / (a.width * a.depth);
            if (confirmedSeeds.contains(i))
                confirmed = true;
            for (const auto delta : {QVector3D(-1, 0, 0), QVector3D(1, 0, 0), QVector3D(0, -1, 0),
                                     QVector3D(0, 1, 0), QVector3D(0, 0, -1), QVector3D(0, 0, 1)}) {
                const int nx = x + int(delta.x()), ny = y + int(delta.y()), nz = z + int(delta.z());
                if (nx < 0 || ny < 0 || nz < 0 || nx >= a.width || ny >= a.height || nz >= a.depth)
                    continue;
                const int ni = index(nx, ny, nz);
                if (r.labels[ni] == 2)
                    confirmed = true;
                if (r.labels[ni] == 1 && !visited[ni]) {
                    visited[ni] = 1;
                    chamber.push_back(ni);
                }
            }
        }
        if (!confirmed) {
            ++r.unconfirmedChambers;
            for (auto i : chamber)
                r.labels[i] = 4;
        }
    }
    if (r.unconfirmedChambers)
        r.diagnostics << QString("%1 个孤立腔室未确认（紫色）；为每个需挖空的腔室添加内部种子。")
                             .arg(r.unconfirmedChambers);
    // Every declared portal must border an interior region. A small sealed pocket
    // must not certify an unrelated leaking opening elsewhere in the building.
    if(!a.parts.empty()) for(const auto &m:markers) if(m.assetId==a.id&&m.enabled&&m.kind!="interior"&&m.kind!="seal"){
        bool adjacent=false;
        for(auto p:openingCells(a,m))for(auto delta:{QVector3D(1,0,0),QVector3D(-1,0,0),QVector3D(0,1,0),QVector3D(0,-1,0),QVector3D(0,0,1),QVector3D(0,0,-1)}){
            auto q=p+delta;int x=int(q.x()),y=int(q.y()),z=int(q.z());
            if(x>=0&&y>=0&&z>=0&&x<a.width&&y<a.height&&z<a.depth&&r.labels[index(x,y,z)]==1)adjacent=true;
        }
        if(!adjacent)r.diagnostics<<"开口“"+(m.name.isEmpty()?m.id:m.name)+"”未连接到封闭内部空间";
    }
    r.interior = int(std::count(r.labels.begin(), r.labels.end(), 1));
    r.portals = int(std::count(r.labels.begin(), r.labels.end(), 2));
    r.valid = r.diagnostics.isEmpty();
    return r;
}
namespace {
// Replay in raster order. Reconsider a previous rejection whenever the
// edited ground or a changed winner could affect its footprint.
struct ScatterReplay {
    const GeneratedCreation *base = nullptr;
    QRect dirty;
    QHash<QString, int> owners;
    QSet<QString> regeneratedAssets;
    std::vector<int> remap;
    std::vector<QRect> bounds;
    std::unordered_set<int> changedPages;
    void prepare(const World &w, const QRect &area) {
        const auto &old = *w.generated->procedural;
        if (old.scatterPoints.empty() || old.objects.size() < old.scatterPoints.size() ||
            !old.footprintsComplete || !old.entities.empty() || !old.blockEntities.empty()) return;
        // Only plain scatter placements can be restored as a set of voxel
        // pages. Caves, entity data and manual placements use place().
        for (const auto &graph : w.creation.graphs)
            for (const auto &id : scatterReferences(graph)) {
                auto asset = std::find_if(w.creation.assets.begin(), w.creation.assets.end(),
                                          [&](const auto &a) { return a.id == id; });
                if (asset == w.creation.assets.end() ||
                    (asset->placement != "place" && asset->placement != "cave") ||
                    !asset->entities.empty() || std::any_of(asset->blocks.begin(), asset->blocks.end(),
                        [](const auto &b) { return !b.nbt.isEmpty(); })) return;
                // Hollow interiors include unowned air voxels. Rebuild those
                // candidates in order, without discarding unrelated foliage.
                if (asset->placement=="cave") regeneratedAssets.insert(id);
            }
        remap.assign(old.objects.size(), -1);
        bounds.resize(old.objects.size());
        for (const auto &f : old.scatterFootprints)
            if (f.owner >= 0) bounds[f.owner] = f.bounds;
        // The procedural snapshot stores roads first and accepted scatter in
        // raster order last. Never restore a previous road stamp as a tree.
        const size_t first = old.objects.size() - old.scatterPoints.size();
        for (size_t i = first; i < old.objects.size(); ++i) {
            if (bounds[i].isEmpty() || owners.contains(old.objects[i].id)) return;
            owners.insert(old.objects[i].id, int(i));
        }
        base = &old;
        dirty = area;
    }
    bool occupied(uint64_t key) const {
        if (!base) return false;
        const auto *id = base->objectCells.get(key);
        return id && remap[*id] >= 0;
    }
    template<class Visitor> bool pages(const World &w, const QRect &area, Visitor visit) const {
        const auto r = area.intersected({w.originX, w.originZ, w.width, w.depth});
        if (r.isEmpty()) return false;
        for (int z=(r.top()-w.originZ)/16; z<=(r.bottom()-w.originZ)/16; ++z)
            for (int x=(r.left()-w.originX)/16; x<=(r.right()-w.originX)/16; ++x)
                if (visit(z*w.chunksX()+x)) return true;
        return false;
    }
    void changed(const World &w, const QRect &area) {
        pages(w,area,[&](int id){changedPages.insert(id); return false;});
    }
    bool keep(const World &w, GeneratedCreation &out, const AssetPreset &p) {
        if (!base || !out.footprintsComplete || out.scatterFootprints.size() >= 200000 ||
            regeneratedAssets.contains(p.assetId)) return false;
        const int i = owners.value(p.id, -1);
        if (i < 0 || remap[i] >= 0 || base->objects[i].placement != p ||
            bounds[i].intersects(dirty) ||
            pages(w,bounds[i],[&](int id){return changedPages.contains(id);})) return false;
        remap[i] = int(out.objects.size());
        out.scatterFootprints.push_back({bounds[i],remap[i]});
        out.objects.push_back(base->objects[i]);
        ++out.reusedScatterObjects;
        return true;
    }
    bool skipRejected(const World &w, const QRect &r) const {
        return !dirty.intersects(r) && !pages(w,r,[&](int id){return changedPages.contains(id);});
    }
    void restore(GeneratedCreation &out, const std::function<void()> &checkpoint) const {
        if (!base) return;
        size_t count = 0;
        const bool unchanged = out.reusedScatterObjects == remap.size() &&
            out.objects.size() == remap.size() && std::is_sorted(remap.begin(), remap.end());
        for (const auto &[id, page] : base->objectCells.pages()) {
            if (!(++count % 128)) checkpoint();
            bool same = true;
            bool whole = !out.cells.page(id) && !out.geometryCells.page(id) &&
                         base->cells.page(id)->size() == page->size() &&
                         base->geometryCells.page(id)->size() == page->size();
            if (whole && !unchanged)
                for (const auto &[key, old] : *page) {
                    if (remap[old] < 0) { whole = false; break; }
                    same &= size_t(remap[old]) == old;
                }
            if (whole) {
                out.cells.sharePage(id, base->cells);
                out.geometryCells.sharePage(id, base->geometryCells);
                if (same) out.objectCells.sharePage(id, base->objectCells);
                else out.objectCells.transformPage(id, base->objectCells,
                                                   [&](size_t old) { return size_t(remap[old]); });
            } else {
                for (const auto &[key, old] : *page) {
                    if (remap[old] < 0) continue;
                    out.cells[key] = base->cells.at(key);
                    out.geometryCells[key] = 1;
                    out.objectCells[key] = size_t(remap[old]);
                }
            }
            if (out.cells.size() > 2000000)
                throw std::runtime_error("生成结果超过200万方块预算，请缩小范围/降低密度");
        }
    }
};
struct ReservedBox {
    QVector3D min, max;
    bool contains(QVector3D v) const {
        for (int i = 0; i < 3; ++i)
            if (v[i] < min[i] || v[i] > max[i])
                return false;
        return true;
    }
};
ReservedBox reservation(const AssetPreset &p, const StructureAsset *a) {
    ReservedBox box{{1e9f, 1e9f, 1e9f}, {-1e9f, -1e9f, -1e9f}};
    for (int corner = 0; corner < 8; ++corner) {
        QVector3D v((corner & 1) ? a->width - 1 : 0, (corner & 2) ? a->height - 1 : 0,
                    (corner & 4) ? a->depth - 1 : 0);
        v -= a->pivot;
        v *= p.scale;
        QVector3D padding(std::abs(p.scale.x()) - 1, std::abs(p.scale.y()) - 1, std::abs(p.scale.z()) - 1);
        for (int i = 0; i < (int(p.rotation.y() / 90) % 4 + 4) % 4; ++i) {
            v = {-v.z(), v.y(), v.x()};
            padding = {padding.z(), padding.y(), padding.x()};
        }
        v += p.position;
        for (int axis = 0; axis < 3; ++axis) {
            box.min[axis] = std::min(box.min[axis], v[axis] - padding[axis]);
            box.max[axis] = std::max(box.max[axis], v[axis] + padding[axis]);
        }
    }
    return box;
}
void collectHoles(const World &w, GeneratedCreation &out, int id) {
    const auto *page = out.cells.page(id);
    if (!page)
        return;
    std::map<int, std::set<int>> rows;
    for (const auto &[key, b] : *page) {
        if (b != Air)
            continue;
        int x, y, z;
        w.decode(key, x, y, z);
        auto terrain = out.heights.find(w.column(x, z));
        const int height = terrain == out.heights.end() ? int(w.heights[w.column(x, z)]) : terrain->second;
        if (y == height &&
            (out.caveAir.contains(key) || !w.explicitOverride(key) || w.isAir(w.overrides.at(key))))
            rows[z].insert(x);
    }
    for (const auto &[z, xs] : rows)
        for (auto it = xs.begin(); it != xs.end();) {
            int first = *it++, last = first;
            while (it != xs.end() && *it == last + 1)
                last = *it++;
            out.surfaceHoles.emplace_back(first, z, last - first + 1, 1);
        }
}
} // namespace
bool canReuseScatter(const World &w, const AssetPreset &before, const AssetPreset &after) {
    if (!w.generated || !w.generated->procedural)
        return false;
    const auto &base = *w.generated->procedural;
    const auto asset = std::find_if(w.creation.assets.begin(), w.creation.assets.end(),
                                    [&](const auto &a) { return a.id == before.assetId; });
    if (asset == w.creation.assets.end())
        return false;
    const auto old = reservation(before, &*asset), next = reservation(after, &*asset);
    for (const auto &point : base.reservationWitnesses)
        if (old.contains(point) && !next.contains(point))
            return false;
    const int x0 = std::max(0, floorDiv(int(std::floor(next.min.x())) - w.originX, 16));
    const int z0 = std::max(0, floorDiv(int(std::floor(next.min.z())) - w.originZ, 16));
    const int x1 = std::min(w.chunksX() - 1, floorDiv(int(std::ceil(next.max.x())) - w.originX, 16));
    const int z1 = std::min(w.chunksZ() - 1, floorDiv(int(std::ceil(next.max.z())) - w.originZ, 16));
    for (int cz = z0; cz <= z1; ++cz)
        for (int cx = x0; cx <= x1; ++cx)
            if (const auto *page = base.geometryCells.page(cz * w.chunksX() + cx))
                for (const auto &[key, flag] : *page) {
                    int x, y, z;
                    w.decode(key, x, y, z);
                    const QVector3D point(x, y, z);
                    if (next.contains(point) && !old.contains(point))
                        return false;
                }
    return true;
}
// A vertex drag often changes only a small part of a painted volume. Compare
// the actual centre samples, including the feather, before expanding to pages.
// This applies only with the same local coordinate frame, vertical interval
// and graph. The normal neighbourhood expansion still runs afterwards.
static QRect changedContour(const PcgVolume &a,const PcgVolume &b,QRect bounds) {
    const auto area=int64_t(bounds.width())*bounds.height();
    if(area<=4096 || area>262144 || !a.rotation.isNull() || !b.rotation.isNull() ||
       a.polygon.empty() || b.polygon.empty() || a.polygon==b.polygon ||
       a.min!=b.min || a.max!=b.max || !a.enabled || !a.visible) return bounds;
    // Avoid an unbounded pre-pass on many long edges spanning every row.
    if(size_t(area)*(a.polygon.size()+b.polygon.size())>8*1024*1024)return bounds;
    auto prior=a;
    prior.polygon=b.polygon;
    if(prior!=b) return bounds;
    const PcgVolumeMask oldShape(a),newShape(b);
    int left=bounds.right(),right=bounds.left(),top=bounds.bottom(),bottom=bounds.top();
    bool changed=false;
    for(int z=bounds.top();z<=bounds.bottom();++z) {
        for(int x=bounds.left();x<=bounds.right();++x) {
            const QVector3D p(x+.5f,b.min.y(),z+.5f);
            if(oldShape.sample(p)==newShape.sample(p))continue;
            left=std::min(left,x);right=std::max(right,x);
            top=std::min(top,z);bottom=z;
            changed=true;
        }
    }
    // Even when the edit is smaller than a voxel preserve the regular
    // transaction, revision and scatter validation.
    return changed ? QRect(QPoint(left,top),QPoint(right,bottom)) : bounds;
}

// The editor supplies the previous state only when the ground, resource
// library and scene are unchanged. A changed scope must invalidate both its
// old and its new extent, including deletion and the last enabled layer.
static QRect volumeEditArea(const World &w, const CreationState &before, QString &singlePolygon) {
    const auto &after=w.creation;
    if(before.graphs!=after.graphs || before.mappings!=after.mappings ||
       before.assets!=after.assets || before.presets!=after.presets ||
       before.roadNodes!=after.roadNodes || before.roadEdges!=after.roadEdges ||
       before.waterNodes!=after.waterNodes || before.waterEdges!=after.waterEdges ||
       before.riverProfiles!=after.riverProfiles || before.bedEdits!=after.bedEdits ||
       before.caveMarkers!=after.caveMarkers)return {};
    QRect dirty;
    const QRect bounds(w.originX,w.originZ,w.width,w.depth);
    auto include=[&](const PcgVolume &v) {
        if(v.visible && v.enabled)
            dirty |= layerBounds(w,v).toAlignedRect().intersected(bounds);
    };
    const auto &left=before.volumes,&right=after.volumes;
    size_t changes=0;
    for(size_t i=0;i<std::max(left.size(),right.size());++i) {
        if(i<left.size() && i<right.size() && left[i]==right[i])continue;
        // A foundation can feed masks in *earlier* layers. A reorder can
        // change which layers preceded this one, even on the same pages.
        if(++changes==1 && left.size()==right.size() && left[i].id==right[i].id &&
           left[i].priority==right[i].priority && !left[i].foundation && !right[i].foundation &&
           left[i].scope=="polygon" && right[i].scope=="polygon" && right[i].visible && right[i].enabled)
            singlePolygon=right[i].id;
        else singlePolygon.clear();
        if(i<left.size())include(left[i]);
        if(i<right.size())include(right[i]);
    }
    if(!singlePolygon.isEmpty()) {
        for(size_t i=0;i<right.size();++i)
            if(right[i].id==singlePolygon) return changedContour(left[i],right[i],dirty);
    }
    return dirty;
}

namespace {
// Reuse only an exact, complete stack before a single polygon. A frame can
// contain holes, different layer depths, biome samples and PCG exclusions.
// Copy on the way in and out so a cancelled edit cannot change an older world.
template<class Visit> static void visitPaintPages(const World &w,const QRect &area,Visit visit) {
    for(int z=area.top();z<=area.bottom();z+=64)
        for(int x=area.left();x<=area.right();x+=64)
            visit(GeneratedCreation::tileKey(x-w.originX,z-w.originZ));
}

static void savePaintPrefix(const World &w, GeneratedCreation &out, const QString &id, const QRect &area) {
    using G=GeneratedCreation;
    constexpr size_t limit=16u<<20;
    size_t bytes=sizeof(G::PaintPrefix);
    visitPaintPages(w,area,[&](int key) {
        auto it=out.paint.find(key);
        if(it!=out.paint.end()) {
            const auto &tile=*it->second;
            bytes+=sizeof(tile)+tile.baseColors.size()*sizeof(uint32_t)+tile.layers.size()*sizeof(G::PaintTile::Layer)+128;
        }
        if(out.scatterMarks.contains(key))bytes+=sizeof(G::MarkPage)+128;
    });
    if(bytes>limit)return;
    auto copy=std::make_shared<G::PaintPrefix>();
    copy->volume=id;
    copy->area=area;
    copy->bytes=bytes;
    visitPaintPages(w,area,[&](int key) {
        if(auto it=out.paint.find(key);it!=out.paint.end())
            copy->paint.emplace(key,std::make_shared<G::PaintTile>(*it->second));
        if(auto it=out.scatterMarks.find(key);it!=out.scatterMarks.end())
            copy->marks.emplace(key,std::make_shared<G::MarkPage>(*it->second));
    });
    out.paintPrefix=std::move(copy);
}

static size_t restorePaintPrefix(const World &w,GeneratedCreation &out,const QRect &area) {
    using G=GeneratedCreation;
    const auto &base=*out.paintPrefix;
    size_t layers=0;
    visitPaintPages(w,area,[&](int key) {
        if(auto it=base.paint.find(key);it!=base.paint.end()) {
            layers+=it->second->layers.size();
            out.paint.emplace(key,std::make_shared<G::PaintTile>(*it->second));
        }
        if(auto it=base.marks.find(key);it!=base.marks.end())
            out.scatterMarks.emplace(key,std::make_shared<G::MarkPage>(*it->second));
    });
    return layers;
}
} // namespace
static std::shared_ptr<const GeneratedCreation> generateCreationImpl(World &w, QString &error,
        const CreationProgress &progress, bool reuseMaterials, bool reuseScatter, QRect terrainDirty,
        const CreationState *previousLayers, bool scanPending) {
    if (!reuseScatter && !validateCreation(w.creation, error))
        return {};
    auto out = std::make_shared<GeneratedCreation>(w.width, w.depth);
    auto recordPoses = [&](GeneratedCreation &target) {
        target.volumePoses.clear();
        target.nodePositions.clear();
        for (const auto &v : w.creation.volumes)
            target.volumePoses.insert(v.id, GeneratedCreation::VolumePose::from(v));
        for (const auto &n : w.creation.roadNodes) target.nodePositions.insert(n.id,n.position);
        for (const auto &n : w.creation.waterNodes) target.nodePositions.insert(n.id,n.position);
    };
    // Scatter now consumes the resolved paint pass. Invalidate both when dependencies cross layers.
    const bool composited=std::any_of(w.creation.volumes.begin(),w.creation.volumes.end(),[](const auto &v){
        return v.excludeVegetation || v.foundation;
    }) || std::any_of(w.creation.graphs.begin(),w.creation.graphs.end(),[](const auto &g) {
        return std::any_of(g.nodes.begin(),g.nodes.end(),[](const auto &n){
            return n.type=="final_weight" || n.type=="excluded" || n.type=="foundation_mask";
        });
    });
    int neighborRadius=1;
    bool globalField=false;
    for(const auto &graph:w.creation.graphs)if(graph.enabled)for(const auto &n:graph.nodes) {
        if(n.type=="scene_wetness" || n.type=="scene_quick")globalField=true;
        if(n.type=="shore_distance")neighborRadius=64;
        if(n.type=="shoulder_mask")neighborRadius=std::max(neighborRadius,3);
        if(n.type=="color_blocks")neighborRadius=std::max(neighborRadius,1+n.parameters["smoothRadius"].toInt());
    }
    QRect layerArea;
    QString singlePolygon;
    if(previousLayers && w.generated && w.generated->procedural && w.generated->materialRuns &&
       w.generated->compositeMarks==composited && !w.generated->paint.empty() && w.generated->materialRuns->empty())
        layerArea=volumeEditArea(w,*previousLayers,singlePolygon);
    const bool layerEdit=!layerArea.isEmpty();
    out->compositeMarks=composited;
    if(layerEdit) {
        // A neighbouring colour sample may depend on a foundation mask.
        terrainDirty=layerArea.adjusted(-neighborRadius,-neighborRadius,neighborRadius,neighborRadius);
        reuseScatter=false;
        reuseMaterials=false;
    } else if(composited || (globalField && !terrainDirty.isEmpty())) {
        reuseScatter=false;
        reuseMaterials=false;
        terrainDirty={};
    }
    const bool repaintOnly = reuseScatter && !reuseMaterials;
    if (repaintOnly) reuseScatter = false;
    bool placingManual = false;
    const bool graphTerrain=hasGraphTerrain(w.heights.instances,w.seaLevel);
    if (!graphTerrain && w.creation.volumes.empty() && w.creation.presets.empty() && w.creation.waterNodes.empty() && w.creation.roadEdges.empty())
        return out;
    try {
        size_t ticks = 0;
        auto checkpoint = [&](int percent, const QString &stage) {
            if (progress && !progress(percent, stage))
                throw std::runtime_error("已取消生成，工程保持不变");
        };
        checkpoint(0, "校验并生成创作对象");
        QHash<QString, Block> palette;
        auto block = [&](const QString &text) {
            auto found = palette.constFind(text);
            if (found != palette.end())
                return *found;
            BlockState state;
            QString e;
            if (!parseCreationBlock(text, state, e))
                throw std::runtime_error(e.toUtf8().constData());
            if (state.name=="minecraft:grass_block" && state.properties.isEmpty())
                state.properties["snowy"]="false";
            if (w.assets && w.assets->catalog.contains(state.name) && !w.assets->validate(state, e))
                throw std::runtime_error(e.toUtf8().constData());
            Block b = w.intern(state);
            palette[text] = b;
            return b;
        };
        std::set<int> airPages;
        auto put = [&](int x, int y, int z, Block b, bool geometry = false, bool terrainPatch = true) {
            if (!w.contains(x, y, z) || y == World::MinY)
                return;
            if (placingManual)
                out->placementPages.insert((z - w.originZ) / 16 * w.chunksX() + (x - w.originX) / 16);
            else if (b==Air)
                airPages.insert((z - w.originZ) / 16 * w.chunksX() + (x - w.originX) / 16);
            if ((++ticks & 2047) == 0)
                checkpoint(40, "生成方块 / 结构");
            if (out->cells.size() >= 2000000 && !out->cells.contains(w.key(x, y, z)))
                throw std::runtime_error("生成结果超过200万方块预算，请缩小范围/降低密度");
            out->cells[w.key(x, y, z)] = b;
            if (!out->caveAir.empty())
                out->caveAir.erase(w.key(x, y, z));
            out->objectCells.erase(w.key(x, y, z));
            out->blockEntities.erase(w.key(x, y, z));
            if (geometry)
                out->geometryCells[w.key(x, y, z)] = 1;
            if (geometry && terrainPatch)
                for (int dz = -1; dz <= 1; ++dz)
                    for (int dx = -1; dx <= 1; ++dx) {
                        int cx = (x - w.originX) / 16 + dx, cz = (z - w.originZ) / 16 + dz;
                        if (cx >= 0 && cz >= 0 && cx < w.chunksX() && cz < w.chunksZ())
                            out->geometryChunks.insert(cz * w.chunksX() + cx);
                    }
        };
        auto baseHeight = [&](int x, int z) {
            return w.contains(x, 0, z) ? int(w.heights[w.column(x, z)]) : World::MinY;
        };
        auto height = [&](int x, int z) {
            auto it = out->heights.find(w.column(x, z));
            return it == out->heights.end() ? baseHeight(x, z) : it->second;
        };
        // A carved bank can have the same height as the original terrain.
        // Distinguish authored water/lava columns from ordinary road terrain.
        auto channelOwns = [&](int index) {
            if (!out->channels) return false;
            const auto &surface=out->channels->surface;
            auto it=surface.find(index);
            if (it==surface.end()) return false;
            const auto &c=it->second;
            return c.curtain>c.bed || c.block || c.fluidBlock || c.bed!=w.heights[index];
        };
        QHash<QString, const StructureAsset *> assets;
        for (auto &a : w.creation.assets)
            assets[a.id] = &a;
        std::vector<ReservedBox> reserved;
        for (const auto &p : w.creation.presets) {
            const auto *asset = assets.value(p.assetId);
            if (asset && p.enabled && asset->placement != "ignore")
                reserved.push_back(reservation(p, asset));
        }
        QHash<QString, CaveAnalysis> caves;
        size_t cachedStampCells = 0;
        // Palette states depend on the quarter turn and mirrors, not tree position.
        std::array<QHash<QString, Block>, 16> rotatedBlocks;
        // Build the shoulder after all stamps, so clipping and neighbouring
        // elevations never depend on the order the network is traversed.
        struct Shoulder { int elevation, radius; };
        std::unordered_map<int, Shoulder> raised;
        ScatterReplay replay;
        auto place = [&](const AssetPreset &p, bool scatter, int embed = 0, QString owner = {},
                         const QString &roadBlend = {}, int overflow = 0) -> bool {
            const bool road = !roadBlend.isEmpty();
            const bool clip = road && roadBlend != "normal";
            const bool cut = roadBlend == "difference";
            auto a = assets.value(p.assetId);
            if (!a || a->placement == "ignore")
                return false;
            int turn = (int(p.rotation.y() / 90) % 4 + 4) % 4;
            bool mx = p.scale.x() < 0, mz = p.scale.z() < 0;
            int sx = std::clamp(int(std::round(std::abs(p.scale.x()))), 1, 8),
                sy = std::clamp(int(std::round(std::abs(p.scale.y()))), 1, 8),
                sz = std::clamp(int(std::round(std::abs(p.scale.z()))), 1, 8);
            auto pos = [&](int x, int y, int z) {
                x -= int(a->pivot.x()) * sx;
                y -= int(a->pivot.y()) * sy;
                z -= int(a->pivot.z()) * sz;
                if (mx)
                    x = -x;
                if (mz)
                    z = -z;
                for (int i = 0; i < turn; ++i) {
                    int q = x;
                    x = -z;
                    z = q;
                }
                return QVector3D(float(x) + p.position.x(), float(y) + p.position.y(),
                                 float(z) + p.position.z());
            };
            std::vector<std::pair<QVector3D, Block>> writes;
            std::vector<std::pair<QVector3D, QByteArray>> nbtWrites;
            auto stamp = reuseScatter && !scatter ? w.generated->stamps.value(p.id) : nullptr;
            if (reuseScatter && !scatter && !stamp) {
                for (const auto &source : std::as_const(w.generated->stamps))
                    if (source->transform.assetId == p.assetId && source->transform.rotation == p.rotation &&
                        source->transform.scale == p.scale) {
                        stamp = source;
                        break;
                    }
            }
            // Cached voxel writes can be translated, but a new scale/rotation
            // needs fresh writes and block-state/NBT transformation.
            if (stamp && (stamp->transform.rotation != p.rotation || stamp->transform.scale != p.scale))
                stamp.reset();
            if (stamp) {
                writes = stamp->voxels;
                const auto offset = p.position - stamp->transform.position;
                for (auto &[v, block] : writes)
                    v += offset;
                for (const auto &[from, raw] : stamp->blockEntities) {
                    const auto v = from + offset;
                    nbtWrites.emplace_back(v, offset.isNull()
                                                  ? raw
                                                  : patchNbtPayload(raw, {{"x", nbtInt("x", int(v.x()))},
                                                                          {"y", nbtInt("y", int(v.y()))},
                                                                          {"z", nbtInt("z", int(v.z()))}}));
                }
                out->stamps.insert(p.id, stamp);
                cachedStampCells += writes.size();
            } else {
                if (int64_t(a->blocks.size()) * sx * sy * sz > 2000000)
                    throw std::runtime_error("缩放结构超过生成预算");
                writes.reserve(a->blocks.size() * sx * sy * sz);
                QString previousState;
                Block value = Air;
                size_t work = 0;
                for (auto &b : a->blocks) {
                    if (road && (++work & 2047) == 0) checkpoint(18, "准备道路结构");
                    if (air(b.state))
                        continue;
                    if (previousState != b.state || previousState.isEmpty()) {
                        auto &states = rotatedBlocks[turn + 4 * int(mx) + 8 * int(mz)];
                        const auto it = states.constFind(b.state);
                        if (it != states.cend()) {
                            value = *it;
                        } else {
                            BlockState state;
                            QString e;
                            if (!parseCreationBlock(b.state, state, e))
                                throw std::runtime_error(e.toUtf8().constData());
                            if (a->placement != "carve") {
                                value = block(transformStructureState(state, turn, mx, mz).label());
                                states.insert(b.state, value);
                            }
                        }
                        if (a->placement == "carve") value = Air;
                        previousState = b.state;
                    }
                    for (int yy = 0; yy < sy; ++yy)
                        for (int zz = 0; zz < sz; ++zz)
                            for (int xx = 0; xx < sx; ++xx) {
                                auto v = pos(b.x * sx + xx, b.y * sy + yy, b.z * sz + zz);
                                writes.push_back({v, value});
                                if (!b.nbt.isEmpty() && value != Air)
                                    nbtWrites.push_back(
                                        {v, patchNbtPayload(b.nbt, {{"x", nbtInt("x", int(v.x()))},
                                                                    {"y", nbtInt("y", int(v.y()))},
                                                                    {"z", nbtInt("z", int(v.z()))}})});
                            }
                }
                if (!clip && a->placement == "cave") {
                    if (!caves.contains(a->id))
                        caves[a->id] = analyzeAssetCave(*a, w.creation.caveMarkers);
                    auto &analysis = caves[a->id];
                    if (!analysis.valid)
                        throw std::runtime_error(
                            ("洞穴 " + a->name + "：" + analysis.diagnostics.join("；")).toStdString());
                    for (int y = 0; y < a->height; ++y)
                        for (int z = 0; z < a->depth; ++z)
                            for (int x = 0; x < a->width; ++x) {
                                auto label = analysis.labels[(y * a->depth + z) * a->width + x];
                                if (label == 1 || label == 2)
                                    for (int yy = 0; yy < sy; ++yy)
                                        for (int zz = 0; zz < sz; ++zz)
                                            for (int xx = 0; xx < sx; ++xx)
                                                writes.push_back(
                                                    {pos(x * sx + xx, y * sy + yy, z * sz + zz), Air});
                            }
                }
                if (!road && !scatter && cachedStampCells + writes.size() <= 262144) {
                    out->stamps.insert(p.id, std::make_shared<const GeneratedCreation::PlacementStamp>(
                                                 GeneratedCreation::PlacementStamp{p, writes, nbtWrites}));
                    cachedStampCells += writes.size();
                }
            }
            if (road) {
                // Clip only the repeated instances at world edges. A tiny
                // overlap must not invalidate the rest of the network.
                const auto outside = [&](const auto &row) {
                    const auto &v = row.first;
                    return !w.contains(int(v.x()),int(v.y()),int(v.z())) || int(v.y()) == World::MinY;
                };
                std::erase_if(writes, outside);
                if (writes.empty()) return false;
                const int x0=int(p.position.x()), z0=int(p.position.z());
                const int surface=int(p.position.y())-int(!clip);
                const bool lowered=!clip && surface<baseHeight(x0,z0);
                // Preserve natural overhangs. A raised or lowered road bed
                // follows the occupied base columns of each transformed stamp.
                if (!clip || surface>baseHeight(x0,z0)) {
                    for (const auto &[v,b] : writes) {
                        if (b==Air || v.y()>p.position.y()) continue;
                        const int x=int(v.x()), z=int(v.z()), index=w.column(x,z);
                        if (channelOwns(index)) continue;
                        const int pad=std::min(surface,int(v.y())-int(!clip));
                        const int old=height(x,z);
                        if (overflow && pad>baseHeight(x,z)) {
                            auto [it,added]=raised.try_emplace(index,Shoulder{pad,overflow});
                            if (!added && (it->second.elevation<pad ||
                                (it->second.elevation==pad && it->second.radius<overflow)))
                                it->second={pad,overflow};
                        }
                        if (pad > World::MinY && (old<pad || (lowered && old>pad)))
                            out->heights[index]=pad;
                    }
                }
                if (clip) {
                    // Test the terrain, never voxels written by a previous
                    // road stamp. Water and air are not solid intersections.
                    std::erase_if(writes,[&](const auto &row) {
                        const auto &v=row.first;
                        const int x=int(v.x()), y=int(v.y()), z=int(v.z()), h=height(x,z);
                        if (y>h) return true;
                        const auto terrain=w.terrainBlock(x,y,z,h);
                        return w.isAir(terrain) || terrain==Water || w.palette[terrain].name=="minecraft:lava";
                    });
                    if (writes.empty()) return false;
                    if (cut) for (auto &row : writes) row.second=Air;
                }
            }
            if (!road && !scatter)
                for (auto &[v, b] : writes)
                    if (!w.contains(int(v.x()), int(v.y()), int(v.z())) || int(v.y()) == World::MinY)
                        throw std::runtime_error("结构超出地图或高度边界；移动范围后重试，未裁掉任何方块");
            // A whole scatter candidate is accepted or rejected; no clipped half-trees.
            if (scatter && out->footprintsComplete) {
                if (out->scatterFootprints.size() >= 200000) {
                    out->footprintsComplete = false;
                    out->scatterFootprints.clear();
                } else {
                    // Use actual writes (including non-integral pivots and scaled mirrors).
                    QRect footprint;
                    for (const auto &[point, value] : writes) {
                        const QRect cell(int(point.x()), int(point.z()), 1, 1);
                        footprint = footprint.isEmpty() ? cell : footprint.united(cell);
                    }
                    const QRect root(int(p.position.x()), int(p.position.z()), 1, 1);
                    out->scatterFootprints.push_back({footprint.united(root), -1});
                }
            }
            if (scatter)
                for (auto &[v, b] : writes) {
                    int x = int(v.x()), y = int(v.y()), z = int(v.z());
                    if (!w.contains(x, y, z) || y == World::MinY ||
                        out->geometryCells.contains(w.key(x, y, z)) || replay.occupied(w.key(x,y,z)) ||
                        out->heights.contains(w.column(x, z)) || w.explicitOverride(w.key(x, y, z)) ||
                        (y <= height(x, z) - embed && !w.isAir(b)))
                        return false;
                    for (const auto &box : reserved)
                        if (box.contains(v)) {
                            out->reservationWitnesses.push_back(v);
                            return false;
                        }
                }
            if (a->groundBlend != 0 && !a->isOpen() && a->placement == "place" && !scatter && !road) {
                std::map<std::pair<int, int>, int> bottom;
                // Only the marked base/root plane may grow a foundation.
                // Canopies, overhangs and balconies must never sprout stone.
                const int baseY = int(p.position.y());
                for (auto &[v, b] : writes)
                    if (b != Air && int(v.y()) <= baseY) {
                        auto k = std::pair{int(v.x()), int(v.z())};
                        if (!bottom.contains(k))
                            bottom[k] = int(v.y());
                        else
                            bottom[k] = std::min(bottom[k], int(v.y()));
                    }
                for (auto [xz, y] : bottom) {
                    int h = height(xz.first, xz.second);
                    // Foundation fill must connect to real ground. Never suspend stone
                    // below a floating base, and keep plant roots exactly as authored.
                    if (y - h - 1 > a->groundBlend)
                        continue;
                    if (a->groundBlend == 1 && h >= y)
                        for (int yy = y; yy <= h; ++yy)
                            put(xz.first, yy, xz.second, Air, true);
                    for (int yy = std::max(h + 1, y - std::max(1, a->groundBlend)); yy < y; ++yy) {
                        put(xz.first, yy, xz.second, Stone, true);
                    }
                }
            }
            const size_t objectIndex = out->objects.size();
            const bool solidInstance = !cut && (a->placement == "place" || a->placement == "cave");
            if (scatter && solidInstance && out->footprintsComplete)
                out->scatterFootprints.back().owner = int(objectIndex);
            if (solidInstance)
                out->objects.push_back({p.id, owner.isEmpty() ? p.id : owner, p});
            for (auto &[v, b] : writes) {
                put(int(v.x()), int(v.y()), int(v.z()), b, true, !solidInstance || b == Air);
                if (a->placement == "cave" && b == Air)
                    out->caveAir[w.key(int(v.x()), int(v.y()), int(v.z()))] = 1;
                if (solidInstance && b != Air)
                    out->objectCells[w.key(int(v.x()), int(v.y()), int(v.z()))] = objectIndex;
            }
            for (auto &[v, raw] : nbtWrites) {
                if (road && !w.contains(int(v.x()), int(v.y()), int(v.z()))) continue;
                const auto key = w.key(int(v.x()), int(v.y()), int(v.z()));
                if (!road || (solidInstance && out->objectCells.contains(key) && out->objectCells.at(key)==objectIndex))
                    out->blockEntities[key] = raw;
            }
            if (!clip && a->placement == "place")
                for (auto &e : a->entities) {
                    QVector3D v((e.position.x() - a->pivot.x()) * sx, (e.position.y() - a->pivot.y()) * sy,
                                (e.position.z() - a->pivot.z()) * sz);
                    if (mx)
                        v.setX(-v.x());
                    if (mz)
                        v.setZ(-v.z());
                    for (int i = 0; i < turn; ++i)
                        v = {-v.z(), v.y(), v.x()};
                    v += p.position;
                    if (!w.contains(int(std::floor(v.x())), int(std::floor(v.y())), int(std::floor(v.z())))) {
                        if (road) continue;
                        throw std::runtime_error("实体超出工程边界");
                    }
                    QByteArray identity = p.id.toUtf8() + QByteArray::number(v.x()) + "," +
                                          QByteArray::number(v.y()) + "," + QByteArray::number(v.z()) + e.nbt;
                    out->entities.push_back({v, transformEntityNbt(e.nbt, v, turn, mx, mz, identity)});
                }
            if (!clip && a->placement == "cave")
                for (auto &m : w.creation.caveMarkers)
                    if (m.assetId == a->id && m.enabled && (m.kind == "portal" || m.kind == "exit")) {
                        auto v =
                            pos(int(m.position.x()) * sx, int(m.position.y()) * sy, int(m.position.z()) * sz);
                        bool exposed = false;
                        for (QVector3D delta :
                             {QVector3D(-1, 0, 0), QVector3D(1, 0, 0), QVector3D(0, -1, 0),
                              QVector3D(0, 1, 0), QVector3D(0, 0, -1), QVector3D(0, 0, 1)}) {
                            auto q = v + delta;
                            int x = int(q.x()), y = int(q.y()), z = int(q.z());
                            if (w.contains(x, y, z) && y > height(x, z) && y > w.seaLevel &&
                                !out->cells.contains(w.key(x, y, z)))
                                exposed = true;
                        }
                        if (!exposed)
                            out->diagnostics
                                << "洞穴 " + a->name + " 的标记 " + m.id +
                                       " 在当前放置位置未直接连接地表；可移动实例或手工挖通出口。";
                    }
            return true;
        };
        if (reuseScatter) {
            const auto base = w.generated->procedural;
            *out = *base;
            out->procedural = base;
            out->geometryIdentity = std::make_shared<const char>(0);
            out->objectIdentity = std::make_shared<const char>(0);
            out->evaluatedSurfaceColumns = out->sampledScatterColumns = 0;
            out->paintPrefix.reset();
            out->reusedSurfaceLayers=0;
        } else {
            const auto cachedChannels=!terrainDirty.isEmpty() && w.generated ? w.generated->channels : nullptr;
            if (cachedChannels && cachedChannels->layer && cachedChannels->layer->matches(w)) {
                checkpoint(12,"复用未改动的河床与水体");
                const auto &layer=*cachedChannels->layer;
                out->channels=cachedChannels;
                out->excludedSea=w.generated->excludedSea;
                out->hasMolten=w.generated->hasMolten;
                out->cells=layer.cells;
                out->geometryCells=layer.geometry;
                airPages=layer.airPages;
                out->heights.reserve(layer.heights.size());
                for (const auto &[index,h]:layer.heights) {
                    if ((out->heights.size()&8191)==0) checkpoint(15,"复用河床高度");
                    out->heights.emplace(index,h);
                }
            } else if (w.creation.waterNodes.empty()) {
                if (graphTerrain) out->excludedSea=closedSeaBasins(w,[&]{checkpoint(10,"检查地形干区");});
            } else {
                out->excludedSea=closedSeaBasins(w,[&]{checkpoint(10,"检查封闭盆地");});
                auto channels = std::make_shared<GeneratedCreation::Channels>();
                auto &columns=channels->surface;
                columns=carveWater(w,[&]{checkpoint(12,"沿地形开挖河床");},&channels->guides,&channels->cuts,&channels->lines,&channels->routes);
                channels->top.reserve(columns.size());
                std::array<int,World::MaxY-World::MinY> waterAreas{};
                QHash<QString,const WaterNode *> styles;
                QHash<QString,PcgPlan> plans;
                const auto waterStyles=resolvedWaterNodes(w.creation);
                QHash<QString,const RiverProfile *> profiles;
                for (const auto &p:w.creation.riverProfiles) profiles.insert(p.id,&p);
                for (const auto &n:waterStyles) if (n.enabled) {
                    styles.insert(n.id,&n);
                    for (const auto &id:{n.bedGraph,n.shoreGraph}) if (!id.isEmpty() && !plans.contains(id)) {
                        const auto *g=libraryGraph(w.creation,id);
                        if (g && g->enabled && !compileGraph(*g,plans[id],error)) return {};
                    }
                }
                std::vector<double> values;
                auto ground=[&](int x,int z) {
                    x=std::clamp(x,w.originX,w.originX+w.width-1);
                    z=std::clamp(z,w.originZ,w.originZ+w.depth-1);
                    auto it=columns.find(w.column(x,z));
                    return it==columns.end()?baseHeight(x,z):it->second.bed;
                };
                // Compute contact and cooling from an immutable copy of the
                // footprint. The result must not depend on hash iteration order.
                std::unordered_map<int,Block> crust;
                const bool canCool=std::any_of(waterStyles.begin(),waterStyles.end(),[](const auto &n){
                    return n.enabled && n.lava && (n.cooling || n.crust || n.contact);
                });
                size_t cooled=0;
                if(canCool)for(const auto &[index,c]:columns) {
                    if(!(++cooled%4096))checkpoint(14,"分析岩浆冷却与临水边界");
                    const auto *style=styles.value(c.style);
                    if(!style||!style->lava||c.curtain<=c.bed)continue;
                    const int x=w.originX+index%w.width,z=w.originZ+index/w.width;
                    bool boundary=false;
                    if(style->contact)for(auto d:{QPoint(0,1),QPoint(0,-1),QPoint(1,0),QPoint(-1,0)}) {
                        if(!w.contains(x+d.x(),0,z+d.y()))continue;
                        const auto j=w.column(x+d.x(),z+d.y());
                        auto it=columns.find(j);
                        if(it!=columns.end() && it->second.curtain>it->second.bed) {
                            const auto &other=it->second;
                            if(!styles.value(other.style)->lava &&
                               std::max(c.bed,other.bed)<std::min(c.curtain,other.curtain))boundary=true;
                        } else if(w.heights[j]<std::min(c.curtain,w.seaLevel) && c.bed<w.seaLevel &&
                                  !(out->excludedSea && out->excludedSea->contains(x+d.x(),z+d.y())))boundary=true;
                    }
                    const double distance=c.flowDistance+(c.owner==style->id?
                        std::hypot(x-style->position.x(),z-style->position.z()):0.);
                    const double cold=style->cooling?std::clamp(distance*(100.+style->viscosity)/
                        (style->speed*double(style->cooling)),0.,1.):0.;
                    if(boundary)crust.emplace(index,block(style->contact==1?"minecraft:obsidian":"minecraft:cobblestone"));
                    else if(random01(x,z,w.seed+937u)<style->crust*.01+(1-style->crust*.01)*cold)
                        crust.emplace(index,block("minecraft:blackstone"));
                }
                auto fillColumn=[&](int index,int x,int z,int bed,int top) {
                    channels->top.emplace(index,short(top));
                    if (top>w.seaLevel || (out->excludedSea && out->excludedSea->contains(x,z)))
                        ++waterAreas[top-World::MinY];
                    const QRect column(x,z,1,1);
                    channels->bounds|=column;
                    const int page=(x-w.originX)/64+(z-w.originZ)/64*((w.width+63)/64);
                    channels->wetPages[page]|=column;
                    for (int h=bed+1;h<=top;++h) put(x,h,z,Water,true,false);
                };
                size_t shaded=0;
                for(auto &[index,c]:columns) {
                    const int x=w.originX+index%w.width,z=w.originZ+index/w.width;
                    const auto *source=styles.value(c.style);
                    const bool wet=c.curtain>c.bed;
                    // Keep the contact ring brushable even with a zero-width bank.
                    auto plan=(!wet && !source->bank) ? plans.cend() :
                              plans.constFind(wet?source->bedGraph:source->shoreGraph);
                    const auto edit=w.creation.bedEdits.constFind({x,z});
                    if (!c.side && plan!=plans.cend() && (edit==w.creation.bedEdits.cend() ||
                        edit->owner!=c.owner || edit->material.isEmpty())) {
                        if (!(++shaded%2048)) checkpoint(15,"计算河床和岸边材质");
                        const double dx=(ground(x+1,z)-ground(x-1,z))*.5;
                        const double dz=(ground(x,z+1)-ground(x,z-1))*.5;
                        const double slope=std::atan(std::hypot(dx,dz))*180/3.141592653589793;
                        PcgSample sample{double(x),double(z),double(c.bed),double(w.heights.base(index)),
                            slope,x-double(source->position.x()),z-double(source->position.z()),1.,uint32_t(w.seed)};
                        sample.gradientX=dx;
                        sample.gradientZ=dz;
                        sample.terrain=&w.heights.instances;
                        sample.channels=terrainChannelsAt(w.heights.instances,x,z,{});
                        sample.channels[4]=wet?0.:1.;
                        sample.region=regionAt(w.heights.instances,x,z,{});
                        plan->evaluateValues(sample,values);
                        for (size_t j=0;j<plan->instructions.size();++j) {
                            const auto &output=plan->instructions[j];
                            if (output.type!="output_surface") continue;
                            const auto &p=output.parameters;
                            const auto seed=uint32_t(w.seed)+uint32_t(j)*2654435761u+uint32_t(p["seed"].toInt());
                            const double mask=std::clamp(values[j],0.,1.);
                            if (p["probability"].toBool()?random01(x,z,seed+13)>=mask:mask<p["threshold"].toDouble(.5)) continue;
                            c.material=p["block"].toString("minecraft:stone");
                            const auto choices=p["alternatives"].toArray();
                            const double baseWeight=p["baseWeight"].toDouble();
                            double total=baseWeight;
                            for (const auto &alt:choices) total+=std::max(0.,alt.toObject()["weight"].toDouble(1));
                            double r=total*surfaceSelector(output,values,x,z,seed,p["patchSize"].toDouble())-baseWeight;
                            if(r>=0 && total>0)for (const auto &alt:choices) {
                                const auto candidate=alt.toObject();
                                const double weight=candidate["weight"].toDouble(1);
                                if(weight<=0)continue;
                                c.material=candidate["block"].toString();
                                if ((r-=weight)<0) break;
                            }
                            const int depth=surfaceDepth(output,values,std::clamp(p["depth"].toInt(3),1,64));
                            if (depth>1) {
                                const Block under=block(p["under"].toString("minecraft:dirt"));
                                for (int y=c.bed-1;y>c.bed-depth;--y) put(x,y,z,under);
                            }
                        }
                    }
                    if (c.curtain<=c.bed && c.material.isEmpty() && c.bed==w.heights[index]) continue;
                    out->heights[index]=c.bed;
                    // The bank uses the natural surface at its adjusted height.
                    if (!c.material.isEmpty()) {
                        c.block=block(c.material);
                        if (w.isAir(c.block) || c.block==Water) throw std::runtime_error("河床需要实体方块");
                        put(x,c.bed,z,c.block);
                        if (wet && !source->basin && (c.side || plan==plans.cend())) {
                            const auto *profile=source->useProfile?profiles.value(source->profileId):nullptr;
                            for(int layer=1;layer<source->bedLayers && c.bed-layer>World::MinY;++layer) {
                                const auto material=profile?profile->paint.value(c.band*16+layer):QString{};
                                put(x,c.bed-layer,z,material.isEmpty()?c.block:block(material));
                            }
                        }
                    }
                    if(wet && source->lava) {
                        c.fluidBlock=block("minecraft:lava[level=0]");
                        c.glow=uint8_t(source->glow);
                        out->hasMolten=true;
                        channels->lavaBounds|=QRect(x,z,1,1);
                        const auto solid=crust.find(index);
                        const int deposit=std::min(source->accretion,c.curtain-c.bed-1);
                        if(deposit>0) {
                            const auto rock=block("minecraft:blackstone");
                            for(int i=0;i<deposit;++i)put(x,++c.bed,z,rock);
                            out->heights[index]=c.bed;
                            c.block=rock;
                        }
                        for(int y=c.bed+1;y<=c.curtain;++y)
                            put(x,y,z,y==c.curtain && solid!=crust.end()?solid->second:c.fluidBlock,true,false);
                        if(solid!=crust.end()) {
                            c.block=solid->second;
                            out->heights[index]=c.bed=c.curtain;
                        }
                        continue;
                    }
                    if (c.curtain>c.bed) fillColumn(index,x,z,c.bed,c.curtain);
                }
                for (int y=World::MinY;y<World::MaxY;++y)
                    if (waterAreas[y-World::MinY]) channels->levels.push_back(y+1);
                auto &levels=channels->levels;
                std::stable_sort(levels.begin(),levels.end(),[&](int a,int b){
                    return waterAreas[a-1-World::MinY]>waterAreas[b-1-World::MinY];
                });
                if (levels.size()>12) levels.resize(12);
                if (!columns.empty()) {
                    if (WaterLayerCache::fits(*out))
                        channels->layer=std::make_shared<const WaterLayerCache>(w,*out,airPages);
                    out->channels=std::move(channels);
                }
            }
            if (!w.creation.roadEdges.empty()) {
                generateStructureRoads(w, *out, [&](const auto &p, const auto &node, const auto &blend, int overflow) {
                    place(p, false, 0, node, blend, overflow);
                }, [&]{checkpoint(18, "沿地形铺设道路结构");});
                size_t probes=0;
                for (const auto &[key,shoulder]:raised) {
                    const int x0=w.originX+key%w.width, z0=w.originZ+key/w.width;
                    const auto [pad,r]=shoulder;
                    // Skip the interior of wide, level strips.
                    bool interior=true;
                    for (int d:{-1,1,-w.width,w.width}) {
                        auto it=raised.find(key+d);
                        if (it==raised.end() || it->second.elevation<pad || it->second.radius<r) {
                            interior=false;
                            break;
                        }
                    }
                    if (interior) continue;
                    for (int dz=-r;dz<=r;++dz) for (int dx=-r;dx<=r;++dx) {
                        if ((++probes&4095)==0) {
                            checkpoint(18,"平滑道路边缘");
                            if (probes>64000000) throw std::runtime_error("道路宽度溢出计算量过大，请减小宽度或采样密度");
                        }
                        const int x=x0+dx,z=z0+dz,d2=dx*dx+dz*dz;
                        if (!d2 || d2>r*r || !w.contains(x,0,z)) continue;
                        const int index=w.column(x,z);
                        if (raised.contains(index) || channelOwns(index)) continue;
                        const int h=baseHeight(x,z);
                        if (h>=pad) continue;
                        const double t=1.-std::sqrt(double(d2))/(r+1.);
                        const int y=h+qRound((pad-h)*t*t*(3.-2.*t));
                        if (y<=h) continue;
                        auto existing=out->heights.find(index);
                        if (existing!=out->heights.end()) {
                            if (existing->second<y) existing->second=y;
                        } else {
                            if (out->heights.size()>=4000000) throw std::runtime_error("道路地形超出预算，请减小宽度溢出");
                            out->heights.emplace(index,y);
                        }
                    }
                }
            }
            // A lake can grow, split or disappear far from its seed. Compare
            // the resolved ground used by PCG, including removed columns and
            // equal-height columns that now suppress a material/scatter layer.
            if (!layerEdit && !terrainDirty.isEmpty() && w.generated) {
                const auto &old=w.generated->procedural ? *w.generated->procedural : *w.generated;
                // A level road can move its geometry without touching any
                // heights. Recheck collisions along the entire rerouted reach.
                terrainDirty |= reroutedRoadArea(w.creation,old.roadLines,out->roadLines);
                size_t comparisons=0;
                auto includeChanges=[&](const auto &a,const auto &b) {
                    for (const auto &[index,h]:a) {
                        if ((++comparisons&8191)==0) checkpoint(19,"比较地表变化");
                        const auto other=b.find(index);
                        if (other==b.end() || other->second!=h)
                            terrainDirty |= QRect(w.originX+index%w.width,w.originZ+index/w.width,1,1);
                    }
                };
                includeChanges(old.heights,out->heights);
                includeChanges(out->heights,old.heights);
                terrainDirty.adjust(-neighborRadius,-neighborRadius,neighborRadius,neighborRadius);
            }
            const bool localMaterials = !terrainDirty.isEmpty() && w.generated && w.generated->materialRuns;
            const QRect scatterDirty = terrainDirty; // Painting may expand this to whole 64x64 pages below.
            size_t columns=0,cachedSamples=0,scatterBudget=0,paintLayers=0;
            // Share untouched tiles. Recompute complete intersected tiles so
            // stale layers cannot survive a change to an output mask.
            if(localMaterials && !w.generated->paint.empty()) {
                int x=(terrainDirty.left()-w.originX)&~63,z=(terrainDirty.top()-w.originZ)&~63;
                int r=(terrainDirty.right()-w.originX)|63,b=(terrainDirty.bottom()-w.originZ)|63;
                terrainDirty=QRect(x+w.originX,z+w.originZ,r-x+1,b-z+1);
            }
            const auto cached = (reuseMaterials || localMaterials) && w.generated ? w.generated->materialRuns : nullptr;
            auto runs=std::make_shared<std::vector<GeneratedCreation::MaterialRun>>();
            out->materialRuns=cached && !localMaterials ? cached : runs;
            // Tiled paint is read beneath explicit cells. Keep the same
            // precedence for compact paint runs: a deep soil layer must not
            // refill a tunnel or bury the bridge approach, even on replay.
            const auto paintCell = [&](int x, int y, int z, Block value) {
                if (!out->geometryCells.empty() && w.contains(x,y,z) &&
                    out->geometryCells.contains(w.key(x,y,z))) return;
                put(x,y,z,value);
            };
            if(cached) {
                for(const auto &[key,tile]:w.generated->paint) {
                    QRect bounds(w.originX+(key%256)*64,w.originZ+(key/256)*64,64,64);
                    if(localMaterials && terrainDirty.intersects(bounds)) continue;
                    out->paint[key]=tile;
                    paintLayers+=tile->layers.size();
                }
                for (const auto &run : *cached) {
                    if (localMaterials && terrainDirty.contains(run.x, run.z)) continue;
                    if (localMaterials) runs->push_back(run);
                    for (int i = 0; i < run.depth; ++i)
                        paintCell(run.x, run.y - i, run.z, i ? run.under : run.surface);
                }
            }
            size_t surfaceArea=0;
            bool biomePaint=false, mappedPaint=false;
            for(auto &v:w.creation.volumes) if(v.enabled && v.visible) {
                auto g=std::find_if(w.creation.graphs.begin(),w.creation.graphs.end(),[&](auto &g){return g.id==v.graphId;});
                if(g!=w.creation.graphs.end() && g->enabled && std::any_of(g->nodes.begin(),g->nodes.end(),
                    [](auto &n){return n.type=="output_surface";})) {
                    for (const auto &node:g->nodes) {
                        biomePaint |= node.type=="output_surface" && node.parameters["biome"].toInt()>0;
                        mappedPaint |= node.type=="color_blocks";
                    }
                    auto rect=layerBounds(w,v).toAlignedRect().intersected({w.originX,w.originZ,w.width,w.depth});
                    if(!rect.isEmpty())surfaceArea+=size_t(rect.width())*rect.height();
                }
            }
            const bool tiled=mappedPaint || biomePaint || surfaceArea>250000 || (cached && !w.generated->paint.empty());
            // A dense surface lives outside voxel pages. Preserve object cells,
            // owner indices and reservations when only these paint tiles change.
            const bool canShare = (tiled || surfaceArea == 0) && w.generated && w.generated->procedural &&
                                  w.generated->materialRuns && w.generated->materialRuns->empty() &&
                                   !out->excludedSea && w.creation.waterNodes.empty() && w.creation.roadEdges.empty() && w.generated->roadLines.isEmpty() &&
                                  !w.generated->excludedSea && !w.generated->channels &&
                                  w.generated->procedural->heights.empty();
            bool probe = !layerEdit && canShare && !repaintOnly && localMaterials && !reuseMaterials &&
                         int64_t(scatterDirty.width()) * scatterDirty.height() <= 16384 &&
                         w.generated->footprintsComplete && w.generated->surfaceHoles.empty();
            QRect probeArea = scatterDirty;
            std::vector<GeneratedCreation::ScatterFootprint> targets;
            if (probe) {
                const auto &base = *w.generated->procedural;
                if (base.objects.size() != base.scatterPoints.size() || !base.entities.empty() ||
                    !base.blockEntities.empty() || base.objectCells.size() != base.cells.size())
                    probe = false;
                for (const auto &f : base.scatterFootprints)
                    if (f.bounds.intersects(scatterDirty)) {
                        if (f.owner < 0) { probe = false; break; }
                        probeArea = probeArea.united(f.bounds);
                    }
                if (int64_t(probeArea.width()) * probeArea.height() > 32768) probe = false;
                QRect influence = probeArea;
                if (probe) {
                    for (const auto &f : base.scatterFootprints) {
                        if (f.owner < 0) continue;
                        const auto &root = base.objects[f.owner].placement.position;
                        if (!probeArea.contains(int(root.x()), int(root.z()))) continue;
                        targets.push_back(f);
                        influence = influence.united(f.bounds);
                    }
                    if (targets.size() > 128) probe = false;
                    // A rejected neighbour might become admissible after lifting a
                    // tree. Use ordered replay in that case, including failed hits.
                    for (const auto &f : base.scatterFootprints)
                        if (f.owner < 0 && f.bounds.intersects(influence)) { probe = false; break; }
                }
            }
            // A probe is only valid if no placement's foundation or portal depends on the terrain.
            for (const auto &p : w.creation.presets) {
                const auto *a = assets.value(p.assetId);
                if (p.enabled && a && (a->placement != "place" || (!a->isOpen() && a->groundBlend != 0)))
                    probe = false;
            }
            struct Request { AssetPreset instance; int embed; };
            std::vector<Request> requests;
            std::shared_ptr<GeneratedCreation> shifted;
            auto updateContacts = [&]() -> bool {
                if (requests.size() != targets.size()) return false;
                if (targets.empty()) return true;
                const auto &base = *w.generated->procedural;
                auto next = std::make_shared<GeneratedCreation>(base);
                for (size_t i = 0; i < targets.size(); ++i) {
                    const auto &[bounds, owner] = targets[i];
                    const auto &request = requests[i];
                    auto &old = next->objects[owner].placement;
                    const int dy = int(request.instance.position.y() - old.position.y());
                    old.position.setY(request.instance.position.y());
                    if (old != request.instance) return false;
                    next->scatterPoints[owner] = old.position;
                    const auto r = bounds.intersected(QRect(w.originX,w.originZ,w.width,w.depth));
                    for (int cz=(r.top()-w.originZ)/16; cz<=(r.bottom()-w.originZ)/16; ++cz)
                        for (int cx=(r.left()-w.originX)/16; cx<=(r.right()-w.originX)/16; ++cx) {
                            const auto *page = base.objectCells.page(cz*w.chunksX()+cx);
                            if (!page) continue;
                            for (const auto &[key, id] : *page) {
                                if (id != size_t(owner)) continue;
                                int x,y,z;
                                w.decode(key,x,y,z);
                                y += dy;
                                if (!w.contains(x,y,z) || y == World::MinY ||
                                    y <= baseHeight(x,z) - request.embed || w.explicitOverride(w.key(x,y,z)))
                                    return false;
                                if (!dy) continue;
                                const auto dest = w.key(x,y,z);
                                const auto *other = base.objectCells.get(dest);
                                if (other && *other != id) return false;
                                for (const auto &box : reserved)
                                    if (box.contains(QVector3D(x,y,z))) return false;
                            }
                        }
                }
                // Previous cells remain immutable while writes detach only touched pages.
                for (const auto &[bounds, owner] : targets) {
                    const int dy = int(next->scatterPoints[owner].y() - base.scatterPoints[owner].y());
                    if (!dy) continue;
                    std::vector<std::pair<uint64_t,Block>> moved;
                    const auto r = bounds.intersected(QRect(w.originX,w.originZ,w.width,w.depth));
                    for (int cz=(r.top()-w.originZ)/16; cz<=(r.bottom()-w.originZ)/16; ++cz)
                        for (int cx=(r.left()-w.originX)/16; cx<=(r.right()-w.originX)/16; ++cx) {
                            const auto *page = base.objectCells.page(cz*w.chunksX()+cx);
                            if (!page) continue;
                            for (const auto &[key,id] : *page)
                                if (id == size_t(owner)) {
                                    int x,y,z;
                                    w.decode(key,x,y,z);
                                    moved.emplace_back(w.key(x,y+dy,z),base.cells.at(key));
                                    next->cells.erase(key);
                                    next->objectCells.erase(key);
                                    next->geometryCells.erase(key);
                                }
                        }
                    for (const auto &[key,value] : moved) {
                        if (next->geometryCells.contains(key)) return false;
                        next->cells[key] = value;
                        next->objectCells[key] = owner;
                        next->geometryCells[key] = 1;
                    }
                    shifted = next;
                }
                return true;
            };
            size_t savedRequests = 0;
            auto ordered=w.creation.volumes;
            std::stable_sort(ordered.begin(),ordered.end(),[](const auto &a,const auto &b){return a.priority<b.priority;});
            using Mark=GeneratedCreation::Mark;
            using Page=GeneratedCreation::MarkPage;
            auto &marks=out->scatterMarks;
            if(layerEdit && composited) {
                for(const auto &[key,page]:w.generated->scatterMarks) {
                    QRect tile(w.originX+(key%256)*64,w.originZ+(key/256)*64,64,64);
                    if(!terrainDirty.intersects(tile))marks.emplace(key,page);
                }
            }
            // Bound work and retention even for a very large selected shape.
            // An expanded or shifted footprint misses and captures fresh pages.
            if(!layerEdit || !tiled || int64_t(terrainDirty.width())*terrainDirty.height()>64*4096)
                singlePolygon.clear();
            if(!singlePolygon.isEmpty()) {
                const auto &last=w.generated->paintPrefix;
                if(last && last->volume==singlePolygon && last->area.contains(terrainDirty)) {
                    out->paintPrefix=last;
                    out->reusedSurfaceLayers=restorePaintPrefix(w,*out,terrainDirty);
                    paintLayers+=out->reusedSurfaceLayers;
                    if(paintLayers>335544320ull) throw std::runtime_error("地表叠层超过 3.35 亿条，请减少重复输出");
                }
            }
            const auto markAt=[&](int x,int z) {
                auto page=marks.find(GeneratedCreation::tileKey(x-w.originX,z-w.originZ));
                return page==marks.end()?Mark{}:(*page->second)[GeneratedCreation::tileIndex(x-w.originX,z-w.originZ)];
            };
            struct Foundation { const PcgVolume *v; PcgVolumeMask shape; QMatrix4x4 inverse; };
            std::vector<Foundation> foundations;
            for(const auto &v:ordered)if(v.enabled && v.visible && v.foundation) {
                auto g=libraryGraph(w.creation,v.graphId);
                if(g && g->enabled) foundations.push_back({&v,PcgVolumeMask(v),v.orientation().inverted()});
            }
            // Hydrology is shared by both passes and crosses paint pages. A
            // histogram, in contrast, belongs to its particular terrain binding.
            terrain::Grid sceneHeight;
            auto &sceneFieldsCache=out->fields;
            if(layerEdit)sceneFieldsCache=w.generated->fields;
            const auto fieldBudget=terrainMemoryBudget(physicalMemoryBytes(),15);
            const auto fieldSize=size_t(w.width)*w.depth;
            auto prepareField=[&](std::shared_ptr<const terrain::Grid> &saved,int plane,bool embedded,const QString &source) {
                if(saved && (plane!=6 || source==sceneFieldsCache.rankSource))return;
                saved.reset();
                auto result=std::make_shared<terrain::Grid>();
                auto &field=*result;
                if(fieldSize*32>fieldBudget)throw std::runtime_error("场景汇流与均衡超出内存预算，请减少场景面积");
                const bool rank=plane==6;
                if(rank)sceneFieldsCache.rankSource=source;
                const bool elevation=sceneHeight.empty();
                if(elevation)sceneHeight.resize(fieldSize);
                terrain::Grid wear,talus;
                bool hasWear=false,hasTalus=false;
                if(rank)for(const auto &i:w.heights.instances) {
                    if(i.libraryOnly || !i.enabled || (!source.isEmpty() && !i.matchesSource(source)))continue;
                    hasWear|=bool(i.material[3]);
                    hasTalus|=bool(i.material[5]);
                }
                if(hasWear)wear.resize(fieldSize);
                if(hasTalus)talus.resize(fieldSize);
                if(elevation || hasWear || hasTalus)for(int z=w.originZ;z<w.originZ+w.depth;++z) {
                    if(!(z&31))checkpoint(10,"采样场景高程与过程蒙版");
                    for(int x=w.originX;x<w.originX+w.width;++x) {
                        const auto k=w.column(x,z);
                        if(elevation)sceneHeight[k]=float(height(x,z)-World::MinY)/(World::MaxY-World::MinY);
                        if(!hasWear && !hasTalus)continue;
                        const auto values=terrainChannelsAt(w.heights.instances,x,z,source);
                        if(hasWear)wear[k]=float(values[12]);
                        if(hasTalus)talus[k]=float(values[14]);
                    }
                }
                const QJsonObject params{{"field",plane},{"wetModel",1},{"metersPerBlock",1.}};
                std::atomic_bool stop=false;
                QString why;
                field.resize(fieldSize);
                const terrain::Op op{w.width,w.depth,stop,params,[&](const char *name)->const terrain::Grid* {
                    if(hasWear && QByteArrayView(name)=="wear")return &wear;
                    if(hasTalus && QByteArrayView(name)=="talus")return &talus;
                    return nullptr;
                },&sceneHeight,nullptr,field,fieldBudget-6*fieldSize*sizeof(float),why,
                    World::MinY,World::MaxY,w.seaLevel,1.,1.,double(World::MaxY-World::MinY)};
                auto job=std::async(std::launch::async,[&] {
                    return terrain::colorFields(embedded?"quick_texture":"moisture",op,0);
                });
                try {
                    while(job.wait_for(std::chrono::milliseconds(50))!=std::future_status::ready)
                        checkpoint(10,rank?"均衡场景过程蒙版":"计算跨区场景湿度");
                } catch(...) {stop=true; throw;}
                if(!job.get() || !why.isEmpty())throw std::runtime_error(why.toStdString());
                saved=std::move(result);
            };
            for (int phase = 0; phase < 2; ++phase) {
                if (phase == 1 && canShare && repaintOnly) break;
                if (phase == 1 && !probe && localMaterials && !reuseMaterials && !repaintOnly &&
                    w.generated->procedural && int64_t(scatterDirty.width()) * scatterDirty.height() <= 1048576) {
                    // Manual placements reserve space before scatter and are
                    // applied afterwards. Retest every former rejection point
                    // and every current reservation, including moved boxes.
                    std::vector<QRect> boxes;
                    int64_t columns=0;
                    for (const auto &box:reserved) {
                        const QRect r=QRect(QPoint(int(std::floor(box.min.x())),int(std::floor(box.min.z()))),
                                            QPoint(int(std::ceil(box.max.x())),int(std::ceil(box.max.z()))))
                            .intersected(QRect(w.originX,w.originZ,w.width,w.depth));
                        if (r.isEmpty()) continue;
                        columns+=int64_t(r.width())*r.height();
                        if (columns>1048576) break;
                        boxes.push_back(r);
                    }
                    if (columns<=1048576) replay.prepare(w,scatterDirty);
                    if (replay.base) {
                        for (const auto &r:boxes) replay.changed(w,r);
                        for (const auto &p:replay.base->reservationWitnesses)
                            replay.changed(w,QRect(int(p.x()),int(p.z()),1,1));
                    }
                }
                // Removed winners can unblock a previously rejected candidate,
                // including one whose own root lies outside the edit.
                if (phase == 1 && replay.base)
                    for (const auto &r : replay.bounds)
                        if (!r.isEmpty() && r.intersects(scatterDirty)) replay.changed(w,r);
                auto first=ordered.cbegin();
                if(phase==0 && out->paintPrefix)
                    first=std::find_if(first,ordered.cend(),[&](const auto &v){return v.id==singlePolygon;});
                for(auto current=first;current!=ordered.cend();++current)
                    if (current->enabled && current->visible) {
                        const auto &volume=*current;
                        if(phase==0 && !singlePolygon.isEmpty() && !out->paintPrefix && volume.id==singlePolygon)
                            savePaintPrefix(w,*out,singlePolygon,terrainDirty);
                        auto graph = std::find_if(w.creation.graphs.begin(), w.creation.graphs.end(),
                                                  [&](auto &g) { return g.id == volume.graphId; });
                        if (graph == w.creation.graphs.end() || !graph->enabled)
                            continue;
                        PcgPlan plan;
                        if (!compileGraph(*graph, plan, error))
                            return {};
                        struct Output {
                            size_t index;
                            uint32_t seed;
                            int spacing;
                            double jitter,patchSize,patchStrength;
                        };
                        std::vector<Output> outputs;
                        for (size_t i = 0; i < plan.instructions.size(); ++i) {
                            const auto &n = plan.instructions[i];
                            if (n.type != (phase == 0 ? "output_surface" : "output_scatter"))
                                continue;
                            // An explicitly empty mapping leaves all earlier layers intact.
                            // Skip its entire output, including underfill and vegetation masks.
                            if (!scanPending && phase==0 && n.t>=0 && plan.instructions[n.t].emptyMapping())continue;
                            uint32_t hash = 2166136261u;
                            for (auto c :
                                 ((volume.seedDomain.isEmpty() ? volume.id : volume.seedDomain) + "/" + n.id)
                                     .toUtf8())
                                hash = (hash ^ uint8_t(c)) * 16777619u;
                            outputs.push_back({i, (volume.seed ^ hash)+uint32_t(n.parameters["seed"].toInt()),
                                               std::clamp(n.parameters["spacing"].toInt(12), 2, 128),
                                               n.parameters["jitter"].toDouble(.5),n.parameters["patchSize"].toDouble(),
                                               n.parameters["patchStrength"].toDouble(.75)});
                        }
                        const auto inverse = volume.orientation().inverted();
                        const auto footprint = layerBounds(w,volume);
                        int x0 = std::max(w.originX, int(std::floor(footprint.left()))),
                                  z0 = std::max(w.originZ, int(std::floor(footprint.top()))),
                                  x1 = std::min(w.originX + w.width, int(std::ceil(footprint.right()))),
                                  z1 = std::min(w.originZ + w.depth, int(std::ceil(footprint.bottom())));
                        const bool denseField = int64_t(x1-x0)*(z1-z0) >= 262144;
                        if (phase == 1 && probe) {
                            x0 = std::max(x0, probeArea.left()); z0 = std::max(z0, probeArea.top());
                            x1 = std::min(x1, probeArea.right()+1); z1 = std::min(z1, probeArea.bottom()+1);
                        }
                        if (phase == 0 && localMaterials) {
                            x0 = std::max(x0, terrainDirty.left()); z0 = std::max(z0, terrainDirty.top());
                            x1 = std::min(x1, terrainDirty.right() + 1); z1 = std::min(z1, terrainDirty.bottom() + 1);
                        }
                        if (x0 >= x1 || z0 >= z1)
                            continue;
                        if (outputs.empty() || (phase == 0 && cached && !localMaterials)) continue;
                        if(phase==0) {
                            columns+=size_t(x1-x0)*(z1-z0);
                            if(columns>536870912ull) throw std::runtime_error("地表范围累计超过两张 16K 地图，请减少重叠范围");
                        } else {
                            for(auto &o:outputs)
                                scatterBudget+=size_t((x1-x0)/o.spacing+2)*((z1-z0)/o.spacing+2);
                            if(scatterBudget>8388608) throw std::runtime_error("散点采样超过 838 万次，请增大采样格距");
                        }
                        const auto cachedList = phase == 1 && replay.base
                            ? replay.base->scatterLists.value(volume.id) : nullptr;
                        std::vector<std::vector<int>> candidates;
                        if (phase == 1) {
                            candidates.resize(z1 - z0);
                            for (const auto &o : outputs) {
                                int step = o.spacing;
                                QRect region(x0,z0,x1-x0,z1-z0);
                                if (cachedList) region &= scatterDirty;
                                if (region.isEmpty()) continue;
                                for (int gz = floorDiv(region.top(), step); gz <= floorDiv(region.bottom(), step); ++gz)
                                    for (int gx = floorDiv(region.left(), step); gx <= floorDiv(region.right(), step); ++gx) {
                                        const auto spot=scatterLocation(gx,gz,step,o.jitter,o.seed);
                                        const int x=spot.x(),z=spot.y();
                                        if (region.contains(x,z))
                                            candidates[z - z0].push_back(x);
                                    }
                            }
                            for (auto &row : candidates) {
                                std::sort(row.begin(), row.end());
                                row.erase(std::unique(row.begin(), row.end()), row.end());
                            }
                        }
                        HeightField without = w.heights;
                        bool bound = !volume.sourceId.isEmpty(), sourceEnabled = false;
                        if (bound) {
                            for (auto &i : without.instances)
                                if (i.matchesSource(volume.sourceId)) {
                                    sourceEnabled |= i.enabled && !i.libraryOnly;
                                    i.enabled = false;
                                }
                            if (std::none_of(without.instances.begin(), without.instances.end(),
                                             [&](auto &i) { return i.matchesSource(volume.sourceId); }))
                                throw std::runtime_error("PCG绑定的地貌实例不存在");
                            if (!sourceEnabled)
                                continue;
                        }
                        const bool useRegion=std::any_of(plan.instructions.begin(),plan.instructions.end(),
                            [](auto &n){return n.type=="region" || bool(n.subgraph);});
                        const bool sceneFields=std::any_of(plan.instructions.begin(),plan.instructions.end(),[](const auto &n){
                            return n.op==PcgInstruction::Op::SceneFeature || n.op==PcgInstruction::Op::SceneQuick || bool(n.subgraph);
                        });
                        bool useWet=false,useQuick=false,useRank=false,geometryFields=false;
                        auto dependencies=[&](auto &&self,const PcgPlan &part)->void {
                            for(const auto &node:part.instructions) {
                                if(node.subgraph)self(self,*node.subgraph);
                                useWet|=node.type=="scene_wetness";
                                useQuick|=node.type=="scene_quick" && node.value<0;
                                useRank|=node.type=="scene_quick" && node.b<0;
                                geometryFields|=node.op==PcgInstruction::Op::SceneFeature && node.args[0]>=4;
                            }
                        };
                        dependencies(dependencies,plan);
                        if(useWet)prepareField(sceneFieldsCache.wet,5,false,{});
                        if(useQuick)prepareField(sceneFieldsCache.quick,5,true,{});
                        if(useRank)prepareField(sceneFieldsCache.rank,6,true,volume.sourceId);
                        const bool useColor=std::any_of(plan.instructions.begin(),plan.instructions.end(),[](const auto &n){
                            return n.isColor() || n.type=="has_color" || n.type=="contribution" || bool(n.subgraph);
                        });
                        const bool needShore=std::any_of(plan.instructions.begin(),plan.instructions.end(),[](const auto &n){return n.type=="shore_distance";});
                        const bool constrained=std::any_of(plan.instructions.begin(),plan.instructions.end(),[](const auto &n){
                            return n.type=="color_blocks" && n.parameters["landformAware"].toBool();
                        });
                        const bool filterColors=std::any_of(plan.instructions.begin(),plan.instructions.end(),[](const auto &n){
                            return n.type=="color_blocks" && n.parameters["smoothRadius"].toInt()>0;
                        });
                        const bool useChannels=sceneFields || constrained ||std::any_of(plan.instructions.begin(),plan.instructions.end(),
                            [](auto &n){return n.type=="wetness" || n.type=="erosion" || n.type=="sediment" ||
                                n.type=="rockiness" || n.type=="riverbank" || n.type.startsWith("snow_") ||
                                n.type.startsWith("has_snow_") ||
                                n.type=="grass_weight" || n.type=="scree_weight" || n.type=="rock_weight" ||
                                n.type=="wear_mask" || n.type=="deposit_mask" || n.type=="talus_mask" ||
                                (n.type=="output_surface" && n.parameters["snowLayers"].toBool()) ||
                                bool(n.subgraph);});
                        const bool useSlope = sceneFields || std::any_of(plan.instructions.begin(),plan.instructions.end(),
                            [](const auto &n){return n.type=="cliff" || n.type=="snowline" || n.type=="meadow" ||
                                n.type=="slope" || n.type=="normal_y" || bool(n.subgraph);});
                        const bool useBase = std::any_of(plan.instructions.begin(),plan.instructions.end(),
                            [](const auto &n){return n.type=="base_height" || bool(n.subgraph);});
                        const bool mapRelief = constrained || filterColors || (useSlope &&
                            std::any_of(plan.instructions.begin(),plan.instructions.end(),[](const auto &n){
                                return n.op==PcgInstruction::Op::ColorBlocks;
                            }));
                        auto groundColumn = [&](int x,int z) -> SurfaceElevation {
                            // Preserve pre-channel slopes on the uncarved banks.
                            // Both paint and vegetation use the resolved road grade.
                            const int index=w.column(x,z);
                            if (sceneFields || !w.creation.roadEdges.empty()) {
                                auto it=out->heights.find(index);
                                if (it!=out->heights.end() && (sceneFields || !channelOwns(index)))
                                    return {double(it->second),it->second};
                            }
                            if(mapRelief)return surfaceElevation(w.heights,index);
                            const int h=baseHeight(x,z);
                            return {double(h),h};
                        };
                        const PcgVolumeMask volumeMask(volume);
                        auto computeSample = [&](int x, int z, auto &&column) -> PcgSample {
                                const int index = w.column(x,z);
                                const auto center = column(x,z);
                                const int h = center.block;
                                const auto local = inverse.map(QVector3D(x + .5f, h, z + .5f));
                                double mask = layerMask(w,volume,volumeMask,local,x,z);
                                if (mask <= 0)
                                    return {double(x), double(z), double(h), 0, 0, 0, 0, 0};
                                if (bound && volume.contributionOnly && volume.scope!="terrain") {
                                    double change = std::abs(int(w.heights[w.column(x, z)]) -
                                                             int(without[w.column(x, z)]));
                                    mask *= std::clamp(change, 0., 1.);
                                }
                                if (mask <= 0)
                                    return {double(x), double(z), double(h), 0, 0, 0, 0, 0};
                                PcgSample sample{double(x), double(z), double(h), useBase ? double(w.heights.base(index)) : 0.,
                                     0., local.x() - .5 - volume.min.x(), local.z() - .5 - volume.min.z(),
                                     mask, volume.seed, 1, nullptr};
                                if (useSlope) {
                                    sampleRelief(w,sample,x,z,center.level,column,mapRelief,sceneFields);
                                }
                                if(useColor)sampleAlbedo(w,sample,volume.sourceId);
                                if(sceneFields) {
                                    if(useWet)sample.sceneMoisture=(*sceneFieldsCache.wet)[index];
                                    if(useQuick)sample.quickMoisture=(*sceneFieldsCache.quick)[index];
                                    if(useRank)sample.processRank=(*sceneFieldsCache.rank)[index];
                                    if(!geometryFields)return sample;
                                    sample.edited=w.heights[index]!=w.heights.base(index) ||
                                        (w.heights.foundation && w.heights.foundation->heights.get(index)!=0);
                                    if(!sample.edited)for(const auto &i:w.heights.instances) {
                                        if(!i.edits || i.libraryOnly || !i.enabled || !w.heights.allowsTerrain(i,x,z))continue;
                                        double y,u,v,a;
                                        if(i.surface(x,z,y,u,v,a) && a>0 && std::abs(i.edits->sample(u,v))>.001) {
                                            sample.edited=1;break;
                                        }
                                    }
                                    sample.bed=channelOwns(index);
                                    auto isWater=[&](int wx,int wz){
                                        if(!w.contains(wx,0,wz))return false;
                                        if(out->channels) {
                                            const auto &map=out->channels->surface;
                                            auto pos=map.find(w.column(wx,wz));
                                            if(pos!=map.end())return pos->second.curtain>pos->second.bed;
                                        }
                                        return height(wx,wz)<=w.seaLevel;
                                    };
                                    sample.water=isWater(x,z);
                                    if(needShore) {
                                        for(int d=1;d<=64;++d)if(isWater(x-d,z)!=bool(sample.water) ||
                                            isWater(x+d,z)!=bool(sample.water) || isWater(x,z-d)!=bool(sample.water) ||
                                            isWater(x,z+d)!=bool(sample.water)){sample.shoreDistance=d;break;}
                                    }
                                    auto isRoad=[&](int wx,int wz){
                                        if(!w.contains(wx,0,wz))return false;
                                        int idx=w.column(wx,wz);
                                        return !channelOwns(idx) && (out->heights.contains(idx) ||
                                            out->geometryCells.contains(w.key(wx,height(wx,wz),wz)));
                                    };
                                    if(!w.creation.roadEdges.empty()) {
                                        sample.road=isRoad(x,z);
                                        if(!sample.road)for(int k=1;k<=3;++k)if(isRoad(x-k,z)||isRoad(x+k,z)||isRoad(x,z-k)||isRoad(x,z+k)) {
                                            sample.shoulder=1-(k-1)/3.;break;
                                        }
                                        for(int d=1;d<=24 && !sample.bridge && !sample.tunnel;++d){
                                            if(h+d<=World::MaxY && out->geometryCells.contains(w.key(x,h+d,z)) && !sample.bed)sample.bridge=1;
                                            if(h-d>=World::MinY && out->geometryCells.contains(w.key(x,h-d,z)) && !sample.bed)sample.tunnel=1;
                                        }
                                    }
                                    for(const auto &box:reserved)
                                        if(x>=box.min.x() && x<box.max.x() && z>=box.min.z() && z<box.max.z()){sample.foundation=1;break;}
                                    for(const auto &f:foundations) sample.foundation=std::max(sample.foundation,
                                        layerMask(w,*f.v,f.shape,f.inverse.map(QVector3D(x+.5f,h,z+.5f)),x,z));
                                }
                                return sample;
                        };
                        if (phase == 0) {
                            // Compile palette choices once. Resolve block IDs on first hit in
                            // the original raster order so parallel workers never mutate World.
                            struct Choice {
                                QString name;
                                double weight = 0;
                                std::optional<Block> resolved;
                                bool automatic = false;
                            };
                            struct Paint {
                                bool probability;
                                double threshold;
                                int depth;
                                int biome;
                                Choice under;
                                std::vector<Choice> top;
                                struct Mixture {
                                    std::vector<Choice> members;
                                    double total=0;
                                    int size=0;
                                };
                                std::vector<Mixture> mixtures;
                                double total = 0;
                                bool snowLayers = false;
                                bool sampleOnly = false;
                                const PcgInstruction *mapping=nullptr;
                                int group=0, rule=0, radius=0;
                                bool allowArtificial=false;
                                bool rgb=false, aware=false, resourceMatch=false;
                                std::vector<double> spread;
                                double preserve=32;
                                bool tableOrder=false;
                                double tableSmooth=.3;
                                std::vector<Habitat> habitatTypes;
                                std::vector<BlockTone> tones, sides;
                                std::vector<int> order;
                                std::vector<bool> natural;
                                double mix=0,patch=0;
                                uint32_t seed=0;
                            };
                            std::vector<Paint> paint;
                            for (const auto &o : outputs) {
                                const auto &p = plan.instructions[o.index].parameters;
                                Paint m{p["probability"].toBool(), p["threshold"].toDouble(.5),
                                        std::clamp(p["depth"].toInt(3),1,64),
                                        std::clamp(p["biome"].toInt(),0,5),
                                        {p["under"].toString("minecraft:dirt")},
                                        {{p["block"].toString("minecraft:stone")}}};
                                m.total=m.top[0].weight=p["baseWeight"].toDouble();
                                for (const auto &alt : p["alternatives"].toArray()) {
                                    const auto obj = alt.toObject();
                                    const double weight = std::max(0.,obj["weight"].toDouble(1));
                                    m.top.push_back({obj["block"].toString(), weight});
                                    m.total += weight;
                                }
                                m.snowLayers=p["snowLayers"].toBool();
                                const int t=plan.instructions[o.index].t;
                                if(t>=0 && plan.instructions[t].op==PcgInstruction::Op::ColorBlocks) {
                                    m.mapping=&plan.instructions[t];
                                    const auto &cfg=m.mapping->parameters;
                                    m.mix=cfg["blend"].toDouble();
                                    m.patch=cfg["patchSize"].toDouble();
                                    m.seed=uint32_t(cfg["seed"].toInt())^volume.seed;
                                    m.group=cfg["paletteGroup"].toInt();
                                    m.tableOrder=m.group==6 && cfg["wpOrder"].toBool();
                                    if(m.mapping->emptyMapping()) {
                                        // Only the private colour scan includes these outputs.
                                        m.sampleOnly=true;
                                        m.top.clear();
                                        paint.push_back(std::move(m));
                                        continue;
                                    }
                                    m.rule=paletteRule(cfg);
                                    // Legacy graphs excluded non-natural entries even with
                                    // naturalOnly off. Opt in by picking an explicit rule.
                                    m.allowArtificial=explicitHabitatRule(cfg) && !cfg["naturalOnly"].toBool(true);
                                    m.aware=cfg["landformAware"].toBool();
                                    m.rgb=cfg["metric"].toInt()==1;
                                    m.resourceMatch=cfg["metric"].toInt()==2;
                                    m.tableSmooth=cfg["wpStrength"].toDouble(.3);
                                    m.radius=cfg["smoothRadius"].toInt();
                                    m.preserve=cfg["preserveSlope"].toDouble(32);
                                    auto entries=paletteEntries(cfg);
                                    if(m.group) {
                                        m.top.clear();
                                        for(const QJsonValue entry:entries) {
                                            const auto row=entry.toObject();
                                            m.top.push_back({row["block"].toString(),row["weight"].toDouble(1),{},
                                                             row["autoMapped"].toBool()});
                                            auto &mixture=m.mixtures.emplace_back();
                                            mixture.size=row["mixtureSize"].toInt();
                                            for(const auto entryPart:row["mixture"].toArray()) {
                                                const auto part=entryPart.toObject();
                                                mixture.members.push_back({part["block"].toString(),part["weight"].toDouble()});
                                                mixture.total+=mixture.members.back().weight;
                                            }
                                        }
                                    }
                                    for(int j=0;j<int(m.top.size());++j) {
                                        const auto &name=m.top[j].name;
                                        const bool regional=terrainPalette(m.rule) && m.aware;
                                        if(m.resourceMatch) {
                                            const auto row=m.group?entries.at(j).toObject():QJsonObject{{"block",name}};
                                            const auto sample=materialTone(w,row);
                                            m.tones.push_back(BlockTone::from(sample.color));
                                            m.spread.push_back(sample.spread);
                                            if(regional)m.sides.push_back(BlockTone::from(materialTone(w,row,true).color));
                                        } else {
                                            const bool custom=m.group==6 && entries.at(j).toObject().contains("color");
                                            const QRgb c=custom?(0xff000000u|unsigned(entries.at(j).toObject()["color"].toInt())):surfaceTone(w,name);
                                            m.tones.push_back(BlockTone::match(c,m.rgb));
                                            if(regional)m.sides.push_back(custom?m.tones.back():BlockTone::match(surfaceTone(w,name,true),m.rgb));
                                        }
                                        m.habitatTypes.push_back(habitat(name,m.rule));
                                        m.order.push_back(j);
                                        m.natural.push_back(m.top[j].automatic || !cfg["naturalOnly"].toBool(true) ||
                                                            naturalSurface(name,legacyNaturalList(cfg),m.rule));
                                    }
                                    // Imported tables resolve ties by row, ordinary palettes by stable identity.
                                    if(!m.tableOrder)std::stable_sort(m.order.begin(),m.order.end(),[&](int a,int b){
                                        if(m.top[a].name!=m.top[b].name)return m.top[a].name<m.top[b].name;
                                        return entries.at(a).toObject()["color"].toInt(-1)<entries.at(b).toObject()["color"].toInt(-1);
                                    });
                                    if(std::none_of(m.natural.begin(),m.natural.end(),[](bool k){return k;}))
                                        throw std::runtime_error("颜色转方块没有可用的自然方块候选");
                                }
                                paint.push_back(std::move(m));
                            }
                            struct Hit { int x, z, h, output, choice, depth, eighths; uint8_t weight; QRgb baseColor; };
                            const int width = x1-x0;
                            std::vector<std::vector<float>> fields(plan.instructions.size());
                            int stripOrigin = 0;
                            // Re-evaluate a small halo from the input graph, independent of
                            // paint order, strip boundaries and other workers. Reuse rows.
                            struct ColorSample { QRgb color=0; float mask=0; int row=-1; bool edited=false; };
                            auto rows = [&](int begin,int end) {
                                std::vector<Hit> hits;
                                std::vector<double> values;
                                // Material slope is measured on the composed surface, before
                                // voxel rounding. Preserve the integer inputs of legacy PCG
                                // graphs, layer cutoffs and actual surface placement.
                                const int pad=filterColors?4:1; // radius <= 3 plus a gradient neighbour
                                const int rowsCached=2*pad+1,pitchCached=width+2*pad;
                                std::vector<SurfaceElevation> samples(size_t(pitchCached)*rowsCached);
                                auto row = [&](int z) {return samples.data() + (z-begin+pad)%rowsCached*pitchCached;};
                                auto fill = [&](int z) {
                                    auto *p = row(z);
                                    const int wz = std::clamp(z,w.originZ,w.originZ+w.depth-1);
                                    for (int x=x0-pad;x<x1+pad;++x)
                                        *p++ = groundColumn(std::clamp(x,w.originX,w.originX+w.width-1),wz);
                                };
                                auto column = [&](int x,int wz) {return row(wz)[x-x0+pad];};
                                auto ground = [&](int x,int wz) {return column(x,wz).block;};
                                auto angle = [&](int x,int z) {
                                    auto gradient = [&](int dx,int dz) {
                                        const int a=w.hasPartition(x-dx,z-dz), b=w.hasPartition(x+dx,z+dz);
                                        if(!a && !b)return 0.;
                                        return (column(x+b*dx,z+b*dz).level-column(x-a*dx,z-a*dz).level)/(a+b);
                                    };
                                    return std::atan(std::hypot(gradient(1,0),gradient(0,1)))*180/3.141592653589793;
                                };
                                std::vector<std::vector<ColorSample>> halos(paint.size());
                                std::vector<double> neighborValues;
                                std::vector<double> scores;
                                auto smoothColor=[&](int i,int x,int z,const PcgSample &s,double slope,QRgb c,double alpha) {
                                    const auto &m=paint[i];
                                    const int r=m.radius;
                                    const bool tableKernel=m.tableOrder && r==1;
                                    if(!r || (tableKernel?slope>m.preserve:slope>=m.preserve) || alpha<=0)return c;
                                    const int pitch=width+2*r;
                                    auto &halo=halos[i];
                                    if(halo.empty())halo.resize(size_t(pitch)*(2*r+1));
                                    const int center=w.column(x,z);
                                    const bool edited=w.heights[center]!=w.heights.base(center);
                                    auto blocked=[&](int a,int b,int h) {
                                        const int col=w.column(a,b);
                                        return h<=w.seaLevel || channelOwns(col) || out->heights.contains(col) ||
                                               (w.heights.foundation && w.heights.foundation->heights.get(col)) ||
                                               out->geometryCells.contains(w.key(a,h,b)) || w.overrides.get(w.key(a,h,b));
                                    };
                                    if(blocked(x,z,int(s.height)))return c;
                                    double total=tableKernel?1.-m.tableSmooth:1.;
                                    double sum[3]={total*qRed(c),total*qGreen(c),total*qBlue(c)};
                                    for(int dz=-r;dz<=r;++dz)for(int dx=-r;dx<=r;++dx) {
                                        if(!dx && !dz)continue;
                                        int a=x+dx,b=z+dz;
                                        if(!w.contains(a,0,b) || !w.hasPartition(a,b))continue;
                                        if(r>1 && (std::abs(dx)>1 || std::abs(dz)>1)) {
                                            bool crossing=false;
                                            const int steps=std::max(std::abs(dx),std::abs(dz));
                                            for(int step=1;step<steps;++step) {
                                                const int u=x+qRound(dx*double(step)/steps),v=z+qRound(dz*double(step)/steps);
                                                if(!w.hasPartition(u,v) || blocked(u,v,ground(u,v)) || angle(u,v)>=m.preserve ||
                                                   (w.heights[w.column(u,v)]!=w.heights.base(w.column(u,v)))!=edited) {crossing=true;break;}
                                            }
                                            if(crossing)continue;
                                        }
                                        auto &q=halo[((b-w.originZ)%(2*r+1))*pitch+a-x0+r];
                                        if(q.row!=b-w.originZ) {
                                            q={};
                                            q.row=b-w.originZ;
                                            if(blocked(a,b,ground(a,b)) || (!tableKernel && angle(a,b)>=m.preserve))continue;
                                            auto n=computeSample(a,b,column);
                                            if(n.mask<=0)continue;
                                            if(useRegion)n.region=regionAt(w.heights.instances,a,b,volume.sourceId);
                                            if(useChannels)n.channels=terrainChannelsAt(w.heights.instances,a,b,volume.sourceId);
                                            n.terrain=&w.heights.instances;
                                            n.sourceId=&volume.sourceId;
                                            n.parameters=&volume.overrides;
                                            plan.evaluateValues(n,neighborValues);
                                            const int slot=plan.instructions[outputs[i].index].t;
                                            if(neighborValues[slot]<0)continue;
                                            q.color=QRgb(neighborValues[slot]);
                                            q.mask=float(n.mask*(m.mapping->t<0?1.:std::clamp(neighborValues[m.mapping->t],0.,1.)));
                                            q.edited=w.heights[w.column(a,b)]!=w.heights.base(w.column(a,b));
                                        }
                                        if(!q.color || q.edited!=edited || q.mask<=0 || std::abs(q.mask-alpha)>.075)continue;
                                        const double delta=std::max({std::abs(qRed(c)-qRed(q.color)),
                                             std::abs(qGreen(c)-qGreen(q.color)),std::abs(qBlue(c)-qBlue(q.color))});
                                        const double weight=tableKernel?m.tableSmooth/8.:std::max(0.,1-delta/72.)/(1.+(dx*dx+dz*dz)/double(r*r));
                                        sum[0]+=weight*qRed(q.color);sum[1]+=weight*qGreen(q.color);sum[2]+=weight*qBlue(q.color);
                                        total+=weight;
                                    }
                                    if(total<=0)return c;
                                    return qRgb(qRound(sum[0]/total),qRound(sum[1]/total),qRound(sum[2]/total));
                                };
                                const int haloRows=useSlope || mapRelief ? pad : 0;
                                for(int z=begin-haloRows;z<begin+haloRows;++z)fill(z);
                                for (int z=begin; z<end; ++z) {
                                    fill(z+haloRows);
                                    for (int x=x0; x<x1; ++x) {
                                        if (!w.hasPartition(x,z)) continue;
                                        if (out->channels && out->heights.contains(w.column(x,z)) &&
                                            channelOwns(w.column(x,z))) continue;
                                        auto sample = computeSample(x,z,column);
                                        if (sample.mask <= 0) continue;
                                        if (useRegion) sample.region=regionAt(w.heights.instances,x,z,volume.sourceId);
                                        if (useChannels) sample.channels=terrainChannelsAt(w.heights.instances,x,z,volume.sourceId);
                                        sample.terrain=&w.heights.instances;
                                        sample.sourceId=&volume.sourceId;
                                        sample.parameters = &volume.overrides;
                                        plan.evaluateValues(sample, values, &fields,
                                                            size_t(z-stripOrigin)*width + (x-x0));
                                        for (int i=0; i<int(outputs.size()); ++i) {
                                            const auto &o = outputs[i];
                                            const auto &m = paint[i];
                                            const double value = std::clamp(values[o.index],0.,1.);
                                            if ((m.probability ? random01(x,z,o.seed+13)>=value : value<m.threshold)
                                                || random01(x,z,o.seed)>sample.mask) continue;
                                            // Reuse the baked snow surface. Never raise the terrain twice.
                                            int eighths=0;
                                            if(m.snowLayers) {
                                                eighths=sample.channels[7]?std::clamp(qRound(sample.channels[5]*8),0,512):0;
                                                if(!eighths)continue;
                                            }
                                            int which = 0;
                                            const auto &instruction=plan.instructions[o.index];
                                            if(m.mapping) {
                                                const double color=m.sampleOnly?
                                                    (m.mapping->value<0?sample.albedo:values[m.mapping->value]):values[instruction.t];
                                                if(color<0)continue;
                                                const double mask=m.mapping->t<0?1.:std::clamp(values[m.mapping->t],0.,1.);
                                                if(m.tableOrder ? mask<128./255. : mask<=0 || random01(x,z,m.seed+27)>=mask)continue;
                                                if(m.sampleOnly) {
                                                    hits.push_back({x,z,int(sample.height),i,0,0,0,0,QRgb(color)});
                                                    continue;
                                                }
                                                const double slope=useSlope?sample.slope:mapRelief?angle(x,z):0.;
                                                const auto target=BlockTone::match(smoothColor(i,x,z,sample,slope,QRgb(color),mask*sample.mask),m.rgb);
                                                const bool shore=m.aware && (sample.height<=w.seaLevel+2 || sample.channels[4]>.2 ||
                                                    sample.bed>0 || sample.channels[13]>.65);
                                                const bool regional=terrainPalette(m.rule) && m.aware;
                                                const double variation=regional && m.patch>0?
                                                    patchField(x,z,m.patch*2.5,m.seed+41)*2.-1.:0.;
                                                const auto habitatAt=regional?SurfaceHabitat(sample,m.rule,slope,shore,variation):SurfaceHabitat{};
                                                const double exposed=regional?std::clamp((slope-20.)/45.,0.,1.)*.45:0.;
                                                const bool mix=m.mix>0 && patchProbability(x,z,m.patch,m.seed+37)<m.mix;
                                                if(mix)scores.resize(m.top.size());
                                                double nearest=1e20;
                                                for(int j:m.order) {
                                                    if(mix)scores[j]=1e20;
                                                    if(!m.natural[j] || (m.top[j].weight<=0 && (m.group || j)))continue;
                                                    // Range markers tint visible material only, never its identity.
                                                    const auto &tone=m.tones[j];
                                                    // A mean between very different materials is only a good
                                                    // match from afar. Charge part of the close-up variance.
                                                    double distance=mappingDistance(target,tone,m.rgb,m.resourceMatch,m.aware && !regional);
                                                    if(m.resourceMatch)distance+=.45*m.spread[j];
                                                    if(regional) {
                                                        // Exposed sides are visible at grazing angles. Custom swatches
                                                        // describe the whole block and are never biome tinted.
                                                        distance=std::lerp(distance,m.resourceMatch?MaterialTone::cost(target,m.sides[j]):
                                                                           target.distance(m.sides[j]),exposed);
                                                        if(!m.rgb && !m.resourceMatch) {
                                                            const double dl=target.l-tone.l;
                                                            // Keep a coherent surface on coloured, sunlit terrain.
                                                            // An achromatic stone is not an adequate substitute for a
                                                            // lighter olive swatch just because its lightness is close.
                                                            const double da=target.a-tone.a,db=target.b-tone.b;
                                                            const double lightness=.35+.42*habitatAt.meadow;
                                                            distance+=(1.-exposed)*(.65*(da*da+db*db)-lightness*dl*dl);
                                                        }
                                                    }
                                                    if(m.aware) {
                                                        const auto type=m.habitatTypes[j];
                                                        const bool localRule=regional && type!=Habitat::Snow && type!=Habitat::Sand &&
                                                                             type!=Habitat::Other;
                                                        const double cost=localRule?habitatAt.cost(type):
                                                            ((m.allowArtificial || m.top[j].automatic) && type==Habitat::Other)?0.:
                                                            habitatCost(type,m.rule,slope,sample.channels[9],sample.channels[14],
                                                                sample.channels[12],sample.channels[13],sample.channels[6],shore);
                                                        if(cost>=1)continue;
                                                        distance+=cost*(m.rgb?3.:.9);
                                                    }
                                                    if(mix)scores[j]=distance;
                                                    if(distance<nearest){nearest=distance;which=j;}
                                                }
                                                if(nearest>=1e20)continue;
                                                if(mix) {
                                                    // Relative excess shrinks with blend, even when the closest
                                                    // candidate itself is a poor match. Capping the window avoids
                                                    // occasional outliers from a very heavy, unrelated colour.
                                                    const double scale=m.rgb?3.:1.;
                                                    const double window=m.mix*(.0025*scale+std::min(.009*scale,nearest*.8));
                                                    double total=0;
                                                    for(int j:m.order) {
                                                        // Two distant colours can be equally wrong. Do not
                                                        // randomly alternate them across a flat target.
                                                        const double gap=scores[j]-nearest+(m.resourceMatch?
                                                            .25*MaterialTone::cost(m.tones[j],m.tones[which]):0.);
                                                        const double falloff=gap<window?1.-gap/window:0.;
                                                        const double weight=m.top[j].weight;
                                                        scores[j]=(weight>0?weight:1.)*falloff*falloff;
                                                        total+=scores[j];
                                                    }
                                                    double draw=total*patchProbability(x,z,m.patch,m.seed+101);
                                                    for(int j:m.order)if((draw-=scores[j])<0){which=j;break;}
                                                }
                                            } else if (m.total > 0) {
                                                double r = surfaceSelector(instruction,values,x,z,o.seed,o.patchSize)*m.total;
                                                for (int j=0; j<int(m.top.size()); ++j) {
                                                    if(m.top[j].weight<=0)continue;
                                                    which=j;
                                                    if((r-=m.top[j].weight)<0)break;
                                                }
                                            }
                                            const int depth=eighths?(eighths+7)/8:surfaceDepth(instruction,values,m.depth);
                                            hits.push_back({x,z,int(sample.height),i,which,depth,eighths,uint8_t(qRound(255*value*sample.mask)),m.mapping?QRgb(values[instruction.t]):0u});
                                        }
                                    }
                                }
                                return hits;
                            };
                            auto commit = [&](const std::vector<Hit> &hits) {
                                auto resolve = [&](Choice &choice) {
                                    if (!choice.resolved) choice.resolved = block(choice.name);
                                    return *choice.resolved;
                                };
                                auto recordColor = [&](int x,int z,int offset,QRgb color) -> GeneratedCreation::PaintTile & {
                                    auto &tile=out->paint[GeneratedCreation::tileKey(x-w.originX,z-w.originZ)];
                                    if(!tile)tile=std::make_shared<GeneratedCreation::PaintTile>();
                                    if(color && tile->baseColors.empty())tile->baseColors.resize(4096);
                                    if(!tile->baseColors.empty())tile->baseColors[offset]=color;
                                    return *tile;
                                };
                                for (const auto &[x,z,h,index,which,depth,eighths,weight,baseColor] : hits) {
                                    auto &m = paint[index];
                                    if(m.sampleOnly) {
                                        recordColor(x,z,GeneratedCreation::tileIndex(x-w.originX,z-w.originZ),baseColor);
                                        continue;
                                    }
                                    if(composited) {
                                        auto &page=marks[GeneratedCreation::tileKey(x-w.originX,z-w.originZ)];
                                        if(!page)page=std::make_shared<Page>();
                                        auto &mark=(*page)[GeneratedCreation::tileIndex(x-w.originX,z-w.originZ)];
                                        mark.weight=weight;
                                        if(volume.excludeVegetation)mark.exclude=255;
                                    }
                                    const Block under=eighths?block("minecraft:snow_block"):resolve(m.under);
                                    Choice *selected=&m.top[which];
                                    if(!eighths && !m.mixtures.empty() && !m.mixtures[which].members.empty()) {
                                        auto &mixture=m.mixtures[which];
                                        double draw=mixtureDraw(x,z,mixture.size,m.seed+317)*mixture.total;
                                        selected=&mixture.members.back();
                                        for(auto &part:mixture.members)if((draw-=part.weight)<0){selected=&part;break;}
                                    }
                                    const Block top=!eighths?resolve(*selected):eighths%8==0?under:
                                        block(QString("minecraft:snow[layers=%1]").arg(eighths%8));
                                    if (tiled) {
                                        if (++paintLayers>335544320ull) throw std::runtime_error("地表叠层超过 3.35 亿条，请减少重复输出");
                                        const int offset=GeneratedCreation::tileIndex(x-w.originX,z-w.originZ);
                                        auto &tile=recordColor(x,z,offset,baseColor);
                                        if (m.biome && (x&3)==2 && (z&3)==2)
                                            tile.biomes[(((z-w.originZ)&63)>>2)*16+(((x-w.originX)&63)>>2)] = uint8_t(m.biome);
                                        auto &head=tile.heads[offset];
                                        tile.layers.push_back({int16_t(h),int16_t(depth),top,under,head});
                                        head=uint32_t(tile.layers.size());
                                    } else {
                                        runs->push_back({x,h,z,depth,top,under});
                                        for (int y=h;y>h-depth;--y) paintCell(x,y,z,y==h?top:under);
                                    }
                                }
                            };
                            // Bounded strips limit peak scratch space and cancellation latency.
                            const int workers = std::clamp(int(std::thread::hardware_concurrency())-2,1,12);
                            const int strip = std::clamp(1048576/(width*int(outputs.size())),1,256);
                            for (int z=z0; z<z1; z+=strip) {
                                checkpoint(10+(z-z0)*70/(z1-z0),"计算地表字段");
                                const int last = std::min(z1,z+strip);
                                stripOrigin = z;
                                // At most eight fields per strip. Other nodes, sparse
                                // sampling and device failures use the CPU evaluator.
                                if (denseField) {
                                    int remaining=8;
                                    for (size_t j=0;j<fields.size() && remaining;++j) {
                                        const auto &n=plan.instructions[j];
                                        if (n.op!=PcgInstruction::Op::Perlin || n.args[0]<1) continue;
                                        --remaining;
                                        fields[j].resize(size_t(width)*(last-z));
                                        const uint32_t seed=volume.seed+uint32_t(int64_t(n.args[4]));
                                        if (!computePerlin({x0,z,width,last-z,1,1,float(1/n.args[0]),
                                                            2,.5f,seed,uint32_t(n.args[1])},fields[j].data()))
                                            fields[j].clear();
                                    }
                                }
                                // Small repaints can still evaluate several expensive colour graphs.
                                // Keep the original strip size for full builds and simple masks.
                                const int batch=layerEdit && (sceneFields || mapRelief || useColor) ? 1536 : 8192;
                                const int count = std::min({workers,last-z,std::max(1,(last-z)*width/batch)});
                                if (count == 1) commit(rows(z,last));
                                else {
                                    std::vector<std::future<std::vector<Hit>>> jobs;
                                    jobs.reserve(count);
                                    for (int n=0;n<count;++n)
                                        jobs.push_back(std::async(std::launch::async, rows,
                                            z+(last-z)*n/count,z+(last-z)*(n+1)/count));
                                    for (auto &job : jobs) job.wait();
                                    for (auto &job : jobs) commit(job.get());
                                }
                                out->evaluatedSurfaceColumns += uint64_t(last-z)*width;
                            }
                            continue;
                        }
                        std::vector<double> values;
                        auto list = std::make_shared<GeneratedCreation::ScatterList>();
                        auto submit = [&](const AssetPreset &p, int embed,
                                          const GeneratedCreation::ScatterFootprint *oldFootprint) {
                            const size_t slot = out->scatterFootprints.size();
                            if (oldFootprint && oldFootprint->owner < 0 && out->footprintsComplete &&
                                !replay.regeneratedAssets.contains(p.assetId) &&
                                slot < 200000 && replay.skipRejected(w, oldFootprint->bounds)) {
                                out->scatterFootprints.push_back(*oldFootprint);
                            } else {
                                const bool retained = replay.keep(w, *out, p);
                                if (retained || place(p, true, embed, volume.id)) {
                                    out->scatterPoints.push_back(p.position);
                                    if (!retained && replay.base && out->footprintsComplete)
                                        replay.changed(w, out->scatterFootprints.back().bounds);
                                } else if (oldFootprint && oldFootprint->owner >= 0)
                                    replay.changed(w,oldFootprint->bounds);
                            }
                            // Ignore/cave graphs and over-budget lists use ordinary replay.
                            if (list && (++savedRequests > 200000 || !out->footprintsComplete ||
                                         out->scatterFootprints.size() != slot+1)) list.reset();
                            if (list) list->push_back({p,embed,slot});
                        };
                        size_t cursor = 0;
                        auto drain = [&](int z, int x) {
                            while (cachedList && cursor < cachedList->size()) {
                                if ((cursor&2047)==0) checkpoint(70,"复用植被分布");
                                const auto &req = cachedList->at(cursor);
                                const auto &pos = req.placement.position;
                                if (pos.z() > z || (pos.z() == z && pos.x() >= x)) break;
                                ++cursor;
                                if (!scatterDirty.contains(int(pos.x()),int(pos.z())))
                                    submit(req.placement,req.embed,&replay.base->scatterFootprints.at(req.footprint));
                            }
                        };
                        auto sampleCache = std::make_shared<GeneratedCreation::ScatterSamples>();
                        if (phase == 1 && !cachedList && !scatterDirty.isEmpty() && w.generated) {
                            const auto old = w.generated->scatterSamples.value(volume.id);
                            if (old) *sampleCache = *old;
                        }
                        cachedSamples += sampleCache->size();
                        for (int z = z0; z < z1; ++z) {
                            checkpoint(10 + (z - z0) * 70 / std::max(1, z1 - z0),
                                       phase == 0 ? "计算地表字段" : "计算植被分布");
                            drain(z,x0);
                            const int count = int(candidates[z - z0].size());
                            for (int k = 0; k < count; ++k) {
                                const int x = candidates[z - z0][k];
                                drain(z,x);
                                if (!w.hasPartition(x,z)) continue;
                                const int index = w.column(x, z);
                                const auto oldSample = sampleCache->find(index);
                                const bool reuse = !scatterDirty.contains(x,z) && oldSample != sampleCache->end();
                                if (!reuse) ++out->sampledScatterColumns;
                                auto sample = reuse ? oldSample->second : computeSample(x,z,groundColumn);
                                if (phase == 1 && (oldSample != sampleCache->end() || cachedSamples < 200000)) {
                                    if (oldSample == sampleCache->end()) ++cachedSamples;
                                    (*sampleCache)[index] = sample;
                                }
                                const int h = int(sample.height); const double mask = sample.mask;
                                if (mask <= 0) continue;
                                if (useRegion) sample.region=regionAt(w.heights.instances,x,z,volume.sourceId);
                                if(useChannels) sample.channels=terrainChannelsAt(w.heights.instances,x,z,volume.sourceId);
                                sample.terrain=&w.heights.instances;
                                sample.sourceId=&volume.sourceId;
                                sample.parameters = &volume.overrides;
                                if(composited) {
                                    const auto mark=markAt(x,z);
                                    sample.finalWeight=mark.weight/255.;
                                    sample.excluded=mark.exclude/255.;
                                    if(mark.exclude)continue;
                                }
                                plan.evaluateValues(sample, values);
                                for (const auto &output : outputs) {
                                    auto &n = plan.instructions[output.index];
                                    auto &p = n.parameters;
                                    double value = std::clamp(values[output.index], 0., 1.);
                                    uint32_t seed = output.seed;
                                    if (n.type == "output_scatter") {
                                        int spacing = output.spacing;
                                        int gx = floorDiv(x, spacing), gz = floorDiv(z, spacing);
                                        const auto spot=scatterLocation(gx,gz,spacing,output.jitter,seed);
                                        if (x != spot.x() || z != spot.y() || h <= w.seaLevel || out->heights.contains(w.column(x,z)))
                                            continue;
                                        if(output.patchSize>0 && output.patchStrength>0)
                                            value*=std::lerp(1.,patchField(x,z,output.patchSize,seed+23),output.patchStrength);
                                        if (random01(gx, gz, seed + 11) >=
                                                value * mask * std::clamp(p["density"].toDouble(.5), 0., 1.))
                                            continue;
                                        QString id = p["assetId"].toString();
                                        auto weighted = p["assets"].toArray();
                                        double total = 0;
                                        for (auto a : weighted)
                                            total += std::max(0., a.toObject()["weight"].toDouble(1));
                                        if (total > 0) {
                                            double r = (n.t>=0?selectorValue(values[n.t]):random01(gx, gz, seed + 13)) * total;
                                            for (auto a : weighted) {
                                                auto o = a.toObject();
                                                const double weight=o["weight"].toDouble(1);
                                                if(weight<=0)continue;
                                                id = o["id"].toString();
                                                if ((r-=weight)<0)break;
                                            }
                                        }
                                        if (id.isEmpty())
                                            continue;
                                        AssetPreset instance;
                                        instance.assetId = id;
                                        const int embed = std::clamp(p["embed"].toInt(), 0, 64);
                                        instance.position = {float(x), float(h + 1 - embed), float(z)};
                                        instance.rotation.setY(p["rotation"].toBool(true)
                                                                   ? int(random01(gx, gz, seed + 17) * 4) *
                                                                         90.f
                                                                   : 0);
                                        int low = std::clamp(p["minScale"].toInt(1), 1, 8),
                                            high = std::clamp(p["maxScale"].toInt(1), low, 8);
                                        float scale =
                                            float(low + int(random01(gx, gz, seed + 19) * (high - low + 1)));
                                        instance.scale = {scale, scale, scale};
                                        instance.id = volume.id + "/" + n.id + "/" + QString::number(x) +
                                                      "/" + QString::number(z);
                                        if (probe) {
                                            requests.push_back({std::move(instance), embed});
                                            continue;
                                        }
                                        submit(instance,embed,nullptr);
                                    }
                                }
                            }
                        }
                        drain(z1,x0);
                        if (!probe && list) out->scatterLists[volume.id] = std::move(list);
                        if (phase == 1) out->scatterSamples[volume.id] = std::move(sampleCache);
                    }
                if (phase == 1 && probe && !updateContacts()) {
                    // Changed membership or interaction: replay in original order.
                    probe = false;
                    shifted.reset();
                    out->scatterSamples.clear();
                    scatterBudget = cachedSamples = 0;
                    --phase;
                }
            }
            // Cache global grids only while their retained size is affordable.
            // A cache miss recomputes the entire watershed, never a clipped one.
            const auto retainedFields=fieldSize*sizeof(float)*(bool(sceneFieldsCache.wet)+
                bool(sceneFieldsCache.quick)+bool(sceneFieldsCache.rank));
            if(retainedFields>std::min<size_t>(fieldBudget/3,256ull<<20))sceneFieldsCache={};
            replay.restore(*out, [&]{checkpoint(85, "复用未受影响的植被");});
            // The previous scene may have manual placements over its generated
            // layer. Only reuse geometry from an unobstructed scatter pass.
            // The mesh replay index contains only scatter footprints. A mixed
            // pass must still gather newly generated road objects from cells.
            if (replay.base && w.creation.presets.empty() && out->objects.size()==out->scatterPoints.size()) {
                out->replaySource = replay.base->objectIdentity;
                out->replayOwners = std::move(replay.remap);
            }
            // Plain place assets have immutable shapes for a given placement.
            if (replay.base && out->replaySource && out->objects.size() == replay.base->objects.size() &&
                std::equal(out->objects.begin(),out->objects.end(),replay.base->objects.begin(),
                           [](const auto &a,const auto &b){
                               return a.ownerId == b.ownerId && a.placement == b.placement;
                           }))
                out->objectIdentity = replay.base->objectIdentity;
            if (canShare && (repaintOnly || probe)) {
                auto old = w.generated;
                auto replacePaint = [&](const auto &previous) {
                    auto next = std::make_shared<GeneratedCreation>(*previous);
                    next->paint = out->paint;
                    next->paintPrefix.reset();
                    next->reusedSurfaceLayers=0;
                    next->fields = out->fields;
                    next->scatterMarks = out->scatterMarks;
                    next->compositeMarks = out->compositeMarks;
                    next->materialRuns = out->materialRuns;
                    next->evaluatedSurfaceColumns = out->evaluatedSurfaceColumns;
                    next->sampledScatterColumns = out->sampledScatterColumns;
                    for (auto it = out->scatterSamples.cbegin(); it != out->scatterSamples.cend(); ++it)
                        next->scatterSamples.insert(it.key(), it.value());
                    return next;
                };
                if (!shifted) {
                    auto result = replacePaint(old);
                    recordPoses(*result);
                    result->procedural = replacePaint(old->procedural);
                    checkpoint(100, "已复用结构与植被");
                    return result;
                }
                out = replacePaint(shifted);
                out->geometryIdentity = std::make_shared<const char>(0);
                out->objectIdentity = std::make_shared<const char>(0);
                out->replaySource.reset();
                out->replayOwners.clear();
                out->scatterLists.clear();
            } else
                // Replayed object pages contain solids only. Every air write
                // goes through put(), including the recomputed cave interiors.
                for (int id:airPages) collectHoles(w,*out,id);
            out->procedural = std::make_shared<const GeneratedCreation>(*out);
        }
        placingManual = true;
        for (auto &p : w.creation.presets)
            if (p.enabled)
                place(p, false);
    } catch (const std::exception &e) {
        error = QString::fromUtf8(e.what());
        return {};
    }
    std::erase_if(out->surfaceHoles, [&](const QRect &r) {
        return out->placementPages.contains((r.y() - w.originZ) / 16 * w.chunksX() +
                                            (r.x() - w.originX) / 16);
    });
    for (const int id : out->placementPages)
        collectHoles(w, *out, id);
    recordPoses(*out);
    if (progress)
        progress(100, "创作结果完成");
    return out;
}
std::shared_ptr<const GeneratedCreation> generateCreation(World &w, QString &error,
        const CreationProgress &progress, bool reuseMaterials, bool reuseScatter, QRect terrainDirty,
        const CreationState *previousLayers) {
    return generateCreationImpl(w,error,progress,reuseMaterials,reuseScatter,terrainDirty,previousLayers,false);
}
namespace mapping_scan {
std::shared_ptr<const GeneratedCreation> generateColors(World &copy,QString &error,const CreationProgress &progress) {
    return generateCreationImpl(copy,error,progress,false,false,{},nullptr,true);
}
} // namespace mapping_scan
} // namespace wb
