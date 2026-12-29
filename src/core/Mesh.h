#pragma once
#include "World.h"
#include <QRect>
#include <map>
#include <memory>
#include <tuple>
namespace wb {
struct SurfaceMaterials;
struct Vertex {
    float x, y, z, nx, ny, nz, r, g, b, a, u, v;
    // Keep the existing 48-byte vertex layout. Opaque atlas faces can carry
    // emission above 1; a negative sign marks two-sided alpha-tested sheets.
    // Terrain page alpha encodes 1 - 0.8 * emission. Zero is reserved for
    // open lava, whose top can be below sea level with no water above it.
    static constexpr float SurfacePage = 3.f, ExposedLava = 4.f, Magma = 2.25f;
    // Transparent pass only. These identify closed volumes independently
    // of the texture alpha, including fully clear glass texels.
    static constexpr float IceSurface = -2.f, GlassSurface = -3.f;
    // Keep the vertex stride unchanged. Decode before interpolation, including
    // on simplified triangles whose vertices can have different light colors.
    static constexpr float Incident = 5.f;
    static QVector3D incident(float a) {
        if (a <= Incident) return {};
        const int rgb=qRound(a-Incident);
        return QVector3D(rgb&255,(rgb>>8)&255,(rgb>>16)&255)*(1.65f/255.f);
    }
    static float material(const BlockModel &model, const ModelFace &face) {
        if (model.opticalCube == BlockModel::OpticalCube::Ice) return IceSurface;
        if (model.opticalCube == BlockModel::OpticalCube::Glass) return GlassSurface;
        if (model.translucent) return face.color.w();
        if (model.magma) return Magma;
        const float value = face.color.w() + model.emission;
        return face.doubleSided ? -value : value;
    }
};
// Shared std140 layout, including packed local scattering sources.
inline constexpr int HazeLights = 24, SceneFloats = 232 + 4 * HazeLights;
struct ChunkMesh {
    struct Emitter { QVector3D center, flux; };
    std::vector<Emitter> emitters;
    struct SurfaceBase {
        std::vector<Vertex> vertices;
        std::vector<uint32_t> indices;
        size_t referenceVertices;
    };
    std::shared_ptr<const SurfaceBase> beforeHoles;
    uint64_t clipCacheBytes() const {
        return beforeHoles ? beforeHoles->vertices.size() * sizeof(Vertex) +
                                 beforeHoles->indices.size() * sizeof(uint32_t)
                           : 0;
    }
    std::vector<Vertex> opaque, transparent, water;
    std::vector<uint32_t> opaqueIndices;
    // CPU editing/export keeps the original indices. Each opaque draw uses a
    // zero-based vertex range; choose the format from that range in every pass.
    static constexpr bool shortIndices(size_t count) { return count <= 65536; }
    size_t gpuIndexBytes() const {
        return opaqueIndices.size() * (shortIndices(opaque.size()) ? sizeof(uint16_t) : sizeof(uint32_t));
    }
    // Shared only by recolors of the exact same immutable terrain topology.
    std::shared_ptr<const char> surfaceGeometry;
    bool surfaceLighting = false; // Contact-only recolors must preserve nearby incident light.
    QImage surfaceColors; // One resolved top-face color per column, including a one-column halo.
    uint64_t surfaceColorBytes() const {
        if (surfaceColors.isNull())
            return 0;
        uint64_t bytes = 0;
        int w = surfaceColors.width(), h = surfaceColors.height();
        for (;;) {
            bytes += uint64_t(w) * h * 4;
            if (w == 1 && h == 1)
                return bytes;
            w = std::max(1, w / 2);
            h = std::max(1, h / 2);
        }
    }
    float surfaceError = 0;
    bool provisional = false; // Rebuild this tile at full quality after a gesture.
    // A reduced edge is valid only against another preview with the same stride.
    uint8_t previewStride = 0;
    Qt::Edges sparseEdges;
    uint64_t sampleCount = 0;
    uint64_t revision = 0;
    struct HeightRange {
        short low = 32767, high = -32768;
    };
    std::vector<HeightRange> terrainRanges; // One range per 16x16 columns, before the exact cutout.
    QRect surfaceCutout;
    std::vector<QRect> editCutouts;
    size_t referenceVertices = 0;
    QVector3D center;
    QVector3D lower, upper;
};
using MeshPtr = std::shared_ptr<const ChunkMesh>;
struct FarTile {
    QRect area;
    int step = 1;
    MeshPtr mesh;
};
struct MeshScene {
    struct Object {
        QString id, ownerId;
        AssetPreset placement;
        MeshPtr mesh;
        std::vector<MeshPtr> lods;
        std::shared_ptr<const std::vector<std::pair<int64_t, Block>>> shape;
        // Opaque scatter instances retain their own placement and share world-space
        // vertices relative to the first matching copy.
        QVector3D meshOffset;
        bool instanced = false;
    };
    struct Cluster {
        MeshPtr mesh;
        std::vector<size_t> members;
    };
    // Only identical object / cluster buffers may share this identity.
    // Navigation changes the terrain cutout without changing any of them.
    std::shared_ptr<const char> objectBuffers = std::make_shared<const char>(0);
    std::vector<Cluster> clusters;
    // Tight occupied bounds per edited 16-cube, indexed first by horizontal chunk.
    std::map<std::pair<int, int>, std::map<int, std::pair<QVector3D, QVector3D>>> editedBounds;
    std::vector<Object> objects;
    std::shared_ptr<const GeneratedCreation> generated;
    std::shared_ptr<const BiomeMarkers> biomeMarkers;
    CreationState creation;
    QHash<QString, QMatrix4x4> terrainPoses;
    VoxelPages<uint32_t> editedCells{128, 128}, instanceCells{128, 128};
    std::set<int> editedChunkIds, overlayChunkIds;
    std::shared_ptr<const SurfaceMaterials> surfaceMaterials;
    std::vector<MeshPtr> chunks;
    std::vector<int> chunkIds;
    std::vector<FarTile> farTiles;
    uint64_t revision = 0;
    size_t vertices = 0;
    int updatedChunks = 0;
    qint64 buildMilliseconds = 0;
    qint64 farMilliseconds = 0;
    int updatedFarTiles = 0;
    std::shared_ptr<const AssetLibrary> assets;
    QRect exactArea;
    QRect worldArea;
    // Tied to the displayed snapshot, which can lag behind the editor by
    // multiple upload batches when a partition is moved or hidden.
    std::shared_ptr<const WorldPartitions> partitions;
    float seaSurface = 0;
    size_t waterVertices = 0;
    uint64_t sourceRevision = 0, sampleCount = 0, bufferBytes = 0;
    uint64_t epoch = 0;
    uint64_t updatedSamples = 0, colorBytes = 0;
    float surfaceError = 0;
    // True while the scene is an interactive low-cost preview.  The world
    // data is still authoritative; this flag only describes the derived mesh.
    bool provisional = false;
    QString error;
};
MeshPtr buildChunkMesh(const World &world, int chunkX, int chunkZ, uint64_t revision,
                       bool creationOnly = false, bool isolatedAsset = false, bool omitObjects = false,
                       bool overlayOnly = false);
std::set<int> editedTerrainChunks(const World &world, std::set<int> *overlays = nullptr);
MeshPtr buildSeaPreview(const MeshScene &scene, float surface);
std::vector<MeshScene::Object> buildCreationMeshes(const World &world, uint64_t revision,
                                                   std::vector<MeshScene::Cluster> *clusters = nullptr,
                                                   const MeshScene *previous = nullptr,
                                                   const QString &onlyPlacement = {}, uint64_t objectBudget = 0);
MeshPtr surfaceStudy(const World &w,int cap,bool continuous,const std::atomic_bool &cancel);
MeshPtr buildTerrainAssetPreview(const TerrainInstance &terrain, int maxSamples = 129);
using PreviewTints = std::map<std::tuple<int, int, int>, QVector3D>;
// Isolated previews use their own voxel sampler. Keep only resources needed
// to resolve block states instead of copying terrain and all scene assets.
World assetPreviewWorld(const World &source);
MeshPtr buildAssetGhost(World world, const StructureAsset &asset, const PreviewTints &tints = {},
                        QVector3D translation = {});
struct SculptMeshCache;
std::shared_ptr<SculptMeshCache> makeSculptCache();
std::vector<MeshPtr> sculptMeshes(SculptMeshCache &cache, World &world, const StructureAsset &asset,
                                   const std::map<std::tuple<int,int,int>,QString> &changes, int clip);
} // namespace wb
