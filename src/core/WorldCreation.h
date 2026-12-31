#pragma once
#include "VoxelPages.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QColor>
#include <QMap>
#include <QMatrix4x4>
#include <QRect>
#include <QString>
#include <QVector3D>
#include <cstdint>
#include <cmath>
#include <algorithm>
#include <array>
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace wb {

// The creation graph is intentionally a small, typed, deterministic subset of
// UE/Houdini PCG. It is a data model first: the same graph is evaluated by the
// preview, export and MCP paths, and unknown node types remain diagnosable.
struct PcgNode {
    QString id;
    QString type;
    QJsonObject parameters;
    bool operator==(const PcgNode &) const = default;
};
struct PcgConnection {
    QString fromNode, fromPort, toNode, toPort;
    bool operator==(const PcgConnection &) const = default;
};
struct PcgGraph {
    QString id, name = "未命名 PCG 图";
    int version = 1;
    bool enabled = true;
    std::vector<PcgNode> nodes;
    std::vector<PcgConnection> connections;
    QStringList diagnostics;
    bool surfaceMaterial = false;
    bool validate(QString &error) const;
    double evaluate(double x, double z, double height, double slope, uint32_t seed,
                    QString *error = nullptr) const;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonObject &, PcgGraph &, QString &error);
    bool operator==(const PcgGraph &) const = default;
};

struct PcgVolume {
    QString id, name = "PCG 范围";
    QString graphId;
    QVector3D min{-32, 0, -32}, max{32, 128, 32};
    float transition = 8.f;
    uint32_t seed = 1;
    bool enabled = true, visible = true;
    QString sourceId;
    bool contributionOnly = true;
    QJsonObject overrides;
    QVector3D rotation;
    QString seedDomain; // Preserve random field identity when separating a legacy mixed graph.
    // Normalized local XZ. Empty keeps legacy boxes on their original fast path.
    // The same contour applies at min.y and max.y and follows the instance transform.
    static constexpr size_t MaxPolygonPoints = 256;
    std::vector<QPointF> polygon;
    // Keep the authored contour intact when switching to a dynamic footprint.
    QString scope="polygon";
    double strength=1, falloff=1;
    int priority=0;
    bool excludeVegetation=false, foundation=false;
    bool validScope() const {
        return (scope=="polygon" || (scope=="scene" && sourceId.isEmpty()) ||
                (scope=="terrain" && !sourceId.isEmpty())) && strength>=0 && strength<=1 &&
               falloff>=.1 && falloff<=10 && priority>=-10000 && priority<=10000;
    }
    double opacityAt(double coverage) const {
        return strength*(falloff==1 ? coverage : std::pow(std::clamp(coverage,0.,1.),falloff));
    }
    std::vector<QPointF> polygonPoints() const; // Unrotated world coordinates, including box corners.
    bool setPolygon(const std::vector<QPointF> &points, QString &error);
    bool validPolygon(QString &error) const;
    QRectF footprint() const;
    QMatrix4x4 orientation() const; // Rotate world-aligned min/max around their midpoint.
    bool operator==(const PcgVolume &) const = default;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonObject &, PcgVolume &, QString &error);
};

// Prepared once per volume, shared by the graph preview and generation workers.
// Sample in unrotated coordinates, after applying the inverse instance pose.
class PcgVolumeMask {
    struct Edge {
        QPointF start, delta;
        double endZ, invLength2, left, right;
    };
    QVector3D lo, hi;
    double fade, rowScale = 0;
    std::vector<Edge> edges;
    std::vector<std::vector<size_t>> bands;
    size_t band(double z) const;
    double polygonWeight(double x, double z) const;

  public:
    explicit PcgVolumeMask(const PcgVolume &volume);
    double sample(const QVector3D &local) const {
        if (local.x() < lo.x() || local.x() >= hi.x() || local.z() < lo.z() || local.z() >= hi.z() ||
            local.y() < lo.y() || local.y() >= hi.y())
            return 0;
        double t;
        if (!edges.empty())
            t = polygonWeight(local.x(), local.z());
        else {
            if (fade <= 0) return 1;
            t = std::clamp(std::min({local.x() - double(lo.x()), double(hi.x()) - local.x(),
                                     local.z() - double(lo.z()), double(hi.z()) - local.z()}) / fade,
                           0., 1.);
        }
        return t * t * (3 - 2 * t);
    }
};

struct StructureBlock {
    int x = 0, y = 0, z = 0;
    QString state = "minecraft:air";
    QByteArray nbt;
    bool operator==(const StructureBlock &) const = default;
};
// Imported voxel data is shared by immutable world/history snapshots. Editing
// metadata never duplicates millions of block strings.
template <class T> class SharedValues {
    std::shared_ptr<std::vector<T>> data_ = std::make_shared<std::vector<T>>();
    void detach() {
        if (data_.use_count() != 1)
            data_ = std::make_shared<std::vector<T>>(*data_);
    }

  public:
    size_t size() const { return data_->size(); }
    bool empty() const { return data_->empty(); }
    auto begin() const { return data_->cbegin(); }
    auto end() const { return data_->cend(); }
    const T &operator[](size_t i) const { return (*data_)[i]; }
    void clear() { data_ = std::make_shared<std::vector<T>>(); }
    void reserve(size_t n) {
        detach();
        data_->reserve(n);
    }
    void push_back(T value) {
        detach();
        data_->push_back(std::move(value));
    }
    const void *identity() const { return data_.get(); }
    bool operator==(const SharedValues &o) const { return data_ == o.data_ || *data_ == *o.data_; }
};
struct StructureEntity {
    QVector3D position;
    QByteArray nbt;
    bool operator==(const StructureEntity &) const = default;
};
struct StructureModifier {
    QString id, type = "array";
    bool enabled = true, relative = true, constant = false;
    int count = 2;
    QVector3D relativeOffset{1, 0, 0}, constantOffset;
    QString axis = "x";
    int thickness = 1;
    bool shell() const { return type == "hollow" || type == "frame"; }
    bool operation() const { return type == "subtract" || type == "replace"; }
    bool operator==(const StructureModifier &) const = default;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonObject &, StructureModifier &, QString &);
};
struct StructurePart {
    QString id, name;
    QString shape;
    QVector3D shapeSize;
    bool shapeHollow = false, editOperation = false;
    bool shapeFrame = false;
    int shapeStepDepth = 2;
    std::vector<QVector3D> shapeVertices;
    int shapeThickness = 1, shapeSides = 6;
    QVector3D position, rotation, scale{1, 1, 1};
    QVector3D pivot;
    bool customPivot = false;
    std::vector<StructureModifier> modifiers;
    bool visible = true, subtract = false;
    bool replaceOnly = false; // Evaluated output only, serialized through the modifier.
    SharedValues<StructureBlock> blocks;
    SharedValues<StructureEntity> entities;
    bool operator==(const StructurePart &) const = default;
    QJsonObject toJson(bool includeBlocks = true) const;
    static bool fromJson(const QJsonObject &, StructurePart &, QString &);
};
struct StructureAsset {
    QString id, name, sourcePath, format;
    int width = 0, height = 0, depth = 0;
    QVector3D pivot{0, 0, 0};
    int groundBlend = 0;
    QString placement = "place"; // place, carve, ignore
    QStringList markers;
    SharedValues<StructureBlock> blocks;
    SharedValues<StructureEntity> entities;
    std::vector<StructurePart> parts;
    QVector3D modelOrigin;
    QString category = "closed"; // open or closed; historical files may use plant/building/cave.
    bool isOpen() const { return placement != "cave" && (category == "open" || category == "plant"); }
    QString diagnostic;
    QVector3D defaultRotation, defaultScale{1, 1, 1};
    bool operator==(const StructureAsset &) const = default;
    QJsonObject toJson(bool includeBlocks = true) const;
    static bool fromJson(const QJsonObject &, StructureAsset &, QString &error);
};

struct AssetPreset {
    QString id, name, assetId, filePath;
    QVector3D position, rotation, scale{1, 1, 1};
    bool enabled = true;
    bool operator==(const AssetPreset &) const = default;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonObject &, AssetPreset &, QString &error);
};

QMatrix4x4 placementMatrix(const AssetPreset &placement);

// The section is mirrored around the centreline. Each radial column can
// have its own depth and up to 16 painted layers, indexed from the bed down.
struct RiverProfile {
    QString id,name;
    int width=13,depth=4,bank=3,sideWidth=2,bedLayers=1;
    QString bed="minecraft:dirt",side="minecraft:gravel",shore="minecraft:sand";
    std::vector<int> depths;
    QMap<int,QString> paint;
    int depthAt(int band) const;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonObject &,RiverProfile &,QString &error);
    bool operator==(const RiverProfile &) const = default;
};

// Lakes use position.y as the fill level. Rivers sample terrain at X/Z
// before channel cuts and generated placements, ignoring legacy Y values.
struct WaterNode {
    QString id, name;
    QVector3D position;
    int width=9, depth=3;
    bool enabled=true;
    QString bed="minecraft:gravel";
    int bank=6;
    bool basin=false;
    QString shore, bedGraph, shoreGraph;
    QString side;
    int sideWidth=1, bedLayers=1;
    QString profileId;
    bool useProfile=false,individual=false;
    // When individual, holds the inherited style. Otherwise holds the
    // suspended override. Position, level, identity and visibility stay local.
    QJsonObject alternate;
    bool excludeSea=false; // Independent seed, never connected to a channel.
    // Fluid properties apply to an entire connected system independently
    // of the inherited / per-node cross section.
    bool lava=false;
    int viscosity=40,speed=100,cooling=0,crust=0,accretion=0,glow=100,contact=0;
    bool automatic=false,locked=false;
    QJsonObject fluid() const;
    bool setFluid(QJsonObject,QString &);
    QJsonObject style() const;
    bool applyStyle(const QJsonObject &,QString &error);
    bool operator==(const WaterNode &) const = default;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonObject &, WaterNode &, QString &error);
};
struct WaterEdge {
    QString id, from, to;
    QString mode="auto"; // local drainage, graded river, explicit falls, cut-limited natural
    int meander=55, fallAt=50;
    bool enabled=true;
    int maxCut=32;
    bool automatic=false,locked=false;
    bool operator==(const WaterEdge &) const = default;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonObject &, WaterEdge &, QString &error);
};
// A network uses ordinary structure assets. Common settings are mirrored on
// its nodes so a detached branch can keep the style it inherited.
struct RoadChoice {
    QString assetId;
    double weight = 1.;
    bool operator==(const RoadChoice &) const = default;
};
struct RoadSettings {
    double density = 1., bend = 0.;
    int seed = 1;
    QString blend = "intersect";
    int widthOverflow = 4;
    std::vector<RoadChoice> assets;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonObject &, RoadSettings &, QString &error);
    bool operator==(const RoadSettings &) const = default;
};
struct RoadNode {
    QString id, name, network;
    QVector3D position;
    bool enabled = true, individual = false, followTerrain = true;
    RoadSettings settings, common;
    const RoadSettings &style() const { return individual ? settings : common; }
    QJsonObject toJson() const;
    static bool fromJson(const QJsonObject &, RoadNode &, QString &error);
    bool operator==(const RoadNode &) const = default;
};
struct RoadEdge {
    QString id, from, to;
    bool enabled = true;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonObject &, RoadEdge &, QString &error);
    bool operator==(const RoadEdge &) const = default;
};
struct CaveMarker {
    QString id, assetId, kind = "portal"; // portal, interior, seal, exit
    QVector3D position;
    bool enabled = true;
    QVector3D end;
    QString name;
    QVector3D rotation;
    bool operator==(const CaveMarker &) const = default;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonObject &, CaveMarker &, QString &error);
};

struct PcgAsset {
    QString id, name;
    PcgVolume volume;
    QJsonObject toJson() const;
    static bool fromJson(const QJsonObject &, PcgAsset &, QString &error);
    bool operator==(const PcgAsset &) const = default;
};
struct BedEdit {
    QString owner;
    int height = 0;
    QString material;
    // Reference before this stroke. Legacy edits and lake beds are absolute.
    int reference = -9999;
    int resolve(int base) const {
        return reference==-9999 ? height : std::clamp(base+height-reference,-63,318);
    }
    bool operator==(const BedEdit &) const = default;
};
inline constexpr int MaxMappingCandidates = 256;
// The base distance before terrain rules, side exposure or mixture variance.
double mappingColorDistance(QRgb target, QRgb sample, int metric = 0);
// A mapping is a project asset. Bound nodes carry a portable snapshot so a
// graph exported on its own can still be rendered without the source project.
// Group 6 stores a possibly empty list. A row with block="" carries only a
// target colour. Absent preserveManual and autoMapped mean true and false.
struct ColorMapping {
    QString id, name;
    QJsonObject parameters;
    QJsonObject toJson() const;
    bool validate(QString &error) const;
    bool operator==(const ColorMapping &) const = default;
};
QJsonObject mappingSnapshot(const QJsonObject &parameters, const QJsonObject &node, const QString &id);
QStringList mappingReferences(const PcgGraph &graph);
struct CreationState {
    QStringList folders;
    QMap<QString, QString> assetFolders;
    std::vector<ColorMapping> mappings;
    std::vector<PcgAsset> pcgAssets;
    std::vector<PcgGraph> graphs;
    std::vector<PcgVolume> volumes;
    std::vector<StructureAsset> assets;
    std::vector<AssetPreset> presets;
    std::vector<RiverProfile> riverProfiles;
    // Old projects retain inactive data exactly as loaded, for future migration.
    QJsonObject archivedNetworks;
    std::vector<RoadNode> roadNodes;
    std::vector<RoadEdge> roadEdges;
    std::vector<WaterNode> waterNodes;
    std::vector<WaterEdge> waterEdges;
    QMap<QPair<int,int>, BedEdit> bedEdits;
    std::vector<CaveMarker> caveMarkers;
    bool operator==(const CreationState &) const = default;
};

class World;
std::vector<WaterNode> resolvedWaterNodes(const CreationState &);
int waterLevel(const World &, const WaterNode &);
int roadLevel(const World &, const RoadNode &);
bool validateRoads(const CreationState &, QString &error);
bool roadAffected(const World &, const QRect &area);
// Only for otherwise unchanged terrain. Empty means no safe local hint.
QRect roadEditArea(const CreationState &before, const CreationState &after);
int basinLevel(const World &,int x,int z);
bool splitWater(const World &, CreationState &, const QString &edgeId, const QString &nodeId,
                const QString &secondId, QString &error);
QMap<QString,QStringList> waterSystems(const CreationState &);
bool validateWater(const CreationState &, QString &error);
// Restrict work to the river reaches touched by a terrain edit, or changed
// since a previous scene. A move/deletion needs both before and after areas.
QRect waterFootprint(const CreationState &, const QRect &area = {}, const CreationState *other = nullptr);
struct WaterColumn {
    int bed, level, curtain;
    QString material, owner;
    uint32_t block = 0;
    QString style;
    // Keep an open channel across a waterfall, including both landings.
    bool fallChannel = false;
    int reference = -9999;
    bool side = false;
    bool painted = false;
    int band = -1;
    uint32_t fluidBlock=0;
    uint8_t glow=100;
    float flowDistance=0;
    int brushedHeight(int y) const { return fallChannel ? std::min(y,level-1) : y; }
};
using WaterColumns=std::unordered_map<int,WaterColumn>;
struct WaterfallGuide {
    int percent=50;
    std::vector<QVector3D> lip;
};
using RiverLines=QHash<QString,std::vector<QVector3D>>;
// Terrain edits may reroute an unchanged road outside the brush footprint.
QRect reroutedRoadArea(const CreationState &,const RiverLines &before,const RiverLines &after);
using WaterfallGuides=QHash<QString,WaterfallGuide>;
struct RiverRouteCache;
struct WaterLayerCache;
struct RiverRoutes {
    std::shared_ptr<const RiverRouteCache> cache;
    size_t reused=0;
};
WaterColumns carveWater(const World &, const std::function<void()> &checkpoint,WaterfallGuides *guides=nullptr,
                        QHash<QString,int> *cuts=nullptr,RiverLines *lines=nullptr,RiverRoutes *routes=nullptr);
const ColorMapping *colorMapping(const CreationState &,const QString &id);
bool resolveMappings(CreationState &state);
const PcgGraph *libraryGraph(const CreationState &state, const QString &id);
QStringList scatterReferences(const PcgGraph &graph);
// Imports a legacy embedded graph or an expanded exchange manifest into a staged project.
bool indexGraph(CreationState &state, const QJsonObject &bundle, QString &graphId, QString &error,
                bool authoritativeIds = false);

struct TerrainInstance;
struct PcgSample {
    double x = 0, z = 0, height = 0, baseHeight = 0, slope = 0, localX = 0, localZ = 0, mask = 1;
    uint32_t seed = 1;
    double input = 1;
    const QJsonObject *parameters = nullptr;
    double region = 0;
    std::array<double,15> channels{};
    double gradientX = 0, gradientZ = 0;
    // Borrowed only for the immediate evaluation, never put in the sample cache.
    const std::vector<TerrainInstance> *terrain = nullptr;
    const QString *sourceId = nullptr;
    double curvature=0, roughness=0, drainage=0;
    double road=0, shoulder=0, bridge=0, tunnel=0, foundation=0, edited=0;
    double bed=0, water=0, shoreDistance=64, finalWeight=0, excluded=0;
    double albedo=-1, contribution=0;
    double sceneMoisture=-1, quickMoisture=-1, processRank=-1;
};
struct PcgPlan;
struct PcgInstruction {
    QString type;
    QString id;
    QJsonObject parameters;
    int a = -1, b = -1, t = -1, value = -1;
    std::shared_ptr<const PcgPlan> subgraph;
    // Decode once when compiling the graph, outside the per-column loop.
    enum class Op { Parameter, Input, Subgraph, Constant, WorldX, WorldZ, LocalX, LocalZ,
        WorldHeight, BaseHeight, Community, Wetness, Erosion, Sediment, Rockiness, Riverbank, SnowDepth, SnowCover, HasSnowDepth, HasSnowCover,
        GrassWeight, ScreeWeight, RockWeight, WearMask, DepositMask, TalusMask, NamedMask,
        Region, Invert, Subtract, Snowline, Cliff, Meadow, Slope, NormalY, Mask, Seed, Noise, Perlin,
        SceneColor, HasColor, Coverage, SceneFeature, SceneQuick, Gradient, BlendColor, SelectColor,
        CombineColor, SplitColor, ColorBlocks, PaintMask, Add, Multiply, Min, Max, Mix, Compare, Range, Remap, Curve, Clamp, Output };
    Op op = Op::Output;
    double aDefault = 0, bDefault = 0, valueDefault = 1;
    std::array<double, 8> args{};
    QString parameterName;
    std::array<unsigned,3> tones{};
    std::vector<unsigned> ramp;
    bool emptyMapping() const { return op == Op::ColorBlocks && args[0] != 0; }
    bool isColor() const {
        return op==Op::SceneColor || op==Op::SceneQuick || op==Op::Gradient ||
               op==Op::BlendColor || op==Op::CombineColor || op==Op::ColorBlocks;
    }
    std::vector<std::array<double, 2>> points;
    void decode();
};
struct PcgPlan {
    std::vector<PcgInstruction> instructions;
    int output = -1;
    double evaluate(const PcgSample &sample) const;
    std::vector<double> evaluateValues(const PcgSample &sample) const;
    void evaluateValues(const PcgSample &sample, std::vector<double> &values,
                        const std::vector<std::vector<float>> *fields = nullptr, size_t column = 0) const;
};
bool compileGraph(const PcgGraph &graph, PcgPlan &plan, QString &error);
QJsonArray pcgNodeCatalog();
// Macro definitions are embedded in graph nodes. Expansion is transient and
// preserves the output node ID, so probes, field previews and exports agree.
bool expandMacros(QJsonObject &graph,bool terrain,QString &error,const QString &only={});
bool checkMacro(const QJsonObject &,QString &error);
bool validateCreation(const CreationState &state, QString &error);
bool validAssetTransform(const AssetPreset &preset);
class World;
// A row is padded to 32 columns. One bit per column is shared by CPU
// queries and the viewport instead of materializing an air voxel per depth.
struct SeaExclusion {
    int originX=0, originZ=0, width=0, depth=0, stride=0;
    QByteArray bits;
    QRect bounds;
    bool contains(int x,int z) const {
        x-=originX; z-=originZ;
        return x>=0 && x<width && z>=0 && z<depth &&
               (uint8_t(bits[z*stride+(x>>3)]) & (1<<(x&7)));
    }
};
std::shared_ptr<const SeaExclusion> closedSeaBasins(const World &,const std::function<void()> &checkpoint);
struct GeneratedCreation {
    explicit GeneratedCreation(int width, int depth)
        : objectCells(width, depth), cells(width, depth), geometryCells(width, depth), caveAir(width, depth) {
    }
    // World immediately after scatter, before individually placed structures.
    std::shared_ptr<const GeneratedCreation> procedural;
    std::vector<QVector3D> reservationWitnesses;
    // Only shared across repaints with identical object geometry and ownership.
    std::shared_ptr<const char> geometryIdentity = std::make_shared<const char>(0);
    // Bounds include rejected candidates: removing a ground obstruction may admit one.
    struct ScatterFootprint {
        QRect bounds; // Includes the sample itself, even with an off-centre pivot.
        int owner = -1;
    };
    std::vector<ScatterFootprint> scatterFootprints;
    // Candidates that passed the graph, in raster order, including collisions.
    // Local edits replace only roots in the changed region, before placement.
    struct ScatterRequest { AssetPreset placement; int embed; size_t footprint; };
    using ScatterList = std::vector<ScatterRequest>;
    QHash<QString, std::shared_ptr<const ScatterList>> scatterLists;
    // Water/terrain geometry can change without changing any object mesh.
    std::shared_ptr<const char> objectIdentity = std::make_shared<const char>(0);
    // For an immediate transition only. The token does not retain the previous world.
    std::shared_ptr<const char> replaySource;
    std::vector<int> replayOwners;
    bool footprintsComplete = true;
    std::set<int> placementPages;
    struct PlacementStamp {
        AssetPreset transform;
        std::vector<std::pair<QVector3D, uint32_t>> voxels;
        std::vector<std::pair<QVector3D, QByteArray>> blockEntities;
    };
    QHash<QString, std::shared_ptr<const PlacementStamp>> stamps;
    struct Object {
        QString id, ownerId;
        AssetPreset placement;
    };
    struct MaterialRun {
        int x, y, z, depth;
        uint32_t surface, under;
    };
    std::shared_ptr<const std::vector<MaterialRun>> materialRuns;
    // Dense paint uses shared 64-column tiles. A column can have several
    // overlapping depths, with the most recent output taking priority.
    struct PaintTile {
        struct Layer {
            int16_t top, depth;
            uint32_t surface, under, previous;
            bool operator==(const Layer &) const = default;
        };
        std::array<uint32_t,4096> heads{};
        // One horizontal biome sample per Minecraft 4x4 quart, repeated vertically.
        std::array<uint8_t,256> biomes{};
        std::vector<Layer> layers;
        // Optional transient input of the winning color mapper. Never persisted in block runs.
        std::vector<uint32_t> baseColors;
    };
    using PaintTiles=std::unordered_map<int,std::shared_ptr<PaintTile>>;
    PaintTiles paint;
    // Immutable between rebuilds. A volume does not alter upstream terrain,
    // water or drainage. Never reuse these for a change of ground or resources.
    struct SceneFields {
        std::shared_ptr<const std::vector<float>> wet, quick, rank;
        QString rankSource;
    } fields;
    struct Mark { uint8_t weight=0,exclude=0; };
    using MarkPage=std::array<Mark,4096>;
    std::unordered_map<int,std::shared_ptr<MarkPage>> scatterMarks;
    bool compositeMarks=false;
    // One transient snapshot just before the last polygon being edited.
    // Only the affected paint pages are retained. Never persisted.
    struct PaintPrefix {
        QString volume;
        QRect area;
        PaintTiles paint;
        std::unordered_map<int,std::shared_ptr<MarkPage>> marks;
        size_t bytes=0;
    };
    std::shared_ptr<const PaintPrefix> paintPrefix;
    uint64_t reusedSurfaceLayers=0;
    static int tileKey(int x,int z) {return (z>>6)*256+(x>>6);}
    static int tileIndex(int x,int z) {return (z&63)*64+(x&63);}
    const uint32_t *paintAt(int x,int y,int z) const {
        if (paint.empty()) return nullptr;
        auto it=paint.find(tileKey(x,z));
        if (it==paint.end()) return nullptr;
        auto &tile=*it->second;
        for (auto n=tile.heads[tileIndex(x,z)];n;) {
            auto &layer=tile.layers[n-1];
            if (y<=layer.top && y>layer.top-layer.depth)
                return y==layer.top?&layer.surface:&layer.under;
            n=layer.previous;
        }
        return nullptr;
    }
    using ScatterSamples = std::unordered_map<int, PcgSample>;
    QHash<QString, std::shared_ptr<const ScatterSamples>> scatterSamples;
    uint64_t evaluatedSurfaceColumns = 0, sampledScatterColumns = 0;
    size_t reusedScatterObjects = 0;
    std::vector<Object> objects;
    // Coordinates that produced the published geometry. During an edit
    // several newer transforms may be waiting for one background rebuild.
    struct VolumePose {
        QVector3D center, extent, rotation;
        bool operator==(const VolumePose &) const = default;
        static VolumePose from(const PcgVolume &v) {
            return {(v.min+v.max)*.5f, v.max-v.min, v.rotation};
        }
    };
    QHash<QString, VolumePose> volumePoses;
    QHash<QString, QVector3D> nodePositions;
    // Ownership is derived only. Export still uses the complete cells map.
    VoxelPages<size_t> objectCells;
    VoxelPages<uint32_t> cells;
    std::unordered_map<int, int> heights;
    // Share this immutable index with placement-only snapshots.
    struct Channels {
        QRect bounds;
        std::unordered_map<int, short> top;
        std::unordered_map<int, QRect> wetPages;
        WaterfallGuides guides;
        RiverLines lines;
        WaterColumns surface;
        QRect lavaBounds;
        QHash<QString,int> cuts;
        std::vector<int> levels;
        RiverRoutes routes;
        // Immutable water-only pages before road, paint and structure writes.
        std::shared_ptr<const WaterLayerCache> layer;
    };
    std::shared_ptr<const Channels> channels;
    // World column coordinates. Y is the top ground voxel below the pivot.
    RiverLines roadLines, roadSamples;
    bool hasMolten=false;
    std::shared_ptr<const SeaExclusion> excludedSea;
    std::vector<QVector3D> scatterPoints;
    QStringList diagnostics;
    std::set<int> geometryChunks;
    VoxelPages<uint8_t> geometryCells;
    VoxelPages<uint8_t> caveAir; // Confirmed interiors and portals clip underlying edits.
    std::vector<QRect> surfaceHoles;
    std::unordered_map<uint64_t, QByteArray> blockEntities;
    std::vector<StructureEntity> entities;
};
using RoadPlacement = std::function<void(const AssetPreset &, const QString &, const QString &, int)>;
void generateStructureRoads(const World &, GeneratedCreation &, const RoadPlacement &,
                            const std::function<void()> &checkpoint);
using CreationProgress = std::function<bool(int, const QString &)>;
std::shared_ptr<const GeneratedCreation> generateCreation(World &world, QString &error,
                                                          const CreationProgress &progress = {},
                                                          bool reuseMaterials = false,
                                                          bool reuseScatter = false, QRect terrainDirty = {},
                                                          const CreationState *previousLayers = nullptr);
bool canReuseScatter(const World &, const AssetPreset &, const AssetPreset &);
bool importStructure(const QString &path, StructureAsset &asset, QString &error);
bool parseCreationBlock(const QString &text, struct BlockState &state, QString &error);
struct CaveAnalysis;
CaveAnalysis analyzeAssetCave(const StructureAsset &asset, const std::vector<CaveMarker> &markers,
                              const std::function<bool()> &keepGoing = {});

QJsonObject saveCreation(const CreationState &state);
bool loadCreation(const QJsonObject &object, CreationState &state, QString &error);
bool importStructureJson(const QString &path, StructureAsset &asset, QString &error);

struct CaveAnalysis {
    int width = 0, height = 0, depth = 0;
    std::vector<uint8_t> labels; // 0 outside, 1 inside, 2 portal, 3 leak, 4 unconfirmed chamber
    int chambers = 0;
    int unconfirmedChambers = 0;
    int interior = 0, portals = 0;
    bool cancelled = false;
    QStringList diagnostics;
    bool valid = false;
};
CaveAnalysis analyzeCave(const std::vector<uint8_t> &solid, int width, int height, int depth,
                         const std::vector<QVector3D> &portals, const std::vector<QVector3D> &interiorSeeds);
} // namespace wb
