#include "ReferenceMesh.h"
#include "core/Assets.h"
#include "core/Mesh.h"
#include "core/MinecraftExport.h"
#include "core/Project.h"
#include <QBuffer>
#include <QDir>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QUuid>
#include <cmath>
#include <iostream>
#include <private/qzipwriter_p.h>
#include <stdexcept>

static int checks = 0;
static void check(bool value, const char *message) {
    ++checks;
    if (!value)
        throw std::runtime_error(message);
}
static void checkOpticalVolumes(const std::shared_ptr<wb::AssetLibrary> &pack) {
    using namespace wb;
    auto w = World::create({160, 1, -60, 8, 0, true, 64});
    if (pack)
        w.setAssets(pack);
    const Block ice = w.intern({"minecraft:ice", {}});
    const Block frost = w.intern({"minecraft:frosted_ice", {{"age", "2"}}});
    const Block stained = w.intern({"minecraft:red_stained_glass", {}});
    // A 3x3x3 shell crossing both chunk axes has 54 exterior and 6
    // interior quads. Different palettes must not add internal layers.
    auto countFaces = [&](bool omit = false) {
        size_t count = 0;
        for (int x : {-1, 0})
            for (int z : {-1, 0})
                count += buildChunkMesh(w, x, z, 1, false, false, omit)->transparent.size();
        return count;
    };
    for (auto b : {ice, Block(Glass)}) {
        for (int x = -1; x <= 1; ++x)
            for (int z = -1; z <= 1; ++z)
                for (int y = 20; y <= 22; ++y)
                    w.setBlock(x, y, z, b);
        check(countFaces() == 54 * 6, "solid optical cube has exterior only across four chunks");
        w.setBlock(0, 21, 0, Air);
        check(countFaces() == 60 * 6, "enclosed cavity keeps all six inward-facing walls");
    }
    w.setBlock(-1, 21, 0, ice);
    w.setBlock(-1, 22, 0, frost);
    w.setBlock(0, 22, 0, stained);
    check(countFaces() == 60 * 6, "touching clear and tinted blocks have no double interface");
    w.setBlock(0, 21, 0, Stone);
    check(countFaces() == 54 * 6, "ice and glass remove only quads against a solid backing");
    auto solid = buildChunkMesh(w, 0, 0, 2);
    check(std::count_if(solid->opaque.begin(), solid->opaque.end(), [](const Vertex &v) {
              return v.y >= 21 && v.y <= 22;
          }) == 36, "opaque backing remains visible through transparent cells");

    // Three object sections, two owners and a terrain edit share one
    // continuous slab. Removing the edit must restore the exposed end.
    auto g = std::make_shared<GeneratedCreation>(w.width, w.depth);
    g->objects.push_back({"closed", "closed", {}});
    g->objects.push_back({"other", "other", {}});
    StructureAsset asset;
    asset.width = 65;
    asset.depth = asset.height = 1;
    for (int x = 0; x < 66; ++x) {
        const auto k = w.key(x, 25, 0);
        g->cells[k] = x < 65 ? ice : stained;
        g->objectCells[k] = x < 65 ? 0 : 1;
        if (x < 65)
            asset.blocks.push_back({x, 0, 0, "minecraft:ice"});
    }
    w.generated = g;
    w.setBlock(-1, 25, 0, ice);
    const auto objects = buildCreationMeshes(w, 3);
    size_t count = 0;
    for (const auto &object : objects) {
        count += object.mesh->transparent.size();
        const float tag = object.id == "closed" ? Vertex::IceSurface : Vertex::GlassSurface;
        auto tagged = [tag](const MeshPtr &mesh) {
            return !mesh->transparent.empty() &&
                   std::all_of(mesh->transparent.begin(), mesh->transparent.end(),
                               [tag](const Vertex &v) { return v.a == tag; });
        };
        check(tagged(object.mesh) && !object.lods.empty() &&
              std::all_of(object.lods.begin(), object.lods.end(), tagged),
              "near and distant optical faces keep the same material");
    }
    check(objects.size() == 4 && count == (4 * 66 + 1) * 6,
          "object sections and separate placements share a single optical shell");
    check(countFaces(true) == (54 + 5) * 6, "terrain removes contact with a closed placement");
    w.setBlock(-1, 25, 0, Air);
    const auto opened = buildCreationMeshes(w, 4);
    check(opened.front().mesh->transparent.size() == objects.front().mesh->transparent.size() + 6,
          "removing a touching block exposes the end of the closed placement");
    w.creation.assets.push_back(asset);
    auto preview = assetPreviewWorld(w);
    check(!preview.generated && preview.creation.assets.empty() && preview.assets == w.assets &&
              preview.palette == w.palette && preview.models == w.models,
          "isolated asset preview keeps materials without retaining the scene");
    check(buildAssetGhost(std::move(preview), asset)->transparent.size() == (4 * 65 + 2) * 6,
          "unplaced asset preview removes internal faces");
    if (!pack) {
        StructureAsset mixed;
        mixed.width = 3;
        mixed.depth = mixed.height = 1;
        mixed.blocks.push_back({0, 0, 0, "minecraft:glowstone"});
        mixed.blocks.push_back({1, 0, 0, "minecraft:water"});
        mixed.blocks.push_back({2, 0, 0, "minecraft:ice"});
        const auto local = buildAssetGhost(w, mixed);
        const QVector3D delta(48, -16, 8);
        const auto moved = buildAssetGhost(assetPreviewWorld(w), mixed, {}, delta);
        auto translated = [&](const auto &a, const auto &b) {
            return !a.empty() && std::equal(a.begin(), a.end(), b.begin(), b.end(), [&](const auto &u, const auto &v) {
                return QVector3D(u.x, u.y, u.z) + delta == QVector3D(v.x, v.y, v.z) && u.a == v.a;
            });
        };
        check(translated(local->opaque, moved->opaque) && translated(local->transparent, moved->transparent) &&
                  translated(local->water, moved->water) && local->lower + delta == moved->lower &&
                  local->upper + delta == moved->upper && local->emitters.size() == 1 &&
                  moved->emitters.size() == 1 && local->emitters.front().center + delta == moved->emitters.front().center,
              "inspector selection translates all passes, clipping bounds and emitters");
    }
    auto sculptWorld = assetPreviewWorld(w);
    auto cache = makeSculptCache();
    auto sculpt = [&](const auto &changes) {
        size_t count = 0;
        for (const auto &mesh : sculptMeshes(*cache, sculptWorld, asset, changes, 4))
            count += mesh->transparent.size();
        return count;
    };
    std::map<std::tuple<int, int, int>, QString> changes;
    check(sculpt(changes) == (4 * 65 + 2) * 6, "sculpt tiles share a continuous ice surface");
    changes[{16, 0, 0}] = "minecraft:air";
    check(sculpt(changes) == (4 * 64 + 4) * 6, "sculpt cut exposes both ends across a tile seam");
}
int main(int argc, char **argv) {
    QGuiApplication app(argc, argv);
    QTemporaryDir tmp;
    try {
        const auto level=[](QString name,QMap<QString,QString> properties={}) {
            return qRound(wb::fallbackModel(wb::BlockCount,{"minecraft:"+name,properties})->emission*15);
        };
        check(level("magma_block")==3 && level("lava")==15 && level("nether_portal")==11 &&
              level("glow_lichen")==0 && level("glow_lichen",{{"north","true"}})==7 &&
              level("sea_pickle",{{"pickles","4"}})==15 && level("sea_pickle",{{"waterlogged","false"}})==0 &&
              level("light",{{"level","0"}})==0 && level("light")==15 && level("campfire")==15 &&
              level("soul_campfire",{{"lit","false"}})==0,"Java light levels and default states");
        if (app.arguments().contains("--cache-benchmark")) {
            const auto args = app.arguments();
            const int at = args.indexOf("--cache-benchmark");
            check(args.size() > at + 2, "cache benchmark requires jar and cache directory");
            QString error;
            QElapsedTimer timer;
            timer.start();
            auto lib = wb::AssetLibrary::loadCached({args[at + 1]}, error, {}, args[at + 2]);
            check(bool(lib), qPrintable(error));
            std::cout << "resource_load_ms=" << timer.elapsed() << " disk_cache=" << lib->restoredFromDiskCache
                      << " blocks=" << lib->catalog.size() << " atlas=" << lib->atlas.width() << std::endl;
            return 0;
        }
        for (int layers = 1; layers <= 8; ++layers) {
            wb::BlockState snow{"minecraft:snow", {{"layers", QString::number(layers)}}};
            const auto m = wb::fallbackModel(wb::BlockCount,snow);
            check(!m->fallback && m->full == (layers==8) && m->faces.size()==6 &&
                  m->faces[2].points[0].y()==layers/8.f && m->faces[2].cull==(layers==8?2:-1),
                  "snow layer height and occlusion without resources");
        }
        check(wb::validSnow({"minecraft:snow_block",{}}) && !wb::validSnow({"minecraft:snow_block",{{"x","0"}}}),
              "only plain snow blocks are valid");
        QImage image(16, 32, QImage::Format_RGBA8888);
        image.fill(Qt::red);
        image.setPixelColor(0, 0, Qt::transparent);
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        image.save(&buffer, "PNG");
        const auto base = tmp.filePath("base.jar");
        {
            QZipWriter z(base);
            z.addFile("version.json", R"({"id":"1.20.1"})");
            z.addFile("assets/test/textures/block/stone.png", png);
            z.addFile(
                "assets/test/models/block/base.json",
                R"({"textures":{"a":"test:block/stone"},"elements":[{"from":[4,0,4],"to":[12,16,12],"faces":{"up":{"texture":"#a"},"north":{"texture":"#a"},"south":{"texture":"#a"},"east":{"texture":"#a"},"west":{"texture":"#a"},"down":{"texture":"#a"}}}]})");
            z.addFile("assets/test/models/block/inherited.json", R"({"parent":"test:block/base"})");
            z.addFile(
                "assets/test/blockstates/pillar.json",
                R"({"variants":{"axis=y":{"model":"test:block/inherited"},"axis=x":{"model":"test:block/inherited","x":90}}})");
            z.addFile(
                "assets/test/blockstates/fence.json",
                R"({"multipart":[{"apply":{"model":"test:block/base"}},{"when":{"north":"true"},"apply":{"model":"test:block/base","y":90,"uvlock":true}}]})");
            z.close();
        }
        QString error;
        {
            const auto climate=tmp.filePath("climate.jar");
            QZipWriter z(climate);
            QImage map(256,256,QImage::Format_RGB32);
            map.fill(Qt::black);
            map.setPixel(127,191,qRgb(60,120,180));
            QByteArray lut;
            QBuffer stream(&lut);
            stream.open(QIODevice::WriteOnly);
            map.save(&stream,"PNG");
            z.addFile("assets/minecraft/textures/colormap/grass.png",lut);
            z.addFile("assets/minecraft/textures/colormap/foliage.png",lut);
            z.addFile("assets/minecraft/textures/block/grass_block_top.png",png);
            z.addFile("data/minecraft/worldgen/biome/forest.json",
                R"({"temperature":0.5,"downfall":0.5,"effects":{"water_color":66051}})");
            z.addFile("data/minecraft/worldgen/biome/desert.json",
                R"({"temperature":1.5,"downfall":0,"effects":{"grass_color":16711680,"foliage_color":65280}})");
            z.addFile("assets/minecraft/models/block/grass_block.json",
                R"({"textures":{"a":"minecraft:block/grass_block_top"},"elements":[{"from":[0,0,0],"to":[16,16,16],"faces":{"up":{"texture":"#a","tintindex":0},"south":{"texture":"#a"},"north":{"texture":"#a","tintindex":0}}}]})");
            z.close();
            auto w=wb::World::create(32);
            auto cache=tmp.filePath("climate-cache");
            auto first=wb::AssetLibrary::loadCached({climate},error,{},cache);
            auto cached=wb::AssetLibrary::loadCached({climate},error,{},cache);
            check(first && cached && cached->restoredFromDiskCache && cached->biomeColors.size()>7 &&
                cached->biomeColors[1].grass==0x3c78b4 && cached->biomeColors[1].water==66051 &&
                cached->biomeColors[7].foliage==65280,"climate lookup uses full-resolution coordinates and survives cache");
            w.setAssets(cached);
            auto layout=QJsonDocument::fromJson(R"({"markers":[
                {"id":"one","kind":"biome","name":"a","biome":"minecraft:forest","points":[[-16,-16],[-1,15]]},
                {"id":"two","kind":"biome","name":"b","biome":"minecraft:desert","points":[[0,-16],[7,15]]}]})").object();
            check(w.applyLayout(layout,error),"apply adjacent climate markers");
            const QVector4D base(.55f,.78f,.35f,1);
            const auto a=w.tintFace(base,wb::BiomeTint::Grass,-1,0);
            const auto b=w.tintFace(base,wb::BiomeTint::Grass,0,0);
            check(a==QVector4D(60.f/255,120.f/255,180.f/255,1) && b==QVector4D(1,0,0,1) &&
                w.tintFace(base,wb::BiomeTint::Grass,8,0)==base &&
                w.tintFace(base,wb::BiomeTint::Birch,-1,0)==w.tintFace(base,wb::BiomeTint::Birch,0,0) &&
                w.tintFace(base,wb::BiomeTint::None,-1,0)==base,"grass, fixed foliage and untouched columns");
            int sides=0,tops=0,earth=0;
            for(const auto &face:w.models[wb::Grass]->faces) {
                if(face.tint==wb::BiomeTint::Grass) {
                    if(face.normal.y()>.5f)++tops;else ++sides;
                } else if(face.tint==wb::BiomeTint::None)++earth;
            }
            check(sides==1 && tops==1 && earth==1,"only grass top and side overlay are tinted");
        }
        checkOpticalVolumes({});
        {
            const auto optical = tmp.filePath("optical.jar");
            QZipWriter z(optical);
            z.addFile("assets/minecraft/textures/block/ice.png", png);
            z.addFile("assets/minecraft/models/block/ice.json", R"({
                "textures":{"a":"minecraft:block/ice"},
                "elements":[{"from":[0,0,0],"to":[16,16,16],"faces":{
                  "east":{"texture":"#a"},"west":{"texture":"#a"},"up":{"texture":"#a"},
                  "down":{"texture":"#a"},"north":{"texture":"#a"},"south":{"texture":"#a"}}}]})");
            z.addFile("assets/minecraft/blockstates/ice.json",
                      R"({"variants":{"":{"model":"minecraft:block/ice","y":90}}})");
            z.close();
            const auto missingCull = wb::AssetLibrary::load({optical}, error);
            check(bool(missingCull), "ice without cullface declarations loads");
            checkOpticalVolumes(missingCull);
        }
        int lastProgress = -1, progressEvents = 0;
        bool monotonic = true;
        auto lib = wb::AssetLibrary::load({base}, error, [&](int p, const QString &message) {
            monotonic &= p >= lastProgress && !message.isEmpty();
            lastProgress = p;
            ++progressEvents;
        });
        check(monotonic && lastProgress == 100 && progressEvents >= 4,
              "loader reports real monotonic stages");
        check(bool(lib), qPrintable(error));
        check(lib->version == "1.20.1" && lib->catalog.size() == 2, "catalog/version");
        auto state = lib->catalog["test:pillar"].defaults;
        check(state.properties["axis"] == "y", "default axis");
        auto model = lib->model(state);
        check(model == lib->catalog["test:pillar"].preview &&
                  !lib->catalog["test:pillar"].thumbnailData.isEmpty(),
              "background catalog model and thumbnail cache");
        check(model->faces.size() == 6 && !model->full && !model->fallback, "inherited partial model");
        check(lib->thumbnails[model->thumbnail].pixelColor(10, 10) == QColor(Qt::red),
              "first frame thumbnail");
        bool transparent = false;
        for (int y = 0; y < lib->atlas.height(); ++y)
            for (int x = 0; x < lib->atlas.width(); ++x)
                transparent |= lib->atlas.pixelColor(x, y).alpha() == 0;
        check(transparent, "atlas preserves cutout alpha instead of blending against white");
        auto fence = lib->catalog["test:fence"].defaults;
        check(fence.properties["north"] == "false" && lib->model(fence)->faces.size() == 6,
              "multipart absent connection default");
        fence.properties["north"] = "true";
        check(lib->model(fence)->faces.size() == 12, "multipart added connection");
        {
            const auto plants = tmp.filePath("cutouts.jar");
            QZipWriter z(plants);
            z.addFile("assets/test/textures/block/blade.png", png);
            z.addFile("assets/test/blockstates/plant.json", R"({"variants":{"":{"model":"test:block/plant"}}})");
            z.addFile("assets/test/models/block/plant.json", R"({
                "textures":{"sheet":"test:block/blade"},
                "elements":[
                    {"from":[0,0,8],"to":[16,16,8],"shade":false,
                     "faces":{"north":{"texture":"#sheet"},"south":{"texture":"#sheet"}}},
                    {"from":[8,0,0],"to":[8,16,16],"shade":false,
                     "faces":{"west":{"texture":"#sheet"},"east":{"texture":"#sheet"}}}
                ]})");
            z.close();
            auto pack = wb::AssetLibrary::load({plants}, error);
            check(bool(pack), "synthetic cross model loads");
            const auto blade = pack->model({"test:plant", {}});
            check(blade->faces.size() == 2 && blade->faces[0].doubleSided && blade->faces[1].doubleSided,
                  "a two-sided cross has exactly two planes");
            check(blade->faces[0].unshaded && blade->faces[1].unshaded &&
                      std::abs(QVector3D::dotProduct(blade->faces[0].normal, blade->faces[1].normal)) < .001f,
                  "lighting flags preserve the two geometric picking normals");
            const auto empty = pack->thumbnails["test:block/blade"].pixelColor(0, 0);
            check(!empty.alpha() && empty.red() > 250 && !empty.green(), "transparent texels retain blade color for mips");
            auto garden = wb::World::create({32, 1, -60, 8, 0, true, 32});
            garden.setAssets(pack);
            const auto id = garden.intern({"test:plant", {}});
            garden.setBlock(0, 9, 0, id);
            const auto mesh = wb::buildChunkMesh(garden, 0, 0, 1);
            int vertices = 0;
            for (const auto &v : mesh->opaque)
                if (v.a < 0) {
                    ++vertices;
                    check(v.ny == 1, "cross does not alternate lit and dark faces");
                }
            check(vertices == 12, "exact cutout contains no coincident backfaces");
            for (float sign : {-1.f, 1.f}) {
                const auto hit = garden.raycast({.5f + sign * 2, 9.5f, .25f}, {-sign, 0, 0}, 5);
                check(hit.valid && hit.block == id && hit.normal.x() == sign, "two-sided plant picks face incoming ray");
            }
        }
        const auto cacheDirectory = tmp.filePath("cache");
        auto cold = wb::AssetLibrary::loadCached({base}, error, {}, cacheDirectory);
        auto warm = wb::AssetLibrary::loadCached({base}, error, {}, cacheDirectory);
        check(cold && warm && !cold->restoredFromDiskCache && warm->restoredFromDiskCache,
              "first parse persists and next load restores disk cache");
        check(warm->atlas == lib->atlas && warm->sources == lib->sources && warm->version == lib->version &&
                  warm->warnings == lib->warnings, "cache preserves atlas pixels, sources and diagnostics");
        check(warm->thumbnails.size() == lib->thumbnails.size(), "cache preserves thumbnail count");
        for (auto i = lib->thumbnails.cbegin(); i != lib->thumbnails.cend(); ++i)
            check(warm->thumbnails[i.key()] == i->convertToFormat(QImage::Format_RGBA8888),
                  "cache preserves thumbnail pixels");
        for (const auto &entry : lib->catalog) {
            const auto &cached = warm->catalog[entry.name];
            check(cached.title == entry.title && cached.searchTerms == entry.searchTerms &&
                      cached.thumbnailData == entry.thumbnailData && cached.defaults == entry.defaults &&
                      cached.options == entry.options, "cache preserves catalog and Chinese search");
        }
        auto compareModels = [&](const wb::BlockState &s) {
            const auto a = lib->model(s), b = warm->model(s);
            check(a->faces.size() == b->faces.size() && a->full == b->full && a->translucent == b->translucent &&
                      a->fallback == b->fallback && a->leafCube == b->leafCube && a->thumbnail == b->thumbnail &&
                      a->diagnostic == b->diagnostic, "cached model flags and face count");
            for (size_t f = 0; f < a->faces.size(); ++f) {
                check(a->faces[f].color == b->faces[f].color && a->faces[f].normal == b->faces[f].normal &&
                          a->faces[f].cull == b->faces[f].cull, "cached model face metadata");
                for (int p = 0; p < 4; ++p)
                    check(a->faces[f].uv[p] == b->faces[f].uv[p] && a->faces[f].points[p] == b->faces[f].points[p],
                          "cached model geometry and UVs");
            }
        };
        compareModels(state);
        state.properties["axis"] = "x";
        compareModels(state);
        state.properties["axis"] = "y";
        compareModels(fence);
        const auto cacheFile = QDir(cacheDirectory).entryInfoList({"*.wbassets"}, QDir::Files).first().absoluteFilePath();
        {
            QFile corrupt(cacheFile);
            check(corrupt.open(QIODevice::ReadWrite) && corrupt.seek(corrupt.size() - 1), "open cache to corrupt");
            const auto byte = corrupt.read(1);
            corrupt.seek(corrupt.size() - 1);
            corrupt.write(QByteArray(1, char(byte[0] ^ 0x5a)));
        }
        auto repaired = wb::AssetLibrary::loadCached({base}, error, {}, cacheDirectory);
        check(repaired && !repaired->restoredFromDiskCache && repaired->atlas == lib->atlas,
              "bad checksum falls back to parsing without changing pixels");
        check(wb::AssetLibrary::loadCached({base}, error, {}, cacheDirectory)->restoredFromDiskCache,
              "corrupt cache replaced atomically");
        {
            QFile truncated(cacheFile);
            check(truncated.open(QIODevice::WriteOnly | QIODevice::Truncate), "truncate cache");
            truncated.write("WBASSET1");
        }
        check(!wb::AssetLibrary::loadCached({base}, error, {}, cacheDirectory)->restoredFromDiskCache,
              "truncated cache falls back");
        {
            QFile changed(base);
            check(changed.open(QIODevice::ReadWrite), "open source to update timestamp");
            check(changed.setFileTime(QDateTime::currentDateTimeUtc().addSecs(60), QFileDevice::FileModificationTime),
                  "modify source timestamp");
        }
        check(!wb::AssetLibrary::loadCached({base}, error, {}, cacheDirectory)->restoredFromDiskCache,
              "source modification invalidates cache");
        check(wb::AssetLibrary::loadCached({base, base}, error, {}, cacheDirectory)->sources.size() == 2 &&
                  !wb::AssetLibrary::loadCached({tmp.filePath("missing.jar")}, error, {}, cacheDirectory),
              "ordered source list and missing sources never reuse unrelated cache");
        const auto mutableJar = tmp.filePath("mutable.jar");
        auto writeMutable = [&](const QByteArray &version) {
            QZipWriter zip(mutableJar);
            zip.setCompressionPolicy(QZipWriter::NeverCompress);
            zip.addFile("version.json", "{\"id\":\"" + version + "\"}");
            zip.addFile("assets/test/textures/block/stone.png", png);
            zip.close();
        };
        writeMutable("1.20.1");
        check(bool(wb::AssetLibrary::loadCached({mutableJar}, error, {}, cacheDirectory)), "cache mutable source");
        const auto timestamp = QFileInfo(mutableJar).lastModified();
        const auto size = QFileInfo(mutableJar).size();
        writeMutable("1.20.2");
        {
            QFile file(mutableJar);
            check(file.open(QIODevice::ReadWrite) && file.setFileTime(timestamp, QFileDevice::FileModificationTime),
                  "restore changed source timestamp");
        }
        auto contentChanged = wb::AssetLibrary::loadCached({mutableJar}, error, {}, cacheDirectory);
        check(QFileInfo(mutableJar).size() == size && contentChanged && !contentChanged->restoredFromDiskCache &&
                  contentChanged->version == "1.20.2", "content hash detects same-size same-time replacement");
        auto orderA = wb::AssetLibrary::loadCached({base, mutableJar}, error, {}, cacheDirectory);
        auto orderB = wb::AssetLibrary::loadCached({mutableJar, base}, error, {}, cacheDirectory);
        check(orderA && orderB && orderA->version == "1.20.1" && orderB->version == "1.20.2" &&
                  !orderB->restoredFromDiskCache, "overlay order is part of the cache identity");
        check(QDir(cacheDirectory).entryList({"*.wbassets"}, QDir::Files).size() <= 4,
              "cache prunes only managed entries and keeps a bounded working set");
        const auto blocker = tmp.filePath("not-a-directory");
        { QFile file(blocker); check(file.open(QIODevice::WriteOnly), "create blocked cache directory"); }
        check(bool(wb::AssetLibrary::loadCached({base}, error, {}, blocker)),
              "unwritable cache never prevents resource loading");
        {
            auto snowWorld = wb::World::create(32);
            const auto solid = snowWorld.intern({"minecraft:snow_block",{}});
            const auto layer = snowWorld.intern({"minecraft:snow",{{"layers","3"}}});
            snowWorld.setBlock(0,100,0,solid);
            snowWorld.setBlock(0,101,0,layer);
            wb::World restored;
            const auto file = tmp.filePath("snow.wbench");
            check(wb::saveProject(file,snowWorld,error) && wb::loadProject(file,restored,error) &&
                  restored.palette==snowWorld.palette && restored.block(0,100,0)==solid &&
                  restored.block(0,101,0)==layer && !restored.models[solid]->fallback &&
                  !restored.models[layer]->full, "resource-free snow persistence");
            check(wb::exportMinecraft(restored,tmp.filePath("snow-export")).ok, "export resource-free snow");
            restored.setBlock(0,101,0,restored.intern({"minecraft:snow",{{"layers","0"}}}));
            check(!wb::exportMinecraft(restored,tmp.filePath("bad-snow")).ok, "invalid snow cannot export");
        }
        auto w = wb::World::create(32);
        w.setAssets(lib);
        auto id = w.intern(state);
        w.setBlock(0, 80, 0, id);
        auto hit = w.raycast({.5f, 90, .5f}, {0, -1, 0});
        check(hit.valid && hit.y == 80 && hit.block == id, "model triangle picking");
        hit = w.raycast({.1f, 81, .1f}, {0, -1, 0});
        check(hit.y != 80, "ray misses empty model space");
        const auto project = tmp.filePath("models.wbench");
        check(wb::saveProject(project, w, error), "v2 save");
        wb::World loaded;
        check(wb::loadProject(project, loaded, error) && loaded.palette == w.palette &&
                  loaded.overrides == w.overrides && loaded.resourcePaths == w.resourcePaths,
              "v2 dynamic roundtrip");
        const auto overlay = tmp.filePath("overlay.zip");
        image.fill(Qt::blue);
        png.clear();
        buffer.close();
        buffer.open(QIODevice::WriteOnly);
        image.save(&buffer, "PNG");
        {
            QZipWriter z(overlay);
            z.addFile("assets/test/textures/block/stone.png", png);
            z.close();
        }
        auto replaced = wb::AssetLibrary::load({base, overlay}, error);
        check(replaced && replaced->thumbnails["test:block/stone"].pixelColor(0, 0) == QColor(Qt::blue),
              "later pack wins");
        const auto bad = tmp.filePath("bad.zip");
        {
            QZipWriter z(bad);
            z.addFile("assets/test/../escape.json", "{}");
            z.close();
        }
        check(!wb::AssetLibrary::load({bad}, error), "unsafe resource path rejected");
        {
            QZipWriter z(bad);
            z.addFile("assets/test/blockstates/bad.json", "{invalid");
            z.close();
        }
        check(!wb::AssetLibrary::load({bad}, error), "invalid JSON rejected");
        // A bad overlay must not poison good files or replace an already usable base resource.
        {
            QZipWriter z(bad);
            z.addFile("assets/test/textures/block/stone.png", "bad png");
            z.addFile("assets/test/models/block/base.json", "{invalid");
            z.addFile("assets/test/blockstates/pillar.json", "{invalid");
            z.addFile("assets/test/textures/block/old iron/unused.png", png);
            z.addFile("assets/test/../escape.json", "{}");
            z.addFile("assets/test/textures/block/valid.png", png);
            z.addFile("assets/test/optifine/ctm/valid.png", png);
            z.addFile("assets/test/lang/en_us.json", R"({"block.test.pillar":"English pillar"})");
            z.addFile("assets/test/lang/zh_cn.json", R"({"block.test.pillar":"测试柱"})");
            z.close();
        }
        auto mixed = wb::AssetLibrary::load({base, bad}, error);
        check(mixed && mixed->skippedEntries == 5 && mixed->unsupportedEntries == 1,
              "mixed pack counts skipped files and unsupported effects");
        check(mixed->thumbnails["test:block/valid"].pixelColor(0, 0) == QColor(Qt::blue),
              "valid resource after bad entries still loads");
        check(mixed->thumbnails["test:block/stone"].pixelColor(10, 10) == QColor(Qt::red),
              "bad PNG overlay preserves lower texture");
        check(mixed->model(state)->faces.size() == 6 && !mixed->model(state)->fallback,
              "bad model and blockstate JSON preserve lower models");
        check(mixed->catalog["test:pillar"].title == "测试柱", "external Chinese beats English");
        check(mixed->warnings.join('\n').contains("old iron"), "diagnostics identify skipped path");
        if (app.arguments().size() > 1) {
            auto real = wb::AssetLibrary::load({app.arguments()[1]}, error);
            check(bool(real), qPrintable(error));
            check(real->version == "1.20.1" && real->catalog.size() > 1000,
                  "official client complete asset catalog");
            checkOpticalVolumes(real);
            // Optional independent oracle. Each row is the server's state
            // string, getLightEmission() and a default-state flag.
            const auto registry=qEnvironmentVariable("WB_LIGHT_REGISTRY");
            if (!registry.isEmpty()) {
                QFile input(registry);
                check(input.open(QIODevice::ReadOnly),"open light registry");
                int total=0, emitting=0, mismatches=0;
                QSet<QString> blocks, lights;
                while (!input.atEnd()) {
                    auto cols=QString::fromUtf8(input.readLine()).trimmed().split('\t');
                    check(cols.size()==3,"registry row");
                    const auto token=cols[0];
                    wb::BlockState s{token.section('{',1).section('}',0,0),{}};
                    for (const auto &kv:token.section('[',1).chopped(1).split(',',Qt::SkipEmptyParts))
                        s.properties[kv.section('=',0,0)]=kv.section('=',1);
                    blocks.insert(s.name);
                    ++total;
                    const int level=cols[1].toInt();
                    if (level) { ++emitting; lights.insert(s.name); }
                    auto compare=[&](const wb::BlockState &state) {
                        const auto model=real->model(state);
                        const int actual=qRound(model->emission*15);
                        if (actual!=level || qRound(wb::fallbackModel(wb::BlockCount,state)->emission*15)!=level) {
                            if (++mismatches<=10) std::cerr<<state.label().toStdString()<<" "<<actual<<" expected "<<level<<std::endl;
                        }
                    };
                    compare(s);
                    if (cols[2]=="1") compare({s.name,{}});
                }
                std::cout<<"Java registry "<<blocks.size()<<" blocks, "<<total<<" states, "
                         <<lights.size()<<" lights, "<<emitting<<" positive, "<<mismatches<<" mismatches"<<std::endl;
                check(blocks.size()==1003 && total==24135 && lights.size()==88 && emitting==1532 &&
                      !mismatches,"all vanilla block states and defaults match 1.20.1");
            }
            const auto grass = real->model({"minecraft:grass", {}});
            check(grass->faces.size() == 2 && grass->faces[0].unshaded && grass->faces[1].unshaded,
                  "real tinted_cross contains one face per sheet");
            check(real->model({"minecraft:lava", {{"level", "0"}}})->emission == 1 &&
                      real->model({"minecraft:glowstone", {}})->emission == 1 &&
                      real->model({"minecraft:torch", {}})->emission > .8f,
                  "lava and typical light sources carry emission");
            for (const auto &name :
                 QStringList{"anvil", "oak_door", "oak_fence", "lantern", "oak_slab", "oak_stairs"}) {
                auto s = real->catalog["minecraft:" + name].defaults;
                auto m = real->model(s);
                check(!m->fallback && !m->faces.empty() && !m->thumbnail.isEmpty(),
                      qPrintable("real model " + name));
                check(!m->full, qPrintable("noncube " + name));
                for (const auto &f : m->faces)
                    for (int p = 0; p < 4; ++p) {
                        check(std::isfinite(f.points[p].lengthSquared()) && f.uv[p].x() >= 0 &&
                                  f.uv[p].x() <= 1 && f.uv[p].y() >= 0 && f.uv[p].y() <= 1,
                              "model vertices and atlas UV");
                    }
                std::cout << name.toStdString() << ": " << m->faces.size() << " faces\n";
            }
            check(real->catalog["minecraft:anvil"].title == "铁砧", "bundled Chinese beats JAR English");
            for (auto i = real->catalog.begin(); i != real->catalog.end(); ++i)
                check(i->title != i.key(), "all official resource entries have bundled names");
            {
                QZipWriter z(overlay);
                z.addFile("assets/minecraft/lang/zh_cn.json", R"({"block.minecraft.anvil":"资源包铁砧"})");
                z.close();
            }
            auto renamed = wb::AssetLibrary::load({app.arguments()[1], overlay}, error);
            check(renamed && renamed->catalog["minecraft:anvil"].title == "资源包铁砧",
                  "external Chinese overrides bundled translation");
            if (app.arguments().size() > 2) {
                auto pack = wb::AssetLibrary::load({app.arguments()[1], app.arguments()[2]}, error);
                check(bool(pack), qPrintable(error));
                check(pack->skippedEntries > 0 && pack->unsupportedEntries > 0, "Stay True diagnostics");
                check(pack->version == "1.20.1" && pack->catalog.size() == real->catalog.size(),
                      "1.21 overlay does not redefine base export version or catalog");
                check(pack->thumbnails["minecraft:block/stone"] != real->thumbnails["minecraft:block/stone"],
                      "Stay True valid stone texture overlays base");
                check(!pack->model(pack->catalog["minecraft:anvil"].defaults)->fallback,
                      "Stay True model resolves against base resources");
                auto preview = wb::World::create(128);
                preview.setAssets(pack);
                QDir().mkpath("test-output");
                check(wb::saveProject("test-output/stay-true-preview.wbench", preview, error),
                      "Stay True fixture");
                std::cout << "Stay True: " << pack->skippedEntries << " skipped, " << pack->unsupportedEntries
                          << " unsupported, " << pack->catalog.size() << " catalog entries\n";
            }
            {
                auto world = wb::World::create(64);
                world.setAssets(real);
                auto birch = real->catalog["minecraft:birch_leaves"].defaults;
                auto oak = real->catalog["minecraft:oak_leaves"].defaults;
                oak.properties["persistent"] = "true";
                world.setBlock(-1, 220, 0, world.intern(birch));
                world.setBlock(0, 220, 0, world.intern(oak));
                for (int cx : {-1, 0}) {
                    auto mesh = wb::buildChunkMesh(world, cx, 0, 1);
                    const auto exterior = std::count_if(mesh->opaque.begin(), mesh->opaque.end(),
                                                        [](const auto &v) { return v.y >= 220; });
                    check(exterior == 30, "mixed leaves across chunk edge expose five faces each");
                }
                wb::StructureAsset pair;
                pair.blocks.push_back({0, 0, 0, birch.label()});
                pair.blocks.push_back({1, 0, 0, oak.label()});
                check(wb::buildAssetGhost(world, pair)->opaque.size() == 60,
                      "ghost culls only shared leaf faces");
                check(!real->model(oak)->hidesFace(
                          *real->model(real->catalog["minecraft:oak_fence"].defaults), false),
                      "partial resource model preserves neighboring foliage");
            }
            auto gallery = wb::World::create(32);
            gallery.heights.fill(4);
            gallery.overrides.clear();
            gallery.seaLevel = -60;
            gallery.setAssets(real);
            gallery.theme.enabled = true;
            gallery.theme.beaches = false;
            gallery.theme.bands.front().surface =
                gallery.intern(real->catalog["minecraft:gold_block"].defaults);
            check(gallery.block(12, 4, 12) == gallery.theme.bands.front().surface,
                  "theme uses real dynamic material outside independent overrides");
            int x = -6;
            for (const auto &name : QStringList{"anvil", "oak_door", "oak_fence", "lantern", "oak_stairs"}) {
                auto s = real->catalog["minecraft:" + name].defaults;
                if (name == "oak_fence") {
                    s.properties["east"] = "true";
                    s.properties["west"] = "true";
                }
                gallery.setBlock(x, 5, 0, gallery.intern(s));
                if (name == "oak_door") {
                    s.properties["half"] = "upper";
                    gallery.setBlock(x, 6, 0, gallery.intern(s));
                }
                x += 3;
            }
            QDir().mkpath("test-output");
            check(wb::saveProject("test-output/model-gallery.wbench", gallery, error), "gallery fixture");
            const QString exportRoot = "test-output/models-" + QUuid::createUuid().toString(QUuid::Id128);
            QDir().mkpath(exportRoot);
            check(wb::exportMinecraft(gallery, exportRoot + "/minecraft").ok,
                  "dynamic blockstate Minecraft export");
            QJsonArray expected;
            expected << QJsonObject{{"position", QJsonArray{12, 4, 12}},
                                    {"Name", "minecraft:gold_block"},
                                    {"Properties", QJsonObject{}}};
            for (const auto &[key, b] : gallery.overrides) {
                int x, y, z;
                gallery.decode(key, x, y, z);
                QJsonObject props;
                for (auto p = gallery.palette[b].properties.begin(); p != gallery.palette[b].properties.end();
                     ++p)
                    props[p.key()] = p.value();
                expected << QJsonObject{{"position", QJsonArray{x, y, z}},
                                        {"Name", gallery.palette[b].name},
                                        {"Properties", props}};
            }
            QFile manifest(exportRoot + "/expected_models.json");
            check(manifest.open(QIODevice::WriteOnly), "model export manifest");
            manifest.write(QJsonDocument(expected).toJson());
            manifest.close();
            QFile last("test-output/latest-model-export.txt");
            last.open(QIODevice::WriteOnly);
            last.write(QFileInfo(exportRoot).absoluteFilePath().toUtf8());
            last.close();
            check(sameMesh(wb::buildChunkMesh(gallery, 0, 0, 1), wb::referenceChunkMesh(gallery, 0, 0, 1)),
                  "real resource mesher matches exhaustive geometry");
            auto unsupported = gallery;
            unsupported.resourceVersion = "1.21";
            check(!wb::exportMinecraft(unsupported, exportRoot + "/wrong-version").ok,
                  "wrong version export rejected");
            unsupported = gallery;
            unsupported.assets.reset();
            check(!wb::exportMinecraft(unsupported, exportRoot + "/missing-assets").ok,
                  "unvalidated dynamic state export rejected");
            int fallback = 0;
            for (auto i = real->catalog.begin(); i != real->catalog.end(); ++i)
                if (real->model(i->defaults)->fallback)
                    ++fallback;
            std::cout << "Client catalog " << real->catalog.size() << ", fallback models " << fallback
                      << ", atlas " << real->atlas.width() << "x" << real->atlas.height() << "\n";
        }
        std::cout << "PASS " << checks << " asset checks\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "FAIL after " << checks << ": " << e.what() << "\n";
        return 1;
    }
}
