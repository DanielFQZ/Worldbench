#include "Editor.h"
#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFileInfo>
#include <QJsonArray>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QtConcurrent>
#include <algorithm>

void Editor::initializeSharedLibrary() {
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
    const bool needed = !wb::SharedLibrary(m_sharedLibraryPath).writable(error);
    if (needed != m_libraryNeedsSetup) {
        m_libraryNeedsSetup = needed;
        emit changed();
    }
    return !needed;
}
QStringList Editor::libraryFolders() const {
    auto result = m_world.creation.folders;
    if (!m_inspectionOnly)
        for (const auto value : m_sharedCatalog["folders"].toArray())
            if (!result.contains(value.toString()))
                result.append(value.toString());
    result.sort(Qt::CaseInsensitive);
    return result;
}
bool Editor::refreshLibrary() {
    if (commandBusy() || exportBusy())
        return false;
    wb::SharedLibrary store(m_sharedLibraryPath);
    QString error;
    if (!store.read(error)) {
        emit failure(error);
        return false;
    }
    if (m_sharedCatalog != store.catalog)
        ++m_revision;
    m_sharedCatalog = store.catalog;
    m_libraryRevision = 0;
    emit changed();
    return true;
}
bool Editor::setLibraryPath(const QUrl &directory) {
    if (!directory.isLocalFile() || commandBusy() || exportBusy())
        return false;
    const auto path = QDir::cleanPath(wb::ProjectSession::canonicalPath(directory.toLocalFile()));
    const auto current = QDir::cleanPath(m_sharedLibraryPath);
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
    wb::SharedLibrary source(current), destination(path);
    QString error;
    m_heightmapLoading = true;
    m_status = "正在复制并校验共享资产库…";
    emit changed();
    QFutureWatcher<bool> watcher;
    QEventLoop loop;
    connect(&watcher, &QFutureWatcherBase::finished, &loop, &QEventLoop::quit);
    watcher.setFuture(QtConcurrent::run([&] { return source.copyTo(destination, error); }));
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
    m_sharedLibraryPath = path;
    m_libraryNeedsSetup = false;
    ++m_revision;
    m_sharedCatalog = destination.catalog;
    m_libraryRevision = 0;
    m_status = "资产库已复制并切换至 " + path + "；原目录保留，可核对后手动清理";
    emit changed();
    return true;
}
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
            value.edits.reset();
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
                                   bool migrate) {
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
    removed(before.creation.assets, after.creation.assets);
    removed(before.creation.graphs, after.creation.graphs);
    removed(before.creation.pcgAssets, after.creation.pcgAssets);
    changed(before.creation.assets, after.creation.assets);
    changed(before.creation.graphs, after.creation.graphs);
    changed(before.creation.pcgAssets, after.creation.pcgAssets);
    if (before.creation.caveMarkers != after.creation.caveMarkers)
        for (const auto &a : after.creation.assets)
            if (!ids.contains(a.id))
                ids.append(a.id);
    for (const auto &t : after.heights.instances) {
        if (!t.librarySourceId.isEmpty())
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
        auto row = libraryRow(after, id);
        if (row.isEmpty())
            continue;
        row["thumbnail"] = renderLibraryThumbnail(after, id);
        if (!existing.isEmpty())
            row["folder"] = existing["folder"];
        const auto expected = m_loadedLibraryVersions.value(
            id, m_sharedCatalog["entries"].toObject()[id].toObject()["record"].toString());
        if (!store.put(row, libraryPayload(after, id), expected, error))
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
    for (const auto &id : createdIds)
        m_ownedLibraryIds.insert(id);
    return true;
}
bool Editor::prepareLibraryAsset(const QString &id) {
    if (commandBusy() || exportBusy())
        return false;
    const auto entries = m_sharedCatalog["entries"].toObject();
    if (!entries.contains(id))
        return !libraryRow(m_world, id).isEmpty();
    if (!libraryRow(m_world, id).isEmpty())
        return true;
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
                      [&](const auto &t) { return t.libraryOnly && t.id != id; });
    merge(candidate.creation.assets, payload.creation.assets);
    merge(candidate.creation.graphs, payload.creation.graphs);
    merge(candidate.creation.pcgAssets, payload.creation.pcgAssets);
    merge(candidate.creation.caveMarkers, payload.creation.caveMarkers);
    merge(candidate.heights.instances, payload.heights.instances);
    if (!wb::validateCreation(candidate.creation, error) ||
        !wb::validateTerrain(candidate.heights.instances, error)) {
        emit failure(error);
        return false;
    }
    m_world = std::move(candidate);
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
    m_sharedCatalog = store.catalog;
    m_libraryRevision = 0;
    ++m_revision;
    emit changed();
    return true;
}
bool Editor::removeLibraryAsset(const QString &id) {
    if (commandBusy() || exportBusy())
        return false;
    wb::SharedLibrary store(m_sharedLibraryPath);
    QString error;
    if (!store.begin(error)) {
        emit failure(error);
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
    m_sharedCatalog = store.catalog;
    m_libraryRevision = 0;
    ++m_revision;
    m_status = "已从共享库移除，已放置的工程实例保留";
    emit changed();
    return true;
}
