#include "SharedLibrary.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QTemporaryFile>
#include <QUuid>

namespace wb {
namespace {
QString digest(const QString &path) {
    QFile file(path);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    return file.open(QIODevice::ReadOnly) && hash.addData(&file) ? QString::fromLatin1(hash.result().toHex())
                                                                 : QString{};
}
bool regular(const QString &path) {
    QString current = QFileInfo(path).absoluteFilePath();
    while (!current.isEmpty()) {
        const QFileInfo info(current);
        if (info.isSymLink() || info.isJunction())
            return false;
        const auto parent = info.absolutePath();
        if (parent == current)
            break;
        current = parent;
    }
    return true;
}
bool writeJson(const QString &path, const QJsonObject &object, QString &error) {
    QSaveFile file(path);
    const auto bytes = QJsonDocument(object).toJson(QJsonDocument::Compact);
    if (bytes.size() > 32 * 1024 * 1024) {
        error = "资产库索引达到32MiB预算，目录未覆盖";
        return false;
    }
    if (!regular(path) || !file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() ||
        !file.commit()) {
        error = "无法写入资产库：" + path + " · " + file.errorString();
        return false;
    }
    return true;
}
} // namespace
SharedLibrary::SharedLibrary(QString path) : root(QDir::cleanPath(path)) {}
bool SharedLibrary::validFolder(const QString &folder) {
    if (folder.isEmpty())
        return true;
    if (folder.size() > 256)
        return false;
    for (const auto &part : folder.split('/'))
        if (part.isEmpty() || part != part.trimmed() || part == "." || part == ".." || part.contains('\\'))
            return false;
    return true;
}
bool SharedLibrary::read(QString &error) {
    const auto path = QDir(root).filePath("library.json");
    if (!regular(root) || !regular(path) || !regular(QDir(root).filePath("records"))) {
        error = "资产库目录不能是符号链接或联接";
        return false;
    }
    QFile file(path);
    if (!file.exists()) {
        catalog = {{"schema", 1}, {"entries", QJsonObject{}}, {"folders", QJsonArray{}}};
        return true;
    }
    if (file.size() > 32 * 1024 * 1024 || !file.open(QIODevice::ReadOnly)) {
        error = "资产库目录不可读或目录索引过大：" + path;
        return false;
    }
    const auto data = QJsonDocument::fromJson(file.readAll()).object();
    if (data["schema"].toInt() != 1 || !data["entries"].isObject() || !data["folders"].isArray()) {
        error = "资产库索引损坏或版本不支持，原文件未改动：" + path;
        return false;
    }
    static const QRegularExpression hash("^[a-f0-9]{64}$");
    const auto items = data["entries"].toObject();
    for (auto it = items.begin(); it != items.end(); ++it) {
        const auto row = it.value().toObject();
        if (row["id"].toString() != it.key() || !hash.match(row["record"].toString()).hasMatch() ||
            !validFolder(row["folder"].toString())) {
            error = "资产库记录无效";
            return false;
        }
    }
    for (const auto value : data["folders"].toArray())
        if (!value.isString() || !validFolder(value.toString())) {
            error = "资产库文件夹无效";
            return false;
        }
    catalog = data;
    return true;
}
bool SharedLibrary::writable(QString &error) const {
    for (const auto &directory : {root, QDir(root).filePath("records")}) {
        if (!QDir::isAbsolutePath(directory) || !regular(directory) || !QDir().mkpath(directory)) {
            error = "资产库目录不可写：" + directory;
            return false;
        }
        QTemporaryFile probe(QDir(directory).filePath(".write-check-XXXXXX"));
        if (!probe.open() || probe.write("probe") != 5 || !probe.flush()) {
            error = "资产库目录不可写：" + directory;
            return false;
        }
    }
    return true;
}
bool SharedLibrary::begin(QString &error) {
    if (!QDir::isAbsolutePath(root) || !regular(root) || !QDir().mkpath(root)) {
        error = "资产库目录不可写，请在偏好设置中选择其他位置：" + root;
        return false;
    }
    lock = std::make_unique<QLockFile>(QDir(root).filePath("library.lock"));
    if (!lock->tryLock(0)) {
        error = lock->error() == QLockFile::LockFailedError
                    ? "另一个窗口正在写入资产库，请稍后重试"
                    : "资产库目录不可写，请在偏好设置中选择其他位置：" + root;
        return false;
    }
    if (!read(error) || !QDir().mkpath(QDir(root).filePath("records")))
        return false;
    previousEntries = entries();
    return true;
}
bool SharedLibrary::commit(QString &error) {
    if (!lock || !lock->isLocked()) {
        error = "资产库事务未开始";
        return false;
    }
    if (!writeJson(QDir(root).filePath("library.json"), catalog, error))
        return false;
    // Only reclaim formerly referenced native records, never arbitrary files.
    QSet<QString> retained;
    const auto current = entries();
    for (auto it = current.begin(); it != current.end(); ++it)
        retained.insert(it.value().toObject()["record"].toString());
    for (auto it = previousEntries.begin(); it != previousEntries.end(); ++it) {
        const auto hash = it.value().toObject()["record"].toString();
        const auto path = QDir(root).filePath("records/" + hash + ".wblib");
        if (!retained.contains(hash) && regular(path) && digest(path) == hash)
            QFile::remove(path);
    }
    lock.reset();
    return true;
}
bool SharedLibrary::put(QJsonObject row, const World &payload, const QString &expected, QString &error) {
    if (!lock || !lock->isLocked()) {
        error = "资产库事务未开始";
        return false;
    }
    auto items = entries();
    const auto id = row["id"].toString();
    if (items[id].toObject()["record"].toString() != expected) {
        error = "资产已被其他窗口修改，请刷新资产库后重试：" + row["name"].toString();
        return false;
    }
    const auto temporary =
        QDir(root).filePath("records/" + QUuid::createUuid().toString(QUuid::Id128) + ".pending");
    if (!saveProject(temporary, payload, error))
        return false;
    const auto hash = digest(temporary);
    const auto finalPath = QDir(root).filePath("records/" + hash + ".wblib");
    if (hash.isEmpty() || !regular(finalPath) ||
        (QFileInfo::exists(finalPath) ? digest(finalPath) != hash : !QFile::rename(temporary, finalPath))) {
        QFile::remove(temporary);
        error = "资产记录写入或校验失败";
        return false;
    }
    QFile::remove(temporary);
    row["record"] = hash;
    row["previewKey"] = hash;
    items[id] = row;
    catalog["entries"] = items;
    auto removed = catalog["removed"].toArray();
    for (int i = removed.size() - 1; i >= 0; --i)
        if (removed[i] == id)
            removed.removeAt(i);
    catalog["removed"] = removed;
    return true;
}
bool SharedLibrary::load(const QString &id, World &payload, QString &error) const {
    const auto row = entries()[id].toObject();
    const auto hash = row["record"].toString();
    const auto path = QDir(root).filePath("records/" + hash + ".wblib");
    if (hash.isEmpty() || !regular(path) || digest(path) != hash) {
        error = "资产文件缺失或损坏：" + row["name"].toString();
        return false;
    }
    return loadProject(path, payload, error);
}
bool SharedLibrary::copyTo(SharedLibrary &destination, QString &error) {
    // An unwriteable default install directory may not have a library yet.
    // Changing to a user-writable location must still work in that case.
    if (QFileInfo::exists(QDir(root).filePath("library.json"))) {
        if (!begin(error) && !read(error))
            return false;
        error.clear();
    } else if (!read(error))
        return false;
    const auto sourceCatalog = catalog;
    if (!destination.begin(error))
        return false;
    auto merged = destination.entries();
    const auto source = entries();
    for (auto it = source.begin(); it != source.end(); ++it) {
        const auto row = it.value().toObject();
        if (merged.contains(it.key()) && merged[it.key()] != it.value()) {
            error = "目标库有不同版本的同一资产，未切换位置：" + row["name"].toString();
            return false;
        }
        const auto hash = row["record"].toString();
        const auto relative = "records/" + hash + ".wblib";
        const auto from = QDir(root).filePath(relative), to = QDir(destination.root).filePath(relative);
        if (!regular(from) || digest(from) != hash || !regular(to) ||
            (QFileInfo::exists(to) ? digest(to) != hash : !QFile::copy(from, to)) || digest(to) != hash) {
            error = "复制资产或校验失败，原库保留：" + row["name"].toString();
            return false;
        }
        merged[it.key()] = row;
    }
    auto folders = destination.catalog["folders"].toArray();
    for (const auto value : catalog["folders"].toArray())
        if (!folders.contains(value))
            folders.append(value);
    auto removed = destination.catalog["removed"].toArray();
    for (const auto value : catalog["removed"].toArray())
        if (!merged.contains(value.toString()) && !removed.contains(value))
            removed.append(value);
    destination.catalog["removed"] = removed;
    destination.catalog["entries"] = merged;
    destination.catalog["folders"] = folders;
    // If the source is read-only we cannot hold its write lock. Validate the
    // catalog again before publishing a copied snapshot; never modify the source.
    SharedLibrary current(root);
    if (!current.read(error) || current.catalog != sourceCatalog) {
        error = "复制期间源资产库发生变化，请重试；原库保留";
        return false;
    }
    return destination.commit(error);
}
} // namespace wb
