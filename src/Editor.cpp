#include "core/TerrainWater.h"
#include "Editor.h"
#include <unordered_set>
#include "Viewport.h"
#include "ViewportBindings.h"
#include <QKeyEvent>
#include <QKeySequence>
#include "McpServer.h"
#include "core/Project.h"
#include "core/Heightmap.h"
#include "core/LiquidSurface.h"
#include "core/MinecraftImport.h"
#include "core/SharedLibrary.h"
#include <QTemporaryDir>
#include <QJsonDocument>
#include <QSaveFile>
#include "core/RenderSupport.h"
#include "core/TerrainSurface.h"
#include "core/SceneSurface.h"
#include <QBuffer>
#include <QClipboard>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHash>
#include <QJsonArray>
#include <QRegularExpression>
#include <QSettings>
#include <QThreadPool>
#include <QUuid>
#include <QtConcurrent>
#include <algorithm>

namespace {
QJsonObject graphEvaluation(QJsonObject graph) {
    graph.remove("name");
    graph.remove("diagnostics");
    auto nodes = graph["nodes"].toArray();
    for (int i = 0; i < nodes.size(); ++i) {
        auto node = nodes[i].toObject();
        auto params = node["parameters"].toObject();
        params.remove("uiX"); params.remove("uiY");
        if (node["type"] == "subgraph" && params["graph"].isObject())
            params["graph"] = graphEvaluation(params["graph"].toObject());
        node["parameters"] = params;
        nodes[i] = node;
    }
    graph["nodes"] = nodes;
    return graph;
}
// Area hints are requested only when the ground is unchanged. Resolve scene
// and terrain scopes against it instead of using their fallback polygon box.
struct PaintChange {
    const wb::World &world;
    QRect area;
};
// Compare only producers that contribute to this pass, preserving layer order.
// An unreferenced graph, label or graph canvas position does not change voxels.
bool sameOutput(const wb::CreationState &a, const wb::CreationState &b, const QString &output,
                PaintChange *affected = nullptr) {
    if (output=="output_surface" && a.graphs!=b.graphs) {
        QSet<QString> checked;
        for (const auto &n:a.waterNodes) if (n.enabled)
            for (const auto &id:{n.bedGraph,n.shoreGraph}) {
                if (id.isEmpty() || checked.contains(id)) continue;
                checked.insert(id);
                const auto *old=wb::libraryGraph(a,id),*next=wb::libraryGraph(b,id);
                if (!old || !next || graphEvaluation(old->toJson())!=graphEvaluation(next->toJson()))
                    return false;
            }
    }
    auto inputs = [&](const wb::CreationState &state) {
        std::vector<std::pair<wb::PcgVolume, const wb::PcgGraph *>> active;
        for (const auto &v : state.volumes) {
            if (!v.enabled || !v.visible) continue;
            const auto *g = wb::libraryGraph(state, v.graphId);
            if (!g || !g->enabled || std::none_of(g->nodes.begin(), g->nodes.end(),
                [&](const auto &node) { return node.type == output; })) continue;
            active.emplace_back(v, g);
            active.back().first.name.clear();
        }
        return active;
    };
    const auto left = inputs(a), right = inputs(b);
    bool same = true;
    for (size_t i = 0; i < std::max(left.size(), right.size()); ++i) {
        if (i < left.size() && i < right.size()) {
            const auto &[v, g] = left[i];
            const auto &[other, peer] = right[i];
            if (v == other && (*g == *peer || graphEvaluation(g->toJson()) == graphEvaluation(peer->toJson())))
                continue;
        }
        if (!affected) return false;
        same = false;
        // Include where the old layer used to be, especially on hide/delete.
        for (const auto *list : {&left, &right})
            if (i < list->size())
                affected->area |= wb::layerBounds(affected->world, (*list)[i].first).toAlignedRect();
    }
    return same;
}
// Only live consumers can invalidate generated voxels. Check both scenes so that
// disabling/removing an instance cannot strand its old footprint or reservations.
QSet<QString> activeRoadNodes(const wb::CreationState &s) {
    QSet<QString> ids;
    for (const auto &e : s.roadEdges) {
        if (!e.enabled) continue;
        ids.insert(e.from);
        ids.insert(e.to);
    }
    return ids;
}
void collectStructureInputs(const wb::CreationState &s, QSet<QString> &ids, bool roadsOnly) {
    const auto connected = activeRoadNodes(s);
    for (const auto &n : s.roadNodes)
        if (n.enabled && connected.contains(n.id))
            for (const auto &choice : n.style().assets)
                if (!choice.assetId.isEmpty() && choice.weight > 0)
                    ids.insert(choice.assetId);
    if (roadsOnly) return;
    for (const auto &p : s.presets)
        if (p.enabled) ids.insert(p.assetId);
    QSet<QString> seen;
    for (const auto &v : s.volumes) {
        if (!v.enabled || !v.visible || seen.contains(v.graphId)) continue;
        seen.insert(v.graphId);
        if (const auto *g = wb::libraryGraph(s, v.graphId); g && g->enabled)
            for (const auto &id : wb::scatterReferences(*g)) ids.insert(id);
    }
}
bool sameStructureInputs(const wb::CreationState &a, const wb::CreationState &b, bool roadsOnly) {
    if (a.assets == b.assets && a.caveMarkers == b.caveMarkers) return true;
    QSet<QString> ids;
    collectStructureInputs(a, ids, roadsOnly);
    collectStructureInputs(b, ids, roadsOnly);
    if (ids.isEmpty()) return true;
    QHash<QString, const wb::StructureAsset *> previous;
    for (const auto &asset : a.assets)
        if (ids.contains(asset.id)) previous.insert(asset.id, &asset);
    for (const auto &asset : b.assets) {
        if (!ids.contains(asset.id)) continue;
        const auto *old = previous.take(asset.id);
        if (!old || *old != asset) return false;
    }
    if (!previous.isEmpty()) return false;
    auto markers = [&](const wb::CreationState &state) {
        std::vector<wb::CaveMarker> active;
        for (const auto &m : state.caveMarkers)
            if (ids.contains(m.assetId)) active.push_back(m);
        return active;
    };
    return a.caveMarkers == b.caveMarkers || markers(a) == markers(b);
}
bool sameMaterials(const wb::CreationState &a, const wb::CreationState &b, PaintChange *affected = nullptr) {
    if(a.presets!=b.presets && std::any_of(b.graphs.begin(),b.graphs.end(),[](auto &g){
        return std::any_of(g.nodes.begin(),g.nodes.end(),[](auto &n){return n.type=="foundation_mask";});
    }))return false;
    return a.roadNodes==b.roadNodes && a.roadEdges==b.roadEdges &&
           (a.roadEdges.empty() || sameStructureInputs(a, b, true)) &&
           a.riverProfiles==b.riverProfiles && a.waterNodes==b.waterNodes && a.waterEdges==b.waterEdges && a.bedEdits==b.bedEdits &&
           sameOutput(a, b, "output_surface", affected);
}
QRect waterEditArea(const wb::CreationState &a, const wb::CreationState &b) {
    // generateCreation expands this hint to the actual changed ground after
    // both lake fills and river carving. A distant lake no longer forces a full repaint.
    const bool changedWater=a.waterNodes!=b.waterNodes || a.waterEdges!=b.waterEdges ||
                            a.riverProfiles!=b.riverProfiles || a.bedEdits!=b.bedEdits;
    if (!changedWater || a.roadNodes!=b.roadNodes || a.roadEdges!=b.roadEdges ||
        a.volumes!=b.volumes || a.graphs!=b.graphs || a.presets!=b.presets ||
        a.assets!=b.assets || a.caveMarkers!=b.caveMarkers) return {};
    return wb::waterFootprint(a, {}, &b).united(wb::waterFootprint(b, {}, &a));
}
QRect generationEditArea(const wb::CreationState &before, const wb::CreationState &after) {
    if (before.waterNodes != after.waterNodes || before.waterEdges != after.waterEdges ||
        before.riverProfiles != after.riverProfiles || before.bedEdits != after.bedEdits)
        return waterEditArea(before, after);
    return wb::roadEditArea(before, after);
}
bool materialEditOnly(const wb::CreationState &a, const wb::CreationState &b) {
    return a.presets == b.presets && a.assets == b.assets && a.caveMarkers == b.caveMarkers &&
           a.roadNodes.empty() && b.roadNodes.empty() && a.waterNodes.empty() && b.waterNodes.empty() && sameOutput(a, b, "output_scatter");
}
bool creationMetadataOnly(const wb::CreationState &before, const wb::CreationState &after) {
    auto metadata = before;
    metadata.pcgAssets = after.pcgAssets;
    if (before.assets != after.assets || before.caveMarkers != after.caveMarkers) {
        if (!sameStructureInputs(before, after, false)) return false;
        metadata.assets = after.assets;
        metadata.caveMarkers = after.caveMarkers;
    }
    if (before.roadNodes != after.roadNodes && before.roadEdges == after.roadEdges) {
        const auto active = activeRoadNodes(before);
        auto endpoints = [&](const auto &nodes) {
            std::vector<wb::RoadNode> used;
            for (const auto &n : nodes)
                if (active.contains(n.id)) {
                    used.push_back(n);
                    used.back().name.clear();
                }
            return used;
        };
        if (endpoints(before.roadNodes) != endpoints(after.roadNodes)) return false;
        metadata.roadNodes = after.roadNodes;
    }
    // The affected node snapshots are compared below. Editing an unused
    // colour table by itself never requires a scene rebuild.
    metadata.mappings=after.mappings;
    if (before.riverProfiles!=after.riverProfiles) {
        QSet<QString> active;
        for (const auto &n:after.waterNodes)
            if (n.enabled && n.useProfile && !n.profileId.isEmpty()) active.insert(n.profileId);
        for (const auto &p:before.riverProfiles) if (active.contains(p.id)) {
            const auto it=std::find_if(after.riverProfiles.begin(),after.riverProfiles.end(),
                [&](const auto &other){return p.id==other.id;});
            if (it==after.riverProfiles.end() || *it!=p) return false;
        }
        metadata.riverProfiles=after.riverProfiles;
    }
    if(metadata.waterNodes.size()==after.waterNodes.size())
        for(size_t i=0;i<after.waterNodes.size();++i) {
            auto &n=metadata.waterNodes[i];
            n.name=after.waterNodes[i].name;
            n.alternate=after.waterNodes[i].alternate;
            n.individual=after.waterNodes[i].individual;
        }
    metadata.folders = after.folders;
    metadata.assetFolders = after.assetFolders;
    if (before.volumes != after.volumes || before.graphs != after.graphs) {
        if (!sameOutput(before, after, "output_surface") || !sameOutput(before, after, "output_scatter"))
            return false;
        metadata.volumes = after.volumes;
        metadata.graphs = after.graphs;
    }
    if (metadata.presets.size() == after.presets.size())
        for (size_t i=0; i<after.presets.size(); ++i)
            metadata.presets[i].name = after.presets[i].name;
    return metadata == after;
}
const QHash<QString,QString> &defaultBindings() {
    static const auto defaults = [] {
        QHash<QString, QString> result{
        {"save", "Ctrl+S"},          {"open", "Ctrl+O"},  {"new", "Ctrl+N"},
        {"copyObjects", "Ctrl+C"}, {"cutObjects", "Ctrl+X"}, {"pasteObjects", "Ctrl+V"},
        {"undo", "Ctrl+Z"},          {"redo", "Ctrl+Y"},  {"clearSelection", "Ctrl+D"},
        {"deleteTerrain", "Del"}, {"focus", "F"},      {"translateGizmo", "W"},
        {"rotateGizmo", "E"},        {"scaleGizmo", "R"}, {"toolCycle", "1"},
        {"toolFlatten", "2"},
        {"toolPaint", "5"},          {"toolSmooth", "6"}, {"toolSelect", "7"},
        {"toolNavigate", "0"}, {"assetLibrary", "Ctrl+Space"}, {"redoAlternate", "Ctrl+Shift+Z"}, {"cancelSelection", "Esc"},
        {"brushSmaller", "["}, {"brushLarger", "]"}, {"frameWorld", ""}, {"resetCamera", ""}};
        for (const auto &a : viewportInput::mouseActions) result.insert(a.id, a.binding);
        for (const auto &a : viewportInput::flightActions) result.insert(a.id, a.binding);
        return result;
    }();
    return defaults;
}
QString defaultShortcut(const QString &action) {
    return defaultBindings().value(action);
}
bool sharedShortcut(const QString &a, const QString &b) {
    // Flying is a separate context. W/E and Blender's S stay available to tools on release.
    if (viewportInput::flightAction(a) != viewportInput::flightAction(b))
        return a != "cancelSelection" && b != "cancelSelection";
    return (a == "toolSmooth" && b == "scaleGizmo") || (a == "scaleGizmo" && b == "toolSmooth");
}
bool oldBlender(const QVariantMap &map) {
    return !map.contains("pan") && !map.contains("orbitCursor") &&
           map.value("toolNavigate") == "W" && map.value("toolCycle") == "E" &&
           map.value("scaleGizmo") == "S" && map.value("toolSmooth") == "S";
}
void upgradeMouseBindings(QVariantMap &map, const QVariant &invert = {}) {
    if (map.contains("pan") || map.contains("orbitCursor")) return;
    const bool cursorOrbit = invert.isValid() ? !invert.toBool() : oldBlender(map);
    map.insert("pan", cursorOrbit ? "Shift+MiddleButton" : "MiddleButton");
    map.insert("orbitCursor", cursorOrbit ? "MiddleButton" : "Shift+MiddleButton");
}
void migrateShortcuts(QSettings &settings) {
    const auto invert = settings.value("input/invertMiddleShift");
    settings.beginGroup("shortcuts");
    if (!settings.contains("pan") && !settings.contains("orbitCursor")) {
        QVariantMap map;
        for (const auto &key : settings.childKeys()) map.insert(key, settings.value(key));
        if (invert.isValid() || oldBlender(map)) {
            upgradeMouseBindings(map, invert);
            settings.setValue("pan", map.value("pan"));
            settings.setValue("orbitCursor", map.value("orbitCursor"));
        }
    }
    settings.endGroup();
    auto custom = settings.value("keymap/custom").toMap();
    if (!custom.isEmpty() && !custom.contains("pan")) {
        upgradeMouseBindings(custom, invert);
        for (auto i = defaultBindings().cbegin(); i != defaultBindings().cend(); ++i)
            if (!custom.contains(i.key())) custom.insert(i.key(), i.value());
        settings.setValue("keymap/custom", custom);
    }
    if (invert.isValid()) settings.remove("input/invertMiddleShift");
}
bool loadBindings(const QString &path, QString &name, QJsonObject &bindings, QString &error) {
    QFile file(path);
    error = "无法读取快捷键预设或格式无效";
    if (!QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly) || file.size()>65536) return false;
    const auto raw = file.read(65537);
    if (raw.size()>65536) return false;
    const auto data = QJsonDocument::fromJson(raw).object();
    name = data["name"].toString().trimmed();
    const auto supplied = data["bindings"].toObject();
    if (data["schema"] != 1 || name.isEmpty() || name.size()>100 || supplied.isEmpty()) return false;
    const auto &defaults = defaultBindings();
    for (auto i = supplied.begin(); i != supplied.end(); ++i)
        if (!defaults.contains(i.key()) || !i.value().isString()) {
            error = "无效的快捷键操作：" + i.key();
            return false;
        }
    const bool blender = oldBlender(supplied.toVariantMap());
    QHash<QString,QStringList> used;
    for (auto i = defaults.begin(); i != defaults.end(); ++i) {
        auto text = supplied.value(i.key()).toString(i.value()).trimmed();
        if (blender && i.key() == "pan") text = "Shift+MiddleButton";
        if (blender && i.key() == "orbitCursor") text = "MiddleButton";
        if (!text.isEmpty()) {
            const auto value = viewportInput::normalize(i.key(), text);
            if (value.isEmpty()) {
                error = "无效的快捷键：" + i.key();
                return false;
            }
            for (const auto &owner : used.value(value)) {
                if (!sharedShortcut(owner, i.key())) {
                    error = "快捷键冲突：" + value + " (" + owner + ", " + i.key() + ")";
                    return false;
                }
            }
            text = value;
            used[value] << i.key();
        }
        bindings[i.key()] = text;
    }
    return true;
}
} // namespace

Editor::Editor(QObject *parent)
    : QObject(parent), m_world(wb::World::create()), m_scene(std::make_shared<wb::MeshScene>()) {
    connect(this, &Editor::changed, this, &Editor::placementChanged);
    connect(this, &Editor::placementChanged, this, &Editor::meshStatusChanged);
    connect(this,&Editor::terrainBuildProgress,this,[this](int percent,const QString &message){
        m_terrainJob["progress"]=percent;
        m_terrainJob["message"]=message;
    });
    connect(this,&Editor::terrainBuildFinished,this,[this](bool ok,const QString &message){
        m_terrainJob["busy"]=false;
        m_terrainJob["state"]=ok?"completed":m_terrainJob["cancel_requested"].toBool()?"cancelled":"failed";
        m_terrainJob["message"]=message;
        if(ok)m_terrainJob["progress"]=100;
    });
    m_surfaceWorkers.setMaxThreadCount(std::clamp(QThread::idealThreadCount() - 2, 1, 10));
    QSettings settings;
    migrateShortcuts(settings);
    m_exactRadiusChunks = std::clamp(settings.value("performance/exactRadiusChunks", 4).toInt(), 1, 12);
    m_terrainMemoryPercent = std::clamp(settings.value("performance/terrainMemoryPercent", 50).toInt(), 5, 80);
    m_layoutTimer.setSingleShot(true);
    connect(&m_layoutTimer,&QTimer::timeout,this,&Editor::flushPositions);
    initializeSharedLibrary();
    initializeTerrainImporter();
    initializeFullRender();
    m_strokeTimer.setSingleShot(true);
    m_strokeTimer.setInterval(65);
    connect(&m_strokeTimer, &QTimer::timeout, this, &Editor::startStrokeGeneration);
    connect(&m_strokeWatcher, &QFutureWatcherBase::finished, this, &Editor::finishStrokeGeneration);
    m_regionTimer.setInterval(50);
    connect(&m_regionTimer, &QTimer::timeout, this, &Editor::regionProgressChanged);
    connect(&m_regionWatcher, &QFutureWatcherBase::finished, this, [this] {
        m_regionTimer.stop();
        m_regionLoading = false;
        // Consume the result so the completed future cannot pin a large layer
        // after its undo entry is evicted or another project is opened.
        auto result = m_regionWatcher.future().takeResult();
        emit regionProgressChanged();
        if (result.cancelled || m_regionControl->cancelled.load()) {
            m_regionState = "cancelled";
            m_regionResultRevision = m_revision;
            m_status = "已取消区域高度调整 · 工程与撤销历史未改变";
            emit changed();
            return;
        }
        if (m_regionRevision != m_revision)
            result.error = "计算期间工程状态已变化，区域结果已丢弃，请重新执行";
        if (!result.error.isEmpty()) {
            m_regionState = "failed";
            m_regionError = result.error;
            m_regionResultRevision = m_revision;
            m_status = result.error;
            emit failure(result.error);
            emit changed();
            return;
        }
        const int count = result.changed;
        if (count) {
            try { m_world.apply(result.command, true); }
            catch (const std::exception &e) {
                m_regionState = "failed"; m_regionError = QString::fromUtf8(e.what());
                emit failure(m_regionError); emit changed(); return;
            }
            ++m_revision;
            if (!dirtyCommand(result.command)) {
                m_regionState = "failed";
                m_regionError = "创作生成失败，区域修改回滚";
                emit changed();
                return;
            }
            pushCommand(std::move(result.command));
        }
        m_status = QString("选区高度调整完成 · %1 列改变 · %2 列触及高度边界").arg(count).arg(result.clipped);
        m_regionState = "completed";
        m_regionResultRevision = m_revision;
        m_regionChanged = count;
        m_regionClipped = result.clipped;
        emit changed();
    });
    m_meshTimer.setSingleShot(true);
    m_surfaceProgressTimer.setInterval(150);
    // Only mesh counters change while the worker is running. A full change
    // notification here used to rebuild the asset shelf and scene tree every
    // 150 ms while moving large selections, delaying the worker completion.
    connect(&m_surfaceProgressTimer, &QTimer::timeout, this, &Editor::meshStatusChanged);
    m_meshTimer.setInterval(8);
    connect(&m_meshTimer, &QTimer::timeout, this, &Editor::startMesh);
    connect(&m_meshWatcher, &QFutureWatcherBase::finished, this, [this] {
        m_meshActive = false;
        m_surfaceProgressTimer.stop();
        // A discarded or superseded mesh may otherwise pin an entire generation
        // through this long-lived watcher after the editor has swapped scenes.
        const auto result = m_meshWatcher.future().takeResult();
        const bool cancelled = m_meshCancel && m_meshCancel->load();
        // Budget failures also stop sibling tile tasks. Report the error on
        // the current gesture instead of treating it as a retryable cancel.
        if (result && !result->error.isEmpty() && m_jobEpoch == m_epoch && m_jobGesture == m_gesture &&
            result->sourceRevision == m_revision && m_jobMemoryBudget == terrainMemoryBytes()) {
            m_surfaceFailure = result->error;
            m_dirty.clear();
            m_farDirty = false;
            m_farAllDirty = true;
            emit failure(m_surfaceFailure);
            emit changed();
            return;
        }
        // One worker publishes monotonically newer complete snapshots. While
        // input continues, show completed work and retain every pending dirty
        // region instead of cancelling forever. meshBusy stays true until the
        // latest snapshot converges; MCP screenshots cannot mistake it for final.
        const bool sameRevision = result && result->sourceRevision == m_revision;
        const bool activePreview =
            result && result->provisional && terrainPreviewPending() && m_jobGesture == m_gesture;
        const bool brushPreview = result && result->provisional && m_jobBrushPreview &&
                                  m_stroke && m_jobGesture == m_gesture && !terrainPreviewPending();
        const bool correctQuality = result && (terrainPreviewPending() ? activePreview :
                                               !result->provisional || brushPreview);
        const bool valid = !cancelled && result && result->error.isEmpty() && m_jobEpoch == m_epoch && m_jobMemoryBudget == terrainMemoryBytes() && correctQuality &&
                           (sameRevision || activePreview || !m_rejectStaleMeshes);
        if (valid) {
            m_scene = result;
            if (sameRevision && !terrainPreviewPending())
                m_rejectStaleMeshes = false;
            emit sceneChanged();
        }
        if (!valid) {
            // A newer command may have arrived while this worker was still
            // building. Its dirtyCommand() already recorded the affected
            // exact chunks and far regions, so retain those narrow invalidations
            // instead of promoting a stale result to a full-world rebuild.
            // Epoch changes (open/new project) have no trustworthy dirty set
            // and still require a complete rebuild.
            if (m_jobEpoch == m_epoch) {
                m_dirty.insert(m_jobDirty.begin(), m_jobDirty.end());
                m_farRegions.insert(m_farRegions.end(), m_jobFarRegions.begin(), m_jobFarRegions.end());
                m_colorPages.insert(m_jobColorPages.begin(), m_jobColorPages.end());
                m_colorColumns.insert(m_jobColorColumns.begin(), m_jobColorColumns.end());
                m_farAllDirty = m_farAllDirty || m_jobAllFar;
                m_farDirty = true;
            } else {
                m_dirty = desiredChunks();
                m_farDirty = m_farAllDirty = true;
            }
        }
        m_jobDirty.clear();
        m_jobFarRegions.clear();
        m_jobColorPages.clear();
        m_jobColorColumns.clear();
        if (!m_dirty.empty() || m_farDirty) {
            if (m_stroke || m_interactiveMesh || !m_pendingStrokes.empty()) queueEditMesh();
            else m_meshTimer.start();
        }
        else if (m_status.startsWith("正在构建") || m_status == "正在准备地形…")
            m_status = tr("就绪 · 在快捷键设置中调整视口导航");
        if ((m_streamingJob && valid && sameRevision) || m_interactiveMesh || !m_pendingStrokes.empty())
            emit meshStatusChanged();
        else if (m_stroke) emit placementChanged();
        else emit changed();
    });
    connect(&m_exportWatcher, &QFutureWatcherBase::finished, this, [this] {
        m_exportActive = false;
        const auto r = m_exportWatcher.result();
        if (r.ok)
            m_exportProgress = 100;
        m_status = r.ok ? QString("导出完成 · %1 个区块").arg(r.chunks) : r.error;
        emit changed();
        emit exportFinished(r.ok, r.ok ? m_status + "\n" + r.path : r.error);
        if (r.ok)
            emit exported(r.path);
        else if (!m_cancelExport.load())
            emit failure(r.error);
    });
    m_mcp = std::make_unique<McpServer>(this);
    connect(&m_assetWatcher, &QFutureWatcherBase::finished, this, [this] {
        m_assetsLoading = false;
        // Move all model pointers into the world. Only the intentional default
        // library cache may retain a pack after its last user releases it.
        auto result = m_assetWatcher.future().takeResult();
        if(result.mapped && result.revision!=m_revision) {
            result.library.reset();
            result.error="工程已变化，请重新载入资源";
        }
        if (!result.library) {
            emit failure(result.error);
            m_status = "资源载入失败，保留原资源";
            reportAssetProgress(m_assetProgress, "失败：" + result.error);
            emit changed();
            if (m_restoringAssets) m_meshTimer.start();
            emit resourceLoadFinished(false);
            return;
        }
        if(result.mapped) {
            m_world.generated=std::move(result.mapped->generated);
            m_world.palette=std::move(result.mapped->palette);
        }
        m_world.assets = result.library;
        m_world.resourcePaths = result.library->sources;
        m_world.resourceVersion = result.library->version;
        m_world.models = std::move(result.models);
        refreshTerrainSolo();
        restoreBrushProfile();
        if (m_rememberDefault) {
            QSettings().setValue("resources/defaultSources", m_world.resourcePaths);
        }
        if (m_world.resourcePaths == defaultResourceSources()) {
            m_defaultAssets = result.library;
            m_defaultFingerprint = m_loadingFingerprint;
        }
        reportAssetProgress(100, "资源载入完成；预览网格在后台更新");
        ++m_epoch;
        ++m_revision;
        m_recentGenerations.clear();
        if (!m_restoringAssets)
            ++m_resourceRevision;
        m_scene = std::make_shared<wb::MeshScene>();
        dirtyAll();
        m_status = QString("资源已载入 · %1 个方块 · %2")
                       .arg(result.library->catalog.size())
                       .arg(result.library->version.isEmpty() ? "资源包" : result.library->version);
        if (!m_resourceWarning.isEmpty()) {
            m_status += " · " + m_resourceWarning;
            reportAssetProgress(100, m_resourceWarning);
            m_resourceWarning.clear();
        }
        if (result.library->skippedEntries)
            m_status +=
                QString(" · 跳过 %1 个无效条目（资源菜单查看详情）").arg(result.library->skippedEntries);
        emit catalogChanged();
        emit sceneChanged();
        emit changed();
        emit resourceLoadFinished(true);
    });
    restoreBrushProfile();
    dirtyAll();
}

void Editor::setTerrainMemoryPercent(int percent) {
    percent = std::clamp(percent, 5, 80);
    if (percent == m_terrainMemoryPercent) return;
    m_recentGenerations.clear();
    m_terrainMemoryPercent = percent;
    QSettings().setValue("performance/terrainMemoryPercent", percent);
    m_surfaceFailure.clear();
    // Keep the last complete view while retrying with the new allowance.
    // An in-flight result built against another allowance is discarded.
    dirtyAll();
}

void Editor::setExactRadiusChunks(int value) {
    value = std::clamp(value, 1, 12);
    if (value == m_exactRadiusChunks)
        return;
    m_exactRadiusChunks = value;
    QSettings().setValue("performance/exactRadiusChunks", value);
    // Camera coverage changes do not invalidate terrain heights or material pages.
    m_farDirty = true;
    if (!m_meshTimer.isActive())
        m_meshTimer.start();
    emit changed();
}

void Editor::setExactPreviewEnabled(bool value) {
    if (m_exactPreviewEnabled == value)
        return;
    m_exactPreviewEnabled = value;
    // Camera coverage changes do not invalidate terrain heights or material pages.
    m_farDirty = true;
    if (!m_meshTimer.isActive())
        m_meshTimer.start();
    emit changed();
}

namespace {
// A bounded, isolated transform may retain the validated procedural prefix.
bool independentTransform(const wb::World &world, const wb::CreationState &before,
                     const wb::CreationState &after, bool bounded = true) {
    if (before.presets.size() != after.presets.size() || !world.generated ||
        (bounded && world.generated->placementPages.size() > 64))
        return false;
    size_t bakedCells = 0;
    for (const auto &asset : before.presets) {
        if (!asset.enabled)
            continue;
        const auto stamp = world.generated->stamps.value(asset.id);
        if (bounded && !stamp)
            return false;
        if (stamp) bakedCells += stamp->voxels.size();
        if (bounded && bakedCells > 32768)
            return false;
    }
    auto unchanged = after;
    unchanged.presets = before.presets;
    if (unchanged != before)
        return false;
    const wb::AssetPreset *moved = nullptr, *previous = nullptr;
    for (size_t i = 0; i < after.presets.size(); ++i) {
        const auto &a = before.presets[i], &b = after.presets[i];
        if (a == b)
            continue;
        auto restored = b;
        restored.position = a.position;
        restored.rotation = a.rotation;
        restored.scale = a.scale;
        if (moved || !b.enabled || restored != a || !std::isfinite(b.position.lengthSquared()) ||
            b.position.lengthSquared() >= 1e14f)
            return false;
        if (a.rotation != b.rotation || a.scale != b.scale) {
            const auto asset = std::find_if(after.assets.begin(), after.assets.end(),
                                           [&](const auto &v) { return v.id == b.assetId; });
            if (asset == after.assets.end() || !asset->isOpen() || asset->placement != "place")
                return false;
            if (!wb::validAssetTransform(b))
                return false;
            const auto stamp = world.generated->stamps.value(a.id);
            const auto expanded = size_t(asset->blocks.size() * std::abs(b.scale.x() * b.scale.y() * b.scale.z()));
            if (bounded && bakedCells - stamp->voxels.size() + expanded > 32768)
                return false; // Large rebuilds stay cancellable on the worker.
        }
        previous = &a;
        moved = &b;
    }
    return moved && wb::canReuseScatter(world, *previous, *moved);
}
} // namespace
bool Editor::commitCreation(wb::CreationState next, const QString &label,
                            const std::vector<wb::TerrainInstance> *terrains,const QString &createdId) {
    if (m_parameterStart) {
        QString error;
        if (!m_previewingParameter || terrains || !wb::validateCreation(next, error)) {
            emit failure(error.isEmpty() ? "请先结束当前数值拖动" : error);
            return false;
        }
        // Keep authoritative content and generation untouched until release.
        m_parameterPending = std::make_shared<const wb::CreationState>(std::move(next));
        emit placementChanged(); // Refresh the preview and stable detail controls, without generation.
        return true;
    }
    for(const auto &p:next.presets)if(p.enabled){
        auto previous=std::find_if(m_world.creation.presets.begin(),m_world.creation.presets.end(),[&](auto &v){return v.id==p.id;});
        if(previous!=m_world.creation.presets.end()&&previous->assetId==p.assetId&&previous->enabled)continue;
        auto a=std::find_if(next.assets.begin(),next.assets.end(),[&](auto &v){return v.id==p.assetId;});
        if(a!=next.assets.end()&&!a->isOpen()){
            auto checked=*a;wb::initializeParts(checked);auto result=wb::analyzeAssetCave(checked,next.caveMarkers);
            if(!result.valid){emit failure("封闭结构尚未通过检查："+result.diagnostics.join("；"));return false;}
        }
    }
    auto terrainNames = terrains ? *terrains : m_world.heights.instances;
    QString nameError;
    if (!prepareLibraryNames(next, terrainNames, false, nameError) ||
        (terrains && !wb::validateTerrain(terrainNames, nameError))) {
        emit failure(nameError);
        return false;
    }
    const bool terrainChanged = terrains && terrainNames != m_world.heights.instances;
    const bool terrainSceneChanged = terrainChanged && !wb::sameSceneTerrain(terrainNames, m_world.heights.instances);
    if (next == m_world.creation && !terrainChanged)
        return true;
    if (regionBusy() || assetBusy()) {
        emit failure("请等待当前任务完成");
        return false;
    }
    endStroke();
    wb::Command command;
    command.label = label;
    command.generatedTerrainId=createdId;
    command.creationBefore = std::make_shared<const wb::CreationState>(m_world.creation);
    command.creationAfter = std::make_shared<const wb::CreationState>(std::move(next));
    auto candidate = m_world;
    candidate.creation = *command.creationAfter;
    if (terrainChanged) {
        command.terrainBefore =
            std::make_shared<const std::vector<wb::TerrainInstance>>(candidate.heights.instances);
        command.terrainAfter = std::make_shared<const std::vector<wb::TerrainInstance>>(terrainNames);
        candidate.heights.instances = std::move(terrainNames);
        // Match World::apply on undo/redo: generation must see sculpted
        // blocks at the new transforms and no remnants at their old sites.
        if (terrainSceneChanged) {
            try { candidate.refreshTerrainCells(); }
            catch (const std::exception &e) { emit failure(QString::fromUtf8(e.what())); return false; }
        }
    }
    const auto previousGenerated = m_world.generated;
    m_creationPending = command.creationAfter;
    QString error;
    const bool metadataOnly = !terrainSceneChanged && creationMetadataOnly(m_world.creation, candidate.creation);
    const auto &before = m_world.creation;
    const auto &after = candidate.creation;
    PaintChange paintChange{candidate, {}};
    const bool reuseMaterials = !terrainSceneChanged && sameMaterials(before, after, &paintChange);
    QElapsedTimer generationTimer;
    generationTimer.start();
    const bool isolated = !terrainChanged && independentTransform(m_world, before, after);
    // Appending placements cannot invalidate existing reservations. Test the new
    // footprints against generated scatter before reusing the procedural layer.
    const bool appendOnly = !terrainChanged && m_world.generated && m_world.generated->procedural &&
        after.presets.size() > before.presets.size() && [&] {
            auto previous = after;
            previous.presets.resize(before.presets.size());
            if (previous != before) return false;
            for (size_t i = before.presets.size(); i < after.presets.size(); ++i) {
                const auto &p = after.presets[i];
                if (!p.enabled) continue;
                auto source = std::find_if(before.presets.begin(), before.presets.end(),
                    [&](const auto &v) { return v.enabled && v.assetId == p.assetId; });
                if (source == before.presets.end() || !wb::canReuseScatter(m_world, *source, p))
                    return false;
            }
            return true;
        }();
    const bool reuseScatter = isolated || appendOnly ||
                              (!terrainSceneChanged && !reuseMaterials && materialEditOnly(before, after)) ||
                              (!terrainChanged && independentTransform(m_world, before, after, false));
    CreationDelta delta;
    const bool prepared = isolated ? candidate.rebuildCreation(error, {}, true, true)
                          : metadataOnly
                              ? wb::validateCreation(candidate.creation, error)
                              : prepareCreation(candidate, error, true, reuseMaterials, reuseScatter,
                                    reuseScatter && !reuseMaterials && previousGenerated &&
                                    !previousGenerated->paint.empty() ? paintChange.area :
                                    !terrainSceneChanged && !reuseMaterials && !reuseScatter ? generationEditArea(before, after) : QRect{}, &delta,
                                    terrainSceneChanged ? nullptr : command.creationBefore.get());
    m_placementGenerationMs = generationTimer.nsecsElapsed() / 1e6;
    if (m_applyingMapping && m_mappingStop && m_mappingStop->load()) {
        m_creationPending.reset();
        emit changed();
        return false;
    }
    if (!prepared) {
        m_creationPending.reset();
        emit failure(error);
        emit changed();
        return false;
    }
    m_creationPending.reset();
    if (!publishLibraryChanges(m_world, candidate, error)) { emit failure(error); return false; }
    if (!metadataOnly && !isolated)
        rememberGeneration(m_state, previousGenerated, !terrainSceneChanged);
    m_world = std::move(candidate);
    ++m_revision;
    if (terrainSceneChanged) {
        m_rejectStaleMeshes = true;
        refreshTerrainSolo();
        dirtyAll();
    } else if (!metadataOnly)
        dirtyCreation(previousGenerated, &delta);
    pushCommand(std::move(command), false);
    m_status = label + " · Ctrl+Z 撤销";
    if (isolated)
        emit placementChanged();
    else
        emit changed();
    return true;
}

QString Editor::shortcutType(const QString &action) const {
    if (viewportInput::mouseAction(action)) return "mouse";
    if (viewportInput::flightAction(action)) return "flight";
    return "keyboard";
}
bool Editor::validShortcut(const QString &action, const QString &sequence) const {
    return !viewportInput::normalize(action, sequence).isEmpty();
}
QString Editor::mouseShortcut(int buttons, int modifiers) const {
    return viewportInput::mouseSequence(Qt::MouseButtons::fromInt(buttons), Qt::KeyboardModifiers::fromInt(modifiers));
}
QString Editor::shortcutLabel(const QString &sequence) const {
    if (!sequence.endsWith("Button")) return sequence;
    auto result = sequence;
    return result.replace("LeftButton", tr("鼠标左键")).replace("RightButton", tr("鼠标右键"))
        .replace("MiddleButton", tr("鼠标中键")).replace("BackButton", tr("鼠标后退键"))
        .replace("ForwardButton", tr("鼠标前进键"));
}

bool Editor::canShareShortcut(const QString &a, const QString &b) const {
    return sharedShortcut(a, b);
}

QString Editor::shortcut(const QString &action) const {
    auto fallback = defaultShortcut(action);
    // Defaults were never persisted. Follow UE for uncustomized bindings,
    // but never steal Ctrl+Space from a user-defined action on upgrade.
    if (action == "assetLibrary" && !QSettings().contains("shortcuts/assetLibrary")) {
        QSettings settings;
        settings.beginGroup("shortcuts");
        QStringList occupied;
        for (const auto &key : settings.childKeys())
            occupied << QKeySequence::fromString(settings.value(key).toString(),
                                                QKeySequence::PortableText).toString(QKeySequence::PortableText);
        if (occupied.contains(fallback))
            fallback = occupied.contains("Shift+Space") ? QString{} : QStringLiteral("Shift+Space");
    }
    if (!defaultBindings().contains(action)) return {};
    return viewportInput::normalize(action, QSettings().value("shortcuts/" + action, fallback).toString());
}

void Editor::setShortcut(const QString &action, const QString &sequence) {
    if (!defaultBindings().contains(action)) return;
    const auto value = viewportInput::normalize(action, sequence.trimmed());
    if (value.isEmpty() && !sequence.trimmed().isEmpty()) return;
    if (shortcut(action) == value) return;
    QSettings settings;
    for (const auto &entry : shortcutPresets()) {
        const auto row = entry.toMap();
        if (row["active"].toBool())
            settings.setValue("keymap/base", row["file"]);
    }
    settings.setValue("shortcuts/" + action, value);
    settings.setValue("keymap/custom", currentBindings());
    emit shortcutsChanged();
    emit changed();
}

QVariantMap Editor::currentBindings() const {
    QVariantMap result;
    for (const auto &action : defaultBindings().keys()) result.insert(action, shortcut(action));
    return result;
}

QVariantList Editor::shortcutPresets() const {
    QVariantList rows;
    const auto current = currentBindings();
    const auto base = QSettings().value("keymap/base", "worldbench.json").toString();
    const QDir dir(QCoreApplication::applicationDirPath()+"/keymaps");
    for (const auto &file : dir.entryInfoList({"*.json"},QDir::Files|QDir::NoSymLinks,QDir::Name)) {
        QString name, error;
        QJsonObject bindings;
        if (!loadBindings(file.absoluteFilePath(),name,bindings,error)) {
            qWarning() << file.fileName() << error;
            continue;
        }
        const QVariant row=QVariantMap{{"name",name},{"url",QUrl::fromLocalFile(file.absoluteFilePath())},
                                      {"file",file.fileName()},{"active",bindings.toVariantMap()==current},
                                      {"base",file.fileName()==base}};
        if (file.fileName()=="worldbench.json") rows.prepend(row);
        else rows.append(row);
    }
    return rows;
}
bool Editor::importShortcuts(const QUrl &url) {
    QString name, error;
    QJsonObject bindings;
    if (!loadBindings(url.toLocalFile(),name,bindings,error)) {
        emit failure(error);
        return false;
    }
    const auto values = bindings.toVariantMap();
    QSettings settings;
    const auto presets = shortcutPresets();
    bool wasCustom = true, isCustom = true;
    for (const auto &entry : presets) {
        const auto row = entry.toMap();
        if (row["active"].toBool()) wasCustom = false;
        if (row["url"].toUrl() == url) isCustom = false;
    }
    if (isCustom) {
        settings.setValue("keymap/base", "worldbench.json");
        settings.setValue("keymap/custom", values);
    } else if (wasCustom) {
        settings.setValue("keymap/custom", currentBindings());
    }
    return applyBindings(values);
}

bool Editor::hasCustomShortcuts() const {
    return QSettings().contains("keymap/custom");
}

bool Editor::selectCustomShortcuts() {
    const auto values = QSettings().value("keymap/custom").toMap();
    if (values.isEmpty()) return false;
    return applyBindings(values);
}

bool Editor::applyBindings(const QVariantMap &bindings) {
    QSettings settings;
    for (auto i=bindings.begin();i!=bindings.end();++i) settings.setValue("shortcuts/"+i.key(),i.value().toString());
    settings.sync();
    if (settings.status()!=QSettings::NoError) { emit failure("无法保存快捷键设置"); return false; }
    emit shortcutsChanged();
    emit changed();
    return true;
}
bool Editor::exportShortcuts(const QUrl &url) {
    const auto path = url.toLocalFile();
    const auto name = QFileInfo(path).completeBaseName().trimmed();
    if (!path.endsWith(".json",Qt::CaseInsensitive) || name.isEmpty() || name.size()>100) {
        emit failure("请使用有效的 JSON 文件名");
        return false;
    }
    QJsonObject values;
    for (const auto &action : defaultBindings().keys()) values[action] = shortcut(action);
    QSaveFile file(path);
    const auto bytes = QJsonDocument(QJsonObject{{"schema",1},{"name",name},{"bindings",values}}).toJson();
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes)!=bytes.size() || !file.commit()) {
        emit failure("无法保存快捷键预设：" + file.errorString());
        return false;
    }
    return true;
}
void Editor::resetShortcuts() {
    QSettings settings;
    settings.remove("shortcuts");
    settings.remove("keymap");
    settings.remove("input/invertMiddleShift");
    emit shortcutsChanged();
    emit changed();
}
void Editor::setShortcutRecording(bool recording) {
    if (m_shortcutRecording == recording) return;
    m_shortcutRecording = recording;
    if (recording) qApp->installEventFilter(this);
    else qApp->removeEventFilter(this);
    emit shortcutRecordingChanged();
}
bool Editor::eventFilter(QObject *object, QEvent *event) {
    if (m_shortcutRecording) {
        if (event->type() == QEvent::ShortcutOverride) { event->accept(); return true; }
        if (event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease) {
            auto *key = static_cast<QKeyEvent *>(event);
            if (event->type() == QEvent::KeyPress && !key->isAutoRepeat())
                for (const auto &mod : viewportInput::modifiers)
                    if (key->key() == mod.key) emit shortcutCaptured(mod.name);
            if (event->type() == QEvent::KeyPress && !key->isAutoRepeat() &&
                key->key() != Qt::Key_unknown && key->key() != Qt::Key_Shift &&
                key->key() != Qt::Key_Control && key->key() != Qt::Key_Alt &&
                key->key() != Qt::Key_Meta && key->key() != Qt::Key_AltGr) {
                emit shortcutCaptured(QKeySequence(key->keyCombination()).toString(QKeySequence::PortableText));
            }
            event->accept(); return true;
        }
    }
    return QObject::eventFilter(object, event);
}
Editor::~Editor() {
    if (m_mappingStop) m_mappingStop->store(true);
    if (m_mappingListStop) m_mappingListStop->store(true);
    if(m_mapCancel)m_mapCancel->store(true);
    if(m_generationStop)m_generationStop->store(true);
    if(m_fieldStop)m_fieldStop->store(true);
    if(m_reliefStop)m_reliefStop->store(true);
    m_strokeTimer.stop();
    if (m_strokeCancel) m_strokeCancel->store(true);
    m_strokeWatcher.waitForFinished();
    flushPositions();
    cancelFullRender();
    m_fullRenderWatcher.waitForFinished();
    if (m_shortcutRecording) qApp->removeEventFilter(this);
    if (m_meshCancel)
        m_meshCancel->store(true);
    if (m_regionControl)
        m_regionControl->cancelled = true;
    m_regionWatcher.waitForFinished();
    m_heightmapWatcher.waitForFinished();
    m_cancelExport = true;
    m_assetWatcher.waitForFinished();
    m_meshWatcher.waitForFinished();
    m_exportWatcher.waitForFinished();
}
bool Editor::acceptsProjectDrop(const QList<QUrl> &urls) const {
    return urls.size() == 1 && urls.front().isLocalFile() && QFileInfo(urls.front().toLocalFile()).isFile() &&
           QFileInfo(urls.front().toLocalFile()).suffix().compare("wbench", Qt::CaseInsensitive) == 0;
}
bool Editor::adjustSelectedHeight(int offset) {
    QString error;
    const bool ok = startHeightRegion(m_selection, offset, error);
    if (!ok && !error.isEmpty())
        emit failure(error);
    return ok;
}
bool Editor::startHeightRegion(const QRect &area, int offset, QString &error) {
    if (commandBusy() || exportBusy()) {
        error = "当前操作尚未结束";
        return false;
    }
    if (!wb::validateTerrainHeightRegion(m_world.heights, area, offset, error))
        return false;
    auto snapshot = m_world.heights;
    m_regionLoading = true;
    m_regionRevision = m_revision;
    m_regionResultRevision = m_revision;
    m_regionId = QUuid::createUuid().toString(QUuid::Id128);
    m_regionState = "running";
    m_regionError.clear();
    m_regionChanged = m_regionClipped = 0;
    m_regionControl = std::make_shared<RegionControl>();
    m_status = "正在分块计算选区高度 · 可继续观察场景或取消";
    m_regionTimer.start();
    m_regionWatcher.setFuture(
        QtConcurrent::run([snapshot = std::move(snapshot), area, offset, control = m_regionControl]() {
            return wb::prepareTerrainHeightRegion(snapshot, area, offset, [control](int done, int total) {
                control->total = total;
                control->done = done;
                return !control->cancelled.load();
            });
        }));
    emit regionProgressChanged();
    emit changed();
    return true;
}
int Editor::regionProgress() const {
    if (!m_regionControl)
        return 0;
    return int(std::min<int64_t>(m_regionLoading ? 99 : 100, int64_t(m_regionControl->done.load()) * 100 /
                                                                 std::max(1, m_regionControl->total.load())));
}
QString Editor::regionStatus() const {
    if (!m_regionControl)
        return {};
    if (m_regionControl->cancelled.load())
        return "正在取消区域操作…";
    return QString("分块计算 %1% · %2 / %3 项")
        .arg(regionProgress())
        .arg(m_regionControl->done.load())
        .arg(m_regionControl->total.load());
}
void Editor::cancelRegion() {
    if (m_regionLoading && m_regionControl) {
        m_regionControl->cancelled = true;
        m_regionState = "cancelling";
        emit regionProgressChanged();
    }
}
QJsonObject Editor::regionJobInfo() const {
    return {{"job_id", m_regionId},
            {"state", m_regionState},
            {"progress", regionProgress()},
            {"source_revision", double(m_regionRevision)},
            {"result_revision", double(m_regionResultRevision)},
            {"revision", double(m_revision)},
            {"changed_columns", m_regionChanged},
            {"clipped_columns", m_regionClipped},
            {"error", m_regionError}};
}
void Editor::setTool(int v) {
    if (v == 2 || v == 3) return; // Retired volume brushes; retain old project data.
    endStroke();
    saveBrushProfile();
    if (v>=0 && (m_placementAsset=="@water" || m_placementAsset=="@road")) m_placementAsset.clear();
    m_tool = m_inspectionOnly ? -1 : std::clamp(v, -1, 8);
    restoreBrushProfile();
    emit changed();
}
void Editor::setRadius(int v) {
    m_radius = std::clamp(v, 1, 16);
    saveBrushProfile();
    emit changed();
}
void Editor::setStrength(int v) {
    m_strength = std::clamp(v, 1, 4);
    saveBrushProfile();
    emit changed();
}
void Editor::setMaterial(int v) {
    m_material = std::clamp(v, 0, int(m_world.palette.size()) - 1);
    saveBrushProfile();
    emit changed();
}
QString Editor::projectName() const {
    return m_path.isEmpty() ? "未命名工程" : activeSceneName() + (projectReadOnly() ? "（只读）" : "");
}
QString Editor::sceneStats() const {
    return QString("%1 × %2 方块 · 精确 %3 区块 / %5 远景块 · %4 万三角形")
        .arg(m_world.width)
        .arg(m_world.depth)
        .arg(m_scene->chunks.size())
        .arg(m_scene->vertices / 30000.0, 0, 'f', 1)
        .arg(m_scene->farTiles.size());
}
void Editor::beginStroke() {
    if (!m_stroke && !paintBlocked()) {
        try { m_stroke = std::make_unique<wb::TerrainStroke>(m_world, m_world.heights.activeTarget); }
        catch (const std::exception &e) { emit failure(QString::fromUtf8(e.what())); return; }
        m_strokeChanged = false;
        m_strokeSamples = 0;
    }
}
void Editor::stamp(const wb::Hit &hit, bool reverse) {
    if (!hit.valid || m_tool < 0 || m_tool > 5 || paintBlocked())
        return;
    // Height brushes edit authoritative columns at any distance. Residency
    // follows camera navigation, never the brush: keep the far surface stable.
    beginStroke();
    if (!m_stroke) return;
    auto options = m_brushOptions;
    options.isolatedTarget = m_terrainSolo;
    options.selectionEnabled = m_selectionOnly && m_selection.isValid();
    options.selectionMinX = m_selection.left();
    options.selectionMaxX = m_selection.right();
    options.selectionMinZ = m_selection.top();
    options.selectionMaxZ = m_selection.bottom();
    try {
        if (!m_stroke->stamp(hit, m_tool, m_radius, m_strength, wb::Block(m_material), reverse, options)) return;
    } catch (const std::exception &e) { endStroke(); emit failure(QString::fromUtf8(e.what())); return; }
    refreshTerrainSolo();
    if (m_strokeCancel) m_strokeCancel->store(true);
    const bool notify = !m_strokeChanged || !meshBusy();
    m_strokeChanged = true;
    ++m_strokeSamples;
    m_farDirty = true;
    // Queue every stamp, but never rebuild the whole path for each new sample.
    // The complete projected area is still used at commit, undo and redo.
    const QRect brush(hit.x - m_radius - 2, hit.z - m_radius - 2, m_radius * 2 + 5, m_radius * 2 + 5);
    const QRect projected = m_stroke->lastStampArea();
    if (projected.isValid())
        invalidateTerrainBounds(projected);
    if (!projected.isValid() || !projected.adjusted(-1, -1, 1, 1).contains(brush))
        m_farRegions.push_back(brush);
    ++m_revision;
    if (m_tool==0 || m_tool==1 || m_tool==5) {
        m_recentStamps[m_stampCursor++ % m_recentStamps.size()] = {m_revision,hit.x,hit.z,m_radius};
        emit brushPreviewChanged();
    }
    const int n = m_world.chunksX();
    for (int z = wb::floorDiv(hit.z - m_radius - 2 - m_world.originZ, 16);
         z <= wb::floorDiv(hit.z + m_radius + 2 - m_world.originZ, 16); ++z)
        for (int x = wb::floorDiv(hit.x - m_radius - 2 - m_world.originX, 16);
             x <= wb::floorDiv(hit.x + m_radius + 2 - m_world.originX, 16); ++x)
            if (x >= 0 && z >= 0 && x < n && z < m_world.chunksZ())
                m_dirty.insert(z * n + x);
    queueEditMesh();
    // Only the busy/modified indicators change during a stroke. Publishing
    // every stamp to the asset library and inspector stalls pointer input.
    if (notify) emit placementChanged();
}
void Editor::endStroke(bool interactive) {
    if (!m_stroke || m_finishingStroke)
        return;
    m_finishingStroke = true;
    emit strokeFinishing();
    // A stroke crossing a channel while other edits are pending has to
    // leave its latest bed height available to the next brush sample.
    auto c = m_stroke->finish("雕刻笔划", !m_pendingStrokes.empty());
    m_stroke.reset();
    // A pending preview is ineligible after release, even if another
    // gesture starts before this snapshot completes. Final jobs only have
    // to replace provisional tiles and the last dirty area.
    if (!terrainPreviewPending() && ((m_meshActive && m_jobBrushPreview) ||
                                     (m_scene && m_scene->provisional))) {
        ++m_gesture;
        m_farDirty = true;
        queueEditMesh();
    }
    m_finishingStroke = false;
    m_strokeChanged = false;
    const bool edited = !c.cells.empty() || !c.heights.empty() || c.editsAfter || c.creationAfter;
    if (!m_pendingStrokes.empty() ||
        (interactive && edited && !c.creationAfter && wb::creationAffectedByTerrain(m_world, c))) {
        const bool refreshInspector = m_pendingStrokes.empty() || c.creationAfter;
        if (edited) m_pendingStrokes.push_back(std::move(c));
        m_strokeTimer.start();
        m_status = "正在后台更新创作内容 · 可继续绘制";
        // assetBusy changes only at the ends of a burst. A height-only
        // stroke has no new scene nodes or library entries to enumerate.
        if (refreshInspector) emit changed();
        else emit placementChanged();
        return;
    }
    if (edited &&
        (!m_world.creation.volumes.empty() || !m_world.creation.presets.empty() ||
         !m_world.creation.waterNodes.empty() || !m_world.creation.roadNodes.empty() ||
         wb::hasGraphTerrain(m_world.heights.instances,m_world.seaLevel)) &&
        !dirtyCommand(c))
        return;
    pushCommand(std::move(c));
}
namespace {
// A removed tree renumbers later owners. Terrain mesh invalidation only needs
// cell values and whether a key belongs to any object, never the owner index.
bool sameGeneratedPage(const wb::GeneratedCreation &before, const wb::GeneratedCreation &after, int id) {
    auto equal = [](const auto *a, const auto *b) {
        return a == b || (a && b && *a == *b);
    };
    const auto *cells = before.cells.page(id);
    if (!equal(cells, after.cells.page(id)) ||
        !equal(before.caveAir.page(id), after.caveAir.page(id))) return false;
    const auto *a = before.objectCells.page(id), *b = after.objectCells.page(id);
    if (a == b) return true;
    if (!a || !b || a->size() != b->size()) return false;
    // Both key sets are subsets of the generated cell page.
    if (cells && a->size() == cells->size()) return true;
    return std::all_of(a->begin(), a->end(), [b](const auto &v){return b->contains(v.first);});
}
std::vector<int> changedPaintPages(const wb::GeneratedCreation::PaintTiles &before,
                                   const wb::GeneratedCreation::PaintTiles &after,
                                   const std::atomic_bool *stop = nullptr) {
    std::vector<int> pages;
    for (const auto &[key, tile] : after) {
        if (stop && stop->load()) return {};
        const auto it = before.find(key);
        if (it != before.end() && (tile == it->second ||
            (tile->biomes == it->second->biomes && tile->heads == it->second->heads &&
             tile->layers == it->second->layers && tile->baseColors == it->second->baseColors))) continue;
        pages.push_back(key);
    }
    for (const auto &[key, tile] : before)
        if (!after.contains(key)) pages.push_back(key);
    return pages;
}
} // namespace
// Compare immutable sparse layers and dense paint on the generation worker.
void Editor::compareGeneration(const std::shared_ptr<const wb::GeneratedCreation> &before,
                               const wb::World &world, CreationDelta &delta, const std::atomic_bool &stop) {
    const auto &after = world.generated;
    if (!before || !after || (before->procedural && before->procedural == after->procedural)) return;
    delta.paintPages = changedPaintPages(before->paint, after->paint, &stop);
    if (stop.load()) return;
    if (before->geometryIdentity == after->geometryIdentity) {
        delta.ready = true;
        return;
    }
    for (const auto &[id, page] : before->cells.pages()) {
        if (stop.load()) return;
        if (sameGeneratedPage(*before, *after, id)) delta.equalPages.insert(id);
    }
    auto diff = [&](const auto &left, const auto &right) {
        size_t count = 0;
        for (const auto &[index, height] : left) {
            if ((++count & 4095) == 0 && stop.load()) return;
            const auto other = right.find(index);
            if (other != right.end() && other->second == height) continue;
            const int x = index % world.width, z = index / world.width;
            delta.heightPages.insert((z / 16) * world.chunksX() + x / 16);
        }
    };
    diff(before->heights, after->heights);
    diff(after->heights, before->heights);
    delta.ready = !stop.load();
}
// Keep at most one outstanding snapshot. New samples cancel it cooperatively;
// the next job covers every uncommitted stroke, including cancelled work.
void Editor::startStrokeGeneration() {
    if (m_pendingStrokes.empty() || m_stroke || m_terrainStart || m_creationStart || m_instanceGroupMove ||
        m_instanceParameterEdit || m_strokeCancel) return;
    QRect area;
    for (const auto &command : m_pendingStrokes) {
        const auto next = !command.terrainAfter && command.creationBefore && command.creationAfter &&
                          (command.creationBefore->roadNodes != command.creationAfter->roadNodes ||
                           command.creationBefore->waterNodes != command.creationAfter->waterNodes)
            ? generationEditArea(*command.creationBefore, *command.creationAfter)
            : wb::terrainChangeArea(m_world, command);
        if (!next.isValid()) { area = {}; break; }
        area |= next;
    }
    auto snapshot = std::make_shared<wb::World>(m_world);
    snapshot->bedPreview.clear(); // Rebuild channels from committed bed edits only.
    auto stop = m_strokeCancel = std::make_shared<std::atomic_bool>(false);
    // A single rigid structure edit may retain the scatter and material prefix.
    // Check the reservation witness on the worker, never in the input handler.
    const auto prior = m_pendingTransforms && m_pendingStrokes.size() == 1 &&
                       !m_pendingStrokes.front().terrainAfter ? m_pendingStrokes.front().creationBefore : nullptr;
    const auto previousLayers = m_pendingTransforms==m_pendingStrokes.size() &&
        std::all_of(m_pendingStrokes.begin(),m_pendingStrokes.end(),[](const auto &c) {
            return !c.terrainAfter && c.creationBefore && c.creationAfter;
        }) ? m_pendingStrokes.front().creationBefore : nullptr;
    m_strokeWatcher.setFuture(QtConcurrent::run([snapshot, area, prior, previousLayers, stop, revision = m_revision] {
        StrokeResult result{snapshot, {}, revision, snapshot->palette.size(), {}};
        try {
            const auto before = snapshot->generated;
            const bool reuse = prior && prior->presets != snapshot->creation.presets &&
                               independentTransform(*snapshot, *prior, snapshot->creation, false);
            if (reuse && !wb::validateCreation(snapshot->creation, result.error)) return result;
            if (!snapshot->rebuildCreation(result.error, [stop](int, const QString &) {
                    return !stop->load();
                }, reuse, reuse, area, previousLayers.get())) {
                if (result.error.isEmpty()) result.error = "无法更新地形关联的创作内容";
                return result;
            }
            compareGeneration(before, *snapshot, result.delta, *stop);
        } catch (const std::exception &e) {
            result.error = QString::fromUtf8(e.what());
        }
        return result;
    }));
}
void Editor::finishStrokeGeneration() {
    auto result = m_strokeWatcher.future().takeResult();
    // Tool changes may intern a new material without incrementing the revision.
    const bool stale = m_strokeCancel->load() || result.revision != m_revision || m_stroke || m_terrainStart || m_creationStart || m_instanceGroupMove ||
                       m_instanceParameterEdit || m_world.palette.size() != result.basePaletteSize;
    m_strokeCancel.reset();
    if (stale) {
        QThreadPool::globalInstance()->start([discard = std::move(result)] {});
        if (!m_pendingStrokes.empty() && !m_stroke && !m_terrainStart && !m_creationStart &&
            !m_instanceGroupMove && !m_instanceParameterEdit && !m_strokeTimer.isActive()) m_strokeTimer.start();
        return;
    }
    auto commands = std::exchange(m_pendingStrokes, {});
    const auto transformCount = std::exchange(m_pendingTransforms, 0);
    m_world.bedPreview.clear();
    if (!result.error.isEmpty()) {
        m_pendingTransformRedo.clear();
        for (auto it = commands.rbegin(); it != commands.rend(); ++it)
            m_world.apply(*it, false);
        ++m_revision;
        refreshTerrainSolo();
        m_rejectStaleMeshes = true;
        dirtyAll();
        emit changed();
        emit failure(result.error + QString("；已回滚等待生成的 %1 笔，之前的操作仍保留").arg(commands.size()));
        return;
    }
    const auto previous = m_world.generated;
    rememberGeneration(m_state, previous, false);
    // Only generated data and palette entries are written by rebuildCreation.
    // Preserve live tool selection, camera, and the authoritative brush edits.
    m_world.generated = std::move(result.world->generated);
    m_world.palette = std::move(result.world->palette);
    m_world.models = std::move(result.world->models);
    // Pose changes are versioned at release. A matching derived result belongs
    // to that same edit. Strokes retain the separate generation revision.
    if (transformCount != commands.size()) ++m_revision;
    // The previous mesh still references the old generated layer. Its result
    // is ineligible after this commit; the watcher restores its dirty regions.
    if (m_meshActive && m_meshCancel) {
        ++m_gesture; // Also reject errors from an obsolete same-revision preview.
        m_meshCancel->store(true);
    }
    dirtyCreation(previous, &result.delta);
    for (auto &command : commands) appendCommand(std::move(command));
    trimHistory();
    if (transformCount == commands.size()) publishTransformRedo();
    else m_pendingTransformRedo.clear();
    emit changed();
}
void Editor::pushCommand(wb::Command c, bool notify) {
    const auto before = m_state;
    appendCommand(std::move(c));
    if (before != m_state) trimHistory();
    if (notify) emit changed();
}
void Editor::appendCommand(wb::Command c) {
    if (!c.cells.empty() || !c.heights.empty() || c.editsAfter || c.terrainAfter || c.layersAfter || c.themeAfter ||
        c.environmentAfter || c.seaAfter || c.deltaAfter || c.creationAfter) {
        m_history.erase(m_history.begin() + m_cursor, m_history.end());
        const auto next = m_nextState++;
        m_history.push_back({std::move(c), m_state, next});
        m_state = next;
        m_cursor = int(m_history.size());
        m_status = "笔划已应用 · Ctrl+Z 撤销";
    }
}
void Editor::trimHistory() {
    // Bound history by both stroke count and delta payload size.
    auto retainedCount = [&] {
        size_t b = 0, keep = 0;
        uint64_t rasterBytes = 0;
        const auto totalLimit = wb::terrainHistoryBudget(terrainMemoryBytes());
        std::set<const wb::HeightmapData *> images;
        std::set<const void *> layerMaps, structureData, snapshots;
        const auto bytes = [](const auto &v) { return v.capacity() * sizeof(v.front()); };
        for (const auto &a : m_world.creation.assets)
            structureData.insert(a.blocks.identity());
        // Only charge history for retained data beyond the live world.
        for (const auto &layer : m_world.heights.layers)
            layer.deltas->uniqueBytes(layerMaps);
        for (const auto &instance : m_world.heights.instances)
            for (const auto &image : instance.rasters())
                if (image)
                    images.insert(image.get());
        // Walk newest first once. Adjacent moves share immutable snapshots,
        // so charge each pose and source payload once across the retained tail.
        for (auto it = m_history.rbegin(); it != m_history.rend() && keep < 64; ++it) {
            const auto &e = *it;
            b += e.retainedBytes;
            for (const auto &edits : {e.command.editsBefore, e.command.editsAfter})
                if (edits && snapshots.insert(edits.get()).second)
                    b += edits->heights.uniqueBytes(layerMaps) + edits->cells.size() * 48;
            for (const auto &state : {e.command.creationBefore, e.command.creationAfter})
                if (state && snapshots.insert(state.get()).second) {
                    b += sizeof(*state) + bytes(state->graphs) + bytes(state->volumes) + bytes(state->presets) +
                         bytes(state->assets) + bytes(state->pcgAssets) + bytes(state->caveMarkers) +
                         bytes(state->mappings) + bytes(state->roadNodes) + bytes(state->roadEdges) + bytes(state->riverProfiles) +
                         bytes(state->waterNodes) + bytes(state->waterEdges);
                    for (const auto &graph : state->graphs) b += bytes(graph.nodes) + bytes(graph.connections);
                    for (const auto &volume : state->volumes) b += bytes(volume.polygon);
                    for (const auto &asset : state->pcgAssets) b += bytes(asset.volume.polygon);
                    for (const auto &n : state->roadNodes) b += bytes(n.settings.assets) + bytes(n.common.assets);
                    for (const auto &profile : state->riverProfiles) b += bytes(profile.depths);
                    if (!state->bedEdits.isEmpty() && layerMaps.insert(&state->bedEdits.cbegin().value()).second)
                        b += state->bedEdits.size() * (sizeof(wb::BedEdit) + 64);
                    for (const auto &a : state->assets) {
                        b += bytes(a.parts);
                        for (const auto &part : a.parts) b += bytes(part.shapeVertices) + bytes(part.modifiers);
                        if (structureData.insert(a.blocks.identity()).second)
                            b += a.blocks.size() * 80;
                    }
                }
            for (const auto &theme : {e.command.themeBefore, e.command.themeAfter})
                if (theme)
                    b += theme->bands.size() * 256;
            b += e.command.cells.size() * sizeof(wb::CellChange) +
                 e.command.heights.size() * sizeof(wb::HeightChange);
            for (const auto &map : {e.command.deltaBefore, e.command.deltaAfter})
                if (map)
                    b += map->uniqueBytes(layerMaps);
            for (const auto &list : {e.command.layersBefore, e.command.layersAfter})
                if (list)
                    for (const auto &l : *list)
                        b += l.deltas->uniqueBytes(layerMaps);
            for (const auto &list : {e.command.terrainBefore, e.command.terrainAfter})
                if (list && snapshots.insert(list.get()).second) {
                    b += bytes(*list);
                    for (const auto &instance : *list)
                        for (const auto &image : instance.rasters())
                            if (image && images.insert(image.get()).second)
                                rasterBytes += bytes(image->values) + bytes(image->bounds);
                }
            // Keep the newest command even if it alone exceeds the soft limit.
            if (keep && (b > (32ull << 20) || b + rasterBytes > totalLimit)) break;
            ++keep;
        }
        return keep;
    };
    const auto keep = retainedCount();
    m_history.erase(m_history.begin(), m_history.end() - keep);
    m_cursor = int(m_history.size());
}
bool Editor::canUndoPendingTransform() const {
    // Never undo across an open brush stroke or an unpublished mixed batch.
    return m_pendingTransforms && m_pendingTransforms == m_pendingStrokes.size() &&
           !paintBlocked() && !exportBusy() && !generatingTerrain() && !m_stroke &&
           !m_terrainStart && !m_creationStart && !m_instanceGroupMove && !m_parameterStart &&
           !m_environmentStart && !m_seaStart && m_dragInstances.empty() &&
           !(m_structureEditor && m_structureEditor->gestureActive());
}
void Editor::publishTransformRedo() {
    if (m_pendingTransformRedo.empty()) return;
    // Append the undone suffix only once the retained prefix has been
    // published. Reuse the normal history accounting and restore its cursor.
    const auto state = m_state;
    const auto status = m_status;
    for (auto it = m_pendingTransformRedo.rbegin(); it != m_pendingTransformRedo.rend(); ++it)
        appendCommand(std::move(*it));
    trimHistory();
    m_cursor = std::max(0, m_cursor - int(m_pendingTransformRedo.size()));
    m_state = state;
    m_status = status;
    if (m_cursor < int(m_history.size()) && m_history[m_cursor].before != state) {
        // The history byte budget dropped a prerequisite. Never expose a
        // later redo that assumes that prerequisite was already applied.
        m_history.erase(m_history.begin() + m_cursor, m_history.end());
    }
    m_pendingTransformRedo.clear();
}
void Editor::undo() {
    if (m_instanceGroupMove) { endInstanceGroupMove(true); return; }
    if (canUndoPendingTransform()) {
        const auto &move = m_pendingStrokes.back();
        m_world.apply(move, false);
        m_strokeTimer.stop();
        if (m_strokeCancel) m_strokeCancel->store(true);
        if (m_meshCancel) m_meshCancel->store(true);
        ++m_gesture;
        ++m_revision;
        m_rejectStaleMeshes = true;
        if (move.terrainAfter) {
            refreshTerrainSolo();
            QRectF bounds;
            for (size_t i = 0; i < move.terrainAfter->size(); ++i) {
                const auto &a = (*move.terrainBefore)[i], &b = (*move.terrainAfter)[i];
                if (a == b) continue;
                bounds |= a.bounds();
                bounds |= b.bounds();
            }
            if (bounds.isValid()) invalidateTerrainBounds(bounds);
        }
        m_pendingTransformRedo.push_back(std::move(m_pendingStrokes.back()));
        m_pendingStrokes.pop_back();
        --m_pendingTransforms;
        if (m_pendingStrokes.empty()) publishTransformRedo();
        else m_strokeTimer.start();
        m_farDirty = true;
        queueEditMesh();
        emit changed();
        return;
    }
    if (assetBusy())
        return;
    endCreationParameterEdit();
    endCreationTransform();
    endEnvironmentEdit();
    endTerrainEdit();
    endStroke();
    if (assetBusy()) return;
    if (!canUndo())
        return;
    auto &e = m_history[m_cursor - 1];
    if (e.swapWorld || e.swapLayout) { --m_cursor; swapMapState(e,false); return; }
    if (!e.draftId.isEmpty()) {
        if (!applyTerrainDraft(e,false)) return;
        --m_cursor;
        emit layoutRestored();
        emit placementChanged();
        return;
    }
    --m_cursor;
    if (!e.layoutKey.isEmpty()) {
        storePositions(e.layoutKey,e.oldPositions);
        emit layoutRestored();
        emit placementChanged();
        return;
    }
    m_world.apply(e.command, false);
    m_state = e.before;
    ++m_revision;
    if (!dirtyCommand(e.command, false, true, e.after)) {
        ++m_cursor;
        m_state = e.after;
        return;
    }
    m_status = "已撤销一个笔划";
    emit changed();
}
void Editor::redo() {
    if (m_instanceGroupMove) { endInstanceGroupMove(true); return; }
    if (assetBusy())
        return;
    endCreationParameterEdit();
    endCreationTransform();
    endEnvironmentEdit();
    endTerrainEdit();
    endStroke();
    if (assetBusy()) return;
    if (!canRedo())
        return;
    auto &e = m_history[m_cursor];
    if (e.swapWorld || e.swapLayout) { ++m_cursor; swapMapState(e,true); return; }
    if (!e.draftId.isEmpty()) {
        if (!applyTerrainDraft(e,true)) return;
        ++m_cursor;
        emit layoutRestored();
        emit placementChanged();
        return;
    }
    ++m_cursor;
    if (!e.layoutKey.isEmpty()) {
        storePositions(e.layoutKey,e.newPositions);
        emit layoutRestored();
        emit placementChanged();
        return;
    }
    m_world.apply(e.command, true);
    m_state = e.after;
    ++m_revision;
    if (!dirtyCommand(e.command, true, true, e.before)) {
        --m_cursor;
        m_state = e.before;
        return;
    }
    m_status = "已重做一个笔划";
    emit changed();
}
void Editor::resetHistory() {
    // A new scene cannot reuse the previous document's in-flight previews,
    // even if the two scenes share graph IDs and use the same asset library.
    if (m_fieldStop) m_fieldStop->store(true);
    if (m_reliefStop) m_reliefStop->store(true);
    if (!m_inspectionOnly) wb::tryClearTerrainCache();
    m_layoutTimer.stop();
    flushPositions();
    m_positions.clear();
    m_dragInstances = {};
    m_instanceGroupMove.reset();
    m_groupMoveSecondary.clear();
    m_groupMovePrimary.clear();
    m_groupMoveIds.clear();
    m_recentStamps = {};
    m_pendingTransformRedo.clear();
    m_interactiveMesh = false;
    m_farRegions.clear();
    m_colorPages.clear();
    m_colorColumns.clear();
    m_instances = {};
    if (m_structureEditor) m_structureEditor->clearPartClipboard();
    m_ownedLibraryIds.clear();
    m_savedTerrainDrafts.clear();
    m_caveCache.reset();
    m_caveAsset = {};
    m_caveMarkers.clear();
    m_parameterStart.reset();
    m_instanceParameterEdit = false;
    m_parameterPending.reset();
    m_creationStart.reset();
    // A same-path reopen is also a different document generation.
    ++m_captureTicket;
    m_sceneCoverVersions.clear();
    m_pendingCoverCopies.clear();
    m_thumbnailCache.clear();
    ++m_thumbnailGeneration;
    m_pendingThumbnails.clear();
    m_regionControl.reset();
    m_regionId.clear();
    m_regionState = "idle";
    m_regionError.clear();
    m_regionChanged = m_regionClipped = 0;
    m_regionRevision = m_regionResultRevision = 0;
    m_secondaryNodes.clear();
    m_selectedNode = m_world.heights.activeTarget;
    m_terrainSolo = false;
    m_soloWorld.reset();
    m_terrainStart.reset();
    m_environmentStart.reset();
    m_seaStart.reset();
    m_stroke.reset();
    m_strokeChanged = false;
    m_recentGenerations.clear();
    m_history.clear();
    m_cursor = 0;
    m_state = m_nextState++;
    m_savedState = m_state;
    ++m_epoch;
    ++m_revision;
    m_resourceRevision = m_savedResourceRevision = 0;
    // Viewports keep the inspector QObject bound throughout the editor session.
    // Drop only its document data so closing a large asset does not retain its
    // rasters, geometry or resource pack across project changes.
    if (auto *inspector = m_assetInspector.get(); inspector && !inspector->m_inspectionId.isEmpty()) {
        wb::WorldOptions options;
        options.width = options.depth = 32;
        options.flat = true;
        options.seaLevel = -64;
        auto empty = wb::World::create(options);
        empty.environment = inspector->m_world.environment;
        inspector->m_world = std::move(empty);
        inspector->m_inspectionId.clear();
        inspector->m_scene = std::make_shared<wb::MeshScene>();
        inspector->resetHistory();
        inspector->dirtyAll();
        emit inspector->sceneChanged();
        emit inspector->worldReset();
    }
    emit mapLayoutChanged();
}
void Editor::newWorld() {
    createWorld(128, 2026, 24, 12, 12, true);
}
bool Editor::createWorld(int width, int seed, int baseHeight, int variation, int seaLevel, bool flat,
                         int depth) {
    if(m_structureEditor&&m_structureEditor->anyModified()){emit failure("请先保存或放弃建筑草稿，再新建工程");return false;}
    if (exportBusy() || assetBusy())
        return false;
    wb::World next;
    try {
        next = wb::World::create(wb::WorldOptions{width, seed, seaLevel, baseHeight, variation, flat, depth});
    } catch (const std::exception &e) {
        emit failure(QString::fromUtf8(e.what()));
        return false;
    }
    cancelFullRender();
    endStroke();
    { QString libraryError; if (!publishLibraryChanges(m_world, next, libraryError, true)) emit failure("工程已读取，但共享资产库迁移失败：" + libraryError); }
    m_loadedLibraryVersions.clear();
    m_world = std::move(next);
    m_previewX = m_world.originX + m_world.width / 2;
    m_previewZ = m_world.originZ + m_world.depth / 2;
    m_selection = {};
    m_selectionOnly = false;
    m_material = wb::Stone;
    m_path.clear();
    adoptProjectLibrary({});
    m_sceneBook={};
    emit projectScenesChanged();
    m_projectSession.reset();
    resetHistory();
    m_scene = std::make_shared<wb::MeshScene>();
    dirtyAll();
    m_status =
        QString("新建 %1 × %2 %3地形").arg(m_world.width).arg(m_world.depth).arg(flat ? "平坦" : "丘陵");
    emit catalogChanged();
    emit sceneChanged();
    emit worldReset();
    emit changed();
    if (!defaultResourceSources().isEmpty())
        loadResources(defaultResourceSources(), true);
    return true;
}
bool Editor::save(const QUrl &url) {
    if (assetBusy())
        return false;
    endCreationParameterEdit();
    endCreationTransform();
    endEnvironmentEdit();
    endTerrainEdit();
    endStroke();
    if (assetBusy()) return false;
    QString path = url.isEmpty() ? m_path : url.toLocalFile();
    if (path.isEmpty())
        return false;
    if (!path.endsWith(".wbench", Qt::CaseInsensitive))
        path += ".wbench";
    path = wb::ProjectSession::canonicalPath(path);
    QString error;
    const bool sameFile = !m_path.isEmpty() && wb::ProjectSession::samePath(path, m_path);
    if (!sameFile && !protectProjectSave(path,error)) {emit failure(error);return false;}
    if (sameFile && !m_projectSession) {
        emit failure("此工程以只读方式打开，不能覆盖原文件；请使用另存为保存到新路径");
        return false;
    }
    std::unique_ptr<wb::ProjectSession> nextSession;
    auto *session = sameFile ? m_projectSession.get() : nullptr;
    if (!session) {
        nextSession = std::make_unique<wb::ProjectSession>(path);
        if (!nextSession->acquire(error)) {
            emit failure(error);
            return false;
        }
        session = nextSession.get();
    }
    if (!session->unchanged(error)) {
        emit failure(error);
        return false;
    }
    if (auto *viewport = qobject_cast<Viewport *>(m_cameraController.data()))
        m_world.savedCamera = viewport->cameraState();
    if (!flushTerrainDrafts()) return false;
    std::unique_ptr<QLockFile> sceneLease;
    if (sameFile && !m_sceneBook.root.isEmpty()) {
        sceneLease=std::make_unique<QLockFile>(QDir(m_sceneBook.root).filePath(".worldbench-scenes.lock"));
        if (!m_sceneBook.lock(*sceneLease,error)) {emit failure(error);return false;}
    }
    auto portableWorld = m_world;
    std::erase_if(portableWorld.heights.instances, [&](const auto &t) { return t.libraryOnly && m_sharedCatalog["entries"].toObject().contains(t.id); });
    QJsonObject pendingIndex;
    if (sceneLease && (!prepareActiveScene(portableWorld,pendingIndex,error) || !m_sceneBook.backup(error))) {
        emit failure(error);
        return false;
    }
    if (!wb::saveProject(path, portableWorld, error, [session](QString &message) { return session->unchanged(message); })) {
        emit failure(error);
        return false;
    }
    const bool stamped = session->refresh(error);
    if (nextSession)
        m_projectSession = std::move(nextSession);
    m_path = path;
    if (sceneLease && (m_sceneBook.legacy() || pendingIndex!=m_sceneBook.index)) {
        if (!m_sceneBook.publish(pendingIndex,error)) {
            emit failure("场景已写入，项目清单尚未更新。请保留工程并重试。"+error);
            return false;
        }
        emit projectScenesChanged();
    }
    if (!sameFile && !m_sceneBook.root.isEmpty()) {
        m_sceneBook={};
        adoptProjectLibrary({});
        emit projectScenesChanged();
    }
    rememberProject(projectEntry());
    m_savedState = m_state;
    m_savedResourceRevision = m_resourceRevision;
    m_status = "已保存：" + path;
    captureProjectThumbnail(path);
    if (!stamped)
        emit failure("工程已保存，但无法重新确认磁盘内容；再次保存前请重新打开或另存副本。" + error);
    emit changed();
    return true;
}
struct Editor::ProjectRead {
    wb::World next;
    QString path, error;
    QByteArray stamp;
    bool reuseSession = false;
    std::unique_ptr<wb::ProjectSession> session;
    SceneBook book;

    void run() try {
        if (!reuseSession) {
            session = std::make_unique<wb::ProjectSession>(path);
            QString lockError;
            if (!session->acquire(lockError))
                session.reset(); // Allow read-only viewing and Save As.
        }
        QByteArray before = session ? session->baseline() : QByteArray{};
        if ((!session && !wb::ProjectSession::stamp(path, before, error)) || !wb::loadProject(path, next, error)) {
            if (error.isEmpty()) error = "工程读取失败";
            return;
        }
        if (!Editor::resolveSceneLinks(book,next,error) || !book.unchanged(error)) return;
        if (!wb::ProjectSession::stamp(path, stamp, error) || before != stamp)
            error = "读取期间磁盘工程发生变化，未替换当前工程，请重试。" + error;
    } catch (const std::exception &e) {
        error = QString::fromUtf8(e.what());
    }
};

QVariantMap Editor::minecraftReport() const {
    return m_world.imported ? m_world.imported->report.toVariantMap() : QVariantMap{};
}
void Editor::cancelMinecraftImport() {
    if (m_mapCancel) m_mapCancel->store(true);
}

bool Editor::importMinecraft(const QUrl &folder,const QUrl &parent,const QString &name,const QVariantMap &options) {
    if (!folder.isLocalFile() || !parent.isLocalFile() || !wb::SharedLibrary::validName(name) ||
        !QFileInfo(folder.toLocalFile()).isDir() || !QDir::isAbsolutePath(parent.toLocalFile()) ||
        commandBusy() || exportBusy() || (m_structureEditor && m_structureEditor->anyModified())) {
        emit failure("请选择有效的存档目录和新项目位置，并先处理未保存的资产");
        return false;
    }
    const auto source=QFileInfo(folder.toLocalFile()).canonicalFilePath();
    const auto base=QDir::cleanPath(parent.toLocalFile());
    const auto target=QDir(base).filePath(name);
    if (source.isEmpty() || QFileInfo::exists(target) ||
        (base+"/").startsWith(source+"/",Qt::CaseInsensitive) || !QDir().mkpath(base) ||
        (QFileInfo(base).canonicalFilePath()+"/").startsWith(source+"/",Qt::CaseInsensitive)) {
        emit failure("目标项目已存在，或保存位置在原存档内，请选择其他目录");
        return false;
    }
    QRect area;
    if (options.value("crop").toBool()) {
        auto value=[&](const char *key,int limit,bool positive) {
            bool valid=false;
            double n=options.value(key).toDouble(&valid);
            if (!valid || !std::isfinite(n) || n!=std::floor(n) || n<(positive?1:-limit) || n>limit)
                throw std::invalid_argument("局部导入范围无效，长宽使用区块数");
            return int(n);
        };
        try {
            area=QRect(value("x",1875000,false),value("z",1875000,false),
                       value("width",1024,true),value("depth",1024,true));
        } catch (const std::exception &e) { emit failure(QString::fromUtf8(e.what())); return false; }
    }
    cancelFullRender();
    auto read=std::make_shared<ProjectRead>();
    auto cancel=std::make_shared<std::atomic_bool>(false);
    m_mapCancel=cancel;
    m_readingProject=true;
    const auto revision=m_revision;
    const bool substituteUnknown=options.value("substituteUnknown").toBool();
    const auto resources=m_world.resourceVersion=="1.20.1" && !m_world.resourcePaths.isEmpty() ?
                         m_world.resourcePaths : defaultResourceSources();
    emit projectOpening("导入 Minecraft · "+name);
    emit changed();
    auto *watcher=new QFutureWatcher<void>(this);
    auto temporary=std::make_shared<QTemporaryDir>(QDir(base).filePath(".worldbench-import-XXXXXX"));
    connect(watcher,&QFutureWatcherBase::finished,this,[this,watcher,revision,read,cancel,temporary,name,target]{
        watcher->deleteLater();
        m_readingProject=false;
        m_mapCancel.reset();
        if (cancel->load()) read->error="已取消，原存档和当前工程均未替换";
        if (revision!=m_revision) read->error="转换期间当前工程有变更，未替换";
        if (read->error.isEmpty()) {
            if (QFileInfo::exists(target) || !QDir().rename(temporary->path(),target))
                read->error="无法创建项目目录，请检查目标是否已存在";
            else {
                temporary->setAutoRemove(false);
                read->path=QDir(target).filePath(name+".wbench");
                read->session=std::make_unique<wb::ProjectSession>(read->path);
                if (read->session->acquire(read->error)) {
                    read->stamp=read->session->baseline();
                    read->book.read(read->path,"main",read->error);
                }
            }
        }
        bool ok=finishOpen(*read);
        emit changed();
        emit projectReadFinished(ok);
    });
    // The job owns its staging directory, never the source save. A destroyed
    // editor disconnects the watcher, leaving only the temporary result.
    QPointer<Editor> owner(this);
    watcher->setFuture(QtConcurrent::run([owner,source,area,temporary,read,cancel,resources,name,substituteUnknown]{
        try {
            if (!temporary->isValid()) { read->error="无法创建临时项目目录";return; }
            int previous=-1;
            auto progress=[&](int percent,QString stage){
                if (cancel->load()) throw std::runtime_error("已取消导入");
                if (percent==previous) return;
                previous=percent;
                QMetaObject::invokeMethod(qApp,[owner,percent,stage,cancel]{
                    if (owner && owner->m_mapCancel==cancel) emit owner->projectStage(5+percent*3/10,stage);
                },Qt::QueuedConnection);
            };
            if (!wb::importMinecraft(source,read->next,read->error,progress,area,substituteUnknown)) return;
            read->next.resourcePaths=resources;
            read->next.resourceVersion="1.20.1";
            const auto path=temporary->filePath(name+".wbench");
            QDir dir(temporary->path());
            if (!dir.mkdir("Content") || !dir.mkdir("Saved")) {read->error="无法创建项目子目录";return;}
            progress(94,"写入独立工程");
            if (!wb::saveProject(path,read->next,read->error,[&](QString &message){
                if (cancel->load()) {message="已取消导入";return false;}return true;
            })) return;
            if (!writeSceneBook(dir.path(),path,read->next,{},nullptr,read->error)) return;
            progress(100,"校验工程目录");
        } catch (const std::exception &e) { read->error=QString::fromUtf8(e.what()); }
    }));
    return true;
}

bool Editor::open(const QUrl &url) { return beginOpen(url, false); }
bool Editor::openInteractive(const QUrl &url) { return beginOpen(url, true); }

bool Editor::projectFrameReady() const {
    if (assetBusy() || meshBusy()) return false;
    auto *view = qobject_cast<Viewport *>(m_cameraController.data());
    return !view || !view->isVisible() || !m_surfaceFailure.isEmpty() ||
           view->renderMetrics()->uploadFailed.load() ||
           view->renderMetrics()->renderedMeshRevision.load() == m_scene->revision;
}

int Editor::projectMeshProgress() const {
    if (!meshBusy()) return 100;
    if (!m_meshActive || !m_surfaceCompleted || !m_surfaceTotal) return 0;
    return std::clamp(int(100. * m_surfaceCompleted->load() / m_surfaceTotal), 0, 99);
}

bool Editor::beginOpen(const QUrl &url, bool interactive, const QString &requestedScene) {
    if (generatingTerrain()) {emit failure("请等待地形构建结束或取消后再切换场景");return false;}
    if(m_structureEditor&&m_structureEditor->anyModified()){emit failure("请先保存或放弃建筑草稿，再打开工程");return false;}
    if (exportBusy() || assetBusy())
        return false;
    cancelFullRender();
    endCreationParameterEdit();
    endCreationTransform();
    endEnvironmentEdit();
    endTerrainEdit();
    endStroke();
    if (assetBusy()) return false;
    auto read = std::make_shared<ProjectRead>();
    read->path = wb::ProjectSession::canonicalPath(url.toLocalFile());
    if (!read->book.read(read->path, requestedScene, read->error)) {emit failure(read->error);return false;}
    read->reuseSession = m_projectSession && wb::ProjectSession::samePath(read->path, m_path);
    if (!interactive) {
        read->run();
        return finishOpen(*read);
    }
    m_readingProject = true;
    const auto revision = m_revision;
    emit projectOpening(QFileInfo(read->path).completeBaseName());
    emit changed();
    auto *watcher = new QFutureWatcher<void>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, read, revision] {
        watcher->deleteLater();
        m_readingProject = false;
        if (revision != m_revision)
            read->error = "读取期间当前工程已更改，请重新打开";
        emit projectStage(35, "校验工程并连接项目资产库");
        const bool ok = finishOpen(*read);
        emit changed();
        emit projectReadFinished(ok);
    });
    watcher->setFuture(QtConcurrent::run([read] { read->run(); }));
    return true;
}

bool Editor::finishOpen(ProjectRead &read) {
    auto &[next, path, error, after, reuseSession, nextSession, book] = read;
    if (!error.isEmpty() || !prepareLibraryNames(next.creation, next.heights.instances, true, error)) {
        emit failure(error);
        return false;
    }
    if (!adoptProjectLibrary(path,book.root))
        return false;
    if (!reuseSession)
        m_projectSession = std::move(nextSession);
    if (m_projectSession)
        m_projectSession->setBaseline(after);
    if (m_projectSession && (book.root.isEmpty() || book.legacy())) {
        QString libraryError;
        if (!publishLibraryChanges(m_world,next,libraryError,true))
            emit failure("工程已读取，但资产库迁移失败：" + libraryError);
    }
    m_loadedLibraryVersions=book.versions;
    m_world = std::move(next);
    m_previewX = m_world.originX + m_world.width / 2;
    m_previewZ = m_world.originZ + m_world.depth / 2;
    m_selection = {};
    m_selectionOnly = false;
    m_material = wb::Stone;
    emit catalogChanged();
    m_path = path;
    m_sceneBook=std::move(book);
    rememberProject(projectEntry());
    emit projectScenesChanged();
    emit projectStage(45, "恢复场景与相机位置");
    resetHistory();
    m_scene = std::make_shared<wb::MeshScene>();
    dirtyAll();
    m_status = projectReadOnly() ? "已只读打开工程 · 原文件被占用或目录不可写，请另存副本" : "已打开工程";
    emit sceneChanged();
    emit worldReset();
    emit changed();
    m_resourceWarning.clear();
    const auto requested = m_world.resourcePaths.isEmpty() ? defaultResourceSources() : m_world.resourcePaths;
    QStringList sources;
    QStringList missing;
    for (const auto &source : requested) {
        if (QFileInfo(source).isFile())
            sources << source;
        else
            missing << source;
    }
    // Projects keep their original resource paths, but a moved or uninstalled
    // JAR must not prevent the world itself from opening. Use the remembered
    // default when it is available, then leave a diagnostic in the status bar.
    if (sources.isEmpty() && !m_world.resourcePaths.isEmpty()) {
        QStringList defaults;
        for (const auto &source : defaultResourceSources())
            if (QFileInfo(source).isFile())
                defaults << source;
        if (!defaults.isEmpty()) {
            sources = defaults;
            missing << "工程记录的资源来源";
        }
    }
    if (!missing.isEmpty())
        m_resourceWarning = QString("跳过 %1 个不可用资源来源，工程仍已打开").arg(missing.size());
    if (!sources.isEmpty())
        loadResources(sources, true);
    else if (!missing.isEmpty()) {
        m_status = "已打开工程 · " + m_resourceWarning + "；使用内置材质";
        reportAssetProgress(100, m_resourceWarning);
        emit changed();
    }
    return true;
}
void Editor::invalidateTerrainBounds(QRectF bounds) {
    bounds.adjust(-1, -1, 1, 1);
    const auto region=bounds.toAlignedRect();
    if (!m_farRegions.empty() && m_farRegions.back().intersects(region) &&
        (m_interactiveMesh || m_farRegions.back().contains(region)))
        m_farRegions.back()|=region;
    else m_farRegions.push_back(region);
    for (int id : desiredChunks()) {
        QRectF chunk(m_world.originX + id % m_world.chunksX() * 16,
                     m_world.originZ + id / m_world.chunksX() * 16, 16, 16);
        if (chunk.intersects(bounds))
            m_dirty.insert(id);
    }
}
void Editor::rememberGeneration(uint64_t state, const std::shared_ptr<const wb::GeneratedCreation> &g,
                                bool keepScene) {
    if (!state || !g || (g->paint.empty() && g->cells.size() < 65536) || m_terrainSolo)
        return;
    // Account conservatively even for shared pages. This is disposable, unlike
    // command history, and must never keep a second unbounded world alive.
    const uint64_t budget = std::min<uint64_t>(terrainMemoryBytes()/8, 2ull << 30);
    uint64_t cost = g->cells.size()*256ull + g->objects.size()*1024ull + g->heights.size()*96ull +
                    g->scatterFootprints.size()*64ull + g->reservationWitnesses.size()*32ull;
    for (const auto &line:g->roadLines) cost+=line.capacity()*sizeof(QVector3D);
    for (const auto &samples:g->roadSamples) cost+=samples.capacity()*sizeof(QVector3D);
    if (g->excludedSea) cost += g->excludedSea->bits.size();
    if (g->channels) cost += g->channels->surface.size() * (sizeof(wb::WaterColumn)+48ull);
    for (const auto &[id, page] : g->paint)
        cost += sizeof(*page) + page->layers.capacity()*sizeof(wb::GeneratedCreation::PaintTile::Layer) +
                page->baseColors.capacity()*sizeof(uint32_t);
    cost += g->scatterMarks.size()*sizeof(wb::GeneratedCreation::MarkPage);
    if (g->paintPrefix) cost += g->paintPrefix->bytes;
    for (const auto &grid : {g->fields.wet,g->fields.quick,g->fields.rank})
        if(grid)cost+=grid->capacity()*sizeof(float);
    for (const auto &s : g->scatterLists)
        cost += s->capacity() * sizeof(wb::GeneratedCreation::ScatterRequest);
    for (const auto &s : g->scatterSamples) cost += s->size()*192ull;
    if (cost > budget || !g->blockEntities.empty() || !g->entities.empty()) return;
    std::shared_ptr<const wb::MeshScene> scene;
    if (keepScene && m_scene && !meshBusy() && m_scene->generated == g && m_scene->epoch == m_epoch &&
        m_scene->assets == m_world.assets && m_scene->error.isEmpty() &&
        cost + m_scene->bufferBytes + m_scene->colorBytes < budget) {
        scene = m_scene;
        cost += scene->bufferBytes + scene->colorBytes;
    }
    std::erase_if(m_recentGenerations, [=, this](const RecentGeneration &entry) {
        return entry.state == state || entry.resources != m_resourceRevision;
    });
    uint64_t total = cost;
    for (const auto &entry : m_recentGenerations) total += entry.cost;
    while (!m_recentGenerations.empty() && (total > budget || m_recentGenerations.size() >= 4)) {
        total -= m_recentGenerations.front().cost;
        auto retired = std::move(m_recentGenerations.front());
        m_recentGenerations.erase(m_recentGenerations.begin());
        // Free the many small voxel maps off the input thread.
        QThreadPool::globalInstance()->start([retired = std::move(retired)] {});
    }
    m_recentGenerations.push_back({state, m_resourceRevision, cost, g, std::move(scene)});
}
bool Editor::dirtyCommand(const wb::Command &command, bool forward, bool publishLibrary, uint64_t previousState) {
    // Publish disk assets only after derived generation has succeeded.
    // Rejected undo/redo must leave both the scene and its files intact.
    std::optional<wb::World> libraryBefore;
    if (publishLibrary) {
        libraryBefore = m_world;
        libraryBefore->apply(command, !forward);
    }
    bool libraryPublished = false;
    auto publish = [&](const wb::World &candidate) {
        if (!libraryBefore || libraryPublished) return true;
        QString error;
        if (!publishLibraryChanges(*libraryBefore, candidate, error, false, forward?QString{}:command.generatedTerrainId)) {
            m_world = std::move(*libraryBefore);
            --m_revision;
            dirtyAll();
            emit failure(error + "；本次修改已回滚");
            return false;
        }
        libraryPublished = true;
        return true;
    };
    refreshTerrainSolo();
    const bool terrainMetadataOnly = !command.terrainAfter || (command.terrainBefore &&
        wb::sameSceneTerrain(*command.terrainBefore, *command.terrainAfter));
    if ((command.creationAfter || command.terrainAfter) && terrainMetadataOnly &&
        (!command.creationAfter || (command.creationBefore &&
         creationMetadataOnly(*command.creationBefore, *command.creationAfter))) &&
        command.cells.empty() && command.heights.empty() && !command.layersAfter &&
        !command.deltaAfter && !command.editsAfter && !command.environmentAfter && !command.seaAfter && !command.themeAfter)
        return publish(m_world);
    if (command.creationAfter || ((!m_world.creation.volumes.empty() || !m_world.creation.presets.empty() ||
                                  !m_world.creation.waterNodes.empty() || !m_world.creation.roadNodes.empty() ||
                                  wb::hasGraphTerrain(m_world.heights.instances,m_world.seaLevel) ||
                                  (command.seaAfter && m_world.generated && m_world.generated->excludedSea) ||
                                  (command.terrainBefore && wb::hasGraphTerrain(*command.terrainBefore,m_world.seaLevel)) ||
                                  (command.terrainAfter && wb::hasGraphTerrain(*command.terrainAfter,m_world.seaLevel))) &&
                                     wb::creationAffectedByTerrain(m_world, command))) {
        QString error;
        auto candidate = m_world;
        auto before = m_world;
        before.apply(command, !forward);
        const auto committedRevision = m_revision;
        const bool isolated = command.creationBefore && !command.terrainAfter &&
                              independentTransform(before, before.creation, candidate.creation);
        const bool reuseScatter = isolated || (command.creationBefore && !command.terrainAfter &&
                              !sameMaterials(before.creation, candidate.creation) &&
                              materialEditOnly(before.creation, candidate.creation)) || (command.creationBefore && !command.terrainAfter &&
                              independentTransform(before, before.creation, candidate.creation, false));
        const auto previousGenerated = m_world.generated;
        const bool sameGround = terrainMetadataOnly && command.heights.empty() && !command.deltaAfter &&
                                !command.editsAfter && !command.layersAfter;
        PaintChange paintChange{candidate, {}};
        const bool reuseMaterials = sameGround && sameMaterials(before.creation, candidate.creation, &paintChange);
        QRect area;
        if (command.creationAfter && command.heightArea.isValid())
            area = wb::terrainChangeArea(m_world,command);
        else if (!command.creationAfter && !command.themeAfter && !command.seaAfter)
            area = wb::terrainChangeArea(m_world, command);
        else if (reuseScatter && !reuseMaterials && previousGenerated && !previousGenerated->paint.empty())
            area = paintChange.area;
        else if (sameGround && !reuseMaterials && !reuseScatter)
            area = generationEditArea(before.creation, candidate.creation);
        std::shared_ptr<const wb::MeshScene> restored;
        bool reused = false;
        if (previousState && !isolated && !m_terrainSolo) {
            for (const auto &entry : m_recentGenerations) {
                if (entry.state != m_state || entry.resources != m_resourceRevision) continue;
                candidate.generated = entry.generated;
                reused = true;
                if (command.creationAfter && !command.heightArea.isValid() && terrainMetadataOnly && entry.scene && !meshBusy() &&
                    entry.scene->epoch == m_epoch && entry.scene->assets == candidate.assets &&
                    entry.scene->editedCells == candidate.overrides && entry.scene->instanceCells == candidate.layerCells) {
                    std::set<int> exact;
                    for (auto id : entry.scene->chunkIds) if (id >= 0) exact.insert(id);
                    if (exact == desiredChunks()) restored = entry.scene;
                }
                break;
            }
        }
        // Keep the edited terrain visible while derived PCG run in the
        // worker. prepareCreation blocks conflicting commands, not rendering or
        // camera input. Restore the prior world only if generation actually fails.
        CreationDelta delta;
        if (!reused && !(isolated ? candidate.rebuildCreation(error, {}, true, true)
                       : prepareCreation(candidate, error, false, reuseMaterials, reuseScatter, area, &delta,
                                         sameGround && command.creationBefore ? &before.creation : nullptr))) {
            m_world = std::move(before);
            --m_revision;
            dirtyAll();
            emit failure(error + "；本次修改已回滚");
            return false;
        }
        if (!publish(candidate)) return false;
        if (!isolated)
            rememberGeneration(previousState ? previousState : m_state, previousGenerated,
                               command.creationAfter && !command.heightArea.isValid() && terrainMetadataOnly);
        m_world = std::move(candidate);
        m_revision = committedRevision;
        if (restored) {
            auto scene = std::make_shared<wb::MeshScene>(*restored);
            scene->revision = ++m_meshSerial;
            scene->sourceRevision = m_revision;
            scene->creation = m_world.creation;
            scene->updatedChunks = scene->updatedFarTiles = 0;
            scene->updatedSamples = scene->buildMilliseconds = scene->farMilliseconds = 0;
            m_scene = std::move(scene);
            emit sceneChanged();
            return true;
        }
        if (command.themeAfter || (command.creationAfter && !terrainMetadataOnly)) {
            if (!terrainMetadataOnly) m_rejectStaleMeshes = true;
            dirtyAll();
        } else
            dirtyCreation(previousGenerated, &delta);
        if ((command.creationAfter && !command.heightArea.isValid()) || command.themeAfter) return true;
    }
    if (!publish(m_world)) return false;
    if (command.seaAfter) {
        m_rejectStaleMeshes = true;
        dirtyAll();
        return true;
    }
    if (command.deltaAfter || command.editsAfter) {
        // Avoid scanning a million deltas on the UI thread at commit/undo.
        // Only resident exact chunks and intersecting far tiles are invalidated.
        const auto area = command.heightArea.adjusted(-1, -1, 1, 1);
        m_farDirty = true;
        m_farRegions.push_back(area);
        for (int id : desiredChunks()) {
            const QRect chunk(m_world.originX + id % m_world.chunksX() * 16,
                              m_world.originZ + id / m_world.chunksX() * 16, 16, 16);
            if (chunk.intersects(area))
                m_dirty.insert(id);
        }
        m_meshTimer.start();
        return true;
    }
    if (command.environmentAfter)
        return true;
    m_farDirty = true;
    if (command.themeAfter)
        m_farAllDirty = true;
    else if (!command.terrainAfter && !command.layersAfter)
        for (int id : wb::affectedChunks(m_world, command))
            m_farRegions.emplace_back(m_world.originX + id % m_world.chunksX() * 16,
                                      m_world.originZ + id / m_world.chunksX() * 16, 16, 16);
    if (!m_meshTimer.isActive())
        m_meshTimer.start();
    if (command.themeAfter) {
        dirtyAll();
        return true;
    }
    if (command.terrainAfter || command.layersAfter) {
        if (m_selectedNode != "terrain-foundation" && selectedTerrainIndex() < 0 && m_world.heights.layerIndex(m_selectedNode) < 0 &&
            !m_selectedNode.startsWith("environment"))
        {
            m_secondaryNodes.clear();
            m_selectedNode = m_world.heights.activeTarget = "terrain-foundation";
        }
        if (command.terrainBefore && command.terrainAfter) {
            // Index changes also matter because replace/min/max composition is ordered.
            const auto &a = *command.terrainBefore, &b = *command.terrainAfter;
            for (size_t n = 0; n < std::max(a.size(), b.size()); ++n) {
                if (n < a.size() && n < b.size() && a[n] == b[n])
                    continue;
                if (n < a.size() && a[n].enabled && !a[n].libraryOnly)
                    invalidateTerrainBounds(a[n].bounds());
                if (n < b.size() && b[n].enabled && !b[n].libraryOnly)
                    invalidateTerrainBounds(b[n].bounds());
            }
        }
        if (command.layersBefore && command.layersAfter) {
            for (int direction : {0, 1}) {
                const auto &from = direction ? *command.layersAfter : *command.layersBefore;
                const auto &to = direction ? *command.layersBefore : *command.layersAfter;
                for (const auto &l : from) {
                    const auto other =
                        std::find_if(to.begin(), to.end(), [&](const auto &v) { return v.id == l.id; });
                    if (!l.enabled ||
                        (other != to.end() && other->enabled == l.enabled && *other->deltas == *l.deltas))
                        continue;
                    QRect area;
                    for (auto [index, value] : *l.deltas) {
                        const QRect column(index % m_world.width + m_world.originX,
                                           index / m_world.width + m_world.originZ, 1, 1);
                        area = area.isNull() ? column : area.united(column);
                    }
                    if (!area.isEmpty())
                        invalidateTerrainBounds(area);
                }
            }
        }
        if (!m_dirty.empty() && !m_meshTimer.isActive())
            m_meshTimer.start();
        // commitTerrain publishes once after updating the status. Avoid two
        // complete QML detail/gizmo refreshes for every active drag sample.
        if (!m_terrainStart)
            emit changed();
        return true;
    }
    auto chunks = wb::affectedChunks(m_world, command);
    m_dirty.insert(chunks.begin(), chunks.end());
    if (!m_dirty.empty())
        m_meshTimer.start();
    return true;
}
QString Editor::meshUpdateSummary() const {
    return QString("构网 %1 ms（远景 %2 ms）· 更新 %3 精确 / %4 地块 · 网格 %5 MiB · 颜色 %6 MiB")
        .arg(m_scene->buildMilliseconds)
        .arg(m_scene->farMilliseconds)
        .arg(m_scene->updatedChunks)
        .arg(m_scene->updatedFarTiles)
        .arg(m_scene->bufferBytes / 1048576., 0, 'f', 1)
        .arg(m_scene->colorBytes / 1048576., 0, 'f', 1);
}
QString Editor::terrainUpdateStatus() const {
    if (m_pendingTransforms) return "正在后台更新创作内容 · 可继续移动或绘制";
    if (!m_pendingStrokes.empty()) return "正在后台更新创作内容 · 可继续绘制";
    if (m_seaStart) return "海平面实时预览 · 松手后更新水体、岸边材质与散布";
    if (m_creationStart)
        return "创作变换预览 · 松手后校验地基 / 地表规则与散布";
    if (!m_surfaceFailure.isEmpty())
        return "地形更新失败 · " + m_surfaceFailure;
    if (m_interactiveMesh)
        return m_scene && m_scene->provisional ? "交互预览网格 · 完整快照实时更新，松开后恢复高精度地形"
                                               : "交互编辑中 · 等待首个完整预览快照";
    if (m_scene && m_scene->provisional)
        return "地形网格待收敛";
    if (meshBusy())
        return QString("后台更新地形 %1 / %2 · 当前画面待收敛")
            .arg(m_surfaceCompleted ? m_surfaceCompleted->load() : 0)
            .arg(m_surfaceTotal);
    return QString("地表参考面误差上界 %1 格 · 近处显示真实方块 / 模型")
        .arg(m_scene->surfaceError, 0, 'f', 2);
}
std::set<int> Editor::desiredChunks() const {
    std::set<int> result;
    if (m_surfaceView || m_inspectionOnly || !m_exactPreviewEnabled)
        return result;
    const int nx = m_world.chunksX(), nz = m_world.chunksZ();
    const bool local = m_world.width > 256 || m_world.depth > 256;
    const int cx = std::clamp((m_previewX - m_world.originX) / 16, 0, nx - 1),
              cz = std::clamp((m_previewZ - m_world.originZ) / 16, 0, nz - 1);
    const int radius = std::clamp(m_exactRadiusChunks, 1, 12);
    for (int z = local ? std::max(0, cz - radius) : 0; z < (local ? std::min(nz, cz + radius + 1) : nz); ++z)
        for (int x = local ? std::max(0, cx - radius) : 0; x < (local ? std::min(nx, cx + radius + 1) : nx);
             ++x)
            result.insert(z * nx + x);
    return result;
}
bool Editor::previewContains(int x, int z) const {
    if (!m_world.contains(x, 0, z))
        return false;
    const int id = (z - m_world.originZ) / 16 * m_world.chunksX() + (x - m_world.originX) / 16;
    return std::find(m_scene->chunkIds.begin(), m_scene->chunkIds.end(), id) != m_scene->chunkIds.end();
}
void Editor::setPreviewCenter(int x, int z) {
    const int oldX=m_previewX,oldZ=m_previewZ;
    m_previewX = std::clamp(x, m_world.originX, m_world.originX + m_world.width - 1);
    m_previewZ = std::clamp(z, m_world.originZ, m_world.originZ + m_world.depth - 1);
    if (m_surfaceView || !m_exactPreviewEnabled || m_inspectionOnly || (m_world.width<=256 && m_world.depth<=256) ||
        ((oldX-m_world.originX)/16==(m_previewX-m_world.originX)/16 &&
         (oldZ-m_world.originZ)/16==(m_previewZ-m_world.originZ)/16))
        return;
    // Retain the whole surface cache; only moved cutout edges and missing exact chunks rebuild.
    m_farDirty = true;
    m_meshTimer.start();
    emit meshStatusChanged();
}
void Editor::setSurfaceView(int mode) {
    if(mode<0 || mode>2 || mode==m_surfaceView || m_inspectionOnly)return;
    m_surfaceView=mode;
    dirtyAll();
    emit surfaceViewChanged();
}

void Editor::dirtyAll() {
    if (m_meshCancel)
        m_meshCancel->store(true);
    m_farDirty = m_farAllDirty = true;
    m_dirty = desiredChunks();
    if (!m_meshTimer.isActive())
        m_meshTimer.start();
    emit changed();
}
namespace {
uint64_t placementMeshBytes(const wb::ChunkMesh &m) {
    return (m.opaque.size() + m.transparent.size() + m.water.size()) * sizeof(wb::Vertex) +
           m.opaqueIndices.size() * sizeof(uint32_t) + m.surfaceColorBytes() + m.clipCacheBytes();
}
// Rigid placements preserve terrain heights. Refresh only contact geometry, cutouts and color texels.
bool refreshPlacementScene(wb::MeshScene &scene, const wb::World &w, const std::set<int> &chunks,
                           const std::set<int> &columns, uint64_t serial, uint64_t budget) {
    if (!scene.surfaceMaterials || columns.size() > 4096 || chunks.size() > 32)
        return false;
    auto replace = [&](wb::MeshPtr &slot, wb::MeshPtr next, bool surface) {
        auto count = [&](const wb::ChunkMesh &m) {
            return (surface ? m.opaqueIndices.size() : m.opaque.size()) + m.transparent.size() +
                   m.water.size();
        };
        if (slot) {
            scene.bufferBytes -= placementMeshBytes(*slot) - slot->surfaceColorBytes();
            scene.vertices -= count(*slot);
            scene.waterVertices -= slot->water.size();
            scene.colorBytes -= slot->surfaceColorBytes();
        }
        slot = next;
        if (next) {
            scene.bufferBytes += placementMeshBytes(*next) - next->surfaceColorBytes();
            scene.vertices += count(*next);
            scene.waterVertices += next->water.size();
            scene.colorBytes += next->surfaceColorBytes();
        }
    };
    for (auto &tile : scene.farTiles) {
        const auto area = tile.area.adjusted(-1, -1, 2, 2);
        if (std::none_of(columns.begin(), columns.end(), [&](int c) {
                return area.contains(w.originX + c % w.width, w.originZ + c / w.width);
            }))
            continue;
        replace(tile.mesh, wb::refreshPlacementSurface(w, tile, *scene.surfaceMaterials, columns, serial),
                true);
        ++scene.updatedFarTiles;
    }
    for (int id : chunks) {
        int cx = id % w.chunksX() + w.originX / 16, cz = id / w.chunksX() + w.originZ / 16;
        bool exact = scene.exactArea.contains(cx * 16, cz * 16);
        const int slotId = exact ? id : -id - 1;
        auto it = std::find(scene.chunkIds.begin(), scene.chunkIds.end(), slotId);
        const bool overlay = !exact && scene.overlayChunkIds.contains(id);
        const bool required = exact || overlay || scene.editedChunkIds.contains(id);
        if (!required && it == scene.chunkIds.end())
            continue;
        const auto mesh =
            required ? wb::buildChunkMesh(w, cx, cz, serial, false, false, true, overlay) : wb::MeshPtr{};
        if (it != scene.chunkIds.end()) {
            const size_t index = it - scene.chunkIds.begin();
            replace(scene.chunks[index], mesh, false);
            if (!mesh) {
                scene.chunks.erase(scene.chunks.begin() + index);
                scene.chunkIds.erase(it);
            }
        } else {
            scene.chunkIds.push_back(slotId);
            scene.chunks.emplace_back();
            replace(scene.chunks.back(), mesh, false);
        }
        if (exact)
            ++scene.updatedChunks;
    }
    return scene.bufferBytes + scene.colorBytes <= budget;
}
} // namespace
void Editor::dirtyCreation(const std::shared_ptr<const wb::GeneratedCreation> &before,
                           const CreationDelta *delta) {
    if (delta && !delta->ready) delta = nullptr;
    std::set<int> changed, columns;
    bool waterChanged = false;
    // A tall water column can contain hundreds of changed cells. Expand
    // each affected 16x16 page into its neighbours only once.
    std::unordered_set<int> invalidated;
    auto add = [&](uint64_t key) {
        int x, y, z;
        m_world.decode(key, x, y, z);
        const int page=(z-m_world.originZ)/16*m_world.chunksX()+(x-m_world.originX)/16;
        if (!invalidated.insert(page).second) return;
        for (int dz = -1; dz <= 1; ++dz)
            for (int dx = -1; dx <= 1; ++dx) {
                const int cx = (x - m_world.originX) / 16 + dx, cz = (z - m_world.originZ) / 16 + dz;
                if (cx >= 0 && cz >= 0 && cx < m_world.chunksX() && cz < m_world.chunksZ())
                    changed.insert(cz * m_world.chunksX() + cx);
            }
    };
    // A suspended lamp can change terrain light without touching any terrain.
    // Invalidate both the previous and new footprints once per emitter page.
    std::unordered_set<int> lightPages;
    auto invalidateLight = [&](uint64_t key) {
        int x, y, z;
        m_world.decode(key, x, y, z);
        const int cx = (x - m_world.originX) / 16, cz = (z - m_world.originZ) / 16;
        if (!lightPages.insert(cz * m_world.chunksX() + cx).second) return;
        constexpr int radius = (wb::World::LavaReach + 15) / 16;
        for (int iz = std::max(0, cz - radius); iz <= std::min(m_world.chunksZ() - 1, cz + radius); ++iz)
            for (int ix = std::max(0, cx - radius); ix <= std::min(m_world.chunksX() - 1, cx + radius); ++ix)
                changed.insert(iz * m_world.chunksX() + ix);
    };
    std::unordered_map<int, int> surfaceHeights;
    const auto &after = m_world.generated;
    const auto oldSea=before ? before->excludedSea : nullptr;
    const auto newSea=after ? after->excludedSea : nullptr;
    if (oldSea!=newSea) {
        if (oldSea) invalidateTerrainBounds(oldSea->bounds);
        if (newSea) invalidateTerrainBounds(newSea->bounds);
        waterChanged=true;
    }
    const bool local = before && after && before->procedural && before->procedural == after->procedural;
    const bool sameGeometry = before && after && before->geometryIdentity == after->geometryIdentity;
    // Keep dense materials in 64x64 pages. The mesh worker checks only
    // resident exact chunks against these pages and their one-chunk halo.
    if (!local) {
        if (delta) {
            m_colorPages.insert(delta->paintPages.begin(), delta->paintPages.end());
        } else {
            const wb::GeneratedCreation::PaintTiles empty;
            for (int key : changedPaintPages(before ? before->paint : empty, after ? after->paint : empty))
                m_colorPages.insert(key);
        }
    }
    std::set<int> pages;
    if (local) {
        pages = before->placementPages;
        pages.insert(after->placementPages.begin(), after->placementPages.end());
    }
    // A procedural rebuild can produce identical pages with new allocations.
    // Compare their contents once, skipping both walks for unchanged pages.
    std::unordered_set<int> equalPages;
    auto compare = [&](const auto &a, const auto &b) {
        if (!a)
            return;
        auto checkCell = [&](uint64_t key, wb::Block value) {
            const auto *peer = b ? b->cells.get(key) : nullptr;
            if (peer && *peer == value &&
                a->objectCells.contains(key) == b->objectCells.contains(key) &&
                a->caveAir.contains(key) == b->caveAir.contains(key))
                return;
            if (value < m_world.models.size() && m_world.models[value] && m_world.models[value]->emission > 0)
                invalidateLight(key);
            if (a->objectCells.contains(key)) {
                int x, y, z;
                m_world.decode(key, x, y, z);
                // Ordinary above-ground contact faces are retained by the terrain mesh.
                auto [top, added] = surfaceHeights.try_emplace(m_world.column(x, z));
                if (added)
                    top->second = std::max(m_world.height(x, z), m_world.seaLevel);
                if (y > top->second && y != m_world.seaLevel + 1)
                    return;
                if (!local && y > m_world.seaLevel + 1 && before && after &&
                    before->heights.empty() && after->heights.empty() &&
                    before->surfaceHoles.empty() && after->surfaceHoles.empty()) {
                    if (y == top->second) m_colorColumns.insert(m_world.column(x,z));
                    // Exact chunks still need the contact faces around embedded objects.
                    const int cx = (x-m_world.originX)/16, cz = (z-m_world.originZ)/16;
                    for (int iz=std::max(0,cz-1); iz<=std::min(cz+1,m_world.chunksZ()-1); ++iz)
                        for (int ix=std::max(0,cx-1); ix<=std::min(cx+1,m_world.chunksX()-1); ++ix)
                            m_dirty.insert(iz*m_world.chunksX()+ix);
                    return;
                }
            }
            if (local) {
                int x, y, z;
                m_world.decode(key, x, y, z);
                const int c = m_world.column(x, z);
                const int h = m_world.heights[c];
                const auto surface = after->heights.find(c);
                if (y == h || (surface != after->heights.end() && y == surface->second))
                    columns.insert(c);
                if (y == m_world.seaLevel || y == m_world.seaLevel + 1) {
                    auto wet = [&](const wb::GeneratedCreation *layer) {
                        const auto above = m_world.blockAtHeight(x, m_world.seaLevel + 1, z, h, layer);
                        return m_world.blockAtHeight(x, m_world.seaLevel, z, h, layer) == wb::Water &&
                               above != wb::Water && (above == wb::Air || m_world.models[above]->translucent);
                    };
                    waterChanged |= wet(after.get()) != wet(before.get());
                }
                for (int dz = -1; dz <= 1; ++dz)
                    for (int dx = -1; dx <= 1; ++dx) {
                        int nx = x + dx, nz = z + dz;
                        if (m_world.contains(nx, y, nz))
                            changed.insert((nz - m_world.originZ) / 16 * m_world.chunksX() +
                                           (nx - m_world.originX) / 16);
                    }
                return;
            }
            add(key);
        };
        if (local) {
            for (int id : pages)
                if (const auto *page = a->cells.page(id))
                    for (const auto &[key, value] : *page)
                        checkCell(key, value);
            return;
        }
        for (const auto &[id, page] : a->cells.pages()) {
            if (delta) {
                if (delta->equalPages.contains(id)) continue;
            } else if (a == before && b) {
                if (sameGeneratedPage(*a, *b, id)) {
                    equalPages.insert(id);
                    continue;
                }
            } else if (equalPages.contains(id)) {
                continue;
            }
            for (const auto &[key, value] : *page)
                checkCell(key, value);
        }
        if (delta) return;
        for (auto [column, h] : a->heights)
            if (!b || !b->heights.contains(column) || b->heights.at(column) != h)
                add(m_world.key(m_world.originX + column % m_world.width, 0,
                                m_world.originZ + column / m_world.width));
    };
    if (!sameGeometry) {
        compare(before, m_world.generated);
        compare(m_world.generated, before);
        if (delta)
            for (const int page : delta->heightPages)
                add(m_world.key(m_world.originX + (page % m_world.chunksX()) * 16, 0,
                                m_world.originZ + (page / m_world.chunksX()) * 16));
    }
    if (local)
        std::set_symmetric_difference(before->geometryChunks.begin(), before->geometryChunks.end(),
                                      after->geometryChunks.begin(), after->geometryChunks.end(),
                                      std::inserter(changed, changed.end()));
    // Preserve GPU buffers when a rigid move retains the same exposed local voxels.
    QElapsedTimer publishTimer;
    publishTimer.start();
    auto publishLocal = [&]() -> bool {
        if (local && lightPages.empty() && m_scene && m_scene->generated == before &&
            !m_scene->provisional && !meshBusy() &&
            m_scene->creation.presets.size() == m_world.creation.presets.size()) {
            auto oldState = m_scene->creation;
            int index = -1;
            for (size_t i = 0; i < oldState.presets.size(); ++i)
                if (oldState.presets[i].position != m_world.creation.presets[i].position) {
                    index = int(i);
                    break;
                }
            if (index >= 0) {
                const auto &moved = m_world.creation.presets[index];
                const auto delta = moved.position - oldState.presets[index].position;
                bool rebuildMoved = false;
                auto compatible = [&](const auto &a, const auto &b, QVector3D offset) {
                    for (int id : pages)
                        if (const auto *page = a->objectCells.page(id))
                            for (const auto &[key, owner] : *page) {
                                if (m_world.explicitOverride(key))
                                    continue;
                                int x, y, z;
                                m_world.decode(key, x, y, z);
                                const auto &object = a->objects[owner];
                                if (object.id == moved.id) {
                                    x += qRound(offset.x());
                                    y += qRound(offset.y());
                                    z += qRound(offset.z());
                                }
                                if (!m_world.contains(x, y, z))
                                    return false;
                                const auto dest = m_world.key(x, y, z);
                                const auto *nextOwner = b->objectCells.get(dest);
                                if (!nextOwner || m_world.explicitOverride(dest) ||
                                    b->objects[*nextOwner].id != object.id ||
                                    b->cells.at(dest) != a->cells.at(key)) {
                                    if (object.id != moved.id)
                                        return false;
                                    rebuildMoved = true;
                                }
                            }
                    return true;
                };
                if (delta == QVector3D(qRound(delta.x()), qRound(delta.y()), qRound(delta.z())) &&
                    compatible(before, after, delta) && compatible(after, before, -delta)) {
                    auto scene = std::make_shared<wb::MeshScene>(*m_scene);
                    if (rebuildMoved) {
                        auto object = std::find_if(scene->objects.begin(), scene->objects.end(),
                                                   [&](const auto &o) { return o.id == moved.id; });
                        // Keep cluster member indices stable. New or fully occluded objects use the regular
                        // scene builder.
                        if (object == scene->objects.end() || object->shape->size() > 8192 ||
                            std::count_if(scene->objects.begin(), scene->objects.end(),
                                          [&](const auto &o) { return o.id == moved.id; }) != 1)
                            return false;
                        auto replacements =
                            wb::buildCreationMeshes(m_world, m_meshSerial + 1, nullptr, nullptr, moved.id);
                        if (replacements.size() != 1)
                            return false;
                        auto account = [&](const auto &o, int sign) {
                            scene->vertices += sign * (o.mesh->opaque.size() + o.mesh->transparent.size() +
                                                       o.mesh->water.size());
                            scene->waterVertices += sign * o.mesh->water.size();
                            scene->bufferBytes += sign * placementMeshBytes(*o.mesh);
                            for (const auto &lod : o.lods)
                                if (lod != o.mesh)
                                    scene->bufferBytes += sign * placementMeshBytes(*lod);
                        };
                        account(*object, -1);
                        scene->objectBuffers=std::make_shared<const char>(0);
                        *object = std::move(replacements.front());
                        account(*object, 1);
                        if (scene->bufferBytes + scene->colorBytes > terrainMemoryBytes())
                            return false;
                    }
                    scene->generated = after;
                    scene->creation = m_world.creation;
                    scene->sourceRevision = m_revision;
                    scene->updatedChunks = scene->updatedFarTiles = 0;
                    scene->updatedSamples = 0;
                    const auto serial = ++m_meshSerial;
                    if (!waterChanged && refreshPlacementScene(*scene, m_world, changed, columns, serial, terrainMemoryBytes())) {
                        scene->revision = serial;
                        scene->buildMilliseconds = publishTimer.elapsed();
                        scene->farMilliseconds = 0;
                        m_scene = std::move(scene);
                        emit sceneChanged();
                        return true;
                    }
                }
            }
        }
        return false;
    };
    try {
        if (publishLocal())
            return;
    } catch (const std::exception &) {
        // Retry through the budgeted asynchronous scene builder, which keeps the previous display on error.
    }
    for (int id : changed) {
        m_farRegions.emplace_back(m_world.originX + id % m_world.chunksX() * 16,
                                  m_world.originZ + id / m_world.chunksX() * 16, 16, 16);
        m_dirty.insert(id);
    }
    m_farDirty = true;
    m_rejectStaleMeshes = true;
    m_meshTimer.start();
}
void Editor::queueEditMesh() {
    // During a large transform the leading sample starts immediately. Fold
    // subsequent pointer positions into the next preview, without restarting
    // its deadline. A release or cancellation always bypasses the cooldown.
    if (m_meshActive) return;
    if (m_meshTimer.isActive() && (m_meshTimer.interval() == 0 ||
        (m_interactiveMesh && m_meshTimer.interval() > 8))) return;
    m_meshTimer.start(0);
}
void Editor::startMesh() {
    // Keep the ordinary camera/command debounce outside edit gestures.
    if (m_meshTimer.interval() != 8) m_meshTimer.setInterval(8);
    // Resource restoration replaces the entire atlas. Avoid building a throwaway scene.
    if (m_assetsLoading && m_restoringAssets) return;
    if (m_meshActive || (m_dirty.empty() && !m_farDirty))
        return;
    // During transforms the continuous surface covers the whole viewport.
    // Avoid rebuilding expensive block/model meshes on every pointer update.
    const auto wanted = terrainPreviewPending() ? std::set<int>{} : desiredChunks();
    auto dirty = std::move(m_dirty);
    m_dirty.clear();
    const bool allFar = m_farAllDirty;
    auto regions = std::move(m_farRegions);
    m_farRegions.clear();
    m_farDirty = m_farAllDirty = false;
    auto snapshot = pickWorld();
    if (m_creationStart)
        snapshot.creation = *m_creationStart;
    const auto terrainIds = m_instanceGroupMove ? m_instanceGroupMove->terrainIds : QSet<QString>{};
    const auto moveOffset = m_instanceGroupMove ? m_instanceGroupMove->delta : QVector3D{};
    auto old = m_scene;
    const auto serial = ++m_meshSerial;
    const bool interactive = terrainPreviewPending();
    // Publishing every sample on a multi-kilometre footprint forces another
    // upload, shadow and water reflection pass while the pointer is moving.
    // Keep gizmo/outline updates at input cadence and still publish complete
    // snapshots during a continuous drag, even when input never stops.
    if (m_interactiveMesh && std::any_of(regions.begin(), regions.end(), [](const QRect &r) {
            return qint64(r.width()) * r.height() >= 2048LL * 2048;
        }))
        m_meshTimer.start(64);
    // Use the terrain transform preview only on ordinary heightfield tiles.
    // Keep exact blocks, hole cutouts, painted cells, channels and imported
    // fluids on the normal path. Never downgrade a full scene rebuild.
    const auto &generated = snapshot.generated;
    const bool brushPreview = m_stroke && m_strokeSamples >= 6 &&
        (m_tool == 0 || m_tool == 1 || m_tool == 5) && m_radius >= 8 &&
        std::max(snapshot.width,snapshot.depth) >= 2048 && !snapshot.imported &&
        !interactive && !allFar && old && !old->farTiles.empty() &&
        !m_rejectStaleMeshes && snapshot.layerCells.empty() && snapshot.overrides.empty() &&
        (!generated || (!generated->channels && !generated->excludedSea && generated->surfaceHoles.empty()));
    m_jobBrushPreview = brushPreview;
    const QPoint previewCenter(m_previewX, m_previewZ);
    const bool inspection = m_inspectionOnly;
    m_jobEpoch = m_epoch;
    m_jobGesture = m_gesture;
    m_jobDirty = dirty;
    m_jobFarRegions = regions;
    m_jobColorPages = std::move(m_colorPages);
    m_jobColorColumns = std::move(m_colorColumns);
    m_colorPages.clear();
    m_colorColumns.clear();
    m_jobAllFar = allFar;
    // Streaming the exact cutout changes no assets, selections or tools.
    // Avoid rebuilding QML inspector models three times per chunk crossing.
    m_streamingJob = old && !old->provisional && old->sourceRevision==m_revision &&
        !interactive && !inspection && !allFar && dirty.empty() && regions.empty() &&
        m_jobColorPages.empty() && m_jobColorColumns.empty() && !m_creationStart &&
        !m_stroke && !m_seaStart && !m_restoringAssets;
    m_meshActive = true;
    m_meshCancel = std::make_shared<std::atomic_bool>(false);
    m_surfaceFailure.clear();
    m_surfaceCompleted = std::make_shared<std::atomic_int>(0);
    // Larger maps use wider patches to bound shared-edge geometry, without
    // skipping any source heights or relaxing the reference-surface error.
    const int patchSize = std::max(m_world.width, m_world.depth) > 4096 ? 256 : 128;
    m_surfaceTotal = int(wb::planSurfaceTiles(m_world, patchSize).size());
    m_surfaceProgressTimer.start();
    const auto completed = m_surfaceCompleted;
    const auto sourceRevision = m_revision;
    const auto sourceEpoch = m_epoch;
    const auto memoryBudget = terrainMemoryBytes();
    m_jobMemoryBudget = memoryBudget;
    const auto cancel = m_meshCancel;
    auto *surfaceWorkers = &m_surfaceWorkers;
    m_meshWatcher.setFuture(QtConcurrent::run([snapshot = std::move(snapshot), old, serial, sourceRevision, sourceEpoch,
                                               memoryBudget, allFar, wanted, dirty = std::move(dirty),
                                               regions = std::move(regions), cancel, completed, patchSize,
                                               colorPages = m_jobColorPages, colorColumns = m_jobColorColumns,
                                               interactive, brushPreview, previewCenter, inspection, surfaceWorkers,
                                               terrainIds, moveOffset, surfaceView=m_surfaceView]() mutable {
        QElapsedTimer timer;
        timer.start();
        auto next = std::make_shared<wb::MeshScene>();
        next->revision = serial;
        next->sourceRevision = sourceRevision;
        next->epoch = sourceEpoch;
        next->provisional = interactive || brushPreview;
        if (cancel->load()) return std::shared_ptr<wb::MeshScene>{};
        if (!terrainIds.isEmpty() && !moveOffset.isNull() &&
            !Editor::translateInstancePreview(snapshot, terrainIds, moveOffset, next->error)) return next;
        next->assets = snapshot.assets;
        next->generated = snapshot.generated;
        next->creation = snapshot.creation;
        for (const auto &t : snapshot.heights.instances)
            if (!t.libraryOnly && t.enabled) next->terrainPoses.insert(t.id,t.localToWorld());
        next->editedCells = snapshot.overrides;
        next->instanceCells = snapshot.layerCells;
        if (old->editedCells == snapshot.overrides && old->instanceCells == snapshot.layerCells &&
            old->generated == snapshot.generated && !allFar && regions.empty()) {
            next->editedChunkIds = old->editedChunkIds;
            next->overlayChunkIds = old->overlayChunkIds;
        } else {
            next->editedChunkIds = wb::editedTerrainChunks(snapshot, &next->overlayChunkIds);
        }
        next->worldArea = QRect(snapshot.originX, snapshot.originZ, snapshot.width, snapshot.depth);
        next->partitions = snapshot.heights.partitions;
        next->seaSurface = wb::liquidSurface(snapshot.seaLevel);
        try {
            if (surfaceView && !inspection) {
                const int cap=std::clamp(int(std::sqrt(double(memoryBudget)/128.)),64,1025);
                auto mesh=wb::surfaceStudy(snapshot,cap,surfaceView==1,*cancel);
                if(!mesh)return std::shared_ptr<wb::MeshScene>{};
                next->chunks={mesh};
                next->chunkIds={0};
                next->vertices=mesh->opaque.size();
                next->bufferBytes=next->vertices*sizeof(wb::Vertex)+mesh->opaqueIndices.size()*4;
                next->buildMilliseconds=timer.elapsed();
                return next;
            }
            if (inspection && !snapshot.heights.instances.empty()) {
                auto mesh = wb::buildTerrainAssetPreview(snapshot.heights.instances.front(), 385);
                next->chunks = {mesh};
                next->chunkIds = {0};
                next->vertices = mesh->opaque.size();
                next->bufferBytes = next->vertices * sizeof(wb::Vertex) + mesh->opaqueIndices.size() * 4;
                next->buildMilliseconds = timer.elapsed();
                return next;
            }
            std::map<int, wb::MeshPtr> exactCache;
            auto chunkChanged = [&](int id) {
                if (allFar || dirty.contains(id)) return true;
                if (colorPages.empty()) return false;
                const int cx = id % snapshot.chunksX(), cz = id / snapshot.chunksX();
                const int lastX = std::min(snapshot.chunksX() - 1, cx + 1) / 4;
                const int lastZ = std::min(snapshot.chunksZ() - 1, cz + 1) / 4;
                for (int z = std::max(0, cz - 1) / 4; z <= lastZ; ++z)
                    for (int x = std::max(0, cx - 1) / 4; x <= lastX; ++x)
                        if (colorPages.contains(z * 256 + x)) return true;
                return false;
            };
            if (old->assets == snapshot.assets)
                for (size_t i = 0; i < old->chunkIds.size(); ++i)
                    exactCache[old->chunkIds[i]] = old->chunks[i];
            std::vector<int> exactJobs;
            for (int id : wanted) {
                const QRect chunk(snapshot.originX + id % snapshot.chunksX() * 16,
                                  snapshot.originZ + id / snapshot.chunksX() * 16, 16, 16);
                next->exactArea = next->exactArea.isEmpty() ? chunk : next->exactArea.united(chunk);
                if (chunkChanged(id) || !exactCache.contains(id))
                    exactJobs.push_back(id);
            }
            const auto exactMeshes = QtConcurrent::blockingMapped<std::vector<wb::MeshPtr>>(
                surfaceWorkers, exactJobs, [&](int id) {
                    if (cancel->load())
                        return wb::MeshPtr{};
                    return wb::buildChunkMesh(snapshot, snapshot.originX / 16 + id % snapshot.chunksX(),
                                              snapshot.originZ / 16 + id / snapshot.chunksX(), serial, false,
                                              false, !inspection);
                });
            if (cancel->load())
                return std::shared_ptr<wb::MeshScene>{};
            for (size_t i = 0; i < exactJobs.size(); ++i)
                exactCache[exactJobs[i]] = exactMeshes[i];
            for (int id : wanted) {
                next->chunkIds.push_back(id);
                next->chunks.push_back(exactCache.at(id));
            }
            if (snapshot.generated && !interactive && inspection) {
                std::set<int> patchIds;
                for (const auto &[id, cells] : snapshot.generated->cells.pages())
                    patchIds.insert(id);
                for (int id : patchIds)
                    if (!wanted.contains(id)) {
                        const int cacheId = -id - 1;
                        auto found = exactCache.find(cacheId);
                        auto mesh = (!chunkChanged(id) && found != exactCache.end() &&
                                     (old->generated == snapshot.generated ||
                                      (old->generated && old->generated->procedural &&
                                       old->generated->procedural == snapshot.generated->procedural)))
                                        ? found->second
                                        : wb::buildChunkMesh(snapshot,
                                                             snapshot.originX / 16 + id % snapshot.chunksX(),
                                                             snapshot.originZ / 16 + id / snapshot.chunksX(),
                                                             serial, true, inspection, !inspection);
                        next->chunkIds.push_back(cacheId);
                        next->chunks.push_back(mesh);
                    }
            }
            next->updatedChunks = int(exactJobs.size());
            std::vector<QRect> editAreas;
            if (!inspection)
                for (const auto *group : {&next->editedChunkIds, &next->overlayChunkIds})
                  for (int id : *group) {
                    if (wanted.contains(id)) continue;
                    const bool overlay = group == &next->overlayChunkIds;
                    const int cacheId = -id - 1;
                    auto found = exactCache.find(cacheId);
                    const QRect area(snapshot.originX + id % snapshot.chunksX() * 16,
                                     snapshot.originZ + id / snapshot.chunksX() * 16, 16, 16);
                    const bool changed = chunkChanged(id) ||
                        std::any_of(regions.begin(), regions.end(), [&](const auto &r) {
                            return area.adjusted(-1, -1, 1, 1).intersects(r);
                        });
                    const bool reuse = !changed && found != exactCache.end() &&
                                       old->overlayChunkIds.contains(id) == overlay;
                    auto mesh = reuse
                                    ? found->second
                                    : wb::buildChunkMesh(snapshot, snapshot.originX / 16 + id % snapshot.chunksX(),
                                                         snapshot.originZ / 16 + id / snapshot.chunksX(), serial,
                                                         false, false, true, overlay);
                    next->chunkIds.push_back(cacheId);
                    next->chunks.push_back(mesh);
                    next->updatedChunks += !reuse;
                    if (!overlay) editAreas.push_back(area);
                }
            auto tileEditAreas = [&](const QRect &tile) {
                std::vector<QRect> result;
                for (const auto &area : editAreas)
                    if (tile.adjusted(0, 0, 1, 1).intersects(area)) result.push_back(area);
                return result;
            };
            if (inspection) {
                for (auto &mesh : next->chunks) {
                    next->vertices += mesh->opaque.size() + mesh->transparent.size();
                    next->bufferBytes +=
                        (mesh->opaque.size() + mesh->transparent.size()) * sizeof(wb::Vertex);
                }
                next->buildMilliseconds = timer.elapsed();
                return next;
            }
            next->biomeMarkers=snapshot.biomeMarkers;
            if (old->biomeMarkers==snapshot.biomeMarkers &&
                (old->generated == snapshot.generated || (old->generated && snapshot.generated &&
                 old->generated->objectIdentity == snapshot.generated->objectIdentity)) &&
                old->assets == snapshot.assets && old->editedCells == snapshot.overrides &&
                old->instanceCells == snapshot.layerCells && !allFar) {
                next->objectBuffers=old->objectBuffers;
                next->objects = old->objects;
                next->clusters = old->clusters;
                next->editedBounds = old->editedBounds;
            } else {
                next->objects = wb::buildCreationMeshes(snapshot, serial, &next->clusters, old.get(), {}, memoryBudget);
                for (const auto *store : {&snapshot.overrides, &snapshot.layerCells})
                  for (auto [key, block] : *store) {
                    if (snapshot.isAir(block))
                        continue;
                    int x, y, z;
                    snapshot.decode(key, x, y, z);
                    auto &sections = next->editedBounds[{wb::floorDiv(x, 16), wb::floorDiv(z, 16)}];
                    QVector3D lo(x, y, z), hi(x + 1, y + 1, z + 1);
                    auto [it, added] = sections.try_emplace(wb::floorDiv(y, 16), lo, hi);
                    if (!added)
                        for (int axis = 0; axis < 3; ++axis) {
                            it->second.first[axis] = std::min(it->second.first[axis], lo[axis]);
                            it->second.second[axis] = std::max(it->second.second[axis], hi[axis]);
                        }
                }
            }
            QElapsedTimer surfaceTimer;
            surfaceTimer.start();
            next->farTiles = wb::planSurfaceTiles(snapshot, patchSize);
            using Key = std::pair<int, int>;
            std::map<Key, wb::MeshPtr> cache;
            if (!allFar && old->assets == snapshot.assets)
                for (const auto &tile : old->farTiles)
                    cache[{tile.area.x(), tile.area.y()}] = tile.mesh;
            std::vector<int> jobs;
            // Bin contacts once, including the one-texel halo and repeated borders.
            std::map<Key, std::set<int>> contacts;
            if (!allFar && !interactive)
                for (int column : colorColumns) {
                    const int x = column % snapshot.width, z = column / snapshot.width;
                    for (int tz=std::max(0,z-2)/patchSize; tz<=(z+1)/patchSize; ++tz)
                        for (int tx=std::max(0,x-2)/patchSize; tx<=(x+1)/patchSize; ++tx)
                            contacts[{snapshot.originX+tx*patchSize,snapshot.originZ+tz*patchSize}].insert(column);
                }
            // Map all stamp bounds to the patch grid once. The asymmetric
            // halo is the inverse of expanding a tile by (-2,-2,+3,+3).
            // Chunk seams on negative world coordinates use local indices.
            const int columns = (snapshot.width - 1 + patchSize - 1) / patchSize;
            const int rows = (snapshot.depth - 1 + patchSize - 1) / patchSize;
            std::vector<uint8_t> touched(next->farTiles.size());
            if (!allFar) for (const auto &r : regions) {
                const auto rect = r.adjusted(-3, -3, 2, 2).intersected(next->worldArea);
                if (rect.isEmpty()) continue;
                const int x0 = (rect.left() - snapshot.originX) / patchSize;
                const int x1 = std::min(columns - 1, (rect.right() - snapshot.originX) / patchSize);
                const int z0 = (rect.top() - snapshot.originZ) / patchSize;
                const int z1 = std::min(rows - 1, (rect.bottom() - snapshot.originZ) / patchSize);
                for (int z = z0; z <= z1; ++z)
                    for (int x = x0; x <= x1; ++x)
                        touched[z * columns + x] = 1;
            }
            std::vector<uint8_t> recolor(next->farTiles.size());
            for (int i = 0; i < int(next->farTiles.size()); ++i) {
                auto &tile = next->farTiles[i];
                auto found = cache.find({tile.area.x(), tile.area.y()});
                const QRect cutout =
                    tile.area.adjusted(0, 0, 1, 1).intersects(next->exactArea) ? next->exactArea : QRect{};
                const bool changed = touched[i];
                if (found != cache.end() && !changed && found->second->surfaceCutout == cutout &&
                    found->second->editCutouts == tileEditAreas(tile.area) &&
                    (interactive || brushPreview || !found->second->provisional)) {
                    tile.mesh = found->second;
                    bool paint = false;
                    const auto r = tile.area.adjusted(-1,-1,2,2).intersected(next->worldArea);
                    if (!colorPages.empty())
                        for (int z=(r.top()-snapshot.originZ)/64; z<=(r.bottom()-snapshot.originZ)/64 && !paint; ++z)
                            for (int x=(r.left()-snapshot.originX)/64; x<=(r.right()-snapshot.originX)/64; ++x)
                                if (colorPages.contains(z*256+x)) { paint=true; break; }
                    if (paint || contacts.contains({tile.area.x(),tile.area.y()})) {
                        if (!tile.mesh->provisional && !interactive && tile.mesh->water.empty())
                            recolor[i] = paint ? 2 : 1;
                        else
                            tile.mesh.reset();
                        jobs.push_back(i);
                    } else ++(*completed);
                } else
                    jobs.push_back(i);
            }
            next->surfaceMaterials =
                old->assets == snapshot.assets && old->surfaceMaterials &&
                        old->surfaceMaterials->colors.size() == snapshot.models.size()
                    ? old->surfaceMaterials
                    : std::make_shared<const wb::SurfaceMaterials>(wb::surfaceMaterials(snapshot));
            const auto &inputs = *next->surfaceMaterials;
            std::vector<int> previewStrides(next->farTiles.size());
            std::vector<Qt::Edges> previewEdges;
            if (brushPreview) {
                previewEdges.resize(next->farTiles.size());
                // Keep edges at full column resolution so a provisional
                // patch can safely border either a cached tile or a cutout.
                for (int i : jobs) {
                    const auto &tile = next->farTiles[i];
                    if (!recolor[i] && !tile.area.adjusted(0,0,1,1).intersects(next->exactArea) &&
                        tileEditAreas(tile.area).empty())
                        previewStrides[i] = 4;
                }
            } else if (interactive) {
                // A 4K instance spans hundreds of tiles. Keep the camera region
                // detailed, but avoid streaming every distant edge each frame.
                const QRect nearView(previewCenter - QPoint(160,160), QSize(321,321));
                const int distantStride = jobs.size() >= 128 ? 32 : jobs.size() >= 64 ? 16 : 8;
                for (int i = 0; i < int(next->farTiles.size()); ++i) {
                    const auto &tile = next->farTiles[i];
                    if (tile.mesh) previewStrides[i] = tile.mesh->previewStride;
                    else if (tileEditAreas(tile.area).empty())
                        previewStrides[i] = nearView.intersects(tile.area) ? 8 : distantStride;
                }
                previewEdges = wb::matchedPreviewEdges(previewStrides, columns);
                // A cached neighbour may now border an exact cutout or a
                // different stride. Replace both sides in the same snapshot.
                for (int i = 0; i < int(next->farTiles.size()); ++i) {
                    auto &tile = next->farTiles[i];
                    if (tile.mesh && tile.mesh->sparseEdges != previewEdges[i]) {
                        tile.mesh.reset();
                        jobs.push_back(i);
                        --(*completed);
                    }
                }
            }
            std::atomic_uint64_t bytes{0};
            std::atomic_bool overBudget{false};
            const uint64_t limit = memoryBudget;
            auto cost = [](const wb::ChunkMesh &m) {
                return uint64_t(
                    (m.opaque.size() + m.transparent.size() + m.water.size()) * sizeof(wb::Vertex) +
                    m.opaqueIndices.size() * sizeof(uint32_t) + m.surfaceColorBytes() + m.clipCacheBytes());
            };
            for (const auto &c : next->clusters)
                bytes += cost(*c.mesh);
            for (const auto &m : next->chunks)
                bytes += cost(*m);
            std::set<const wb::ChunkMesh *> counted;
            for (const auto &object : next->objects) {
                if (!counted.insert(object.mesh.get()).second) continue;
                bytes += cost(*object.mesh);
                for (const auto &lod : object.lods)
                    if (lod != object.mesh)
                        bytes += cost(*lod);
            }
            for (size_t i = 0; i < next->farTiles.size(); ++i)
                if (next->farTiles[i].mesh && !recolor[i])
                    bytes += cost(*next->farTiles[i].mesh);
            const auto meshes =
                QtConcurrent::blockingMapped<std::vector<wb::MeshPtr>>(surfaceWorkers, jobs, [&](int i) {
                    if (cancel->load())
                        return wb::MeshPtr{};
                    const auto &tile = next->farTiles[i];
                    const QRect cutout = tile.area.adjusted(0, 0, 1, 1).intersects(next->exactArea)
                                             ? next->exactArea
                                             : QRect{};
                    const auto edits = tileEditAreas(tile.area);
                    auto mesh = recolor[i] == 2 ? wb::recolorSurface(snapshot, tile, inputs, serial, cancel.get())
                              : recolor[i] == 1 ? wb::refreshPlacementSurface(snapshot, tile, inputs,
                                      std::as_const(contacts).at({tile.area.x(),tile.area.y()}), serial, true)
                              : previewStrides[i] ? wb::buildInteractiveSurfaceMesh(snapshot, tile, inputs, serial,
                                                                  cancel.get(), previewStrides[i], previewEdges[i])
                                            : wb::buildSurfaceMesh(snapshot, tile, inputs, serial, 1.f,
                                                                   cancel.get(), cutout, edits);
                    if (mesh) {
                        if (bytes.fetch_add(cost(*mesh)) + cost(*mesh) > limit) {
                            overBudget = true;
                            cancel->store(true);
                            return wb::MeshPtr{};
                        }
                        ++(*completed);
                    }
                    return mesh;
                });
            if (overBudget.load() || bytes.load() > limit) {
                next->error = QString("场景网格与颜色页超过 %1 GiB 工作预算（本次累计 %2 GiB）；保留原画面。可在偏好设置 → 性能中提高地形工作内存比例")
                                  .arg(limit / 1073741824., 0, 'f', 2).arg(bytes.load() / 1073741824., 0, 'f', 2);
                return next;
            }
            if (cancel->load())
                return std::shared_ptr<wb::MeshScene>{};
            for (size_t i = 0; i < jobs.size(); ++i) {
                next->farTiles[jobs[i]].mesh = meshes[i];
                if (!recolor[jobs[i]]) next->updatedSamples += meshes[i]->sampleCount;
            }
            auto account = [&](const wb::ChunkMesh &m, bool surface) {
                next->vertices += (surface ? m.opaqueIndices.size() : m.opaque.size()) +
                                  m.transparent.size() + m.water.size();
                next->waterVertices += m.water.size();
                next->bufferBytes +=
                    (m.opaque.size() + m.transparent.size() + m.water.size()) * sizeof(wb::Vertex) +
                    m.opaqueIndices.size() * sizeof(uint32_t) + m.clipCacheBytes();
                next->colorBytes += m.surfaceColorBytes();
            };
            for (const auto &c : next->clusters)
                next->bufferBytes += cost(*c.mesh);
            for (const auto &mesh : next->chunks)
                account(*mesh, false);
            counted.clear();
            for (const auto &object : next->objects) {
                if (!counted.insert(object.mesh.get()).second) continue;
                account(*object.mesh, false);
                for (const auto &lod : object.lods)
                    if (lod != object.mesh)
                        next->bufferBytes += cost(*lod);
            }
            for (const auto &tile : next->farTiles) {
                account(*tile.mesh, true);
                next->sampleCount += tile.mesh->sampleCount;
                next->surfaceError = std::max(next->surfaceError, tile.mesh->surfaceError);
            }
            next->updatedFarTiles = int(jobs.size());
            next->farMilliseconds = surfaceTimer.elapsed();
            next->buildMilliseconds = timer.elapsed();
            return next;
        } catch (const std::exception &e) {
            next->error = "地形构建失败：" + QString::fromUtf8(e.what());
            return next;
        } catch (...) {
            next->error = "地形构建失败，未替换原画面或修改工程";
            return next;
        }
    }));
    // The originating command already notified its data changes. Dispatching
    // the mesh job only changes its progress and busy state.
    emit meshStatusChanged();
}
void Editor::exportWorld(const QUrl &parent, const QString &name, bool selectedArea) {
    if (exportBusy() || assetBusy())
        return;
    endCreationParameterEdit();
    endCreationTransform();
    endEnvironmentEdit();
    endTerrainEdit();
    endStroke();
    if (assetBusy()) return;
    for(const auto &terrain:m_world.heights.instances)
        if(!terrain.libraryOnly && terrain.enabled && terrain.scalePending(m_world.seaLevel)) {
            emit failure("地形尺度待构建，请先在地形编辑器中构建再导出");
            return;
        }
    if (selectedArea && !m_selection.isValid()) {
        emit failure("请先创建选区");
        return;
    }
    const QRect area = selectedArea ? m_selection : QRect{};
    const QString clean = name.trimmed();
    static const QRegularExpression valid("^[A-Za-z0-9_-]{1,64}$");
    if (!parent.isLocalFile() || !QDir(parent.toLocalFile()).exists() || !valid.match(clean).hasMatch()) {
        emit failure("请选择已存在的父目录；存档名称仅使用 1–64 位英文字母、数字、下划线或短横线。");
        return;
    }
    if (!m_world.resourceVersion.isEmpty() && m_world.resourceVersion != "1.20.1") {
        emit failure("当前基础资源版本为 " + m_world.resourceVersion +
                     "；本版仅允许 1.20.1 导出。请加载 1.20.1 客户端资源。");
        return;
    }
    for (const auto &[key, block] : m_world.overrides)
        if (block >= wb::BlockCount) {
            QString error;
            if (!m_world.assets || m_world.assets->version != "1.20.1" ||
                !m_world.assets->validate(m_world.palette[block], error)) {
                emit failure("动态方块导出需要对应的 1.20.1 JAR 目录：" + m_world.palette[block].name + " " +
                             error);
                return;
            }
        }
    m_cancelExport = false;
    m_exportProgress = 0;
    m_status = "正在烘焙 Minecraft 1.20.1 存档（导出开始时的快照）…";
    auto snapshot = m_world;
    const auto path = QDir(parent.toLocalFile()).filePath(clean);
    m_exportActive = true;
    emit exportStarted(path, selectedArea);
    m_exportWatcher.setFuture(QtConcurrent::run([this, snapshot = std::move(snapshot), path, area] {
        return wb::exportMinecraft(
            snapshot, path, &m_cancelExport,
            [this, last = -1](int done, int total) mutable {
                if (total <= 0) return;
                const int percent = int(qint64(done) * 100 / total);
                if (last == percent && done != total) return;
                last = percent;
                QMetaObject::invokeMethod(
                    this,
                    [this, done, total, percent] {
                        if (!m_exportActive) return;
                        m_exportProgress = std::min(99, percent);
                        emit exportAdvanced(done, total);
                        emit changed();
                    },
                    Qt::QueuedConnection);
            },
            area);
    }));
    emit changed();
}
void Editor::cancelExport() {
    m_cancelExport = true;
    m_status = "正在取消导出…";
    emit changed();
}
