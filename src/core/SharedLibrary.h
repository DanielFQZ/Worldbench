#pragma once
#include "Project.h"
#include <QJsonArray>
#include <QJsonObject>
#include <QLockFile>
#include <QTemporaryDir>

namespace wb {
// Real directories and self-contained .wbasset files are authoritative.
// Catalogs are scan results; writes are staged and originals retained for recovery.
class SharedLibrary {
  public:
    explicit SharedLibrary(QString root);
    QString root;
    QJsonObject catalog;
    bool read(QString &error);
    bool writable(QString &error) const;
    bool begin(QString &error);
    bool commit(QString &error);
    bool put(QJsonObject row, const World &payload, const QString &expected, QString &error);
    bool load(const QString &id, World &payload, QString &error) const;
    bool copyTo(SharedLibrary &destination, QString &error);
    QJsonObject entries() const { return catalog["entries"].toObject(); }
    bool moveFolder(const QString &from, const QString &to, QString &error);
    bool trashFolder(const QString &folder, QString &error);
    QString assetPath(const QString &id) const;
    static bool readAsset(const QString &path, QJsonObject &row, World *payload, QString &error);
    static bool saveAsset(const QString &path, QJsonObject row, const World &payload, QString &error);
    static bool isNativeAsset(const QString &path);
    static bool validName(const QString &name);
    static bool validFolder(const QString &folder);

  private:
    std::unique_ptr<QLockFile> lock;
    QJsonObject previousEntries;
    QJsonArray previousFolders;
    QMap<QString, QString> pending;
    std::unique_ptr<QTemporaryDir> staging;
};
} // namespace wb
