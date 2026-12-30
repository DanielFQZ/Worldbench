#include "GraphBuildStates.h"
#include "core/WorldCreation.h"
#include "TerrainTileTests.h"
#include "core/Mesh.h"
#include "core/MinecraftExport.h"
#include "core/Project.h"
#include "core/ProjectFormat.h"
#include "core/World.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <cmath>
#include <iostream>
#include <stdexcept>
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir temporary;
    int checks = 0;
    auto check = [&](bool ok, const char *message) {
        ++checks;
        if (!ok)
            throw std::runtime_error(message);
    };
    try {
        const QString base = app.arguments().value(1, temporary.path());
        check(QDir().mkpath(base), "fixture output");
        terrainTileChecks(check,temporary.path());
        {
            wb::TerrainInstance test;
            test.id=test.name="chain";
            test.width=test.depth=64;
            test.low=0;test.high=32;
            wb::PcgGraph chain;
            chain.id=test.id;
            chain.nodes.push_back({"0","constant",{{"value",.25}}});
            for(int i=1;i<128;++i) {
                chain.nodes.push_back({QString::number(i),i==127?"output_height":"invert",{}});
                chain.connections.push_back({QString::number(i-1),"value",QString::number(i),"value"});
            }
            QString failure;
            std::atomic_bool cancelled=false;
            check(wb::bakeTerrain(test,chain.toJson(),failure,cancelled,65) && test.image &&
                  test.image->values.front()==16384,"bake a full 128 node chain");
            QJsonArray nodes, links;
            for(int i=0;i<128;++i)nodes.append(QJsonObject{{"id",QString::number(i)}});
            for(int i=0;i<384;++i)links.append(QJsonObject{});
            QJsonObject graph{{"nodes",nodes},{"connections",QJsonArray{}}};
            QString error;
            check(wb::expandMacros(graph,true,error),"128 terrain nodes accepted by the structural gate");
            nodes.append(QJsonObject{{"id","extra"}});
            graph["nodes"]=nodes;
            check(!wb::expandMacros(graph,true,error),"129 terrain nodes rejected before expansion");
            nodes.removeLast();
            graph["nodes"]=nodes;
            links.append(QJsonObject{});
            graph["connections"]=links;
            check(!wb::expandMacros(graph,true,error),"385 terrain links rejected before expansion");
        }
        {
            using namespace wb;
            using wb::graphbuild::terrainStates;
            TerrainInstance t;
            t.id=t.name="extent";
            t.width=513;t.depth=257;t.low=0;t.high=64;
            PcgGraph graph;
            graph.id=t.id;
            graph.nodes={{"p","perlin",{{"octaves",7},{"scale",37},{"warp",6}}},
                         {"height","output_height",{}},{"g","slope",{{"min",.12},{"max",.35}}},
                         {"wet","output_wetness",{}},{"flat","constant",{{"value",.5}}},
                         {"rock","output_rockiness",{}}};
            graph.connections={{"p","value","height","value"},{"p","value","g","value"},
                               {"g","value","wet","value"},{"flat","value","rock","value"}};
            const auto recipe=graph.toJson();
            std::atomic_bool stop=false;
            QString error;
            check(bakeTerrain(t,recipe,error,stop,257) && t.gridSize()==QSize(257,129),"sample footprint endpoints");
            const auto height=t.image;
            t.x=441;t.z=-76;t.previewEdge=65;
            check(!t.scalePending(12),"translation and preview changes leave bake current");
            TerrainInstance view=t;
            auto pixels=previewHeight(t,recipe,{},-1,stop,0,12,&view);
            check(pixels && pixels->width==65 && pixels->depth==33 &&
                  view.channels[0] && view.channels[0]->width==65 && view.channels[3]->depth==33 &&
                  t.image==height && t.channels[0]->width==257,"preview evaluates its own channel set");
            for(int z=0;z<33;++z)for(int x=0;x<65;++x)
                check(pixels->values[z*65+x]==height->values[z*4*257+x*4],"fixed layers agree on coincident samples");
            t.scaleY=200;
            auto states=terrainStates(t);
            check(t.scalePending(12) && states["height"]=="built" && states["wet"]=="pending" &&
                  states["rock"]=="built","vertical edit only propagates through slope");
            t.scaleY=100;t.sampleX=512;
            states=terrainStates(t);
            check(states["height"]=="pending" && states["wet"]=="pending" && states["rock"]=="built",
                  "moving the sample window propagates without a graph draft");
            std::vector<TerrainInstance> loaded;
            check(loadTerrain(saveTerrain({t}),loaded,error) && loaded.front()==t && loaded.front().scalePending(12),
                  "saved pending state survives reload");
            stop=true;
            check(!bakeTerrain(t,recipe,error,stop,513) && t==loaded.front(),"cancel keeps settings and pixels");
            stop=false;
            check(bakeTerrain(t,recipe,error,stop) && !t.scalePending(12) && *height!=*t.image,"stored bake edge and origin");
            for(int z=0;z<129;++z)
                check(height->values[z*257+256]==t.image->values[z*257],"adjacent anchored windows share one edge");
            auto relative=graph;
            relative.nodes[2].type="worldheight";
            relative.nodes[2].parameters={{"min",0},{"max",22}};
            check(bakeTerrain(t,relative.toJson(),error,stop) && t.scalePending(32) &&
                  terrainStates(t,false,32)["height"]=="built" && terrainStates(t,false,32)["wet"]=="pending",
                  "implicit sea-relative world height only expires its own output");
            t.width=1;
            check(t.gridSize()==QSize(1,257) && bakeTerrain(t,recipe,error,stop) && t.image->width==1,
                  "one sample on a collapsed axis");
            t.depth=1;
            check(t.gridSize()==QSize(1,1),"single point terrain");
            t.width=513;t.depth=257;
            check(t.gridSize()==QSize(257,129),"repeated resizes use the physical spans");
            auto autoGraph=graph;
            autoGraph.nodes[0].parameters["octaves"]=0;
            auto coarse=previewHeight(t,autoGraph.toJson(),{},-1,stop,65);
            auto fine=previewHeight(t,autoGraph.toJson(),{},-1,stop,257);
            bool detail=false;
            for(int z=0;z<33;++z)for(int x=0;x<65;++x)
                detail|=coarse && fine && coarse->values[z*65+x]!=fine->values[z*4*257+x*4];
            check(detail,"automatic noise adds detail at higher sampling density");
        }
        {
            using namespace wb::graphbuild;
            wb::TerrainInstance terrain;
            terrain.id = "lights";
            wb::PcgGraph graph;
            graph.id = terrain.id;
            graph.nodes = {{"a", "constant", {{"value", .25}}}, {"mask", "invert", {}},
                           {"height", "output_height", {}}, {"b", "constant", {}},
                           {"wet", "output_wetness", {}}, {"unused", "perlin", {}}};
            graph.connections = {{"a", "value", "mask", "value"}, {"mask", "value", "height", "value"},
                                 {"b", "value", "wet", "value"}};
            terrain.draft = graph.toJson();
            auto states = terrainStates(terrain);
            check(states["height"] == "pending" && states["a"] == "pending", "missing raster is not built");
            std::atomic_bool stop{false};
            QString error;
            check(wb::bakeTerrain(terrain, graph.toJson(), error, stop, 16), "build graph with independent outputs");
            states = terrainStates(terrain);
            check(states["mask"] == "built" && states["height"] == "built" && states["wet"] == "built" &&
                  states["unused"] == "pending", "only evaluated branches are built");
            graph.nodes[0].parameters["uiX"] = 25;
            graph.nodes[1].parameters["uiY"] = -32;
            std::swap(graph.connections[0], graph.connections[1]);
            terrain.draft = graph.toJson();
            check(terrainStates(terrain) == states, "layout and link ordering preserve the bake");
            graph.nodes[0].parameters["value"] = .5;
            terrain.draft = graph.toJson();
            states = terrainStates(terrain);
            check(states["a"] == "pending" && states["mask"] == "pending" && states["height"] == "pending" &&
                  states["wet"] == "built", "editing a source invalidates only its branch");
            states = terrainStates(terrain, true);
            check(states["height"] == "error" && states["wet"] == "built", "failed edit retains independent output");
            graph.connections[1].fromNode = "b";
            terrain.draft = graph.toJson();
            states = terrainStates(terrain);
            check(states["b"] == "built" && states["mask"] == "pending" && states["height"] == "pending",
                  "rewiring an existing source invalidates consumers");
            check(wb::bakeTerrain(terrain, graph.toJson(), error, stop, 16), "rebuild after rewiring");
            states = terrainStates(terrain);
            check(states["height"] == "built" && states["a"] == "pending", "rebuild excludes disconnected branch");
            graph.nodes[3].type = "image_input";
            terrain.draft = graph.toJson();
            states = terrainStates(terrain);
            check(states["b"] == "error" && states["mask"] == "error" && states["height"] == "error" &&
                  states["wet"] == "error", "missing image blocks every downstream output");
            graph.nodes[3].type = "constant";
            graph.connections.pop_back();
            terrain.draft = graph.toJson();
            states = terrainStates(terrain);
            check(states["height"] == "built" && states["wet"] == "error" &&
                  !wb::bakeTerrain(terrain, graph.toJson(), error, stop, 16), "channel input required by actual bake");
            terrain.draft = {};
            terrain.channels[0].reset();
            states = terrainStates(terrain);
            check(states["wet"] == "pending" && states["height"] == "built" && states["b"] == "built",
                  "a missing output raster does not discard a shared source");
            graph.version = 2;
            graph.surfaceMaterial = true;
            graph.nodes = {{"a", "constant", {}}, {"surface", "output_surface", {}}, {"idle", "multiply", {}}};
            graph.connections = {{"a", "value", "surface", "value"}};
            states = pcgStates(graph);
            check(states["surface"] == "built" && states["a"] == "built" && states["idle"] == "pending",
                  "committed material uses only the compiled output chain");
            graph.nodes[1].type = "output_scatter";
            check(pcgStates(graph)["surface"] == "error", "compiler rejects scatter in a surface material");
            graph.surfaceMaterial = false;
            graph.connections.clear();
            states = pcgStates(graph);
            check(states["surface"] == "built" && states["a"] == "pending",
                  "unconnected PCG output uses a legal default");
        }
        {
            wb::WorldOptions options{257, -12345, 12, 70, 64, false, 193};
            auto noise = wb::World::create(options), repeat = wb::World::create(options);
            options.seed += 997;
            auto other = wb::World::create(options);
            size_t different = 0; int low = 319, high = -64, maxStep = 0;
            for (int i=0; i<int(noise.heights.size()); ++i) {
                const int h = noise.heights.rawBase(i);
                check(h == repeat.heights.rawBase(i), "Perlin seed is reproducible");
                check(h >= 6 && h <= 134, "Perlin stays inside requested amplitude");
                low=std::min(low,h); high=std::max(high,h);
                different += h != other.heights.rawBase(i);
                if (i%noise.width) maxStep=std::max(maxStep,std::abs(h-int(noise.heights.rawBase(i-1))));
            }
            check(high-low>30 && maxStep<12 && different>noise.heights.size()/2,
                  "Perlin has relief, smooth transitions and seeds do not alias at 997");
            check(!noise.heights.dense && noise.heights.generator==1, "new terrain stays lazy");
            QString noiseError; wb::World loaded;
            const auto path=base+"/perlin.wbench";
            check(wb::saveProject(path,noise,noiseError) && wb::loadProject(path,loaded,noiseError) && loaded.heights==noise.heights,
                  "Perlin indexed project round trip");
            auto meta=wb::projectMetadata(noise,true);
            check(meta["format"]==14 && wb::decodeProjectMetadata(meta,loaded,noiseError) && loaded.heights==noise.heights,
                  "Perlin inline project round trip");
            auto terrain=meta["terrain"].toObject(); terrain["generator"]="unknown"; meta["terrain"]=terrain;
            check(!wb::decodeProjectMetadata(meta,loaded,noiseError), "unknown noise version rejected");
            terrain.remove("generator"); meta["terrain"]=terrain; meta["format"]=8;
            check(wb::decodeProjectMetadata(meta,loaded,noiseError) && loaded.heights.generator==0,
                  "old project preserves legacy generator");
            for (int i=0;i<int(loaded.heights.size());i+=97) {
                const double x=i%loaded.width+loaded.originX, z=i/loaded.width+loaded.originZ, phase=(loaded.seed%997)*.009;
                const auto expected=int(std::lround(70+64*(.55*std::sin(x*.045+phase)*std::cos(z*.05-phase)+.3*std::cos(x*.09+z*.04+phase)+.15*std::sin(z*.13-phase))));
                check(loaded.heights.rawBase(i)==expected,"legacy field matches original formula");
            }
            auto legacy=loaded;
            check(wb::saveProject(path,legacy,noiseError) && wb::loadProject(path,loaded,noiseError) && loaded.heights==legacy.heights,
                  "legacy project resave preserves heights");
            options.flat=true; auto flat=wb::World::create(options);
            check(flat.heights.rawBase(129)==70, "flat preset unchanged");
            options.flat=false; options.baseHeight=318; options.variation=128;
            auto upper=wb::World::create(options);
            options.baseHeight=-63; auto lower=wb::World::create(options);
            for (int i=0;i<int(lower.heights.size());i+=17)
                check(upper.heights.rawBase(i)<=318 && lower.heights.rawBase(i)>=-63,"world vertical limits respected");
        }
        QImage precision(4, 1, QImage::Format_Grayscale16);
        auto *row = reinterpret_cast<quint16 *>(precision.scanLine(0));
        row[0] = 0;
        row[1] = 1;
        row[2] = 32768;
        row[3] = 65535;
        check(precision.save(base + "/precision.png"), "write 16-bit PNG");
        QString error;
        auto decoded = wb::loadHeightmap(base + "/precision.png", error);
        check(decoded && decoded->values == std::vector<uint16_t>{0, 1, 32768, 65535},
              "16-bit precision retained");
        QImage eight(2, 2, QImage::Format_Grayscale8);
        eight.fill(127);
        check(eight.save(base + "/eight.png"), "write 8-bit PNG");
        auto eightData = wb::loadHeightmap(base + "/eight.png", error);
        check(eightData && eightData->values[0] == 127 * 257, "8-bit full-range conversion");
        QImage bad(2, 2, QImage::Format_RGBA8888);
        bad.fill(Qt::red);
        bad.save(base + "/color.png");
        check(!wb::loadHeightmap(base + "/color.png", error), "color input rejected");
        bad.fill(Qt::transparent);
        bad.save(base + "/alpha.png");
        check(!wb::loadHeightmap(base + "/alpha.png", error), "transparent input rejected");
        auto white = std::make_shared<wb::HeightmapData>();
        white->width = white->depth = 2;
        white->values.assign(4, 65535);
        auto black = std::make_shared<wb::HeightmapData>(*white);
        black->values.assign(4, 0);
        wb::TerrainInstance a;
        a.id = "a";
        a.name = "mountain";
        a.image = white;
        a.x = -8;
        a.z = -8;
        a.width = a.depth = 17;
        a.low = 10;
        a.high = 30;
        a.feather = 0;
        check(a.apply(10, 0, 0) == 30 && a.apply(10, 9, 0) == 10, "instance bounds and replace");
        {
            auto pit = a;
            pit.inverted = true;
            pit.y = 54;
            check(pit.apply(64, 0, 0) == 44 && pit.apply(64, 9, 0) == 64, "reflect around shifted base");
            pit.blend = 4;
            check(pit.apply(64, 0, 0) == 44 && pit.apply(64, -8, 0) == 64, "smart depression and rim");
            pit.mask = black;
            check(pit.apply(64, 0, 0) == 64, "inversion respects mask");
            pit.mask.reset();
            pit.blend = 0;
            pit.rotationX = 5;
            check(pit.apply(64, 0, 0) < 44, "tilted reflected height field");
        }
        a.blend = 1;
        check(a.apply(10, 0, 0) == 40, "add mode");
        a.blend = 2;
        check(a.apply(50, 0, 0) == 50, "max mode");
        a.blend = 3;
        check(a.apply(10, 0, 0) == 10, "min mode");
        a.blend = 0;
        a.opacity = 50;
        check(a.apply(10, 0, 0) == 20, "opacity blending");
        a.opacity = 100;
        a.mask = black;
        check(a.apply(10, 0, 0) == 10, "black mask preserves base");
        a.mask = white;
        check(a.apply(10, 0, 0) == 30, "white mask applies height");
        a.feather = 50;
        check(a.apply(10, -8, 0) == 10 && a.apply(10, 0, 0) == 30, "edge feather");
        a.feather = 0;
        a.mask.reset();
        a.enabled = false;
        check(a.apply(10, 0, 0) == 10, "disabled instance ignored");
        a.enabled = true;
        wb::HeightmapData ramp{2, 2, {0, 65535, 0, 65535}};
        check(std::abs(ramp.sample(.5, .3) - .5) < 1e-9, "bilinear sampling");
        auto world = wb::World::create(wb::WorldOptions{32, 42, -60, 10, 0, true});
        world.heights.instances = {a};
        check(world.height(0, 0) == 30 && world.height(10, 0) == 10, "authoritative composed terrain");
        auto b = a;
        b.id = "b";
        b.high = 40;
        world.heights.instances.push_back(b);
        check(world.height(0, 0) == 40, "later instance overlays earlier");
        std::swap(world.heights.instances[0], world.heights.instances[1]);
        check(world.height(0, 0) == 30, "reorder changes overlap");
        auto snapshot = world;
        world.heights.instances[1].x = 10;
        check(snapshot.height(0, 0) == 30 && world.height(0, 0) == 40, "snapshot isolates transforms");
        world.heights.set(world.column(0, 0), 55);
        world.heights.instances[0].enabled = false;
        check(world.height(0, 0) == 25,
              "relative sculpt survives while removed instance contribution disappears");
        wb::Command command;
        command.terrainBefore =
            std::make_shared<const std::vector<wb::TerrainInstance>>(world.heights.instances);
        auto changed = world.heights.instances;
        changed.clear();
        command.terrainAfter = std::make_shared<const std::vector<wb::TerrainInstance>>(changed);
        world.apply(command, true);
        check(world.heights.instances.empty(), "instance removal command");
        world.apply(command, false);
        check(world.heights.instances.size() == 2 && world.height(0, 0) == 25,
              "instance undo preserves manual edits");
        world.heights.instances[0].mask = decoded;
        world.heights.instances[0].maskName = "precision.png";
        check(wb::saveProject(base + "/embedded.wbench", world, error), "save embedded instances");
        QFile::remove(base + "/precision.png");
        wb::World loaded;
        check(wb::loadProject(base + "/embedded.wbench", loaded, error) && loaded.heights == world.heights &&
                  loaded.heights.instances == world.heights.instances,
              "reopen without source image preserves data and edits");
        auto pinned = wb::World::create(wb::WorldOptions{32, 42, -60, 10, 0, true});
        pinned.heights.instances = {a};
        pinned.heights.set(pinned.column(0, 0), 40);
        pinned.heights.instances[0].high = 40;
        check(wb::saveProject(base + "/pinned.wbench", pinned, error) &&
                  wb::loadProject(base + "/pinned.wbench", loaded, error),
              "coincident manual edit saved");
        wb::Stroke stroke(loaded);
        stroke.stamp({true, 0, 40, 0, {.5f, 41, .5f}, {0, 1, 0}, wb::Grass}, 0, 1, 1, wb::Stone, false);
        auto change = stroke.finish("raise");
        loaded.apply(change, false);
        loaded.heights.instances[0].high = 60;
        check(loaded.height(0, 0) == 70, "save and undo preserve relative sculpt after instance remapping");
        auto layered = wb::World::create(wb::WorldOptions{32, 42, -60, 10, 0, true});
        auto addA = a;
        addA.blend = 1;
        addA.low = 0;
        addA.high = 20;
        auto addB = addA;
        addB.id = "second";
        addB.high = 30;
        layered.heights.instances = {addA, addB};
        wb::Stroke raise(layered);
        raise.stamp({true, 0, 60, 0, {.5f, 61, .5f}, {0, 1, 0}, wb::Grass}, 0, 1, 4, wb::Stone, false);
        auto raised = raise.finish("relative");
        check(layered.height(0, 0) == 64, "two additive instances plus sculpt");
        layered.heights.instances[0].enabled = false;
        layered.heights.instances[1].enabled = false;
        check(layered.height(0, 0) == 14, "disabling both instances keeps only plus four sculpt");
        wb::SculptLayer second;
        second.id = "layer2";
        second.name = "第二层";
        layered.heights.layers.push_back(second);
        layered.heights.activeLayer = second.id;
        layered.heights.set(layered.column(0, 0), 21);
        auto layerSnapshot = layered;
        layered.heights.layers[0].enabled = false;
        check(layered.height(0, 0) == 17 && layerSnapshot.height(0, 0) == 21,
              "independent layer visibility and snapshot");
        layered.apply(raised, false);
        layered.heights.layers[0].enabled = true;
        check(layered.height(0, 0) == 17, "undo targets original layer after active layer changes");
        check(wb::saveProject(base + "/layers.wbench", layered, error) &&
                  wb::loadProject(base + "/layers.wbench", loaded, error) &&
                  loaded.heights.layers == layered.heights.layers && loaded.heights.activeLayer == second.id,
              "layer persistence");
        {
            auto legacy = wb::World::create(wb::WorldOptions{32, 42, -60, 10, 0, true});
            legacy.heights.instances = {a};
            check(wb::saveProject(base + "/legacy.wbench", legacy, error), "legacy fixture source");
            QFile source(base + "/legacy.wbench");
            source.open(QIODevice::ReadOnly);
            auto root = wb::projectMetadata(legacy, true);
            source.close();
            root["format"] = 4;
            root.remove("sculptLayers");
            root.remove("activeLayer");
            root["heightChanges"] = QJsonArray{QJsonValue(QJsonArray{legacy.column(0, 0), 35})};
            auto data = QJsonDocument(root).toJson(QJsonDocument::Compact);
            source.open(QIODevice::WriteOnly);
            source.write(QByteArray("WBENCH01", 8) +
                         QCryptographicHash::hash(data, QCryptographicHash::Sha256) + qCompress(data));
            source.close();
            const bool migrated = wb::loadProject(source.fileName(), loaded, error);
            if (!migrated)
                throw std::runtime_error(error.toStdString());
            check(loaded.height(0, 0) == 35, "v4 migration preserves visible heights");
            loaded.heights.instances[0].enabled = false;
            check(loaded.height(0, 0) == 15, "v4 migrated sculpt becomes relative to instances");
        }
        auto rotated = a;
        rotated.image = black;
        rotated.low = 10;
        rotated.high = 10;
        rotated.rotationX = 30;
        check(std::abs(rotated.apply(0, 0, 4) - (10 - 4 / std::sqrt(3.))) < 1e-4,
              "X rotation plane intersection");
        rotated.rotationX = 0;
        rotated.rotationZ = 30;
        check(std::abs(rotated.apply(0, 4, 0) - (10 + 4 / std::sqrt(3.))) < 1e-4,
              "Z rotation plane intersection");
        rotated.rotationZ = 0;
        rotated.rotationY = 90;
        rotated.width = 5;
        rotated.depth = 17;
        rotated.x = -2;
        check(rotated.apply(-5, 6, 0) == 10 && rotated.apply(-5, 0, 6) == -5,
              "Y rotation changes rectangular footprint");
        rotated.rotationY = 0;
        rotated.scaleX = 400;
        rotated.y = 7;
        check(rotated.apply(-5, 6, 0) == 17, "horizontal scaling and vertical translation");
        auto curved = std::make_shared<wb::HeightmapData>();
        curved->width = curved->depth = 17;
        for (int z = 0; z < 17; ++z)
            for (int x = 0; x < 17; ++x)
                curved->values.push_back(uint16_t((x * x + z * 17) * 70));
        auto accelerated = std::make_shared<wb::HeightmapData>(*curved);
        accelerated->buildBounds();
        rotated = a;
        rotated.image = curved;
        rotated.rotationX = 23;
        rotated.rotationY = 31;
        rotated.rotationZ = -17;
        auto fast = rotated;
        fast.image = accelerated;
        for (int z = -14; z <= 14; ++z)
            for (int x = -14; x <= 14; ++x)
                check(std::abs(fast.apply(-50, x, z) - rotated.apply(-50, x, z)) < 1e-7,
                      "hierarchy matches uncached bilinear ray intersection");
        {
            auto linked = world.heights.instances;
            auto renamed = linked;
            renamed.front().name += "-renamed";
            check(renamed != linked && wb::sameSceneTerrain(renamed, linked),
                  "terrain rename preserves the generated scene but remains a document change");
            renamed.front().x++;
            check(!wb::sameSceneTerrain(renamed, linked), "renaming and moving still invalidates terrain");
            linked.front().librarySourceId = "original-heightmap";
            linked.front().inverted = true;
            auto encoded = wb::saveTerrain(linked);
            std::vector<wb::TerrainInstance> decoded;
            check(wb::loadTerrain(encoded, decoded, error) && decoded == linked,
                  "terrain library provenance survives serialization");
            linked.front().libraryOnly = true;
            encoded = wb::saveTerrain(linked);
            auto libraryWorld = world;
            libraryWorld.heights.instances = linked;
            auto baseWorld = world;
            baseWorld.heights.instances.erase(baseWorld.heights.instances.begin());
            check(wb::loadTerrain(encoded, decoded, error) && decoded == linked &&
                      libraryWorld.height(0, 0) == baseWorld.height(0, 0),
                  "library-only terrain source survives serialization");
            check(wb::sameSceneTerrain(linked, baseWorld.heights.instances), "library source does not change scene composition");
            const auto libraryPath = base + "/library-only.wbench";
            wb::World reopened;
            check(wb::saveProject(libraryPath, libraryWorld, error) && wb::loadProject(libraryPath, reopened, error) &&
                      reopened.heights.instances == linked && reopened.height(0, 0) == libraryWorld.height(0, 0),
                  "chunked project preserves library sources without placing them");
            auto libraryMetadata = wb::projectMetadata(libraryWorld, true);
            check(libraryMetadata["format"] == 10 && wb::projectMetadata(libraryWorld, false)["format"] == 11,
                  "library-only projects require a version that older clients reject");
            check(wb::decodeProjectMetadata(libraryMetadata, reopened, error) && reopened.heights.instances == linked,
                  "inline project preserves library-only sources");
            auto records = encoded["instances"].toArray();
            auto record = records[0].toObject(); record.remove("librarySourceId"); record.remove("libraryOnly"); records[0] = record;
            encoded["instances"] = records;
            check(wb::loadTerrain(encoded, decoded, error) && decoded.front().librarySourceId.isEmpty() && !decoded.front().libraryOnly,
                  "legacy terrain entries remain independent library assets");
            record["librarySourceId"] = 123; records[0] = record; encoded["instances"] = records;
            const auto before = decoded;
            check(!wb::loadTerrain(encoded, decoded, error) && decoded == before,
                  "malformed library provenance rejected atomically");
            record.remove("librarySourceId"); record["libraryOnly"] = "true"; records[0] = record; encoded["instances"] = records;
            check(!wb::loadTerrain(encoded, decoded, error) && decoded == before,
                  "nonboolean library-only field rejected atomically");
        }
        auto json = wb::saveTerrain(world.heights.instances);
        auto entries = json["instances"].toArray();
        auto invalid = entries[0].toObject();
        invalid["image"] = 999;
        entries[0] = invalid;
        json["instances"] = entries;
        auto preserved = world.heights.instances;
        check(!wb::loadTerrain(json, preserved, error) && preserved == world.heights.instances,
              "bad image reference rejected atomically");
        json = wb::saveTerrain(world.heights.instances);
        auto images = json["images"].toArray();
        auto broken = images[0].toObject();
        broken["pixels"] = "AAAA";
        images[0] = broken;
        json["images"] = images;
        check(!wb::loadTerrain(json, preserved, error), "truncated pixels rejected");
        // Export a complete 32-square result for the independent Python NBT decoder.
        world = wb::World::create(wb::WorldOptions{32, 42, -60, 10, 0, true});
        world.heights.instances = {a};
        const auto hit = world.raycast({.5f, 100, .5f}, {0, -1, 0});
        check(hit.valid && hit.y == 30, "raycast uses composed height");
        auto mesh = wb::buildChunkMesh(world, 0, 0, 1);
        check(!mesh->opaque.empty(), "composed instance mesh builds");
        world.heights.instances[0].rotationX = 15;
        world.heights.instances[0].rotationY = 25;
        world.heights.instances[0].y = 4;
        world.heights.instances[0].scaleY = 120;
        world.heights.set(world.column(0, 0), world.height(0, 0) + 7);
        auto result = wb::exportMinecraft(world, base + "/terrain");
        check(result.ok && result.chunks == 4, "instance export");
        QJsonArray chunks, ids;
        for (int i = 0; i < wb::BlockCount; ++i)
            ids.append(wb::info(i).minecraft);
        for (int cz = -1; cz <= 0; ++cz)
            for (int cx = -1; cx <= 0; ++cx) {
                QByteArray blocks;
                for (int y = -64; y < 320; ++y)
                    for (int z = cz * 16; z < cz * 16 + 16; ++z)
                        for (int x = cx * 16; x < cx * 16 + 16; ++x)
                            blocks.append(char(world.block(x, y, z)));
                const auto name = QString("expected-%1-%2.bin").arg(cx).arg(cz);
                QFile f(base + "/terrain/" + name);
                check(f.open(QIODevice::WriteOnly) && f.write(blocks) == blocks.size(),
                      "independent source blocks");
                chunks.append(QJsonObject{{"x", cx}, {"z", cz}, {"file", name}});
            }
        QFile manifest(base + "/terrain/expected.json");
        check(manifest.open(QIODevice::WriteOnly), "export manifest");
        manifest.write(QJsonDocument(QJsonObject{{"chunks", chunks},
                                                 {"ids", ids},
                                                 {"area", QJsonArray{-16, -16, 15, 15}},
                                                 {"spawn", QJsonArray{0, 0}},
                                                 {"bounds", QJsonArray{-16, -16, 15, 15}}})
                           .toJson());
        // Human-test samples, generated from an analytic ridge rather than proprietary terrain data.
        QImage ridge(256, 256, QImage::Format_Grayscale16), mask(256, 256, QImage::Format_Grayscale8);
        for (int z = 0; z < 256; ++z)
            for (int x = 0; x < 256; ++x) {
                double dx = (x - 127.5) / 75, dz = (z - 127.5) / 55;
                reinterpret_cast<quint16 *>(ridge.scanLine(z))[x] =
                    quint16(std::lround(65535 * std::exp(-(dx * dx + dz * dz))));
                mask.scanLine(z)[x] = uchar(x);
            }
        check(ridge.save(base + "/ridge-16.png") && mask.save(base + "/mask-gradient.png"),
              "human-test PNG samples");
        std::cout << "PASS " << checks << " terrain checks; fixture=" << base.toStdString() << "\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "FAIL terrain after " << checks << ": " << e.what() << "\n";
        return 1;
    }
}
