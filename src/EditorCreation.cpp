#include "core/TerrainWater.h"
#include "core/SceneSurface.h"
#include "core/SurfaceElevation.h"
#include "Editor.h"
#include "Viewport.h"
#include <QBuffer>
#include <QCryptographicHash>
#include <QDir>
#include <QEventLoop>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScopedValueRollback>
#include <QSet>
#include <QUuid>
#include <QtConcurrent>
#include <QSettings>
#include "core/WpPalette.h"
#include "core/BlockPalette.h"
#include <algorithm>
#include <cmath>
#include <type_traits>
#include <utility>
namespace {
QString fresh(const char *prefix) {
    return QString(prefix) + "-" + QUuid::createUuid().toString(QUuid::Id128);
}
QVariantList rows(const QJsonArray &a) {
    return a.toVariantList();
}
QJsonArray xyz(float x, float y, float z) {
    return {x, y, z};
}
// Exchange files reference immutable sibling records. The project keeps its
// own indexed records so reopening a saved world never needs the source files.
constexpr qint64 ExchangeLimit = 64 * 1024 * 1024;
QString recordPath(const QString &manifest, const QString &hash) {
    return QFileInfo(manifest).dir().filePath("Worldbench.dependencies/" + hash + ".wbdep");
}
bool saveRecord(const QString &manifest, const QJsonObject &record, QString &hash, QString &error) {
    const auto bytes = QJsonDocument(record).toJson(QJsonDocument::Compact);
    if (bytes.size() > ExchangeLimit) {
        error = "单项资产依赖超过64MiB";
        return false;
    }
    hash = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
    const auto path = recordPath(manifest, hash);
    QFile existing(path);
    if (existing.open(QIODevice::ReadOnly) && existing.size() == bytes.size() && existing.readAll() == bytes)
        return true;
    existing.close();
    QSaveFile file(path);
    if (!QDir().mkpath(QFileInfo(path).absolutePath()) || !file.open(QIODevice::WriteOnly) ||
        file.write(bytes) != bytes.size() || !file.commit()) {
        error = "无法写入资产依赖 " + path;
        return false;
    }
    return true;
}
bool readRecord(const QString &manifest, const QString &hash, QJsonObject &record, QString &error) {
    static const QRegularExpression valid("^[a-f0-9]{64}$");
    QFile f(recordPath(manifest, hash));
    if (valid.match(hash).hasMatch() && f.size() <= ExchangeLimit && f.open(QIODevice::ReadOnly)) {
        const auto bytes = f.readAll();
        if (QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex() == hash.toLatin1()) {
            record = QJsonDocument::fromJson(bytes).object();
            if (!record.isEmpty())
                return true;
        }
    }
    error = "缺少或损坏的资产依赖，请同时复制 Worldbench.dependencies 目录：" + hash;
    return false;
}
bool graphManifest(const wb::CreationState &state, const wb::PcgGraph &graph, const QString &path,
                   QJsonObject &manifest, QString &error) {
    QJsonArray dependencies;
    qint64 total = 0;
    const auto refs = wb::scatterReferences(graph);
    for (const auto &asset : state.assets) {
        if (!refs.contains(asset.id))
            continue;
        QJsonArray markers;
        for (const auto &marker : state.caveMarkers)
            if (marker.assetId == asset.id)
                markers.append(marker.toJson());
        QString hash;
        if (!saveRecord(path, {{"asset", asset.toJson()}, {"caveMarkers", markers}}, hash, error))
            return false;
        total += QFileInfo(recordPath(path, hash)).size();
        if (total > ExchangeLimit) {
            error = "图的结构依赖超过64MiB";
            return false;
        }
        dependencies.append(QJsonObject{{"id", asset.id}, {"record", hash}});
    }
    manifest = {{"version", 2}, {"graph", graph.toJson()}, {"dependencies", dependencies}};
    return true;
}
bool loadIndexedGraph(wb::CreationState &state, const QJsonObject &manifest, const QString &path,
                      QString &graphId, QString &error) {
    if (!manifest.contains("dependencies"))
        return wb::indexGraph(state, manifest, graphId, error);
    wb::PcgGraph graph;
    if (manifest["version"].toInt() != 2 ||
        !wb::PcgGraph::fromJson(manifest["graph"].toObject(), graph, error))
        return false;
    for (const auto &existing : state.graphs)
        if (existing.id == graph.id) {
            graphId = existing.id;
            return true;
        }
    QJsonArray assets, markers;
    qint64 bytes = 0;
    for (const auto value : manifest["dependencies"].toArray()) {
        const auto ref = value.toObject();
        const auto id = ref["id"].toString();
        if (std::any_of(state.assets.begin(), state.assets.end(), [&](const auto &a) { return a.id == id; }))
            continue;
        QJsonObject record;
        const auto hash = ref["record"].toString();
        if (!readRecord(path, hash, record, error))
            return false;
        bytes += QFileInfo(recordPath(path, hash)).size();
        if (bytes > ExchangeLimit || record["asset"].toObject()["id"] != id) {
            error = "依赖标识不匹配或图的结构依赖超过64MiB";
            return false;
        }
        assets.append(record["asset"]);
        for (const auto marker : record["caveMarkers"].toArray())
            markers.append(marker);
    }
    return wb::indexGraph(state, {{"graph", graph.toJson()}, {"assets", assets}, {"caveMarkers", markers}},
                          graphId, error, true);
}
} // namespace
QVariantMap Editor::creationState() const {
    const bool cacheable = !m_creationStart && !m_creationPending;
    // During terrain generation the UI can read the new revision with the old
    // scatter counts. The worker then publishes a new generation at that same revision.
    if (cacheable && m_creationSummaryRevision == m_revision &&
        !m_creationSummaryGeneration.owner_before(m_world.generated) &&
        !m_world.generated.owner_before(m_creationSummaryGeneration))
        return m_creationSummary;
    QJsonObject data;
    QJsonArray graphs, volumes, presets, markers;
    for (auto &v : m_world.creation.graphs)
        graphs.append(v.toJson());
    for (auto &v : m_world.creation.volumes)
        volumes.append(v.toJson());
    for (auto &v : m_world.creation.presets)
        presets.append(v.toJson());
    for (auto &v : m_world.creation.caveMarkers)
        markers.append(v.toJson());
    data = {{"graphs", graphs},   {"volumes", volumes}, {"presets", presets},
            {"caveMarkers", markers}};
    QJsonArray assets;
    for (auto &a : m_world.creation.assets) {
        auto o = a.toJson(false);
        o["blockCount"] = int(a.blocks.size());
        assets.append(o);
    }
    data["assets"] = assets;
    QJsonArray profiles;
    for (const auto &p:m_world.creation.riverProfiles) profiles.append(p.toJson());
    data["riverProfiles"]=profiles;
    QJsonArray mappings;
    for(const auto &m:m_world.creation.mappings)mappings.append(m.toJson());
    data["mappings"]=mappings;
    data["waterNodes"]=QJsonArray::fromVariantList(waterNodes());
    data["waterEdges"]=QJsonArray::fromVariantList(waterEdges());
    QJsonArray roads, links;
    for (const auto &node : m_world.creation.roadNodes) roads.append(node.toJson());
    for (const auto &edge : m_world.creation.roadEdges) links.append(edge.toJson());
    data["structureRoadNodes"] = roads;
    data["structureRoadEdges"] = links;
    QJsonArray pcgAssets;
    for (const auto &a : m_world.creation.pcgAssets)
        pcgAssets.append(a.toJson());
    data["pcgAssets"] = pcgAssets;
    data["generatedCells"] = m_world.generated ? int(m_world.generated->cells.size()) : 0;
    data["diagnostics"] =
        QJsonArray::fromStringList(sceneWarnings());
    data["scatterCount"] = m_world.generated ? int(m_world.generated->scatterPoints.size()) : 0;
    data["library"] = QJsonArray::fromVariantList(libraryAssets());
    auto summary = data.toVariantMap();
    if (cacheable) {
        m_creationSummary = summary;
        m_creationSummaryGeneration = m_world.generated;
        m_creationSummaryRevision = m_revision;
    }
    return summary;
}
QVariantMap Editor::creationDetails() const {
    const auto &state = renderCreation();
    const bool network = m_selectedNode.startsWith("road-network:");
    if (!m_selectedNode.isEmpty()) {
        const auto networkId = network ? m_selectedNode.sliced(13) : QString{};
        for (const auto &n : state.roadNodes) {
            if (network ? networkId.isEmpty() || n.network != networkId : n.id != m_selectedNode) continue;
            auto row = network ? QVariantMap{} : n.toJson().toVariantMap();
            row["valid"] = true;
            row["id"] = m_selectedNode;
            row["kind"] = network ? "roadNetworks" : "roadNodes";
            row["style"] = (network ? n.common : n.style()).toJson().toVariantMap();
            row["systemId"] = n.network.isEmpty() ? QString{} : "road-network:" + n.network;
            if (network) {
                row["count"] = int(std::count_if(state.roadNodes.begin(), state.roadNodes.end(),
                    [&](const auto &item){ return item.network == networkId; }));
            } else {
                row["position"] = QVariantList{qRound(n.position.x()),wb::roadLevel(m_world,n),qRound(n.position.z())};
                row["minX"]=m_world.originX;row["maxX"]=m_world.originX+m_world.width-1;
                row["minZ"]=m_world.originZ;row["maxZ"]=m_world.originZ+m_world.depth-1;
                row["minY"]=wb::World::MinY+1;row["maxY"]=wb::World::MaxY-2;
            }
            return row;
        }
    }
    if (m_selectedNode.startsWith("water-system:")) {
        const auto members=wb::waterSystems(state).value(m_selectedNode.sliced(13));
        const QSet<QString> ids(members.begin(),members.end());
        if (ids.isEmpty()) return {};
        QVariantMap row{{"id",m_selectedNode},{"kind","waterSystems"},{"valid",true},{"count",members.size()}};
        for (const auto &n:state.waterNodes) if (ids.contains(n.id)) {
            if(!row.contains("fluid"))row["fluid"]=n.fluid().toVariantMap();
            const QString key=n.basin?"lake":"river";
            if (row.contains(key)) continue;
            auto style=n.individual?n.alternate:n.style();
            style["basin"]=n.basin;
            row[key]=style.toVariantMap();
        }
        return row;
    }
    for(const auto &n:state.waterNodes)if(n.id==m_selectedNode) {
        auto row=n.toJson().toVariantMap();
        row["kind"]="waterNodes";row["valid"]=true;
        const auto systems=wb::waterSystems(state);
        for (auto it=systems.cbegin();it!=systems.cend();++it)
            if (it.value().contains(n.id)) {row["systemId"]="water-system:"+it.key();break;}
        row["level"]=wb::waterLevel(m_world,n);
        row["seaExcluded"]=m_world.seaExcluded(qRound(n.position.x()),qRound(n.position.z()));
        if (n.basin && n.enabled) {
            const auto *c=m_world.channel(m_world.column(qRound(n.position.x()),qRound(n.position.z())));
            row["dry"]=!c || c->owner!=n.id || c->curtain<=c->bed;
        }
        row["minX"]=m_world.originX;row["maxX"]=m_world.originX+m_world.width-1;
        row["minZ"]=m_world.originZ;row["maxZ"]=m_world.originZ+m_world.depth-1;
        return row;
    }
    auto rowFor = [&](const auto &items, const QString &kind) -> QVariantMap {
        for (const auto &value : items)
            if (value.id == m_selectedNode) {
                auto row = value.toJson().toVariantMap();
                row["kind"] = kind;
                row["valid"] = true;
                auto version = [&](size_t hash) {
                    return QStringLiteral("project-") +
                           QString::number(qHashMulti(0, hash, quintptr(m_world.assets.get()), m_resourceRevision));
                };
                if (row.contains("graphId")) {
                    const auto *graph = wb::libraryGraph(state, row["graphId"].toString());
                    row["surfaceMaterial"] = graph && graph->surfaceMaterial;
                    if (graph) {
                        row["referenceName"] = graph->name;
                        row["referenceKey"] = version(qHash(graph->toJson()));
                    }
                    const auto source = row["sourceId"].toString();
                    if (!source.isEmpty())
                        for (const auto &terrain : m_world.heights.instances)
                            if (terrain.id == source) {
                                row["terrainKey"] = version(qHashMulti(0, quintptr(terrain.image.get()),
                                    terrain.width, terrain.depth, terrain.low, terrain.high, terrain.inverted));
                                break;
                            }
                } else if (kind == "presets") {
                    for (const auto &a : state.assets)
                        if (a.id == row["assetId"].toString()) {
                            row["referenceName"] = a.name;
                            row["referenceKey"] = version(qHashMulti(0, quintptr(a.blocks.identity()),
                                a.width, a.height, a.depth));
                            break;
                        }
                }
                return row;
            }
        return {};
    };
    for (auto row : {rowFor(state.volumes, "volumes"), rowFor(state.presets, "presets")})
        if (!row.isEmpty()) return row;
    return {{"valid", false}};
}
QVariantList Editor::rangeDependencies(const QString &id) const {
    QVariantList rows;
    if (const auto *graph = wb::libraryGraph(m_world.creation, id)) {
        const auto ids = wb::scatterReferences(*graph);
        for (const auto &asset : m_world.creation.assets)
            if (ids.contains(asset.id))
                rows.append(QVariantMap{{"id", asset.id}, {"name", asset.name}});
    }
    return rows;
}
QVariantList Editor::pcgGraphs() const {
    return creationState()["graphs"].toList();
}
QVariantMap Editor::mappingMaterial(const QVariantMap &row) const {
    if (row.value("block").toString().isEmpty()) return {};
    const auto sample=wb::materialTone(m_world,QJsonObject::fromVariantMap(row));
    return {{"color",QColor::fromRgb(sample.color).name()},{"fallback",sample.fallback}};
}
QString Editor::mappingTone(const QString &block) const {
    return QColor::fromRgb(wb::surfaceTone(m_world,block)).name();
}
QVariantList Editor::colorMappings(const QString &detailsFor) const {
    QVariantList result;
    QHash<QString,int> counts;
    for(const auto &g:m_world.creation.graphs)for(const auto &n:g.nodes)
        if(n.type=="color_blocks")++counts[n.parameters.value("mappingId").toString()];
    wb::SharedLibrary store(m_projectContentPath.isEmpty()?m_sharedLibraryPath:m_projectContentPath);
    QString error;
    const bool project=libraryScope()=="project" || m_projectContentPath.isEmpty();
    if(project)store.catalog=m_sharedCatalog;
    else if(!store.read(error))return result;
    const auto entries=store.entries();
    for(auto it=entries.constBegin();it!=entries.constEnd();++it) {
        auto row=it.value().toObject();
        if(row.value("kind")!="mapping")continue;
        const auto id=it.key();
        // Dropdowns use catalog metadata only. Read a full table only for
        // the single asset being edited or copied.
        if(!detailsFor.isEmpty() && id!=detailsFor)continue;
        QJsonObject params;
        if(detailsFor.isEmpty()) {
            result.append(QVariantMap{{"id",id},{"name",row.value("name").toString()},
                                      {"folder",row.value("folder").toString()},{"uses",counts.value(id)}});
            continue;
        }
        if(const auto *loaded=wb::colorMapping(m_world.creation,id))params=loaded->parameters;
        else {
            wb::World payload;
            if(!store.load(id,payload,error))continue;
            if(const auto *m=wb::colorMapping(payload.creation,id))params=m->parameters;
            else continue;
        }
        result.append(QVariantMap{{"id",id},{"name",row.value("name").toString()},
                                  {"folder",row.value("folder").toString()},{"parameters",params.toVariantMap()},{"uses",counts.value(id)}});
    }
    return result;
}
QVariantList Editor::mappingCandidates(const QString &graphId,const QString &nodeId) const {
    const auto *g=wb::libraryGraph(m_world.creation,graphId);
    if(!g)return {};
    for(const auto &n:g->nodes)if(n.id==nodeId && n.type=="color_blocks") {
        if(n.parameters["paletteGroup"].toInt())return wb::paletteEntries(n.parameters).toVariantList();
        for(const auto &edge:g->connections)if(edge.fromNode==nodeId && edge.toPort=="t")
            for(const auto &out:g->nodes)if(out.id==edge.toNode && out.type=="output_surface") {
                auto list=out.parameters["alternatives"].toArray();
                const double w=out.parameters["baseWeight"].toDouble();
                list.prepend(QJsonObject{{"block",out.parameters["block"].toString("minecraft:stone")},{"weight",w>0?w:1.}});
                return list.toVariantList();
            }
    }
    return {};
}
QVariantList Editor::mappingGraphs() const {
    QVariantList rows;
    for(const auto &graph:m_world.creation.graphs) {
        if(!graph.enabled || !graph.surfaceMaterial)continue;
        QSet<QString> maps,outputs;
        for(const auto &node:graph.nodes) {
            if(node.type=="color_blocks")maps.insert(node.id);
            if(node.type=="output_surface")outputs.insert(node.id);
        }
        if(std::any_of(graph.connections.begin(),graph.connections.end(),[&](const auto &edge){
            return maps.contains(edge.fromNode) && outputs.contains(edge.toNode) && edge.toPort=="t";
        }))rows.append(QVariantMap{{"name",graph.name},{"id",graph.id}});
    }
    return rows;
}
QVariantList Editor::pcgVolumes() const {
    QVariantList rows;
    for (const auto &volume : m_world.creation.volumes) {
        auto row = volume.toJson().toVariantMap();
        const auto r = wb::layerBounds(m_world,volume);
        row["footprint"] = QVariantList{r.x(), r.y(), r.width(), r.height()};
        rows.append(row);
    }
    return rows;
}
QVariantList Editor::structureAssets() const {
    return creationState()["assets"].toList();
}
QVariantList Editor::libraryAssets() const {
    if (m_libraryRevision == m_revision)
        return m_libraryRows;
    QVariantList rows;
    auto add = [&](const QString &id, const QString &name, const QString &kind, const QString &collection,
                   int width, int height, int depth, size_t previewKey) {
        rows.append(QVariantMap{
            {"id", id},
            {"name", name},
            {"kind", kind},
            {"previewKey",
             QString::number(qHashMulti(0, previewKey, quintptr(m_world.assets.get()), m_resourceRevision))},
            {"collection", collection},
            {"folder", m_world.creation.assetFolders.value(id)},
            {"width", width},
            {"height", height},
            {"depth", depth}});
    };
    for (const auto &a : m_world.creation.assets) {
        const auto kind = a.isOpen() ? QStringLiteral("open") : QStringLiteral("closed");
        add(a.id, a.name, kind, "assets", a.width, a.height, a.depth,
            qHashMulti(0, quintptr(a.blocks.identity()), a.width, a.height, a.depth));
    }
    for (const auto &a : m_world.creation.pcgAssets) {
        const auto size = a.volume.max - a.volume.min;
        const auto *graph = wb::libraryGraph(m_world.creation, a.volume.graphId);
        add(a.id, a.name, graph && graph->surfaceMaterial ? "materialRange" : "range", "pcgAssets", size.x(),
            size.y(), size.z(),
            qHashMulti(0, QJsonObject::fromVariantMap(graphData(a.id)), a.volume.toJson()));
    }
    for (const auto &g : m_world.creation.graphs)
        add(g.id, g.name, g.surfaceMaterial ? "material" : "graph", "graphs", 64, 64, 64, qHash(g.toJson()));
    for(const auto &m:m_world.creation.mappings)
        add(m.id,m.name,"mapping","mappings",m.parameters["candidates"].toArray().size(),1,1,qHash(m.toJson()));
    for (const auto &p:m_world.creation.riverProfiles)
        add(p.id,p.name,"riverProfile","riverProfiles",p.width,p.depth,1,qHash(p.toJson()));
    QSet<QString> representedTerrain;
    for (const auto &t : m_world.heights.instances)
        if (t.librarySourceId.isEmpty() && (!t.tiled() || t.id==t.tile.group)) representedTerrain.insert(t.id);
    for (const auto &t : m_world.heights.instances) {
        if (t.tiled() && t.tile.group!=t.id) continue;
        if (!t.librarySourceId.isEmpty()) {
            if (representedTerrain.contains(t.librarySourceId)) continue;
            // If the original scene instance was deleted, retain one usable
            // library representative while any copy still exists.
            representedTerrain.insert(t.librarySourceId);
        }
        add(t.id, t.name, "terrain", "terrains", t.width, t.high - t.low, t.depth,
            qHashMulti(0, quintptr(t.image.get()), t.width, t.depth, t.high - t.low, t.scaleX, t.scaleY,
                       t.scaleZ, t.inverted, t.rotationX, t.rotationY, t.rotationZ));
    }
    // Keep references to the loaded project meaningful when the browser
    // is displaying another library. The shelf itself still shows only its files.
    m_referenceRows.clear();
    QSet<QString> loaded;
    for (auto value : rows) {
        auto row=value.toMap();
        row["loaded"]=true;
        loaded.insert(row["id"].toString());
        m_referenceRows.append(row);
    }
    if (!m_inspectionOnly) {
        const auto shared=m_sharedCatalog["entries"].toObject();
        rows.clear();
        for (auto it=shared.begin();it!=shared.end();++it) {
            auto row=it.value().toObject();
            if (row["collection"] == "roadStyles" || row["kind"] == "road") continue;
            row.remove("thumbnail");
            row["previewKey"] = libraryThumbnailKey(row);
            const auto data=row.toVariantMap();
            rows.append(data);
            if (!loaded.contains(it.key())) m_referenceRows.append(data);
        }
    }
    m_libraryRevision = m_revision;
    m_libraryRows = rows;
    return rows;
}
QVariantList Editor::referenceAssets() const {
    if (m_libraryRevision!=m_revision) libraryAssets();
    return m_referenceRows;
}
QVariantMap Editor::fieldGraph(const QString &id) const {
    const auto *graph=wb::libraryGraph(m_world.creation,id);
    if (!graph) return {{"error","找不到选中的图"}};
    // Copy only the numerical field driving the output. The child compiler
    // evaluates its last node, so explicitly visit the result last.
    QSet<QString> outputs, used, exits;
    for (const auto &node:graph->nodes)
        if (node.type.startsWith("output_")) outputs.insert(node.id);
    for (const auto &c:graph->connections) {
        used.insert(c.fromNode);
        if (outputs.contains(c.toNode)) exits.insert(c.fromNode);
    }
    if (outputs.empty())
        for (const auto &node:graph->nodes)
            if (!used.contains(node.id)) exits.insert(node.id);
    if (exits.size()!=1) return {{"error",exits.empty()?"这张图没有已连接的数值输出":"图中有多个独立结果，请先将需要的分支创建为宏"}};
    const QString result=*exits.begin();
    QSet<QString> active=exits;
    for (int size=-1;size!=active.size();) {
        size=active.size();
        for (const auto &c:graph->connections)
            if (active.contains(c.toNode)) active.insert(c.fromNode);
    }
    auto child=*graph;
    std::erase_if(child.nodes,[&](const auto &n){return !active.contains(n.id);});
    std::erase_if(child.connections,[&](const auto &c){return !active.contains(c.toNode);});
    std::stable_partition(child.nodes.begin(),child.nodes.end(),[&](const auto &n){return n.id!=result;});
    return {{"graph",child.toJson().toVariantMap()}};
}
namespace {
QString numberedName(QString base, const QSet<QString> &used, bool alwaysNumber) {
    if (base.isEmpty())
        base = "未命名资产";
    if (!alwaysNumber && !used.contains(base.toCaseFolded()))
        return base;
    for (int i = 1;; ++i) {
        const auto suffix = QString::number(i);
        QString candidate = base.left(128 - suffix.size()) + suffix;
        if (!used.contains(candidate.toCaseFolded()))
            return candidate;
    }
}
QString instanceName(const QString &base, const wb::CreationState &state) {
    QSet<QString> used;
    for (const auto &p : state.presets)
        used.insert(p.name.toCaseFolded());
    for (const auto &v : state.volumes)
        used.insert(v.name.toCaseFolded());
    return numberedName(base, used, true);
}
} // namespace
bool Editor::prepareLibraryNames(wb::CreationState &creation, std::vector<wb::TerrainInstance> &terrains,
                                 bool migrate, QString &error) const {
    QHash<QString, QString> existing;
    if (!migrate)
        for (const auto &v : libraryAssets()) {
            const auto row = v.toMap();
            existing.insert(row["id"].toString(), row["name"].toString());
        }
    // Local project versions define edits; unloaded shared assets reserve names.
    QSet<QString> used, localIds;
    auto rememberLocal = [&](const auto &items) { for (const auto &a : items) { localIds.insert(a.id); if (!migrate) existing[a.id] = a.name; } };
    rememberLocal(m_world.creation.assets); rememberLocal(m_world.creation.graphs);
    rememberLocal(m_world.creation.riverProfiles);
    rememberLocal(m_world.creation.mappings);
    rememberLocal(m_world.creation.pcgAssets); rememberLocal(m_world.heights.instances);
    auto markNext = [&](const auto &items) { for (const auto &a : items) localIds.insert(a.id); };
    markNext(creation.riverProfiles);
    markNext(creation.mappings);
    markNext(creation.assets); markNext(creation.graphs); markNext(creation.pcgAssets); markNext(terrains);
    if (!migrate) for (auto it = existing.begin(); it != existing.end(); ++it)
        if (!localIds.contains(it.key())) used.insert(it.value().toCaseFolded());
    QList<QString *> additions, renames;
    auto collect = [&](auto &items) {
        for (auto &a : items) {
            if (!existing.contains(a.id))
                additions.append(&a.name);
            else if (existing[a.id] != a.name)
                renames.append(&a.name);
            else
                used.insert(a.name.toCaseFolded());
        }
    };
    collect(creation.assets);
    collect(creation.graphs);
    collect(creation.pcgAssets);
    collect(creation.riverProfiles);
    collect(creation.mappings);
    collect(terrains);
    for (auto *name : renames) {
        *name = name->trimmed();
        if (name->isEmpty() || name->size() > 128 || used.contains(name->toCaseFolded())) {
            error = "资产名为空、超过128字或与已有资产重名";
            return false;
        }
        used.insert(name->toCaseFolded());
    }
    for (auto *name : additions) {
        *name = numberedName(name->trimmed().left(128), used, false);
        used.insert(name->toCaseFolded());
    }
    if (migrate)
        for (auto &p : creation.presets) {
            static const QRegularExpression legacy("^资产实例 [0-9]+$");
            if (legacy.match(p.name).hasMatch())
                for (const auto &a : creation.assets)
                    if (a.id == p.assetId) {
                        p.name = instanceName(a.name, creation);
                        break;
                    }
        }
    return true;
}
bool Editor::createAssetFolder(const QString &path) {
    if (commandBusy() || exportBusy()) return false;
    if (path.isEmpty() || !wb::SharedLibrary::validFolder(path)) { emit failure("文件夹名称无效"); return false; }
    wb::SharedLibrary store(m_sharedLibraryPath); QString error;
    if (!store.begin(error)) { emit failure(error); return false; }
    auto folders = store.catalog["folders"].toArray();
    for (const auto f : folders) if (f.toString().compare(path, Qt::CaseInsensitive) == 0) return false;
    if (path.contains('/') && !folders.contains(path.section('/', 0, -2))) return false;
    folders.append(path); store.catalog["folders"] = folders;
    if (!store.commit(error)) { emit failure(error); return false; }
    m_sharedCatalog = store.catalog; m_libraryRevision = 0; ++m_revision; emit changed(); return true;
}
bool Editor::removeAssetFolder(const QString &path) {
    if (commandBusy() || exportBusy()) return false;
    const auto reason = libraryDeleteReason({}, path);
    if (!reason.isEmpty()) {
        emit failure(reason);
        return false;
    }
    wb::SharedLibrary store(m_sharedLibraryPath); QString error;
    if (!store.trashFolder(path, error)) {
        emit failure(error);
        return false;
    }
    m_world.creation.folders.removeAll(path);
    return refreshLibrary();
}
bool Editor::moveLibraryAsset(const QString &id, const QString &folder) {
    if (m_sharedCatalog["entries"].toObject().contains(id)) return writeLibraryMetadata(id, "folder", folder);
    auto next = m_world.creation;
    if (!folder.isEmpty() && !next.folders.contains(folder))
        return false;
    for (const auto &v : libraryAssets())
        if (v.toMap()["id"] == id) {
            if (folder.isEmpty())
                next.assetFolders.remove(id);
            else
                next.assetFolders[id] = folder;
            return commitCreation(std::move(next), "移动库资产");
        }
    return false;
}
bool Editor::renameLibraryAsset(const QString &id, const QString &name) {
    if (m_sharedCatalog["entries"].toObject().contains(id))
        return writeLibraryMetadata(id, "name", name.trimmed());
    if (!prepareLibraryAsset(id)) return false;
    for (const auto &v : libraryAssets()) {
        const auto row = v.toMap();
        if (row["id"] != id)
            continue;
        if (row["collection"] == "terrains") {
            auto next = m_world.heights.instances;
            for (auto &t : next)
                if (t.id == id)
                    t.name = name;
            commitTerrain(std::move(next), "重命名地貌");
            for (const auto &t : m_world.heights.instances)
                if (t.id == id)
                    return t.name == name.trimmed();
        }
        return creationEdit(
            "patch", {{"kind", row["collection"]}, {"id", id}, {"changes", QVariantMap{{"name", name}}}});
    }
    return false;
}
bool Editor::storePcgAsset(const QString &id) {
    wb::PcgAsset asset;
    auto next = m_world.creation;
    auto volume = std::find_if(next.volumes.begin(), next.volumes.end(), [&](auto &v) { return v.id == id; });
    if (volume == next.volumes.end())
        return false;
    auto graph = std::find_if(next.graphs.begin(), next.graphs.end(),
                              [&](auto &g) { return g.id == volume->graphId; });
    if (graph == next.graphs.end())
        return false;
    asset.id = fresh("pcg-asset");
    asset.name = volume->name;
    asset.volume = *volume;
    asset.volume.sourceId.clear();
    if(asset.volume.scope=="terrain")asset.volume.scope="polygon";
    asset.volume.enabled = asset.volume.visible = true;
    const int centerX = int((volume->min.x() + volume->max.x()) * .5f),
              centerZ = int((volume->min.z() + volume->max.z()) * .5f);
    const auto anchor =
        QVector3D(float(centerX), float(m_world.height(centerX, centerZ) + 1), float(centerZ));
    asset.volume.min -= anchor;
    asset.volume.max -= anchor;
    next.pcgAssets.push_back(asset);
    return commitCreation(std::move(next), "PCG范围加入资产库");
}
QVariantList Editor::assetPresets() const {
    return creationState()["presets"].toList();
}
QVariantList Editor::caveMarkers() const {
    return creationState()["caveMarkers"].toList();
}
QVariantMap Editor::graphData(const QString &id) const {
    if (const auto *graph = wb::libraryGraph(m_world.creation, id))
        return positionedGraph(graph->toJson(),false);
    return {};
}
QVariantMap Editor::assetData(const QString &id) const {
    for (auto &a : m_world.creation.assets)
        if (a.id == id) {
            auto data = a.toJson(false);
            QJsonArray blocks;
            size_t step = std::max(size_t(1), (a.blocks.size() + 8191) / 8192);
            for (size_t i = 0; i < a.blocks.size(); i += step) {
                auto &b = a.blocks[i];
                blocks.append(QJsonArray{b.x, b.y, b.z, b.state});
            }
            data["resourceRevision"] = double(m_resourceRevision);
            data["previewBlocks"] = blocks;
            data["blockCount"] = int(a.blocks.size());
            return data.toVariantMap();
        }
    return {};
}
std::shared_ptr<const wb::CaveAnalysis> Editor::cachedCaveAnalysis(const QString &id, bool retryCancelled) {
    const auto found = std::find_if(m_world.creation.assets.begin(), m_world.creation.assets.end(),
                                    [&](const auto &asset) { return asset.id == id; });
    if (found == m_world.creation.assets.end()) return {};
    std::vector<wb::CaveMarker> markers;
    for (const auto &m : m_world.creation.caveMarkers)
        if (m.assetId == id) markers.push_back(m);
    const auto &asset = *found;
    if (m_caveCache && m_caveAsset.id == id && m_caveAsset.width == asset.width &&
        m_caveAsset.height == asset.height && m_caveAsset.depth == asset.depth &&
        m_caveAsset.blocks == asset.blocks && m_caveMarkers == markers &&
        !(retryCancelled && m_caveCache->cancelled))
        return m_caveCache;
    if (assetBusy()) return {};
    const auto snapshot = asset;
    const auto revision = m_revision;
    auto control = std::make_shared<CreationControl>();
    m_creationControl = control;
    m_creationBusy = m_creationCancellable = true;
    emit changed();
    QFutureWatcher<wb::CaveAnalysis> watcher;
    QEventLoop loop;
    connect(&watcher, &QFutureWatcherBase::finished, &loop, &QEventLoop::quit);
    watcher.setFuture(QtConcurrent::run([snapshot, markers, control] {
        try {
            return wb::analyzeAssetCave(snapshot, markers, [control] { return !control->cancelled.load(); });
        } catch (const std::exception &) {
            wb::CaveAnalysis failed;
            failed.diagnostics = {"洞穴分析失败或内存不足，工程未修改"};
            return failed;
        }
    }));
    loop.exec();
    auto result = std::make_shared<const wb::CaveAnalysis>(watcher.result());
    // Publish cache before notification: refreshing QML can re-enter this reader.
    if (m_revision == revision) {
        m_caveAsset = snapshot;
        m_caveMarkers = std::move(markers);
        m_caveCache = result;
    }
    m_creationBusy = m_creationCancellable = false;
    m_creationControl.reset();
    emit creationProgressChanged();
    emit changed();
    return m_revision == revision ? result : nullptr;
}
QVariantMap Editor::caveAnalysis(const QString &id) {
    const auto r = cachedCaveAnalysis(id, true);
    if (!r) return {{"valid", false}, {"diagnostics", QStringList{"资产不存在或当前操作未结束"}}};
    return {{"valid", r->valid}, {"cancelled", r->cancelled},
            {"interior", r->interior}, {"portals", r->portals},
            {"chambers", r->chambers}, {"unconfirmedChambers", r->unconfirmedChambers},
            {"diagnostics", r->diagnostics}};
}

bool Editor::beginCreationParameterEdit(bool instancePose) {
    if ((commandBusy() && !(instancePose && canResumeNetworkDrag())) || exportBusy()) return false;
    if (instancePose) {
        const auto selected = [this](const auto &item) { return item.id == m_selectedNode; };
        const auto &state = m_world.creation;
        if (generatingTerrain() || (!std::any_of(state.presets.begin(), state.presets.end(), selected) &&
            !std::any_of(state.volumes.begin(), state.volumes.end(), selected))) return false;
        m_strokeTimer.stop();
        if (m_strokeCancel) m_strokeCancel->store(true);
    }
    m_instanceParameterEdit = instancePose;
    m_parameterStart = m_parameterPending = instanceCreationStart();
    return true;
}
bool Editor::previewCreationParameter(const QString &action, const QVariantMap &data) {
    if (!m_parameterStart || (action != "patch" && action != "graph")) return false;
    if (m_instanceParameterEdit) {
        // Only the selected instance's numeric pose may supersede a pending
        // generation. Keep all asset, graph and reference edits isolated.
        if (action != "patch" || data.value("id").toString() != m_selectedNode) return false;
        const auto kind = data.value("kind").toString();
        const auto changes = data.value("changes").toMap();
        if (changes.size() != 1) return false;
        const auto key = changes.firstKey();
        if (kind == "presets") {
            if (key != "position" && key != "scale" && key != "rotation") return false;
        } else if (kind == "volumes") {
            if (key != "min" && key != "max" && key != "rotation") return false;
        } else return false;
    }
    QScopedValueRollback<bool> preview(m_previewingParameter, true);
    return creationEdit(action, data);
}
void Editor::endCreationParameterEdit(bool cancel) {
    if (!m_parameterStart) return;
    auto next = m_parameterPending;
    auto before = std::move(m_parameterStart);
    m_parameterPending.reset();
    if (std::exchange(m_instanceParameterEdit, false)) {
        if (!cancel && next && *next != *before && *before == m_world.creation) {
            wb::Command command;
            command.label = "变换创作实例";
            command.creationBefore = std::move(before);
            command.creationAfter = std::move(next);
            m_world.creation = *command.creationAfter;
            queueInstanceTransform(std::move(command));
            return;
        }
        if (!m_pendingStrokes.empty()) m_strokeTimer.start();
        emit changed();
        return;
    }
    if (!cancel && next && *next != m_world.creation)
        commitCreation(*next, "调整创作参数");
    // Also restore value bindings after cancellation/no-op/failed validation.
    emit changed();
}
namespace {
// Rebuild only after topology changes. A newly split component keeps its own
// copy of the shared settings. Single nodes are editable without a parent.
void groupRoads(wb::CreationState &state) {
    QHash<QString, QStringList> neighbors;
    QHash<QString, wb::RoadNode *> lookup;
    for (auto &n : state.roadNodes) lookup.insert(n.id, &n);
    for (const auto &e : state.roadEdges) {
        neighbors[e.from].append(e.to);
        neighbors[e.to].append(e.from);
    }
    QSet<QString> visited, claimed;
    for (auto &first : state.roadNodes) {
        if (visited.contains(first.id)) continue;
        visited.insert(first.id);
        QStringList queue{first.id};
        for (qsizetype i=0; i<queue.size(); ++i) {
            for (const auto &id : neighbors.value(queue[i])) {
                if (visited.contains(id) || !lookup.contains(id)) continue;
                visited.insert(id);
                queue.append(id);
            }
        }
        if (queue.size()==1) {
            first.network.clear();
            first.common=first.style();
            first.individual=false;
            continue;
        }
        auto network=first.network;
        if (network.isEmpty() || claimed.contains(network)) network=fresh("network");
        claimed.insert(network);
        for (const auto &id : queue) lookup.value(id)->network=network;
    }
}

bool joinRoads(wb::CreationState &state, const QString &from, const QString &to, QString &error) {
    auto node=[&](const QString &id){
        return std::find_if(state.roadNodes.begin(),state.roadNodes.end(),[&](const auto &n){return n.id==id;});
    };
    auto a=node(from), b=node(to);
    if (a==state.roadNodes.end() || b==state.roadNodes.end() || a==b) {
        error="请连接两个不同的道路节点";
        return false;
    }
    for (const auto &e : state.roadEdges)
        if ((e.from==from && e.to==to) || (e.from==to && e.to==from)) {
            error="这两个道路节点已连接";
            return false;
        }
    // Prefer the source network. Extending into a fresh, empty node may
    // also be done in reverse, without losing a configured destination.
    const auto left=a->network, right=b->network;
    const auto common=(left.isEmpty() && (!right.isEmpty() ||
        (a->common.assets.empty() && !b->common.assets.empty()))) ? b->common : a->common;
    const auto network=!left.isEmpty() ? left : !right.isEmpty() ? right : fresh("network");
    for (auto &n : state.roadNodes)
        if (n.id==from || n.id==to || (!n.network.isEmpty() && (n.network==left || n.network==right))) {
            n.network=network;
            n.common=common;
        }
    state.roadEdges.push_back({fresh("road-edge"),from,to});
    return true;
}
} // namespace

bool Editor::placeRoad(int x, int z, const QString &from) {
    if (commandBusy() || exportBusy() || !m_world.contains(x,0,z)) return false;
    auto next=m_world.creation;
    wb::RoadNode n;
    n.id=fresh("road-node");
    n.name=QString("道路节点 · %1").arg(next.roadNodes.size()+1);
    n.position={float(x),float(m_world.height(x,z)),float(z)};
    next.roadNodes.push_back(n);
    QString error;
    if (!from.isEmpty() && !joinRoads(next,from,n.id,error)) {
        emit failure(error);
        return false;
    }
    if (!commitCreation(std::move(next),from.isEmpty()?"放置道路节点":"延伸道路")) return false;
    setSelectedNode(n.id);
    return true;
}

bool Editor::connectRoadNodes(const QString &from, const QString &to) {
    if (commandBusy() || exportBusy()) return false;
    auto next=m_world.creation;
    QString error;
    if (!joinRoads(next,from,to,error)) {
        emit failure(error);
        return false;
    }
    if (!commitCreation(std::move(next),"连接道路节点")) return false;
    setSelectedNode(to);
    return true;
}

bool Editor::creationEdit(const QString &action, const QVariantMap &data) {
    if ((assetBusy() && !(m_instanceParameterEdit && m_previewingParameter && !paintBlocked())) ||
        m_creationStart || (m_parameterStart && !m_previewingParameter)) {
        emit failure("请等待当前创作操作完成");
        return false;
    }
    auto next = m_previewingParameter ? *m_parameterPending : m_world.creation;
    auto d = QJsonObject::fromVariantMap(data);
    QString error;
    if(action=="createMapping" || action=="editMapping" || action=="bindMapping") {
        auto fail=[&](const QString &message){emit failure(message);return false;};
        if(exportBusy() || commandBusy() || m_parameterStart)return fail("请先结束当前编辑");
        if(!m_projectContentPath.isEmpty() && libraryScope()!="project")return fail("请切换至工程资产库");
        const bool create=action=="createMapping",bind=action=="bindMapping";
        const auto graphId=d.value("graphId").toString(),nodeId=d.value("nodeId").toString();
        auto id=d.value("id").toString();
        wb::PcgNode *target=nullptr;
        if(bind || (create && (d.contains("nodeId") || d.contains("graphId")))) {
            const auto *graph=wb::libraryGraph(next,graphId);
            if(graph)for(auto &n:next.graphs[size_t(graph-next.graphs.data())].nodes)
                if(n.type=="color_blocks" && n.id==nodeId)target=&n;
            if(!target)return fail("请选择颜色转方块节点");
        }
        if(bind && id.isEmpty()) {
            if(!d.value("id").isString())return fail("缺少颜色映射标识");
            target->parameters.remove("mappingId");
            return commitCreation(std::move(next),"解除颜色映射引用");
        }
        if(create) {
            const auto name=d.value("name").toString().trimmed();
            const auto folder=d.value("folder").toString();
            if(!wb::SharedLibrary::validName(name) || name.size()>128 ||
               (!folder.isEmpty() && !m_sharedCatalog.value("folders").toArray().contains(folder)))
                return fail("请输入有效的颜色映射名称和目录");
            QJsonObject params;
            if(d.contains("script") || d.contains("world")) {
                auto file=[&](const char *key) {
                    const auto path=d.value(key).toString();
                    const QUrl url(path);
                    return url.isLocalFile()?url.toLocalFile():path;
                };
                if(!wb::importWpPalette(file("script"),file("world"),params,error))return fail(error);
            } else if(d.contains("parameters")) {
                params=d.value("parameters").toObject();
            } else if(target) {
                params=wb::mappingSnapshot(target->parameters,{},QString{});
                const int rule=wb::paletteRule(params);
                if(!params.value("paletteGroup").toInt())params["legacyNatural"]=true;
                if(!wb::explicitHabitatRule(params) && rule>0) {
                    params["habitatRule"]=rule;
                    params["inheritedRule"]=true;
                }
                params["candidates"]=QJsonArray::fromVariantList(mappingCandidates(graphId,nodeId));
                params["paletteGroup"]=6;
            } else {
                params={{"paletteGroup",6},{"naturalOnly",false},{"landformAware",false},{"blend",0},
                        {"metric",0},{"smoothRadius",0},{"preserveSlope",55},{"patchSize",6},{"seed",37},
                        {"candidates",QJsonArray{}}};
            }
            id=fresh("mapping");
            next.mappings.push_back({id,name,params});
            if(!folder.isEmpty()) {
                if(!next.folders.contains(folder))next.folders.append(folder);
                next.assetFolders[id]=folder;
            }
        } else {
            const auto record=m_sharedCatalog.value("entries").toObject().value(id).toObject();
            if(record.value("kind")!="mapping")return fail("颜色映射已移除，请重新选择");
            if(!wb::colorMapping(next,id)) {
                wb::SharedLibrary disk(m_sharedLibraryPath);
                disk.catalog=m_sharedCatalog;
                wb::World payload;
                if(!disk.load(id,payload,error))return fail(error);
                const auto *saved=wb::colorMapping(payload.creation,id);
                if(!saved)return fail("颜色映射文件无效");
                // Load the unmodified asset into the undo baseline before editing.
                auto test=*saved;
                if(!bind)test.parameters=d.value("parameters").toObject();
                if(!test.validate(error))return fail(error);
                if(!prepareLibraryAsset(id))return false;
                next.mappings=m_world.creation.mappings;
            }
            if(!bind)for(auto &m:next.mappings)if(m.id==id)m.parameters=d.value("parameters").toObject();
        }
        const auto *mapping=wb::colorMapping(next,id);
        if(!mapping || !mapping->validate(error))return fail(error);
        if(target)target->parameters=wb::mappingSnapshot(mapping->parameters,target->parameters,id);
        wb::resolveMappings(next);
        return commitCreation(std::move(next),create?"创建颜色映射":bind?"引用颜色映射":"更新共用颜色映射");
    }
    if(action=="importWpPalette" || action=="applyPalette") {
        auto *target=static_cast<wb::PcgNode *>(nullptr);
        for(auto &graph:next.graphs)if(graph.id==d["graphId"].toString())
            for(auto &n:graph.nodes)if(n.id==d["nodeId"].toString() && n.type=="color_blocks")target=&n;
        if(!target){emit failure("请选择颜色转方块节点");return false;}
        QJsonObject params;
        if(action=="importWpPalette") {
            auto file=[&](const char *key) {
                const auto path=d[key].toString();
                const QUrl url(path);
                return url.isLocalFile()?url.toLocalFile():path;
            };
            if(!wb::importWpPalette(file("script"),file("world"),params,error)) {
                emit failure(error);
                return false;
            }
        } else {
            const auto *source=wb::libraryGraph(next,d["sourceGraphId"].toString());
            if(source)for(const auto &node:source->nodes)
                if(node.type=="color_blocks" && node.id==d["sourceNodeId"].toString())params=node.parameters;
            if(params.isEmpty()){emit failure("请先选择有效的方块调色板");return false;}
        }
        target->parameters=wb::mappingSnapshot(params,target->parameters,QString{});
        return commitCreation(std::move(next),"应用方块调色板");
    }
    if(action=="saveMapping" || action=="applyMapping") {
        auto volume=std::find_if(next.volumes.begin(),next.volumes.end(),[&](const auto &v){return v.id==d["id"].toString();});
        if(volume==next.volumes.end()){emit failure("范围已移除");return false;}
        const bool save=action=="saveMapping";
        const auto *source=wb::libraryGraph(next,save?volume->graphId:d["graphId"].toString());
        auto mapped=[&] {
            if(!source || !source->surfaceMaterial || !source->enabled)return false;
            QSet<QString> maps,outputs;
            for(const auto &n:source->nodes) {
                if(n.type=="color_blocks")maps.insert(n.id);
                if(n.type=="output_surface")outputs.insert(n.id);
            }
            return std::any_of(source->connections.begin(),source->connections.end(),[&](const auto &edge){
                return maps.contains(edge.fromNode) && outputs.contains(edge.toNode) && edge.toPort=="t";
            });
        };
        if(!mapped()){emit failure("请先将颜色转方块接到地表输出");return false;}
        auto copy=*source;
        const QString label=save?d["name"].toString().trimmed():copy.name;
        if(label.isEmpty() || label.size()>96 || label.contains('/') || label.contains('\\')) {
            emit failure("请输入有效的映射名称");return false;
        }
        copy.id=fresh("pcg");
        copy.name=instanceName(save?label:label.left(86)+" · 副本",next);
        if(!save)volume->graphId=copy.id;
        next.graphs.push_back(std::move(copy));
        return commitCreation(std::move(next),save?"保存映射预设":"套用映射预设");
    }
    if(action=="surfacePreset") {
        const auto mode=d["preset"].toString(), target=d["id"].toString();
        const QStringList choices{"direct","recolor","mixed","brick","gravel","pine","foundation"};
        if(!choices.contains(mode)) {emit failure("请选择有效的地表预设");return false;}
        auto it=std::find_if(next.volumes.begin(),next.volumes.end(),[&](auto &v){return v.id==target;});
        const bool replacing=it!=next.volumes.end();
        wb::PcgVolume layer;
        if(replacing)layer=*it;
        else {
            if(!target.isEmpty()){emit failure("范围已移除");return false;}
            layer.id=fresh("pcg-volume");
            layer.scope=d.value("scope").toString("scene");
            layer.sourceId=d["sourceId"].toString();
            layer.contributionOnly=false;
            layer.min={-32,-64,-32};layer.max={32,320,32};
            layer.transition=0;
            layer.priority=layer.scope=="polygon"?50:layer.scope=="terrain"?10:0;
        }
        if(!layer.validScope() || (!layer.sourceId.isEmpty() &&
            std::none_of(m_world.heights.instances.begin(),m_world.heights.instances.end(),[&](auto &t){
                return !t.libraryOnly && t.id==layer.sourceId;}))) {
            emit failure("请先选择场景中的地形实例");return false;
        }
        wb::PcgGraph graph;
        graph.id=fresh("pcg");graph.version=2;
        graph.surfaceMaterial=mode!="pine";
        const QStringList titles{"实例底色","场景重着色","融合着色","铺石砖","撒碎石","种松树","建筑地基"};
        graph.name=instanceName(titles.at(choices.indexOf(mode)),next);
        auto add=[&](QString id,QString type,int x,int y,QJsonObject params={}) {
            params["uiX"]=x;params["uiY"]=y;
            graph.nodes.push_back({id,type,params});
        };
        auto wire=[&](QString a,QString b,QString socket="value"){graph.connections.push_back({a,"value",b,socket});};
        layer.excludeVegetation=mode=="brick" || mode=="foundation";
        layer.foundation=mode=="foundation";
        if(mode=="pine") {
            auto tree=std::find_if(next.assets.begin(),next.assets.end(),[](const auto &a){return a.sourcePath=="builtin:surface-pine";});
            if(tree==next.assets.end()) {
                wb::StructureAsset pine;
                pine.id=fresh("pine");pine.name="山松 · 地表";pine.sourcePath="builtin:surface-pine";
                pine.width=pine.depth=5;pine.height=8;pine.pivot={2,0,2};pine.category="open";
                for(int y=0;y<7;++y)pine.blocks.push_back({2,y,2,"minecraft:oak_planks"});
                for(int y=2;y<8;++y)for(int dz=-2;dz<=2;++dz)for(int dx=-2;dx<=2;++dx)
                    if((dx || dz || y==7) && std::abs(dx)+std::abs(dz)<=(y==7?0:y>=5 || y==3?1:2))
                        pine.blocks.push_back({2+dx,y,2+dz,"minecraft:grass_block"});
                next.assets.push_back(std::move(pine));
                tree=std::prev(next.assets.end());
            }
            add("density","constant",0,0,{{"value",1}});
            add("trees","output_scatter",300,0,{{"assetId",tree->id},{"spacing",8},{"density",.75}});
            wire("density","trees");
        } else if(mode=="brick" || mode=="foundation" || mode=="gravel") {
            add("base","constant",0,0);
            add("ground","output_surface",320,0,{{"block",mode=="gravel"?"minecraft:gravel":"minecraft:stone_bricks"},
                {"under","minecraft:stone"},{"depth",mode=="gravel"?1:3}});
            wire("base","ground");
        } else {
            if(mode!="recolor")add("input","scene_color",0,0);
            if(mode!="direct")add("relief","scene_quick",0,230);
            if(mode=="mixed") {
                add("composite","color_layers",300,0,{{"t",.45}});
                wire("input","composite","a");wire("relief","composite","b");
            }
            const bool direct=mode=="direct";
            add("match","color_blocks",600,0,{{"paletteGroup",5},{"landformAware",!direct},
                {"smoothRadius",direct?0:1},{"preserveSlope",32},{"metric",0},{"blend",direct?0.:.12},{"patchSize",8},{"seed",37}});
            wire(mode=="mixed"?"composite":mode=="direct"?"input":"relief","match");
            QJsonArray alternatives;
            for(auto block:{"grass_block","dirt","gravel","sand","sandstone","snow_block","terracotta","red_sand","red_terracotta"})
                alternatives.append(QJsonObject{{"block","minecraft:"+QString(block)},{"weight",1}});
            add("ground","output_surface",900,0,{{"block","minecraft:stone"},{"under","minecraft:dirt"},{"baseWeight",1},
                {"depth",3},{"alternatives",alternatives}});
            wire("match","ground","t");
        }
        layer.graphId=graph.id;
        if(!replacing)layer.name=graph.name;
        next.graphs.push_back(std::move(graph));
        if(replacing)*it=layer;else next.volumes.push_back(layer);
        if(!commitCreation(std::move(next),"应用地表预设"))return false;
        setSelectedNode(layer.id);
        return true;
    }
    if (action=="connectRoad") return connectRoadNodes(d["from"].toString(),d["to"].toString());
    if (action=="splitRoad") {
        const auto id=d["id"].toString();
        const auto it=std::find_if(next.roadEdges.begin(),next.roadEdges.end(),[&](const auto &e){return e.id==id;});
        if (it==next.roadEdges.end() || !m_world.generated) return false;
        auto path=m_world.generated->roadLines.constFind(id);
        if (path==m_world.generated->roadLines.cend() || path->size()<3) return false;
        auto source=std::find_if(next.roadNodes.begin(),next.roadNodes.end(),[&](const auto &n){return n.id==it->from;});
        if (source==next.roadNodes.end()) return false;
        const auto &line=*path;
        const double ratio=std::clamp(d["ratio"].toDouble(.5),0.,1.);
        double distance=0.;
        for (size_t i=1;i<line.size();++i) distance+=(line[i]-line[i-1]).length();
        double target=distance*ratio;
        size_t index=1;
        while (index+2<line.size() && target>(line[index]-line[index-1]).length()) {
            target-=(line[index]-line[index-1]).length();
            ++index;
        }
        wb::RoadNode n=*source;
        n.id=fresh("road-node");
        n.name=QString("道路节点 · %1").arg(next.roadNodes.size()+1);
        n.position={float(qRound(line[index].x())),float(qRound(line[index].y())),float(qRound(line[index].z()))};
        n.followTerrain=n.position.y()==m_world.height(qRound(n.position.x()),qRound(n.position.z()));
        next.roadNodes.push_back(n);
        const auto dest=it->to;
        it->to=n.id;
        next.roadEdges.push_back({fresh("road-edge"),n.id,dest});
        if (!commitCreation(std::move(next),"插入道路节点")) return false;
        setSelectedNode(n.id);
        return true;
    }
    if (action=="roadSettings") {
        const auto id=d["id"].toString();
        if (id.isEmpty() || !d["changes"].isObject()) return false;
        const bool network=id.startsWith("road-network:");
        const QString group=network ? id.sliced(13) : QString{};
        auto it=std::find_if(next.roadNodes.begin(),next.roadNodes.end(),[&](const auto &n){
            return network ? !group.isEmpty() && n.network==group : n.id==id;
        });
        if (it==next.roadNodes.end()) return false;
        const auto changes=d["changes"].toObject();
        if (changes.contains("individual")) {
            if (network || it->network.isEmpty() || !changes["individual"].isBool()) return false;
            if (it->individual==changes["individual"].toBool()) return true;
            if (!it->individual && it->settings==wb::RoadSettings{}) it->settings=it->common;
            it->individual=!it->individual;
        } else {
            auto base=(network ? it->common : it->style()).toJson();
            for(auto c=changes.begin();c!=changes.end();++c) {
                if (!base.contains(c.key())) return false;
                base[c.key()]=c.value();
            }
            wb::RoadSettings style;
            if (!wb::RoadSettings::fromJson(base,style,error)) { emit failure(error); return false; }
            if (!network && it->individual) it->settings=style;
            else if (it->network.isEmpty()) it->common=style;
            else for (auto &n:next.roadNodes) if(n.network==it->network) n.common=style;
        }
        return commitCreation(std::move(next),"调整路网设置");
    }
    if(action=="fluid") {
        const auto id=d["id"].toString();
        if(!d["changes"].isObject())return false;
        QStringList ids;
        const auto groups=wb::waterSystems(next);
        if(id.startsWith("water-system:")) ids=groups.value(id.sliced(13));
        else for(const auto &group:groups)if(group.contains(id)){ids=group;break;}
        if(ids.isEmpty())return false;
        const QSet<QString> selected(ids.cbegin(),ids.cend());
        for(auto &n:next.waterNodes)if(selected.contains(n.id) && !n.setFluid(d["changes"].toObject(),error)) {
            emit failure(error);return false;
        }
        return commitCreation(std::move(next),"调整水系流体");
    } else if (action=="waterStyle") {
        const auto id=d["id"].toString();
        const auto changes=d["changes"].toObject();
        if (id.startsWith("water-system:")) {
            const auto members=wb::waterSystems(next).value(id.sliced(13));
            const QSet<QString> ids(members.begin(),members.end());
            const bool basin=d["basin"].toBool();
            QJsonObject shared;
            for (auto &n:next.waterNodes) if (ids.contains(n.id) && n.basin==basin) {
                auto base=n;
                if (shared.isEmpty()) {
                    if ((n.individual && !base.applyStyle(n.alternate,error)) || !base.applyStyle(changes,error)) {
                        emit failure(error);return false;
                    }
                    shared=base.style();
                }
                if (n.individual) n.alternate=shared;
                else if (!n.applyStyle(shared,error)) {emit failure(error);return false;}
            }
            if (shared.isEmpty()) return false;
        } else {
            auto it=std::find_if(next.waterNodes.begin(),next.waterNodes.end(),[&](const auto &n){return n.id==id;});
            if (it==next.waterNodes.end() || it->excludeSea) return false;
            if (changes.contains("individual")) {
                if (!changes["individual"].isBool() || it->individual==changes["individual"].toBool()) return false;
                const auto current=it->style();
                if (!it->applyStyle(it->alternate,error)) {emit failure(error);return false;}
                it->alternate=current;
                it->individual=!it->individual;
            } else if (!it->individual || !it->applyStyle(changes,error)) {
                emit failure(it->individual?error:"请先开启单独调整");return false;
            }
        }
        return commitCreation(std::move(next),"调整水系设置");
    }
    if (action=="splitWater") {
        const auto id=fresh("water-node");
        if (!wb::splitWater(m_world,next,d["id"].toString(),id,fresh("water-edge"),error)) {
            emit failure(error);
            return false;
        }
        if (!commitCreation(std::move(next),"插入河道控制点")) return false;
        setSelectedNode(id);
        return true;
    }
    if (action == "replace") {
        if (!wb::loadCreation(d, next, error)) {
            emit failure(error);
            return false;
        }
        // Whole scene replacement cannot silently delete independent project assets.
        next.mappings=m_world.creation.mappings;
        wb::resolveMappings(next);
        // Keep file-only compatibility metadata out of the editable scene.
        next.archivedNetworks = m_world.creation.archivedNetworks;
    } else if (action == "graph") {
        const auto id = d["id"].toString();
        const auto *resolved = wb::libraryGraph(next, id);
        auto *target = resolved ? &next.graphs[size_t(resolved - next.graphs.data())] : nullptr;
        if (!target) {
            emit failure("图不存在");
            return false;
        }
        for(const auto &v:d.value("nodes").toArray()) {
            const auto params=v.toObject().value("parameters").toObject();
            const auto key=params.value("mappingId").toString();
            if(!key.isEmpty() && !wb::colorMapping(next,key) && !wb::mappingReferences(*target).contains(key)) {
                emit failure("请从工程资产库选择颜色映射");
                return false;
            }
        }
        d["id"] = target->id;
        if (!wb::PcgGraph::fromJson(d, *target, error)) {
            emit failure(error);
            return false;
        }
    } else if (action == "add" || action == "patch" || action == "remove") {
        const QString kind = d["kind"].toString(), id = d["id"].toString();
        const auto changes = d["changes"].toObject();
        auto edit = [&]<class T>(std::vector<T> &items) {
            auto it = std::find_if(items.begin(), items.end(), [&](auto &v) { return v.id == id; });
            if (action != "add" && it == items.end()) {
                error = "对象不存在";
                return false;
            }
            if (action == "remove") {
                items.erase(it);
                return true;
            }
            QJsonObject obj;
            wb::SharedValues<wb::StructureBlock> shared;
            std::vector<wb::StructurePart> sharedParts;
            if (action != "add") {
                if constexpr (std::is_same_v<T, wb::StructureAsset>) {
                    obj = it->toJson(false);
                    shared = it->blocks;
                    sharedParts=it->parts;
                } else
                    obj = it->toJson();
            }
            for (auto i = changes.begin(); i != changes.end(); ++i)
                if (i.key() != "id" || action == "add")
                    obj[i.key()] = i.value();
            if (action == "add" && !obj.contains("id"))
                obj["id"] = fresh("object");
            if constexpr (std::is_same_v<T, wb::WaterNode>) {
                if (action=="patch" && ((changes.contains("basin") && changes["basin"].toBool()!=it->basin) ||
                    (changes.contains("excludeSea") && changes["excludeSea"].toBool()!=it->excludeSea))) {
                    error="请从水体设置拖入对应类型的节点";
                    return false;
                }
            }
            T value;
            if (!T::fromJson(obj, value, error))
                return false;
            if constexpr (std::is_same_v<T, wb::StructureAsset>) {
                if(action!="add"&&!changes.contains("blocks"))value.blocks=shared;
                if(action!="add"&&!changes.contains("parts"))value.parts=changes.contains("blocks")?std::vector<wb::StructurePart>{}:sharedParts;
            }
            if (action == "add")
                items.push_back(std::move(value));
            else
                *it = std::move(value);
            return true;
        };
        bool ok = false;
        if (kind == "graphs")
            ok = edit(next.graphs);
        else if (kind == "volumes")
            ok = edit(next.volumes);
        else if (kind == "assets")
            ok = edit(next.assets);
        else if (kind == "presets")
            ok = edit(next.presets);
        else if(kind=="riverProfiles")ok=edit(next.riverProfiles);
        else if (kind=="roadNodes" || kind=="structureRoadNodes") {
            if (action=="patch" && (changes.contains("network") || changes.contains("common") ||
                changes.contains("individual") || changes.contains("settings"))) {
                emit failure("请通过路网设置修改道路参数");
                return false;
            }
            ok=edit(next.roadNodes);
            if (ok && action=="remove") {
                std::erase_if(next.roadEdges,[&](const auto &e){return e.from==id || e.to==id;});
                groupRoads(next);
            }
        } else if (kind=="roadEdges" || kind=="structureRoadEdges") {
            if (action=="add") return connectRoadNodes(changes["from"].toString(),changes["to"].toString());
            if (changes.contains("from") || changes.contains("to")) return false;
            ok=edit(next.roadEdges);
            if (ok && action=="remove") groupRoads(next);
        } else if (kind=="roadNetworks" && action=="remove" && id.startsWith("road-network:") && id.size()>13) {
            QSet<QString> members;
            for (const auto &n:next.roadNodes) if (n.network==id.sliced(13)) members.insert(n.id);
            ok=!members.isEmpty();
            std::erase_if(next.roadNodes,[&](const auto &n){return members.contains(n.id);});
            std::erase_if(next.roadEdges,[&](const auto &e){return members.contains(e.from) || members.contains(e.to);});
        }
        else if(kind=="waterNodes")ok=edit(next.waterNodes);
        else if(kind=="waterEdges")ok=edit(next.waterEdges);
        else if (kind == "caveMarkers")
            ok = edit(next.caveMarkers);
        else if (kind == "pcgAssets")
            ok = edit(next.pcgAssets);
        else
            error = "对象类型无效";
        if (!ok) {
            emit failure(error);
            return false;
        }
        if (action == "remove") {
            next.assetFolders.remove(id);
            if (kind == "graphs")
                std::erase_if(next.volumes, [&](auto &v) { return v.graphId == id; });
            if(kind=="waterNodes")
                std::erase_if(next.waterEdges,[&](const auto &e){return e.from==id || e.to==id;});
            if (kind=="waterNodes" || kind=="waterEdges") {
                QSet<QString> owners;
                for (const auto &n:next.waterNodes) owners.insert(n.id);
                for (const auto &e:next.waterEdges) owners.insert(e.id);
                next.bedEdits.removeIf([&](auto it){return !owners.contains(it.value().owner);});
            }
            if (kind == "assets") {
                std::erase_if(next.presets, [&](auto &v) { return v.assetId == id; });
                std::erase_if(next.caveMarkers, [&](auto &v) { return v.assetId == id; });
                for (auto &n : next.roadNodes)
                    for (auto *style : {&n.settings,&n.common})
                        std::erase_if(style->assets,[&](const auto &choice){return choice.assetId==id;});
            }
        }
    } else {
        emit failure("未知创作命令");
        return false;
    }
    return commitCreation(std::move(next), "编辑创作对象");
}
bool Editor::splitMixedGraph(const QString &id) {
    auto next = m_world.creation;
    const auto *source = wb::libraryGraph(next, id);
    if (!source)
        return false;
    const auto sourceId = source->id;
    auto &scatter = next.graphs[size_t(source - next.graphs.data())];
    auto material = scatter;
    auto separate = [](wb::PcgGraph &graph, const QString &remove) {
        QSet<QString> removed;
        std::erase_if(graph.nodes, [&](const auto &n) {
            if (n.type != remove)
                return false;
            removed.insert(n.id);
            return true;
        });
        std::erase_if(graph.connections, [&](const auto &c) { return removed.contains(c.toNode); });
        graph.version = 2;
        return !removed.empty();
    };
    if (!separate(scatter, "output_surface") || !separate(material, "output_scatter"))
        return false;
    scatter.surfaceMaterial = false;
    material.surfaceMaterial = true;
    material.id = fresh("material");
    material.name = material.name.left(116) + " · 地表材质";
    next.graphs.push_back(material);
    if (next.assetFolders.contains(sourceId))
        next.assetFolders[material.id] = next.assetFolders.value(sourceId);
    // Preserve order, volume identity for the scatter pass and the material random seed.
    for (size_t i = 0; i < next.volumes.size(); ++i) {
        auto volume = next.volumes[i];
        if (volume.graphId != sourceId)
            continue;
        if (volume.seedDomain.isEmpty())
            volume.seedDomain = volume.id;
        volume.graphId = material.id;
        volume.id = fresh("material-range");
        volume.name += " · 地表材质";
        next.volumes.insert(next.volumes.begin() + i + 1, volume);
        ++i;
    }
    const auto presets = next.pcgAssets;
    for (auto asset : presets) {
        if (asset.volume.graphId != sourceId)
            continue;
        const auto oldId = asset.id;
        asset.id = fresh("material-preset");
        asset.name = asset.name.left(114) + " · 地表材质";
        asset.volume.graphId = material.id;
        if (next.assetFolders.contains(oldId))
            next.assetFolders[asset.id] = next.assetFolders.value(oldId);
        next.pcgAssets.push_back(std::move(asset));
    }
    return commitCreation(std::move(next), "拆分实例 PCG 和地表材质");
}

bool Editor::createPcgGraph(const QString &name, bool surfaceMaterial) {
    auto next = m_world.creation;
    wb::PcgGraph graph;
    graph.id = fresh("pcg");
    graph.surfaceMaterial = surfaceMaterial;
    graph.version = 2;
    graph.name = name.isEmpty() ? (surfaceMaterial ? "地表材质" : "实例 PCG 图") : name.left(128);
    graph.nodes = {{"constant", "constant", {{"value", 1}, {"uiX", 40}, {"uiY", 80}}},
                   {"surface",
                    "output_surface",
                    {{"block", "minecraft:stone"},
                     {"under", "minecraft:dirt"},
                     {"depth", 3},
                     {"uiX", 350},
                     {"uiY", 80}}}};
    graph.connections = {{"constant", "value", "surface", "value"}};
    if (!surfaceMaterial) {
        graph.nodes.back() = {
            "scatter", "output_scatter", {{"spacing", 12}, {"density", .5}, {"uiX", 350}, {"uiY", 80}}};
        graph.connections.front().toNode = "scatter";
    }
    next.graphs.push_back(graph);
    return commitCreation(std::move(next), "新增PCG图");
}
bool Editor::createLandscapeMaterial(int style) {
    auto next=m_world.creation;
    wb::PcgGraph g;
    g.id=fresh("pcg");
    g.surfaceMaterial=true;
    g.version=2;
    g.name=style==3?"峡谷至雪岭":style==2?"峡谷岩层":"高山雪线";
    auto node=[&](QString id,QString type,int x,int y,QJsonObject p={}) {
        p["uiX"]=x;p["uiY"]=y;
        g.nodes.push_back({id,type,p});
    };
    auto link=[&](QString a,QString b,QString port="value"){g.connections.push_back({a,"value",b,port});};
    auto paint=[&](QString id,QString mask,QString block,QString under,int y) {
        node(id,"output_surface",644,y,{{"block","minecraft:"+block},{"under","minecraft:"+under},
             {"depth",3},{"probability",true}});
        link(mask,id);
    };
    if (style!=1) {
        node("base","constant",36,24);
        paint("red","base","terracotta","red_sandstone",24);
        node("rocks","cliff",36,134);
        paint("basalt","rocks","blackstone","basalt",134);
    }
    if (style!=2) {
        node("cold",style==3?"region":"constant",36,258);
        paint("scree","cold","stone","stone",258);
        node("green","meadow",36,396,{{"maxSlope",48}});
        node("ice","snowline",36,544,{{"altitude",110},{"maxSlope",75},{"feather",22}});
        node("grassMask","multiply",336,372);
        node("snowMask","multiply",336,524);
        link("cold","grassMask","a");link("green","grassMask","b");
        link("cold","snowMask","a");link("ice","snowMask","b");
        paint("grass","grassMask","grass_block","dirt",396);
        paint("snow","snowMask","snow_block","stone",544);
    }
    next.graphs.push_back(g);
    return commitCreation(std::move(next),"创建地貌材质");
}
bool Editor::addPcgVolume(const QString &graphId) {
    const auto id =
        graphId.isEmpty() && !m_world.creation.graphs.empty() ? m_world.creation.graphs.front().id : graphId;
    return placeGraphVolume(id, {0, float(m_world.height(0, 0)), 0});
}
bool Editor::placeGraphVolume(const QString &graphId, QVector3D center) {
    auto next = m_world.creation;
    if (std::none_of(next.graphs.begin(), next.graphs.end(), [&](const auto &g) { return g.id == graphId; }))
        return false;
    wb::PcgVolume v;
    v.id = fresh("pcg-volume");
    v.graphId = graphId;
    for (const auto &g : next.graphs)
        if (g.id == graphId)
            v.name = instanceName(g.name, next);
    v.min = center - QVector3D(32, 32, 32);
    v.max = center + QVector3D(32, 32, 32);
    next.volumes.push_back(v);
    if (!commitCreation(std::move(next), "新增PCG范围"))
        return false;
    setSelectedNode(v.id);
    return true;
}
bool Editor::connectPcgNodes(const QString &graphId, const QString &fromNode, const QString &fromPort,
                             const QString &toNode, const QString &toPort) {
    auto g = QJsonObject::fromVariantMap(graphData(graphId));
    if (g.isEmpty())
        return false;
    auto c = g["connections"].toArray();
    for (int i = c.size() - 1; i >= 0; --i)
        if (c[i].toObject()["toNode"].toString() == toNode && c[i].toObject()["toPort"].toString() == toPort)
            c.removeAt(i);
    c.append(
        QJsonObject{{"fromNode", fromNode}, {"fromPort", fromPort}, {"toNode", toNode}, {"toPort", toPort}});
    g["connections"] = c;
    return creationEdit("graph", g.toVariantMap());
}
namespace {
bool stageLibraryFile(const QString &path, wb::CreationState &next, QString &resultId, QString &error,
                      bool forceGraph = false) {
    if (forceGraph || QFileInfo(path).suffix().compare("wbpcg", Qt::CaseInsensitive) == 0) {
        QFile file(path);
        if (file.size() > ExchangeLimit || !file.open(QIODevice::ReadOnly)) {
            error = "图文件不可读或超过64MiB";
            return false;
        }
        return loadIndexedGraph(next, QJsonDocument::fromJson(file.readAll()).object(), path, resultId,
                                error);
    }
    wb::StructureAsset asset;
    if (QFileInfo(path).suffix().compare("wbasset", Qt::CaseInsensitive) == 0) {
        QFile file(path);
        if (file.size() > 64 * 1024 * 1024 || !file.open(QIODevice::ReadOnly)) {
            error = "资产不可读或超过64MiB";
            return false;
        }
        const auto data = QJsonDocument::fromJson(file.readAll()).object();
        if (data["type"] == "pcg-volume") {
            wb::PcgAsset pcg;
            if (!wb::PcgAsset::fromJson(data, pcg, error)) {
                return false;
            }
            auto &graphId = pcg.volume.graphId;
            if (data["version"].toInt() == 1) {
                if (!wb::indexGraph(next, data, graphId, error)) {
                    return false;
                }
            } else if (!wb::libraryGraph(next, graphId)) {
                const auto expected = graphId;
                QJsonObject manifest;
                if (!readRecord(path, data["graphRecord"].toString(), manifest, error) ||
                    manifest["graph"].toObject()["id"] != expected ||
                    !loadIndexedGraph(next, manifest, path, graphId, error)) {
                    if (error.isEmpty())
                        error = "范围预设的图引用无效";
                    return false;
                }
            }
            pcg.id = fresh("pcg-asset");
            next.pcgAssets.push_back(pcg);
            resultId = pcg.id;
            return true;
        }
    }
    if (!wb::importStructure(path, asset, error)) {
        return false;
    }
    if (asset.id.isEmpty() || asset.id == "imported-asset" ||
        std::any_of(next.assets.begin(), next.assets.end(), [&](const auto &a) { return a.id == asset.id; }))
        asset.id = fresh("asset");
    if (QFileInfo(path).suffix().compare("wbasset", Qt::CaseInsensitive) == 0) {
        QFile f(path);
        if (f.open(QIODevice::ReadOnly)) {
            auto object = QJsonDocument::fromJson(f.readAll()).object();
            auto preset = object["instance"].toObject();
            if (!preset.isEmpty()) {
                wb::AssetPreset p;
                if (!wb::AssetPreset::fromJson(preset, p, error)) {
                    return false;
                }
                if (asset.defaultRotation != p.rotation || asset.defaultScale != p.scale)
                    asset.id = fresh("asset");
                asset.defaultRotation = p.rotation;
                asset.defaultScale = p.scale;
            }
            for (auto value : object["caveMarkers"].toArray()) {
                wb::CaveMarker m;
                if (!wb::CaveMarker::fromJson(value.toObject(), m, error)) {
                    return false;
                }
                m.id = fresh("cave-marker");
                m.assetId = asset.id;
                next.caveMarkers.push_back(m);
            }
        }
    }
    next.assets.push_back(asset);
    resultId = asset.id;
    return true;
}
} // namespace
bool Editor::importStructureAsset(const QUrl &url) {
    return importLibraryDrop({url}, "") && !m_lastLibraryImportId.isEmpty() && prepareLibraryAsset(m_lastLibraryImportId);
}
QString Editor::importLibraryGraph(const QUrl &url) {
    if (!importLibraryDrop({url}, "") || m_lastLibraryImportId.isEmpty()) return {};
    return prepareLibraryAsset(m_lastLibraryImportId) ? m_lastLibraryImportId : QString{};
}
bool Editor::importLibraryDrop(const QList<QUrl> &urls, const QString &folder) {
    if (commandBusy() || exportBusy() || urls.empty() ||
        (!folder.isEmpty() && !libraryFolders().contains(folder)))
        return false;
    wb::SharedLibrary store(m_sharedLibraryPath); QString storeError;
    if (!store.begin(storeError)) { emit failure(storeError); return false; }
    wb::CreationState next;
    for (const auto f : store.catalog["folders"].toArray()) next.folders.append(f.toString());
    const auto world = m_world;
    const auto revision = m_revision;
    QStringList issues;
    QString lastImported;
    int imported = 0, skipped = 0;
    QFutureWatcher<void> watcher;
    QEventLoop loop;
    connect(&watcher, &QFutureWatcherBase::finished, &loop, &QEventLoop::quit);
    m_heightmapLoading = true;
    m_status = "正在读取拖入的资产…";
    emit changed();
    watcher.setFuture(QtConcurrent::run([&] {
        struct Entry {
            QFileInfo file;
            QString folder;
            int order;
        };
        QList<Entry> files;
        QSet<QString> seen;
        auto collect = [&](auto &&visit, const QFileInfo &info, QString parent) -> void {
            if (!info.exists() || info.isSymLink() || info.isJunction() ||
                seen.contains(info.canonicalFilePath()))
                return;
            seen.insert(info.canonicalFilePath());
            if (info.isDir()) {
                if (info.fileName().compare("Worldbench.dependencies", Qt::CaseInsensitive) == 0)
                    return;
                auto path = parent.isEmpty() ? info.fileName() : parent + "/" + info.fileName();
                if (path.isEmpty() || path.size() > 256) {
                    ++skipped;
                    return;
                }
                int existing = next.folders.indexOf(path);
                for (const auto &f : next.folders)
                    if (path.compare(f, Qt::CaseInsensitive) == 0) {
                        path = f;
                        existing = 0;
                        break;
                    }
                if (existing < 0)
                    next.folders.append(path);
                for (const auto &child : QDir(info.absoluteFilePath())
                                             .entryInfoList(QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot))
                    visit(visit, child, path);
                return;
            }
            const auto ext = info.suffix().toLower();
            if (!QStringList{"wbpcg", "wbasset", "wblib", "nbt", "schem", "schematic", "json", "png"}.contains(ext)) {
                ++skipped;
                return;
            }
            // A standalone structure in a mixed drop must enter the index before its consumers.
            int order = ext == "wbpcg" ? 1 : 0;
            if (ext == "wbasset") {
                QFile f(info.absoluteFilePath());
                if (f.size() <= ExchangeLimit && f.open(QIODevice::ReadOnly) &&
                    QJsonDocument::fromJson(f.readAll()).object()["type"] == "pcg-volume")
                    order = 2;
            }
            files.append({info, parent, order});
        };
        for (const auto &url : urls)
            if (url.isLocalFile())
                collect(collect, QFileInfo(url.toLocalFile()), folder);
        std::stable_sort(files.begin(), files.end(),
                         [](const Entry &a, const Entry &b) { return a.order < b.order; });
        QSet<QString> names;
        const auto existing = store.entries();
        for (auto it = existing.begin(); it != existing.end(); ++it) names.insert(it.value().toObject()["name"].toString().toCaseFolded());
        for (const auto &entry : files) {
            QString error, id;
            wb::WorldOptions options; options.width = options.depth = 32; options.flat = true;
            auto payload = wb::World::create(options);
            payload.assets = world.assets;
            if (entry.file.suffix().compare("png", Qt::CaseInsensitive) == 0) {
                if (auto image = wb::loadHeightmap(entry.file.absoluteFilePath(), error)) {
                    auto terrain = importedTerrain(world, entry.file.fileName(), image);
                    terrain.libraryOnly = true;
                    id = terrain.id;
                    payload.heights.instances.push_back(std::move(terrain));
                }
            } else if (wb::SharedLibrary::isNativeAsset(entry.file.absoluteFilePath())) {
                QJsonObject metadata;
                if (wb::SharedLibrary::readAsset(entry.file.absoluteFilePath(), metadata, &payload, error)) {
                    id = metadata["id"].toString();
                    const auto name = entry.file.completeBaseName();
                    auto rename = [&](auto &list) {
                        for (auto &a : list)
                            if (a.id == id)
                                a.name = name;
                    };
                    rename(payload.creation.assets);
                    rename(payload.creation.graphs);
                    rename(payload.creation.pcgAssets);
                    rename(payload.creation.riverProfiles);
                    rename(payload.creation.mappings);
                    rename(payload.heights.instances);
                }
            } else if (entry.file.suffix().compare("wblib", Qt::CaseInsensitive) == 0) {
                if (wb::loadProject(entry.file.absoluteFilePath(), payload, error)) {
                    if (payload.creation.riverProfiles.size()==1) id=payload.creation.riverProfiles.front().id;
                    else if (payload.creation.pcgAssets.size() == 1) id = payload.creation.pcgAssets.front().id;
                    else if (payload.heights.instances.size() == 1) id = payload.heights.instances.front().id;
                    else if (payload.creation.graphs.size() == 1) id = payload.creation.graphs.front().id;
                    else if (payload.creation.assets.size() == 1) id = payload.creation.assets.front().id;
                    if (id.isEmpty()) error = "原生资产必须有一个明确的根资产";
                }
            } else if (!stageLibraryFile(entry.file.absoluteFilePath(), payload.creation, id, error) ||
                       !wb::validateCreation(payload.creation, error))
                id.clear();
            if (!id.isEmpty() && store.entries().contains(id)) {
                for (auto &a : payload.creation.assets) if (a.id == id) {
                    const auto replacement = fresh("asset");
                    for (auto &marker : payload.creation.caveMarkers) if (marker.assetId == id) marker.assetId = replacement;
                    a.id = replacement; id = replacement; break;
                }
            }
            if (!id.isEmpty() && store.entries().contains(id)) {
                for(auto &m:payload.creation.mappings)if(m.id==id){m.id=fresh("mapping");id=m.id;break;}
                for (auto &a : payload.creation.riverProfiles) if (a.id==id) {a.id=fresh("river-profile");id=a.id;break;}
                for (auto &a : payload.creation.pcgAssets)
                    if (a.id == id) {
                        a.id = fresh("pcg-asset");
                        id = a.id;
                        break;
                    }
            }
            bool reuse = false;
            if (!id.isEmpty() && store.entries().contains(id)) {
                wb::World existingPayload;
                if (!store.load(id, existingPayload, error)) id.clear();
                else if (const auto *incoming = wb::libraryGraph(payload.creation, id)) {
                    const auto *present = wb::libraryGraph(existingPayload.creation, id);
                    auto normalized = *incoming;
                    if (present) normalized.name = present->name;
                    if (present && normalized == *present && payload.creation.assets == existingPayload.creation.assets)
                        reuse = true;
                    else for (auto &g : payload.creation.graphs) if (g.id == id) { g.id = fresh("graph"); id = g.id; break; }
                } else if (!payload.heights.instances.empty()) {
                    payload.heights.instances.front().id = fresh("heightmap"); id = payload.heights.instances.front().id;
                }
            }
            if (!id.isEmpty() && !reuse) {
                auto rename = [&](auto &items) { for (auto &a : items) if (a.id == id) {
                    a.name = numberedName(a.name, names, false); names.insert(a.name.toCaseFolded());
                }};
                rename(payload.creation.assets); rename(payload.creation.graphs); rename(payload.creation.pcgAssets); rename(payload.creation.riverProfiles); rename(payload.creation.mappings); rename(payload.heights.instances);
                payload.creation.assetFolders[id] = entry.folder;
                // Imported graphs carry their own dependencies. Only the root is
                // listed; records embed those dependencies for later placement.
                if (store.entries().contains(id)) {
                    error = "同一标识的资产已在共享库中，保留现有版本"; id.clear();
                } else {
                    auto row = libraryRow(payload, id);
                    if (row["collection"] != "assets") row["thumbnail"] = renderLibraryThumbnail(payload, id);
                    if (!store.put(row, libraryPayload(payload, id), {}, error)) id.clear();
                }
            }
            if (id.isEmpty()) {
                ++skipped;
                if (issues.size() < 8) issues.append(entry.file.fileName() + " · " + error);
            } else { ++imported; lastImported = id; }
        }
        next.folders.sort(Qt::CaseInsensitive);
    }));
    loop.exec();
    m_heightmapLoading = false;
    emit changed();
    if (revision != m_revision) {
        emit failure("导入期间工程已变化，请重新拖入");
        return false;
    }
    store.catalog["folders"] = QJsonArray::fromStringList(next.folders);
    if (!store.commit(storeError)) { emit failure(storeError); return false; }
    m_sharedCatalog = store.catalog; m_libraryRevision = 0; ++m_revision;
    m_lastLibraryImportId = lastImported;
    m_status = QString("资产库导入 %1 项，跳过 %2 项").arg(imported).arg(skipped);
    emit changed();
    if (!issues.empty())
        emit failure(m_status + "\n" + issues.join('\n'));
    return true;
}
bool Editor::saveAssetPreset(const QString &id, const QUrl &url) {
    return creationFile("save_asset", id, url);
}
Editor::InstanceClipboard Editor::selectedInstances() const {
    const auto selected = selectedNodes();
    QSet<QString> ids(selected.cbegin(), selected.cend());
    for(const auto &t:m_world.heights.instances)if(ids.contains(t.id))
        for(const auto &v:m_world.creation.volumes)
            if(t.boundVolumes.contains(v.id) && (v.sourceId.isEmpty() || v.sourceId==t.id))ids.insert(v.id);
    InstanceClipboard clip;
    for (const auto &p : m_world.creation.presets)
        if (ids.contains(p.id)) clip.presets.push_back(p);
    for (const auto &v : m_world.creation.volumes)
        if (ids.contains(v.id)) clip.volumes.push_back(v);
    for (const auto &t : m_world.heights.instances)
        if (!t.libraryOnly && !t.tiled() && ids.contains(t.id)) clip.terrains.push_back(t);
    if (clip.presets.size() + clip.volumes.size() + clip.terrains.size() != size_t(ids.size()))
        return {};
    return clip;
}

QSet<QString> Editor::instanceMoveIds() const {
    if (m_instanceGroupMove) return m_instanceGroupMove->ids;
    if (m_selectedNode.isEmpty()) return {};
    if (m_groupMoveRevision == m_revision && m_groupMovePrimary == m_selectedNode &&
        m_groupMoveSecondary == m_secondaryNodes) return m_groupMoveIds;
    m_groupMoveRevision = m_revision;
    m_groupMovePrimary = m_selectedNode;
    m_groupMoveSecondary = m_secondaryNodes;
    m_groupMoveIds.clear();

    // Expand logical parents once per selection. A parent and a selected
    // child refer to the same leaf and must never cause a double transform.
    QSet<QString> ids(m_secondaryNodes.cbegin(), m_secondaryNodes.cend());
    ids.insert(m_selectedNode);
    QSet<QString> networks;
    const auto &state = m_world.creation;
    bool water = false;
    for (const auto &id : std::as_const(ids)) {
        if (id.startsWith("road-network:")) networks.insert(id.sliced(13));
        if (id.startsWith("water-system:")) water = true;
    }
    if (water) {
        const auto systems = wb::waterSystems(state);
        for (auto i = systems.cbegin(); i != systems.cend(); ++i)
            if (ids.remove("water-system:" + i.key()))
                for (const auto &id : i.value()) ids.insert(id);
    }
    if (!networks.isEmpty())
        for (const auto &node : state.roadNodes)
            if (!node.network.isEmpty() && networks.contains(node.network)) {
                ids.remove("road-network:" + node.network);
                ids.insert(node.id);
            }
    auto pending = ids;
    for (const auto &p : state.presets) pending.remove(p.id);
    for (const auto &v : state.volumes) pending.remove(v.id);
    for (const auto &n : state.waterNodes) pending.remove(n.id);
    for (const auto &n : state.roadNodes) pending.remove(n.id);
    for (const auto &t : m_world.heights.instances)
        if (!t.libraryOnly && !t.tiled()) pending.remove(t.id);
    if (pending.isEmpty()) {
        for(const auto &t:m_world.heights.instances)if(ids.contains(t.id))
            for(const auto &v:state.volumes)if(t.boundVolumes.contains(v.id) &&
                (v.sourceId.isEmpty() || v.sourceId==t.id))ids.insert(v.id);
        m_groupMoveIds=std::move(ids);
    }
    return m_groupMoveIds;
}
bool Editor::canMoveInstanceGroup() const {
    return (hasMultipleSelection() || m_selectedNode.startsWith("water-system:") ||
            m_selectedNode.startsWith("road-network:")) && !instanceMoveIds().isEmpty();
}
namespace {
bool roundMove(QVector3D &delta) {
    for (int axis = 0; axis < 3; ++axis) {
        if (!std::isfinite(delta[axis]) || std::abs(delta[axis]) > 2e7f) return false;
        delta[axis] = std::round(delta[axis]);
    }
    return true;
}
}
bool Editor::hasProjectedVoxels(const wb::World &world) {
    // Even an unpainted heightfield can cover an edited layer underneath.
    // Check all sources, including hidden voxels absent from the projection.
    if (world.heights.foundation && !world.heights.foundation->cells.empty()) return true;
    return std::any_of(world.heights.instances.begin(), world.heights.instances.end(), [](const auto &t) {
        return !t.libraryOnly && t.enabled && t.edits && !t.edits->cells.empty();
    });
}
bool Editor::translateInstancePreview(wb::World &snapshot, const QSet<QString> &ids,
                                      QVector3D delta, QString &error) {
    // Operate only on a private snapshot. The renderer keeps the original
    // generated layer until a complete derived generation can replace it.
    error.clear();
    const auto invalid = [&] { error = "移动超出实例允许的坐标范围"; return false; };
    if (!roundMove(delta)) return invalid();
    qsizetype moved = 0;
    auto &state = snapshot.creation;
    for (auto &p : state.presets) if (ids.contains(p.id)) {
        p.position += delta;
        if (p.position.length() >= 1e7f) return invalid();
        ++moved;
    }
    for (auto &v : state.volumes) if (ids.contains(v.id)) {
        v.min += delta;
        v.max += delta;
        if (v.min.length() >= 1e7f || v.max.length() >= 1e7f) return invalid();
        ++moved;
    }
    // Pin raised road nodes relative to the *original* terrain. Sampling the
    // translated terrain here would add the same vertical displacement twice.
    if (delta.y() != 0)
        for (auto &n : state.roadNodes) if (ids.contains(n.id)) {
            const float y = float(wb::roadLevel(snapshot, n)) + delta.y();
            if (y < wb::World::MinY + 1 || y > wb::World::MaxY - 2) return invalid();
            n.position.setY(y);
            n.followTerrain = false;
        }
    bool projectCells = false;
    for (auto &t : snapshot.heights.instances) if (!t.libraryOnly && ids.contains(t.id)) {
        t.x += int(delta.x());
        t.y += int(delta.y());
        t.z += int(delta.z());
        if (std::abs(t.x) > 2000000 || std::abs(t.z) > 2000000 || std::abs(t.y) > 10000)
            return invalid();
        projectCells |= t.enabled;
        ++moved;
    }
    if (projectCells && hasProjectedVoxels(snapshot)) {
        try { snapshot.refreshTerrainCells(); }
        catch (const std::exception &e) { error = QString::fromUtf8(e.what()); return false; }
    }
    for (auto &n : state.roadNodes) if (ids.contains(n.id)) {
        n.position.setX(n.position.x() + delta.x());
        n.position.setZ(n.position.z() + delta.z());
        if (std::abs(n.position.x()) > 1e7f || std::abs(n.position.z()) > 1e7f) return invalid();
        if (n.followTerrain) n.position.setY(wb::roadLevel(snapshot, n));
        ++moved;
    }
    for (auto &n : state.waterNodes) if (ids.contains(n.id)) {
        n.position.setX(n.position.x() + delta.x());
        n.position.setZ(n.position.z() + delta.z());
        if (std::abs(n.position.x()) > 1e7f || std::abs(n.position.z()) > 1e7f) return invalid();
        if (n.basin) n.position.setY(n.position.y() + delta.y());
        else if (!n.excludeSea) n.position.setY(wb::waterLevel(snapshot, n));
        if (n.position.y() < wb::World::MinY + 2 || n.position.y() > wb::World::MaxY - 2) return invalid();
        ++moved;
    }
    if (moved == ids.size()) return true;
    error = "选中的实例已发生变化，请重新选择";
    return false;
}
bool Editor::beginInstanceGroupMove() {
    if ((commandBusy() && !canResumeNetworkDrag()) || exportBusy() || generatingTerrain()) return false;
    const auto ids = instanceMoveIds();
    if (ids.isEmpty()) return false;
    m_strokeTimer.stop();
    if (m_strokeCancel) m_strokeCancel->store(true);
    InstanceGroupMove move{ids, m_revision, {}, {}, {}};
    for (const auto &t : m_world.heights.instances) if (ids.contains(t.id) && !t.libraryOnly) {
        move.terrainIds.insert(t.id);
        move.terrainBounds |= t.bounds();
    }
    m_instanceGroupMove = std::move(move);
    emit placementChanged();
    return true;
}
void Editor::previewInstanceGroupMove(QVector3D delta) {
    if (!m_instanceGroupMove) return;
    auto &move = *m_instanceGroupMove;
    if (!roundMove(delta)) delta = {};
    if (move.delta == delta) return;
    if (!move.terrainIds.isEmpty()) {
        if (!m_interactiveMesh) {
            ++m_gesture;
            if (m_meshCancel) m_meshCancel->store(true);
            m_interactiveMesh = m_rejectStaleMeshes = true;
        }
        // A provisional frame has no exact chunks. Track dirty far regions
        // only, including the last preview so its previous location is erased.
        auto region = move.terrainBounds.translated(move.delta.x(), move.delta.z())
                        .united(move.terrainBounds.translated(delta.x(), delta.z()))
                        .adjusted(-1, -1, 1, 1).toAlignedRect();
        if (!m_farRegions.empty() && m_farRegions.back().intersects(region)) m_farRegions.back() |= region;
        else m_farRegions.push_back(region);
        m_farDirty = true;
        queueEditMesh();
    }
    move.delta = delta;
}
std::shared_ptr<const wb::CreationState> Editor::instanceCreationStart() const {
    if (!m_pendingStrokes.empty()) {
        const auto &last = m_pendingStrokes.back().creationAfter;
        if (last && *last == m_world.creation) return last;
    }
    return std::make_shared<const wb::CreationState>(m_world.creation);
}
std::shared_ptr<const std::vector<wb::TerrainInstance>> Editor::instanceTerrainStart() const {
    if (!m_pendingStrokes.empty()) {
        const auto &last = m_pendingStrokes.back().terrainAfter;
        if (last && *last == m_world.heights.instances) return last;
    }
    return std::make_shared<const std::vector<wb::TerrainInstance>>(m_world.heights.instances);
}
void Editor::queueInstanceTransform(wb::Command move) {
    m_pendingTransformRedo.clear();
    m_pendingStrokes.push_back(std::move(move));
    ++m_pendingTransforms;
    ++m_revision;
    m_rejectStaleMeshes = true;
    if (m_meshActive && m_meshCancel) m_meshCancel->store(true);
    // A released terrain group already has a complete gesture snapshot.
    // Begin terrain-dependent generation before the inspector refresh.
    // Mixed groups have a second snapshot for volumes and placements.
    // Keep both pending until the next gesture can resume or undo them.
    const auto &pending = m_pendingStrokes.back();
    if (pending.terrainAfter && !pending.creationAfter && !m_strokeCancel) {
        m_strokeTimer.stop();
        startStrokeGeneration();
    } else {
        m_strokeTimer.start();
    }
    emit changed();
}
void Editor::endInstanceGroupMove(bool cancel) {
    if (!m_instanceGroupMove) return;
    const auto move = std::move(*m_instanceGroupMove);
    m_instanceGroupMove.reset();
    if (m_interactiveMesh) {
        m_interactiveMesh = false;
        ++m_gesture;
        if (m_meshCancel) m_meshCancel->store(true);
        invalidateTerrainBounds(move.terrainBounds);
        invalidateTerrainBounds(move.terrainBounds.translated(move.delta.x(), move.delta.z()));
        m_farDirty = true;
        queueEditMesh();
    }
    if (!m_pendingStrokes.empty()) m_strokeTimer.start();
    if (cancel || move.delta.isNull()) { emit placementChanged(); return; }
    if (move.revision != m_revision || paintBlocked() || exportBusy() || generatingTerrain() ||
        move.ids != instanceMoveIds()) {
        emit placementChanged();
        emit failure("场景或选区已改变，本次移动已取消");
        return;
    }
    // Freeze one atomic undo command at release. Pose edits do not publish
    // library files. Derived PCG, road and water work runs off the GUI thread.
    auto next = m_world;
    QString error;
    if (!translateInstancePreview(next, move.ids, move.delta, error)) {
        emit placementChanged();
        emit failure(error);
        return;
    }
    wb::Command command;
    command.label = "移动选中实例";
    if (move.terrainIds.size() != move.ids.size() && next.creation != m_world.creation) {
        command.creationAfter = std::make_shared<const wb::CreationState>(next.creation);
        command.creationBefore = instanceCreationStart();
        m_world.creation = std::move(next.creation);
    }
    if (!move.terrainIds.isEmpty()) {
        command.terrainAfter = std::make_shared<const std::vector<wb::TerrainInstance>>(next.heights.instances);
        command.terrainBefore = instanceTerrainStart();
        m_world.heights.instances = std::move(next.heights.instances);
        m_world.layerCells = std::move(next.layerCells);
        refreshTerrainSolo();
    }
    if (!command.creationAfter && !command.terrainAfter) { emit placementChanged(); return; }
    queueInstanceTransform(std::move(command));
}

bool Editor::beginInstanceDuplicate() {
    if (commandBusy() || exportBusy()) return false;
    m_dragInstances = selectedInstances();
    if (m_dragInstances.empty()) return false;
    emit placementChanged();
    return true;
}

void Editor::finishInstanceDuplicate(QVector3D delta) {
    InstanceClipboard clip;
    std::swap(clip, m_dragInstances);
    if (!delta.isNull() && !clip.empty() && !commandBusy() && !exportBusy())
        insertInstances(clip, delta, "拖动复制实例");
    emit placementChanged();
}

bool Editor::copyInstances(bool cut) {
    if (commandBusy() || exportBusy()) return false;
    auto ids = selectedNodes();
    auto clip = selectedInstances();
    for(const auto &v:clip.volumes)if(!ids.contains(v.id))ids.append(v.id);
    if (clip.empty()) {
        m_status = "请选择结构实例、PCG 范围或地貌实例";
        emit changed();
        return false;
    }
    if (cut) {
        auto creation = m_world.creation;
        auto terrains = m_world.heights.instances;
        auto chosen = [&](const auto &value) { return ids.contains(value.id); };
        std::erase_if(creation.presets, chosen);
        std::erase_if(creation.volumes, chosen);
        std::erase_if(terrains, chosen);
        for (const auto &t : clip.terrains) {
            if (!creation.assetFolders.contains(t.id)) continue;
            const auto folder = creation.assetFolders.take(t.id);
            const auto source = t.librarySourceId.isEmpty() ? t.id : t.librarySourceId;
            for (const auto &other : terrains)
                if (other.id == source || other.librarySourceId == source) {
                    creation.assetFolders[other.id] = folder;
                    break;
                }
        }
        if (!commitCreation(std::move(creation), "剪切实例", clip.terrains.empty() ? nullptr : &terrains))
            return false;
        setSelectedNode(ids.contains(m_world.heights.activeTarget) ? "terrain-foundation" : "");
    } else {
        clip.offset = 1;
        m_status = QString("已复制 %1 个实例").arg(ids.size());
    }
    m_instances = std::move(clip);
    emit changed();
    return true;
}

bool Editor::pasteInstances() {
    if (commandBusy() || exportBusy() || m_instances.empty()) return false;
    const float step = float(m_instances.offset);
    if (!insertInstances(m_instances, {step, 0, step}, "粘贴实例")) return false;
    ++m_instances.offset;
    return true;
}

bool Editor::insertInstances(const InstanceClipboard &clip, QVector3D delta, const QString &label) {
    auto creation = m_world.creation;
    auto terrains = m_world.heights.instances;
    QStringList added;
    for (auto p : clip.presets) {
        p.id = fresh("asset-instance");
        if (!delta.isNull()) p.name = instanceName(p.name.left(123) + " 副本", creation);
        p.position += delta;
        added.append(p.id);
        creation.presets.push_back(std::move(p));
    }
    QHash<QString,QString> copiedRanges;
    for (auto v : clip.volumes) {
        copiedRanges[v.id] = fresh("pcg-volume");
        v.id = copiedRanges.value(v.id);
        if (!delta.isNull()) v.name = instanceName(v.name.left(123) + " 副本", creation);
        v.min += delta;
        v.max += delta;
        added.append(v.id);
        creation.volumes.push_back(std::move(v));
    }
    for (auto t : clip.terrains) {
        if (t.librarySourceId.isEmpty()) t.librarySourceId = t.id;
        const auto oldId=t.id;
        t.id = fresh("heightmap");
        QStringList ranges;
        for(const auto &key:t.boundVolumes)if(copiedRanges.contains(key))ranges<<copiedRanges.value(key);
        t.boundVolumes=ranges;
        for(auto &v:creation.volumes)if(v.sourceId==oldId && added.contains(v.id))v.sourceId=t.id;
        t.x += qRound(delta.x());
        t.y += qRound(delta.y());
        t.z += qRound(delta.z());
        added.append(t.id);
        terrains.push_back(std::move(t));
    }
    if (!commitCreation(std::move(creation), label, clip.terrains.empty() ? nullptr : &terrains))
        return false;
    setSelectedNode(added.takeLast());
    m_secondaryNodes = added;
    emit changed();
    return true;
}

bool Editor::placeAssetInstance(const QString &id, int x, int y, int z) {
    if (commandBusy() || exportBusy())
        return false;
    if (!m_projectContentPath.isEmpty() && libraryScope() == "shared" && !copyLibraryAsset(id, "project"))
        return false;
    const auto row = m_sharedCatalog["entries"].toObject()[id].toObject();
    if (row["kind"]=="riverProfile") {
        if (!prepareLibraryAsset(id) || !placeWater(x,y-1,z,false,id)) return false;
        beginPlacement("@water");
        return true;
    }
    if (row["kind"] == "terrain") {
        wb::SharedLibrary store(m_sharedLibraryPath); wb::World payload; QString error;
        if (!store.read(error) || !store.load(id, payload, error)) { emit failure(error); return false; }
        for (const auto &source:payload.heights.instances) if(source.id==id)
            return placeTerrainAsset(source,payload,x,z,store.entries()[id].toObject());
        emit failure("地形源资产缺失");
        return false;
    }
    if (!prepareLibraryAsset(id)) return false;
    for (const auto &g : m_world.creation.graphs)
        if (g.id == id) return placeGraphVolume(id, QVector3D(x, y, z));
    for (const auto &t:m_world.heights.instances)
        if(t.id==id)return placeTerrainAsset(t,m_world,x,z,row);
    auto next = m_world.creation;
    for (const auto &asset : m_world.creation.pcgAssets)
        if (asset.id == id) {
            auto volume = asset.volume;
            volume.id = fresh("pcg-volume");
            volume.name = instanceName(asset.name, next);
            volume.min += QVector3D(x, y, z);
            volume.max += QVector3D(x, y, z);
            next.volumes.push_back(volume);
            if (!commitCreation(std::move(next), "放置PCG范围资产"))
                return false;
            setSelectedNode(volume.id);
            return true;
        }
    for(const auto &asset:next.assets)if(asset.id==id&&!asset.isOpen()){
        auto checked=asset;wb::initializeParts(checked);auto analysis=wb::analyzeAssetCave(checked,next.caveMarkers);
        if(!analysis.valid){emit failure("封闭结构尚未通过检查，请在资产编辑器中定位开口并保存："+analysis.diagnostics.join("；"));return false;}
    }
    wb::AssetPreset p;
    p.id = fresh("asset-instance");
    p.assetId = id;
    p.position = {float(x), float(y), float(z)};
    for (auto &a : next.assets)
        if (a.id == id) {
            p.name = instanceName(a.name, next);
            p.rotation = a.defaultRotation;
            p.scale = a.defaultScale;
        }
    next.presets.push_back(p);
    if (!commitCreation(std::move(next), "放置资产实例"))
        return false;
    setSelectedNode(p.id);
    return true;
}
QString Editor::createRiverProfile(const QString &folder,const QVariantMap &settings) {
    if (commandBusy() || exportBusy()) return {};
    auto next=m_world.creation;
    wb::RiverProfile p;
    p.id=fresh("river-profile");p.name="新建河道截面";
    if (!m_world.assets || !m_world.assets->catalog.contains(p.side)) p.side="minecraft:stone";
    auto json=p.toJson();
    for (const auto key:{"width","depth","bedLayers","sideWidth","bank","bed","side","shore"})
        if (settings.contains(key)) json[key]=QJsonValue::fromVariant(settings.value(key));
    QString error;
    if (!wb::RiverProfile::fromJson(json,p,error)) {emit failure(error);return {};}
    next.riverProfiles.push_back(p);
    if (!folder.isEmpty() && m_sharedCatalog["folders"].toArray().contains(folder)) {
        if (!next.folders.contains(folder)) next.folders.append(folder);
        next.assetFolders[p.id]=folder;
    }
    return commitCreation(std::move(next),"新建河道截面") ? p.id : QString{};
}
QVariantMap Editor::riverProfile(const QString &id) const {
    for (const auto &p:m_world.creation.riverProfiles) if (p.id==id) return p.toJson().toVariantMap();
    return {};
}
QVariantList Editor::waterNodes() const {
    QVariantList result;
    for(const auto &n:m_world.creation.waterNodes) {
        auto item=n.toJson().toVariantMap();
        item["level"]=wb::waterLevel(m_world,n);
        result.append(item);
    }
    return result;
}
QVariantList Editor::waterEdges() const {
    QVariantList result;
    for(const auto &e:m_world.creation.waterEdges) {
        auto row=e.toJson().toVariantMap();
        if((e.mode=="natural"||e.mode=="auto")&&m_world.generated&&m_world.generated->channels)
            row["cut"]=m_world.generated->channels->cuts.value(e.id);
        result.append(row);
    }
    return result;
}
bool Editor::placeWater(int x,int y,int z,bool lake,const QString &profileId,bool excludeSea) {
    if(commandBusy() || !m_world.contains(x,y,z) || (excludeSea && (lake || !profileId.isEmpty()))) return false;
    auto next=m_world.creation;
    wb::WaterNode n;
    n.id=fresh("water-node");
    n.excludeSea=excludeSea;
    n.name=QString(excludeSea?"排除海水 · %1":lake?"湖泊 · %1":"河道 · %1").arg(next.waterNodes.size()+1);
    if (!m_world.assets || !m_world.assets->catalog.contains(n.bed)) n.bed="minecraft:stone";
    n.basin=lake;
    if (!lake && !profileId.isEmpty()) {n.profileId=profileId;n.useProfile=true;}
    if (lake) {
        // The spill saddle may be far from the cursor. Keep the UI responsive
        // while walking the terrain, with the same revision guard as generation.
        const auto revision=m_revision;
        m_creationBusy=true;
        emit changed();
        QFutureWatcher<int> watcher;
        QEventLoop loop;
        connect(&watcher,&QFutureWatcherBase::finished,&loop,&QEventLoop::quit);
        watcher.setFuture(QtConcurrent::run([world=m_world,x,z] {
            try { return wb::basinLevel(world,x,z); }
            catch (const std::exception &) { return wb::World::MinY; }
        }));
        loop.exec();
        y=watcher.result();
        m_creationBusy=false;
        emit changed();
        if (revision!=m_revision || y==wb::World::MinY) {
            emit failure("湖泊水位计算失败或工程已变化，本次放置已取消");
            return false;
        }
    }
    n.position=QVector3D(x,std::clamp(y,wb::World::MinY+2,wb::World::MaxY-2),z);
    next.waterNodes.push_back(n);
    if(!commitCreation(std::move(next),excludeSea?"排除海水":lake?"放置湖泊":"放置水源"))return false;
    setSelectedNode(n.id);
    return true;
}
bool Editor::connectWater(const QString &from,const QString &to,const QString &mode) {
    if(commandBusy() || from==to)return false;
    auto next=m_world.creation;
    for (const auto &n:next.waterNodes)
        if (n.excludeSea && (n.id==from || n.id==to)) return false;
    // Extend the established network when attaching a new node in either
    // direction. When joining peers the source system supplies the defaults.
    const auto systems=wb::waterSystems(next);
    QStringList left,right;
    for (const auto &ids:systems) {
        if (ids.contains(from)) left=ids;
        if (ids.contains(to)) right=ids;
    }
    if (left.size()==1 && right.size()>1) left.swap(right);
    if (left!=right) {
        QJsonObject river,lake,fluid;
        for (const auto &n:next.waterNodes) if (left.contains(n.id)) {
            fluid=n.fluid();
            auto &style=n.basin?lake:river;
            if (style.isEmpty()) style=n.individual?n.alternate:n.style();
        }
        for (auto &n:next.waterNodes) if (right.contains(n.id)) {
            if(n.lava!=(fluid["kind"]=="lava") && right.size()>1) {
                emit failure("请先将两个水系设为同一种流体");return false;
            }
            QString fluidError;
            if(!n.setFluid(fluid,fluidError)){emit failure(fluidError);return false;}
            const auto &style=n.basin?lake:river;
            if (style.isEmpty()) continue;
            if (n.individual) n.alternate=style;
            else {
                QString error;
                if (!n.applyStyle(style,error)) {emit failure(error);return false;}
            }
        }
    }
    next.waterEdges.push_back({fresh("water-edge"),from,to,mode});
    if(!commitCreation(std::move(next),"开挖水道"))return false;
    setSelectedNode(from);
    return true;
}
bool Editor::addCaveMarker(const QString &id, const QString &kind, int x, int y, int z) {
    auto next = m_world.creation;
    wb::CaveMarker m;
    m.id = fresh("cave-marker");
    m.assetId = id;
    m.kind = kind;
    m.position = m.end = {float(x), float(y), float(z)};
    next.caveMarkers.push_back(m);
    return commitCreation(std::move(next), "新增洞穴标记");
}
QVariantMap Editor::evaluatePcg(const QString &id, double x, double z) const {
    for (auto &g : m_world.creation.graphs)
        if (g.id == id) {
            QString error;
            auto value = g.evaluate(x, z, m_world.height(int(x), int(z)), 0, m_world.seed, &error);
            return {{"ok", error.isEmpty()}, {"value", value}, {"error", error}};
        }
    return {{"ok", false}, {"error", "图不存在"}};
}
bool Editor::placeAt(int x, int y, int z) {
    if (m_placementAsset=="@water" || m_placementAsset=="@road") return false;
    if (m_placementAsset.isEmpty())
        return false;
    bool ok = placeAssetInstance(m_placementAsset, x, y + 1, z);
    if (ok) {
        m_placementAsset.clear();
        emit changed();
    }
    return ok;
}
bool Editor::creationFile(const QString &action, const QString &id, const QUrl &url) {
    if (!url.isLocalFile())
        return false;
    QString path = url.toLocalFile();
    if (action == "load_asset")
        return importStructureAsset(url);
    if (action == "load_graph")
        return !importLibraryGraph(url).isEmpty();
    if (QFileInfo(path).suffix().compare("wbasset", Qt::CaseInsensitive) == 0 &&
        m_sharedCatalog["entries"].toObject().contains(id)) {
        wb::SharedLibrary store(m_sharedLibraryPath);
        QString error;
        wb::World payload;
        if (!store.read(error) || !store.load(id, payload, error) ||
            !wb::SharedLibrary::saveAsset(path, store.entries()[id].toObject(), payload, error)) {
            emit failure(error);
            return false;
        }
        return true;
    }
    if (QFileInfo(path).suffix().compare("wblib", Qt::CaseInsensitive) == 0) {
        wb::SharedLibrary store(m_sharedLibraryPath); QString error; wb::World payload;
        if (!store.read(error) || !store.load(id, payload, error) || !wb::saveProject(path, payload, error)) { emit failure(error); return false; }
        return true;
    }
    if (m_sharedCatalog["entries"].toObject().contains(id) && !prepareLibraryAsset(id)) return false;
    QJsonObject data;
    if (action == "save_graph") {
        const auto *graph = wb::libraryGraph(m_world.creation, id);
        QString error;
        if (graph && !graphManifest(m_world.creation, *graph, path, data, error)) {
            emit failure(error);
            return false;
        }
    }
    if (action == "save_asset") {
        for (const auto &asset : m_world.creation.pcgAssets)
            if (asset.id == id) {
                const auto *graph = wb::libraryGraph(m_world.creation, id);
                QJsonObject manifest;
                QString hash, error;
                if (!graph || !graphManifest(m_world.creation, *graph, path, manifest, error) ||
                    !saveRecord(path, manifest, hash, error)) {
                    emit failure(error);
                    return false;
                }
                data = asset.toJson();
                data["graphRecord"] = hash;
            }
        QString assetId = id;
        QJsonObject instance;
        for (auto &p : m_world.creation.presets)
            if (p.id == id) {
                assetId = p.assetId;
                instance = p.toJson();
            }
        for (auto &a : m_world.creation.assets)
            if (a.id == assetId)
                data = QJsonObject{{"version", 1}, {"asset", a.toJson()}, {"instance", instance}};
        QJsonArray markers;
        for (auto &m : m_world.creation.caveMarkers)
            if (m.assetId == assetId)
                markers.append(m.toJson());
        if (data.contains("asset"))
            data["caveMarkers"] = markers;
    }
    if (data.isEmpty()) {
        emit failure("没有可保存的图或资产");
        return false;
    }
    QSaveFile file(path);
    auto bytes = QJsonDocument(data).toJson(QJsonDocument::Compact);
    if (bytes.size() > 64 * 1024 * 1024) {
        emit failure("便携资产/图超过64MiB交换预算，请缩小资产");
        return false;
    }
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
        emit failure(file.errorString());
        return false;
    }
    return true;
}

bool Editor::canResumeNetworkDrag() const {
    if (m_pendingStrokes.empty() || paintBlocked() || m_stroke || m_terrainStart || m_creationStart ||
        m_environmentStart || m_seaStart || m_parameterStart || !m_dragInstances.empty() || exportBusy() ||
        m_instanceGroupMove || generatingTerrain() ||
        (m_structureEditor && m_structureEditor->gestureActive())) return false;
    return !instanceMoveIds().isEmpty();
}
void Editor::beginCreationTransform() {
    const bool resume = canResumeNetworkDrag();
    if (!resume && commandBusy()) return;
    if (resume) {
        m_strokeTimer.stop();
        if (m_strokeCancel) m_strokeCancel->store(true);
    }
    m_creationStart = instanceCreationStart();
}
void Editor::previewCreationTransform(const QVariantMap &changes) {
    if (!m_creationStart)
        return;
    for (const auto &value : changes)
        if (!std::isfinite(value.toDouble()) || std::abs(value.toDouble()) > 2e7)
            return;
    auto &next = m_world.creation;
    bool found = false;
    // Compute from the gesture origin each time. Only the selected row
    // changes. Recopying all graphs, structures and networks on every
    // mouse sample made large selections stall even before regeneration.
    const QStringList positions{"x", "y", "z"}, scales{"scaleX", "scaleY", "scaleZ"};
    for (auto &v : next.volumes)
        if (v.id == m_selectedNode) {
            const auto &start = m_creationStart->volumes[size_t(&v - next.volumes.data())];
            v = start;
            found = true;
            for (int axis = 0; axis < 3; ++axis) {
                const QString key = QStringLiteral("rotation") + QStringLiteral("XYZ")[axis];
                v.rotation[axis] += changes.value(key, 0).toFloat();
            }
            const auto center = (v.min + v.max) * .5f;
            for (int axis = 0; axis < 3; ++axis) {
                if (changes.contains(scales[axis])) {
                    const float factor = float(std::clamp(changes[scales[axis]].toDouble(), .01, 16.));
                    const float half = std::max(.5f, (v.max[axis] - v.min[axis]) * .5f * factor);
                    v.min[axis] = center[axis] - half;
                    v.max[axis] = center[axis] + half;
                }
                if (changes.contains(positions[axis])) {
                    const float offset = float(std::round(changes[positions[axis]].toDouble()));
                    v.min[axis] += offset;
                    v.max[axis] += offset;
                }
            }
        }
    for (auto &p : next.presets)
        if (p.id == m_selectedNode) {
            const auto &start = m_creationStart->presets[size_t(&p - next.presets.data())];
            p = start;
            found = true;
            for (int axis = 0; axis < 3; ++axis) {
                p.position[axis] += float(std::round(changes.value(positions[axis], 0).toDouble()));
                if (changes.contains(scales[axis])) {
                    const float sign = p.scale[axis] < 0 ? -1.f : 1.f;
                    p.scale[axis] = sign * float(std::clamp(std::round(std::abs(p.scale[axis]) *
                                                                       changes[scales[axis]].toDouble()),
                                                            1., 8.));
                }
            }
            p.rotation.setY(p.rotation.y() +
                            float(std::round(changes.value("rotationY", 0).toDouble() / 90) * 90));
        }
    for(auto &n:next.waterNodes)
        if(n.id==m_selectedNode) {
            const auto &start = m_creationStart->waterNodes[size_t(&n - next.waterNodes.data())];
            n = start;
            found = true;
            for(int axis=0;axis<3;++axis)
                if(axis!=1 || n.basin)
                    n.position[axis]+=float(std::round(changes.value(positions[axis],0).toDouble()));
            if (!n.basin && !n.excludeSea) n.position.setY(wb::waterLevel(m_world,n));
        }
    for (auto &n:next.roadNodes)
        if (n.id==m_selectedNode) {
            const auto &start = m_creationStart->roadNodes[size_t(&n - next.roadNodes.data())];
            n = start;
            found = true;
            const float dy=std::round(changes.value("y",0).toFloat());
            if (dy!=0.f) {
                n.position.setY(std::clamp(float(wb::roadLevel(m_world,n))+dy,float(wb::World::MinY+1),float(wb::World::MaxY-2)));
                n.followTerrain=false;
            }
            n.position.setX(std::clamp(n.position.x()+std::round(changes.value("x",0).toFloat()),
                                      float(m_world.originX),float(m_world.originX+m_world.width-1)));
            n.position.setZ(std::clamp(n.position.z()+std::round(changes.value("z",0).toFloat()),
                                      float(m_world.originZ),float(m_world.originZ+m_world.depth-1)));
            if (n.followTerrain) n.position.setY(wb::roadLevel(m_world,n));
        }
    if (found) emit placementChanged();
}
void Editor::endCreationTransform(bool cancel) {
    if (!m_creationStart)
        return;
    auto before = m_creationStart;
    m_creationStart.reset();
    if (cancel || *before == m_world.creation) {
        if (cancel) m_world.creation = *before;
        if (!m_pendingStrokes.empty()) m_strokeTimer.start();
        if (cancel) emit changed();
        return;
    }
    wb::Command move;
    move.label = "变换创作实例";
    move.creationBefore = std::move(before);
    move.creationAfter = std::make_shared<const wb::CreationState>(m_world.creation);
    queueInstanceTransform(std::move(move));
}

// The snapshot is computed on a worker. A guarded event loop keeps the native
// synchronous GUI/MCP command contract while allowing progress and cancellation.
// All mutating entry points see assetBusy; revision is checked again at publish.
bool Editor::prepareCreation(wb::World &candidate, QString &error, bool cancellable, bool reuseMaterials, bool reuseScatter, QRect terrainDirty,
                             CreationDelta *delta, const wb::CreationState *previousLayers) {
    if (candidate.creation.volumes.empty() && candidate.creation.presets.empty() &&
        candidate.creation.waterNodes.empty() && candidate.creation.roadNodes.empty() &&
        !wb::hasGraphTerrain(candidate.heights.instances,candidate.seaLevel))
        return candidate.rebuildCreation(error);
    const auto revision = m_revision;
    auto control = std::make_shared<CreationControl>();
    m_creationControl = control;
    emit creationProgressChanged();
    m_creationBusy = true;
    m_creationCancellable = cancellable;
    QFutureWatcher<bool> watcher;
    QEventLoop loop;
    QTimer timer;
    timer.setInterval(80);
    connect(&timer, &QTimer::timeout, this, &Editor::creationProgressChanged);
    connect(&watcher, &QFutureWatcherBase::finished, &loop, &QEventLoop::quit);
    watcher.setFuture(QtConcurrent::run([&candidate, &error, control, reuseMaterials, reuseScatter, terrainDirty, delta, previousLayers] {
        if (reuseScatter && !wb::validateCreation(candidate.creation, error)) return false;
        const auto previous = candidate.generated;
        const bool ok = candidate.rebuildCreation(
            error,
            [control](int percent, const QString &) {
                control->progress = percent;
                return !control->cancelled.load();
            },
            reuseMaterials, reuseScatter, terrainDirty, previousLayers);
        if (ok && delta) compareGeneration(previous, candidate, *delta, control->cancelled);
        if (ok && control->cancelled.load()) {
            error = "已取消生成";
            return false;
        }
        return ok;
    }));
    // Start the private snapshot before refreshing the inspector. Busy
    // guards are already set, so cancellation and read-only UI queries still
    // work. A nested event loop in a subscriber may finish this short job.
    timer.start();
    emit changed();
    if (!watcher.isFinished()) loop.exec();
    timer.stop();
    bool ok = watcher.result();
    m_creationBusy = false;
    m_creationCancellable = false;
    m_creationControl.reset();
    emit creationProgressChanged();
    emit changed();
    if (revision != m_revision) {
        error = "生成期间工程已变化，结果已丢弃";
        return false;
    }
    return ok;
}
static QVariantMap renderFields(const wb::World &m_world, const QString &graphId, const QStringList &nodeIds,
                                const QString &volumeId, const std::atomic_bool *stop = nullptr) {
    const auto *graph = wb::libraryGraph(m_world.creation, graphId);
    if (!graph)
        return {};
    wb::PcgPlan plan;
    QString error;
    if (!wb::compileGraph(*graph, plan, error))
        return {};
    // Each sample evaluates the entire plan. Collect every requested card in the same pass.
    struct Field {
        int index;
        QImage image;
    };
    std::vector<Field> fields;
    for (int i = 0; i < int(plan.instructions.size()); ++i) {
        if (!nodeIds.contains(plan.instructions[i].id)) continue;
        auto &field = fields.emplace_back(Field{i, QImage(128, 128, plan.instructions[i].isColor()?QImage::Format_RGB32:QImage::Format_Grayscale8)});
        field.image.fill(0);
    }
    if (nodeIds.contains("@blocks"))fields.push_back({-1,QImage(128,128,QImage::Format_RGB32)});
    if (nodeIds.contains("@actual"))fields.push_back({-2,QImage(128,128,QImage::Format_RGB32)});
    if (fields.empty()) return {};
    for(auto &field:fields)if(field.index<0)field.image.fill(qRgb(28,28,28));
    QHash<int,QRgb> swatches;
    auto swatch=[&](int b,int x,int z){
        if(b<0 || b>=int(m_world.palette.size()))return qRgb(28,28,28);
        if(m_world.palette[b].name=="minecraft:lava")return qRgb(240,101,21);
        if(!swatches.contains(b))swatches[b]=b==wb::Water?qRgb(49,107,159):wb::surfaceTone(m_world,m_world.palette[b].label());
        const auto c=swatches[b];
        if(b!=wb::Grass && !m_world.biomeMarkers)return c;
        const auto tint=m_world.tintSurface({qRed(c)/255.f,qGreen(c)/255.f,qBlue(c)/255.f,1},wb::Block(b),x,z);
        return qRgb(qBound(0,qRound(tint.x()*255),255),qBound(0,qRound(tint.y()*255),255),qBound(0,qRound(tint.z()*255),255));
    };
    wb::PcgVolume volume;
    volume.min = {-32, 0, -32};
    volume.max = {32, 320, 32};
    for (auto &v : m_world.creation.volumes)
        if ((volumeId.isEmpty() && v.graphId == graph->id) || v.id == volumeId) {
            volume = v;
            break;
        }
    const bool mapped=std::any_of(plan.instructions.begin(),plan.instructions.end(),[](const auto &n) {
        return n.op==wb::PcgInstruction::Op::ColorBlocks;
    });
    auto without = m_world.heights;
    const bool bound = !volume.sourceId.isEmpty();
    bool sourceEnabled = !bound;
    if (bound)
        for (auto &source : without.instances)
            if (source.matchesSource(volume.sourceId)) {
                sourceEnabled = source.enabled && !source.libraryOnly;
                source.enabled = false;
            }
    auto elevation = [&](int x, int z) -> wb::SurfaceElevation {
        const int k=m_world.column(x,z);
        if(mapped) {
            if(m_world.generated) {
                const auto it=m_world.generated->heights.find(k);
                if(it!=m_world.generated->heights.end())return {double(it->second),it->second};
            }
            return wb::surfaceElevation(m_world.heights,k);
        }
        const int y=m_world.heights[k];
        return {double(y),y};
    };
    const auto footprint = wb::layerBounds(m_world,volume);
    const auto inverse = volume.orientation().inverted();
    const wb::PcgVolumeMask volumeMask(volume);
    std::vector<double> values;
    for (int z = 0; z < 128; ++z)
        for (int x = 0; x < 128; ++x) {
            if (!x && stop && stop->load()) return {};
            int wx = int(std::floor(footprint.x() + (x + .5) * footprint.width() / 128)),
                wz = int(std::floor(footprint.y() + (z + .5) * footprint.height() / 128));
            if (!m_world.contains(wx, 0, wz) || !sourceEnabled || !volume.visible || !volume.enabled)
                continue;
            int h = m_world.height(wx, wz), column = m_world.column(wx, wz);
            auto local = inverse.map(QVector3D(wx + .5f, h, wz + .5f));
            double mask = wb::layerMask(m_world,volume,volumeMask,local,wx,wz);
            if (mask <= 0.)
                continue;
            if (bound && volume.contributionOnly && volume.scope!="terrain")
                mask *=
                    std::clamp(double(std::abs(int(m_world.heights[column]) - int(without[column]))), 0., 1.);
            wb::PcgSample preview{double(wx), double(wz), double(h), double(m_world.heights.base(column)),
                                     0., local.x() - .5 - volume.min.x(), local.z() - .5 - volume.min.z(),
                                     mask, volume.seed, 1, &volume.overrides,
                                     wb::regionAt(m_world.heights.instances,wx,wz,volume.sourceId),
                                     wb::terrainChannelsAt(m_world.heights.instances,wx,wz,volume.sourceId),0.,0.,
                                     &m_world.heights.instances,&volume.sourceId};
            wb::sampleAlbedo(m_world,preview,volume.sourceId);
            wb::sampleRelief(m_world,preview,wx,wz,mapped?elevation(wx,wz).level:double(h),elevation,mapped,true);
            plan.evaluateValues(preview, values);
            for(auto &field:fields) {
                if(field.index<0) {
                    int y=h;
                    if(field.index==-2) {
                        y=std::min(wb::World::MaxY,std::max(h+32,m_world.seaLevel));
                        while(y>h && m_world.isAir(m_world.block(wx,y,wz)))--y;
                    }
                    auto block=m_world.block(wx,y,wz);
                    if(field.index==-1 && m_world.generated) {
                        if(auto paint=m_world.generated->paintAt(wx-m_world.originX,h,wz-m_world.originZ))
                            block=*paint;
                    }
                    field.image.setPixel(x,z,swatch(block,wx,wz));
                } else if(plan.instructions[field.index].isColor()) {
                    double c=values[field.index];
                    field.image.setPixel(x,z,c<0?qRgb(28,28,28):QRgb(c));
                } else field.image.scanLine(z)[x]=uchar(std::clamp(values[field.index],0.,1.)*255);
            }
        }
    QVariantMap result;
    for (const auto &field : fields) {
        if (stop && stop->load()) return {};
        QBuffer buffer;
        buffer.open(QIODevice::WriteOnly);
        field.image.save(&buffer, "PNG");
        result.insert(field.index<0?(field.index==-1?QString("@blocks"):QString("@actual")):plan.instructions[field.index].id, "data:image/png;base64," + QString::fromLatin1(buffer.data().toBase64()));
    }
    return result;
}
QString Editor::pcgPreview(const QString &graphId, const QString &nodeId, const QString &volumeId) const {
    return renderFields(m_world, graphId, {nodeId}, volumeId).value(nodeId).toString();
}
int Editor::requestFields(const QString &graphId, const QStringList &nodeIds, bool terrain) {
    if (m_fieldStop) m_fieldStop->store(true);
    auto stop = m_fieldStop = std::make_shared<std::atomic_bool>(false);
    int ticket = ++m_fieldTicket;
    auto *watch = new QFutureWatcher<QVariantMap>(this);
    connect(watch, &QFutureWatcher<QVariantMap>::finished, this, [this, ticket, watch, stop] {
        watch->deleteLater();
        if (!stop->load() && ticket == m_fieldTicket) emit fieldsReady(ticket, watch->result());
    });
    if (terrain) {
        wb::TerrainInstance copy;
        for (const auto &instance : m_world.heights.instances)
            if (instance.id == graphId) {copy = instance; break;}
        watch->setFuture(QtConcurrent::run([copy = std::move(copy),nodeIds,stop,sea=m_world.seaLevel] {
            QVariantMap result;
            for (const auto &id : nodeIds) {
                if (stop->load() || !copy.image) break;
                try {result.insert(id, wb::terrainPreview(copy,id,*stop,sea));}
                catch (const std::exception &) {}
            }
            return result;
        }));
    } else {
        watch->setFuture(QtConcurrent::run([world=m_world, graphId, nodeIds, stop]() -> QVariantMap {
            if (stop->load()) return {};
            try {return renderFields(world, graphId, nodeIds, {}, stop.get());}
            catch (const std::exception &) {return {};}
        }));
    }
    return ticket;
}
QVariantMap Editor::assetSlice(const QString &id, int y, bool classified) {
    for (auto &a : m_world.creation.assets)
        if (a.id == id) {
            QVariantList cells;
            for (auto &b : a.blocks)
                if (b.y == y)
                    cells << QVariant(QVariantList{b.x, b.z});
            QVariantList labels;
            if (classified) {
                const auto r = cachedCaveAnalysis(id);
                if (r && y >= 0 && y < a.height)
                    for (int z = 0; z < a.depth; ++z)
                        for (int x = 0; x < a.width; ++x) {
                            int label = r->labels.empty() ? 0 : r->labels[(y * a.depth + z) * a.width + x];
                            if (label)
                                labels << QVariant(QVariantList{x, z, label});
                        }
            }
            return {{"blocks", cells}, {"labels", labels}};
        }
    return {};
}

Editor *Editor::assetInspector() {
    if (!m_assetInspector) {
        m_assetInspector = std::make_unique<Editor>();
        m_assetInspector->m_inspectionOnly = true;
        m_assetInspector->m_tool = -1;
    }
    return m_assetInspector.get();
}
void Editor::displayRelief(wb::TerrainInstance previewTerrain) {
    auto inspector=assetInspector();
    const auto id=previewTerrain.id;

        // The graph preview always shows the complete sampled domain.
        if(previewTerrain.tiled()) {
            previewTerrain.x=previewTerrain.domainX();
            previewTerrain.z=previewTerrain.domainZ();
            previewTerrain.width=previewTerrain.domainWidth();
            previewTerrain.depth=previewTerrain.domainDepth();
            previewTerrain.tile={};
        }
        previewTerrain.libraryOnly = false;
        if (inspector->m_inspectionId == id && !inspector->m_world.heights.instances.empty() &&
            inspector->m_world.heights.instances.front() == previewTerrain)
            return;
        wb::WorldOptions options;
        options.width = options.depth = 32;
        options.flat = true;
        options.seaLevel = -64;
        auto world = wb::World::create(options);
        // Library-only sources are not part of the scene height field. Preview
        // them through a temporary scene copy without changing the project.
        world.heights.instances.push_back(std::move(previewTerrain));
        world.environment = inspector->m_world.environment;
        const bool reframe = inspector->m_inspectionId != id;
        inspector->m_world = std::move(world);
        inspector->m_inspectionId = id;
        ++inspector->m_revision;
        ++inspector->m_epoch;
        inspector->dirtyAll();
        emit inspector->changed();
        if (reframe)
            emit inspector->worldReset();
        return;
}
void Editor::previewGraphTerrain(const QString &id,const QVariantMap &graph,const QString &node,double split,int edge,int mode,int opacity) {
    if (m_reliefStop) m_reliefStop->store(true);
    for(auto &t:m_world.heights.instances) if(t.id==id) {
        if(graph.isEmpty() && node.isEmpty() && !mode) {displayRelief(t);return;}
        auto stop=m_reliefStop=std::make_shared<std::atomic_bool>(false);
        auto *watch=new QFutureWatcher<wb::TerrainInstance>(this);
        connect(watch,&QFutureWatcherBase::finished,this,[this,stop,watch,id,revision=m_revision,scene=activeSceneId()]{
            watch->deleteLater();
            if(stop!=m_reliefStop || revision!=m_revision || scene!=activeSceneId() || stop->load() || !m_assetInspector || m_assetInspector->m_inspectionId!=id) return;
            auto result=watch->result();
            if(result.image) displayRelief(std::move(result));
        });
        watch->setFuture(QtConcurrent::run([copy=wb::TerrainInstance(t),recipe=QJsonObject::fromVariantMap(graph),node,split,stop,edge,sea=m_world.seaLevel,mode,opacity]() mutable {
            try {
                if(mode==1||mode==2)copy.previewField=wb::previewHeight(copy,recipe,node,split,*stop,edge,sea);
                if((mode==1||mode==2) && !copy.previewField){copy.image.reset();return copy;}
                copy.previewMode=mode;
                copy.previewOpacity=std::clamp(opacity,0,100);
                if(!stop->load())copy.image=wb::previewHeight(copy,recipe,mode?QString():node,mode?-1:split,*stop,edge,sea,&copy);
                if(mode>=5&&mode<=9)copy.previewField=copy.channels[mode-5];
            }
            catch(const std::exception &) {copy.image.reset();}
            return copy;
        }));
        return;
    }
}
bool Editor::showAssetPreview(const QString &id) {
    if(m_reliefStop) m_reliefStop->store(true);
    if (!prepareLibraryAsset(id)) return false;
    auto found = std::find_if(m_world.creation.assets.begin(), m_world.creation.assets.end(),
                              [&](auto &a) { return a.id == id; });
    auto *inspector = assetInspector();
    if (found == m_world.creation.assets.end()) {
        const auto &terrains = m_world.heights.instances;
        auto terrain =
            std::find_if(terrains.begin(), terrains.end(), [&](const auto &t) { return t.id == id; });
        if (terrain == terrains.end())
            return false;
        displayRelief(*terrain);
        return true;
    }
    if (inspector->m_world.assets == m_world.assets && !inspector->m_world.creation.assets.empty() &&
        inspector->m_world.creation.assets.front().blocks == found->blocks && inspector->m_inspectionId == id)
        return true;
    auto asset = *found;
    asset.placement = "place";
    asset.groundBlend = 0;
    asset.entities.clear();
    asset.pivot = {float(asset.width / 2), 0, float(asset.depth / 2)};
    wb::WorldOptions options;
    options.width = std::max(32, ((asset.width + 31) / 32) * 32);
    options.depth = std::max(32, ((asset.depth + 31) / 32) * 32);
    options.flat = true;
    options.baseHeight = -63;
    options.seaLevel = -64;
    auto world = wb::World::create(options);
    world.setAssets(m_world.assets);
    world.creation.assets.push_back(asset);
    wb::AssetPreset p;
    p.id = "asset-preview";
    p.assetId = asset.id;
    p.position = {0, -63, 0};
    world.creation.presets.push_back(p);
    QString error;
    if (!world.rebuildCreation(error)) {
        emit failure(error);
        return false;
    }
    world.environment = inspector->m_world.environment;
    inspector->m_world = std::move(world);
    inspector->m_inspectionId = id;
    ++inspector->m_revision;
    ++inspector->m_epoch;
    inspector->dirtyAll();
    emit inspector->changed();
    emit inspector->worldReset();
    return true;
}

namespace {
// Empty IDs are invalid for both terrain and PCG nodes. This leaves every
// existing node-id -> [x,y] entry readable by earlier versions of the editor.
const QString frameKey = QStringLiteral("");

bool validLayoutId(const QString &id) {
    return id.size() <= 256 && !id.trimmed().isEmpty();
}
bool validCoordinate(const QJsonValue &v) {
    return v.isDouble() && std::isfinite(v.toDouble()) && std::abs(v.toDouble()) <= 1e7;
}
bool validFrames(const QJsonArray &frames) {
    if (frames.size() > 256) return false;
    QSet<QString> ids, assigned;
    qsizetype characters = 0;
    for (const auto value : frames) {
        const auto frame = value.toObject();
        const auto id = frame["id"].toString();
        const auto color = frame["color"].toInt(-1);
        if (frame.size() != 9 || !validLayoutId(id) || ids.contains(id) ||
            !frame["title"].isString() || frame["title"].toString().size() > 96 ||
            !frame["text"].isString() || frame["text"].toString().size() > 2048 ||
            color < 0 || color > 5 || !frame["members"].isArray() ||
            !validCoordinate(frame["x"]) || !validCoordinate(frame["y"]) ||
            !validCoordinate(frame["width"]) || frame["width"].toDouble() < 1 ||
            !validCoordinate(frame["height"]) || frame["height"].toDouble() < 1)
            return false;
        ids.insert(id);
        characters += frame["title"].toString().size() + frame["text"].toString().size();
        if (characters > 65536) return false;
        // Membership survives deletion and undo of nodes, so allow missing
        // IDs while enforcing one owner per node across all frames.
        for (const auto member : frame["members"].toArray()) {
            const auto node = member.toString();
            if (!validLayoutId(node) || assigned.contains(node) || assigned.size() >= 1024)
                return false;
            assigned.insert(node);
        }
    }
    return true;
}

bool validOutlineGroups(const QJsonArray &groups) {
    if (groups.size() > 1024) return false;
    QSet<QString> ids, assigned;
    for (const auto value : groups) {
        const auto group = value.toObject();
        const auto id = group.value("id").toString();
        const auto name = group.value("name").toString();
        if (group.size() != 3 || !id.startsWith("outline-group-") || id.size() <= 14 ||
            id.size() > 128 || ids.contains(id) || name.size() > 128 || name.trimmed().isEmpty() ||
            !group.value("members").isArray()) return false;
        ids.insert(id);
        for (const auto member : group.value("members").toArray()) {
            const auto node = member.toString();
            if (!validLayoutId(node) || node.startsWith("outline-group-") ||
                node.startsWith("water-system:") || node.startsWith("road-network:") ||
                node == "environment" || node.startsWith("environment-") || node == "scene-sea" ||
                node == "terrain-foundation" || assigned.contains(node) || assigned.size() >= 16384)
                return false;
            assigned.insert(node);
        }
    }
    return true;
}
} // namespace

// A graph's local arrangement is independent of its generation and library revisions.
QString Editor::layoutKey(const QString &id,bool terrain) const {
    const auto identity=m_sharedLibraryPath+(terrain?"/terrain/":"/graph/")+id;
    return "canvas/"+QString::fromLatin1(QCryptographicHash::hash(identity.toUtf8(),QCryptographicHash::Sha256).toHex());
}
QJsonObject Editor::graphLayout(const QString &key) const {
    if (!m_positions.contains(key)) {
        auto layout = QJsonDocument::fromJson(QSettings().value(key).toByteArray()).object();
        const auto groups = layout.value(frameKey);
        if (!groups.isUndefined() && (!groups.isArray() || !validFrames(groups.toArray())))
            layout.remove(frameKey);
        if (key.startsWith("outline/") && !validOutlineGroups(layout.value("groups").toArray()))
            layout = {};
        m_positions.insert(key, layout);
    }
    return m_positions.value(key);
}
QString Editor::outlineLayoutKey() const {
    if (m_path.isEmpty()) return "outline/session";
    auto entry = QDir::cleanPath(projectEntry());
#ifdef Q_OS_WIN
    entry = entry.toCaseFolded();
#endif
    const auto identity = entry.toUtf8() + '\0' + activeSceneId().toUtf8();
    return "outline/" + QString::fromLatin1(QCryptographicHash::hash(identity, QCryptographicHash::Sha256).toHex());
}
QVariantList Editor::outlineGroups() const {
    return graphLayout(outlineLayoutKey()).value("groups").toArray().toVariantList();
}
void Editor::trackOutlinePath() {
    if (m_outlinePathConnection) return;
    // First save and Save As keep this document's history. Opening another
    // scene clears history and must never copy the old document's groups.
    m_outlinePathConnection = connect(this, &Editor::changed, this,
        [this, path = m_path, key = outlineLayoutKey()]() mutable {
            if (path == m_path || m_path.isEmpty() || m_readingProject) return;
            path = m_path;
            const auto next = outlineLayoutKey();
            if (key == next) return;
            // resetHistory may already have cleared this document before
            // worldReset arrives. Never migrate into a freshly opened scene.
            bool found = false;
            for (auto &entry : m_history)
                if (entry.layoutKey == key) {
                    entry.layoutKey = next;
                    found = true;
                }
            if (!found) return;
            storePositions(next, m_positions.value(key));
            key = next;
            emit layoutRestored();
        });
    connect(this, &Editor::worldReset, this, [this] {
        disconnect(m_outlinePathConnection);
        m_outlinePathConnection = {};
        m_positions.remove("outline/session");
    }, Qt::SingleShotConnection);
}
bool Editor::setOutlineGroups(const QVariantList &groups) {
    if (commandBusy() || groups.size() > 1024) return false;
    const auto rows = QJsonArray::fromVariantList(groups);
    if (!validOutlineGroups(rows)) return false;
    // Retain missing members across delete/undo, but native hierarchies
    // (water systems and road networks) keep their own grouping.
    QSet<QString> native;
    for (const auto &node : m_world.creation.waterNodes) native.insert(node.id);
    for (const auto &node : m_world.creation.roadNodes) native.insert(node.id);
    if (!native.isEmpty())
        for (const auto group : rows)
            for (const auto member : group.toObject().value("members").toArray())
                if (native.contains(member.toString())) return false;
    const auto key = outlineLayoutKey();
    const auto previous = graphLayout(key);
    const auto next = rows.isEmpty() ? QJsonObject{} : QJsonObject{{"groups", rows}};
    if (previous == next) return true;
    trackOutlinePath();
    return commitLocalLayout(key, previous, next);
}
QVariantList Editor::graphFrames(const QString &id, bool terrain) const {
    if (!validLayoutId(id)) return {};
    return graphLayout(layoutKey(id, terrain)).value(frameKey).toArray().toVariantList();
}
QVariantMap Editor::positionedGraph(QJsonObject graph,bool terrain) const {
    const auto positions = graphLayout(layoutKey(graph["id"].toString(), terrain));
    if (positions.isEmpty()) return graph.toVariantMap();
    auto nodes=graph["nodes"].toArray();
    for (int k=0;k<nodes.size();++k) {
        auto node=nodes[k].toObject();
        auto xy=positions.value(node["id"].toString()).toArray();
        if (xy.size()!=2) continue;
        auto p=node["parameters"].toObject();
        p["uiX"]=xy[0];p["uiY"]=xy[1];
        node["parameters"]=p;
        nodes[k]=node;
    }
    graph["nodes"]=nodes;
    return graph.toVariantMap();
}
void Editor::storePositions(const QString &key,const QJsonObject &positions) {
    m_positions[key]=positions;
    if (key == "outline/session") return;
    m_pendingPositions.insert(key);
    m_layoutTimer.start(900);
}
void Editor::flushPositions() {
    if (m_pendingPositions.isEmpty()) return;
    QSettings settings;
    for (const auto &key:m_pendingPositions)
        settings.setValue(key,QJsonDocument(m_positions.value(key)).toJson(QJsonDocument::Compact));
    m_pendingPositions.clear();
}
bool Editor::moveGraphNodes(const QString &id, bool terrain, const QVariantList &positions) {
    return !positions.isEmpty() && commitGraphLayout(id, terrain, positions, nullptr);
}
bool Editor::setGraphFrames(const QString &id, bool terrain, const QVariantList &frames,
                            const QVariantList &positions) {
    return commitGraphLayout(id, terrain, positions, &frames);
}
bool Editor::commitGraphLayout(const QString &id, bool terrain, const QVariantList &positions,
                               const QVariantList *frames) {
    if (!validLayoutId(id) || positions.size() > 256 || commandBusy()) return false;
    const auto key = layoutKey(id, terrain);
    const auto previous = graphLayout(key);
    auto next = previous;
    if (frames) {
        if (frames->size() > 256) return false;
        const auto groups = QJsonArray::fromVariantList(*frames);
        if (!validFrames(groups)) return false;
        if (groups.isEmpty()) next.remove(frameKey);
        else next[frameKey] = groups;
    }
    QSet<QString> moved;
    for (const auto &value : positions) {
        const auto row = QJsonObject::fromVariantMap(value.toMap());
        const auto node = row["id"].toString();
        if (!validLayoutId(node) || moved.contains(node) ||
            !validCoordinate(row["x"]) || !validCoordinate(row["y"])) return false;
        next[node] = QJsonArray{row["x"], row["y"]};
        moved.insert(node);
    }
    return commitLocalLayout(key, previous, next);
}
bool Editor::commitLocalLayout(const QString &key, const QJsonObject &previous, const QJsonObject &next) {
    if (previous == next) return true;
    m_history.erase(m_history.begin() + m_cursor, m_history.end());
    m_history.push_back({{}, m_state, m_state, key, previous, next});
    if (m_history.size() > 64) m_history.erase(m_history.begin());
    m_cursor = int(m_history.size());
    storePositions(key, next);
    emit placementChanged();
    return true;
}

// Keep a local library for reuse. The scene graph itself carries a complete
// snapshot, so editing or removing a library entry cannot change old worlds.
QVariantMap Editor::createGraphMacro(const QVariantMap &request) {
    const auto data=QJsonObject::fromVariantMap(request);
    const bool terrain=data["terrain"].toBool();
    QString error;
    if (data.contains("expand")) {
        auto graph=data["graph"].toObject();
        if(!wb::expandMacros(graph,terrain,error,data["expand"].toString()))return {{"error",error}};
        return {{"graph",graph.toVariantMap()}};
    }
    auto definition=data["definition"].toObject();
    definition["id"]=fresh("macro");
    definition["terrain"]=terrain;
    definition["version"]=1;
    if(!wb::checkMacro(definition,error))return {{"error",error}};
    return {{"definition",definition.toVariantMap()}};
}
QVariantList Editor::graphMacros(bool terrain) const {
    QVariantList list;
    QSettings storage;
    storage.beginGroup("nodeMacros");
    for(const auto &key:storage.childKeys()) {
        const auto d=QJsonDocument::fromJson(storage.value(key).toByteArray()).object();
        QString error;
        if(d["terrain"].toBool()==terrain && d["id"]==key && wb::checkMacro(d,error))
            list.append(d.toVariantMap());
    }
    return list;
}
bool Editor::storeGraphMacro(const QVariantMap &definition,bool replace) {
    const auto d=QJsonObject::fromVariantMap(definition);
    QString error;
    if(!wb::checkMacro(d,error)) {emit failure(error);return false;}
    QSettings storage;
    storage.beginGroup("nodeMacros");
    const auto id=d["id"].toString();
    if(!replace && storage.contains(id)) {
        emit failure("宏库中已有该项，请另存或确认更新");return false;
    }
    storage.setValue(id,QJsonDocument(d).toJson(QJsonDocument::Compact));
    storage.sync();
    if(storage.status()!=QSettings::NoError) {emit failure("无法保存宏库");return false;}
    emit macroLibraryChanged();
    return true;
}
bool Editor::removeGraphMacro(const QString &id) {
    QSettings storage;
    storage.beginGroup("nodeMacros");
    if(!storage.childKeys().contains(id))return false;
    storage.remove(id);
    storage.sync();
    if (storage.status()!=QSettings::NoError) {emit failure("移除宏失败");return false;}
    emit macroLibraryChanged();
    return true;
}
bool Editor::exportGraphMacro(const QVariantMap &definition,const QUrl &file) {
    const auto d=QJsonObject::fromVariantMap(definition);
    QString error;
    if (!file.isLocalFile() || !wb::checkMacro(d,error)) {
        emit failure(error.isEmpty()?"请选择本地文件":error);
        return false;
    }
    const auto bytes=QJsonDocument(d).toJson(QJsonDocument::Compact);
    QSaveFile output(file.toLocalFile());
    if (!output.open(QIODevice::WriteOnly) || output.write(bytes)!=bytes.size() || !output.commit()) {
        emit failure("宏导出失败，"+output.errorString());return false;
    }
    return true;
}
QVariantMap Editor::importGraphMacro(const QUrl &file,bool terrain) {
    QFile input(file.toLocalFile());
    if (!file.isLocalFile() || !input.open(QIODevice::ReadOnly) || input.size()>1024*1024)
        return {{"error","请选择不超过 1 MiB 的本地宏文件"}};
    auto def=QJsonDocument::fromJson(input.read(1024*1024+1)).object();
    QString error;
    if (!wb::checkMacro(def,error)) return {{"error",error}};
    if (def["terrain"].toBool()!=terrain)
        return {{"error",terrain?"这是 PCG 宏，请在 PCG 图中导入":"这是地形宏，请在地形图中导入"}};
    QSet<QString> names;
    for(const auto &row:graphMacros(terrain)) names.insert(row.toMap()["name"].toString().toCaseFolded());
    const auto base=def["name"].toString().trimmed();
    QString name=base;
    for(int suffix=2;names.contains(name.toCaseFolded());++suffix)
        name=base.left(53)+" "+QString::number(suffix);
    def["id"]=fresh("macro");
    def["name"]=name;
    if(!storeGraphMacro(def.toVariantMap(),false))return {{"error","无法写入本机宏库"}};
    return {{"definition",def.toVariantMap()}};
}
