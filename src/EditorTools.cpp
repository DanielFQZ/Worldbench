#include "Editor.h"
#include "McpServer.h"
#include "Viewport.h"
#include "core/Search.h"
#include <QBuffer>
#include <QClipboard>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QtConcurrent>
#include <cmath>
#include <stdexcept>

namespace {
QVariantMap vecMap(const QVector3D &v) {
    return {{"x", v.x()}, {"y", v.y()}, {"z", v.z()}};
}
} // namespace

QString Editor::resourceSummary() const {
    if (assetBusy())
        return "正在准备资源…";
    if (!m_world.assets)
        return "内置调试材质 · 尚未载入 Minecraft 资源";
    return QString("%1 · %2 个方块 · %3 个来源\n32 px 贴图预览 / 首帧 / JSON 模型\n跳过 %4 个无效条目 · 忽略 "
                   "%5 个 OptiFine 条目")
        .arg(m_world.assets->version.isEmpty() ? "资源包" : m_world.assets->version)
        .arg(m_world.assets->catalog.size())
        .arg(m_world.resourcePaths.size())
        .arg(m_world.assets->skippedEntries)
        .arg(m_world.assets->unsupportedEntries) +
           (m_world.assets->restoredFromDiskCache ? "\n资源读取：本地缓存" : "\n资源读取：JAR/ZIP 解析");
}
QString Editor::resourceDiagnostics() const {
    if (!m_world.assets)
        return {};
    auto lines = m_world.assets->warnings;
    if (m_world.assets->skippedEntries > 80)
        lines << QString("仅显示前 80 条跳过详情，共 %1 条。").arg(m_world.assets->skippedEntries);
    if (m_world.assets->unsupportedEntries)
        lines << "OptiFine CTM / 自定义颜色等专用效果尚未支持，普通纹理和 JSON 模型仍会加载。";
    return lines.isEmpty() ? "未发现需要跳过的资源条目。" : lines.join('\n');
}
QVariantList Editor::sceneNodes() const {
    QVariantList nodes;
    const auto &state = m_world.creation;
    const auto entries = m_sharedCatalog.value("entries").toObject();
    // locateReferenceAsset can switch back to project assets while the shared
    // shelf is open. Never scan a second catalog from a live outliner refresh.
    const bool projectElsewhere = !m_projectContentPath.isEmpty() && libraryScope() == "shared";
    auto locate = [&](const QString &id) {
        return (projectElsewhere || entries.contains(id)) ? id : QString{};
    };
    QHash<QString, QString> glyphs;
    for (const auto &asset : state.assets)
        glyphs.insert(asset.id, asset.isOpen() ? "open" : "closed");
    for (const auto &graph : state.graphs)
        glyphs.insert(graph.id, graph.surfaceMaterial ? "material" : "graph");
    for (const auto &preset : state.pcgAssets)
        glyphs.insert(preset.id, glyphs.value(preset.volume.graphId) == "material" ? "materialRange" : "range");
    QHash<QString,QString> groupSources;
    for(const auto &t:m_world.heights.instances)
        if(t.tiled() && t.tile.group==t.id)
            groupSources.insert(t.id,t.librarySourceId.isEmpty()?t.id:t.librarySourceId);
    for (auto it = m_world.heights.instances.rbegin(); it != m_world.heights.instances.rend(); ++it)
        if (!it->libraryOnly) {
            const QString key=it->tiled()?groupSources.value(it->tile.group):
                                it->librarySourceId.isEmpty()?it->id:it->librarySourceId;
            nodes << QVariantMap{{"id", it->id},
                             {"name", it->name + (it->enabled ? "" : "（隐藏）")},
                             {"kind", "heightmap"},
                             {"glyph", "terrain"},
                             {"assetId", locate(key)},{"librarySourceId",key},
                             {"visible", it->enabled},
                             {"active", it->id == m_world.heights.activeTarget}};
        }
    for (auto it = m_world.heights.layers.rbegin(); it != m_world.heights.layers.rend(); ++it)
        nodes << QVariantMap{{"id", it->id},
                             {"name", it->id == "terrain-base-1" ? QString("兼容全局雕刻层") : it->name},
                             {"kind", "terrain"},
                             {"glyph", "tool0"}, {"assetId", QString{}},
                             {"visible", it->enabled},
                             {"active", it->id == m_world.heights.activeTarget}};
    nodes << QVariantMap{{"id", "terrain-foundation"}, {"name", tr("基础地面")}, {"kind", "terrain"},
                         {"glyph", "terrain"}, {"assetId", QString{}},
                         {"visible", true}, {"active", m_world.heights.activeTarget == "terrain-foundation"}};
    for (auto it = m_world.creation.volumes.rbegin(); it != m_world.creation.volumes.rend(); ++it)
        nodes << QVariantMap{{"id", it->id},
                             {"name", it->name},
                             {"kind", "pcg-volume"},
                             {"glyph", glyphs.value(it->graphId, "graph")}, {"assetId", locate(it->graphId)},
                             {"visible", it->visible},
                             {"active", it->enabled}};
    for (auto it = m_world.creation.presets.rbegin(); it != m_world.creation.presets.rend(); ++it)
        nodes << QVariantMap{
            {"id", it->id}, {"name", it->name}, {"kind", "asset-instance"}, {"visible", it->enabled},
            {"glyph", glyphs.value(it->assetId, "closed")}, {"assetId", locate(it->assetId)}};
    QHash<QString,const wb::WaterNode *> water;
    for (const auto &n:m_world.creation.waterNodes) water.insert(n.id,&n);
    const auto groups=wb::waterSystems(m_world.creation);
    for (const auto &n:m_world.creation.waterNodes) {
        if (n.excludeSea) {
            nodes << QVariantMap{{"id",n.id},{"name",n.name},{"kind","water-node"},
                                 {"glyph","excludeSea"},{"assetId",QString{}},
                                 {"excludeSea",true},{"visible",n.enabled}};
            continue;
        }
        auto group=groups.constFind(n.id);
        if (group==groups.cend()) continue;
        const QString parent="water-system:"+n.id;
        const bool visible=std::any_of(group->begin(),group->end(),[&](const auto &id){const auto *child=water.value(id);return child && child->enabled;});
        QString sharedProfile;
        for (const auto &id : *group) {
            const auto *child = water.value(id);
            if (!child || child->basin) continue;
            if (child->individual) {
                if (child->alternate.value("useProfile").toBool())
                    sharedProfile = child->alternate.value("profileId").toString();
            } else if (child->useProfile) sharedProfile = child->profileId;
            break;
        }
        nodes << QVariantMap{{"id",parent},{"kind","water-system"},{"visible",visible},
            {"glyph","river"},{"assetId",locate(sharedProfile)},
            {"name",QString("水系 · %1  (%2)").arg(n.name).arg(group->size())}};
        for (const auto &id:*group) {
            const auto *child=water.value(id);
            if (!child) continue;
            const bool profiled = !child->basin && child->useProfile && !child->profileId.isEmpty();
            nodes << QVariantMap{{"id",id},{"parent",parent},{"name",child->name},{"kind","water-node"},
                                 {"glyph",child->basin ? "lake" : profiled ? "riverProfile" : "river"},
                                 {"assetId",profiled ? locate(child->profileId) : QString{}},
                                 {"basin",child->basin},{"visible",child->enabled}};
        }
    }
    QHash<QString, std::vector<const wb::RoadNode *>> networks;
    auto roadAsset = [&](const wb::RoadSettings &settings) {
        return settings.assets.size() == 1 ? locate(settings.assets.front().assetId) : QString{};
    };
    auto appendRoad = [&](const wb::RoadNode &n, const QString &parent){
        nodes << QVariantMap{{"id",n.id},{"name",n.name},{"kind","road-node"},
                             {"glyph","road"},{"assetId",roadAsset(n.style())},
                             {"visible",n.enabled},{"parent",parent}};
    };
    for (const auto &n : m_world.creation.roadNodes)
        if (n.network.isEmpty()) appendRoad(n,{});
        else networks[n.network].push_back(&n);
    for (const auto &n : m_world.creation.roadNodes) {
        if (n.network.isEmpty()) continue;
        const auto it=networks.constFind(n.network);
        if (it==networks.cend() || it->front()!=&n) continue;
        const QString parent="road-network:"+n.network;
        const bool visible=std::any_of(it->begin(),it->end(),[](auto *child){return child->enabled;});
        nodes << QVariantMap{{"id",parent},{"kind","road-network"},{"visible",visible},
                             {"glyph","road"},{"assetId",roadAsset(n.common)},
                             {"name",QString("路网 · %1  (%2)").arg(n.name).arg(it->size())}};
        for (const auto *child : *it) appendRoad(*child,parent);
    }
    nodes << QVariantMap{{"id","scene-sea"},{"name","海平面"},{"kind","sea"},{"visible",true},
                         {"glyph","water"},{"assetId",QString{}}};
    const auto e = environmentDetails();
    nodes << QVariantMap{
        {"id", "environment"}, {"name", "环境"}, {"kind", "environment"}, {"visible", e["enabled"]},
        {"glyph","environment"},{"assetId",QString{}}};
    for (auto pair : {std::pair{"sky", "天光 / 天空"},
                      {"sun", "太阳 · 平行光"},
                      {"atmosphere", "大气"},
                      {"water", "水面"}})
        nodes << QVariantMap{{"id", QString("environment-") + pair.first},
                             {"parent", "environment"},
                             {"name", QString("    ") + pair.second},
                             {"kind", "environment"},
                             {"glyph",QString::fromLatin1(pair.first) == "water" ? "water" : "sun"},
                             {"assetId",QString{}},
                             {"visible", e[pair.first]}};
    return nodes;
}

QVariantMap Editor::layerDetails() const {
    QString activeName = "基础地形实例";
    for (const auto &i : m_world.heights.instances) if (i.id == m_world.heights.activeTarget) activeName = i.name;
    const int active = m_world.heights.layerIndex(m_world.heights.activeTarget);
    if (active >= 0) activeName = m_world.heights.layers[active].name;
    int n = m_world.heights.layerIndex(m_selectedNode);
    if (n < 0)
        n = m_world.heights.layerIndex(m_world.heights.activeLayer);
    const auto &l = m_world.heights.layers[n];
    const bool foundation = m_selectedNode == "terrain-foundation";
    return {
        {"foundation", foundation},
        {"name", foundation ? QString("基础地形实例") : l.name},
        {"id", foundation ? QString("terrain-foundation") : l.id},
        {"enabled", l.enabled},
        {"removable", !foundation && n > 0},
        {"activeName", activeName},
        {"editedColumns", foundation ? (m_world.heights.foundation ? int(m_world.heights.foundation->heights.size()) : 0) : int(l.deltas->size())},
        {"sea_level", m_world.seaLevel},
        {"terrain_generator", m_world.heights.dense ? "heightmap" : m_world.heights.flat || !m_world.heights.variation ? "flat" : m_world.heights.generator == 1 ? "perlin-fbm-v1" : "legacy-sine"},
        {"size", m_world.width},
        {"width", m_world.width},
        {"depth", m_world.depth},
        {"originX", m_world.originX},
        {"originZ", m_world.originZ},
        {"minY", wb::World::MinY},
        {"maxY", wb::World::MaxY - 1},
        {"seaLevel", m_world.seaLevel},
        {"seed", double(m_world.seed)},
        {"overrideCells", foundation ? (m_world.heights.foundation ? int(m_world.heights.foundation->cells.size()) : 0) : int(m_world.overrides.size())}};
}
QString Editor::materialLabel() const {
    return m_world.palette[m_material].label();
}
namespace {
const wb::CatalogBlock *blockEntry(const wb::World &world, const QString &name) {
    if (world.assets) {
        const auto &catalog = world.assets->catalog;
        auto it = catalog.constFind(name);
        if (it != catalog.cend()) return &it.value();
    }
    const auto &extras = wb::supplementalBlocks();
    auto it = extras.constFind(name);
    return it != extras.cend() ? &it.value() : nullptr;
}
QVariantList stateOptions(const wb::CatalogBlock &entry, const wb::BlockState &selected) {
    QVariantList options;
    for (auto opt=entry.options.cbegin(); opt!=entry.options.cend(); ++opt)
        options.append(QVariantMap{{"key",opt.key()},{"values",opt.value()},
            {"value",selected.properties.value(opt.key(),entry.defaults.properties.value(opt.key()))}});
    return options;
}
}
QVariantList Editor::materialProperties() const {
    const auto &s = m_world.palette[m_material];
    const auto *entry = blockEntry(m_world, s.name);
    return entry ? stateOptions(*entry, s) : QVariantList{};
}
QVariantMap Editor::materialReference(const QString &state) const {
    const auto name=state.section('[',0,0).trimmed();
    if (name.isEmpty()) return {};
    if (const auto *entry = blockEntry(m_world, name)) {
        wb::BlockState selected;
        QString error;
        if (!wb::parseCreationBlock(state,selected,error)) selected=entry->defaults;
        QVariantMap row{{"name",name},{"title",entry->title},{"thumbnail",entry->thumbnailData},
            {"options",stateOptions(*entry, selected)},{"fallback",entry->preview && entry->preview->fallback}};
        if (wb::validSnow(entry->defaults)) row["color"]=QColor("#edf7ff");
        return row;
    }
    // A texture-only pack uses the built-in palette's model thumbnails.
    if (!m_world.assets || m_world.assets->catalog.isEmpty()) {
        for (const auto &row:blockCatalog(name))
            if (row.toMap().value("name")==name) return row.toMap();
    }
    // A project may reference other vanilla blocks before its pack is loaded.
    const auto title=wb::bundledBlockTitle(name);
    if (title.isEmpty()) return {};
    return {{"name",name},{"title",title},{"fallback",true},{"color",QColor("#92999b")}};
}
QVariantList Editor::blockCatalog(const QString &filter) const {
    std::vector<std::pair<int, QVariantMap>> ranked;
    auto add = [&](const QString &name, const QString &title, const QStringList &keys,
                   std::shared_ptr<const wb::BlockModel> model, const QString &thumbnail, int id) {
        const bool snow = name=="minecraft:snow" || name=="minecraft:snow_block";
        const auto swatch = !model->faces.empty() && wb::supplementalBlocks().contains(name) ?
            model->faces.front().color : QVector4D();
        int score = wb::searchScore(snow ? wb::searchKeys(name,title) : keys, filter);
        if (score < 0)
            return;
        const auto &color = wb::info(id < wb::BlockCount ? id : wb::Stone);
        ranked.push_back({score, QVariantMap{{"name", name},
                                             {"title", title},
                                             {"thumbnail", thumbnail},
                                             {"color", snow ? QColor("#edf7ff") : swatch.w()>0 ?
                                                 QColor::fromRgbF(swatch.x(),swatch.y(),swatch.z()) :
                                                 QColor::fromRgbF(color.r, color.g, color.b)},
                                             {"full",model->full && !model->translucent && !model->fallback && !model->faces.empty()},
                                             {"hasProperties", blockEntry(m_world,name) && !blockEntry(m_world,name)->options.empty()},
                                             {"fallback", model->fallback},
                                             {"diagnostic", model->diagnostic}}});
    };
    if (m_world.assets && !m_world.assets->catalog.isEmpty()) {
        for (auto i = m_world.assets->catalog.cbegin(); i != m_world.assets->catalog.cend(); ++i)
            add(i.key(), i->title, i->searchTerms, i->preview, i->thumbnailData, wb::BlockCount);
    } else
        for (int i = 0; i < wb::BlockCount; ++i) {
            auto name = m_world.palette[i].name, title = QString::fromUtf8(wb::info(i).name);
            QString thumbnail;
            if (m_world.assets) {
                const auto img = m_world.assets->thumbnails.value(m_world.models[i]->thumbnail);
                if (!img.isNull()) {
                    QByteArray png;
                    QBuffer b(&png);
                    b.open(QIODevice::WriteOnly);
                    img.save(&b, "PNG");
                    thumbnail = "data:image/png;base64," + QString::fromLatin1(png.toBase64());
                }
            }
            add(name, title, wb::searchKeys(name, title), m_world.models[i], thumbnail, i);
        }
    for (const auto &entry : wb::supplementalBlocks())
        if (!m_world.assets || !m_world.assets->catalog.contains(entry.name))
            add(entry.name, entry.title, entry.searchTerms, entry.preview, {}, wb::BlockCount);
    std::stable_sort(ranked.begin(), ranked.end(),
                     [](const auto &a, const auto &b) { return a.first < b.first; });
    QVariantList list;
    for (const auto &entry : ranked)
        list << entry.second;
    return list;
}
QVariantMap Editor::brushOptions() const {
    const auto &o = m_brushOptions;
    return {{"decay", o.decay},
            {"shape", o.shape},
            {"falloff", o.falloff},
            {"flattenMode", o.flattenMode},
            {"fillHoles", o.fillHoles},
            {"fillDepth", o.fillDepth},
            {"filterEnabled", o.filterEnabled},
            {"minHeight", o.minHeight},
            {"maxHeight", o.maxHeight},
            {"minSlope", o.minSlope},
            {"maxSlope", o.maxSlope},
            {"materialFilter", o.materialFilter},
            {"filterBlock", o.filterBlock}};
}
void Editor::setBrushOption(const QString &key, const QVariant &value) {
    endStroke();
    auto &o = m_brushOptions;
    if (key == "decay")
        o.decay = std::clamp(value.toDouble(), 0.0, 1.0);
    else if (key == "shape")
        o.shape = std::clamp(value.toInt(), 0, 1);
    else if (key == "falloff")
        o.falloff = std::clamp(value.toInt(), 0, 2);
    else if (key == "flattenMode")
        o.flattenMode = std::clamp(value.toInt(), 0, 2);
    else if (key == "fillHoles")
        o.fillHoles = value.toBool();
    else if (key == "fillDepth")
        o.fillDepth = std::clamp(value.toInt(), 1, 383);
    else if (key == "filterEnabled")
        o.filterEnabled = value.toBool();
    else if (key == "minHeight") {
        o.minHeight = std::clamp(value.toInt(), -63, 318);
        o.maxHeight = std::max(o.maxHeight, o.minHeight);
    } else if (key == "maxHeight") {
        o.maxHeight = std::clamp(value.toInt(), -63, 318);
        o.minHeight = std::min(o.minHeight, o.maxHeight);
    } else if (key == "minSlope") {
        o.minSlope = std::clamp(value.toInt(), 0, 90);
        o.maxSlope = std::max(o.maxSlope, o.minSlope);
    } else if (key == "maxSlope") {
        o.maxSlope = std::clamp(value.toInt(), 0, 90);
        o.minSlope = std::min(o.minSlope, o.maxSlope);
    } else if (key == "materialFilter")
        o.materialFilter = std::clamp(value.toInt(), 0, 2);
    else if (key == "filterBlock")
        o.filterBlock = value.toString();
    saveBrushProfile();
    emit changed();
}
QStringList Editor::defaultResourceSources() const {
    return QSettings().value("resources/defaultSources").toStringList();
}
void Editor::initializeResources() {
    const auto paths = defaultResourceSources();
    if (paths.isEmpty())
        emit resourceSetupRequested();
    else
        loadResources(paths, true);
}
void Editor::clearDefaultResources() {
    QSettings().remove("resources/defaultSources");
    m_defaultAssets.reset();
    m_defaultFingerprint.clear();
    emit changed();
}
QUrl Editor::dialogFolder(const QString &key) const {
    QString path = QSettings().value("dialogs/" + key).toString();
    if (!QDir(path).exists() || path.isEmpty())
        path = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    return QUrl::fromLocalFile(path);
}
void Editor::rememberDialogFolder(const QString &key, const QUrl &url, bool directory) {
    if (!url.isLocalFile())
        return;
    const auto path = directory ? url.toLocalFile() : QFileInfo(url.toLocalFile()).absolutePath();
    if (QDir(path).exists())
        QSettings().setValue("dialogs/" + key, path);
}
QString Editor::resourceFingerprint(const QStringList &paths) {
    QStringList parts;
    for (const auto &path : paths) {
        QFileInfo file(path);
        if (!file.exists() || !file.isFile())
            return {};
        parts << file.absoluteFilePath() << QString::number(file.size())
              << QString::number(file.lastModified().toMSecsSinceEpoch());
    }
    return parts.join('|');
}
void Editor::reportAssetProgress(int progress, const QString &message) {
    m_assetProgress = std::max(m_assetProgress, progress);
    m_assetStage = message;
    m_assetLog << QTime::currentTime().toString("HH:mm:ss") + "  " + message;
    while (m_assetLog.size() > 160)
        m_assetLog.removeFirst();
    emit assetProgressChanged();
}
void Editor::selectBlock(const QString &name) {
    if (assetBusy())
        return;
    endStroke();
    if (name.contains('[')) {
        wb::BlockState state;
        QString error;
        if (!wb::parseCreationBlock(name,state,error) ||
            (!wb::validSnow(state) && (!m_world.assets || !m_world.assets->validate(state,error)))) {
            emit failure(error.isEmpty() ? "请先加载包含该方块的资源" : error);
            return;
        }
        try {
            setMaterial(int(m_world.intern(state)));
        } catch (const std::exception &e) {
            emit failure(e.what());
        }
        return;
    }
    for (int i = 0; i < wb::BlockCount; ++i)
        if (m_world.palette[i].name == name) {
            setMaterial(i);
            return;
        }
    if (const auto *entry = blockEntry(m_world, name)) {
        try {
            setMaterial(int(m_world.intern(entry->defaults)));
        } catch (const std::exception &e) {
            emit failure(e.what());
        }
    }
}
void Editor::setBlockProperty(const QString &key, const QString &value) {
    if (assetBusy()) return;
    endStroke();
    auto s = m_world.palette[m_material];
    s.properties[key] = value;
    QString error;
    if (!wb::validSnow(s) && (!m_world.assets || !m_world.assets->validate(s, error))) {
        emit failure(error.isEmpty() ? "无效方块属性" : error);
        return;
    }
    try {
        setMaterial(int(m_world.intern(s)));
    } catch (const std::exception &e) {
        emit failure(e.what());
    }
}
void Editor::loadResources(const QStringList &paths, bool restoring, bool rememberDefault) {
    if (assetBusy() || exportBusy())
        return;
    endStroke();
    m_restoringAssets = restoring;
    m_rememberDefault = rememberDefault;
    // Top-face colour is part of material evaluation. Resource changes must
    // republish palette, paint and models together, including on project open.
    std::shared_ptr<wb::World> mapped;
    for(const auto &graph:m_world.creation.graphs) {
        if(graph.enabled && std::any_of(graph.nodes.begin(),graph.nodes.end(),
                [](const auto &node){return node.type=="color_blocks";})) {
            mapped=std::make_shared<wb::World>(m_world);
            break;
        }
    }
    if (paths.isEmpty()) {
        if(mapped) {
            mapped->setAssets({});
            QString error;
            if(!mapped->rebuildCreation(error)){emit failure(error);return;}
            m_world.palette=std::move(mapped->palette);
            m_world.generated=std::move(mapped->generated);
        }
        m_world.setAssets({});
        m_status = "已清除资源来源 · 使用内置调试材质";
        if (rememberDefault)
            clearDefaultResources();
        ++m_epoch;
        ++m_revision;
        m_recentGenerations.clear();
        ++m_resourceRevision;
        dirtyAll();
        emit catalogChanged();
        emit changed();
        return;
    }
    m_loadingFingerprint = resourceFingerprint(paths);
    auto cache = (restoring && !m_loadingFingerprint.isEmpty() && m_defaultFingerprint == m_loadingFingerprint)
                     ? m_defaultAssets
                     : nullptr;
    m_assetProgress = 0;
    m_assetLog.clear();
    m_assetsLoading = true;
    m_status = "正在加载资源…";
    reportAssetProgress(0, cache ? "复用本次运行中已解析的默认资源" : "读取资源来源，后台解析中");
    emit changed();
    emit resourceLoadStarted();
    const auto palette = m_world.palette;
    m_assetWatcher.setFuture(QtConcurrent::run([this, paths, palette, cache, mapped, revision=m_revision] {
        auto report = [this](int progress, const QString &message) {
            QMetaObject::invokeMethod(
                this, [this, progress, message] { reportAssetProgress(progress, message); },
                Qt::QueuedConnection);
        };
        AssetResult r;
        r.library = cache ? cache : wb::AssetLibrary::loadCached(paths, r.error, [&](int p, const QString &m) {
            report(p * 90 / 100, m);
        });
        if (r.library) {
            if(mapped) {
                report(92,"根据资源包顶面颜色重新选块");
                mapped->setAssets(r.library);
                if(!mapped->rebuildCreation(r.error)) {
                    r.library.reset();
                    return r;
                }
                r.mapped=mapped;
                r.revision=revision;
                r.models=std::move(mapped->models);
                return r;
            }
            report(92, "准备当前工程使用的方块模型");
            for (size_t i = 0; i < palette.size(); ++i) {
                r.models.push_back(r.library->model(palette[i]));
                if (i % 128 == 0)
                    report(92 + int(7 * i / palette.size()),
                           QString("工程模型 %1 / %2").arg(i + 1).arg(palette.size()));
            }
        }
        return r;
    }));
}
void Editor::importResource(const QUrl &url, bool overlay) {
    if (!url.isLocalFile()) {
        emit failure("请选择本地 JAR/ZIP 文件");
        return;
    }
    QStringList paths = overlay ? m_world.resourcePaths : QStringList{};
    if (paths.contains(url.toLocalFile())) {
        emit failure("该来源已经加载");
        return;
    }
    paths << url.toLocalFile();
    loadResources(paths, false, true);
}
void Editor::removeResource(int index) {
    auto paths = m_world.resourcePaths;
    if (index < 0 || index >= paths.size())
        return;
    if (index == 0)
        paths.clear();
    else
        paths.removeAt(index);
    loadResources(paths, false, true);
}
bool Editor::mcpEnabled() const {
    return m_mcp && m_mcp->enabled();
}
void Editor::setMcpEnabled(bool enabled) {
    if (qApp->property("automaticMcp").toBool())
        QSettings().setValue("automation/mcpEnabled",enabled);
    if (m_mcp)
        m_mcp->setEnabled(enabled);
    emit mcpActivityChanged();
    emit changed();
}
QString Editor::mcpConfiguration() const {
    return m_mcp ? m_mcp->configuration() : QString();
}
QString Editor::mcpActivity() const {
    return m_mcp ? m_mcp->activity() : QString();
}
void Editor::copyMcpConfiguration() {
    if (!mcpEnabled()) return;
    auto config=QJsonDocument::fromJson(mcpConfiguration().toUtf8()).object();
    auto servers=config["mcpServers"].toObject();
    auto server=servers["worldbench"].toObject();
    server["args"]=QJsonArray{};
    servers["worldbench"]=server;
    config["mcpServers"]=servers;
    QGuiApplication::clipboard()->setText(QString::fromUtf8(QJsonDocument(config).toJson(QJsonDocument::Indented)));
}
QJsonObject Editor::worldInfo() const {
    QJsonArray terrain;
    for (const auto &i : m_world.heights.instances)
        if (!i.libraryOnly)
            terrain.append(QJsonObject{{"id", i.id},
                                   {"asset",QJsonObject::fromVariantMap(terrainLink(i))},
                                   {"named_masks",QJsonArray::fromStringList(i.namedMasks.keys())},
                                   {"name", i.name},
                                   {"x", i.x},
                                   {"z", i.z},
                                   {"y", i.y},
                                   {"rotationX", i.rotationX},
                                   {"rotationY", i.rotationY},
                                   {"rotationZ", i.rotationZ},
                                   {"scaleX", i.scaleX},
                                   {"scaleY", i.scaleY},
                                   {"scaleZ", i.scaleZ},
                                   {"width", i.width},
                                   {"depth", i.depth},
                                   {"low", i.low},
                                   {"high", i.high},
                                   {"blend", i.blend},
                                   {"opacity", i.opacity},
                                   {"feather", i.feather},
                                   {"blendSmoothness", i.blendSmoothness},
                                   {"blendEdge", i.blendEdge},
                                   {"enabled", i.enabled},
                                   {"inverted", i.inverted},
                                   {"edited_columns", i.edits ? int(i.edits->heights.size()) : 0},
                                   {"edited_cells", i.edits ? int(i.edits->cells.size()) : 0},
                                   {"source", i.sourceName},
                                   {"scale",terrainScaleInfo(i)},
                                   {"pending",terrainPending(i.id)},
                                   {"mask", i.maskName}});
    QJsonArray sculptLayers;
    for (const auto &l : m_world.heights.layers)
        sculptLayers.append(QJsonObject{
            {"id", l.id}, {"name", l.name}, {"enabled", l.enabled}, {"columns", int(l.deltas->size())}});
    const auto creation = QJsonObject::fromVariantMap(creationState());
    QJsonObject rendering;
    if (auto *viewport = qobject_cast<Viewport *>(m_cameraController.data())) {
        auto m = viewport->renderMetrics();
        const int status = m->rendererStatus.load();
        const int limit = m->sharedLimit.load();
        const bool active = m->sharedActive.load();
        constexpr double mib = 1048576.;
        rendering = {{"cpu_submit_ms", m->submitMicros.load() / 1000.},
                     {"renderer_mode", viewport->rendererMode()},
                     {"renderer_status", status},
                     {"active_renderer", active ? (status == 3 ? "wicked_dxr" : "wicked") : "qt"},
                     {"dxr_active", active && status == 3},
                     {"dxr_capable", m->sharedRayCapable.load()},
                     {"dxr_pending", double(m->rayPending.load())},
                     {"dxr_instances", double(m->rayInstances.load())},
                     {"shared_active", active},
                     {"shared_limit", limit == 1 ? "geometry" : limit == 2 ? "texture" : limit == 3 ? "draw" : "none"},
                     {"shared_pending", double(m->sharedPending.load())},
                     {"shared_frame_dropped", double(m->sharedFrameDropped.load())},
                     {"shared_visible", double(m->sharedVisible.load())},
                     {"shared_drawn", double(m->sharedDrawn.load())},
                     {"shared_effect_meshes", double(m->sharedEffectMeshes.load())},
                     {"shared_drawn_effects", double(m->sharedDrawnEffects.load())},
                     {"shared_geometry_mib", m->sharedResidentBytes.load() / mib},
                     {"shared_geometry_budget_mib", m->sharedGeometryBudgetBytes.load() / mib},
                     {"shared_textures_mib", m->sharedTextureBytes.load() / mib},
                     {"shared_texture_budget_mib", m->sharedTextureBudgetBytes.load() / mib},
                     {"shared_frame_upload_mib", m->sharedUploadBytes.load() / mib},
                     {"dxgi_local_budget_mib", m->localBudgetBytes.load() / mib},
                     {"dxgi_process_usage_mib", m->localUsageBytes.load() / mib},
                     {"shared_token", double(m->sharedToken.load())},
                     {"shared_output_token", double(m->sharedOutputToken.load())},
                     {"upload_pending", m->renderedMeshRevision.load() != m_scene->revision},
                     {"upload_failed", m->uploadFailed.load()},
                     {"geometry_resident_mib", m->residentKiB.load() / 1024.},
                     {"effects_resident_mib", m->effectKiB.load() / 1024.},
                     {"rendered_mesh_revision", double(m->renderedMeshRevision.load())},
                     {"gpu_ms", m->gpuMicros.load() / 1000.},
                     {"pixel_width", m->pixelWidth.load()},
                     {"pixel_height", m->pixelHeight.load()},
                     {"render_scale", viewport->renderScale()},
                     {"shadow_quality", viewport->shadowQuality()},
                     {"object_triangles", m->objectTriangles.load()},
                     {"far_batches", m->objectBatches.load()},
                     {"object_lods", m->objectLods.load()}};
    }
    return {
        {"revision", double(m_revision)},
        {"rendering", rendering},
        {"full_render", QJsonObject::fromVariantMap(fullRender())},
        {"terrain_dependencies",
         QJsonObject{{"evaluated_material_columns",
                      double(m_world.generated ? m_world.generated->evaluatedSurfaceColumns : 0)},
                     {"sampled_scatter_columns",
                      double(m_world.generated ? m_world.generated->sampledScatterColumns : 0)}}},
        {"sculpt_layers", sculptLayers},
        {"active_sculpt_layer", m_world.heights.activeLayer},
        {"active_terrain_target", m_world.heights.activeTarget},
        {"terrain_solo", m_terrainSolo},
        {"foundation_terrain",
         QJsonObject{{"id", "terrain-foundation"},
                     {"fixed_transform", true},
                     {"edited_columns",
                      m_world.heights.foundation ? int(m_world.heights.foundation->heights.size()) : 0},
                     {"edited_cells",
                      m_world.heights.foundation ? int(m_world.heights.foundation->cells.size()) : 0}}},
        {"terrain_instances", terrain},
        {"creation", creation},
        {"library_scope", libraryScope()},
        {"library_path", m_sharedLibraryPath},
        {"project_content_path", m_projectContentPath},
        {"project_path", m_path},
        {"scene_id",activeSceneId()},
        {"scenes",QJsonArray::fromVariantList(projectScenes())},
        {"sea_level", m_world.seaLevel},
        {"terrain_generator", m_world.heights.dense ? "heightmap" : m_world.heights.flat || !m_world.heights.variation ? "flat" : m_world.heights.generator == 1 ? "perlin-fbm-v1" : "legacy-sine"},
        {"size", m_world.width},
        {"width", m_world.width},
        {"depth", m_world.depth},
        {"min", QJsonArray{m_world.originX, wb::World::MinY, m_world.originZ}},
        {"max", QJsonArray{m_world.originX + m_world.width - 1, wb::World::MaxY - 1,
                           m_world.originZ + m_world.depth - 1}},
        {"protected_y", wb::World::MinY},
        {"modified", modified()},
        {"minecraft_import",QJsonObject::fromVariantMap(minecraftReport())},
        {"resource_version", m_world.resourceVersion},
        {"resource_cache_hit", m_world.assets && m_world.assets->restoredFromDiskCache},
        {"palette_states", int(m_world.palette.size())},
        {"override_cells", int(m_world.overrides.size())},
        {"busy", commandBusy() || generatingTerrain()},
        {"terrain_job",m_terrainJob},
        {"region_job", regionJobInfo()},
        {"mesh_busy", meshBusy()},
        {"environment", wb::saveEnvironment(m_world.environment)},
        {"preview",
         QJsonObject{{"exact_chunks", int(m_scene->chunks.size())},
                     {"renderer", "adaptive_terrain_with_local_voxels"},
                     {"surface_failure", m_surfaceFailure},
                     {"surface_scope", "error-bounded terrain, sea, river surfaces and local voxels; "
                                       "sparse interaction preview has no certified height bound; "
                                       "distant cave/model geometry may be simplified"},
                     {"provisional", m_scene->provisional},
                     {"surface_error_bound", m_scene->provisional ? QJsonValue(QJsonValue::Null)
                                                                  : QJsonValue(m_scene->surfaceError)},
                     {"surface_samples", double(m_scene->sampleCount)},
                     {"updated_surface_samples", double(m_scene->updatedSamples)},
                     {"updated_surface_tiles", m_scene->updatedFarTiles},
                     {"surface_color_bytes", double(m_scene->colorBytes)},
                     {"surface_color_source",
                      "resolved top-face atlas average per column; no detailed texture mapping"},
                     {"mesh_bytes", double(m_scene->bufferBytes)},
                     {"terrain_memory_budget_bytes", double(terrainMemoryBytes())},
                     {"physical_memory_bytes", double(m_physicalMemoryBytes)},
                     {"terrain_memory_percent", m_terrainMemoryPercent},
                     {"source_revision", double(m_scene->sourceRevision)},
                     {"far_tiles", int(m_scene->farTiles.size())},
                     {"vertices", double(m_scene->vertices)},
                     {"water_vertices", double(m_scene->waterVertices)},
                     {"build_ms", double(m_scene->buildMilliseconds)},
                     {"far_ms", double(m_scene->farMilliseconds)}}},
        {"can_undo", canUndo()},
        {"can_redo", canRedo()},
        {"scene_nodes", QJsonArray::fromVariantList(sceneNodes())}};
}
QJsonObject Editor::executeTool(const QString &name, const QJsonObject &args) {
    auto integer = [](const QJsonValue &v, int lo, int hi) -> int {
        if (!v.isDouble() || !std::isfinite(v.toDouble()) || v.toDouble() != std::floor(v.toDouble()) ||
            v.toDouble() < lo || v.toDouble() > hi)
            throw std::runtime_error("整数参数缺失、类型错误或越界");
        return int(v.toDouble());
    };
    auto coord = [&](const QJsonValue &v, bool writable) {
        auto a = v.toArray();
        if (a.size() != 3)
            throw std::runtime_error("坐标必须为 [x,y,z]");
        std::array<int, 3> p{integer(a[0], m_world.originX, m_world.originX + m_world.width - 1),
                             integer(a[1], wb::World::MinY + (writable ? 1 : 0), wb::World::MaxY - 1),
                             integer(a[2], m_world.originZ, m_world.originZ + m_world.depth - 1)};
        return p;
    };
    if (name == "world_info")
        return worldInfo();
    if(name=="terrain_graph") {
        const auto action=args["action"].toString();
        const auto id=args["id"].toString();
        if(action=="inspect") {
            QJsonObject result{{"revision",double(m_revision)},{"job",m_terrainJob}};
            if(!id.isEmpty()) {
                auto graph=terrainGraph(id);
                if(graph.isEmpty())throw std::runtime_error("找不到已载入的地形");
                result["graph"]=QJsonObject::fromVariantMap(graph);
                result["pending"]=terrainPending(id);
                for(const auto &i:m_world.heights.instances)if(i.id==id)result["scale"]=terrainScaleInfo(i);
                result["states"]=QJsonObject::fromVariantMap(graphBuildStates(id,true));
            } else {
                QJsonArray loaded;
                for(const auto &t:m_world.heights.instances)
                    loaded.append(QJsonObject{{"id",t.id},{"name",t.name},{"library",t.libraryOnly},
                        {"pending",terrainPending(t.id)},{"scale",terrainScaleInfo(t)},{"width",t.image?t.image->width:0},{"depth",t.image?t.image->depth:0}});
                result["assets"]=loaded;
                result["node_types"]=wb::terrainCatalog();
            }
            return result;
        }
        if(action=="status"||action=="cancel") {
            if(args["job_id"].toString().isEmpty() || args["job_id"]!=m_terrainJob["job_id"])
                throw std::runtime_error("地形任务不存在或已被替换");
            if(action=="cancel")cancelTerrainGeneration();
            return m_terrainJob;
        }
    }
    if (name == "render_full_map") {
        const auto action = args.value("action").toString("status");
        if (action == "start") {
            if (args["expected_revision"].toDouble(-1) != double(m_revision))
                throw std::runtime_error("revision 已过期，请重新读取工程状态");
            QString error;
            if (!startFullRender(QUrl::fromLocalFile(args["path"].toString()),
                args.contains("width") ? integer(args["width"], 64, 4096) : 1280,
                args.contains("height") ? integer(args["height"], 64, 4096) : 720,
                args.contains("samples") ? integer(args["samples"], 1, 4) : 4, error))
                throw std::runtime_error(error.toStdString());
        } else {
            if (args.contains("job_id") && args["job_id"].toString() != m_fullRenderInfo["job_id"].toString())
                throw std::runtime_error("渲染任务已被新任务替换");
            if (action == "cancel") cancelFullRender();
            else if (action != "status") throw std::runtime_error("action 必须为 start/status/cancel");
        }
        return QJsonObject::fromVariantMap(fullRender());
    }
    if(name=="creation"&&args["action"].toString()=="model_inspect")return QJsonObject::fromVariantMap(structureEditor()->state());
    if (name == "creation" && args["action"].toString() == "cancel") {
        cancelCreation();
        return {{"cancel_requested", creationBusy()}};
    }
    if (name == "creation" && args.value("action").toString("inspect") == "inspect")
        return {{"revision", double(m_revision)},
                {"creation", QJsonObject::fromVariantMap(creationState())},
                {"node_types", wb::pcgNodeCatalog()}};
    if (name == "region_job") {
        const auto action = args["action"].toString();
        if (m_regionId.isEmpty() || args["job_id"].toString() != m_regionId)
            throw std::runtime_error("区域任务不存在或已被新任务替换");
        if (action == "cancel")
            cancelRegion();
        else if (action != "status")
            throw std::runtime_error("action 必须为 status 或 cancel");
        return regionJobInfo();
    }
    if (name == "catalog") {
        const QString query = args["query"].toString().trimmed();
        const int limit = args.contains("limit") ? integer(args["limit"], 1, 200) : 50;
        const bool explicitState = query.contains('[');
        wb::BlockState requested;
        QString error;
        if (explicitState && (query.size() > 256 || !wb::parseCreationBlock(query, requested, error)))
            throw std::runtime_error("无效方块状态查询");
        struct Match {
            int score;
            wb::BlockState state;
            QString title;
            QMap<QString, QStringList> options;
        };
        std::vector<Match> ranked;
        auto append = [&](const wb::BlockState &s, const QString &title,
                          const QMap<QString, QStringList> &options) {
            if (explicitState) {
                if (s.name != requested.name) return;
                auto selected = s;
                selected.properties.insert(requested.properties);
                if (selected != s && !wb::validSnow(selected) &&
                    (!m_world.assets || !m_world.assets->validate(selected, error))) return;
                ranked.push_back({0, selected, title, options});
                return;
            }
            const bool exact = s.name == query || s.name == "minecraft:" + query;
            const int score = exact ? 0 : wb::searchScore(wb::searchKeys(s.name, title), query);
            if (score >= 0) ranked.push_back({exact ? -1 : score, s, title, options});
        };
        if (m_world.assets && !m_world.assets->catalog.isEmpty())
            for (const auto &entry : std::as_const(m_world.assets->catalog))
                append(entry.defaults, entry.title, entry.options);
        else
            for (int i = 0; i < wb::BlockCount; ++i)
                append(m_world.palette[i], QString::fromUtf8(wb::info(i).name), {});
        for (const auto &entry : wb::supplementalBlocks())
            if (!m_world.assets || !m_world.assets->catalog.contains(entry.name))
                append(entry.defaults, entry.title, entry.options);
        std::stable_sort(ranked.begin(), ranked.end(), [](const auto &a, const auto &b) { return a.score < b.score; });
        const int total = int(ranked.size());
        QJsonArray blocks;
        for (int i = 0; i < std::min(limit, total); ++i) {
            const auto &entry = ranked[i];
            QJsonObject props;
            for (auto p = entry.options.cbegin(); p != entry.options.cend(); ++p)
                props[p.key()] = QJsonArray::fromStringList(p.value());
            blocks << QJsonObject{{"block", entry.state.label()}, {"title", entry.title}, {"properties", props}};
        }
        return {{"blocks", blocks}, {"matches", total}, {"truncated", total > limit}};
    }
    if (name == "read_region") {
        if (!m_pendingStrokes.empty())
            throw std::runtime_error("上一笔的程序化内容仍在更新，请等待 world_info.busy=false");
        auto a = coord(args["min"], false), b = coord(args["max"], false);
        int64_t count = 1;
        for (int i = 0; i < 3; ++i) {
            if (a[i] > b[i])
                throw std::runtime_error("min 必须小于等于 max");
            count *= b[i] - a[i] + 1;
        }
        if (count > 16384)
            throw std::runtime_error("读取区域最多 16384 方块");
        QJsonArray cells, palette;
        for (const auto &p : m_world.palette)
            palette << p.label();
        for (int y = a[1]; y <= b[1]; ++y)
            for (int z = a[2]; z <= b[2]; ++z)
                for (int x = a[0]; x <= b[0]; ++x)
                    cells << int(m_world.block(x, y, z));
        return {{"revision", double(m_revision)},
                {"palette", palette},
                {"order", "y,z,x; x fastest"},
                {"blocks", cells}};
    }
    if (name == "camera" || name == "screenshot") {
        Viewport *v = nullptr;
        for (auto *window : QGuiApplication::topLevelWindows())
            if (auto *quick = qobject_cast<QQuickWindow *>(window))
                if (auto *found = quick->findChild<Viewport *>("voxelViewport")) {
                    v = found;
                    break;
                }
        if (!v)
            throw std::runtime_error("视口不可用");
        if (name == "camera") {
            if (!args.isEmpty() && (commandBusy() || v->rawActive()))
                throw std::runtime_error("用户正在操作视口，请稍后重试");
            for (auto it = args.begin(); it != args.end(); ++it)
                if (it.key() != "position" && it.key() != "yaw" && it.key() != "pitch" && it.key() != "reset" && it.key() != "surface_view")
                    throw std::runtime_error(("Unknown camera parameter: " + it.key()).toStdString());
            if (args.contains("reset") && !args["reset"].isBool())
                throw std::runtime_error("reset must be boolean");
            auto pose=args;
            const auto mode=pose.take("surface_view");
            if(!mode.isUndefined() && (mode.toInt(-1)<0 || mode.toInt(-1)>2))
                throw std::runtime_error("Invalid surface view");
            if(!pose.isEmpty())v->applyCamera(pose);
            if(!mode.isUndefined())setSurfaceView(mode.toInt());
            return {{"camera", v->cameraText()},{"surface_view",surfaceView()}};
        }
        if (!m_surfaceFailure.isEmpty())
            throw std::runtime_error(m_surfaceFailure.toStdString());
        if (meshBusy())
            throw std::runtime_error("网格仍在更新，请等待 world_info.mesh_busy=false 再截图");
        auto img = v->window()->grabWindow();
        if (v->renderMetrics()->uploadFailed.load())
            throw std::runtime_error("显存上传失败，当前仍是上一完整画面；请重试上传后再截图");
        if (v->renderMetrics()->renderedMeshRevision.load() != m_scene->revision)
            throw std::runtime_error("画面仍在分批上传，请等待 world_info.rendering.upload_pending=false 再截图");
        if (img.isNull())
            throw std::runtime_error("窗口截图不可用");
        img = img.scaled(1280, 900, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        QByteArray data;
        QBuffer buffer(&data);
        buffer.open(QIODevice::WriteOnly);
        img.save(&buffer, "PNG");
        return {{"png", QString::fromLatin1(data.toBase64())}};
    }
    if ((commandBusy() && !(name == "undo" && canUndoPendingTransform())) || generatingTerrain())
        throw std::runtime_error("用户正在编辑或加载资源，请稍后重试");
    if (!args["expected_revision"].isDouble() || args["expected_revision"].toDouble() != double(m_revision))
        throw std::runtime_error("revision 已过期；请先读取 world_info，不得盲目重试写入");
    if(name=="terrain_graph") {
        const auto action=args["action"].toString(),id=args["id"].toString();
        if(action=="split" || action=="merge") {
            const bool split=action=="split";
            for(auto it=args.begin();it!=args.end();++it) {
                if(it.key()=="action" || it.key()=="id" || it.key()=="expected_revision")continue;
                if(!split || (it.key()!="columns" && it.key()!="rows"))
                    throw std::runtime_error("分片参数无效");
            }
            const int columns=split?integer(args["columns"],1,2):1;
            const int rows=split?integer(args["rows"],1,2):1;
            if(split && columns*rows==1)throw std::runtime_error("请选择两片或四片");
            QObject receiver;
            QString error;
            connect(this,&Editor::failure,&receiver,[&](const QString &message){error=message;});
            if(!tileTerrain(id,columns,rows))
                throw std::runtime_error(error.isEmpty()?"地形分片操作未提交":error.toStdString());
            return worldInfo();
        }
        if(action=="stage") {
            const auto graph=args["graph"].toObject();
            QString error;
            if(id.isEmpty() || graph["id"]!=id || !wb::validateDraft(graph,error) ||
               !stageTerrain(id,graph.toVariantMap()))
                throw std::runtime_error(error.isEmpty()?"地形草稿未提交，请核对标识和连线":error.toUtf8().constData());
            return {{"revision",double(m_revision)},{"id",id},{"pending",terrainPending(id)}};
        }
        const int edge=args.contains("edge")?integer(args["edge"],2,wb::MaxHeightmapEdge):0;
        if(action=="create" && !args.contains("id") && !args.contains("graph"))
            generateTerrain({}, {},integer(args["preset"],1,10),edge);
        else if(action=="build" && !id.isEmpty() && !args.contains("graph") && !args.contains("preset"))
            generateTerrain(id,terrainGraph(id),0,edge);
        else throw std::runtime_error("请使用 create 新建预设，或 stage 暂存后用 build 构建指定地形");
        if(!generatingTerrain())throw std::runtime_error("地形任务未启动，请检查地形标识");
        return m_terrainJob;
    }
    if (name == "height_region") {
        const auto a = args["min"].toArray(), b = args["max"].toArray();
        if (a.size() != 2 || b.size() != 2)
            throw std::runtime_error("坐标必须为 [x,z]");
        const int x = integer(a[0], m_world.originX, m_world.originX + m_world.width - 1);
        const int z = integer(a[1], m_world.originZ, m_world.originZ + m_world.depth - 1);
        const int mx = integer(b[0], x, m_world.originX + m_world.width - 1);
        const int mz = integer(b[1], z, m_world.originZ + m_world.depth - 1);
        const int offset = integer(args["offset"], -381, 381);
        QString error;
        if (!startHeightRegion(QRect(QPoint(x, z), QPoint(mx, mz)), offset, error))
            throw std::runtime_error(error.toStdString());
        return regionJobInfo();
    }
    if (name == "environment") {
        if (!args["changes"].isObject())
            throw std::runtime_error("changes must be an object");
        wb::Environment next;
        QString error;
        if (!wb::patchEnvironment(m_world.environment, args["changes"].toObject(), next, error))
            throw std::runtime_error(error.toStdString());
        setEnvironment(args["changes"].toObject().toVariantMap());
        return worldInfo();
    }
    if (name == "creation") {
        QObject feedback;
        QString creationError;
        connect(this, &Editor::failure, &feedback, [&](const QString &message) { creationError = message; });
        const auto action = args["action"].toString();
        bool ok = false;
        if(action=="terrain_asset") {
            for(auto key:{"include_edits","bundle","confirm"})
                if(args.contains(key) && !args[key].isBool())throw std::runtime_error("地形资产选项必须为布尔值");
            const auto asset=terrainAsset(args["id"].toString(),args["operation"].toString(),
                args["name"].toString(),args["include_edits"].toBool(true),args["bundle"].toBool(true),
                args["confirm"].toBool(false));
            if(asset.isEmpty())throw std::runtime_error(creationError.toStdString());
            return {{"revision",double(m_revision)},{"asset_id",asset}};
        }
        if(action=="scene_new" || action=="scene_switch") {
            if(modified())throw std::runtime_error("请先保存当前场景");
            auto key=args["id"].toString();
            if(action=="scene_new") {
                const auto old=m_sceneBook.index["scenes"].toObject();
                if(!createProjectScene(args["name"].toString(),{},m_world.width,m_world.depth,
                    m_world.seed,m_world.heights.baseHeight,m_world.seaLevel,{}))
                    throw std::runtime_error(creationError.toStdString());
                key.clear();
                for(const auto &k:m_sceneBook.index["scenes"].toObject().keys())if(!old.contains(k))key=k;
            }
            if(key.isEmpty() || !openProjectScene(key,false))
                throw std::runtime_error(creationError.isEmpty()?"场景无法打开":creationError.toStdString());
            return {{"revision",double(m_revision)},{"scene_id",key},{"busy",commandBusy()}};
        }
        if(action=="model_new"){
            auto id=structureEditor()->create(args["name"].toString(),args["kind"].toString());
            if(id.isEmpty())throw std::runtime_error(creationError.toStdString());
            return {{"revision",double(m_revision)},{"asset_id",id},{"model",QJsonObject::fromVariantMap(structureEditor()->state())}};
        }else if(action=="model_open")ok=structureEditor()->open(args["asset_id"].toString());
        else if(action=="model"){
            auto b=structureEditor();auto data=args["data"].toObject();
            if(b->gestureActive())throw std::runtime_error("用户正在拖动建筑，请稍后重试");
            if(data["draft_revision"].toDouble(-1)!=double(b->revision()))throw std::runtime_error("建筑草稿 revision 已变化，请重新读取 model_inspect");
            auto op=args["operation"].toString();
            if(op=="save")ok=b->save();
            else if(op=="save_as")ok=b->saveAs(data.value("name").toString(args["name"].toString()));
            else if(op=="undo"){b->undo();ok=true;}
            else if(op=="redo"){b->redo();ok=true;}
            else if(op=="select"){b->select(data["id"].toString(),data["toggle"].toBool());ok=true;}
            else ok=b->command(op,data.toVariantMap());
        }else if (action == "set_sea_level")
            ok = setSeaLevel(integer(args["y"], wb::World::MinY, wb::World::MaxY - 1));
        else if (action == "library_refresh")
            ok = refreshLibrary();
        else if (action == "library_scope") {
            setLibraryScope(args["kind"].toString());
            ok = libraryScope() == args["kind"].toString();
        } else if (action == "library_folder")
            ok = createAssetFolder(args["path"].toString());
        else if (action == "library_move_folder")
            ok = renameAssetFolder(args["path"].toString(), args["name"].toString());
        else if (action == "library_delete_folder")
            ok = removeAssetFolder(args["path"].toString());
        else if (action == "library_rename")
            ok = renameLibraryAsset(args["id"].toString(), args["name"].toString());
        else if (action == "library_move")
            ok = moveLibraryAsset(args["id"].toString(), args["path"].toString());
        else if (action == "library_copy")
            ok = copyLibraryAsset(args["id"].toString(), args["kind"].toString());
        else if (action == "library_delete")
            ok = removeLibraryAsset(args["id"].toString());
        else if (action == "import_minecraft") {
            if (modified()) throw std::runtime_error("请先保存当前工程再导入地图");
            auto data=args["data"].toObject();
            ok=importMinecraft(QUrl::fromLocalFile(args["path"].toString()),
                               QUrl::fromLocalFile(data["parent"].toString()),args["name"].toString(),data.toVariantMap());
        } else if (action == "project_copy")
            ok = copyProject(QUrl::fromLocalFile(args["path"].toString()), args["name"].toString());
        else if (action == "project_open")
            ok = open(QUrl::fromLocalFile(args["path"].toString()));
        else if (action == "project_save")
            ok = save();
        else if (action == "edit")
            ok = creationEdit(args["operation"].toString(), args["data"].toObject().toVariantMap());
        else if (action == "new_graph")
            ok = createPcgGraph(args["name"].toString(), args["surface_material"].toBool());
        else if (action == "split_graph")
            ok = splitMixedGraph(args["id"].toString());
        else if (action == "store_pcg_asset")
            ok = storePcgAsset(args["id"].toString());
        else if (action == "new_volume")
            ok = addPcgVolume(args["graph_id"].toString());
        else if (action == "import_asset")
            ok = importStructureAsset(QUrl::fromLocalFile(args["path"].toString()));
        else if (action == "place_asset")
            ok = placeAssetInstance(args["asset_id"].toString(),
                                    integer(args["x"], m_world.originX, m_world.originX + m_world.width - 1),
                                    integer(args["y"], -63, 319),
                                    integer(args["z"], m_world.originZ, m_world.originZ + m_world.depth - 1));
        else if (action == "file")
            ok = creationFile(args["operation"].toString(), args["id"].toString(),
                              QUrl::fromLocalFile(args["path"].toString()));
        else if (action == "cave_analysis")
            return QJsonObject::fromVariantMap(caveAnalysis(args["asset_id"].toString()));
        else
            throw std::runtime_error("未知创作操作");
        if (!ok)
            throw std::runtime_error(
                (creationError.isEmpty()
                     ? QString("创作操作失败；检查对象引用、参数、资源与生成预算。世界未提交。")
                     : creationError)
                    .toStdString());
        return {{"revision", double(m_revision)}, {"creation", QJsonObject::fromVariantMap(creationState())}, {"model",QJsonObject::fromVariantMap(structureEditor()->state())}};
    }
    if (name == "undo") {
        undo();
        return worldInfo();
    }
    if (name == "terrain_target") {
        const auto id = args["id"].toString();
        if (id != "terrain-foundation" && m_world.heights.layerIndex(id) < 0 &&
            std::none_of(m_world.heights.instances.begin(), m_world.heights.instances.end(),
                [&](const auto &i) { return i.id == id && !i.libraryOnly; }))
            throw std::runtime_error("绘制目标不存在或仅属于资产库");
        if (args.contains("solo") && !args["solo"].isBool()) throw std::runtime_error("solo 必须是布尔值");
        setSelectedNode(id);
        if (args.contains("solo")) setTerrainSolo(args["solo"].toBool());
        return worldInfo();
    }
    if (name == "sculpt_layer") {
        const auto action = args["action"].toString(), id = args["id"].toString();
        const int n = m_world.heights.layerIndex(id);
        if (action == "add") {
            if (m_world.heights.layers.size() >= 32)
                throw std::runtime_error("最多32个雕刻层");
            addSculptLayer();
        } else {
            if (n < 0)
                throw std::runtime_error("雕刻层不存在");
            if (action == "select")
                setActiveSculptLayer(id);
            else if (action == "visible") {
                if (!args["enabled"].isBool())
                    throw std::runtime_error("enabled必须是布尔值");
                setNodeVisible(id, args["enabled"].toBool());
            } else if (action == "remove") {
                if (n == 0)
                    throw std::runtime_error("基础层不能移除");
                setSelectedNode(id);
                removeSculptLayer();
            } else if (action == "rename") {
                auto name = args["name"].toString().trimmed();
                if (name.isEmpty() || name.size() > 128)
                    throw std::runtime_error("层名无效");
                setSelectedNode(id);
                renameSculptLayer(name);
            } else
                throw std::runtime_error("未知雕刻层操作");
        }
        return worldInfo();
    }
    if (name == "terrain_instance") {
        const auto &all=m_world.heights.instances;
        const auto it=std::find_if(all.begin(),all.end(),[&](const auto &i){return i.id==args["id"].toString();});
        QString error;
        if(!changeTerrain(int(it-all.begin()),args["changes"].toObject(),error))
            throw std::runtime_error(error.toStdString());
        return worldInfo();
    }
    if (name == "redo") {
        redo();
        return worldInfo();
    }
    if (name == "sculpt") {
        auto p = coord(args["position"], true);
        int tool = integer(args["tool"], 0, 5), radius = integer(args["radius"], 1, 16),
            strength = integer(args["strength"], 1, 4);
        if (tool == 2 || tool == 3) throw std::runtime_error("体积笔刷已移除；请选择抬升、整平、涂绘或平滑");
        int material = args.contains("material_id")
                           ? integer(args["material_id"], 0, int(m_world.palette.size()) - 1)
                           : int(wb::Stone);
        const QString target = args.contains("target_id") ? args["target_id"].toString() : m_world.heights.activeTarget;
        wb::TerrainStroke stroke(m_world, target);
        wb::Hit hit{true,
                    p[0],
                    p[1],
                    p[2],
                    QVector3D(float(p[0]), float(p[1]), float(p[2])),
                    {0, 1, 0},
                    m_world.block(p[0], p[1], p[2])};
        wb::BrushOptions options;
        if (args.contains("fill_holes")) {
            if (!args["fill_holes"].isBool())
                throw std::runtime_error("fill_holes 必须是布尔值");
            options.fillHoles = args["fill_holes"].toBool();
        }
        if (args.contains("fill_depth"))
            options.fillDepth = integer(args["fill_depth"], 1, 383);
        if (args.contains("decay")) {
            if (!args["decay"].isDouble() || !std::isfinite(args["decay"].toDouble()) ||
                args["decay"].toDouble() < 0 || args["decay"].toDouble() > 1)
                throw std::runtime_error("decay 必须为 0…1");
            options.decay = args["decay"].toDouble();
        }
        if (args.contains("shape"))
            options.shape = integer(args["shape"], 0, 1);
        if (args.contains("falloff"))
            options.falloff = integer(args["falloff"], 0, 2);
        if (args.contains("flatten_mode"))
            options.flattenMode = integer(args["flatten_mode"], 0, 2);
        stroke.stamp(hit, tool, radius, strength, wb::Block(material), args["reverse"].toBool(), options);
        auto command = stroke.finish("MCP 雕刻");
        if (!command.cells.empty() || !command.heights.empty() || command.editsAfter || command.creationAfter) {
            ++m_revision;
            if (!dirtyCommand(command))
                throw std::runtime_error("创作生成失败，修改已回滚");
            pushCommand(std::move(command));
        }
        return worldInfo();
    }
    auto parseBlock = [&](const QJsonValue &value) {
        if (!value.isString())
            throw std::runtime_error("block 必须为命名空间方块状态字符串");
        const QString text = value.toString();
        static const QRegularExpression rx("^([a-z0-9_.-]+:[a-z0-9_./-]+)(?:\\[([a-z0-9_=,]+)\\])?$");
        auto match = rx.match(text);
        if (!match.hasMatch())
            throw std::runtime_error("无效方块状态格式");
        wb::BlockState s{match.captured(1), {}};
        bool known = false;
        for (const auto &p : m_world.palette)
            if (p.name == s.name) {
                s = p;
                known = true;
                break;
            }
        if (const auto *entry = blockEntry(m_world, s.name)) {
            s = entry->defaults;
            known = true;
        }
        if (!known)
            throw std::runtime_error("未知方块；先导入对应版本 JAR 并查询 catalog");
        QSet<QString> keys;
        for (const auto &part : match.captured(2).split(',', Qt::SkipEmptyParts)) {
            auto pair = part.split('=');
            if (pair.size() != 2 || keys.contains(pair[0]))
                throw std::runtime_error("无效或重复方块属性");
            keys << pair[0];
            s.properties[pair[0]] = pair[1];
        }
        if (s.name=="minecraft:snow" || s.name=="minecraft:snow_block") {
            if (!wb::validSnow(s)) throw std::runtime_error("雪块不接受属性，雪层只接受 layers=1 至 8");
        } else if(wb::supplementalBlocks().contains(s.name)) {
            if(!s.properties.isEmpty())throw std::runtime_error("此地貌方块不接受属性");
        } else if (m_world.assets && m_world.assets->catalog.contains(s.name)) {
            QString error;
            if (!m_world.assets->validate(s, error))
                throw std::runtime_error(error.toStdString());
        } else {
            bool valid = false;
            for (const auto &p : m_world.palette)
                if (p == s)
                    valid = true;
            if (!valid)
                throw std::runtime_error("无资源时只接受内置状态");
        }
        return s;
    };
    struct Edit {
        std::array<int, 3> p;
        wb::BlockState state;
    };
    std::vector<Edit> edits;
    if (name == "set_blocks") {
        const auto entries = args["blocks"].toArray();
        if (entries.isEmpty() || entries.size() > 65536)
            throw std::runtime_error("blocks 必须包含 1–65536 项");
        QSet<uint64_t> seen;
        for (const auto &entry : entries) {
            auto o = entry.toObject();
            auto p = coord(o["position"], true);
            auto key = m_world.key(p[0], p[1], p[2]);
            if (seen.contains(key))
                throw std::runtime_error("批次包含重复坐标");
            seen << key;
            edits.push_back({p, parseBlock(o["block"])});
        }
    } else if (name == "fill_box") {
        auto a = coord(args["min"], true), b = coord(args["max"], true);
        int64_t count = 1;
        for (int i = 0; i < 3; ++i) {
            if (a[i] > b[i])
                throw std::runtime_error("min 必须小于等于 max");
            count *= b[i] - a[i] + 1;
        }
        if (count > 65536)
            throw std::runtime_error("单次填充最多 65536 方块");
        auto state = parseBlock(args["block"]);
        bool hollow = args["hollow"].toBool();
        for (int y = a[1]; y <= b[1]; ++y)
            for (int z = a[2]; z <= b[2]; ++z)
                for (int x = a[0]; x <= b[0]; ++x)
                    if (!hollow || x == a[0] || x == b[0] || y == a[1] || y == b[1] || z == a[2] || z == b[2])
                        edits.push_back({{x, y, z}, state});
    } else
        throw std::runtime_error("未知工具");
    // Validate and stage against a snapshot before changing the authoritative world.
    auto next = m_world;
    wb::Command command;
    command.label = "MCP " + name;
    for (const auto &edit : edits) {
        auto p = edit.p;
        auto block = next.intern(edit.state);
        auto key = next.key(p[0], p[1], p[2]);
        if (next.block(p[0], p[1], p[2]) == block)
            continue;
        auto old = next.overrides.find(key);
        int before = old == next.overrides.end() ? -1 : int(old->second);
        next.setBlock(p[0], p[1], p[2], block);
        auto current = next.overrides.find(key);
        int after = current == next.overrides.end() ? -1 : int(current->second);
        command.cells.push_back({key, before, after, m_world.terrainOverrideKeys.contains(key), false});
    }
    const int count = int(command.cells.size());
    if (count) {
        m_world = std::move(next);
        ++m_revision;
        if (!dirtyCommand(command))
            throw std::runtime_error("创作生成失败，修改已回滚");
        pushCommand(std::move(command));
    }
    auto result = worldInfo();
    result["changed_cells"] = count;
    return result;
}

void Editor::saveBrushProfile() {
    if (m_tool < 0 || m_tool > 5)
        return;
    QSettings settings;
    settings.beginGroup(QString("brush/%1").arg(m_tool));
    settings.setValue("radius", m_radius);
    settings.setValue("strength", m_strength);
    settings.setValue("options", brushOptions());
    const auto &state = m_world.palette[m_material];
    settings.setValue("block", state.name);
    QVariantMap properties;
    for (auto it = state.properties.begin(); it != state.properties.end(); ++it)
        properties[it.key()] = it.value();
    settings.setValue("properties", properties);
}
void Editor::restoreBrushProfile() {
    if (m_tool < 0 || m_tool > 5)
        return;
    QSettings settings;
    settings.beginGroup(QString("brush/%1").arg(m_tool));
    m_radius = std::clamp(settings.value("radius", 4).toInt(), 1, 16);
    m_strength = std::clamp(settings.value("strength", 4).toInt(), 1, 4);
    const auto saved = settings.value("options").toMap();
    auto bounded = [&](const char *key, int fallback, int lo, int hi) {
        return std::clamp(saved.value(key, fallback).toInt(), lo, hi);
    };
    auto &o = m_brushOptions;
    o = wb::BrushOptions{};
    o.decay = std::clamp(saved.value("decay", .5).toDouble(), 0.0, 1.0);
    o.shape = bounded("shape", 0, 0, 1);
    o.falloff = bounded("falloff", 0, 0, 2);
    o.flattenMode = bounded("flattenMode", 0, 0, 2);
    o.fillHoles = saved.value("fillHoles", false).toBool();
    o.fillDepth = bounded("fillDepth", 8, 1, 383);
    o.filterEnabled = saved.value("filterEnabled", false).toBool();
    o.materialFilter = bounded("materialFilter", 0, 0, 2);
    o.minHeight = bounded("minHeight", -63, -63, 318);
    o.maxHeight = std::max(o.minHeight, bounded("maxHeight", 318, -63, 318));
    o.minSlope = bounded("minSlope", 0, 0, 90);
    o.maxSlope = std::max(o.minSlope, bounded("maxSlope", 90, 0, 90));
    o.filterBlock = saved.value("filterBlock", "minecraft:stone").toString();
    wb::BlockState state{settings.value("block", "minecraft:stone").toString(), {}};
    const auto properties = settings.value("properties").toMap();
    for (auto it = properties.begin(); it != properties.end(); ++it)
        state.properties[it.key()] = it.value().toString();
    m_material = wb::Stone;
    for (size_t i = 0; i < m_world.palette.size(); ++i)
        if (m_world.palette[i] == state) {
            m_material = int(i);
            return;
        }
    QString error;
    if (m_world.assets && m_world.assets->validate(state, error))
        m_material = int(m_world.intern(state));
}
QVariantMap Editor::selection() const {
    return {{"valid", m_selection.isValid()}, {"minX", m_selection.left()},   {"minZ", m_selection.top()},
            {"maxX", m_selection.right()},    {"maxZ", m_selection.bottom()}, {"width", m_selection.width()},
            {"depth", m_selection.height()}};
}
void Editor::setSelection(int x0, int z0, int x1, int z1) {
    endStroke();
    m_selection =
        QRect(QPoint(std::min(x0, x1), std::min(z0, z1)), QPoint(std::max(x0, x1), std::max(z0, z1)))
            .intersected(QRect(m_world.originX, m_world.originZ, m_world.width, m_world.depth));
    emit changed();
}
void Editor::clearSelection() {
    endStroke();
    m_selection = {};
    m_selectionOnly = false;
    emit changed();
}
