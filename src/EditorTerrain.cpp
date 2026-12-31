#include "core/TerrainWater.h"
#include "Editor.h"
#include <QTemporaryDir>
#include "GraphBuildStates.h"
#include "Viewport.h"
#include "core/TerrainColor.h"
#include <QFileInfo>
#include <QUuid>
#include <QSaveFile>
#include <QImage>
#include <QPointer>
#include <QSet>
#include <QCoreApplication>
#include <QtConcurrent>
#include <algorithm>
#include <cmath>
int Editor::selectedTerrainIndex() const {
    const auto &instances = m_world.heights.instances;
    for (size_t i = 0; i < instances.size(); ++i)
        if (instances[i].id == m_selectedNode)
            return int(i);
    return -1;
}
void Editor::setSelectedNode(const QString &id) {
    selectSceneNode(id, false);
}
QStringList Editor::selectedNodes() const {
    auto ids = m_secondaryNodes;
    if (!m_selectedNode.isEmpty())
        ids.append(m_selectedNode);
    return ids;
}
void Editor::deleteSceneNode() {
    if (commandBusy() || exportBusy() || selectedNodes().size() != 1)
        return;
    if (m_world.heights.layerIndex(m_selectedNode) > 0) {
        removeSculptLayer();
        return;
    }
    auto detail = creationDetails();
    if (detail["kind"]=="waterSystems") return;
    if (detail["valid"].toBool())
        creationEdit("remove", {{"kind", detail["kind"]}, {"id", detail["id"]}});
    else if (terrainDetails()["valid"].toBool())
        removeTerrain();
}
void Editor::selectSceneNode(const QString &clicked, bool toggle) {
    if (regionBusy() || m_creationBusy)
        return;
    if (toggle && clicked.isEmpty())
        return;
    auto ids = toggle ? selectedNodes() : QStringList{};
    if (!clicked.isEmpty() && !ids.removeAll(clicked))
        ids.append(clicked);
    if (ids.isEmpty() || ids.last() == m_selectedNode || ids.last().startsWith("environment"))
        applySceneSelection(std::move(ids));
    else
        selectSceneNodes(ids);
}
bool Editor::selectSceneNodes(const QStringList &selection) {
    if (regionBusy() || m_creationBusy) return false;
    if (!selection.isEmpty()) {
        // Validate the complete request before touching gestures, the active
        // sculpt target or the previous selection. Never select row by row.
        QSet<QString> remaining(selection.cbegin(), selection.cend());
        if (remaining.size() != selection.size() || remaining.contains(QString{})) return false;
        for (const auto &row : sceneNodes())
            remaining.remove(row.toMap().value("id").toString());
        // Library-only terrains can be selected by their editor, even though
        // they are absent from the scene outliner.
        if (!remaining.isEmpty()) {
            for (const auto &instance : m_world.heights.instances) remaining.remove(instance.id);
            if (!remaining.isEmpty()) return false;
        }
    }
    return applySceneSelection(selection);
}
bool Editor::applySceneSelection(QStringList ids) {
    const QString id = ids.isEmpty() ? QString{} : ids.takeLast();
    if (m_instanceGroupMove && (id != m_selectedNode || ids != m_secondaryNodes))
        endInstanceGroupMove(true);
    if (id == m_selectedNode) {
        if (ids != m_secondaryNodes) {
            m_secondaryNodes = ids;
            emit changed();
        }
        return true;
    }
    endCreationParameterEdit(true);
    endCreationTransform(true);
    endTerrainEdit();
    endStroke();
    endEnvironmentEdit();
    m_secondaryNodes = ids;
    m_selectedNode = id;
    const int targetIndex = selectedTerrainIndex();
    if (id == "terrain-foundation" || m_world.heights.layerIndex(id) >= 0 ||
        (targetIndex >= 0 && !m_world.heights.instances[targetIndex].libraryOnly)) {
        if (m_world.heights.activeTarget != id) { m_world.heights.activeTarget = id; advanceTargetRevision(); }
        if (m_terrainSolo) { refreshTerrainSolo(); ++m_epoch; dirtyAll(); }
    }
    if (m_world.heights.layerIndex(id) >= 0 && m_world.heights.activeLayer != id) {
        m_world.heights.activeLayer = id;
        advanceTargetRevision(); // A pending implicit-layer MCP sculpt must not silently change its target.
    }
    emit changed();
    return true;
}
void Editor::setTerrainSolo(bool enabled) {
    if (enabled == m_terrainSolo || assetBusy()) return;
    endStroke(); endTerrainEdit();
    if (assetBusy()) return;
    m_terrainSolo = enabled;
    refreshTerrainSolo();
    ++m_epoch;
    if (m_meshCancel) m_meshCancel->store(true);
    dirtyAll();
    emit changed();
}
void Editor::refreshTerrainSolo() {
    if (!m_terrainSolo) { m_soloWorld.reset(); return; }
    auto solo = std::make_shared<wb::World>(m_world);
    solo->heights.soloTarget = m_world.heights.activeTarget;
    solo->generated.reset(); solo->creation = {};
    // Isolation displays one editable relief, never an infinite sea at its datum.
    if (solo->heights.soloTarget!="terrain-foundation" &&
        solo->heights.layerIndex(solo->heights.soloTarget)<0)
        solo->seaLevel=wb::World::MinY;
    solo->overrides.clear(); solo->terrainOverrideKeys.clear();
    solo->refreshTerrainCells();
    m_soloWorld = std::move(solo);
}
QJsonObject Editor::terrainScaleInfo(const wb::TerrainInstance &i) const {
    const auto size=i.gridSize();
    const auto preview=i.gridSize(i.previewEdge);
    auto spacing=[](int footprint,int percent,int samples) {
        return samples>1?(footprint-1)*percent/(100.*(samples-1)):0.;
    };
    return {{"previewEdge",i.previewEdge},{"buildEdge",i.targetEdge()},
            {"sampleX",i.sampleX},{"sampleZ",i.sampleZ},
            {"width",i.width},{"depth",i.depth},{"low",i.low},{"high",i.high},
            {"buildWidth",size.width()},{"buildDepth",size.height()},
            {"previewWidth",preview.width()},{"previewDepth",preview.height()},
            {"spacingX",spacing(i.domainWidth(),i.scaleX,size.width())},
            {"spacingZ",spacing(i.domainDepth(),i.scaleZ,size.height())},
            {"tileGroup",i.tile.group},{"tileColumn",i.tile.column},{"tileRow",i.tile.row},
            {"tileColumns",i.tile.columns},{"tileRows",i.tile.rows},
            {"domainWidth",i.domainWidth()},{"domainDepth",i.domainDepth()},
            {"rise",(i.high-i.low)*i.scaleY/100.},{"base",i.low+i.y},
            {"pending",i.tiled() ? terrainPending(i.tile.group) : !i.draft.isEmpty() || i.scalePending(m_world.seaLevel)}};
}

QVariantMap Editor::terrainDetails() const {
    const int index = selectedTerrainIndex();
    if (index < 0)
        return {{"valid", false}};
    const auto &i = m_world.heights.instances[index];
    QVariantMap result{{"valid", true},
            {"libraryOnly", i.libraryOnly},
            {"id", i.id},
            {"name", i.name},
            {"source", i.sourceName},
            {"mask", i.maskName},
            {"coverage", bool(i.coverage)},
            {"pixelsX", i.image->width},
            {"pixelsZ", i.image->depth},
            {"y", i.y},
            {"rotationX", i.rotationX},
            {"rotationY", i.rotationY},
            {"rotationZ", i.rotationZ},
            {"scaleX", i.scaleX},
            {"scaleY", i.scaleY},
            {"inverted", i.inverted},
            {"scaleZ", i.scaleZ},
            {"centerX", i.x + (i.width - 1) / 2},
            {"centerZ", i.z + (i.depth - 1) / 2},
            {"x", i.x},
            {"z", i.z},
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
            {"editedColumns", i.edits ? int(i.edits->heights.size()) : 0},
            {"editedCells", i.edits ? int(i.edits->cells.size()) : 0},
            {"canUp", !i.libraryOnly && std::any_of(m_world.heights.instances.begin() + index + 1,
                m_world.heights.instances.end(), [](const auto &t) { return !t.libraryOnly; })},
            {"canDown", !i.libraryOnly && std::any_of(m_world.heights.instances.begin(),
                m_world.heights.instances.begin() + index, [](const auto &t) { return !t.libraryOnly; })}};
    result.insert(terrainScaleInfo(i).toVariantMap());
    result.insert("link",terrainLink(i));
    return result;
}
namespace {
bool translateTerrainRanges(wb::CreationState &state,const wb::TerrainInstance &old,
                            const wb::TerrainInstance &t) {
    if(t.libraryOnly || t.boundVolumes.isEmpty())return false;
    const QVector3D delta(t.x-old.x,t.y-old.y,t.z-old.z);
    if(delta.isNull())return false;
    bool moved=false;
    for(auto &v:state.volumes)if(t.boundVolumes.contains(v.id) && (v.sourceId.isEmpty() || v.sourceId==t.id)) {
        v.min+=delta;v.max+=delta;
        moved=true;
    }
    return moved;
}
}
void Editor::commitTerrain(std::vector<wb::TerrainInstance> next, const QString &label, const QString &createdId) {
    if (assetBusy())
        return;
    endTerrainEdit();
    if (assetBusy()) return;
    QString error;
    auto creationNames = m_world.creation;
    if (!prepareLibraryNames(creationNames, next, false, error) || !wb::validateTerrain(next, error)) {
        emit failure(error);
        return;
    }
    if (next == m_world.heights.instances)
        return;
    endStroke();
    wb::Command command;
    command.label = label;
    command.generatedTerrainId=createdId;
    command.terrainBefore =
        std::make_shared<const std::vector<wb::TerrainInstance>>(m_world.heights.instances);
    command.terrainAfter = std::make_shared<const std::vector<wb::TerrainInstance>>(std::move(next));
    // A terrain library card may outlive the original scene instance. Preserve
    // its folder on the remaining representative when that instance is removed.
    for (const auto &old : *command.terrainBefore)
        if (creationNames.assetFolders.contains(old.id) &&
            std::none_of(command.terrainAfter->begin(), command.terrainAfter->end(),
                         [&](const auto &t) { return t.id == old.id; })) {
            const auto source = old.librarySourceId.isEmpty() ? old.id : old.librarySourceId;
            const auto replacement = std::find_if(command.terrainAfter->begin(), command.terrainAfter->end(),
                         [&](const auto &t) { return t.librarySourceId == source || t.id == source; });
            if (replacement != command.terrainAfter->end())
                creationNames.assetFolders[replacement->id] = creationNames.assetFolders.value(old.id);
        }
    for (const auto &old : *command.terrainBefore)
        if (creationNames.assetFolders.contains(old.id) &&
            std::none_of(command.terrainAfter->begin(), command.terrainAfter->end(),
                         [&](const auto &t) { return t.id == old.id; }))
            creationNames.assetFolders.remove(old.id);
    if (creationNames.assetFolders != m_world.creation.assetFolders) {
        command.creationBefore = std::make_shared<const wb::CreationState>(m_world.creation);
        command.creationAfter = std::make_shared<const wb::CreationState>(std::move(creationNames));
    }
    try { m_world.apply(command, true); }
    catch (const std::exception &e) { emit failure(QString::fromUtf8(e.what())); return; }
    ++m_revision;
    if (!dirtyCommand(command, true, true))
        return;
    // Do not cancel every pointer event: let the current complete preview
    // publish, then coalesce pending changes into the next snapshot.
    if (!m_terrainStart)
        pushCommand(std::move(command));
    m_status = label + " · Ctrl+Z 撤销";
    emit changed();
}
wb::TerrainInstance Editor::importedTerrain(const wb::World &world, const QString &fileName,
                                            std::shared_ptr<const wb::HeightmapData> image) {
    wb::TerrainInstance i;
    i.id = "heightmap-" + QUuid::createUuid().toString(QUuid::Id128);
    i.name = QFileInfo(fileName).completeBaseName().left(128);
    if (i.name.isEmpty())
        i.name = "高度图地貌";
    i.sourceName = fileName;
    i.image = image;
    i.width = std::min(world.width, image->width);
    i.depth = std::min(world.depth, image->depth);
    i.x = world.originX + (world.width - i.width) / 2;
    i.z = world.originZ + (world.depth - i.depth) / 2;
    i.low = 0;
    i.high = 64;
    i.blend = 1;
    return i;
}
void Editor::initializeTerrainImporter() {
    connect(&m_heightmapWatcher, &QFutureWatcherBase::finished, this, [this] {
        m_heightmapLoading = false;
        const auto result = m_heightmapWatcher.future().takeResult();
        if (!result.image) {
            m_status = "高度图导入失败，工程未改动";
            emit failure(result.error);
            emit changed();
            return;
        }
        auto next = m_world.heights.instances;
        QString selected;
        if (result.mask) {
            auto it = std::find_if(next.begin(), next.end(),
                                   [&](const auto &i) { return i.id == result.targetId; });
            if (it == next.end()) {
                emit failure("目标地貌实例已不存在");
                emit changed();
                return;
            }
            it->mask = result.image;
            it->maskName = result.fileName;
            selected = it->id;
        } else {
            auto i = importedTerrain(m_world, result.fileName, result.image);
            selected = i.id;
            next.push_back(std::move(i));
        }
        QString error;
        if (!wb::validateTerrain(next, error)) {
            emit failure(error);
            m_status = error;
            emit changed();
            return;
        }
        commitTerrain(std::move(next), result.mask ? "已应用地貌蒙版" : "已导入高度图实例");
        setSelectedNode(selected);
    });
}
void Editor::importHeightmap(const QUrl &url, bool mask) {
    if (assetBusy() || exportBusy())
        return;
    if(mask && selectedTerrainIndex()>=0 && m_world.heights.instances[selectedTerrainIndex()].tiled()) {
        emit failure("请先合并同域分片再调整蒙版");return;
    }
    if (!url.isLocalFile() || (mask && selectedTerrainIndex() < 0)) {
        emit failure(mask ? "请先选择一个高度图实例" : "请选择本地灰度 PNG");
        return;
    }
    endTerrainEdit();
    if (assetBusy()) return;
    endStroke();
    m_heightmapLoading = true;
    m_status = mask ? "正在后台读取地貌蒙版…" : "正在后台读取高度图…";
    const auto path = url.toLocalFile(), targetId = m_selectedNode;
    const auto sources = m_world.heights.instances;
    m_heightmapWatcher.setFuture(QtConcurrent::run([path, targetId, mask, sources] {
        HeightmapResult r;
        r.fileName = QFileInfo(path).fileName();
        r.targetId = targetId;
        r.mask = mask;
        r.image = wb::loadHeightmap(path, r.error);
        if (r.image)
            for (const auto &instance : sources)
                for (const auto &image : instance.rasters())
                    if (image && *image == *r.image) {
                        r.image = image;
                        return r;
                    }
        return r;
    }));
    emit changed();
}
void Editor::setTerrainOption(const QString &key, const QVariant &value) {
    setTerrainOptions({{key, value}});
}
void Editor::setTerrainAxis(const QString &key, int value) {
    static const QSet<QString> axes{"centerX", "y", "centerZ", "rotationX", "rotationY",
                                    "rotationZ", "scaleX", "scaleY", "scaleZ"};
    if (!axes.contains(key) || !canDragTerrain() || exportBusy() || generatingTerrain() ||
        (commandBusy() && !canResumeNetworkDrag())) return;
    beginTerrainEdit();
    if (!m_terrainStart) return;
    setTerrainOption(key, value);
    endTerrainEdit();
}
void Editor::setTerrainOptions(const QVariantMap &values) {
    const int index = selectedTerrainIndex();
    if (index < 0 || (m_terrainStart ? paintBlocked() : assetBusy()))
        return;
    QString error;
    if(!changeTerrain(index,QJsonObject::fromVariantMap(values),error))emit failure(error);
}

bool Editor::changeTerrain(int index,const QJsonObject &values,QString &error) {
    error="地貌实例参数或标识不合法";
    if(index<0 || index>=int(m_world.heights.instances.size()) || values.isEmpty() ||
       (values.contains("centerX") && values.contains("x")) ||
       (values.contains("centerZ") && values.contains("z")))return false;
    auto next=m_world.heights.instances;
    auto &i=next[index];
    if(i.tiled()) {
        error="同域分片共用尺度和变换，请先合并再调整";
        return false;
    }
    static const QHash<QString,int wb::TerrainInstance::*> numbers{
        {"x",&wb::TerrainInstance::x},
        {"z",&wb::TerrainInstance::z},
        {"y",&wb::TerrainInstance::y},
        {"width",&wb::TerrainInstance::width},
        {"depth",&wb::TerrainInstance::depth},
        {"low",&wb::TerrainInstance::low},
        {"high",&wb::TerrainInstance::high},
        {"blend",&wb::TerrainInstance::blend},
        {"opacity",&wb::TerrainInstance::opacity},
        {"feather",&wb::TerrainInstance::feather},
        {"blendSmoothness",&wb::TerrainInstance::blendSmoothness},
        {"blendEdge",&wb::TerrainInstance::blendEdge},
        {"rotationX",&wb::TerrainInstance::rotationX},
        {"rotationY",&wb::TerrainInstance::rotationY},
        {"rotationZ",&wb::TerrainInstance::rotationZ},
        {"scaleX",&wb::TerrainInstance::scaleX},
        {"scaleY",&wb::TerrainInstance::scaleY},
        {"scaleZ",&wb::TerrainInstance::scaleZ},
        {"previewEdge",&wb::TerrainInstance::previewEdge},
        {"buildEdge",&wb::TerrainInstance::buildEdge},
        {"sampleX",&wb::TerrainInstance::sampleX},
        {"sampleZ",&wb::TerrainInstance::sampleZ},
    };
    for(auto it=values.constBegin();it!=values.constEnd();++it) {
        const auto key=it.key();
        const auto v=it.value();
        if(key=="enabled" || key=="inverted") {
            if(!v.isBool())return false;
            (key=="enabled"?i.enabled:i.inverted)=v.toBool();
        } else if(key=="name") {
            if(!v.isString())return false;
            i.name=v.toString().trimmed();
        } else {
            const int n=v.toInt(INT_MIN);
            if(!v.isDouble() || n < -2000000 || n>2000000 || (key=="buildEdge" && n<2))return false;
            if(key=="centerX" || key=="centerZ")continue;
            const auto field=numbers.value(key,nullptr);
            if(!field)return false;
            i.*field=n;
        }
    }
    if(values.contains("centerX"))i.x=values["centerX"].toInt()-(i.width-1)/2;
    if(values.contains("centerZ"))i.z=values["centerZ"].toInt()-(i.depth-1)/2;
    if(!wb::validateTerrain(next,error))return false;
    if (!m_terrainStart || values.contains("name") || values.contains("enabled")) {
        const auto revision=m_revision;
        if(next==m_world.heights.instances)return true;
        if(!i.boundVolumes.isEmpty()) {
            auto creation=m_world.creation;
            if(translateTerrainRanges(creation,m_world.heights.instances[index],i))
                return commitCreation(std::move(creation),"移动组合地形",&next);
        }
        commitTerrain(std::move(next), "已调整地貌实例");
        return revision!=m_revision;
    }
    if (next == m_world.heights.instances)
        return true;
    const auto bounds = m_world.heights.instances[index].bounds();
    m_world.heights.instances.swap(next);
    if (hasProjectedVoxels(m_world)) {
        try { m_world.refreshTerrainCells(); }
        catch (const std::exception &e) { m_world.heights.instances.swap(next); error=QString::fromUtf8(e.what()); return false; }
    }
    refreshTerrainSolo();
    ++m_revision;
    if (m_world.heights.instances[index].libraryOnly) {
        emit changed();
        emit placementChanged();
        return true;
    }
    invalidateTerrainBounds(bounds);
    invalidateTerrainBounds(m_world.heights.instances[index].bounds());
    m_farDirty = true;
    queueEditMesh();
    emit placementChanged();
    return true;
}
void Editor::beginTerrainEdit() {
    if (!canDragTerrain())
        return;
    endStroke();
    m_terrainStart = instanceTerrainStart();
    if (m_world.heights.instances[selectedTerrainIndex()].libraryOnly) {
        m_status = "编辑地貌库资产 · 不改变场景";
        emit changed();
        return;
    }
    // A new drag can supersede a pending derived snapshot, just like a brush.
    m_strokeTimer.stop();
    if (m_strokeCancel) m_strokeCancel->store(true);
    // Begin a generation so late preview results cannot cross cancel/release.
    ++m_gesture;
    if (m_meshCancel)
        m_meshCancel->store(true);
    m_interactiveMesh = true;
    m_rejectStaleMeshes = true;
    m_status = "交互编辑 · 正在实时构建完整预览网格，松开后更新高精度地形";
    emit changed();
}
void Editor::endTerrainEdit(bool cancel) {
    if (!m_terrainStart)
        return;
    wb::Command c;
    c.label = "地貌变换";
    c.terrainBefore = m_terrainStart;
    c.terrainAfter = std::make_shared<const std::vector<wb::TerrainInstance>>(m_world.heights.instances);
    m_terrainStart.reset();
    const bool moved = *c.terrainBefore != *c.terrainAfter;
    if (!m_interactiveMesh && wb::sameSceneTerrain(*c.terrainBefore, *c.terrainAfter)) {
        if (moved && cancel) { m_world.apply(c, false); ++m_revision; }
        else if (moved) {
            auto before = m_world; before.heights.instances = *c.terrainBefore;
            QString error;
            if (!publishLibraryChanges(before, m_world, error)) { m_world.apply(c, false); ++m_revision; emit failure(error); }
            else pushCommand(std::move(c), false);
        }
        emit changed();
        return;
    }
    const bool defer=!m_pendingStrokes.empty() || !m_world.creation.volumes.empty() ||
        !m_world.creation.presets.empty() || !m_world.creation.waterNodes.empty() ||
        !m_world.creation.roadEdges.empty() || wb::hasGraphTerrain(m_world.heights.instances,m_world.seaLevel);
    m_interactiveMesh = false;
    ++m_gesture;
    if (m_meshCancel)
        m_meshCancel->store(true);
    if (moved && cancel) {
        m_world.apply(c, false);
        ++m_revision;
        for (size_t n = 0; n < c.terrainBefore->size(); ++n)
            if ((*c.terrainBefore)[n] != (*c.terrainAfter)[n]) {
                invalidateTerrainBounds((*c.terrainBefore)[n].bounds());
                invalidateTerrainBounds((*c.terrainAfter)[n].bounds());
            }
    } else if (moved) {
        if (!m_world.creation.volumes.empty()) {
            auto state=m_world.creation;
            bool grouped=false;
            for(size_t k=0;k<c.terrainBefore->size();++k)
                grouped|=translateTerrainRanges(state,(*c.terrainBefore)[k],(*c.terrainAfter)[k]);
            if(grouped) {
                c.creationBefore=std::make_shared<const wb::CreationState>(m_world.creation);
                c.creationAfter=std::make_shared<const wb::CreationState>(state);
                m_world.creation=std::move(state);
            }
        }
        if (defer) {
            // The drag already advanced the revision for every live sample.
            m_pendingTransformRedo.clear();
            m_pendingStrokes.push_back(std::move(c));
            ++m_pendingTransforms;
        }
        else pushCommand(std::move(c), false);
    }
    if (!m_pendingStrokes.empty()) m_strokeTimer.start();
    // Once the final preview is visible, the derived worker will request
    // its exact replacement. Avoid publishing the same preview twice.
    if ((!terrainPreviewPending() && (moved || m_scene->provisional)) ||
        m_scene->sourceRevision != m_revision) {
        m_farDirty = true;
        queueEditMesh();
    }
    emit changed();
}
void Editor::commitLayers(std::vector<wb::SculptLayer> next, const QString &label) {
    if (assetBusy())
        return;
    endTerrainEdit();
    if (assetBusy()) return;
    endStroke();
    wb::Command c;
    c.label = label;
    c.layersBefore = std::make_shared<const std::vector<wb::SculptLayer>>(m_world.heights.layers);
    c.layersAfter = std::make_shared<const std::vector<wb::SculptLayer>>(std::move(next));
    if (*c.layersBefore == *c.layersAfter)
        return;
    try { m_world.apply(c, true); }
    catch (const std::exception &e) { emit failure(QString::fromUtf8(e.what())); return; }
    ++m_revision;
    if (!dirtyCommand(c))
        return;
    pushCommand(std::move(c));
}
void Editor::setNodeVisible(const QString &id, bool visible) {
    if (id.startsWith("environment")) {
        setEnvironment({{id == "environment" ? "enabled" : id.mid(12), visible}});
        return;
    }
    if (assetBusy())
        return;
    endTerrainEdit();
    if (assetBusy()) return;
    auto next = m_world.heights.instances;
    for (auto &i : next)
        if (i.id == id) {
            if(i.tiled()) {
                for(auto &part:next) if(part.tile.group==i.tile.group) part.enabled=visible;
            } else i.enabled = visible;
            commitTerrain(std::move(next), "切换地貌可见性");
            return;
        }
    auto layers = m_world.heights.layers;
    for (auto &l : layers)
        if (l.id == id) {
            l.enabled = visible;
            commitLayers(std::move(layers), "切换地形层");
            return;
        }
    auto creation = m_world.creation;
    for (auto &v : creation.volumes)
        if (v.id == id) {
            v.enabled = visible;
            v.visible = visible;
            commitCreation(std::move(creation), "切换 PCG 范围可见性");
            return;
        }
    for (auto &p : creation.presets)
        if (p.id == id) {
            p.enabled = visible;
            commitCreation(std::move(creation), "切换资产实例可见性");
            return;
        }
    const bool roadGroup=id.startsWith("road-network:") && id.size()>13;
    bool roadChanged=false;
    for (auto &n : creation.roadNodes) {
        if (roadGroup ? n.network!=id.sliced(13) : n.id!=id) continue;
        n.enabled=visible;
        roadChanged=true;
    }
    if (roadChanged) {
        commitCreation(std::move(creation),"切换道路可见性");
        return;
    }
    if (id.startsWith("water-system:")) {
        const auto members=wb::waterSystems(creation).value(id.sliced(13));
        const QSet<QString> ids(members.cbegin(),members.cend());
        if (ids.isEmpty()) return;
        for (auto &n:creation.waterNodes) if (ids.contains(n.id)) n.enabled=visible;
        commitCreation(std::move(creation),"切换水系可见性");
        return;
    }
    for (auto &n:creation.waterNodes)
        if (n.id==id) {
            n.enabled=visible;
            commitCreation(std::move(creation),"切换水源可见性");
            return;
        }
}
void Editor::addSculptLayer() {
    if (m_world.heights.layers.size() >= 32) {
        emit failure("本版最多32个雕刻层");
        return;
    }
    auto layers = m_world.heights.layers;
    wb::SculptLayer l;
    l.id = "sculpt-" + QUuid::createUuid().toString(QUuid::Id128);
    l.name = "地形层" + QString::number(layers.size() + 1);
    layers.push_back(l);
    commitLayers(std::move(layers), "新增地形层");
    setSelectedNode(l.id);
}
void Editor::removeSculptLayer() {
    int n = m_world.heights.layerIndex(m_selectedNode);
    if (n <= 0)
        return;
    auto layers = m_world.heights.layers;
    layers.erase(layers.begin() + n);
    commitLayers(std::move(layers), "移除地形层");
}
void Editor::renameSculptLayer(const QString &name) {
    int n = m_world.heights.layerIndex(m_selectedNode);
    auto trimmed = name.trimmed();
    if (n < 0 || trimmed.isEmpty() || trimmed.size() > 128)
        return;
    auto layers = m_world.heights.layers;
    layers[n].name = trimmed;
    commitLayers(std::move(layers), "重命名地形层");
}
void Editor::setActiveSculptLayer(const QString &id) {
    if (m_world.heights.layerIndex(id) >= 0)
        setSelectedNode(id);
}
void Editor::removeTerrain() {
    const int index = selectedTerrainIndex();
    if (index < 0)
        return;
    auto next = m_world.heights.instances;
    const auto removed=next[index];
    if(removed.tiled()){emit failure("请先合并同域分片再移除地形");return;}
    next.erase(next.begin() + index);
    if(!removed.boundVolumes.isEmpty()) {
        auto state=m_world.creation;
        std::erase_if(state.volumes,[&](const auto &v){
            return removed.boundVolumes.contains(v.id) && (v.sourceId.isEmpty() || v.sourceId==removed.id);
        });
        commitCreation(std::move(state),"移除组合地形",&next);
        return;
    }
    commitTerrain(std::move(next), "已移除地貌实例");
}
void Editor::moveTerrain(int direction) {
    const int index = selectedTerrainIndex(), step = direction > 0 ? 1 : -1;
    auto next = m_world.heights.instances;
    if (index < 0 || next[index].libraryOnly) return;
    int target = index + step;
    while (target >= 0 && target < int(next.size()) && next[target].libraryOnly) target += step;
    if (target < 0 || target >= int(next.size()))
        return;
    std::swap(next[index], next[target]);
    commitTerrain(std::move(next), "已调整地貌叠放顺序");
}
void Editor::clearTerrainMask() {
    const int index = selectedTerrainIndex();
    if (index < 0)
        return;
    auto next = m_world.heights.instances;
    next[index].mask.reset();
    next[index].maskName.clear();
    commitTerrain(std::move(next), "已移除地貌蒙版");
}
void Editor::focusTerrain() {
    const int index = selectedTerrainIndex();
    auto *viewport = qobject_cast<Viewport *>(m_cameraController.data());
    if (index < 0 || !viewport)
        return;
    const auto &i = m_world.heights.instances[index];
    viewport->jumpTo(i.x + i.width / 2, i.z + i.depth / 2);
}

bool Editor::tileTerrain(const QString &id,int columns,int rows) {
    if(commandBusy() || generatingTerrain() || exportBusy() || projectReadOnly() || assetBusy()) {
        emit failure("请在可写场景中结束编辑和构建后再操作");return false;
    }
    auto next=m_world.heights.instances;
    const auto selected=std::find_if(next.begin(),next.end(),[&](const auto &t){return t.id==id;});
    if(selected==next.end() || selected->libraryOnly){emit failure("请选择场景中的地形实例");return false;}
    const bool merge=columns==1 && rows==1;
    const auto leader=merge ? selected->tile.group : id;
    if(merge && !leader.isEmpty()) {
        for(const auto &t:next) if(t.tile.group==leader && t.id!=leader)
            for(const auto &v:m_world.creation.volumes) if(v.sourceId==t.id) {
                emit failure("请将单片绑定的材质或植被范围改绑首片后再合并");return false;
            }
    }
    QString error;
    if(!(merge ? wb::mergeTerrainTiles(next,id,error) :
                 wb::splitTerrain(next,id,columns,rows,m_world.seaLevel,error))) {
        emit failure(error);return false;
    }
    const bool follow=merge && m_selectedNode==id && id!=leader;
    const auto old=m_state;
    commitTerrain(std::move(next),merge?"合并同域分片":"拆分同域地形");
    if(old==m_state)return false;
    if(follow)setSelectedNode(leader);
    return true;
}

QVariantList Editor::terrainTypes() const {return wb::terrainCatalog().toVariantList();}
QVariantMap Editor::terrainGraph(const QString &id) const {
    for (auto &i:m_world.heights.instances) if (i.id==id) {
        auto recipe=i.draft.isEmpty()?wb::terrainRecipe(i):i.draft;
        recipe["id"]=id;
        return positionedGraph(recipe,true);
    }
    return {};
}
bool Editor::terrainPending(const QString &id) const {
    for(const auto &i:m_world.heights.instances) if(i.id==id) {
        if(i.tiled() && i.id!=i.tile.group) {
            for(const auto &leader:m_world.heights.instances) if(leader.id==i.tile.group)
                return !leader.draft.isEmpty() || leader.scalePending(m_world.seaLevel);
            return true;
        }
        return !i.draft.isEmpty() || i.scalePending(m_world.seaLevel);
    }
    return false;
}
QVariantMap Editor::graphBuildStates(const QString &id, bool terrain) const {
    if (terrain) {
        for (const auto &instance : m_world.heights.instances) {
            if (instance.id != id) continue;
            const bool failed = m_terrainJob["kind"] == "terrain" && m_terrainJob["id"] == id &&
                m_terrainJob["state"] == "failed" && m_terrainJob["source_revision"].toDouble() == double(m_revision);
            return wb::graphbuild::terrainStates(instance, failed,m_world.seaLevel);
        }
    } else if (const auto *graph = wb::libraryGraph(m_world.creation, id)) {
        return wb::graphbuild::pcgStates(*graph);
    }
    return {};
}
bool Editor::stageTerrain(const QString &id,const QVariantMap &graph) {
    if(commandBusy() || generatingTerrain())return false;
    auto draft=QJsonObject::fromVariantMap(graph);
    QString error;
    if(draft["id"].toString()!=id || !wb::validateDraft(draft,error)) {emit failure(error);return false;}
    for (const auto &t : m_world.heights.instances) {
        if (t.id != id) continue;
        if (t.tiled() && t.id!=t.tile.group) {emit failure("请从首片编辑共用地形图");return false;}
        if (t.draft == draft) return true;
        Entry entry{{}, m_state, m_nextState++};
        entry.draftId = id;
        if (t.libraryOnly) entry.draftLibrary = m_sharedLibraryPath;
        entry.draftBefore = t.draft;
        entry.draftAfter = draft;
        if (!applyTerrainDraft(entry, true)) return false;
        m_history.erase(m_history.begin() + m_cursor, m_history.end());
        m_history.push_back(std::move(entry));
        if (m_history.size() > 64) m_history.erase(m_history.begin());
        m_cursor = int(m_history.size());
        emit placementChanged();
        return true;
    }
    return false;
}

bool Editor::applyTerrainDraft(const Entry &entry, bool forward) {
    // A graph edit cannot change the baked height field. Do not invalidate
    // height caches, regenerate the scene or serialize the raster on this path.
    if (!entry.draftLibrary.isEmpty() && entry.draftLibrary != m_sharedLibraryPath) {
        emit failure("请切回编辑这张地形图时的素材库再撤销或重做");
        return false;
    }
    auto &terrains = m_world.heights.instances;
    if (!entry.draftLibrary.isEmpty() && std::none_of(terrains.begin(), terrains.end(),
        [&](const auto &t){return t.id == entry.draftId;}) && !prepareLibraryAsset(entry.draftId))
        return false;
    for (auto &t : terrains) {
        if (t.id != entry.draftId) continue;
        if (t.draft != (forward ? entry.draftBefore : entry.draftAfter)) {
            emit failure("地形草稿版本已改变，已保留当前内容");
            return false;
        }
        const auto &next = forward ? entry.draftAfter : entry.draftBefore;
        if (t.libraryOnly) {
            if (!m_savedTerrainDrafts.contains(t.id)) m_savedTerrainDrafts[t.id] = t.draft;
            if (m_savedTerrainDrafts.value(t.id) == next) m_savedTerrainDrafts.remove(t.id);
        }
        t.draft = next;
        m_state = forward ? entry.after : entry.before;
        ++m_revision;
        m_status = "地形草稿已更新 · 保存保留节点，构建后应用到场景";
        return true;
    }
    emit failure("此地形已移除，无法恢复节点");
    return false;
}

bool Editor::flushTerrainDrafts() {
    if (m_savedTerrainDrafts.isEmpty()) return true;
    auto before = m_world;
    int found = 0;
    for (auto &t : before.heights.instances) {
        if (!t.libraryOnly || !m_savedTerrainDrafts.contains(t.id)) continue;
        t.draft = m_savedTerrainDrafts.value(t.id);
        ++found;
    }
    QString error;
    if (found != m_savedTerrainDrafts.size() ||
        !publishLibraryChanges(before, m_world, error) || !m_savedTerrainDrafts.isEmpty()) {
        emit failure("未能保存地形草稿，请检查资产库版本。" + error);
        return false;
    }
    return true;
}
std::shared_ptr<std::atomic_bool> Editor::startTerrainJob(const QString &kind,const QString &id) {
    m_terrainJob={{"job_id",QUuid::createUuid().toString(QUuid::Id128)},{"kind",kind},{"id",id},
                  {"source_revision",double(m_revision)},{"state","running"},{"progress",0},
                  {"busy",true},{"cancel_requested",false}};
    return m_generationStop=std::make_shared<std::atomic_bool>(false);
}
void Editor::cancelTerrainGeneration() {
    if(m_generationStop && m_terrainJob["progress"].toInt()<97) {
        m_generationStop->store(true);
        m_terrainJob["cancel_requested"]=true;
    }
}
void Editor::generateTerrain(const QString &id,const QVariantMap &graph,int style,int edge) {
    if (commandBusy() || generatingTerrain()) return;
    wb::TerrainInstance source;
    if (id.isEmpty()) {
        source.id="heightmap-"+QUuid::createUuid().toString(QUuid::Id128);
        source.name=style==3?"峡谷与雪岭":style==2?"赤岩峡谷":"雪岭河谷";
        if (style>=4 && style<=6) {
            source.name=style==4?"起伏丘陵":style==5?"独立山体":"河谷下切";
            source.blend=style==5?4:1;
            source.low=style==5?32:0;
            source.high=style==5?192:style==4?36:24;
            source.inverted=style==6;
            source.feather=0;
        }
        if (style>=7 && style<=10) {
            source.name=QStringList{"大陆架","破碎群岛","玄武岩台地","熔岩裂谷"}.at(style-7);
            source.low=std::clamp(m_world.seaLevel-48,-63,220);
            source.high=std::clamp(m_world.seaLevel+96,source.low+1,318);
        }
        source.sourceName="Worldbench";
        source.libraryOnly=true;
        source.width=source.depth=512;
        if (style<4) {source.low=48;source.high=202;}
        source.x=source.z=-256;
    } else {
        for (auto &t:m_world.heights.instances) if (t.id==id) source=t;
        if (!source.image) return;
        if(source.tiled() && source.tile.group!=id){emit failure("请从首片构建整幅地形");return;}
    }
    auto recipe=style?wb::terrainRecipe(source,style):QJsonObject::fromVariantMap(graph);
    const auto revision=m_revision;
    auto stop=startTerrainJob("terrain",source.id);
    if(m_reliefStop)m_reliefStop->store(true);
    emit generationChanged();
    emit terrainBuildProgress(0,"检查地形图与输入");
    using Result=std::pair<wb::TerrainInstance,QString>;
    auto *job=new QFutureWatcher<Result>(this);
    connect(job,&QFutureWatcher<Result>::finished,this,[this,job,source,id,revision,stop,scene=activeSceneId()]{
        job->deleteLater();
        if(m_generationStop!=stop)return;
        auto finish=[&](bool ok,QString message) {
            m_generationStop.reset();
            emit generationChanged();
            emit terrainBuildFinished(ok,message);
        };
        if(stop->load()){finish(false,"已取消，保留上次构建");return;}
        auto result=job->result();
        if (!result.second.isEmpty()) {finish(false,result.second);return;}
        if (m_revision!=revision || scene!=activeSceneId() || commandBusy()) {finish(false,"工程已改变，已丢弃过期结果");return;}
        emit terrainBuildProgress(97,"验证资产并更新地形");
        auto next=m_world.heights.instances;
        if (id.isEmpty()) next.push_back(result.first);
        else {
            auto found=std::find(next.begin(),next.end(),source);
            if (found==next.end()) {finish(false,"地形已移除");return;}
            if(source.tiled()) {
                QString issue;
                if(!wb::publishTerrainTiles(next,result.first,issue)){finish(false,issue);return;}
            } else *found=result.first;
            // Source builds only change the reusable card. Each placement opts
            // into upgrades through the same command as a manual restore.
        }
        commitTerrain(std::move(next),"地形生成完成",id.isEmpty()?source.id:QString{});
        for (auto &t:m_world.heights.instances) if (t.id==source.id && t.recipe==result.first.recipe &&
            t.draft.isEmpty() && t.builtScale==result.first.builtScale && t.image && *t.image==*result.first.image) {
            finish(true,QString("构建完成 · %1 × %2").arg(t.image->width).arg(t.image->depth));
            if (id.isEmpty()) {setSelectedNode(source.id); emit terrainCreated(source.id);}
            return;
        }
        finish(false,"地形提交失败，已保留原结果");
    });
    auto report=[owner=QPointer<Editor>(this),stop](int percent,QString text) {
        QMetaObject::invokeMethod(QCoreApplication::instance(),[stop,percent,text,owner]{
            if(owner && owner->m_generationStop==stop && !stop->load())emit owner->terrainBuildProgress(percent,text);
        },Qt::QueuedConnection);
    };
    job->setFuture(QtConcurrent::run([source,recipe,stop,edge,report,sea=m_world.seaLevel,limit=terrainMemoryBytes()]() mutable -> Result {
        QString error;
        try {
            if (!wb::bakeTerrain(source,recipe,error,*stop,edge,report,sea,limit) && error.isEmpty()) error="生成已中止";
        } catch (const std::exception &e) {error=QString::fromUtf8(e.what());}
        return {source,error};
    }));
}
bool Editor::exportTerrainImage(const QString &id,const QUrl &url) {
    for (auto &t:m_world.heights.instances) if (t.id==id && t.image && url.isLocalFile()) {
        if(t.scalePending(m_world.seaLevel)) {
            emit failure("地形尺度待构建，请先在地形编辑器中构建再导出");
            return false;
        }
        auto &data=*t.image;
        QImage image(data.width,data.depth,QImage::Format_Grayscale16);
        if (image.isNull()) break;
        for (int z=0;z<data.depth;++z)
            std::copy_n(data.values.data()+z*data.width,data.width,reinterpret_cast<quint16*>(image.scanLine(z)));
        QSaveFile file(url.toLocalFile());
        if (file.open(QIODevice::WriteOnly) && image.save(&file,"PNG") && file.commit()) return true;
    }
    emit failure("高度图导出失败");return false;
}

void Editor::chooseTerrainBitmap(const QString &id,const QString &node,const QUrl &file,bool embed) {
    if(commandBusy()||generatingTerrain()||!file.isLocalFile())return;
    auto graph=terrainGraph(id);
    const auto revision=m_revision;
    using Result=std::pair<QString,QString>;
    auto *watch=new QFutureWatcher<Result>(this);
    connect(watch,&QFutureWatcherBase::finished,this,[this,watch,id,node,graph,revision]{
        watch->deleteLater();
        const auto [token,error]=watch->result();
        if(token.isEmpty()){emit failure(error);return;}
        if(revision!=m_revision||graph!=terrainGraph(id)) {emit failure("地形图已变化，请重新选择图片");return;}
        auto g=QJsonObject::fromVariantMap(graph);
        auto nodes=g["nodes"].toArray();
        for(int i=0;i<nodes.size();++i) {
            auto n=nodes.at(i).toObject();
            if(n["id"]!=node||n["type"]!="image_input")continue;
            auto params=n["parameters"].toObject();
            params["bitmap"]=token;
            n["parameters"]=params;nodes[i]=n;g["nodes"]=nodes;
            stageTerrain(id,g.toVariantMap());
            return;
        }
    });
    watch->setFuture(QtConcurrent::run([path=file.toLocalFile(),embed]() -> Result {
        try {
            QString error;
            auto token=wb::terrain::bindBitmap(path,error,embed);
            return {token,error};
        } catch(const std::exception &e){return {{},QString::fromUtf8(e.what())};}
    }));
}
void Editor::exportTerrainBitmap(const QString &id,const QString &node,const QUrl &file,int mode) {
    if(generatingTerrain()||!file.isLocalFile())return;
    for(auto &t:m_world.heights.instances)if(t.id==id && t.image) {
        auto stop=startTerrainJob("bitmap",id);
        emit generationChanged();
        emit terrainBuildProgress(0,"正在导出节点结果");
        auto *watch=new QFutureWatcher<QString>(this);
        connect(watch,&QFutureWatcherBase::finished,this,[this,watch,stop]{
            watch->deleteLater();
            if(stop!=m_generationStop)return;
            m_generationStop.reset();
            emit generationChanged();
            const auto error=watch->result();
            emit terrainBuildFinished(error.isEmpty(),error.isEmpty()?"节点结果已导出":error);
        });
        watch->setFuture(QtConcurrent::run([source=t,node,mode,path=file.toLocalFile(),stop,sea=m_world.seaLevel]() -> QString {
            try {
                QString error;
                auto g=source.draft.isEmpty()?wb::terrainRecipe(source):source.draft;
                if(mode==4||mode==5||mode==6) {
                    if(!path.endsWith(mode==4?".obj":mode==5?".pfm":".schem",Qt::CaseInsensitive))return "请使用所选格式的扩展名";
                    return wb::exportTerrainVector(source,g,node,sea,*stop,path);
                }
                if(mode==3) {
                    // Stage beside the destination. Only a complete and
                    // uncancelled set becomes visible under its final name.
                    const QDir parent(path);
                    QTemporaryDir temp(parent.filePath(".wb-XXXXXX"));
                    if(!temp.isValid())return "无法创建临时文件夹";
                    int index=0;
                    for(const QJsonValue entry:g["nodes"].toArray()) {
                        if(stop->load())return "已取消导出";
                        const auto type=entry["type"].toString();
                        if(!type.startsWith("output_"))continue;
                        const auto target=entry["id"].toString();
                        auto image=wb::terrainBitmap(source,g,target,sea,*stop,error,type=="output_albedo"?0:1);
                        if(!error.isEmpty())return error;
                        if(image.isNull() || !image.save(temp.filePath(QString("%1-%2.png").arg(++index,2,10,QChar('0')).arg(type))))
                            return "导出地形通道失败";
                    }
                    if(stop->load())return "已取消导出";
                    if(!index || !QDir().rename(temp.path(),parent.filePath("Worldbench-"+QFileInfo(temp.path()).fileName().mid(4))))
                        return "无法保存通道文件夹";
                    temp.setAutoRemove(false);
                    return {};
                }
                auto image=wb::terrainBitmap(source,g,node,sea,*stop,error,mode);
                if(!error.isEmpty())return error;
                if(stop->load())return "已取消导出";
                QSaveFile output(path);
                if(image.isNull()||!output.open(QIODevice::WriteOnly)||!image.save(&output,"PNG"))
                    return "导出 PNG 失败，请检查节点与保存位置";
                if(stop->load())return "已取消导出";
                if(!output.commit())return output.errorString();
                return {};
            } catch(const std::exception &e){return QString::fromUtf8(e.what());}
        }));
        return;
    }
}
