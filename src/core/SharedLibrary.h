#pragma once
#include "Project.h"
#include <QJsonObject>
#include <QLockFile>

namespace wb {
// An atomic catalog points at immutable, self-contained native records. Readers
// never observe a partially written payload; project files remain independent.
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
    static bool validFolder(const QString &folder);

  private:
    std::unique_ptr<QLockFile> lock;
    QJsonObject previousEntries;
};
} // namespace wb
