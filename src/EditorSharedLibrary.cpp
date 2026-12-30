#include "Editor.h"
#include "Viewport.h"
#include <QQuickItemGrabResult>
#include <QBuffer>
#include <QCryptographicHash>
#include <QTimer>
#include <QQuickWindow>
#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QEventLoop>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QtConcurrent>
#include <algorithm>

namespace {
bool sameLibraryContent(wb::World a, const wb::World &b) {
    // Disk names may change independently of stable asset identities.
    auto names = [](auto &left, const auto &right) {
        for (auto &item : left)
            for (const auto &other : right)
                if (item.id == other.id)
                    item.name = other.name;
    };
    names(a.creation.assets, b.creation.assets);
    names(a.creation.graphs, b.creation.graphs);
    names(a.creation.mappings, b.creation.mappings);
    names(a.creation.riverProfiles, b.creation.riverProfiles);
    names(a.creation.pcgAssets, b.creation.pcgAssets);
    names(a.heights.instances, b.heights.instances);
    return a.creation == b.creation && a.heights.instances == b.heights.instances;
}
} // namespace
void Editor::initializeSharedLibrary() {
    m_libraryRetry.setSingleShot(true);
    m_libraryRetry.setInterval(450);
    connect(&m_libraryRetry, &QTimer::timeout, this, &Editor::requestLibraryRefresh);
    QSettings settings;
    // Tests never share the installation's catalog, including test Editors
    // created for previews. Production uses the root requested by the user.
    const bool test = QCoreApplication::applicationName() != "Worldbench" ||
                      QCoreApplication::arguments().contains("--automation-test");
    const auto fallback = QDir(QFileInfo(settings.fileName()).absolutePath()).filePath("WorldbenchLibrary");
    m_sharedLibraryPath =
        settings
            .value("library/path",
                   test ? fallback
                        : QDir(QCoreApplication::applicationDirPath()).filePath("WorldbenchLibrary"))
            .toString();
    m_globalLibraryPath = m_sharedLibraryPath;
    wb::SharedLibrary store(m_sharedLibraryPath);
    QString error;
    if (store.read(error))
        m_sharedCatalog = store.catalog;
    else
        m_status = error;
    checkLibraryLocation();
}
bool Editor::checkLibraryLocation() {
    QString error;
    const bool needed = !wb::SharedLibrary(m_globalLibraryPath).writable(error);
    if (needed != m_libraryNeedsSetup) {
        m_libraryNeedsSetup = needed;
        emit changed();
    }
    return !needed;
}
QStringList Editor::libraryFolders() const {
    QStringList result;
    if (!m_inspectionOnly)
        for (const auto value : m_sharedCatalog["folders"].toArray())
            if (!result.contains(value.toString()))
                result.append(value.toString());
    result.sort(Qt::CaseInsensitive);
    return result;
}
void Editor::applyLibraryCatalog(const QJsonObject &catalog) {
    m_sharedCatalog = catalog;
    ++m_revision;
    m_libraryRevision = 0;
    emit changed();
}

void Editor::requestLibraryRefresh() {
    m_libraryRetry.stop();
    if (m_libraryScanning) {
        m_libraryRescan = true;
        return;
    }
    if (commandBusy() || exportBusy()) {
        m_libraryRetry.start();
        return;
    }

    // The directory walk hashes every asset. Keep both I/O and comparison off
    // the UI thread. Workers own their inputs and may outlive the editor.
    struct Scan {
        QJsonObject catalog;
        QString error;
    };
    m_libraryScanning = true;
    const auto path = m_sharedLibraryPath;
    const auto revision = m_revision;
    const auto epoch = m_libraryRefreshEpoch;
    auto *watcher = new QFutureWatcher<Scan>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, path, revision, epoch] {
        watcher->deleteLater();
        m_libraryScanning = false;
        if (m_libraryRescan) {
            m_libraryRescan = false;
            m_libraryRetry.start();
            return;
        }
        if (epoch != m_libraryRefreshEpoch || path != m_sharedLibraryPath)
            return;
        const auto result = watcher->result();
        if (result.catalog.isEmpty() && result.error.isEmpty())
            return;
        if (revision != m_revision || commandBusy() || exportBusy()) {
            m_libraryRetry.start();
            return;
        }
        if (!result.error.isEmpty()) {
            // A file may still be copying. Keep the last usable catalog and
            // avoid opening a modal dialog on return to the window.
            m_status = "资产库自动刷新失败，请稍后手动刷新。 " + result.error;
            emit changed();
            return;
        }
        applyLibraryCatalog(result.catalog);
    });
    watcher->setFuture(QtConcurrent::run([path, previous = m_sharedCatalog] {
        Scan result;
        wb::SharedLibrary store(path);
        if (store.read(result.error) && store.catalog != previous)
            result.catalog = store.catalog;
        return result;
    }));
}

bool Editor::refreshLibrary() {
    if (commandBusy() || exportBusy())
        return false;
    // Explicit GUI/MCP refreshes must observe disk state before returning.
    ++m_libraryRefreshEpoch;
    m_libraryRetry.stop();
    m_libraryRescan = false;
    wb::SharedLibrary store(m_sharedLibraryPath);
    QString error;
    if (!store.read(error)) {
        emit failure(error);
        return false;
    }
    if (m_sharedCatalog != store.catalog)
        applyLibraryCatalog(store.catalog);
    return true;
}
bool Editor::setLibraryPath(const QUrl &directory) {
    if (!directory.isLocalFile() || commandBusy() || exportBusy())
        return false;
    const auto path = QDir::cleanPath(wb::ProjectSession::canonicalPath(directory.toLocalFile()));
    const auto current = QDir::cleanPath(m_globalLibraryPath);
    const bool wasProject = libraryScope() == "project";
    if (path.compare(current, Qt::CaseInsensitive) == 0)
        return checkLibraryLocation();
    const auto runtime = QDir::cleanPath(QCoreApplication::applicationDirPath());
    if (path == QDir(path).rootPath() || path.compare(runtime, Qt::CaseInsensitive) == 0 ||
        (path.startsWith(runtime + '/', Qt::CaseInsensitive) &&
         path.compare(runtime + "/WorldbenchLibrary", Qt::CaseInsensitive) != 0) ||
        path.startsWith(current + '/', Qt::CaseInsensitive) ||
        current.startsWith(path + '/', Qt::CaseInsensitive)) {
        emit failure("请选择专用资产库文件夹，不能使用磁盘根目录、程序文件目录或原库的父子目录");
        return false;
    }
    if (!wasProject && !flushTerrainDrafts()) return false;
    wb::SharedLibrary source(current), destination(path);
    QString error;
    m_heightmapLoading = true;
    m_status = "正在复制并校验共享资产库…";
    emit changed();
    QFutureWatcher<bool> watcher;
    QEventLoop loop;
    connect(&watcher, &QFutureWatcherBase::finished, &loop, &QEventLoop::quit);
    watcher.setFuture(QtConcurrent::run([&] {
        // A non-directory default can never contain a library; allow initial setup elsewhere.
        if (QFileInfo(current).isFile())
            return destination.begin(error) && destination.commit(error);
        return source.copyTo(destination, error);
    }));
    loop.exec();
    m_heightmapLoading = false;
    if (!watcher.result()) {
        emit failure(error);
        emit changed();
        return false;
    }
    QSettings settings;
    const auto previousPath = settings.value("library/path");
    settings.setValue("library/path", path);
    settings.sync();
    if (settings.status() != QSettings::NoError) {
        if (previousPath.isValid())
            settings.setValue("library/path", previousPath);
        else
            settings.remove("library/path");
        emit failure("位置设置保存失败，原资产库仍在使用");
        emit changed();
        return false;
    }
    m_globalLibraryPath = path;
    if (!wasProject)
        m_sharedLibraryPath = path;
    m_libraryNeedsSetup = false;
    ++m_revision;
    if (!wasProject)
        m_sharedCatalog = destination.catalog;
    m_libraryRevision = 0;
    m_status = "资产库已复制并切换至 " + path + "；原目录保留，可核对后手动清理";
    emit changed();
    return true;
}
#include "EditorTerrainAssets.inc"

wb::World Editor::libraryPayload(const wb::World &source, const QString &id) {
    wb::WorldOptions options;
    options.width = options.depth = 32;
    options.flat = true;
    auto result = wb::World::create(options);
    auto &state = result.creation;
    QStringList assets;
    const wb::PcgGraph *graph = wb::libraryGraph(source.creation, id);
    if (graph) {
        state.graphs.push_back(*graph);
        assets = wb::scatterReferences(*graph);
    }
    const auto mappings=graph?wb::mappingReferences(*graph):QStringList{};
    for(const auto &m:source.creation.mappings)
        if(m.id==id || mappings.contains(m.id))state.mappings.push_back(m);
    for (const auto &p:source.creation.riverProfiles)
        if (p.id==id) state.riverProfiles.push_back(p);
    for (const auto &value : source.creation.pcgAssets)
        if (value.id == id)
            state.pcgAssets.push_back(value);
    for (const auto &value : source.creation.assets)
        if (value.id == id || assets.contains(value.id)) {
            state.assets.push_back(value);
            for (const auto &marker : source.creation.caveMarkers)
                if (marker.assetId == value.id)
                    state.caveMarkers.push_back(marker);
        }
    for (auto value : source.heights.instances)
        if (value.id == id) {
            value.libraryOnly = true;
            value.librarySourceId.clear();
            if(value.edits && !value.edits->cells.empty()) result.palette=source.palette;
            value.sourceVersion.clear();
            value.localBaseline.clear();
            value.boundVolumes.clear();
            result.heights.instances.push_back(value);
        }
    return result;
}
QJsonObject Editor::libraryRow(const wb::World &world, const QString &id) {
    QJsonObject row{{"id", id}, {"folder", world.creation.assetFolders.value(id)}};
    auto fill = [&](const QString &name, const QString &kind, const QString &collection, int w, int h,
                    int d) {
        row["name"] = name;
        row["kind"] = kind;
        row["collection"] = collection;
        row["width"] = w;
        row["height"] = h;
        row["depth"] = d;
    };
    for (const auto &a : world.creation.assets)
        if (a.id == id)
            fill(a.name, a.isOpen() ? "open" : "closed", "assets", a.width, a.height, a.depth);
    for (const auto &g : world.creation.graphs)
        if (g.id == id)
            fill(g.name, g.surfaceMaterial ? "material" : "graph", "graphs", 64, 64, 64);
    for(const auto &m:world.creation.mappings)
        if(m.id==id)fill(m.name,"mapping","mappings",m.parameters["candidates"].toArray().size(),1,1);
    for (const auto &p:world.creation.riverProfiles)
        if (p.id==id) fill(p.name,"riverProfile","riverProfiles",p.width,p.depth,1);
    for (const auto &a : world.creation.pcgAssets)
        if (a.id == id) {
            const auto size = a.volume.max - a.volume.min;
            const auto *g = wb::libraryGraph(world.creation, a.id);
            fill(a.name, g && g->surfaceMaterial ? "materialRange" : "range", "pcgAssets", int(size.x()),
                 int(size.y()), int(size.z()));
        }
    for (const auto &t : world.heights.instances)
        if (t.id == id)
            fill(t.name, "terrain", "terrains", t.width, t.high - t.low, t.depth);
    return row.contains("name") ? row : QJsonObject{};
}
bool Editor::publishLibraryChanges(const wb::World &before, const wb::World &after, QString &error,
                                   bool migrate, const QString &undoTerrainId) {
    if (m_inspectionOnly)
        return true;
    QStringList ids, removedIds, createdIds;
    auto changed = [&](const auto &old, const auto &next) {
        for (const auto &a : next) {
            const auto found =
                std::find_if(old.begin(), old.end(), [&](const auto &b) { return a.id == b.id; });
            if (migrate || found == old.end() || *found != a)
                ids.append(a.id);
        }
    };
    auto removed = [&](const auto &old, const auto &next) {
        if (migrate)
            return;
        for (const auto &a : old)
            if (m_ownedLibraryIds.contains(a.id) &&
                std::none_of(next.begin(), next.end(), [&](const auto &b) { return a.id == b.id; }))
                removedIds.append(a.id);
    };
    // Only the exact creation command owns a new terrain card. Unloading
    // its cache or removing an instance must keep the shared source on disk.
    if(!undoTerrainId.isEmpty() && m_ownedLibraryIds.contains(undoTerrainId) &&
        std::none_of(after.heights.instances.begin(),after.heights.instances.end(),
            [&](const auto &t){return t.id==undoTerrainId||t.librarySourceId==undoTerrainId;}))
        removedIds.append(undoTerrainId);
    removed(before.creation.assets, after.creation.assets);
    removed(before.creation.graphs, after.creation.graphs);
    removed(before.creation.pcgAssets, after.creation.pcgAssets);
    removed(before.creation.mappings, after.creation.mappings);
    removed(before.creation.riverProfiles, after.creation.riverProfiles);
    changed(before.creation.assets, after.creation.assets);
    changed(before.creation.graphs, after.creation.graphs);
    changed(before.creation.pcgAssets, after.creation.pcgAssets);
    changed(before.creation.mappings, after.creation.mappings);
    changed(before.creation.riverProfiles, after.creation.riverProfiles);
    if (before.creation.caveMarkers != after.creation.caveMarkers) {
        // A marker is serialized only in its owning structure. Avoid rewriting
        // unrelated records or conflicting with their versions in other windows.
        auto byOwner = [](const auto &markers) {
            QHash<QString, std::vector<wb::CaveMarker>> grouped;
            for (const auto &marker : markers) grouped[marker.assetId].push_back(marker);
            return grouped;
        };
        const auto old = byOwner(before.creation.caveMarkers);
        const auto current = byOwner(after.creation.caveMarkers);
        for (const auto &a : after.creation.assets)
            if ((old.contains(a.id) || current.contains(a.id)) && old.value(a.id) != current.value(a.id) &&
                !ids.contains(a.id))
                ids.append(a.id);
    }
    for (const auto &t : after.heights.instances) {
        // Linked tiles are scene views of a single bake, never new library cards.
        if (t.tiled() || !t.librarySourceId.isEmpty())
            continue;
        // Restoring a legacy directly imported scene instance must not rewrite
        // its independently stored source asset (which can be a newer version).
        if (!t.libraryOnly && m_sharedCatalog["entries"].toObject().contains(t.id))
            continue;
        const auto old = std::find_if(before.heights.instances.begin(), before.heights.instances.end(),
                                      [&](const auto &a) { return a.id == t.id; });
        if (migrate || old == before.heights.instances.end() || (t.libraryOnly && *old != t))
            ids.append(t.id);
    }
    if (ids.isEmpty() && removedIds.isEmpty())
        return true;
    wb::SharedLibrary store(m_sharedLibraryPath);
    if (!store.begin(error))
        return false;
    for (const auto &id : removedIds) {
        auto entries = store.entries();
        if (entries[id].toObject()["record"].toString() != m_loadedLibraryVersions.value(id)) {
            error = "资产已被其他窗口修改，不能撤销其创建：" + id;
            return false;
        }
        entries.remove(id);
        store.catalog["entries"] = entries;
    }
    for (const auto &id : ids) {
        if (store.catalog["removed"].toArray().contains(id))
            continue;
        const auto existing = store.entries()[id].toObject();
        if (migrate && !existing.isEmpty())
            continue; // Old projects never overwrite a newer shared asset.
        if (!migrate && !existing.isEmpty() && m_loadedLibraryVersions.value(id).isEmpty()) {
            wb::World disk;
            if (!store.load(id, disk, error))
                return false;
            if (!sameLibraryContent(libraryPayload(before, id), disk)) {
                error = "当前工程与此资产库中的版本不同，未覆盖资产；请使用匹配的资产库或导入独立副本";
                return false;
            }
        }
        auto row = libraryRow(after, id);
        if (row.isEmpty())
            continue;
        if (row["collection"] != "assets") {
            auto oldGraph=wb::libraryGraph(before.creation,id), newGraph=wb::libraryGraph(after.creation,id);
            bool same=oldGraph && newGraph && oldGraph->connections==newGraph->connections &&
                oldGraph->nodes.size()==newGraph->nodes.size() && !existing["thumbnail"].toString().isEmpty();
            for (size_t k=0;same && k<oldGraph->nodes.size();++k) {
                auto oldNode=oldGraph->nodes[k], newNode=newGraph->nodes[k];
                for (auto key:{"uiX","uiY"}) {
                    oldNode.parameters.remove(key); newNode.parameters.remove(key);
                }
                same=oldNode==newNode;
            }
            row["thumbnail"] = same ? existing["thumbnail"].toString() : renderLibraryThumbnail(after, id);
        }
        if (!existing.isEmpty()) {
            row["folder"] = existing["folder"];
            row["name"] = existing["name"];
        }
        const auto expected = m_loadedLibraryVersions.value(
            id, m_sharedCatalog["entries"].toObject()[id].toObject()["record"].toString());
        const auto snapshot=libraryPayload(after,id);
        if(!snapshot.heights.instances.empty())
            row["terrainVersion"]=terrainAssetDigest(snapshot.heights.instances.front());
        if (!store.put(row, snapshot, expected, error))
            return false;
        if (!migrate && existing.isEmpty())
            createdIds.append(id);
    }
    auto folders = store.catalog["folders"].toArray();
    for (const auto &f : after.creation.folders)
        if (!folders.contains(f))
            folders.append(f);
    store.catalog["folders"] = folders;
    if (!store.commit(error))
        return false;
    m_sharedCatalog = store.catalog;
    m_libraryRevision = 0;
    for (const auto &id : ids + removedIds)
        m_loadedLibraryVersions[id] = store.entries()[id].toObject()["record"].toString();
    if (!migrate)
        for (const auto &id : ids)
            if (store.entries().contains(id)) m_savedTerrainDrafts.remove(id);
    for(const auto &id:removedIds)m_savedTerrainDrafts.remove(id);
    for (const auto &id : createdIds)
        m_ownedLibraryIds.insert(id);
    return true;
}
void Editor::setSelectedLibraryAsset(const QString &id) {
    if (id == m_selectedLibraryAsset || (!id.isEmpty() && !m_sharedCatalog["entries"].toObject().contains(id)))
        return;
    m_selectedLibraryAsset = id;
    emit librarySelectionChanged();
}

bool Editor::locateReferenceAsset(const QString &id, bool preferProject) {
    if (id.isEmpty() || commandBusy() || exportBusy()) return false;
    // Only switch libraries when the target actually exists there. Project
    // copies and shared originals can have the same id but different content.
    const auto other = libraryScope() == "shared" ? QStringLiteral("project") : QStringLiteral("shared");
    const auto path = other == "project" ? m_projectContentPath : m_globalLibraryPath;
    const bool inCurrent = m_sharedCatalog["entries"].toObject().contains(id);
    if (!path.isEmpty() && (!inCurrent || (preferProject && other == "project"))) {
        wb::SharedLibrary candidate(path);
        QString error;
        if (!candidate.read(error)) {
            emit failure(error);
            return false;
        }
        if (candidate.entries().contains(id)) {
            setLibraryScope(other);
            if (libraryScope() != other) return false;
        }
    }
    if (!m_sharedCatalog["entries"].toObject().contains(id)) {
        emit failure("资产库中找不到此引用。它可能是工程内嵌的副本，或原文件已移除。");
        return false;
    }
    emit assetLocationRequested(id);
    return true;
}

bool Editor::prepareReferenceAsset(const QString &id, const QString &collection, const QString &kind) {
    if (id.isEmpty() || commandBusy() || exportBusy()) return false;
    const auto row = m_sharedCatalog["entries"].toObject()[id].toObject();
    if (row["collection"].toString() != collection || (!kind.isEmpty() && row["kind"].toString() != kind))
        return false;
    // Match drag-and-drop semantics. Reject conflicting project copies and
    // verify the loaded revision before emitting a field edit.
    if (!m_projectContentPath.isEmpty() && libraryScope() == "shared" && !copyLibraryAsset(id, "project"))
        return false;
    return prepareLibraryAsset(id);
}

bool Editor::prepareLibraryAsset(const QString &id) {
    if (commandBusy() || exportBusy())
        return false;
    const auto entries = m_sharedCatalog["entries"].toObject();
    if (!entries.contains(id))
        return !libraryRow(m_world, id).isEmpty();
    if (!libraryRow(m_world, id).isEmpty()) {
        const auto loaded = m_loadedLibraryVersions.value(id);
        if (!loaded.isEmpty() && loaded != entries[id].toObject()["record"].toString()) {
            emit failure("资产在磁盘上已改变；当前工程保留已加载版本。请保存工程后重开以载入新版本。");
            return false;
        }
        if (loaded.isEmpty()) {
            wb::SharedLibrary disk(m_sharedLibraryPath);
            QString error;
            wb::World payload;
            if (!disk.read(error) || !disk.load(id, payload, error)) {
                emit failure(error);
                return false;
            }
            if (!sameLibraryContent(libraryPayload(m_world, id), payload)) {
                emit failure(m_projectContentPath.isEmpty()
                    ? "工程与共享库版本不同，请使用文件菜单中的另存为目录项目，保留当前工程资产"
                    : "当前资产与项目内的副本不同，已保留两份内容。请检查资产来源");
                return false;
            }
            m_loadedLibraryVersions[id] = disk.entries()[id].toObject()["record"].toString();
        }
        return true;
    }
    wb::SharedLibrary store(m_sharedLibraryPath);
    QString error;
    wb::World payload;
    if (!store.read(error) || !store.load(id, payload, error)) {
        emit failure(error);
        return false;
    }
    auto candidate = m_world;
    auto merge = [](auto &to, const auto &from) {
        for (const auto &a : from)
            if (std::none_of(to.begin(), to.end(), [&](const auto &b) { return a.id == b.id; }))
                to.push_back(a);
    };
    if (!payload.heights.instances.empty())
        std::erase_if(candidate.heights.instances,
                      [&](const auto &t) { return t.libraryOnly && t.id != id && !m_savedTerrainDrafts.contains(t.id); });
    merge(candidate.creation.assets, payload.creation.assets);
    merge(candidate.creation.graphs, payload.creation.graphs);
    merge(candidate.creation.pcgAssets, payload.creation.pcgAssets);
    merge(candidate.creation.riverProfiles, payload.creation.riverProfiles);
    // A graph can carry an older snapshot. Resolve its dependencies against
    // the project before placing it in a new scene, without replacing local edits.
    QHash<QString,QString> loadedMappings;
    for(const auto &graph:payload.creation.graphs)for(const auto &ref:wb::mappingReferences(graph)) {
        if(wb::colorMapping(candidate.creation,ref))continue;
        if(store.entries().value(ref).toObject().value("kind")=="mapping") {
            wb::World source;
            if(!store.load(ref,source,error)){emit failure(error);return false;}
            merge(candidate.creation.mappings,source.creation.mappings);
            loadedMappings[ref]=store.entries().value(ref).toObject().value("record").toString();
        }
    }
    merge(candidate.creation.mappings,payload.creation.mappings);
    wb::resolveMappings(candidate.creation);
    merge(candidate.creation.caveMarkers, payload.creation.caveMarkers);
    for(const auto &t:payload.heights.instances)
        if(!checkSculptPalette(t,payload,candidate,error)){emit failure(error);return false;}
    merge(candidate.heights.instances, payload.heights.instances);
    if (!wb::validateCreation(candidate.creation, error) ||
        !wb::validateTerrain(candidate.heights.instances, error)) {
        emit failure(error);
        return false;
    }
    m_world = std::move(candidate);
    m_loadedLibraryVersions.insert(loadedMappings);
    m_loadedLibraryVersions[id] = store.entries()[id].toObject()["record"].toString();
    ++m_revision;
    m_libraryRevision = 0;
    emit changed();
    return true;
}
bool Editor::writeLibraryMetadata(const QString &id, const QString &key, const QString &value) {
    if (commandBusy() || exportBusy())
        return false;
    wb::SharedLibrary store(m_sharedLibraryPath);
    QString error;
    if (!store.begin(error)) {
        emit failure(error);
        return false;
    }
    auto entries = store.entries();
    auto row = entries[id].toObject();
    if (row.isEmpty())
        return false;
    if (key == "folder" && !value.isEmpty() && !store.catalog["folders"].toArray().contains(value))
        return false;
    row[key] = value;
    entries[id] = row;
    store.catalog["entries"] = entries;
    if (!store.commit(error)) {
        emit failure(error);
        return false;
    }
    if (key == "name") {
        for (auto &a : m_world.creation.assets)
            if (a.id == id)
                a.name = value;
        for (auto &a : m_world.creation.graphs)
            if (a.id == id)
                a.name = value;
        for(auto &m:m_world.creation.mappings)if(m.id==id)m.name=value;
        for (auto &a : m_world.creation.riverProfiles)
            if (a.id == id) a.name = value;
        for (auto &a : m_world.creation.pcgAssets)
            if (a.id == id)
                a.name = value;
        for (auto &a : m_world.heights.instances)
            if (a.id == id && a.libraryOnly)
                a.name = value;
    }
    m_sharedCatalog = store.catalog;
    m_libraryRevision = 0;
    ++m_revision;
    emit changed();
    return true;
}
bool Editor::removeLibraryAsset(const QString &id) {
    if (commandBusy() || exportBusy())
        return false;
    if (libraryScope()=="project" && m_sharedCatalog["entries"].toObject()[id].toObject()["kind"]=="mapping") {
        const auto reason=libraryDeleteReason(id);
        if (!reason.isEmpty()) { emit failure(reason); return false; }
        if (m_parameterStart || !prepareLibraryAsset(id)) return false;
        auto next=m_world.creation;
        if (!std::erase_if(next.mappings,[&](const auto &m){return m.id==id;})) return false;
        next.assetFolders.remove(id);
        // Use the normal version-checked asset transaction for deletion and
        // its inverse, even when this session did not create the mapping.
        const bool owned=m_ownedLibraryIds.contains(id);
        m_ownedLibraryIds.insert(id);
        const bool ok=commitCreation(std::move(next),"删除颜色映射");
        if (!ok && !owned) m_ownedLibraryIds.remove(id);
        return ok;
    }
    wb::SharedLibrary store(m_sharedLibraryPath);
    QString error;
    if (!store.begin(error)) {
        emit failure(error);
        return false;
    }
    const auto reason = libraryDeleteReason(id);
    if (!reason.isEmpty()) {
        emit failure(reason);
        return false;
    }
    auto entries = store.entries();
    if (!entries.contains(id))
        return false;
    entries.remove(id);
    store.catalog["entries"] = entries;
    auto removed = store.catalog["removed"].toArray();
    if (!removed.contains(id))
        removed.append(id);
    store.catalog["removed"] = removed;
    if (!store.commit(error)) {
        emit failure(error);
        return false;
    }
    m_ownedLibraryIds.remove(id);
    m_savedTerrainDrafts.remove(id);
    m_sharedCatalog = store.catalog;
    m_libraryRevision = 0;
    ++m_revision;
    m_status = "已从共享库移除，已放置的工程实例保留";
    emit changed();
    return true;
}

QString Editor::libraryDeleteReason(const QString &id, const QString &folder) const {
    if (folder.isEmpty() && id.isEmpty())
        return "不能删除资产库根目录";
    if (libraryScope() != "project")
        return {};
    QSet<QString> ids;
    const auto entries = m_sharedCatalog["entries"].toObject();
    for (auto it = entries.begin(); it != entries.end(); ++it) {
        auto f = it.value().toObject()["folder"].toString();
        if (it.key() == id || (!folder.isEmpty() && (f == folder || f.startsWith(folder + '/'))))
            ids.insert(it.key());
    }
    QString reason;
    if (sceneUse(ids,nullptr,reason)) return reason;
    if (!folder.isEmpty()) for (const auto &item:projectScenes()) {
        const auto path=item.toMap()["folder"].toString();
        if (path==folder || path.startsWith(folder+"/")) return "请先移出文件夹内的场景";
    }
    for (const auto &t : m_world.heights.instances)
        if (!t.libraryOnly && ids.contains(t.librarySourceId))
            return "当前场景正在使用这个目录内的地形资产，请先移除相应实例";
    for (const auto &node : m_world.creation.roadNodes)
        for (const auto *style : {&node.common,&node.settings})
            for (const auto &entry : style->assets)
                if (ids.contains(entry.assetId)) return "路网或道路节点保留的设置仍引用此结构，请先解除引用";
    for (const auto &n:m_world.creation.waterNodes)
        if (ids.contains(n.bedGraph) || ids.contains(n.shoreGraph) || ids.contains(n.profileId) ||
            ids.contains(n.alternate["profileId"].toString()) || ids.contains(n.alternate["bedGraph"].toString()) ||
            ids.contains(n.alternate["shoreGraph"].toString()))
            return "水系或节点保留的设置仍引用此资产，请先解除引用";
    for (const auto &p : m_world.creation.presets)
        if (ids.contains(p.assetId))
            return "当前场景正在使用此结构资产，请先移除相应实例";
    for (const auto &v : m_world.creation.volumes) {
        if (ids.contains(v.graphId) || ids.contains(v.sourceId))
            return "当前场景正在使用此PCG资产，请先移除相应范围";
        if (const auto *graph = wb::libraryGraph(m_world.creation, v.graphId))
            for (const auto &dependency : wb::scatterReferences(*graph))
                if (ids.contains(dependency))
                    return "当前PCG范围正在使用此结构，请先移除相应范围或引用";
    }
    return {};
}
bool Editor::renameAssetFolder(const QString &from, const QString &to) {
    if (commandBusy() || exportBusy())
        return false;
    wb::SharedLibrary store(m_sharedLibraryPath);
    QString error;
    if (libraryScope()=="project") for(const auto &item:projectScenes()) {
        const auto folder=item.toMap()["folder"].toString();
        if (folder==from || folder.startsWith(from+"/")) {emit failure("请先移出文件夹内的场景");return false;}
    }
    if (!store.moveFolder(from, to, error)) {
        emit failure(error);
        return false;
    }
    return refreshLibrary();
}
bool Editor::revealLibraryPath(const QString &folder, const QString &id) {
    if (folder != "@trash" && !wb::SharedLibrary::validFolder(folder))
        return false;
    auto path = QDir(m_sharedLibraryPath).filePath(folder == "@trash" ? ".trash" : folder);
    if (folder == "@trash" && !QFileInfo::exists(path)) {
        m_status = "此资产库尚无回收内容";
        emit changed();
        return true;
    }
    if (!id.isEmpty()) {
        wb::SharedLibrary store(m_sharedLibraryPath);
        store.catalog = m_sharedCatalog;
        if (!store.entries().contains(id))
            return false;
        path = QFileInfo(store.assetPath(id)).absolutePath();
    }
    return QDesktopServices::openUrl(QUrl::fromLocalFile(path));
}
void Editor::setLibraryScope(const QString &scope) {
    if(m_structureEditor&&m_structureEditor->anyModified()){emit failure("请先保存或放弃建筑草稿，再切换素材库");return;}
    if (commandBusy() || exportBusy() || (scope != "shared" && scope != "project"))
        return;
    const auto path = scope == "shared" ? m_globalLibraryPath : m_projectContentPath;
    if (path.isEmpty() || path == m_sharedLibraryPath)
        return;
    if (!flushTerrainDrafts()) return;
    wb::SharedLibrary store(path);
    QString error;
    if (!store.read(error)) {
        emit failure(error);
        return;
    }
    m_sharedLibraryPath = path;
    m_sharedCatalog = store.catalog;
    m_libraryRevision = 0;
    ++m_revision;
    // A source editor never silently changes which library its edits are saved to.
    m_loadedLibraryVersions.clear();
    emit changed();
}
bool Editor::copyLibraryAsset(const QString &id, const QString &scope) {
    if (commandBusy() || exportBusy() || !flushTerrainDrafts())
        return false;
    auto path = scope == "project"  ? m_projectContentPath
                : scope == "shared" ? m_globalLibraryPath
                                    : QString{};
    if (path.isEmpty()) {
        emit failure("请先新建目录项目，或将当前工程另存为目录项目");
        return false;
    }
    if (path == m_sharedLibraryPath)
        return true;
    wb::SharedLibrary source(m_sharedLibraryPath), dest(path);
    QString error;
    wb::World payload;
    if (!source.read(error) || !source.load(id, payload, error) || !dest.begin(error)) {
        emit failure(error);
        return false;
    }
    auto row = source.entries()[id].toObject();
    auto existing = dest.entries()[id].toObject();
    if (!existing.isEmpty()) {
        // Each project keeps its own version. Do not overwrite it when browsing shared sources.
        wb::World own;
        if (!dest.load(id, own, error)) {
            emit failure(error);
            return false;
        }
        if (!sameLibraryContent(own, payload)) {
            emit failure("项目已有不同版本的此资产，请切换到项目资产使用已有版本；未覆盖文件");
            return false;
        }
        return true;
    }
    auto folders = dest.catalog["folders"].toArray();
    QString f;
    for (const auto &part : row["folder"].toString().split('/', Qt::SkipEmptyParts)) {
        f = f.isEmpty() ? part : f + '/' + part;
        if (!folders.contains(f))
            folders.append(f);
    }
    dest.catalog["folders"] = folders;
    if (!dest.put(row, payload, {}, error) || !dest.commit(error)) {
        emit failure(error);
        return false;
    }
    m_status = "已连同内嵌依赖复制资产，源文件保留";
    emit changed();
    return true;
}
QString Editor::defaultProjectsPath() const {
    return QSettings()
        .value("projects/parent", QDir(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation))
                                      .filePath("Worldbench Projects"))
        .toString();
}
namespace {
QString projectCover(const QString &path) {
    const auto key = QCryptographicHash::hash(path.toUtf8(), QCryptographicHash::Sha256).toHex();
    return QDir(QFileInfo(QSettings().fileName()).absolutePath()).filePath("ProjectCovers/" + key + ".jpg");
}
// Scene IDs come from the validated manifest. Avoid redirected cache directories.
QString sceneCover(const QString &root, const QString &id, bool create = false) {
    if (root.isEmpty() || id.isEmpty()) return {};
    QDir dir(root);
    for (const char *part : {"Saved", "SceneThumbnails"}) {
        const QFileInfo folder(dir.filePath(part));
        if (folder.isSymLink() || folder.isJunction() ||
            (!folder.isDir() && (!create || !dir.mkdir(part))) || !dir.cd(part)) return {};
    }
    const QFileInfo file(dir.filePath(id + ".jpg"));
    if (file.isSymLink() || file.isJunction() || (file.exists() && !file.isFile())) return {};
    return file.absoluteFilePath();
}
QString existingCover(const QString &root,const QString &id,const QString &scenePath) {
    const auto file=sceneCover(root,id);
    if (!file.isEmpty() && QFileInfo::exists(file)) return file;
    return projectCover(scenePath); // pre.1 cached covers, or standalone scenes
}
QString coverUrl(const QString &file,quint64 generation=0) {
    const QFileInfo info(file);
    if (!info.isFile() || info.size()<=0 || info.size()>2*1024*1024 || info.isSymLink()) return {};
    auto url=QUrl::fromLocalFile(file);
    url.setQuery(QStringLiteral("%1-%2-%3").arg(info.lastModified().toMSecsSinceEpoch())
                     .arg(info.size()).arg(generation));
    return url.toString();
}
bool writeCover(const QString &file,const QByteArray &jpeg) {
    if (file.isEmpty() || jpeg.isEmpty() || !QDir().mkpath(QFileInfo(file).absolutePath())) return false;
    QSaveFile cover(file);
    return cover.open(QIODevice::WriteOnly) && cover.write(jpeg)==jpeg.size() && cover.commit();
}
void copyCover(const QString &source,const QString &target) {
    if (source.isEmpty() || target.isEmpty() || QFileInfo::exists(target)) return;
    QFile image(source);
    if (QFileInfo(image).isSymLink() || !image.open(QIODevice::ReadOnly) ||
        image.size()<=0 || image.size()>2*1024*1024) return;
    const auto bytes=image.readAll();
    if (bytes.size()==image.size()) writeCover(target,bytes);
}
}

void Editor::captureProjectThumbnail(const QString &path) {
    m_pendingCoverCopies.clear();
    const auto ticket=++m_captureTicket;
    // Coalesce multiple saves in one event turn. Do not grab a previous
    // scene's GPU frame while a freshly loaded scene is still uploading.
    QTimer::singleShot(0,this,[this,path,ticket]{grabSavedScene(path,ticket,200);});
}

void Editor::grabSavedScene(const QString &path,quint64 ticket,int attempts) {
    if (ticket!=m_captureTicket || m_path!=path || !m_projectSession || m_state!=m_savedState) return;
    auto *view=qobject_cast<Viewport *>(m_cameraController.data());
    if (!view || !view->window() || !m_surfaceFailure.isEmpty() || view->renderMetrics()->uploadFailed.load())
        return;
    if (!view->isVisible() || !view->window()->isVisible() || view->width()<2 || view->height()<2 ||
        !m_scene || !m_scene->revision || m_scene->epoch!=m_epoch ||
        view->renderMetrics()->renderedMeshRevision.load()!=m_scene->revision || meshBusy()) {
        if (attempts>0) QTimer::singleShot(50,this,[this,path,ticket,attempts]{
            grabSavedScene(path,ticket,attempts-1);
        });
        return;
    }
    const QSize size=view->size().toSize().scaled(512,384,Qt::KeepAspectRatio);
    if (size.isEmpty()) return;
    m_projectGrab=view->grabToImage(size);
    if (!m_projectGrab) return;
    connect(m_projectGrab.data(),&QQuickItemGrabResult::ready,this,
            [this,path,ticket,grab=m_projectGrab.data()] {
        if (m_projectGrab.data()!=grab) return;
        QTimer::singleShot(0,this,[this,grab] {
            if (m_projectGrab.data()==grab) m_projectGrab.reset();
        });
        if (ticket!=m_captureTicket || m_path!=path || !m_projectSession || m_state!=m_savedState) return;
        const auto image=grab->image();
        QByteArray jpeg;
        QBuffer buffer(&jpeg);
        if (image.isNull() || !buffer.open(QIODevice::WriteOnly) || !image.save(&buffer,"JPEG",85)) return;
        const auto &book=m_sceneBook;
        const bool stored=!book.root.isEmpty() && writeCover(sceneCover(book.root,book.id,true),jpeg);
        if (!stored && !writeCover(projectCover(path),jpeg)) return;
        // A child's recent-project preview must not become a fallback for
        // the primary scene. The main and child images stay independent.
        if (!book.root.isEmpty()) {
            writeCover(projectCover(book.entry()+"#recent"),jpeg);
            m_sceneCoverVersions[book.id]=ticket;
            for (const auto &id:std::as_const(m_pendingCoverCopies)) {
                if (book.row(id).isEmpty()) continue;
                const auto file=sceneCover(book.root,id,true);
                if (!file.isEmpty() && !QFileInfo::exists(file) && writeCover(file,jpeg))
                    m_sceneCoverVersions[id]=ticket;
            }
            m_pendingCoverCopies.clear();
            emit projectScenesChanged();
        }
        emit changed();
    });
}

bool Editor::adoptProjectLibrary(const QString &path, const QString &projectRoot) {
    QFile marker(QFileInfo(path).dir().filePath(".worldbench-project.json"));
    QString contentPath;
    if (!projectRoot.isEmpty()) contentPath=QDir(projectRoot).filePath("Content");
    else if (marker.open(QIODevice::ReadOnly)) {
        auto meta = QJsonDocument::fromJson(marker.readAll()).object();
        if (meta["schema"] == 1 &&
            meta["project"].toString().compare(QFileInfo(path).fileName(), Qt::CaseInsensitive) == 0)
            contentPath = QFileInfo(path).dir().filePath("Content");
    }
    const auto libraryPath = contentPath.isEmpty() ? m_globalLibraryPath : contentPath;
    wb::SharedLibrary store(libraryPath);
    QString error;
    if (!store.read(error)) {
        emit failure(error);
        return false;
    }
    // Optimistic file versions belong to one library. A standalone copy
    // opened after a directory project can contain the very same asset IDs.
    if (m_sharedLibraryPath!=libraryPath) m_loadedLibraryVersions.clear();
    ++m_libraryRefreshEpoch;
    m_projectContentPath = contentPath;
    m_sharedLibraryPath = libraryPath;
    m_sharedCatalog = store.catalog;
    m_libraryRevision = 0;
    return true;
}
bool Editor::writeDirectoryProject(const QUrl &parent, const QString &name, const wb::World &world,
                                   bool copyContent) {
    if (!parent.isLocalFile() || !wb::SharedLibrary::validName(name) || commandBusy() || exportBusy()) {
        emit failure("项目名称无效，或当前操作尚未完成");
        return false;
    }
    const auto parentPath = wb::ProjectSession::canonicalPath(parent.toLocalFile());
    const auto folder = QDir(parentPath).filePath(name);
    if (QFileInfo::exists(folder)) {
        emit failure("目标项目目录已存在，请使用其他名称");
        return false;
    }
    if (!QDir().mkpath(parentPath) || !QDir().mkdir(folder)) {
        emit failure("无法创建项目目录，请选择可写位置");
        return false;
    }
    QString error;
    const auto file = QDir(folder).filePath(name + ".wbench");
    // This folder was created exclusively by this operation. Failures retain it for inspection.
    auto fail = [&](const QString &message) {
        emit failure(message + "；当前工程保持打开，新目录保留在 " + folder);
        return false;
    };
    if (!QDir().mkpath(folder + "/Content") || !QDir().mkpath(folder + "/Saved"))
        return fail("创建项目子目录失败");
    wb::SharedLibrary content(folder + "/Content");
    if (copyContent && !m_projectContentPath.isEmpty()) {
        wb::SharedLibrary source(m_projectContentPath);
        if (!source.copyTo(content, error))
            return fail(error);
    }
    if (!content.begin(error))
        return fail(error);
    auto sources = world;
    // An unloaded source cannot be reconstructed from a placed instance.
    // Carry over the authoritative card with its original brush palette and
    // bundled dependencies. Missing sources stay missing; scenes are portable.
    wb::SharedLibrary original(m_projectContentPath.isEmpty()?m_sharedLibraryPath:m_projectContentPath);
    bool opened=false;
    for(const auto &terrain:world.heights.instances) {
        const auto key=terrain.librarySourceId;
        if(key.isEmpty() || content.entries().contains(key))continue;
        if(!opened && !original.read(error))return fail(error);
        opened=true;
        const auto row=original.entries()[key].toObject();
        if(row.isEmpty())continue;
        wb::World asset;
        if(row["collection"]!="terrains" || !original.load(key,asset,error))
            return fail(error.isEmpty()?"无法核实地形源资产":error);
        auto copy=row;
        copy["folder"]="";
        if(!content.put(copy,asset,{},error))return fail(error);
    }
    QStringList ids;
    for (const auto &a : world.creation.assets)
        ids << a.id;
    for (const auto &a : world.creation.graphs)
        ids << a.id;
    for (const auto &a : world.creation.pcgAssets)
        ids << a.id;
    for(const auto &m:world.creation.mappings)ids << m.id;
    for (const auto &a : world.creation.riverProfiles)
        ids << a.id;
    // If a legacy, unlinked placement needs a source in a *new* project,
    // create exactly one full-sized card in the private export snapshot.
    for (auto &a : sources.heights.instances) {
        if (!a.librarySourceId.isEmpty() || (a.tiled() && a.tile.group!=a.id)) continue;
        if(a.tiled()) {
            a.width=a.domainWidth();
            a.depth=a.domainDepth();
            a.tile={};
        }
        ids << a.id;
    }
    auto folders = content.catalog["folders"].toArray();
    for (const auto &id : ids) {
        if (content.entries().contains(id))
            continue;
        auto row = libraryRow(sources, id);
        if (row["collection"] != "assets") row["thumbnail"] = renderLibraryThumbnail(sources, id);
        auto f = row["folder"].toString();
        QString prefix;
        for (auto part : f.split('/', Qt::SkipEmptyParts)) {
            prefix = prefix.isEmpty() ? part : prefix + '/' + part;
            if (!folders.contains(prefix))
                folders.append(prefix);
        }
        if (!content.put(row, libraryPayload(sources, id), {}, error))
            return fail(error);
    }
    content.catalog["folders"] = folders;
    if (!content.commit(error))
        return fail(error);
    auto snapshot = world;
    std::erase_if(snapshot.heights.instances, [](const auto &t) { return t.libraryOnly; });
    if (!wb::saveProject(file, snapshot, error))
        return fail(error);
    if (!writeSceneBook(folder,file,snapshot,content.entries(),copyContent?&m_sceneBook:nullptr,error))
        return fail(error);
    QSettings().setValue("projects/parent", parentPath);
    return beginOpen(QUrl::fromLocalFile(file),false,"main");
}
bool Editor::createProject(const QUrl &parent, const QString &name, int width, int depth, int seed,
                           int baseHeight, int variation, int seaLevel, bool flat) {
    try {
        auto w =
            wb::World::create(wb::WorldOptions{width, seed, seaLevel, baseHeight, variation, flat, depth});
        return writeDirectoryProject(parent, name, w, false);
    } catch (const std::exception &e) {
        emit failure(QString::fromUtf8(e.what()));
        return false;
    }
}
bool Editor::copyProject(const QUrl &parent, const QString &name) {
    return flushTerrainDrafts() && writeDirectoryProject(parent, name, m_world, true);
}

#include "EditorScenesImpl.inc"
#include "EditorRecentProjects.inc"
