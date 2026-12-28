// Included once by EditorSharedLibrary.cpp, which already owns the library
// serializers. Scene labels and browser folders never enter filesystem paths.
#include <QRegularExpression>
#include <QUuid>
#include <QSaveFile>
#include <QTemporaryDir>
#include <limits>

namespace {
constexpr auto sceneManifest = ".worldbench-project.json";
constexpr qint64 maxManifestBytes = 16 * 1024 * 1024;
QString sceneKey() { return QUuid::createUuid().toString(QUuid::Id128); }
bool scenePathSafe(const QString &folder) {
    const QFileInfo info(folder);
    return !info.isSymLink() && !info.isJunction() && (!info.exists() || info.isDir());
}
bool writeSceneIndex(const QString &folder, const QJsonObject &index, QString &error) {
    QSaveFile marker(QDir(folder).filePath(sceneManifest));
    const auto bytes = QJsonDocument(index).toJson(QJsonDocument::Compact);
    if (bytes.size() > maxManifestBytes || !marker.open(QIODevice::WriteOnly) ||
        marker.write(bytes) != bytes.size() || !marker.commit()) {
        error = "场景清单写入失败，请检查目录权限与磁盘空间";
        return false;
    }
    return true;
}
QSet<QString> sceneDependencies(const wb::World &w) {
    QSet<QString> ids;
    for (const auto &t : w.heights.instances)
        if (!t.libraryOnly) ids << (t.librarySourceId.isEmpty() ? t.id : t.librarySourceId);
    for (const auto &n : w.creation.roadNodes)
        for (auto style : {&n.common, &n.settings})
            for (const auto &a : style->assets) ids << a.assetId;
    for (const auto &n : w.creation.waterNodes)
        ids << n.profileId << n.bedGraph << n.shoreGraph << n.alternate["profileId"].toString()
            << n.alternate["bedGraph"].toString() << n.alternate["shoreGraph"].toString();
    for (const auto &a : w.creation.presets) ids << a.assetId;
    for (const auto &v : w.creation.volumes) ids << v.graphId << v.sourceId;
    for (const auto &a : w.creation.pcgAssets)
        if (ids.contains(a.id)) ids << a.volume.graphId;
    for (const auto &g : w.creation.graphs)
        if (ids.contains(g.id))
            for (const auto &a : wb::scatterReferences(g)) ids << a;
    ids.remove(QString{});
    return ids;
}
void sceneResources(QJsonObject &book, const wb::World &w) {
    book["resources"] = QJsonArray::fromStringList(w.resourcePaths);
    book["resourceVersion"] = w.resourceVersion;
}
bool projectCopyFile(const QString &source, const QString &target, QString &error) {
    QByteArray before, after;
    if (!wb::ProjectSession::stamp(source, before, error) || !QFile::copy(source, target) ||
        !wb::ProjectSession::stamp(target, after, error) || before != after) {
        error = "场景复制失败或源文件已更改，原始文件仍保留：" + source;
        return false;
    }
    return true;
}
} // namespace

QString Editor::SceneBook::entry() const {
    return root.isEmpty() ? QString() : QDir(root).filePath(index["project"].toString());
}
QString Editor::SceneBook::file(const QString &key) const {
    return key == "main" ? entry() : QDir(root).filePath("Scenes/" + key + ".wbench");
}
QJsonObject Editor::SceneBook::row(const QString &key) const {
    return index["scenes"].toObject()[key].toObject();
}
bool Editor::SceneBook::read(QString &path, const QString &requested, QString &error) {
    const QFileInfo source(path);
    QDir dir = source.dir();
    const bool child = dir.dirName().compare("Scenes", Qt::CaseInsensitive) == 0 &&
                       !dir.exists(sceneManifest) && dir.cdUp();
    QFile marker(dir.filePath(sceneManifest));
    if (!marker.exists()) {
        if (requested.isEmpty()) return true;
        error = "找不到场景所属项目";
        return false;
    }
    if (QFileInfo(marker).isSymLink() || marker.size() > maxManifestBytes || !marker.open(QIODevice::ReadOnly)) {
        error = "无法读取项目场景清单";
        return false;
    }
    auto bytes = marker.readAll();
    auto doc = QJsonDocument::fromJson(bytes).object();
    const auto entryName = doc["project"].toString();
    if (doc["schema"] != 1 || !wb::SharedLibrary::validName(QFileInfo(entryName).completeBaseName()) ||
        entryName != QFileInfo(entryName).fileName() || !entryName.endsWith(".wbench",Qt::CaseInsensitive)) {
        error = "项目入口无效，未修改项目";
        return false;
    }
    if (!child && entryName.compare(source.fileName(),Qt::CaseInsensitive) != 0 && requested.isEmpty())
        return true; // A portable Save As may be next to a project.
    if (child && requested.isEmpty() && (!doc.contains("sceneFormat") ||
        source.completeBaseName()=="main" || !doc["scenes"].toObject().contains(source.completeBaseName()))) return true;
    root = dir.absolutePath();
    original = bytes;
    index = doc;
    if (legacy()) {
        index["defaultScene"] = "main";
        index["scenes"] = QJsonObject{{"main",QJsonObject{{"name", "主场景"}, {"folder",""}}}};
    } else if (index["sceneFormat"] != 1) {
        error = "当前版本不支持此场景清单";
        return false;
    }
    const auto rows = index["scenes"].toObject();
    static const QRegularExpression valid("^(main|[a-f0-9]{32})$");
    QSet<QString> names;
    for (auto it=rows.begin(); it!=rows.end(); ++it) {
        const auto record = it.value().toObject();
        const auto label = record["name"].toString();
        if (!valid.match(it.key()).hasMatch() || !wb::SharedLibrary::validName(label) ||
            !wb::SharedLibrary::validFolder(record["folder"].toString()) ||
            names.contains(label.toCaseFolded()) || QFileInfo(file(it.key())).isSymLink()) {
            error = "场景编号、路径或名称无效，请检查项目副本";
            return false;
        }
        names.insert(label.toCaseFolded());
    }
    id = requested.isEmpty() ? (child ? source.completeBaseName() : index["defaultScene"].toString()) : requested;
    if (!rows.contains("main") || !rows.contains(id) || !rows.contains(index["defaultScene"].toString()) ||
        !scenePathSafe(dir.filePath("Scenes")) || !scenePathSafe(dir.filePath("Saved"))) {
        error = "项目场景不存在或目录无效";
        return false;
    }
    path = file(id);
    return true;
}
bool Editor::SceneBook::lock(QLockFile &guard, QString &error) const {
    guard.setStaleLockTime(0);
    if (!guard.tryLock()) {
        error="其他窗口正在更新项目清单，请稍后重试";
        return false;
    }
    return unchanged(error);
}
bool Editor::SceneBook::unchanged(QString &error) const {
    if (root.isEmpty()) return true;
    QFile marker(QDir(root).filePath(sceneManifest));
    if (QFileInfo(marker).isSymLink() || !marker.open(QIODevice::ReadOnly) || marker.size() != original.size() ||
        marker.readAll() != original) {
        error = "其他窗口正在更新或已修改项目清单。请保留当前修改并重新打开项目";
        return false;
    }
    if (!scenePathSafe(QDir(root).filePath("Scenes")) || !scenePathSafe(QDir(root).filePath("Saved"))) {
        error = "场景目录已变化，操作终止";
        return false;
    }
    return true;
}
bool Editor::SceneBook::backup(QString &error) const {
    if (!legacy()) return true;
    const auto parent = QDir(root).filePath("Saved/Backups");
    const auto target = QDir(parent).filePath("pre-1.2-" + sceneKey());
    if (!scenePathSafe(parent) || !QDir().mkpath(target) ||
        !projectCopyFile(entry(),QDir(target).filePath(index["project"].toString()),error) ||
        !projectCopyFile(QDir(root).filePath(sceneManifest),QDir(target).filePath(sceneManifest),error)) {
        if (error.isEmpty()) error = "无法备份旧项目，迁移已取消";
        return false;
    }
    return true;
}
bool Editor::SceneBook::publish(QJsonObject next, QString &error) {
    next["sceneFormat"] = 1;
    if (!writeSceneIndex(root,next,error)) return false;
    index = std::move(next);
    original = QJsonDocument(index).toJson(QJsonDocument::Compact);
    return true;
}

QString Editor::projectEntry() const { return m_sceneBook.root.isEmpty() ? m_path : m_sceneBook.entry(); }
QString Editor::activeSceneName() const {
    if (m_sceneBook.root.isEmpty()) return QFileInfo(m_path).completeBaseName();
    const auto title = QFileInfo(m_sceneBook.entry()).completeBaseName();
    return title + " · " + m_sceneBook.row(m_sceneBook.id)["name"].toString();
}
QVariantList Editor::projectScenes() const {
    QVariantList result;
    if (m_sceneBook.root.isEmpty()) return result;
    auto rows = m_sceneBook.index["scenes"].toObject();
    for (auto it=rows.begin(); it!=rows.end(); ++it) {
        const auto id = it.key();
        const auto record = it.value().toObject();
        const bool active = id == m_sceneBook.id;
        const auto preview=existingCover(m_sceneBook.root,id,m_sceneBook.file(id));
        result.append(QVariantMap{{"id",id},{"name",record["name"].toString()},
            {"kind","scene"},{"collection","scenes"},{"active",active},
            {"startup",m_sceneBook.index["defaultScene"]==id},{"folder",record["folder"].toString()},
            {"thumbnail",coverUrl(preview,m_sceneCoverVersions.value(id))},
            {"width",active ? m_world.width : record["width"].toInt()},
            {"depth",active ? m_world.depth : record["depth"].toInt()}});
    }
    return result;
}
QJsonObject Editor::sceneRecord(const wb::World &world,const QJsonObject &entries,QJsonObject row) {
    row["width"] = world.width;
    row["depth"] = world.depth;
    QStringList ids=sceneDependencies(world).values();
    ids.sort();
    row["references"]=QJsonArray::fromStringList(ids);
    QJsonObject links;
    auto link = [&](const QString &id) {
        const auto record=entries[id].toObject()["record"].toString();
        if (!record.isEmpty()) links[id]=record;
    };
    for (const auto &a : world.creation.assets) link(a.id);
    for (const auto &a : world.creation.graphs) link(a.id);
    for (const auto &a : world.creation.pcgAssets) link(a.id);
    for (const auto &a : world.creation.riverProfiles) link(a.id);
    for (const auto &a : world.heights.instances)
        if (!a.libraryOnly && !a.librarySourceId.isEmpty() && a.draft.isEmpty()) link(a.librarySourceId);
    row["links"]=links;
    return row;
}

// Only follow links explicitly established in the owning project. Legacy snapshots
// have no links, so a similarly named shared or project asset cannot replace them.
bool Editor::resolveSceneLinks(SceneBook &book, wb::World &w, QString &error) {
    book.versions.clear();
    if (book.root.isEmpty() || book.legacy()) return true;
    if (book.index.contains("resources")) {
        w.resourcePaths.clear();
        for (const auto &value : book.index["resources"].toArray())
            if (value.isString()) w.resourcePaths.append(value.toString());
        w.resourceVersion = book.index["resourceVersion"].toString();
    }
    const auto links = book.row(book.id)["links"].toObject();
    if (links.isEmpty()) return true;
    wb::SharedLibrary content(QDir(book.root).filePath("Content"));
    if (!content.read(error)) return false;
    const auto entries = content.entries();
    bool changed = false;
    QSet<QString> processed;
    QStringList queue=links.keys();
    for (int pos=0;pos<queue.size();++pos) {
        const auto key=queue.at(pos);
        if (processed.contains(key)) continue;
        processed.insert(key);
        const auto row=entries[key].toObject();
        if (row.isEmpty()) continue; // Retain portable snapshot after a missing file.
        const auto name=row["name"].toString();
        auto rename=[&](auto &items) {
            for (auto &a:items) if (a.id==key) a.name=name;
        };
        rename(w.creation.assets);
        rename(w.creation.graphs);
        rename(w.creation.pcgAssets);
        rename(w.creation.riverProfiles);
        // Keep the exact version read on the worker. A later catalog refresh
        // cannot turn an intervening write into a trusted revision.
        book.versions[key]=row["record"].toString();
        if (row["record"]==links[key]) continue;
        wb::World payload;
        if (!content.load(key,payload,error)) return false;
        auto merge=[&](auto &to,const auto &from) {
            for (const auto &item:from) {
                auto existing=std::find_if(to.begin(),to.end(),[&](const auto &v){return item.id==v.id;});
                if (existing==to.end()) {
                    to.push_back(item);
                    if (item.id!=key && entries.contains(item.id)) queue.append(item.id);
                    changed=true;
                } else if (item.id==key && *existing!=item) { *existing=item; changed=true; }
            }
        };
        merge(w.creation.graphs,payload.creation.graphs);
        merge(w.creation.riverProfiles,payload.creation.riverProfiles);
        merge(w.creation.pcgAssets,payload.creation.pcgAssets);
        merge(w.creation.assets,payload.creation.assets);
        if (row["collection"]=="assets") {
            std::erase_if(w.creation.caveMarkers,[&](const auto &m){return m.assetId==key;});
            changed=true;
        }
        merge(w.creation.caveMarkers,payload.creation.caveMarkers);
        for (const auto &source:payload.heights.instances) {
            for (auto &instance:w.heights.instances) {
                if (source.id!=key || instance.librarySourceId!=key || !instance.draft.isEmpty()) continue;
                if(instance.sampling(w.seaLevel)!=source.sampling(w.seaLevel) ||
                   source.scalePending(w.seaLevel))continue;
                instance.builtScale=source.builtScale;
                instance.image=source.image;
                instance.original=source.original;
                instance.recipe=source.recipe;
                instance.region=source.region;
                instance.coverage=source.coverage;
                instance.channels=source.channels;
                instance.snowDepth=source.snowDepth;
                instance.snowCover=source.snowCover;
                instance.material=source.material;
                changed=true;
            }
        }
    }
    if (!changed) return true;
    if (!wb::validateCreation(w.creation,error) || !wb::validateTerrain(w.heights.instances,error)) return false;
    w.refreshTerrainCells();
    return w.rebuildCreation(error);
}
bool Editor::writeSceneBook(const QString &folder,const QString &file,const wb::World &world,
                            const QJsonObject &entries,const SceneBook *original,QString &error) {
    QJsonObject index{{"schema",1},{"project",QFileInfo(file).fileName()},{"sceneFormat",1},{"defaultScene","main"}};
    auto main=QJsonObject{{"name","主场景"},{"folder",""}};
    QJsonObject rows;
    if (original && !original->root.isEmpty()) {
        QLockFile lease(QDir(original->root).filePath(".worldbench-scenes.lock"));
        if (!original->lock(lease,error)) return false;
        main=original->row(original->id);
        copyCover(existingCover(original->root,original->id,original->file(original->id)),
                  sceneCover(folder,"main",true));
        auto from=original->index["scenes"].toObject();
        if (from.size()>1 && !QDir(folder).mkpath("Scenes")) {
            error="无法创建场景目录";
            return false;
        }
        // The active snapshot is the new entry. Use new file identities to
        // prevent accidental writes to sibling projects after a directory copy.
        for (auto it=from.begin();it!=from.end();++it) {
            if (it.key()==original->id) continue;
            const auto other=sceneKey();
            if (!projectCopyFile(original->file(it.key()),QDir(folder).filePath("Scenes/"+other+".wbench"),error))
                return false;
            copyCover(existingCover(original->root,it.key(),original->file(it.key())),
                      sceneCover(folder,other,true));
            rows[other]=it.value();
            if (original->index["defaultScene"]==it.key()) index["defaultScene"]=other;
        }
    }
    auto active=sceneRecord(world,entries,main);
    if (original && !original->root.isEmpty()) {
        wb::SharedLibrary content(QDir(folder).filePath("Content"));
        if (!content.read(error) || !verifySceneLinks(active,world,content,{}, {},error)) return false;
    }
    rows["main"]=active;
    index["scenes"]=rows;
    sceneResources(index,world);
    return writeSceneIndex(folder,index,error);
}
bool Editor::protectProjectSave(const QString &path,QString &error) const {
    SceneBook book;
    auto target=path;
    // Save As must never overwrite a scene without also updating its links.
    if (!book.read(target,{},error)) return false;
    if (!book.root.isEmpty()) {
        error="目标是已有项目的场景。请选择新的文件名或使用另存为目录项目";
        return false;
    }
    return true;
}
bool Editor::verifySceneLinks(QJsonObject &record,const wb::World &w,const wb::SharedLibrary &content,
                              const QHash<QString,QString> &versions,const QJsonObject &oldLinks,QString &error) {
    // An old project can disagree with its Content library. Only establish
    // new links if the embedded copy belongs to that revision. Preserve both.
    auto links=record["links"].toObject();
    for (const auto &key:links.keys()) {
        const auto tag=links.value(key).toString();
        if (versions.value(key)==tag) continue;
        if (oldLinks.contains(key)) {
            links[key]=oldLinks[key];
            continue;
        }
        const auto wanted=libraryPayload(w,key);
        wb::World disk;
        if (!content.load(key,disk,error)) return false;
        if (!disk.heights.instances.empty()) {
            const auto &src=disk.heights.instances.front();
            bool compatible=true;
            for (const auto &a:w.heights.instances)
                if (a.librarySourceId==key && (a.recipe!=src.recipe || !a.image || !src.image ||
                    (a.image!=src.image && *a.image!=*src.image))) compatible=false;
            if (!compatible) links.remove(key);
        } else if (!sameLibraryContent(wanted,disk)) links.remove(key);
    }
    record["links"]=links;
    return true;
}
bool Editor::prepareActiveScene(const wb::World &w, QJsonObject &next,QString &error) {
    next=m_sceneBook.index;
    auto rows=next["scenes"].toObject();
    wb::SharedLibrary content(m_projectContentPath);
    if (!content.read(error)) return false;
    const auto previous=m_sceneBook.row(m_sceneBook.id);
    auto record=sceneRecord(w,content.entries(),previous);
    const auto &versions=libraryScope()=="project" ? m_loadedLibraryVersions : m_sceneBook.versions;
    if (!verifySceneLinks(record,w,content,versions,previous["links"].toObject(),error)) return false;
    rows[m_sceneBook.id]=record;
    next["scenes"]=rows;
    sceneResources(next,w);
    return true;
}

bool Editor::validateSceneCommand() const {
    return !m_sceneBook.root.isEmpty() && !projectReadOnly() && !commandBusy() && !exportBusy() &&
           !generatingTerrain() && !(m_structureEditor && m_structureEditor->anyModified());
}
void Editor::requestNewScene(const QString &folder) {
    if (!validateSceneCommand()) { emit failure("请先保存资产并打开可写的目录项目"); return; }
    emit createSceneRequested(folder);
}
bool Editor::createProjectScene(const QString &name,const QString &folder,int width,int depth,
                               int seed,int baseHeight,int seaLevel,const QVariantMap &options) {
    if (!validateSceneCommand()) { emit failure("请先保存资产并打开可写的目录项目"); return false; }
    try {
        auto w=wb::World::create(wb::WorldOptions{width,seed,seaLevel,baseHeight,0,true,depth});
        QString error;
        if (!initializeSceneLayout(w,options,error)) {emit failure(error);return false;}
        w.resourcePaths=m_world.resourcePaths;
        w.resourceVersion=m_world.resourceVersion;
        return changeScene({},"create",name,folder,&w);
    } catch (const std::exception &e) {emit failure(QString::fromUtf8(e.what()));return false;}
}
bool Editor::openProjectScene(const QString &id,bool saveFirst) {
    if (m_sceneBook.row(id).isEmpty() || commandBusy() || exportBusy() || generatingTerrain()) return false;
    if (id==m_sceneBook.id) return true;
    if (m_structureEditor && m_structureEditor->anyModified()) {
        if (!saveFirst || !m_structureEditor->saveAll()) {emit failure("请先保存建筑草稿，再切换场景");return false;}
    }
    if (modified() && (!saveFirst || !save())) {
        if (!saveFirst) emit failure("当前场景有未保存的修改，请保存后再切换");
        return false;
    }
    return beginOpen(QUrl::fromLocalFile(projectEntry()),true,id);
}
bool Editor::editProjectScene(const QString &id,const QString &operation,const QString &value) {
    if (operation=="create") return false;
    return changeScene(id,operation,value);
}
bool Editor::changeScene(const QString &id,const QString &action,const QString &value,
                         const QString &folder,const wb::World *source) {
    auto fail=[this](const QString &msg){emit failure(msg);return false;};
    if (!validateSceneCommand()) return fail("请先保存资产并打开可写的目录项目");
    if (modified() && ((action=="copy" && id==m_sceneBook.id) || m_sceneBook.legacy()))
        return fail("请先保存当前场景，避免复制未提交的修改");
    auto &book=m_sceneBook;
    const auto dir=QDir(book.root);
    QString error;
    QLockFile lease(dir.filePath(".worldbench-scenes.lock"));
    if (!book.lock(lease,error)) return fail(error);
    auto index=book.index;
    auto rows=index["scenes"].toObject();
    auto item=book.row(id);
    if (action!="create" && item.isEmpty()) return fail("场景不存在");
    const auto name=value.trimmed();
    const bool add=action=="copy" || action=="create";
    if (add || action=="rename") {
        if (!wb::SharedLibrary::validName(name)) return fail("请输入有效的场景名称");
        for (auto it=rows.begin();it!=rows.end();++it)
            if ((add || it.key()!=id) && it.value().toObject()["name"].toString().compare(name,Qt::CaseInsensitive)==0)
                return fail("项目中已有同名场景");
        item["name"]=name;
    }
    if (action=="move" || action=="create") {
        const auto target=action=="create" ? folder : value;
        if (!wb::SharedLibrary::validFolder(target) ||
            (!target.isEmpty() && (libraryScope()!="project" || !libraryFolders().contains(target))))
            return fail("请选择项目中已有的文件夹");
        item["folder"]=target;
    }
    if (book.legacy()) {
        if (!book.backup(error)) return fail(error);
        // Legacy scenes keep their embedded assets until a normal save
        // establishes only links verified against the project library.
        auto r=sceneRecord(m_world,{},rows["main"].toObject());
        rows["main"]=r;
        sceneResources(index,m_world);
        if (id=="main") {
            r["name"]=item["name"];r["folder"]=item["folder"];
            item=r;
        }
    }
    QString newFile,removed,trash;
    std::unique_ptr<wb::ProjectSession> guard;
    if (add) {
        const auto newId=sceneKey();
        if (!dir.mkpath("Scenes")) return fail("无法创建场景目录");
        newFile=book.file(newId);
        if (QFileInfo::exists(newFile)) return fail("场景路径重复");
        if (source) {
            if (!wb::saveProject(newFile,*source,error)) return fail(error);
            item=sceneRecord(*source,{},item);
        } else if (!projectCopyFile(book.file(id),newFile,error)) return fail(error);
        rows[newId]=item;
    } else if (action=="delete") {
        if (id=="main" || id==book.id || index["defaultScene"]==id)
            return fail("项目入口、当前场景或默认场景不能删除");
        if (!dir.mkpath("Saved/Trash") || !scenePathSafe(dir.filePath("Saved/Trash")))
            return fail("场景回收目录不可用");
        removed=book.file(id);
        guard=std::make_unique<wb::ProjectSession>(removed);
        if (!guard->acquire(error)) return fail(error);
        trash=dir.filePath("Saved/Trash/"+id+"-"+sceneKey()+".wbench");
        if (!QFile::rename(removed,trash)) return fail("场景文件无法移至回收目录");
        rows.remove(id);
    } else if (action=="default") index["defaultScene"]=id;
    else if (action=="rename" || action=="move") rows[id]=item;
    else return false;
    index["scenes"]=rows;
    if (!book.publish(index,error)) {
        if (!removed.isEmpty() && !QFile::rename(trash,removed)) error+="。可从此文件恢复原场景："+trash;
        if (!newFile.isEmpty()) error+="。副本已保留："+newFile;
        return fail(error);
    }
    if (action=="copy") {
        const auto clone=QFileInfo(newFile).completeBaseName();
        copyCover(existingCover(book.root,id,book.file(id)),sceneCover(book.root,clone,true));
        if (id==book.id) m_pendingCoverCopies.insert(clone);
    }
    if (action=="delete") {
        m_pendingCoverCopies.remove(id);
        m_sceneCoverVersions.remove(id);
        const auto thumbnail=sceneCover(book.root,id);
        if (!thumbnail.isEmpty() && QFileInfo::exists(thumbnail))
            QFile::rename(thumbnail,trash+".jpg");
    }
    ++m_revision;
    m_status=add ? "场景已添加，双击场景卡即可打开" : "项目场景已更新";
    emit projectScenesChanged();
    emit changed();
    return true;
}

bool Editor::sceneUse(const QSet<QString> &ids, QStringList *users, QString &reason) const {
    if (m_sceneBook.root.isEmpty() || ids.isEmpty()) return false;
    const auto rows=m_sceneBook.index["scenes"].toObject();
    if (!m_sceneBook.unchanged(reason)) return true;
    const auto active=sceneDependencies(m_world);
    auto add=[&](const QString &label) {
        if (users) users->append(label);
        else reason="此资产仍有引用，请先解除引用 · "+label;
    };
    for (auto it=rows.begin();it!=rows.end();++it) {
        const auto r=it.value().toObject();
        bool used=false;
        if (it.key()==m_sceneBook.id) used=active.intersects(ids);
        else for (auto ref:r["references"].toArray()) if (ids.contains(ref.toString())) { used=true;break; }
        if (used) {
            add("场景 · "+r["name"].toString());
            if (!users) return true;
        }
    }
    // Check unplaced graphs as well. Opening every terrain or every scene
    // just to delete a card would be prohibitive on a large project.
    wb::SharedLibrary content(m_projectContentPath);
    if (!content.read(reason)) return true;
    const auto entries=content.entries();
    for (auto it=entries.begin();it!=entries.end();++it) {
        const auto row=it.value().toObject();
        if (ids.contains(it.key()) || (row["collection"]!="graphs" && row["collection"]!="pcgAssets")) continue;
        wb::World payload;
        if (!content.load(it.key(),payload,reason)) return true;
        bool used=false;
        for (const auto &g:payload.creation.graphs)
            for (const auto &ref:wb::scatterReferences(g)) if (ids.contains(ref)) used=true;
        for (const auto &a:payload.creation.pcgAssets)
            if (ids.contains(a.volume.graphId)) used=true;
        if (used) {
            add("资产 · "+row["name"].toString());
            if (!users) return true;
        }
    }
    return false;
}
QStringList Editor::projectAssetReferences(const QString &id) const {
    QStringList users;
    QString reason;
    if (sceneUse({id},&users,reason)) users.append(reason);
    return users;
}

bool Editor::duplicateForSelection(const QString &id,const QString &name) {
    if (!validateSceneCommand() || libraryScope()!="project" || !wb::SharedLibrary::validName(name)) return false;
    const auto newId=sceneKey();
    auto state=m_world.creation;
    auto terrain=m_world.heights.instances;
    bool matched=false,placed=false;
    for (auto &p:state.presets)
        if (p.id==m_selectedNode && p.assetId==id) {
            for(const auto &a:m_world.creation.assets) if (a.id==id) {
                auto clone=a;
                clone.id=newId;
                clone.name=name;
                state.assets.push_back(clone);
                for (auto marker:m_world.creation.caveMarkers)
                    if (marker.assetId==id) {
                        marker.id=sceneKey();marker.assetId=newId;
                        state.caveMarkers.push_back(marker);
                    }
                p.assetId=newId;
                matched=true;
                break;
            }
        }
    for (auto &v:state.volumes)
        if (v.id==m_selectedNode && v.graphId==id) {
            for(const auto &g:m_world.creation.graphs) if (g.id==id) {
                auto clone=g;
                clone.id=newId;clone.name=name;
                state.graphs.push_back(clone);
                v.graphId=newId;
                v.sourceId.clear();
                matched=true;
                break;
            }
        }
    for (size_t i=0;i<terrain.size();++i) {
        if (!terrain[i].libraryOnly && terrain[i].id==m_selectedNode &&
            (terrain[i].librarySourceId==id || terrain[i].id==id)) {
            auto asset=terrain[i];
            asset.id=newId;asset.name=name;asset.libraryOnly=true;
            asset.librarySourceId.clear();asset.edits.reset();
            terrain[i].librarySourceId=newId;
            terrain.push_back(asset);
            matched=placed=true;
            break;
        }
    }
    if (!matched) { emit failure("请在场景选中直接引用此结构、地形或图的实例");return false; }
    return commitCreation(std::move(state),"复制资产并替换当前实例",placed?&terrain:nullptr);
}

bool Editor::exportProjectScenes(const QUrl &parent,const QStringList &ids) {
    if (m_sceneBook.root.isEmpty() || !parent.isLocalFile() || !QFileInfo(parent.toLocalFile()).isDir() ||
        ids.isEmpty() || commandBusy() || exportBusy() || generatingTerrain()) return false;
    if (modified() || (m_structureEditor && m_structureEditor->anyModified())) {
        emit failure("请先保存当前场景及资产，再导出多个场景");
        return false;
    }
    auto book=m_sceneBook;
    QString error;
    if (!book.unchanged(error)) { emit failure(error); return false; }
    QSet<QString> unique;
    for (const auto &id:ids) {
        if (book.row(id).isEmpty() || unique.contains(id)) return false;
        unique.insert(id);
    }
    const auto dest=QDir(parent.toLocalFile()).filePath(QFileInfo(projectEntry()).completeBaseName()+"-Worlds");
    if (QFileInfo::exists(dest)) { emit failure("导出目录已存在，请改选其他位置："+dest);return false; }
    m_cancelExport=false;
    m_exportProgress=0;
    m_exportActive=true;
    emit exportStarted(dest,false);
    emit changed();
    // Like normal export, Editor::~Editor cancels and joins this one watcher.
    // One scene per iteration bounds peak memory; the temp root is published once.
    m_exportWatcher.setFuture(QtConcurrent::run([this,book,ids,dest,assets=m_world.assets]() mutable -> wb::ExportResult {
        wb::ExportResult out;
        out.path=dest;
        try {
            QTemporaryDir temp(dest+"-XXXXXX");
            if (!temp.isValid()) {out.error="无法创建导出暂存目录";return out;}
            for (int i=0;i<ids.size();++i) {
                book.id=ids[i];
                const auto title=book.row(book.id)["name"].toString();
                QString error;
                wb::World world;
                if (m_cancelExport.load()) {out.error="已取消导出";return out;}
                if (!wb::loadProject(book.file(book.id),world,error) || !resolveSceneLinks(book,world,error)) {
                    out.error=title+" · "+error;
                    return out;
                }
                if (assets && assets->sources==world.resourcePaths) world.setAssets(assets);
                const auto result=wb::exportMinecraft(world,temp.filePath(title),&m_cancelExport,
                    [this,i,count=int(ids.size()),last=-1](int done,int total) mutable {
                        if (total<=0) return;
                        const auto percent=int((100ll*i+100ll*done/total)/count);
                        if (percent==last) return;
                        last=percent;
                        QMetaObject::invokeMethod(this,[this,percent]{
                            if (!m_exportActive) return;
                            m_exportProgress=std::min(99,percent);
                            emit exportAdvanced(percent,100);
                            emit changed();
                        },Qt::QueuedConnection);
                    });
                if (!result.ok) {out.error=title+" · "+result.error;return out;}
                out.chunks+=result.chunks;
            }
            if (m_cancelExport.load()) {out.error="已取消导出";return out;}
            if (!book.unchanged(out.error)) return out;
            if (!QDir().rename(temp.path(),dest)) {out.error="无法完成导出，目标目录已存在或不可写";return out;}
            temp.setAutoRemove(false);
            out.ok=true;
        } catch (const std::exception &e) {out.error=QString::fromUtf8(e.what());}
        return out;
    }));
    return true;
}
