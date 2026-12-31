#include "Editor.h"
#include "core/SceneSurface.h"
#include <QBuffer>
#include <QtConcurrent>
#include <QBitArray>
#include <QPainter>
#include <algorithm>
#include <cmath>

namespace {
QColor fallbackColor(const QString &state) {
    const auto name = state.section('[', 0, 0);
    if (name.contains("leaves") || name.contains("grass"))
        return QColor("#779252");
    if (name.contains("log") || name.contains("planks") || name.contains("dirt"))
        return QColor("#896745");
    if (name.contains("sand"))
        return QColor("#d7c495");
    return QColor("#92999b");
}
// Bake a bounded isometric sprite per block state from the very same model
// geometry, UVs, tint and active atlas as the scene. Overscan fits fences and
// models extending outside their unit cell. Pixel centres avoid edge halos.
QImage blockSprite(const wb::AssetLibrary *lib, const QString &name) {
    constexpr int size = 128;
    constexpr float unit = 36.f;
    QImage image(size, size, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    wb::BlockState state;
    QString error;
    auto model = lib && wb::parseCreationBlock(name, state, error) ? lib->model(state) : nullptr;
    auto project = [](QVector3D p) {
        return QVector2D(64 + unit * (p.x() - p.z()), 64 + unit * (.45f * (p.x() + p.z()) - p.y()));
    };
    if (!model || !lib || lib->atlas.isNull()) {
        auto cube = wb::fallbackModel(1);
        QPainter painter(&image);
        for (const auto &face : cube->faces) {
            if (QVector3D::dotProduct(face.normal, {1, .9f, 1}) <= 0)
                continue;
            QPolygonF polygon;
            for (const auto &point : face.points)
                polygon << project(point).toPointF();
            painter.setPen(Qt::NoPen);
            painter.setBrush(fallbackColor(name).darker(face.normal.y() > .5f   ? 100
                                                        : face.normal.x() > .5f ? 150
                                                                                : 122));
            painter.drawPolygon(polygon);
        }
        return image;
    }
    const QVector3D eye(1, .9f, 1);
    std::vector<const wb::ModelFace *> faces;
    for (const auto &face : model->faces)
        if (face.doubleSided || QVector3D::dotProduct(face.normal, eye) > 0)
            faces.push_back(&face);
    std::stable_sort(faces.begin(), faces.end(), [&](const auto *a, const auto *b) {
        return QVector3D::dotProduct(a->points[0] + a->points[2], eye) <
               QVector3D::dotProduct(b->points[0] + b->points[2], eye);
    });
    auto cross = [](QVector2D a, QVector2D b) { return a.x() * b.y() - a.y() * b.x(); };
    const auto &atlas = lib->atlas;
    for (const auto *f : faces) {
        const auto origin = project(f->points[0]);
        const auto dx = project(f->points[1]) - origin, dy = project(f->points[3]) - origin;
        const float det = cross(dx, dy);
        if (std::abs(det) < .0001f)
            continue;
        QPolygonF polygon;
        for (const auto &v : f->points)
            polygon << project(v).toPointF();
        const auto rect = polygon.boundingRect().toAlignedRect().intersected(image.rect());
        const float light = .68f + .28f * std::max(0.f, f->normal.y()) + .12f * std::max(0.f, f->normal.z());
        for (int y = rect.top(); y <= rect.bottom(); ++y)
            for (int x = rect.left(); x <= rect.right(); ++x) {
                const QVector2D delta = QVector2D(x + .5f, y + .5f) - origin;
                float u = cross(delta, dy) / det, v = cross(dx, delta) / det;
                if (u < 0 || u >= 1 || v < 0 || v >= 1)
                    continue;
                auto uv = f->uv[0] + u * (f->uv[1] - f->uv[0]) + v * (f->uv[3] - f->uv[0]);
                auto tex = atlas.pixelColor(std::clamp(int(uv.x() * atlas.width()), 0, atlas.width() - 1),
                                            std::clamp(int(uv.y() * atlas.height()), 0, atlas.height() - 1));
                const float alpha = tex.alphaF() * f->color.w();
                if (alpha < .05f)
                    continue;
                auto dest = image.pixelColor(x, y);
                const float behind = dest.alphaF() * (1 - alpha), total = behind + alpha;
                auto channel = [&](float sample, float tint, float previous) {
                    return std::clamp((sample * tint * light * alpha + previous * behind) / total, 0.f, 1.f);
                };
                image.setPixelColor(x, y,
                                    QColor::fromRgbF(channel(tex.redF(), f->color.x(), dest.redF()),
                                                     channel(tex.greenF(), f->color.y(), dest.greenF()),
                                                     channel(tex.blueF(), f->color.z(), dest.blueF()),
                                                     total));
            }
    }
    return image;
}
void drawStructure(QPainter &p, const wb::StructureAsset &asset, const wb::AssetLibrary *lib) {
    const int w = asset.width, h = asset.height, d = asset.depth;
    if (w <= 0 || h <= 0 || d <= 0 || w > 512 || h > 384 || d > 512) return;
    // Keep sparse structures at voxel resolution. A bit per cell bounds the visibility test.
    QBitArray occupied(w * h * d);
    auto index = [&](int x, int y, int z) { return (y * d + z) * w + x; };
    std::vector<const wb::StructureBlock *> visible;
    for (const auto &b : asset.blocks) {
        if (b.x < 0 || b.y < 0 || b.z < 0 || b.x >= w || b.y >= h || b.z >= d ||
            b.state.endsWith(":air") || b.state.endsWith("_air")) continue;
        occupied.setBit(index(b.x, b.y, b.z));
        visible.push_back(&b);
    }
    std::erase_if(visible, [&](const auto *b) {
        const auto x = b->x, y = b->y, z = b->z;
        return x+1 < w && y+1 < h && z+1 < d && occupied.testBit(index(x+1,y,z)) &&
               occupied.testBit(index(x,y+1,z)) && occupied.testBit(index(x,y,z+1));
    });
    std::sort(visible.begin(), visible.end(), [&](auto a, auto b) {
        return index(a->x,a->y,a->z) < index(b->x,b->y,b->z);
    });
    QCache<QString, QImage> sprites(256);
    const double scale = std::min(146. / (w + d), 80. / (.45 * (w + d) + h));
    const auto side = 128 * scale / 36;
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    for (const auto *block : visible) {
        const auto &name = block->state;
        const auto x = block->x, y = block->y, z = block->z;
                if (!sprites.contains(name))
                    sprites.insert(name, new QImage(blockSprite(lib, name)));
                double px = 80 + scale * (x - z - (w - d) * .5),
                       py = 45 + scale * (.45 * (x + z) - y - .225 * (w + d) + h * .5);
                p.drawImage(QRectF(px - side * .5, py - side * .5, side, side), *sprites.object(name));
    }
}
void drawTerrain(QPainter &p, const wb::TerrainInstance &terrain) {
    auto mesh = wb::buildTerrainAssetPreview(terrain, 40);
    struct Face {
        float depth;
        QPolygonF polygon;
        QColor color;
    };
    std::vector<Face> faces;
    const QVector3D light = QVector3D(-1, 2, 1).normalized();
    for (size_t i = 0; i < mesh->opaqueIndices.size(); i += 3) {
        Face face{};
        float shade = 0;
        QVector3D tint;
        for (int k = 0; k < 3; ++k) {
            const auto &v = mesh->opaque[mesh->opaqueIndices[i + k]];
            face.polygon << QPointF(v.x - v.z, (v.x + v.z) * .42 - v.y);
            face.depth += v.x + v.z + v.y * .84f;
            tint+=QVector3D(v.r,v.g,v.b)/3.f;
            shade += std::max(0.f, QVector3D::dotProduct(light, {v.nx, v.ny, v.nz}));
        }
        const float lum = .4f + shade * .2f;
        face.color = QColor::fromRgbF(lum*tint.x(),lum*tint.y(),lum*tint.z());
        faces.push_back(std::move(face));
    }
    std::sort(faces.begin(), faces.end(), [](const Face &a, const Face &b) { return a.depth < b.depth; });
    QRectF box;
    for (const auto &f : faces)
        box = box.united(f.polygon.boundingRect());
    p.translate(80, 45);
    double zoom = std::min(148. / std::max(.1, box.width()), 80. / std::max(.1, box.height()));
    p.scale(zoom, zoom);
    p.translate(-box.center());
    for (const auto &f : faces) {
        p.setPen(QPen(f.color, .3 / zoom));
        p.setBrush(f.color);
        p.drawPolygon(f.polygon);
    }
}
void drawGraph(QPainter &p, const wb::PcgGraph &graph, const wb::PcgVolume &volume,
               const wb::AssetLibrary *lib) {
    wb::PcgPlan plan;
    QString error;
    if (!wb::compileGraph(graph, plan, error))
        return;
    const wb::PcgVolumeMask footprint(volume);
    constexpr int n = 36;
    QHash<QString, QColor> colors;
    QHash<QString, QImage> textures;
    for (const auto &node : plan.instructions)
        if (node.type == "output_surface") {
            const auto block = node.parameters["block"].toString("minecraft:stone");
            colors[node.id] = fallbackColor(block);
            if (lib) {
                auto entry = lib->catalog.constFind(block.section('[', 0, 0));
                if (entry != lib->catalog.cend() && entry->preview)
                    textures[node.id] = lib->thumbnails.value(entry->preview->thumbnail);
            }
        }
    for (int z = 0; z < n; ++z)
        for (int x = 0; x < n; ++x) {
            double u = (x + .5) / n, v = (z + .5) / n;
            double localX = u * (volume.max.x() - volume.min.x()),
                   localZ = v * (volume.max.z() - volume.min.z());
            // A ridgeline spans low meadow, exposed cliffs and a summit.
            // A flat 0-20 degree swatch never activated cliff/rock outputs.
            const double ridge = std::clamp(u + .11 * std::sin(v * 8.) + .045 * std::sin(v * 19.), 0., 1.);
            const double slope = 7. + 73. * std::exp(-std::pow((ridge - .66) / .23, 2.));
            const double h = std::lerp(volume.min.y(), double(volume.max.y()), .06 + .88 * ridge);
            const double mask = footprint.sample({float(volume.min.x() + localX), float(h),
                                                  float(volume.min.z() + localZ)});
            if (mask <= 0) continue;
            wb::PcgSample sample{volume.min.x() + localX, volume.min.z() + localZ, h, h, slope, localX,
                                 localZ, mask, volume.seed, 1, &volume.overrides};
            const double dz=.88*std::cos(v*8.)+.855*std::cos(v*19.);
            sample.gradientX=std::tan(slope*3.141592653589793/180.)/std::hypot(1.,dz);
            sample.gradientZ=dz*sample.gradientX;
            sample.region = 1;
            sample.channels = {1.-ridge, slope/90., (1.-ridge)*v, slope/80., std::max(0., 1.-ridge*6.)};
            auto values = plan.evaluateValues(sample);
            QColor color("#384b43");
            for (size_t k = 0; k < plan.instructions.size(); ++k) {
                auto &node = plan.instructions[k];
                auto value = std::clamp(values[k], 0., 1.) * mask;
                if (node.type == "output_surface" && value >= node.parameters["threshold"].toDouble(.5)) {
                    const auto texture = textures.value(node.id);
                    color = texture.isNull() ? colors.value(node.id)
                                             : texture.pixelColor(x % texture.width(), z % texture.height());
                }
                if (node.type == "output_scatter" &&
                    ((x * 31 + z * 57 + x * z * 13 + volume.seed) % 101) / 101. <
                        value * node.parameters["density"].toDouble(.5))
                    color = QColor("#8db55f");
            }
            const double light = .77 + .2 * ridge;
            p.fillRect(QRectF(x * 160. / n, z * 90. / n, 160. / n + .1, 90. / n + .1),
                       QColor::fromRgbF(color.redF() * light, color.greenF() * light, color.blueF() * light));
        }
}
} // namespace
QString Editor::libraryThumbnailKey(const QJsonObject &row) const {
    // A copied project can have identical records to the one being closed.
    // Rebind live delegates after a reset and on resource pack changes. Legacy
    // catalogs also have a record digest, but may have no stored previewKey.
    return row.value("record").toString() + "/" +
           QString::number(qHashMulti(0, m_thumbnailGeneration, m_resourceRevision, quintptr(m_world.assets.get())));
}
QString Editor::requestAssetThumbnail(const QString &id, const QString &key) {
    if (id.isEmpty()) return {};
    const QString cacheKey = "detail/" + id + "/" + key;
    if (auto cached = m_thumbnailCache.object(cacheKey)) return *cached;
    if (m_pendingThumbnails.contains(cacheKey)) return {};
    const auto generation = m_thumbnailGeneration;
    const auto catalog = m_sharedCatalog;
    const auto path = m_sharedLibraryPath;
    const auto lib = m_world.assets;
    const auto row = catalog["entries"].toObject().value(id).toObject();
    const bool shared = !m_inspectionOnly && !row.isEmpty() && libraryThumbnailKey(row) == key;
    // Data already stored in the catalog needs no disk access. Keep detailed
    // structure previews tied to the active block textures.
    if (shared && row["collection"] != "assets") {
        const auto embedded = row["thumbnail"].toString();
        if (!embedded.isEmpty()) return embedded;
    }
    std::unique_ptr<wb::World> local;
    if (!shared) {
        local = std::make_unique<wb::World>();
        auto &payload = *local;
        // Only snapshot the requested project asset. The worker never reads
        // mutable editor state or a similarly named shared library entry.
        for (const auto &a : m_world.creation.assets)
            if (a.id == id) {
                payload.creation.assets.push_back(a);
                payload.creation.assets.back().parts.clear();
                break;
            }
        for(const auto &m:m_world.creation.mappings)if(m.id==id)payload.creation.mappings.push_back(m);
        for (const auto &style : m_world.creation.riverProfiles)
            if (style.id == id) {payload.creation.riverProfiles.push_back(style); break;}
        if (payload.creation.assets.empty() && payload.creation.riverProfiles.empty()) {
            if (const auto *graph = wb::libraryGraph(m_world.creation, id)) {
                payload.creation.graphs.push_back(*graph);
                for (const auto &preset : m_world.creation.pcgAssets)
                    if (preset.id == id) { payload.creation.pcgAssets.push_back(preset); break; }
            } else
                for (const auto &t : m_world.heights.instances)
                    if (t.id == id) { payload.heights.instances.push_back(t); break; }
        }
        if (payload.creation.mappings.empty() && payload.creation.assets.empty() && payload.creation.riverProfiles.empty() && payload.creation.graphs.empty() &&
            payload.heights.instances.empty()) return {};
    }
    m_pendingThumbnails.insert(cacheKey);
    auto watcher = new QFutureWatcher<QString>(this);
    connect(watcher, &QFutureWatcher<QString>::finished, this, [=, this] {
        watcher->deleteLater();
        if (generation != m_thumbnailGeneration) return;
        m_pendingThumbnails.remove(cacheKey);
        const auto url = watcher->result();
        if (!url.isEmpty()) m_thumbnailCache.insert(cacheKey, new QString(url));
        emit assetThumbnailReady(id, key, url);
    });
    static QThreadPool pool;
    pool.setMaxThreadCount(2);
    watcher->setFuture(QtConcurrent::run(&pool, [snapshot = std::move(local), lib, catalog, path, id]() mutable {
        try {
            if (!snapshot) {
                snapshot = std::make_unique<wb::World>();
                wb::SharedLibrary store(path);
                store.catalog = catalog;
                QString error;
                if (!store.load(id, *snapshot, error))
                    return catalog["entries"].toObject()[id].toObject()["thumbnail"].toString();
            }
            snapshot->assets = lib;
            return Editor::renderLibraryThumbnail(*snapshot, id);
        } catch (...) { return QString{}; }
    }));
    return {};
}

QString Editor::renderLibraryThumbnail(const wb::World &world, const QString &id) {
    const bool structure = std::any_of(world.creation.assets.begin(), world.creation.assets.end(),
                                       [&](const auto &a) { return a.id == id; });
    const int density = structure ? 4 : 1;
    QImage image(160 * density, 90 * density, QImage::Format_ARGB32_Premultiplied);
    image.fill(QColor("#20282a"));
    QPainter painter(&image);
    painter.scale(density, density);
    for(const auto &mapping:world.creation.mappings)if(mapping.id==id) {
        auto list=mapping.parameters["candidates"].toArray();
        int n=std::min(8,int(list.size()));
        for(int i=0;i<n;++i) {
            const auto row=list[i*list.size()/n].toObject();
            const int x=i*image.width()/n,w=(i+1)*image.width()/n-x;
            if (row["block"].toString().isEmpty()) {
                painter.fillRect(x,0,w,image.height()/2,QColor::fromRgb(row["color"].toInt()));
                continue;
            }
            const auto tone=wb::materialTone(world,row).color;
            const auto original=row.contains("color")?row["color"].toInt():
                int(wb::surfaceTone(world,row["block"].toString()) & 0xffffff);
            const auto swatch=mapping.parameters["metric"].toInt()==2?int(tone & 0xffffff):original;
            painter.fillRect(x,0,w,image.height()/2,QColor::fromRgb(swatch));
            painter.fillRect(x,image.height()/2,w,image.height(),QColor::fromRgb(tone));
        }
    }
    for (const auto &p:world.creation.riverProfiles) if (p.id==id) {
        const double dx=144./(p.width+2*p.bank),dy=68./(p.depth+p.bedLayers);
        for (int i=-p.bank;i<p.width+p.bank;++i) {
            const double x=8+(p.bank+i)*dx;
            if (i<0 || i>=p.width) {painter.fillRect(QRectF(x,11,dx,dy),QColor("#d4b87e"));continue;}
            const int band=std::abs(2*i+1-p.width)/2;
            const double h=dy*p.depthAt(band);
            painter.fillRect(QRectF(x,11,dx,h),QColor("#388fc0"));
            painter.fillRect(QRectF(x,11+h,dx,p.bedLayers*dy),
                             QColor(band>=(p.width+1)/2-p.sideWidth?"#a6b3ba":"#ab7754"));
        }
    }
    for (const auto &a : world.creation.assets)
        if (a.id == id)
            drawStructure(painter, a, world.assets.get());
    for (const auto &t : world.heights.instances)
        if (t.id == id && t.image)
            drawTerrain(painter, t);
    for (const auto &g : world.creation.graphs)
        if (g.id == id)
            drawGraph(painter, g, {}, world.assets.get());
    for (const auto &a : world.creation.pcgAssets)
        if (a.id == id)
            if (const auto *graph = wb::libraryGraph(world.creation, a.id))
                drawGraph(painter, *graph, a.volume, world.assets.get());
    painter.end();
    QBuffer bytes;
    bytes.open(QIODevice::WriteOnly);
    image.save(&bytes, "PNG");
    return QStringLiteral("data:image/png;base64,") + QString::fromLatin1(bytes.data().toBase64());
}
