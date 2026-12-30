#include "SharedLibrary.h"
#include "ProjectDigest.h"
#include <QDateTime>
#include <QDirIterator>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTemporaryFile>
#include <QUuid>
#include <QtEndian>
#include <filesystem>
#include <optional>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <QMutex>
#include <io.h>
#endif

namespace wb {
namespace {
constexpr qint64 MaxAsset = 5ll << 30;
QJsonArray sortedFolders(const QJsonArray &folders) {
    QStringList names;
    for (const auto &folder : folders)
        if (!names.contains(folder.toString()))
            names.append(folder.toString());
    names.sort();
    QJsonArray result;
    for (const auto &name : names)
        result.append(name);
    return result;
}
QString digest(const QString &path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QString::fromLatin1(projectDigest(f).toHex()) : QString{};
}
// Directory scans repeatedly encounter the same large terrain cards. Cache
// only their scan result. Reads, replacements, moves and deletes still verify
// bytes, including a same-size edit with a restored last-write timestamp.
QString scanDigest(const QFileInfo &file) {
#ifdef Q_OS_WIN
    if (file.size() >= (1 << 20)) {
        struct Entry {
            quint64 volume, index;
            qint64 changed, written, size;
            QString digest;
        };
        static QMutex mutex;
        static QHash<QString, Entry> records;
        const auto path = file.absoluteFilePath();
        QFile input(path);
        if (!input.open(QIODevice::ReadOnly)) return {};
        const auto h = reinterpret_cast<HANDLE>(_get_osfhandle(input.handle()));
        auto stamp = [&]() -> std::optional<Entry> {
            BY_HANDLE_FILE_INFORMATION info{};
            FILE_BASIC_INFO basic{};
            if (!GetFileInformationByHandle(h, &info) ||
                !GetFileInformationByHandleEx(h, FileBasicInfo, &basic, sizeof(basic)) ||
                !basic.ChangeTime.QuadPart || !(info.nFileIndexHigh || info.nFileIndexLow))
                return {};
            return Entry{info.dwVolumeSerialNumber, (quint64(info.nFileIndexHigh)<<32) | info.nFileIndexLow,
                         basic.ChangeTime.QuadPart, basic.LastWriteTime.QuadPart,
                         (qint64(info.nFileSizeHigh)<<32) | info.nFileSizeLow, {}};
        };
        auto same = [](const Entry &a, const Entry &b) {
            return a.volume == b.volume && a.index == b.index && a.changed == b.changed &&
                   a.written == b.written && a.size == b.size;
        };
        auto initial = stamp();
        if (initial) {
            QMutexLocker guard(&mutex);
            auto it = records.constFind(path);
            if (it != records.cend() && same(*it, *initial)) return it->digest;
        }
        const auto result = QString::fromLatin1(projectDigest(input).toHex());
        if (initial && !result.isEmpty()) {
            auto after = stamp();
            if (!after || !same(*initial, *after)) return {};
            initial->digest = result;
            QMutexLocker guard(&mutex);
            if (records.size() >= 512) records.erase(records.begin());
            records.insert(path, *initial);
        }
        return result;
    }
#endif
    return digest(file.absoluteFilePath());
}
bool regular(QString path) {
    path = QFileInfo(path).absoluteFilePath();
    while (!path.isEmpty()) {
        QFileInfo f(path);
        if (f.isSymLink() || f.isJunction())
            return false;
        auto parent = f.absolutePath();
        if (parent == path)
            break;
        path = parent;
    }
    return true;
}
bool writeBytes(const QString &path, const QByteArray &bytes, QString &error) {
    QSaveFile f(path);
    if (!regular(path) || !f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size() || !f.commit()) {
        error = "无法写入文件：" + path + " · " + f.errorString();
        return false;
    }
    return true;
}
QString relativeAsset(const QJsonObject &row) {
    auto folder = row.value("folder").toString();
    return (folder.isEmpty() ? QString{} : folder + '/') + row.value("name").toString() + ".wbasset";
}
QString trashRoot(const QString &root) {
    return QDir(root).filePath(".trash/" + QDateTime::currentDateTimeUtc().toString("yyyyMMdd-hhmmss-zzz") +
                               "-" + QUuid::createUuid().toString(QUuid::Id128));
}
QByteArray encodeAsset(QJsonObject row, const World &world, QString &error) {
    auto bytes=encodeProject(world,error);
    if (bytes.isEmpty()) return {};
    row.remove("path");
    row.remove("record");
    row.remove("previewKey");
    row.remove("legacy");
    row.remove("folder");
    row["schema"] = 2;
    row["payloadSha256"] =
        QString::fromLatin1(projectDigest(bytes).toHex());
    auto metadata = QJsonDocument(row).toJson(QJsonDocument::Compact);
    if (metadata.size() > 4 * 1024 * 1024) {
        error = "资产元数据过大";
        return {};
    }
    QByteArray out("WBASSET2", 8);
    char length[4];
    qToLittleEndian<quint32>(quint32(metadata.size()), length);
    out.append(length, 4);
    out += metadata;
    out += bytes;
    return out;
}
} // namespace
SharedLibrary::SharedLibrary(QString path) : root(QDir::cleanPath(path)) {}
bool SharedLibrary::validName(const QString &name) {
    static const QRegularExpression reserved("^(CON|PRN|AUX|NUL|COM[0-9]|LPT[0-9])(?:\\..*)?$",
                                             QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression invalid("[<>:\"/\\\\|?*\\x00-\\x1f]");
    return !name.isEmpty() && name.size() <= 128 && name == name.trimmed() && !name.startsWith('.') &&
           !name.endsWith('.') && !reserved.match(name).hasMatch() && !invalid.match(name).hasMatch();
}
bool SharedLibrary::validFolder(const QString &folder) {
    if (folder.isEmpty())
        return true;
    if (folder.size() > 256)
        return false;
    for (auto part : folder.split('/'))
        if (!validName(part))
            return false;
    return true;
}
bool SharedLibrary::isNativeAsset(const QString &path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) && f.read(8) == "WBASSET2";
}
bool SharedLibrary::readAsset(const QString &path, QJsonObject &row, World *world, QString &error) {
    QFile f(path);
    if (!regular(path) || f.size() > MaxAsset + 4 * 1024 * 1024 + 12 || !f.open(QIODevice::ReadOnly)) {
        error = "无法读取资产：" + path;
        return false;
    }
    if (f.read(8) != "WBASSET2") {
        if (f.size() > 64 * 1024 * 1024) {
            error = "旧版资产超过64MiB";
            return false;
        }
        f.seek(0);
        auto object = QJsonDocument::fromJson(f.readAll()).object();
        StructureAsset asset;
        if (!StructureAsset::fromJson(object.contains("asset") ? object.value("asset").toObject() : object,
                                      asset, error)) {
            error = "旧格式资产需通过导入转换：" + path + " · " + error;
            return false;
        }
        auto instance = object.value("instance").toObject();
        if (!instance.isEmpty()) {
            AssetPreset preset;
            if (!AssetPreset::fromJson(instance, preset, error))
                return false;
            asset.defaultRotation = preset.rotation;
            asset.defaultScale = preset.scale;
        }
        row = {{"id", asset.id},         {"name", asset.name},   {"kind", asset.isOpen() ? "open" : "closed"},
               {"collection", "assets"}, {"width", asset.width}, {"height", asset.height},
               {"depth", asset.depth}};
        if (world) {
            WorldOptions o;
            o.width = o.depth = 32;
            o.flat = true;
            *world = World::create(o);
            world->creation.assets.push_back(asset);
            for (auto v : object.value("caveMarkers").toArray()) {
                CaveMarker marker;
                if (!CaveMarker::fromJson(v.toObject(), marker, error))
                    return false;
                world->creation.caveMarkers.push_back(marker);
            }
            if (!validateCreation(world->creation, error))
                return false;
        }
        return true;
    }
    auto length = f.read(4);
    if (length.size() != 4) {
        error = "资产头损坏";
        return false;
    }
    auto n = qFromLittleEndian<quint32>(length.constData());
    if (n > 4 * 1024 * 1024 || n > f.size() - 12) {
        error = "资产元数据长度无效";
        return false;
    }
    row = QJsonDocument::fromJson(f.read(n)).object();
    if (row["schema"] != 2 || row.value("id").toString().isEmpty() ||
        row.value("collection").toString().isEmpty() || row.value("payloadSha256").toString().size() != 64) {
        error = "资产元数据损坏：" + path;
        return false;
    }
    if (!world)
        return true;
    auto bytes = f.readAll();
    if (projectDigest(bytes).toHex() !=
        row.value("payloadSha256").toString().toLatin1()) {
        error = "资产内容校验失败：" + path;
        return false;
    }
    if (!decodeProject(bytes,*world,error))
        return false;
    const auto id = row.value("id").toString();
    bool found = false;
    for (const auto &a : world->creation.assets)
        found |= a.id == id && row["collection"] == "assets";
    for (const auto &a : world->creation.graphs)
        found |= a.id == id && row["collection"] == "graphs";
    for(const auto &a:world->creation.mappings)
        found |= a.id==id && row["collection"]=="mappings" && row["kind"]=="mapping";
    for (const auto &a : world->creation.riverProfiles)
        found |= a.id == id && row["collection"] == "riverProfiles";
    for (const auto &a : world->creation.archivedNetworks.value("roadStyles").toArray())
        found |= a.toObject()["id"] == id && row["collection"] == "roadStyles";
    for (const auto &a : world->creation.pcgAssets)
        found |= a.id == id && row["collection"] == "pcgAssets";
    for (const auto &a : world->heights.instances)
        found |= a.id == id && row["collection"] == "terrains";
    if (!found)
        error = "资产头与内容中的根资产不匹配";
    return found;
}
bool SharedLibrary::saveAsset(const QString &path, QJsonObject row, const World &world, QString &error) {
    auto bytes = encodeAsset(row, world, error);
    return !bytes.isEmpty() && writeBytes(path, bytes, error);
}
bool SharedLibrary::read(QString &error) {
    error.clear();
    if (!regular(root)) {
        error = "资产库不能使用符号链接或联接";
        return false;
    }
    QJsonObject rows;
    QJsonArray folders, removed;
    QFile state(QDir(root).filePath(".worldbench-library.json"));
    const bool modern = state.exists();
    if (modern) {
        if (!state.open(QIODevice::ReadOnly) || state.size() > 32 * 1024 * 1024) {
            error = "无法读取资产库状态";
            return false;
        }
        auto o = QJsonDocument::fromJson(state.readAll()).object();
        if (o["schema"] != 2) {
            error = "资产库状态版本无效";
            return false;
        }
        removed = o.value("removed").toArray();
    }
    if (!modern) {
        QFile legacy(QDir(root).filePath("library.json"));
        if (legacy.exists()) {
            if (!regular(legacy.fileName()) || legacy.size() > 32 * 1024 * 1024 ||
                !legacy.open(QIODevice::ReadOnly)) {
                error = "旧资产库索引不可读";
                return false;
            }
            auto o = QJsonDocument::fromJson(legacy.readAll()).object();
            if (o["schema"] != 1 || !o["entries"].isObject()) {
                error = "旧资产库索引损坏";
                return false;
            }
            rows = o.value("entries").toObject();
            folders = o.value("folders").toArray();
            removed = o.value("removed").toArray();
            for (auto it = rows.begin(); it != rows.end(); ++it) {
                auto r = it.value().toObject();
                if (r["id"] != it.key() ||
                    !QRegularExpression("^[a-f0-9]{64}$").match(r.value("record").toString()).hasMatch() ||
                    !validFolder(r.value("folder").toString())) {
                    error = "旧资产库条目无效";
                    return false;
                }
                r["legacy"] = true;
                it.value() = r;
            }
        }
    }
    auto walk = [&](auto &&self, const QString &folder) -> bool {
        const auto directory = QDir(root).filePath(folder);
        std::error_code ec;
        const std::filesystem::path native(directory.toStdWString());
        // QDir silently returns an empty list when Windows denies enumeration.
        // Never interpret an unreadable existing directory as an empty asset library.
        if (!QFileInfo::exists(directory))
            return true;
        if (!QFileInfo(directory).isDir()) {
            error = "资产库路径不是目录：" + directory;
            return false;
        }
        std::filesystem::directory_iterator iterator(native, ec), end;
        if (ec) {
            error = "无法读取资产目录：" + directory + " · " + QString::fromStdString(ec.message());
            return false;
        }
        for (; iterator != end; iterator.increment(ec)) {
            if (ec) {
                error = "资产目录读取中断：" + directory;
                return false;
            }
            QFileInfo f(QString::fromStdWString(iterator->path().wstring()));
            if (f.fileName().startsWith('.') ||
                (folder.isEmpty() && f.fileName() == "records" &&
                 QFileInfo::exists(QDir(root).filePath("library.json"))) ||
                f.fileName() == "Worldbench.dependencies")
                continue;
            if (f.isSymLink() || f.isJunction()) {
                error = "资产目录含链接，请移出链接后刷新：" + f.fileName();
                return false;
            }
            const auto rel = folder.isEmpty() ? f.fileName() : folder + '/' + f.fileName();
            if (f.isDir()) {
                if (!validFolder(rel)) {
                    error = "文件夹名称无效：" + rel;
                    return false;
                }
                if (!folders.contains(rel))
                    folders.append(rel);
                if (!self(self, rel))
                    return false;
            } else if (f.suffix().compare("wbasset", Qt::CaseInsensitive) == 0) {
                QJsonObject r;
                if (!readAsset(f.absoluteFilePath(), r, nullptr, error))
                    return false;
                r.remove("schema");
                r.remove("payloadSha256");
                auto id = r.value("id").toString();
                if (rows.contains(id)) {
                    error = "重复资产身份，请使用导入生成副本：" + rel;
                    return false;
                }
                if (!validName(f.completeBaseName())) {
                    error = "资产文件名无效：" + rel;
                    return false;
                }
                r["name"] = f.completeBaseName();
                r["folder"] = folder;
                r["path"] = rel;
                const auto record = scanDigest(f);
                if (record.isEmpty()) {
                    error = "资产读取失败或已变化，请刷新：" + rel;
                    return false;
                }
                r["record"] = record;
                r["previewKey"] = r.value("record");
                rows[id] = r;
            }
        }
        if (ec) {
            error = "资产目录读取中断：" + directory;
            return false;
        }
        return true;
    };
    if (!walk(walk, ""))
        return false;
    // A file explicitly restored from .trash is authoritative again. Keep
    // tombstones only for absent assets so their future edits can be saved.
    for (int i = removed.size() - 1; i >= 0; --i)
        if (rows.contains(removed[i].toString()))
            removed.removeAt(i);
    catalog = {{"schema", 2}, {"entries", rows}, {"folders", sortedFolders(folders)}, {"removed", removed}};
    return true;
}
bool SharedLibrary::writable(QString &error) const {
    if (!QDir::isAbsolutePath(root) || !regular(root) || !QDir().mkpath(root)) {
        error = "资产目录不可写：" + root;
        return false;
    }
    QTemporaryFile f(QDir(root).filePath(".write-check-XXXXXX"));
    if (!f.open() || f.write("probe") != 5 || !f.flush()) {
        error = "资产目录不可写：" + root;
        return false;
    }
    return true;
}
bool SharedLibrary::begin(QString &error) {
    if (!writable(error))
        return false;
    lock = std::make_unique<QLockFile>(QDir(root).filePath(".library.lock"));
    if (!lock->tryLock(0)) {
        error = "另一个窗口正在写入资产库，或目录不可写";
        return false;
    }
    if (!read(error))
        return false;
    previousEntries = entries();
    previousFolders = catalog.value("folders").toArray();
    return true;
}
QString SharedLibrary::assetPath(const QString &id) const {
    auto r = entries()[id].toObject();
    return QDir(root).filePath(r.value("legacy").toBool()
                                   ? "records/" + r.value("record").toString() + ".wblib"
                                   : r.value("path").toString());
}
bool SharedLibrary::load(const QString &id, World &world, QString &error) const {
    auto row = entries()[id].toObject();
    auto path = assetPath(id);
    if (row.isEmpty() || !regular(path) || digest(path) != row.value("record").toString()) {
        error = "资产文件已变化或缺失，请刷新：" + row.value("name").toString();
        return false;
    }
    if (row.value("legacy").toBool())
        return loadProject(path, world, error);
    QJsonObject metadata;
    if (!readAsset(path, metadata, &world, error))
        return false;
    // File names are authoritative; stable identities survive moves outside the editor.
    for (auto &a : world.creation.assets)
        if (a.id == id)
            a.name = row.value("name").toString();
    for (auto &a : world.creation.graphs)
        if (a.id == id)
            a.name = row.value("name").toString();
    for(auto &a:world.creation.mappings)
        if(a.id==id)a.name=row.value("name").toString();
    for (auto &a : world.creation.riverProfiles)
        if (a.id == id) a.name = row.value("name").toString();
    for (auto &a : world.creation.pcgAssets)
        if (a.id == id)
            a.name = row.value("name").toString();
    for (auto &a : world.heights.instances)
        if (a.id == id)
            a.name = row.value("name").toString();
    return true;
}
bool SharedLibrary::put(QJsonObject row, const World &payload, const QString &expected, QString &error) {
    const auto id = row.value("id").toString();
    if (!lock || !lock->isLocked() || entries()[id].toObject()["record"].toString() != expected) {
        error = "资产已被其他窗口修改，请刷新后重试";
        return false;
    }
    if (id.isEmpty() || !validName(row.value("name").toString()) ||
        !validFolder(row.value("folder").toString())) {
        error = "资产名称或文件夹无效";
        return false;
    }
    auto bytes = encodeAsset(row, payload, error);
    if (bytes.isEmpty())
        return false;
    if (!staging)
        staging = std::make_unique<QTemporaryDir>(QDir(root).filePath(".staging-XXXXXX"));
    if (!staging->isValid()) {
        error = "无法创建资产暂存目录";
        return false;
    }
    auto temp = staging->filePath(QUuid::createUuid().toString(QUuid::Id128));
    if (!writeBytes(temp, bytes, error))
        return false;
    pending[id] = temp;
    row["record"] = QString::fromLatin1(projectDigest(bytes).toHex());
    row["previewKey"] = row.value("record");
    row["path"] = relativeAsset(row);
    row.remove("legacy");
    auto items = entries();
    items[id] = row;
    catalog["entries"] = items;
    auto removed = catalog.value("removed").toArray();
    for (int i = removed.size() - 1; i >= 0; --i)
        if (removed[i] == id)
            removed.removeAt(i);
    catalog["removed"] = removed;
    return true;
}
bool SharedLibrary::commit(QString &error) {
    if (!lock || !lock->isLocked()) {
        error = "资产库事务未开始";
        return false;
    }
    // Validate the disk snapshot before changing any file. Files are the authority.
    SharedLibrary fresh(root);
    if (!fresh.read(error) || fresh.entries() != previousEntries ||
        fresh.catalog.value("folders").toArray() != previousFolders) {
        error = "资产库在操作期间发生变化，请刷新后重试";
        return false;
    }
    auto items = entries();
    QSet<QString> paths;
    for (auto it = items.begin(); it != items.end(); ++it) {
        auto r = it.value().toObject();
        auto rel = relativeAsset(r);
        if (!validName(r.value("name").toString()) || !validFolder(r.value("folder").toString()) ||
            paths.contains(rel.toCaseFolded())) {
            error = "目标文件名无效或已存在：" + rel;
            return false;
        }
        paths.insert(rel.toCaseFolded());
        if (r.value("legacy").toBool()) {
            World payload;
            if (!load(it.key(), payload, error))
                return false;
            auto bytes = encodeAsset(r, payload, error);
            if (bytes.isEmpty())
                return false;
            if (!staging)
                staging = std::make_unique<QTemporaryDir>(QDir(root).filePath(".staging-XXXXXX"));
            if (!staging->isValid()) {
                error = "无法创建迁移暂存目录";
                return false;
            }
            auto tmp = staging->filePath(QUuid::createUuid().toString(QUuid::Id128));
            if (!writeBytes(tmp, bytes, error))
                return false;
            pending[it.key()] = tmp;
            r.remove("legacy");
            r["record"] =
                QString::fromLatin1(projectDigest(bytes).toHex());
            r["previewKey"] = r.value("record");
        }
        r["path"] = rel;
        it.value() = r;
    }
    const auto backup = trashRoot(root);
    QList<QPair<QString, QString>> moved;
    QStringList written, createdDirs;
    auto mkdir = [&](const QString &path) {
        if (QFileInfo::exists(path))
            return QFileInfo(path).isDir() && regular(path);
        if (!regular(path) || !QDir().mkpath(path))
            return false;
        createdDirs.prepend(path);
        return true;
    };
    auto rollback = [&] {
        for (auto p : written)
            QFile::remove(p);
        for (auto it = moved.crbegin(); it != moved.crend(); ++it)
            QFile::rename(it->second, it->first);
        for (auto p : createdDirs)
            QDir().rmdir(p);
    };
    auto fail = [&](QString message) {
        rollback();
        error = message + "；已尝试恢复，恢复文件位于 " + backup;
        return false;
    };
    // Reject overwrites of unrelated disk files before moving originals.
    for (auto it = items.begin(); it != items.end(); ++it) {
        auto old = previousEntries.value(it.key()).toObject();
        auto dest = QDir(root).filePath(it.value().toObject()["path"].toString());
        auto oldPath =
            old.value("legacy").toBool() ? QString{} : QDir(root).filePath(old.value("path").toString());
        if (QFileInfo::exists(dest) && dest.compare(oldPath, Qt::CaseInsensitive) != 0) {
            error = "目标已存在，未覆盖：" + dest;
            return false;
        }
    }
    for (auto it = previousEntries.begin(); it != previousEntries.end(); ++it) {
        auto old = it.value().toObject();
        auto next = items.value(it.key()).toObject();
        if (old.value("legacy").toBool())
            continue;
        if (!next.isEmpty() && !pending.contains(it.key()) && next["path"] == old["path"])
            continue;
        auto from = QDir(root).filePath(old.value("path").toString()),
             to = QDir(backup).filePath(old.value("path").toString());
        if (!regular(from) || digest(from) != old.value("record").toString())
            return fail("资产已被其他窗口修改，请刷新后重试：" + from);
        if (!mkdir(QFileInfo(to).absolutePath()) || !QFile::rename(from, to))
            return fail("无法移动原资产：" + from);
        moved.append({from, to});
    }
    for (auto f : catalog.value("folders").toArray()) {
        if (!validFolder(f.toString()) || !mkdir(QDir(root).filePath(f.toString())))
            return fail("无法创建文件夹");
    }
    for (auto it = items.begin(); it != items.end(); ++it) {
        auto row = it.value().toObject(), old = previousEntries.value(it.key()).toObject();
        if (!pending.contains(it.key()) && row["path"] == old["path"] && !old.value("legacy").toBool())
            continue;
        auto dest = QDir(root).filePath(row.value("path").toString());
        if (!mkdir(QFileInfo(dest).absolutePath()))
            return fail("无法创建资产父目录");
        if (pending.contains(it.key())) {
            if (!QFile::copy(pending[it.key()], dest))
                return fail("无法提交暂存资产");
        } else {
            auto source = QDir(backup).filePath(old.value("path").toString());
            if (!QFile::copy(source, dest))
                return fail("移动资产失败");
        }
        written.append(dest);
    }
    auto state = QJsonDocument(QJsonObject{{"schema", 2}, {"removed", catalog["removed"]}})
                     .toJson(QJsonDocument::Compact);
    if (!writeBytes(QDir(root).filePath(".worldbench-library.json"), state, error))
        return fail(error);
    for (auto f : previousFolders)
        if (!catalog.value("folders").toArray().contains(f))
            QDir().rmdir(QDir(root).filePath(f.toString()));
    catalog["entries"] = items;
    catalog["folders"] = sortedFolders(catalog.value("folders").toArray());
    pending.clear();
    staging.reset();
    lock.reset();
    return true;
}
bool SharedLibrary::copyTo(SharedLibrary &to, QString &error) {
    if (!read(error) || !to.begin(error))
        return false;
    auto snapshot = catalog;
    auto rows = entries();
    for (auto it = rows.begin(); it != rows.end(); ++it) {
        auto existing = to.entries()[it.key()].toObject();
        if (!existing.isEmpty()) {
            if (existing["record"] != it.value().toObject()["record"]) {
                error = "目标有不同版本的同一资产";
                return false;
            }
            continue;
        }
        World w;
        if (!load(it.key(), w, error) || !to.put(it.value().toObject(), w, "", error))
            return false;
    }
    auto folders = to.catalog.value("folders").toArray();
    for (auto f : catalog.value("folders").toArray())
        if (!folders.contains(f))
            folders.append(f);
    to.catalog["folders"] = folders;
    auto deleted = to.catalog.value("removed").toArray();
    for (const auto &id : catalog.value("removed").toArray())
        if (!to.entries().contains(id.toString()) && !deleted.contains(id))
            deleted.append(id);
    to.catalog["removed"] = deleted;

    SharedLibrary current(root);
    if (!current.read(error) || current.catalog != snapshot) {
        error = "复制期间源资产库变化，原库保留";
        return false;
    }
    return to.commit(error);
}
bool SharedLibrary::moveFolder(const QString &from, const QString &to, QString &error) {
    if (from.isEmpty() || to.isEmpty() || !validFolder(from) || !validFolder(to) ||
        to.startsWith(from + '/', Qt::CaseInsensitive)) {
        error = "文件夹目标无效";
        return false;
    }
    if (!begin(error))
        return false;
    if (!QFileInfo::exists(QDir(root).filePath(".worldbench-library.json"))) {
        if (!commit(error) || !begin(error))
            return false;
    }
    auto a = QDir(root).filePath(from), b = QDir(root).filePath(to);
    if (!regular(a) || !regular(b) || !QFileInfo(a).isDir() || QFileInfo::exists(b) ||
        !QFileInfo(QFileInfo(b).absolutePath()).isDir() || !QDir().rename(a, b)) {
        error = "无法移动文件夹，目标可能已存在或文件被占用";
        return false;
    }
    lock.reset();
    return read(error);
}
bool SharedLibrary::trashFolder(const QString &folder, QString &error) {
    if (folder.isEmpty() || !validFolder(folder)) {
        error = "不能删除资产库根目录";
        return false;
    }
    if (!begin(error))
        return false;
    if (!QFileInfo::exists(QDir(root).filePath(".worldbench-library.json"))) {
        if (!commit(error) || !begin(error))
            return false;
    }
    auto a = QDir(root).filePath(folder), b = QDir(trashRoot(root)).filePath(folder);
    if (!regular(a) || !QFileInfo(a).isDir() || !QDir().mkpath(QFileInfo(b).absolutePath()) ||
        !QDir().rename(a, b)) {
        error = "无法移入回收目录";
        return false;
    }
    auto removed = catalog.value("removed").toArray();
    auto rows = entries();
    for (auto it = rows.begin(); it != rows.end(); ++it) {
        auto f = it.value().toObject()["folder"].toString();
        if (f == folder || f.startsWith(folder + '/'))
            removed.append(it.key());
    }
    if (!writeBytes(QDir(root).filePath(".worldbench-library.json"),
                    QJsonDocument(QJsonObject{{"schema", 2}, {"removed", removed}}).toJson(), error)) {
        QDir().rename(b, a);
        return false;
    }
    lock.reset();
    return read(error);
}
} // namespace wb
