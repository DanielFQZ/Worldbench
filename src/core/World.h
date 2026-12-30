#pragma once
#include "Assets.h"
#include "Environment.h"
#include "HeightDeltas.h"
#include "Heightmap.h"
#include "WorldCreation.h"
#include "WorldPartitions.h"
#include <QRect>
#include <QString>
#include <QVector3D>
#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <unordered_map>
#include <vector>

namespace wb {
using Block = uint32_t;
enum BuiltinBlock : uint32_t {
    Air,
    Grass,
    Dirt,
    Stone,
    Sand,
    Water,
    Planks,
    Glass,
    Slab,
    Bedrock,
    BlockCount
};
struct BlockInfo {
    const char *name;
    const char *minecraft;
    float r, g, b, a;
    bool full;
};
const BlockInfo &info(Block block);
struct Hit {
    bool valid = false;
    int x = 0, y = 0, z = 0;
    QVector3D position, normal;
    Block block = Air;
};
struct CellChange {
    uint64_t key;
    int before, after;
    bool terrainBefore = false, terrainAfter = false;
};
struct SculptLayer {
    QString id = "terrain-base-1", name = "基础地形层1";
    bool enabled = true;
    std::shared_ptr<HeightDeltas> deltas = std::make_shared<HeightDeltas>();
    bool operator==(const SculptLayer &o) const {
        return id == o.id && name == o.name && enabled == o.enabled && *deltas == *o.deltas;
    }
};
struct HeightChange {
    int index, before, after;
};
struct SurfaceBand {
    int minHeight = -63;
    QString name = "低地";
    Block surface = Grass, subsurface = Dirt;
    int depth = 4; // Total soil thickness, including the surface block.
    bool operator==(const SurfaceBand &) const = default;
};
struct SurfaceTheme {
    bool enabled = false, beaches = true;
    int noise = 0, scale = 32, seed = 2026;
    std::vector<SurfaceBand> bands{{}, {64, "高山", Stone, Stone, 4}};
    Block block(int x, int y, int z, int height, int seaLevel) const;
    bool operator==(const SurfaceTheme &) const = default;
};
bool validateTheme(const SurfaceTheme &theme, size_t paletteSize, QString &error);
QJsonObject saveTheme(const SurfaceTheme &theme);
bool loadTheme(const QJsonObject &object, SurfaceTheme &theme, size_t paletteSize, QString &error);
struct Command {
    std::vector<CellChange> cells;
    std::vector<HeightChange> heights;
    QString heightLayer;
    // Large region edits publish a prepared immutable-by-sharing layer snapshot.
    // Subsequent writes use HeightField's existing copy-on-write contract.
    std::shared_ptr<HeightDeltas> deltaBefore, deltaAfter;
    QRect heightArea;
    std::shared_ptr<const std::vector<SculptLayer>> layersBefore, layersAfter;
    QString label;
    std::optional<int> seaBefore, seaAfter;
    std::shared_ptr<const std::vector<TerrainInstance>> terrainBefore, terrainAfter;
    QString generatedTerrainId;
    std::shared_ptr<const SurfaceTheme> themeBefore, themeAfter;
    std::shared_ptr<const Environment> environmentBefore, environmentAfter;
    std::shared_ptr<const CreationState> creationBefore, creationAfter;
    QString terrainEditTarget;
    std::shared_ptr<const TerrainEdits> editsBefore, editsAfter;
};
struct WorldOptions {
    int width = 128, seed = 2026, seaLevel = 12, baseHeight = 24, variation = 12;
    bool flat = false;
    int depth = 0;
    int generator = 1; // 0: legacy sine, 1: seeded Perlin fBm.
};
// Immutable generated/dense base plus copy-on-write edited columns. Large untouched
// terrain never allocates a width*depth array; snapshots share the base and edits.
class HeightField {
  public:
    int width = 0, depth = 0, originX = 0, originZ = 0, seed = 0, baseHeight = 0, variation = 0;
    bool flat = true;
    std::shared_ptr<const WorldPartitions> partitions;
    bool allowsTerrain(const TerrainInstance &instance, int x, int z) const {
        return !partitions || partitions->acceptsTerrain(x,z,instance.domainX()+instance.domainWidth()/2,
                                                       instance.domainZ()+instance.domainDepth()/2);
    }
    bool visibleAt(int x, int z) const { return !partitions || partitions->visible(x,z); }
    int generator = 0;
    std::shared_ptr<const std::vector<int16_t>> dense;
    std::vector<TerrainInstance> instances;
    std::vector<SculptLayer> layers{SculptLayer{}};
    QString activeLayer = "terrain-base-1";
    QString activeTarget = "terrain-foundation";
    std::shared_ptr<const TerrainEdits> foundation;
    // Preview-only isolation. Never serialized into the authoritative project.
    QString soloTarget;
    int layerIndex(const QString &id) const;
    int delta(int index) const;
    void restoreDelta(const QString &layer, int index, int value);
    void configure(const WorldOptions &o, int x, int z);
    size_t size() const { return size_t(width) * depth; }
    int16_t base(int index) const;
    int16_t rawBase(int index) const;
    int16_t operator[](int index) const;
    void set(int index, int value);
    void restore(int index, int value, bool overridden);
    void fill(int value);
    void assign(std::vector<int16_t> values);
    const HeightDeltas &changes() const {
        return *layers.at(size_t(std::max(0, layerIndex(activeLayer)))).deltas;
    }
    bool operator==(const HeightField &other) const;
};
struct BrushOptions {
    int shape = 0, falloff = 0, flattenMode = 0;
    bool fillHoles = false;
    int fillDepth = 8;
    bool filterEnabled = false;
    int minHeight = -63, maxHeight = 318, minSlope = 0, maxSlope = 90;
    int materialFilter = 0;
    QString filterBlock = "minecraft:stone";
    double decay = 0; // Fraction of the radius occupied by the transition band.
    bool selectionEnabled = false;
    int selectionMinX = 0, selectionMaxX = 0, selectionMinZ = 0, selectionMaxZ = 0;
    std::function<bool(int, int, int)> targetFilter;
    bool isolatedTarget = false;
};

// Immutable Anvil columns. Edits and undo snapshots share the source data.
struct ImportedMap {
    struct Run { int16_t top; uint16_t block; };
    struct Column { uint32_t start; uint16_t count; int16_t top; uint8_t biome; };
    std::vector<Column> columns;
    std::vector<Run> runs;
    QJsonObject report;
    static constexpr size_t MaxColumns = 4096ull * 4096;
    static constexpr size_t MaxRuns = 256ull * 1024 * 1024;
    Block at(int index, int y) const {
        const auto &c = columns[index];
        if (y > c.top || y < -64 || !c.count) return Air;
        const auto begin = runs.data() + c.start;
        return std::lower_bound(begin, begin+c.count, y,
            [](Run r, int h) { return r.top < h; })->block;
    }
};
struct BiomeMarkers;
class World {
  public:
    std::shared_ptr<const ImportedMap> imported;
    int columnTop(int x, int z, int h) const;
    World();
    static constexpr int MinY = -64, MaxY = 320, ChunkSize = 16, LavaReach = 18;
    int width = 128, depth = 128, originX = -64, originZ = -64, seed = 2026, seaLevel = 12;
    HeightField heights;
    QJsonObject layout;
    std::shared_ptr<const BiomeMarkers> biomeMarkers;
    bool refreshBiomeMarkers();
    static constexpr uint8_t Unmarked=255;
    uint8_t markedBiomeAt(int x,int z) const;
    uint8_t baseBiomeAt(int x,int z) const;
    QVector4D tintFace(QVector4D color, BiomeTint kind, int x,int z, bool averaged=false) const;
    QVector4D tintSurface(QVector4D color,Block block,int x,int z) const;
    // The water pass has its own scene tint. A negative red lane carries
    // a marked override without affecting depth or unmarked geometry.
    QVector4D waterVertex(QVector4D color,int x,int z) const;
    // applyLayout is transactional. restoreLayout is for loading an already
    // indexed payload, whose keys are expressed in its saved bounding box.
    bool applyLayout(const QJsonObject &next, QString &error);
    bool restoreLayout(const QJsonObject &next, QString &error);
    bool hasPartition(int x, int z) const {
        return x >= originX && z >= originZ && x < originX + width && z < originZ + depth &&
               (!heights.partitions || heights.partitions->owner(x,z) >= 0);
    }
    bool visiblePartition(int x, int z) const {
        return heights.partitions ? heights.partitions->visible(x,z) : hasPartition(x,z);
    }
    SurfaceTheme theme;
    Environment environment;
    VoxelPages<Block> overrides{128, 128};
    // Brush voxels compose beneath generated assets. Legacy and explicit block writes retain priority.
    VoxelPages<uint8_t> terrainOverrideKeys{128, 128};
    VoxelPages<Block> layerCells{128, 128}; // Derived world-grid projection of instance-owned voxels.
    void refreshTerrainCells(QRect area = {});
    std::shared_ptr<const TerrainEdits> terrainEdits(const QString &target) const;
    void setTerrainEdits(const QString &target, std::shared_ptr<const TerrainEdits> edits);
    bool explicitOverride(uint64_t k) const {
        return overrides.contains(k) && !terrainOverrideKeys.contains(k);
    }
    std::vector<BlockState> palette;
    std::vector<std::shared_ptr<const BlockModel>> models;
    std::shared_ptr<const AssetLibrary> assets;
    CreationState creation;
    std::shared_ptr<const GeneratedCreation> generated;
    bool rebuildCreation(QString &error, const CreationProgress &progress = {}, bool reuseMaterials = false,
                         bool reuseScatter = false, QRect terrainDirty = {},
                         const CreationState *previousLayers = nullptr);
    QStringList resourcePaths;
    QString resourceVersion;
    QJsonObject savedCamera; // Optional editor metadata; never participates in terrain history.
    Block intern(const BlockState &state);
    void setAssets(std::shared_ptr<const AssetLibrary> library);
    static World create(int size = 128, int seed = 2026);
    static World create(const WorldOptions &options);
    bool isAir(Block block) const;
    bool contains(int x, int y, int z) const;
    int column(int x, int z) const;
    int height(int x, int z) const;
    static QVector4D tintGrass(QVector4D color,uint8_t id);
    uint8_t biomeAt(int x, int z) const;
    QVector4D grassColor(QVector4D color, int x, int z) const;
    static constexpr const char *Biomes[] = {"minecraft:plains", "minecraft:forest",
        "minecraft:taiga", "minecraft:birch_forest", "minecraft:meadow", "minecraft:swamp",
        "minecraft:ocean","minecraft:desert","minecraft:windswept_hills","minecraft:river",
        "minecraft:frozen_ocean","minecraft:frozen_river","minecraft:snowy_plains","minecraft:snowy_slopes",
        "minecraft:mushroom_fields","minecraft:beach","minecraft:jungle","minecraft:deep_ocean",
        "minecraft:stony_shore","minecraft:snowy_beach","minecraft:dark_forest","minecraft:snowy_taiga",
        "minecraft:old_growth_pine_taiga","minecraft:savanna","minecraft:badlands",
        "minecraft:sunflower_plains","minecraft:windswept_gravelly_hills","minecraft:old_growth_birch_forest",
        "minecraft:ice_spikes","minecraft:stony_peaks","minecraft:jagged_peaks","minecraft:frozen_peaks",
        "minecraft:grove","minecraft:mangrove_swamp","minecraft:cherry_grove","minecraft:sparse_jungle",
        "minecraft:wooded_badlands","minecraft:eroded_badlands","minecraft:flower_forest","minecraft:bamboo_jungle",
        "minecraft:old_growth_spruce_taiga","minecraft:windswept_forest","minecraft:windswept_savanna",
        "minecraft:savanna_plateau","minecraft:deep_frozen_ocean","minecraft:cold_ocean","minecraft:deep_cold_ocean",
        "minecraft:lukewarm_ocean","minecraft:deep_lukewarm_ocean","minecraft:warm_ocean","minecraft:the_end",
        "minecraft:nether_wastes","minecraft:deep_dark","minecraft:dripstone_caves","minecraft:lush_caves"};
    // Transient stroke overlay. Render snapshots share it until the next stamp.
    QHash<int, WaterColumn> bedPreview;
    const WaterColumn *channel(int index) const;
    int brushHeight(int x, int z) const;
    Block brushBlock(int x, int y, int z, int h) const;
    uint64_t key(int x, int y, int z) const;
    void decode(uint64_t key, int &x, int &y, int &z) const;
    int chunksX() const { return (width + 15) / 16; }
    int chunksZ() const { return (depth + 15) / 16; }
    Block baseBlock(int x, int y, int z) const;
    Block block(int x, int y, int z) const;
    const WaterColumn *moltenColumn(int x,int z) const {
        if(!generated || !generated->hasMolten || !generated->channels->lavaBounds.contains(x,z))return nullptr;
        auto c=channel(column(x,z));
        return c && c->fluidBlock?c:nullptr;
    }
    bool seaExcluded(int x,int z) const {
        return (generated && generated->excludedSea && generated->excludedSea->contains(x,z)) || moltenColumn(x,z);
    }
    Block naturalBlock(int x, int y, int z, int h) const;
    Block naturalBlock(int x, int y, int z, int h,const GeneratedCreation *layer) const;
    Block terrainBlock(int x, int y, int z, int h) const;
    Block blockAtHeight(int x, int y, int z, int height) const;
    Block blockAtHeight(int x, int y, int z, int h, const GeneratedCreation *layer) const;
    void setBlock(int x, int y, int z, Block value);
    // Optional first Y above the terrain per 16x16 page of this exact world.
    // MaxY disables the bound on a page. Overrides and structures remain live.
    Hit raycast(QVector3D origin, QVector3D direction, float maxDistance = 1500,
                bool terrainOnly = false, bool generatedOnly = false,
                std::span<const int16_t> terrainCeilings = {}) const;
    void apply(const Command &command, bool forward);
};

class Stroke {
  public:
    explicit Stroke(World &world, bool water = false, bool logChanges = true)
        : world(world), layer(world.heights.activeLayer), bed(water), recordDeltas(logChanges) {}
    bool stamp(const Hit &hit, int tool, int radius, int strength, Block material, bool reverse,
               const BrushOptions &options = {});
    Command finish(const QString &label);

  private:
    void changeCell(int x, int y, int z, Block block, int columnHeight = -9999);
    void changeHeight(int index, int height, int previous);
    void reshapeSurface(int x, int z, int height, const BrushOptions &options);
    World &world;
    QString layer;
    std::map<uint64_t, std::pair<int, bool>> beforeCells;
    std::map<int, int> beforeHeights;
    bool bed = false, recordDeltas = true;
    // The integration order stays the same. Only lookup is required here.
    std::unordered_map<int, double> m_accumulated;
    std::unordered_map<int, int> m_columnUpper;
    int flattenHeight = -9999;
    uint64_t changes = 0;
    uint32_t stampIndex = 0;
};

// The editor and MCP share this transaction. A stroke captures its target once;
// local source/deltas are evaluated independently of all other scene instances.
class TerrainStroke {
  public:
    TerrainStroke(World &world, const QString &target);
    bool stamp(const Hit &, int tool, int radius, int strength, Block, bool reverse, const BrushOptions & = {});
    Command finish(const QString &label, bool keepBedPreview = false);
    const QRect &changedArea() const { return area; }
    const QRect &lastStampArea() const { return lastArea; }
  private:
    World &world;
    QString target;
    World local;
    std::unique_ptr<Stroke> stroke, bedStroke;
    bool stampGround(const Hit &, int, int, int, Block, bool, const BrushOptions &);
    std::shared_ptr<const TerrainEdits> before;
    TerrainInstance instance;
    QMatrix4x4 matrix, inverse;
    bool foundation = false, legacy = false, changed = false, bedChanged = false;
    QRect area, lastArea;
};
std::set<int> affectedChunks(const World &world, const Command &command);
QRect terrainChangeArea(const World &world, const Command &command);
bool creationAffectedByTerrain(const World &world, const Command &command);
int floorDiv(int value, int divisor);
} // namespace wb
