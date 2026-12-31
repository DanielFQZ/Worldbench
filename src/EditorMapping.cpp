#include "Editor.h"
#include "core/BlockPalette.h"
#include "core/MappingScan.h"
#include <QBuffer>
#include <QScopedValueRollback>
#include <QtConcurrent>
#include <algorithm>
#include <limits>

namespace {
struct MappingResult {
    QJsonObject parameters;
    QString message;
    int added = 0, distinct = 0, eligible = 0, mapped = 0, preserved = 0, skipped = 0;
    qint64 samples = 0;
};

QString sourceKind(const QString &kind) {
    if (kind == "terrain") return kind;
    if (kind == "material" || kind == "materialRange" || kind == "range" || kind == "graph") return "graph";
    return {};
}

// Membership is independent of the colour metric. Intersect these sets with the
// picker criteria on the active resource catalog, never with placeholder models.
bool inMappingScope(const QString &name, const QString &action) {
    if (action == "closest") return true;
    if (!name.startsWith("minecraft:")) return false;
    if (wb::naturalSurface(name, false)) return true;
    if (action != "building") return false;
    const auto path = name.mid(10);
    static const QSet<QString> construction{
        "bricks", "cobblestone", "mossy_cobblestone", "smooth_stone", "chiseled_stone_bricks",
        "quartz_block", "quartz_pillar", "chiseled_quartz_block", "smooth_quartz", "prismarine",
        "dark_prismarine", "purpur_block", "purpur_pillar", "deepslate_tiles", "packed_mud",
        "iron_block", "copper_block", "gold_block", "bamboo_mosaic", "cut_sandstone",
        "cut_red_sandstone", "smooth_sandstone", "smooth_red_sandstone", "chiseled_sandstone",
        "chiseled_red_sandstone", "gilded_blackstone", "chiseled_deepslate", "cobbled_deepslate"};
    if (construction.contains(path)) return true;
    for (auto suffix : {"_bricks", "_planks", "_wood", "_log", "_hyphae", "_stem", "_concrete",
                        "_terracotta", "_wool", "_cut_copper", "_copper", "_tiles"})
        if (path.endsWith(suffix)) return true;
    return path.startsWith("polished_") || path.startsWith("chiseled_");
}

MappingResult assignBlocks(const wb::World &world, const QJsonObject &params, const QString &action,
                           const std::atomic_bool &stop) {
    MappingResult result;
    const auto pack = world.assets;
    if (!pack || pack->atlas.isNull() || pack->catalog.isEmpty()) {
        result.message = "请先在「资源」中载入含方块模型和贴图的客户端或基础资源包";
        return result;
    }
    auto rows = params.value("candidates").toArray();
    if (rows.isEmpty()) {
        result.message = "请先添加目标颜色";
        return result;
    }
    struct Candidate { QString id; QRgb tone; };
    std::vector<Candidate> choices;
    for (auto it = pack->catalog.cbegin(); it != pack->catalog.cend(); ++it) {
        if (stop.load()) return {};
        const auto &model = it->preview;
        if (!model || !model->full || model->translucent || model->fallback || model->faces.empty() ||
            it.key() == "minecraft:air" || !inMappingScope(it.key(), action)) continue;
        wb::BlockState state;
        QString error;
        if (!wb::parseCreationBlock(it.key(), state, error) || !pack->validate(it->defaults, error)) continue;
        bool fallback;
        const auto tone = wb::surfaceTone(world, it.key(), false, &fallback);
        if (!fallback) choices.push_back({it.key(), tone});
    }
    result.eligible = int(choices.size());
    if (choices.empty()) {
        result.message = "当前范围没有可用的完整方块顶面，请检查资源或更换映射范围";
        return result;
    }
    const int metric = params.value("metric").toInt();
    const bool preserve = params.value("preserveManual").toBool(true);
    for (int i = 0; i < rows.size(); ++i) {
        if (stop.load()) return {};
        auto row = rows.at(i).toObject();
        if (preserve && !row["block"].toString().isEmpty() && !row["autoMapped"].toBool()) {
            ++result.preserved;
            continue;
        }
        int target = row["color"].toInt(-1);
        if (target < 0) {
            // Old palettes can use an implicit target derived from a real block.
            const auto sample = wb::materialTone(world, row);
            if (sample.fallback) {
                ++result.skipped;
                continue;
            }
            target = int(sample.color & 0xffffff);
        }
        const Candidate *nearest = nullptr;
        double cost = std::numeric_limits<double>::infinity();
        for (const auto &candidate : choices) {
            const auto distance = wb::mappingColorDistance(QRgb(target), candidate.tone, metric);
            if (distance < cost || (distance == cost && nearest && candidate.id < nearest->id)) {
                nearest = &candidate;
                cost = distance;
            }
        }
        if (!nearest) {
            ++result.skipped;
            continue;
        }
        row["color"] = target;
        row["block"] = nearest->id;
        row["autoMapped"] = true;
        row.remove("mixture");
        row.remove("mixtureSize");
        rows[i] = row;
        ++result.mapped;
    }
    result.parameters = params;
    result.parameters["candidates"] = rows;
    return result;
}

MappingResult collectColors(wb::World &world, const QJsonObject &params, const QString &kind, const QString &source,
                            const QString &path, const QJsonObject &catalog, const std::atomic_bool &stop) {
    MappingResult result;
    if (!source.isEmpty() && !wb::canScanMappingColors(world, kind, source)) {
        // Unopened library cards are decoded on the worker. Keep them out of
        // the active scene, its history, and its set of owned project assets.
        wb::SharedLibrary library(path);
        library.catalog = catalog;
        wb::World payload;
        if (!library.load(source, payload, result.message)) return result;
        if (kind == "terrain") {
            world.heights.instances = std::move(payload.heights.instances);
        } else {
            for (const auto &graph : payload.creation.graphs)
                if (!wb::libraryGraph(world.creation, graph.id)) world.creation.graphs.push_back(graph);
            for (const auto &a : payload.creation.pcgAssets)
                if (!wb::libraryGraph(world.creation, a.id)) world.creation.pcgAssets.push_back(a);
            for (const auto &m : payload.creation.mappings)
                if (!wb::colorMapping(world.creation, m.id)) world.creation.mappings.push_back(m);
            wb::resolveMappings(world.creation);
        }
    }
    QJsonArray rows = params.value("candidates").toArray(), existing;
    for (const auto &entry : rows) {
        const auto row = entry.toObject();
        if (row.contains("color")) existing.append(row["color"]);
        else existing.append(int(wb::surfaceTone(world, row["block"].toString()) & 0xffffff));
    }
    auto scanned = wb::scanMappingColors(world, kind, source, existing, wb::MaxMappingCandidates-int(rows.size()), stop);
    if (scanned.cancelled || stop.load()) return {};
    if (!scanned.error.isEmpty()) {
        result.message = scanned.error;
        return result;
    }
    for (const auto &color : scanned.colors)
        rows.append(QJsonObject{{"block", ""}, {"color", color}});
    result.samples = scanned.samples;
    result.distinct = scanned.distinct;
    result.added = int(scanned.colors.size());
    result.parameters = params;
    result.parameters["candidates"] = rows;
    return result;
}
} // namespace

QString Editor::mappingThumbnail(const QString &block) const {
    const auto pack = m_world.assets;
    if (block.isEmpty() || !pack || pack->atlas.isNull()) return {};
    if (m_mappingTilePack.lock() != pack) {
        m_mappingTiles.clear();
        m_mappingTilePack = pack;
    }
    if (const auto *old = m_mappingTiles.object(block)) return *old;
    wb::BlockState state;
    QString error;
    if (!wb::parseCreationBlock(block, state, error)) return {};
    auto entry = pack->catalog.constFind(state.name);
    if (entry == pack->catalog.cend()) return {};
    auto resolved = entry->defaults;
    resolved.properties.insert(state.properties);
    const auto model = resolved == entry->defaults ? entry->preview : pack->model(resolved);
    if (!model || model->fallback) return {};
    for (const auto &face : model->faces) {
        if (face.normal.y() <= .95f) continue;
        // Respect state, UV rotation and the same tint as surfaceTone().
        const auto &atlas = pack->atlas;
        constexpr int side = 32;
        QImage image(side, side, QImage::Format_ARGB32);
        for (int y = 0; y < side; ++y) for (int x = 0; x < side; ++x) {
            const auto uv = face.uv[0] + (face.uv[1]-face.uv[0])*((x+.5f)/side) +
                            (face.uv[3]-face.uv[0])*((y+.5f)/side);
            const auto c = atlas.pixelColor(std::clamp(int(uv.x()*atlas.width()),0,atlas.width()-1),
                                            std::clamp(int(uv.y()*atlas.height()),0,atlas.height()-1));
            const auto rgb = QVector3D(c.red(),c.green(),c.blue()) * face.color.toVector3D();
            image.setPixel(x,y,qRgba(qBound(0,qRound(rgb.x()),255),qBound(0,qRound(rgb.y()),255),
                                     qBound(0,qRound(rgb.z()),255),c.alpha()));
        }
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        if (!image.save(&buffer,"PNG")) return {};
        auto url = QStringLiteral("data:image/png;base64,") + QString::fromLatin1(png.toBase64());
        m_mappingTiles.insert(block, new QString(url));
        return url;
    }
    return {};
}

QVariantList Editor::mappingSources() {
    QVariantList items;
    struct Request { QString id, kind, record; };
    QList<Request> pending;
    for (const auto &value : referenceAssets()) {
        const auto row = value.toMap();
        const auto kind = sourceKind(row.value("kind").toString());
        const auto id = row.value("id").toString();
        if (kind.isEmpty() || id.isEmpty()) continue;
        if (row.value("loaded").toBool()) {
            if (!wb::canScanMappingColors(m_world, kind, id)) continue;
        } else {
            const auto version = row.value("record").toString();
            if (version.isEmpty()) continue;
            const auto record = m_sharedLibraryPath + '/' + id + '/' + version;
            if (!m_mappingSourceCache.contains(record)) {
                pending.append({id,kind,record});
                continue;
            }
            if (!m_mappingSourceCache.value(record)) continue;
        }
        items.append(QVariantMap{{"id",id},{"kind",kind},{"name",row.value("name")},{"folder",row.value("folder")}});
    }
    if (!pending.empty() && !m_mappingListStop) {
        auto stop = m_mappingListStop = std::make_shared<std::atomic_bool>(false);
        auto *watch = new QFutureWatcher<QHash<QString,bool>>(this);
        connect(watch, &QFutureWatcherBase::finished, this, [this,watch,stop,path=m_sharedLibraryPath, catalog=m_sharedCatalog] {
            watch->deleteLater();
            if (stop != m_mappingListStop) return;
            m_mappingListStop.reset();
            if (!stop->load() && path==m_sharedLibraryPath && catalog==m_sharedCatalog)
                m_mappingSourceCache.insert(watch->result());
            emit mappingSourcesChanged();
        });
        watch->setFuture(QtConcurrent::run([path=m_sharedLibraryPath, catalog=m_sharedCatalog, pending, stop] {
            wb::SharedLibrary store(path);
            store.catalog = catalog;
            QHash<QString,bool> result;
            for (const auto &r : pending) {
                if (stop->load()) break;
                wb::World payload;
                QString error;
                try {
                    result[r.record] = store.load(r.id,payload,error) && wb::canScanMappingColors(payload,r.kind,r.id);
                } catch (const std::exception &) {
                    result[r.record] = false;
                }
            }
            return result;
        }));
        emit mappingSourcesChanged();
    }
    return items;
}

void Editor::cancelMappingJob() {
    if (!m_mappingStop) return;
    m_mappingStop->store(true);
    if (m_applyingMapping) cancelCreation();
    m_mappingMessage = tr("正在取消…");
    emit mappingJobChanged();
}

bool Editor::startMappingJob(const QString &assetId, const QString &action, const QString &sourceId) {
    if (mappingBusy()) return false;
    m_mappingTarget = assetId;
    auto fail = [this](const QString &message) {
        m_mappingMessage = message;
        emit mappingJobChanged();
        return false;
    };
    const bool collect = action == "collect";
    if (!collect && (action != "natural" && action != "building" && action != "closest"))
        return fail(tr("未知映射操作"));
    if (commandBusy() || exportBusy() || generatingTerrain()) return fail(tr("请先结束当前编辑"));
    if (!m_projectContentPath.isEmpty() && libraryScope() != "project") return fail(tr("请切换至工程资产库"));
    const auto *asset = wb::colorMapping(m_world.creation, assetId);
    if (!asset || m_sharedCatalog["entries"].toObject().value(assetId).toObject().value("kind") != "mapping")
        return fail(tr("颜色映射已移除，请重新选择"));
    QString kind = "scene";
    if (!sourceId.isEmpty()) {
        kind.clear();
        for (const auto &v : mappingSources()) {
            auto row = v.toMap();
            if (row["id"] == sourceId) { kind = row["kind"].toString(); break; }
        }
        if (!collect || kind.isEmpty()) return fail(tr("取色来源已变化，请重新选择"));
    }
    auto stop = m_mappingStop = std::make_shared<std::atomic_bool>(false);
    auto *watch = new QFutureWatcher<MappingResult>(this);
    const auto before = asset->parameters;
    m_mappingMessage = collect ? tr("正在扫描连续颜色…") : tr("正在匹配方块顶面…");
    connect(watch, &QFutureWatcherBase::finished, this,
            [this,watch,stop,assetId,before,collect,revision=m_revision,epoch=m_epoch,
             library=m_sharedLibraryPath,path=m_path,scene=activeSceneId(),catalog=m_sharedCatalog] {
        watch->deleteLater();
        if (stop != m_mappingStop) return;
        const auto *asset = wb::colorMapping(m_world.creation, assetId);
        auto result = watch->result();
        if (revision != m_revision || epoch != m_epoch || library != m_sharedLibraryPath ||
            (!m_projectContentPath.isEmpty() && libraryScope() != "project") ||
            path != m_path || scene != activeSceneId() || !asset || before != asset->parameters ||
            catalog != m_sharedCatalog || commandBusy() || exportBusy() || generatingTerrain()) {
            m_mappingMessage = tr("工程、资源或色表已变化，未应用结果");
        } else if (!result.message.isEmpty()) {
            m_mappingMessage = QCoreApplication::translate("Message",result.message.toUtf8().constData());
        } else if (!stop->load()) {
            QScopedValueRollback<bool> applying(m_applyingMapping, true);
            const bool ok = result.parameters == before ||
                creationEdit("editMapping",{{"id",assetId},{"parameters",result.parameters.toVariantMap()}});
            if (!ok) m_mappingMessage = tr("未能应用色表，请检查引用与资产状态");
            else if (collect)
                m_mappingMessage = tr("采样 %1 格，%2 种颜色，去重合并后新增 %3 项（上限 %4）")
                    .arg(result.samples).arg(result.distinct).arg(result.added).arg(wb::MaxMappingCandidates);
            else {
                m_mappingMessage = tr("候选 %1 个，匹配 %2 项，保留手调 %3 项")
                    .arg(result.eligible).arg(result.mapped).arg(result.preserved);
                if (result.skipped) m_mappingMessage += tr("，缺少资源跳过 %1 项").arg(result.skipped);
            }
        }
        if (stop->load()) m_mappingMessage = tr("已取消，色表未修改");
        m_mappingStop.reset();
        emit mappingJobChanged();
    });
    watch->setFuture(QtConcurrent::run([snapshot=m_world,before,kind,sourceId,collect,action,stop,
                                         library=m_sharedLibraryPath,catalog=m_sharedCatalog]() mutable {
        try {
            return collect ? collectColors(snapshot,before,kind,sourceId,library,catalog,*stop)
                           : assignBlocks(snapshot,before,action,*stop);
        } catch (const std::exception &) {
            MappingResult failed;
            failed.message = "颜色处理失败，请检查资源、数据与内存预算";
            return failed;
        }
    }));
    emit mappingJobChanged();
    return true;
}
