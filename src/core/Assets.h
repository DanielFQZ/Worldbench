#pragma once
#include <QImage>
#include <QJsonObject>
#include <QMap>
#include <QVector2D>
#include <QVector3D>
#include <QVector4D>
#include <functional>
#include <memory>
#include <vector>

namespace wb {
struct BlockState {
    QString name;
    QMap<QString, QString> properties;
    bool operator==(const BlockState &) const = default;
    QString label() const;
};
// Only model faces explicitly marked for tinting can respond to biome markers.
enum class BiomeTint : uint8_t { None, Grass, Foliage, Water, Spruce, Birch, Lily, Untinted };
struct BiomeColors {
    int grass=-1, foliage=-1, water=-1;
    bool swamp=false;
};
struct ModelFace {
    QVector3D points[4];
    QVector2D uv[4];
    QVector3D normal;
    QVector4D color{1, 1, 1, 1};
    int cull = -1;
    BiomeTint tint=BiomeTint::None;
    bool doubleSided = false, unshaded = false;
};
struct BlockModel {
    // A complete optical volume has a boundary, but does not hide the
    // opaque backing visible through it. Partial models stay on their own
    // cullface rules, including panes and two-sided sheets.
    enum class OpticalCube { None, Ice, Glass };
    std::vector<ModelFace> faces;
    bool full = false, translucent = false, fallback = false;
    bool leafCube = false, magma = false;
    OpticalCube opticalCube = OpticalCube::None;
    float emission = 0; // Relative self-illumination, independent of face orientation.
    bool hidesFace(const BlockModel &neighbor, bool sameState) const {
        return (neighbor.full && !neighbor.translucent) || (leafCube && neighbor.leafCube) ||
               (sameState && translucent) ||
               (opticalCube != OpticalCube::None && neighbor.opticalCube != OpticalCube::None);
    }
    QString thumbnail, diagnostic;
};
struct CatalogBlock {
    QString name, title;
    QStringList searchTerms;
    QString thumbnailData;
    std::shared_ptr<const BlockModel> preview;
    QMap<QString, QStringList> options;
    BlockState defaults;
};
// Additional known states are interned on demand. Never renumber the saved palette.
const QMap<QString, CatalogBlock> &supplementalBlocks();
bool validSnow(const BlockState &state);
class AssetLibrary {
  public:
    QString version;
    QStringList sources;
    // Indexed in World::Biomes order and resolved from the active resource sources.
    std::vector<BiomeColors> biomeColors;
    QMap<QString, CatalogBlock> catalog;
    QImage atlas;
    QMap<QString, QImage> thumbnails;
    QStringList warnings;
    int skippedEntries = 0, unsupportedEntries = 0;
    using Progress = std::function<void(int, const QString &)>;
    static std::shared_ptr<AssetLibrary> load(const QStringList &paths, QString &error,
                                              Progress progress = {});
    // Disposable CPU data only; palettes and GPU resources belong to each project/renderer.
    static std::shared_ptr<AssetLibrary> loadCached(const QStringList &paths, QString &error,
                                                   Progress progress = {}, QString cacheDirectory = {});
    bool restoredFromDiskCache = false;
    std::shared_ptr<const BlockModel> model(const BlockState &state) const;
    bool validate(const BlockState &state, QString &error) const;

  private:
    QMap<QString, QJsonObject> m_models, m_states;
    QMap<QString, QRectF> m_uv;
    QJsonObject inherited(const QString &name, QStringList chain = {}) const;
    static std::shared_ptr<AssetLibrary> readCache(const QString &file, const QByteArray &key);
    bool writeCache(const QString &file, const QByteArray &key) const;
};
std::shared_ptr<const BlockModel> fallbackModel(int builtin, const BlockState &state = {});
QString bundledBlockTitle(const QString &id);
QImage whiteAtlas();
} // namespace wb
