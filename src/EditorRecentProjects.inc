// Included after EditorScenesImpl.inc to share scene validation and cover cache helpers.
#include <QDirIterator>
#include <QScopeGuard>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <shlobj.h>
#include <wrl/implements.h>
#endif

namespace {
QJsonArray recentRows() {
    return QJsonDocument::fromJson(QSettings().value("projects/recent").toByteArray()).array();
}
bool inRecentProjects(const QString &path) {
    for (const auto row : recentRows())
        if (row.toObject()["path"].toString() == path) return true;
    return false;
}
void saveRecentRows(const QJsonArray &rows) {
    QSettings().setValue("projects/recent", QJsonDocument(rows).toJson(QJsonDocument::Compact));
}
// Preserve order and the last-opened time on rename. Never persist inferred
// paths, edit permissions or cover URLs from the display model.
void replaceRecentPath(const QString &before, const QString &after = {}) {
    QJsonArray list;
    for (const auto value : recentRows()) {
        auto row = value.toObject();
        const auto path = row["path"].toString();
        if (path == before) {
            if (after.isEmpty()) continue;
            row["path"] = after;
            row["name"] = QFileInfo(after).completeBaseName();
        } else if (path.compare(after, Qt::CaseInsensitive) == 0) continue;
        list.append(row);
    }
    saveRecentRows(list);
}
bool redirected(const QFileInfo &file) {
    return file.isSymLink() || file.isJunction();
}
bool regularEntry(const QFileInfo &entry) {
    if (!entry.isAbsolute() || !entry.isFile() || entry.suffix().compare("wbench", Qt::CaseInsensitive)) return false;
    for (auto file = entry; ; file = QFileInfo(file.absolutePath())) {
        if (redirected(file)) return false;
        if (file.isRoot()) return true;
        if (file.absolutePath() == file.absoluteFilePath()) return false;
    }
}
bool renameInPlace(const QString &from, const QString &to) {
#ifdef Q_OS_WIN
    // No copy fallback or overwriting. Also supports case-only changes on NTFS.
    const auto src = QDir::toNativeSeparators(from).toStdWString();
    const auto dst = QDir::toNativeSeparators(to).toStdWString();
    return MoveFileW(src.c_str(), dst.c_str());
#else
    return QDir().rename(from, to);
#endif
}

#ifdef Q_OS_WIN
// Veto permanent deletion, including a shell fallback on non-recyclable volumes.
class RecycleOnly : public Microsoft::WRL::RuntimeClass<
    Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IFileOperationProgressSink> {
  public:
    STDMETHOD(PreDeleteItem)(DWORD flags, IShellItem *) override {
        return flags & TSF_DELETE_RECYCLE_IF_POSSIBLE ? S_OK : E_ABORT;
    }
    STDMETHOD(PostDeleteItem)(DWORD, IShellItem *, HRESULT, IShellItem *) override { return S_OK; }
    STDMETHOD(StartOperations)() override { return S_OK; }
    STDMETHOD(FinishOperations)(HRESULT) override { return S_OK; }
    STDMETHOD(PreRenameItem)(DWORD, IShellItem *, LPCWSTR) override { return E_ABORT; }
    STDMETHOD(PostRenameItem)(DWORD, IShellItem *, LPCWSTR, HRESULT, IShellItem *) override { return S_OK; }
    STDMETHOD(PreMoveItem)(DWORD, IShellItem *, IShellItem *, LPCWSTR) override { return E_ABORT; }
    STDMETHOD(PostMoveItem)(DWORD, IShellItem *, IShellItem *, LPCWSTR, HRESULT, IShellItem *) override { return S_OK; }
    STDMETHOD(PreCopyItem)(DWORD, IShellItem *, IShellItem *, LPCWSTR) override { return E_ABORT; }
    STDMETHOD(PostCopyItem)(DWORD, IShellItem *, IShellItem *, LPCWSTR, HRESULT, IShellItem *) override { return S_OK; }
    STDMETHOD(PreNewItem)(DWORD, IShellItem *, LPCWSTR) override { return E_ABORT; }
    STDMETHOD(PostNewItem)(DWORD, IShellItem *, LPCWSTR, LPCWSTR, DWORD, HRESULT, IShellItem *) override { return S_OK; }
    STDMETHOD(UpdateProgress)(UINT, UINT) override { return S_OK; }
    STDMETHOD(ResetTimer)() override { return S_OK; }
    STDMETHOD(PauseTimer)() override { return S_OK; }
    STDMETHOD(ResumeTimer)() override { return S_OK; }
};
#endif
bool recycleProject(const QString &target) {
#ifdef Q_OS_WIN
    using Microsoft::WRL::ComPtr;
    const auto path = QDir::toNativeSeparators(target).toStdWString();
    if (path.size() < 3 || path[1] != L':' || GetDriveTypeW(path.substr(0, 3).c_str()) != DRIVE_FIXED)
        return false;
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return false;
    const auto finish = qScopeGuard([] { CoUninitialize(); });
    ComPtr<IFileOperation> operation;
    ComPtr<IShellItem> item;
    auto sink = Microsoft::WRL::Make<RecycleOnly>();
    BOOL aborted = TRUE;
    return sink && SUCCEEDED(CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_INPROC_SERVER,
                                              IID_PPV_ARGS(&operation))) &&
           SUCCEEDED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item))) &&
           SUCCEEDED(operation->SetOperationFlags(FOFX_RECYCLEONDELETE | FOFX_EARLYFAILURE | FOFX_ADDUNDORECORD |
                                                  FOF_SILENT | FOF_NOCONFIRMATION | FOF_NOERRORUI)) &&
           SUCCEEDED(operation->DeleteItem(item.Get(), sink.Get())) &&
           SUCCEEDED(operation->PerformOperations()) &&
           SUCCEEDED(operation->GetAnyOperationsAborted(&aborted)) && !aborted && !QFileInfo::exists(target);
#else
    return QFile::moveToTrash(target);
#endif
}
} // namespace

bool Editor::inspectRecentProject(const QString &path, SceneBook &book, QString &error) const {
    auto scene = path;
    const auto invalid = QStringLiteral("项目路径无效或包含链接，请在资源管理器中检查");
    if (!regularEntry(QFileInfo(path))) { error = invalid; return false; }
    if (!book.read(scene, {}, error)) return false;
    const bool directory = !book.root.isEmpty();
    if (directory && (book.entry().compare(path, Qt::CaseInsensitive) != 0 || QDir(book.root).isRoot() ||
                      !scenePathSafe(QDir(book.root).filePath("Content")))) {
        error = invalid;
        return false;
    }
    if (path.compare(projectEntry(), Qt::CaseInsensitive) == 0 ||
        (directory && m_path.startsWith(book.root + '/', Qt::CaseInsensitive))) {
        error = "请先关闭此项目，再重命名或删除";
        return false;
    }
    if (directory && (m_globalLibraryPath.startsWith(book.root + '/', Qt::CaseInsensitive) ||
                      m_globalLibraryPath.compare(book.root, Qt::CaseInsensitive) == 0)) {
        error = invalid;
        return false;
    }
    return true;
}

QVariantList Editor::recentProjects() const {
    QVariantList result;
    for (const auto value : recentRows()) {
        auto row = value.toObject();
        const auto path = row["path"].toString();
        SceneBook book;
        QString error;
        row["exists"] = QFileInfo(path).isFile();
        row["editable"] = inspectRecentProject(path, book, error);
        row["managed"] = !book.root.isEmpty();
        row["trashPath"] = book.root.isEmpty() ? path : book.root;
        auto image = coverUrl(projectCover(path + "#recent"));
        if (image.isEmpty()) image = coverUrl(projectCover(path));
        if (!image.isEmpty()) row["thumbnail"] = image;
        else row.remove("thumbnail");
        result.append(row.toVariantMap());
    }
    return result;
}
void Editor::rememberProject(const QString &path) {
    QJsonArray list;
    list.append(QJsonObject{{"path", path}, {"name", QFileInfo(path).completeBaseName()},
                            {"opened", QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm")}});
    for (const auto row : recentRows())
        if (row.toObject()["path"].toString().compare(path, Qt::CaseInsensitive) != 0 && list.size() < 20)
            list.append(row);
    saveRecentRows(list);
}
void Editor::forgetRecentProject(const QString &path) {
    replaceRecentPath(path);
    emit changed();
}
bool Editor::revealRecentProject(const QString &path) {
    if (inRecentProjects(path) && QFileInfo(path).isFile()) {
#ifdef Q_OS_WIN
        const auto file = QDir::toNativeSeparators(path).toStdWString();
        auto id = ILCreateFromPathW(file.c_str());
        if (id) {
            const auto hr = SHOpenFolderAndSelectItems(id, 0, nullptr, 0);
            ILFree(id);
            if (SUCCEEDED(hr)) return true;
        }
#endif
        if (QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).absolutePath()))) return true;
    }
    emit failure("无法在资源管理器中定位项目");
    return false;
}
bool Editor::renameRecentProject(const QString &path, const QString &name) {
    return changeRecentProject(path, name, false, {});
}
bool Editor::trashRecentProject(const QString &path, const QString &confirmedTrashPath) {
    return changeRecentProject(path, {}, true, confirmedTrashPath);
}

namespace {
// A portable Save As can live next to a directory project. Never take an
// unrelated file or a nested project along when moving an entire folder.
bool ownedProjectTree(const QDir &dir, const QString &entry, const QStringList &scenes) {
    if (!QFileInfo(dir.filePath("Content")).isDir()) return false;
    const auto flags = QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System;
    QDirIterator files(dir.absolutePath(), flags, QDirIterator::Subdirectories);
    while (files.hasNext()) {
        const auto item = files.nextFileInfo();
        if (redirected(item)) return false;
        const auto name = item.fileName();
        const auto relative = dir.relativeFilePath(item.absoluteFilePath());
        if (!relative.contains('/')) {
            if (item.isFile() && (name == entry || name == sceneManifest)) continue;
            if (item.isDir() && (name == "Content" || name == "Scenes" || name == "Saved")) continue;
            return false;
        }
        if (name.endsWith(".lock", Qt::CaseInsensitive)) return false;
        if (relative.startsWith("Saved/Backups/") || relative.startsWith("Saved/Trash/")) continue;
        if (name == sceneManifest) return false;
        if (name.endsWith(".wbench", Qt::CaseInsensitive) &&
            (!relative.startsWith("Scenes/") || !scenes.contains(item.completeBaseName()))) return false;
    }
    return true;
}
} // namespace

bool Editor::changeRecentProject(const QString &path, const QString &name, bool trash,
                                 const QString &confirmedTrashPath) {
    const auto fail = [this](const QString &reason) { emit failure(reason); return false; };
    if (!inRecentProjects(path)) return fail("最近项目已更改，请刷新列表");
    if (commandBusy() || exportBusy() || (!trash && !wb::SharedLibrary::validName(name)))
        return fail("项目名称无效，或当前操作尚未完成");
    SceneBook book;
    QString error;
    if (!inspectRecentProject(path, book, error)) return fail(error);
    const QFileInfo entry(path);
    const auto directory = !book.root.isEmpty();
    const auto target = directory ? book.root : path;
    if (trash && (confirmedTrashPath.isEmpty() || target != confirmedTrashPath))
        return fail("项目路径已变化，请重新确认要删除的项目");
    const auto newFile = name + ".wbench";
    const auto newTarget = QFileInfo(target).dir().filePath(directory ? name : newFile);
    const auto newPath = directory ? QDir(newTarget).filePath(newFile) : newTarget;
    if (!trash) {
        if (newPath == path) return true;
        const QFileInfo destination(newTarget);
        if (redirected(destination) || (destination.exists() && destination != QFileInfo(target)))
            return fail("目标项目目录已存在，请使用其他名称");
        if (!directory && !protectProjectSave(newPath, error)) return fail(error);
    }

    // Probe the same leases used by project saves and scene switches. Do
    // not digest multi-GB terrain data just to move an opaque file.
    const auto locked = QStringLiteral("项目正在使用或目录不可写，请关闭其他窗口后重试");
    std::vector<std::unique_ptr<QLockFile>> leases;
    const auto acquire = [&](const QString &file) {
        if (redirected(QFileInfo(file))) return false;
        auto &lock = leases.emplace_back(std::make_unique<QLockFile>(file));
        lock->setStaleLockTime(0);
        return lock->tryLock();
    };
    const auto sceneIds = book.index["scenes"].toObject().keys();
    if (directory) {
        if (!acquire(book.root + "/.worldbench-scenes.lock") ||
            !acquire(book.root + "/Content/.library.lock")) return fail(locked);
        if (!book.unchanged(error)) return fail(error);
        for (const auto &id : sceneIds)
            if (!acquire(book.file(id) + ".lock")) return fail(locked);
        // Windows cannot move a directory with an open lock file inside.
        // Check for other locks/foreign files again after releasing ours.
        leases.clear();
        if (!ownedProjectTree(QDir(book.root), entry.fileName(), sceneIds))
            return fail("项目目录中有其他文件或项目，请先在资源管理器中检查");
        if (!book.unchanged(error)) return fail(error);
    } else if (!acquire(path + ".lock") ||
               (!trash && path.compare(newPath, Qt::CaseInsensitive) && !acquire(newPath + ".lock"))) {
        return fail(locked);
    }
    if (trash) {
        if (!recycleProject(target)) return fail("无法移入回收站，请检查磁盘和项目权限");
        forgetRecentProject(path);
        return true;
    }
    const auto failed = QStringLiteral("重命名项目失败，请检查目录权限");
    if (!directory) {
        if (!renameInPlace(path, newPath)) return fail(failed);
    } else {
        // Keep the original manifest bytes, including pre-scene projects.
        // Only publish the new folder after its entry and manifest agree.
        const auto staging = QFileInfo(target).dir().filePath(".worldbench-rename-" + sceneKey());
        if (!renameInPlace(target, staging)) return fail(failed);
        auto current = book;
        current.root = staging;
        const auto oldEntry = current.entry(), nextEntry = QDir(staging).filePath(newFile);
        auto index = QJsonDocument::fromJson(book.original).object();
        index["project"] = newFile;
        const bool renamed = current.unchanged(error) && renameInPlace(oldEntry, nextEntry);
        const bool published = renamed && writeSceneIndex(staging, index, error);
        if (!published || !renameInPlace(staging, newTarget)) {
            bool restored = true;
            if (published) {
                QSaveFile original(QDir(staging).filePath(sceneManifest));
                restored = original.open(QIODevice::WriteOnly) && original.write(book.original) == book.original.size()
                           && original.commit();
            }
            if (!restored || (renamed && !renameInPlace(nextEntry, oldEntry)) || !renameInPlace(staging, target))
                return fail("无法完成重命名，请检查此目录：" + staging);
            return fail(error.isEmpty() ? failed : error);
        }
    }
    copyCover(projectCover(path), projectCover(newPath));
    copyCover(projectCover(path + "#recent"), projectCover(newPath + "#recent"));
    for (const auto &id : sceneIds) {
        if (id == "main") continue;
        copyCover(projectCover(book.file(id)), projectCover(QDir(newTarget).filePath("Scenes/" + id + ".wbench")));
    }
    replaceRecentPath(path, newPath);
    emit changed();
    return true;
}
