#pragma once
#include <QJsonObject>
#include <QImage>
#include <QMap>
#include <QRectF>
#include <QString>
#include <QVector3D>
#include <QMatrix4x4>
#include "TerrainEdits.h"
#include <array>
#include <functional>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>
namespace wb {
inline constexpr int MaxNamedMasks = 16;
inline bool validMaskName(const QString &name) {
    if (name.isEmpty() || name.size()>32 || name!=name.trimmed()) return false;
    for (const auto c:name)
        if (!c.isPrint() || c=='/' || c=='\\') return false;
    return true;
}
struct HeightmapData {
    int width = 0, depth = 0;
    std::vector<uint16_t> values;
    struct Bounds {
        int x0, z0, x1, z1;
        uint16_t low, high;
        int children[4]{-1, -1, -1, -1};
    };
    std::vector<Bounds> bounds;
    void buildBounds();
    bool raySample(const std::array<double, 3> &origin, const std::array<double, 3> &direction, double &t,
                   double &u, double &v, double heightScale = 1, const TerrainEdits *edits = nullptr) const;
    double sample(double u, double v) const;
    bool operator==(const HeightmapData &o) const {
        return width == o.width && depth == o.depth && values == o.values;
    }
};
struct TerrainInstance {
    QString id, name, sourceName, maskName;
    // A linked tile owns a disjoint rectangle of scene columns. All group
    // members sample the same immutable, full-domain rasters, including masks.
    struct Tile {
        QString group;
        int width=0, depth=0, columns=1, rows=1, column=0, row=0;
        bool operator==(const Tile &) const = default;
    } tile;
    bool tiled() const { return !tile.group.isEmpty(); }
    int domainWidth() const { return tiled() ? tile.width : width; }
    int domainDepth() const { return tiled() ? tile.depth : depth; }
    int domainX() const { return tiled() ? x-tile.width*tile.column/tile.columns : x; }
    int domainZ() const { return tiled() ? z-tile.depth*tile.row/tile.rows : z; }
    bool matchesSource(const QString &source) const {
        return id==source || (tiled() && tile.group==source);
    }
    // Empty on original/legacy library entries; copies retain their library origin.
    QString librarySourceId;
    // Placed terrains keep a three-way comparison base. Only source cards carry
    // the portable collection of graphs, ranges and referenced structures.
    QString sourceVersion, localBaseline;
    QStringList boundVolumes;
    QJsonObject terrainBundle;
    // Imported library sources are kept for later placement and do not affect
    // the scene height field until a copy is placed.
    bool libraryOnly = false;
    std::shared_ptr<const HeightmapData> image, mask;
    std::shared_ptr<const HeightmapData> original, region, coverage;
    using Image = std::shared_ptr<const HeightmapData>;
    std::array<Image,5> channels{};
    // Optional baked fields. Depth uses 1/1024 block per code, cover uses UNORM16.
    Image snowDepth, snowCover;
    // Grass, scree, rock, wear, deposition, talus, then separate sRGB planes.
    // Sample each component independently, never interpolate packed integers.
    std::array<Image,9> material{};
    bool hasAlbedo() const { return material[6] && material[7] && material[8]; }
    // Inspector-only overlays, never serialized into a project or library.
    Image previewField;
    int previewMode=0,previewOpacity=75;
    QMap<QString,Image> namedMasks;
    std::array<Image,21 + MaxNamedMasks> rasters() const {
        std::array<Image,21 + MaxNamedMasks> all{image,mask,original,region,channels[0],channels[1],channels[2],channels[3],channels[4],coverage,snowDepth,snowCover,
                material[0],material[1],material[2],material[3],material[4],material[5],material[6],material[7],material[8]};
        int k=21;
        for (const auto &mask:namedMasks) if (k<int(all.size())) all[k++]=mask;
        return all;
    }
    QJsonObject recipe, draft;
    std::shared_ptr<const TerrainEdits> edits;
    int x = 0, z = 0, width = 128, depth = 128;
    int y = 0, rotationX = 0, rotationY = 0, rotationZ = 0;
    int scaleX = 100, scaleY = 100, scaleZ = 100;
    // The sample window travels independently from the scene transform.
    int previewEdge=192, buildEdge=0, sampleX=0, sampleZ=0;
    QJsonObject builtScale;
    int targetEdge() const;
    QSize gridSize(int edge=0) const;
    QJsonObject sampling(int sea, int edge=0) const;
    bool scalePending(int sea) const;
    QVector3D pivot() const;
    QMatrix4x4 localToWorld() const;
    bool surface(int worldX, int worldZ, double &value, double &u, double &v, double &alpha) const;
    QRectF bounds() const;
    int low = 24, high = 80, blend = 0, opacity = 100, feather = 10;
    // Smart maximum: vertical smoothing range and local surface edge distance, in blocks.
    int blendSmoothness = 16, blendEdge = 16;
    bool enabled = true;
    bool inverted = false;
    int effectiveBlend() const { return inverted && (blend == 2 || blend == 3) ? 5 - blend : blend; }
    double apply(double base, int worldX, int worldZ) const;
    bool operator==(const TerrainInstance &other) const;
};
// Apply these to a candidate list and publish it through the normal editor
// transaction only on success. The first tile keeps the original instance ID.
bool splitTerrain(std::vector<TerrainInstance> &next,const QString &id,int columns,int rows,int sea,QString &error);
bool mergeTerrainTiles(std::vector<TerrainInstance> &next,const QString &id,QString &error);
bool publishTerrainTiles(std::vector<TerrainInstance> &next,const TerrainInstance &baked,QString &error);
QJsonObject terrainDependencies(const QString &type,const QJsonObject &parameters,const QJsonObject &scale);
QJsonObject terrainRecipe(const TerrainInstance &instance, int style = 0);
QJsonArray terrainCatalog();
void upgradeTerrainGraph(TerrainInstance &);
using TerrainProgress = std::function<void(int,QString)>;
bool validateDraft(const QJsonObject &,QString &);
// Optional diagnostics inspect a completed field before its inputs are released.
using TerrainAudit = std::function<void(const QString &,const QString &,const std::vector<float> &,
                                        const std::vector<float> *,double)>;
bool bakeTerrain(TerrainInstance &instance, const QJsonObject &recipe, QString &error, const std::atomic_bool &stop,
                 int edge=0, const TerrainProgress &progress={}, int sea=12, uint64_t memoryLimit=0,const TerrainAudit &audit={});
uint64_t terrainCacheBytes();
void clearTerrainCache();
// Best effort for project switches. A concurrent owner may keep its cache.
bool tryClearTerrainCache();
std::shared_ptr<const HeightmapData> previewHeight(const TerrainInstance &, const QJsonObject &,
        const QString &,double,const std::atomic_bool &,int edge=0,int sea=12,TerrainInstance *view=nullptr);
QString exportTerrainVector(const TerrainInstance &,const QJsonObject &,const QString &,int,
                            const std::atomic_bool &,const QString &);
QImage terrainBitmap(const TerrainInstance &,const QJsonObject &,const QString &,int sea,
                     const std::atomic_bool &,QString &error,int mode=0);
QString terrainPreview(const TerrainInstance &instance, const QString &nodeId, const std::atomic_bool &stop,int sea=12);
std::array<double,15> terrainChannelsAt(const std::vector<TerrainInstance> &,int,int,const QString &);
double regionAt(const std::vector<TerrainInstance> &instances, int x, int z, const QString &source);
inline constexpr int MaxHeightmapEdge = 16384;
inline constexpr size_t MaxTerrainPixels = 1536ull * 1024 * 1024;
inline constexpr uint64_t MaxTerrainBytes = 5ull << 30;
uint64_t terrainMemoryBytes(const std::vector<TerrainInstance> &instances);
bool sameSceneTerrain(const std::vector<TerrainInstance> &a, const std::vector<TerrainInstance> &b);
std::shared_ptr<const HeightmapData> loadHeightmap(const QString &path, QString &error);
bool validateTerrain(const std::vector<TerrainInstance> &instances, QString &error);
QJsonObject saveTerrain(const std::vector<TerrainInstance> &instances, bool inlinePixels = true);
bool loadTerrain(const QJsonObject &object, std::vector<TerrainInstance> &instances, QString &error,
                 const std::vector<std::shared_ptr<const HeightmapData>> *externalImages = nullptr);
} // namespace wb
