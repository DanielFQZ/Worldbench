#include "core/SharedLibrary.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <iostream>
#include <stdexcept>
static int checks = 0;
static void check(bool ok, const char *message) {
    ++checks;
    if (!ok)
        throw std::runtime_error(message);
}
static QByteArray bytes(const QString &path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return f.readAll();
}
static void write(const QString &path, const QByteArray &data) {
    QFile f(path);
    check(f.open(QIODevice::WriteOnly) && f.write(data) == data.size(), "write fixture");
}
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    try {
        QTemporaryDir tmp;
        check(tmp.isValid(), "isolated fixture");
        QString error;
        wb::WorldOptions options;
        options.width = options.depth = 32;
        options.flat = true;
        auto world = wb::World::create(options);
        wb::StructureAsset a;
        a.id = "asset-fixture";
        a.name = "石柱";
        a.width = 1;
        a.depth = 1;
        a.height = 2;
        a.blocks.push_back({0, 0, 0, "minecraft:stone"});
        a.blocks.push_back({0, 1, 0, "minecraft:stone"});
        world.creation.assets.push_back(a);
        QJsonObject row{{"id", a.id}, {"name", a.name}, {"kind", "open"}, {"collection", "assets"},
                        {"width", 1}, {"height", 2},    {"depth", 1},     {"folder", ""}};
        const auto root = tmp.filePath("Content");
        {
            wb::SharedLibrary store(root);
            check(store.begin(error) && store.put(row, world, {}, error) && store.commit(error),
                  "write named wbasset");
        }
        {
            wb::SharedLibrary store(root);
            check(store.begin(error), "roundtrip catalog transaction");
            check(store.put(row, world, store.entries()[a.id].toObject()["record"].toString(), error) &&
                      store.commit(error),
                  "update native asset");
            const auto committed = store.catalog;
            check(store.read(error), "rescan after own write");
            check(store.catalog == committed, "refresh after own write does not change catalog or revision");
        }
        const auto original = bytes(root + "/石柱.wbasset");
        check(original.startsWith("WBASSET2"), "native version marker");
        {
            wb::SharedLibrary store(root);
            check(store.read(error), "rescan native files");
            wb::World loaded;
            check(store.load(a.id, loaded, error) && loaded.creation.assets.front().blocks == a.blocks,
                  "native payload roundtrip");
        }
        // A failure after moving an original must restore it exactly.
        {
            wb::SharedLibrary store(root);
            check(store.begin(error), "rollback transaction");
            auto rows = store.entries();
            auto r = rows[a.id].toObject();
            r["folder"] = "blocked";
            rows[a.id] = r;
            store.catalog["entries"] = rows;
            store.catalog["folders"] = QJsonArray{"blocked"};
            write(root + "/blocked", "unrelated file");
            check(!store.commit(error), "non-directory target fails");
            check(bytes(root + "/石柱.wbasset") == original && bytes(root + "/blocked") == "unrelated file",
                  "rollback preserves original and unrelated file");
        }
        // Reject stale snapshots before any write.
        {
            wb::SharedLibrary store(root);
            check(store.begin(error), "stale transaction");
            write(root + "/石柱.wbasset", original + "changed");
            check(!store.commit(error), "external modification rejects stale commit");
            check(bytes(root + "/石柱.wbasset") == original + "changed", "external content not overwritten");
            write(root + "/石柱.wbasset", original);
        }
        {
            wb::SharedLibrary store(root);
            check(store.begin(error), "collision transaction");
            auto other = row;
            other["id"] = "other";
            auto payload = world;
            payload.creation.assets.front().id = "other";
            check(store.put(other, payload, {}, error) && !store.commit(error),
                  "duplicate destination names rejected");
            check(bytes(root + "/石柱.wbasset") == original, "collision preserves file");
        }
        // Legacy indexed library is converted without changing its original records.
        const auto legacy = tmp.filePath("legacy");
        check(QDir().mkpath(legacy + "/records"), "legacy fixture directory");
        const auto record = legacy + "/record.wblib";
        check(wb::saveProject(record, world, error), "old indexed payload");
        const auto raw = bytes(record);
        auto hash = QString::fromLatin1(QCryptographicHash::hash(raw, QCryptographicHash::Sha256).toHex());
        check(QFile::rename(record, legacy + "/records/" + hash + ".wblib"), "old content-addressed record");
        auto legacyRow = row;
        legacyRow["record"] = hash;
        legacyRow["folder"] = "旧目录";
        write(legacy + "/library.json", QJsonDocument(QJsonObject{{"schema", 1},
                                                                  {"entries", QJsonObject{{a.id, legacyRow}}},
                                                                  {"folders", QJsonArray{"旧目录"}}})
                                            .toJson());
        auto oldIndex = bytes(legacy + "/library.json");
        {
            wb::SharedLibrary store(legacy);
            check(store.begin(error) && store.commit(error), "migrate old library in place");
            check(QFileInfo::exists(legacy + "/旧目录/石柱.wbasset"), "legacy folder materialized");
            check(bytes(legacy + "/library.json") == oldIndex &&
                      bytes(legacy + "/records/" + hash + ".wblib") == raw,
                  "legacy originals retained");
            check(store.read(error) && store.entries().size() == 1,
                  "migration marker prevents duplicate legacy enumeration");
        }
        const auto oldAsset = root + "/旧结构.wbasset";
        auto legacyAsset = a;
        legacyAsset.id = "legacy-asset";
        write(oldAsset, QJsonDocument(QJsonObject{{"version", 1}, {"asset", legacyAsset.toJson()}}).toJson());
        {
            wb::SharedLibrary store(root);
            check(store.read(error) && store.entries().size() == 2,
                  "legacy wbasset visible in actual Content");
            wb::World loaded;
            check(store.load("legacy-asset", loaded, error) &&
                      loaded.creation.assets.front().blocks == a.blocks,
                  "legacy wbasset remains readable");
        }
        {
            auto erase = [&] {
                wb::SharedLibrary store(root);
                check(store.begin(error), "delete transaction");
                auto rows = store.entries();
                rows.remove(a.id);
                store.catalog["entries"] = rows;
                store.catalog["removed"] = QJsonArray{a.id};
                check(store.commit(error), "delete native asset into trash");
            };
            erase();
            check(!QFileInfo::exists(root + "/石柱.wbasset"), "deleted native file absent");
            write(root + "/石柱.wbasset", original);
            wb::SharedLibrary restored(root);
            check(restored.read(error) && !restored.catalog["removed"].toArray().contains(a.id),
                  "manual restoration clears obsolete deletion marker");
            auto edited = world;
            edited.creation.assets.front().height = 3;
            check(restored.begin(error) &&
                      restored.put(row, edited, restored.entries()[a.id].toObject()["record"].toString(),
                                   error) &&
                      restored.commit(error),
                  "restored asset remains editable and persistent");
            check(bytes(root + "/石柱.wbasset") != original, "restored edit saved to native file");
            erase();
            wb::SharedLibrary source(root), destination(tmp.filePath("relocated"));
            check(source.copyTo(destination, error) &&
                      destination.catalog["removed"].toArray().contains(a.id),
                  "relocation preserves deletion markers without reviving missing assets");
        }
        check(!wb::SharedLibrary::validName("NUL") && !wb::SharedLibrary::validFolder("../outside") &&
                  !wb::SharedLibrary::validName("a:b"),
              "Windows filenames and containment");
        std::cout << "PASS " << checks << " filesystem asset checks\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "FAIL after " << checks << ": " << e.what() << "\n";
        return 1;
    }
}
