#include "core/Mesh.h"
#include "core/GpuPerlin.h"
#include "core/Perlin.h"
#include "core/MinecraftExport.h"
#include "core/NbtPayload.h"
#include "core/Project.h"
#include "core/SurfaceElevation.h"
#include "core/BlockPalette.h"
#include "core/SceneSurface.h"
#include "core/SkyImage.h"
#include "core/WorldCreation.h"
#include "MappingScanTests.h"
#include "third_party/tinyexr.h"
#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtEndian>
#include <QtZlib/zlib.h>
#include <iostream>
#include <stdexcept>
using namespace wb;
static int checks = 0;
static void check(bool v, const char *m) {
    ++checks;
    if (!v)
        throw std::runtime_error(m);
}
static PcgGraph surface() {
    PcgGraph g;
    g.id = "surface";
    g.surfaceMaterial = true;
    g.nodes = {
        {"constant", "constant", {{"value", 1}}},
        {"out", "output_surface", {{"block", "minecraft:stone"}, {"under", "minecraft:sand"}, {"depth", 3}}}};
    g.connections = {{"constant", "value", "out", "value"}};
    return g;
}
static void testMappingRows(const QTemporaryDir &dir) {
    QString error;
    auto world=World::create(WorldOptions{128,42,-60,24,0,true});
    auto graph=surface();
    const QJsonObject pending{{"block",""},{"color",0xff0000}};
    const QJsonObject stone{{"block","minecraft:stone"},{"color",0x0000ff}};
    const QJsonObject wood{{"block","minecraft:oak_planks"},{"color",0xff0000},{"autoMapped",true}};
    ColorMapping table{"test-map","样本表",{{"paletteGroup",6},{"blend",0},{"naturalOnly",true},
                        {"preserveManual",false},{"candidates",QJsonArray{}}}};
    graph.nodes.push_back({"tint","rgb_join",{{"a",1},{"b",0},{"t",0}}});
    graph.nodes.push_back({"map","color_blocks",mappingSnapshot(table.parameters,{{"uiX",34}},table.id)});
    graph.connections.push_back({"tint","value","map","value"});
    graph.connections.push_back({"map","value","out","t"});
    PcgVolume volume;
    volume.id="empty-check";volume.graphId=graph.id;volume.scope="scene";
    volume.min={-64,-63,-64};volume.max={64,319,64};
    world.creation.graphs={graph};world.creation.mappings={table};world.creation.volumes={volume};
    const Block top=world.block(0,24,0),under=world.block(0,22,0);
    auto &params=world.creation.mappings[0].parameters;
    auto rebuild=[&](const QJsonArray &rows){
        params["candidates"]=rows;
        resolveMappings(world.creation);
        check(world.rebuildCreation(error),"mapped and pending table rebuild");
    };
    auto unchanged=[&]{
        check(world.block(0,24,0)==top && world.block(0,22,0)==under && world.generated->paint.empty(),
              "empty palette leaves the surface, substrate and continuous colour unchanged");
        PcgPlan plan;
        check(compileGraph(world.creation.graphs.front(),plan,error),"empty palette compiles");
        const auto &out=plan.instructions.at(plan.output);
        check(out.t>=0 && plan.instructions.at(out.t).emptyMapping() && plan.evaluateValues({}).at(out.t)<0,
              "pending targets are not emitted by the preview instruction");
    };
    rebuild({});unchanged();
    rebuild({pending});unchanged();
    {
        auto copy=world;
        copy.generated.reset();
        copy.creation.volumes.front().excludeVegetation=true;
        copy.creation.graphs.front().nodes[1].parameters["biome"]=2;
        const auto original=copy.creation;
        const auto sampled=mapping_scan::generateColors(copy,error,{});
        check(sampled && !sampled->paint.empty() && sampled->scatterMarks.empty() && copy.creation==original,
              "sampling pending rows keeps the live mapping link and never excludes vegetation");
        int samples=0;
        for(const auto &[key,page]:sampled->paint) {
            check(page->layers.empty() && std::all_of(page->biomes.begin(),page->biomes.end(),[](auto b){return !b;}),
                  "collecting upstream colour cannot paint a placeholder layer, underfill or biome");
            samples+=int(std::count(page->baseColors.begin(),page->baseColors.end(),qRgb(255,0,0)));
        }
        check(samples==128*128,"sampling pending rows reads the whole connected colour plane");
    }
    params["landformAware"]=true;
    const QJsonObject manual{{"block","minecraft:bricks"},{"color",0xff0000}};
    rebuild({pending,manual,stone,wood});
    check(world.palette.at(world.block(-1,24,0)).name=="minecraft:oak_planks" && world.block(0,22,0)==Sand,
          "automatic artificial mapping bypasses legacy habitat and natural filter for this row only");
    const auto path=dir.filePath("pending-mapping.wbench");
    World reopened;
    check(saveProject(path,world,error) && loadProject(path,reopened,error) &&
          reopened.creation.mappings==world.creation.mappings && reopened.creation.graphs==world.creation.graphs &&
          reopened.rebuildCreation(error) && reopened.palette.at(reopened.block(0,24,0)).name=="minecraft:oak_planks",
          "pending, manual and automatic rows survive linked project round trip");
    reopened.creation.mappings.clear();
    check(reopened.rebuildCreation(error) && reopened.palette.at(reopened.block(0,24,0)).name=="minecraft:oak_planks",
          "portable graph snapshot keeps mapping flags without a project table");
    rebuild({pending,manual,stone});
    check(world.block(0,24,0)==Stone,"manual artificial row remains filtered");
    auto mixed=wood;
    mixed["mixture"]=QJsonArray{QJsonObject{{"block","minecraft:bricks"},{"weight",1}}};
    rebuild({pending,mixed,stone});
    check(world.palette.at(world.block(0,24,0)).name=="minecraft:bricks","automatic mixture retains its real block");
    rebuild({});unchanged();
    rebuild({pending});unchanged();
    check(saveProject(path,world,error) && loadProject(path,reopened,error) &&
          reopened.creation.mappings==world.creation.mappings && reopened.rebuildCreation(error) &&
          reopened.generated->paint.empty(),"reopen with no mapped rows does not replay old coloured tiles");
    auto automatic=stone;
    automatic["autoMapped"]=true;
    for(const auto &rows:{QJsonArray{automatic,stone},QJsonArray{stone,automatic},
                          QJsonArray{automatic,automatic},QJsonArray{pending,pending,stone}}) {
        rebuild(rows);
        check(world.block(0,24,0)==Stone && params["candidates"].toArray()==rows,
              "coincident automatic targets and pending swatches preserve their rows in either order");
    }
    table.parameters["candidates"]=QJsonArray{stone,automatic,stone};
    check(!table.validate(error),"automatic row cannot hide a duplicate manual row");
    error.clear();
    table.parameters["wpOrder"]=true;
    check(table.validate(error),"legacy ordered palettes still allow coincident manual swatches");
    table.parameters.remove("wpOrder");

    // Compare the full paint (including the linked layers beneath each cell)
    // before and after inserting unassigned rows in a transformed legacy table.
    volume.scope="polygon";volume.min={-43,0,-19};volume.max={49,60,21};
    volume.rotation.setY(31);volume.transition=4;volume.excludeVegetation=true;
    world.creation.volumes={volume};
    const QJsonObject rock{{"block","minecraft:stone"},{"color",0xff0000},{"mixtureSize",5},
        {"mixture",QJsonArray{QJsonObject{{"block","minecraft:stone"},{"weight",1}},
                               QJsonObject{{"block","minecraft:dirt"},{"weight",1}}}}};
    const QJsonObject lawn{{"block","minecraft:grass_block"},{"color",0xff0000}};
    for(bool ordered:{false,true}) {
        params={{"paletteGroup",6},{"blend",ordered?0.:.85},{"patchSize",4},{"metric",ordered?1:0},
                {"smoothRadius",1},{"seed",190},{"wpOrder",ordered}};
        rebuild({rock,lawn});
        const auto legacy=world.generated;
        int stoneCount=0,dirtCount=0,grassCount=0,redCount=0;
        for(const auto &[key,page]:legacy->paint) {
            redCount+=int(std::count(page->baseColors.begin(),page->baseColors.end(),qRgb(255,0,0)));
            for(const auto &layer:page->layers) {
                stoneCount+=layer.surface==Stone;
                dirtCount+=layer.surface==Dirt;
                grassCount+=layer.surface==Grass;
            }
        }
        check(redCount>100 && redCount<5000 && stoneCount && dirtCount && (ordered?!grassCount:grassCount>0),
              "rotated volume actually exercises mixed materials, tie ordering and the continuous colour");
        check(saveProject(path,world,error) && loadProject(path,reopened,error) &&
              reopened.creation.mappings==world.creation.mappings && reopened.creation.graphs==world.creation.graphs &&
              !reopened.creation.mappings.front().parameters.contains("preserveManual"),
              "legacy linked palettes round trip without introducing new defaults");
        const QJsonArray expanded{pending,rock,pending,lawn,pending};
        rebuild(expanded);
        check(params["candidates"].toArray()==expanded && world.generated->paint.size()==legacy->paint.size(),
              "pending swatches survive in their authored positions and keep the old footprint");
        for(const auto &[key,page]:legacy->paint) {
            const auto &current=world.generated->paint.at(key);
            check(current->heads==page->heads && current->layers==page->layers &&
                  current->biomes==page->biomes && current->baseColors==page->baseColors,
                  "pending rows cannot change top, substrate, mixture, biome or continuous colour");
        }
    }
    QJsonArray full;
    for(int i=0;i<MaxMappingCandidates;++i)
        full.append(QJsonObject{{"block","minecraft:stone"},{"color",i}});
    table.parameters["candidates"]=full;
    check(table.validate(error),"256 distinct colours can map to one block");
    full.append(pending);
    table.parameters["candidates"]=full;
    check(!table.validate(error),"pending rows count toward the 256-row limit");
    for(const auto &bad:QJsonArray{QJsonObject{{"block",""}},QJsonObject{{"color",1}},
            QJsonObject{{"block",""},{"color",0x1000000}},QJsonObject{{"block",""},{"color",1},{"autoMapped",true}},
            QJsonObject{{"block","minecraft:stone"},{"autoMapped",1}},
            QJsonObject{{"block",""},{"color",1},{"mixture",mixed["mixture"].toArray()}}}) {
        table.parameters["candidates"]=QJsonArray{bad};
        error.clear();
        check(!table.validate(error),"malformed or ambiguous mapping row rejected");
    }
    table.parameters["candidates"]=QJsonArray{stone};
    table.parameters["preserveManual"]="false";
    check(!table.validate(error),"manual preservation requires a real boolean");
    const auto red=qRgb(255,0,0),blue=qRgb(0,0,255);
    check(mappingColorDistance(red,red)==0 && mappingColorDistance(red,blue,1)==2 &&
          mappingColorDistance(red,blue,2)==MaterialTone::cost(BlockTone::from(red),BlockTone::from(blue)),
          "automatic mapping shares RGB ties and material distance with surface generation");
}
static StructureAsset tree() {
    StructureAsset a;
    a.id = "tree";
    a.category = "open";
    a.name = "Tree";
    a.width = 3;
    a.depth = 3;
    a.height = 5;
    a.pivot = {1, 0, 1};
    for (int y = 0; y < 4; ++y)
        a.blocks.push_back({1, y, 1, "minecraft:oak_log[axis=y]"});
    for (int z = 0; z < 3; ++z)
        for (int x = 0; x < 3; ++x)
            a.blocks.push_back({x, 4, z, "minecraft:oak_leaves[persistent=true]"});
    return a;
}
static QByteArray nbtString(QString s) {
    auto b = s.toUtf8();
    QByteArray out(2, 0);
    qToBigEndian<uint16_t>(uint16_t(b.size()), out.data());
    return out + b;
}
static void tag(QByteArray &b, int type, QString name) {
    b.append(char(type));
    b += nbtString(name);
}
static void integer(QByteArray &b, int n) {
    char data[4];
    qToBigEndian<int32_t>(n, data);
    b.append(data, 4);
}
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    try {
        QString error;
        QTemporaryDir dir;
        runMappingScanTests();
        testMappingRows(dir);
        {
            PcgGraph snow;
            snow.id = "wind";
            snow.nodes = {{"snow","snowline",{{"altitude",165},{"maxSlope",76},{"feather",12},
                                               {"warp",0},{"windDirection",0},{"windDrift",42}}}};
            PcgPlan plan;
            check(compileGraph(snow,plan,error),"wind snowline compiles");
            PcgSample sample;
            sample.height=140; sample.slope=45; sample.gradientX=1;
            check(plan.evaluate(sample)>.99,"windward snow extends down slopes");
            sample.gradientX=-1;
            check(plan.evaluate(sample)==0,"leeward side stays bare below snowline");
            snow.nodes.front().parameters.remove("windDrift");
            sample.gradientX=1;
            check(compileGraph(snow,plan,error)&&plan.evaluate(sample)==0,"legacy snowline remains height-based");
            {
                auto scene=World::create(WorldOptions{64,42,-60,24,0,true});
                TerrainInstance t;
                t.id="snow-test";t.name="Snow";t.x=t.z=-16;t.width=t.depth=32;t.feather=0;
                t.low=24;t.high=88;
                PcgGraph terrain;
                terrain.id=t.id;
                terrain.nodes={{"base","constant",{{"value",.25}}},{"pack","snow_world_v1",
                    {{"lineY",10},{"fallDepth",2.125},{"travel",0}}},{"h","output_height",{}},
                    {"depth","output_snow_depth",{}},{"cover","output_snow_cover",{}}};
                terrain.connections={{"base","value","pack","value"},{"pack","value","h","value"},
                    {"pack","depth","depth","value"},{"pack","cover","cover","value"}};
                std::atomic_bool stop{false};
                check(bakeTerrain(t,terrain.toJson(),error,stop,32),"snow fields for surface material");
                scene.heights.instances.push_back(t);
                scene.refreshTerrainCells();
                auto material=surface();
                material.nodes.front()={"constant","snow_depth",{}};
                material.nodes.back().parameters={{"block","minecraft:snow_block"},{"depth",1},{"threshold",.5}};
                PcgVolume volume;
                volume.id="snow-volume";volume.graphId=material.id;
                volume.min={-32,-63,-32};volume.max={32,100,32};volume.transition=0;
                scene.creation.graphs={material};scene.creation.volumes={volume};
                check(scene.rebuildCreation(error),"snow material builds");
                auto snowy=[](const World &w,int x){return w.palette[w.block(x,w.height(x,0),0)].name=="minecraft:snow_block";};
                check(snowy(scene,0)&&!snowy(scene,20),"snow depth paints only inside the sampled terrain");
                World reopened;
                const auto file=dir.filePath("snow.wbench");
                check(saveProject(file,scene,error) && loadProject(file,reopened,error) && snowy(reopened,0) &&
                      !snowy(reopened,20),"snow material survives project reload");
                check(exportMinecraft(reopened,dir.filePath("snow-export")).ok,"snow surface exports to Java");
            }
            {
                auto scene=World::create(WorldOptions{64,42,-60,24,0,true});
                TerrainInstance t;
                t.id="stream";t.name="Brook";t.x=t.z=-16;t.width=t.depth=33;t.feather=0;
                t.low=8;t.high=72;
                PcgGraph g;
                g.id=t.id;
                g.nodes={{"base","constant",{{"value",.5}}},{"stream","river",{{"width",12},{"depth",4},{"stage",.75}}},
                         {"bed","output_height",{}},{"bank","output_riverbank",{}}};
                g.connections={{"base","value","stream","value"},{"stream","value","bed","value"},
                               {"stream","field2","bank","value"}};
                std::atomic_bool stop{false};
                check(bakeTerrain(t,g.toJson(),error,stop,65),"bake dry bed");
                scene.heights.instances={t};
                scene.refreshTerrainCells();
                check(scene.rebuildCreation(error) && scene.block(0,37,0)!=Water,"bank alone never floods");
                g.nodes.push_back({"water","output_water_depth",{}});
                g.connections.push_back({"stream","field1","water","value"});
                check(!bakeTerrain(t,g.toJson(),error,stop,65),"reject mask as physical depth");
                g.connections.back().fromPort="field3";
                error.clear();
                g.nodes.push_back({"bank2","output_named_mask",{{"maskName","Shore"}}});
                g.connections.push_back({"stream","field2","bank2","value"});
                check(bakeTerrain(t,g.toJson(),error,stop,65) && t.namedMasks.contains("Shore") &&
                      t.namedMasks.contains("RiverDepth"),"river coexists with named masks");
                scene.heights.instances={t};
                scene.refreshTerrainCells();
                check(scene.rebuildCreation(error) && scene.height(0,0)==36 &&
                      scene.block(0,37,0)==Air && scene.block(0,39,0)==Air && scene.block(0,40,0)==Air &&
                      !scene.generated->channels && t.namedMasks.value("RiverDepth")->sample(.5,.5)>0,
                      "explicit depth is numeric only even inside a carved cross section");
                const auto file=dir.filePath("river.wbench");
                World reopened;
                check(saveProject(file,scene,error) && loadProject(file,reopened,error) &&
                      reopened.block(0,39,0)==Air && reopened.heights.instances.front().namedMasks.contains("RiverDepth") &&
                      reopened.creation.waterNodes.empty() && !reopened.generated->channels,
                      "terrain depth survives reload without generating water");
                check(exportMinecraft(reopened,dir.filePath("river-export")).ok,"terrain river exports to Java");
                auto low=scene;
                low.heights.instances.front().y=-40;
                low.seaLevel=8;
                low.refreshTerrainCells();
                check(low.rebuildCreation(error) && low.height(0,0)<low.seaLevel && low.seaExcluded(0,0) &&
                      low.block(0,0,0)==Air && low.block(0,8,0)==Air && !low.generated->channels,
                      "terrain below sea level does not flood a dry foundation");
                auto fill=t;
                fill.id="fill";fill.namedMasks.clear();fill.y=6;
                scene.heights.instances.push_back(fill);
                scene.refreshTerrainCells();
                check(scene.rebuildCreation(error) && scene.block(0,39,0)!=Water &&
                      !scene.channel(scene.column(0,0)),"higher terrain displaces water");
                scene.heights.instances.pop_back();
                scene.refreshTerrainCells();
                check(scene.rebuildCreation(error) && scene.block(0,39,0)==Air,"removing fill does not turn depth into water");
                scene.heights.instances.front().enabled=false;
                scene.refreshTerrainCells();
                check(scene.rebuildCreation(error) && scene.block(0,39,0)==Air,"disabled river is dry");
            }
            auto biome=surface();
            biome.nodes.back().parameters["block"]="minecraft:grass_block";
            biome.nodes.back().parameters["biome"]=2;
            auto w=World::create(WorldOptions{128,42,-60,24,0,true});
            PcgVolume v;
            v.id="tint";v.graphId=biome.id;v.min={-64,-63,-64};v.max={0,100,64};v.transition=0;
            w.creation.graphs={biome};w.creation.volumes={v};
            check(w.rebuildCreation(error)&&w.biomeAt(-1,0)==2&&w.biomeAt(0,0)==0&&
                  w.block(-1,24,0)==Grass,"biome in negative quart keeps actual grass block");
            const auto path=dir.filePath("tint.wbench");
            World loaded;
            check(saveProject(path,w,error)&&loadProject(path,loaded,error)&&loadProject(path,loaded,error)&&
                  loaded.biomeAt(-4,3)==2&&loaded.biomeAt(0,3)==0,"cached paint retains biome boundary");
        }
        {
            auto scene=World::create(WorldOptions{256,42,-60,24,0,true});
            auto g=surface();
            auto &options=g.nodes.back().parameters;
            options["alternatives"]=QJsonArray{QJsonObject{{"block","minecraft:dirt"},{"weight",1}},
                QJsonObject{{"block","minecraft:stone_bricks"},{"weight",1}}};
            g.nodes.push_back({"stroke","edit_mask",{}});
            g.nodes.push_back({"tint","color_ramp",{{"stops",QJsonArray{QJsonArray{0,0x405336},QJsonArray{1,0xddd9c9}}}}});
            g.nodes.push_back({"map","color_blocks",{{"seed",12},{"blend",.55},{"naturalOnly",true},{"patchSize",9}}});
            g.connections.push_back({"stroke","value","tint","value"});
            g.connections.push_back({"tint","value","map","value"});
            g.connections.push_back({"map","value","out","t"});
            PcgVolume v; v.id="scene"; v.graphId=g.id; v.scope="scene";
            v.min={-128,-63,-128};v.max={128,319,128};
            scene.creation.graphs={g};scene.creation.volumes={v};
            check(scene.rebuildCreation(error),"scene colour mapping");
            auto compare=[&](const World &other) {
                if(scene.generated->paint.size()!=other.generated->paint.size())return false;
                for(const auto &[id,t]:scene.generated->paint) {
                    auto found=other.generated->paint.find(id);
                    if(found==other.generated->paint.end() || t->baseColors.size()!=4096 ||
                        t->baseColors!=found->second->baseColors)return false;
                }
                for(int z=-128;z<128;++z)for(int x=-128;x<128;++x) {
                    int h=scene.heights[scene.column(x,z)];
                    const auto b=scene.block(x,h,z);
                    if((b!=Stone && b!=Dirt) || b!=other.block(x,h,z) || other.block(x,h-2,z)!=Sand)return false;
                }
                return true;
            };
            for(bool global:{false,true}) {
                if(global) {
                    auto &graph=scene.creation.graphs.front();
                    graph.nodes[2].type="scene_wetness";
                    graph.nodes[3].type="scene_quick";
                    graph.nodes[3].parameters={};
                    scene.heights.set(scene.column(0,0),24);
                    check(scene.rebuildCreation(error),"global scene wetness and quick material");
                }
                const auto old=scene.generated;
                const int target=global?40:33;
                scene.heights.set(scene.column(0,0),target);
                check(scene.heights[scene.column(0,0)]==target,"fixture changes the height");
                auto full=scene;
                check(scene.rebuildCreation(error,{},false,false,QRect(0,0,1,1)) && full.rebuildCreation(error) &&
                      compare(full),"cross-page edited colours, top and soil match a cold rebuild");
                check((scene.generated->evaluatedSurfaceColumns==65536)==global,
                      "only catchment and histogram invalidate the distant pages");
                check(old->paint.at(514)->baseColors!=scene.generated->paint.at(514)->baseColors,
                      global?"a change of local relief changes quick colour":"edit mask changes the ramp");
            }
            const auto file=dir.filePath("mapped.wbench");
            World reopened;
            check(saveProject(file,scene,error) && loadProject(file,reopened,error) && loadProject(file,reopened,error) &&
                  compare(reopened),"cached colour tiles and actual blocks survive reopen");
        }
        {
            auto world=World::create(WorldOptions{128,42,-60,24,0,true});
            auto graph=surface();
            graph.nodes.push_back({"tint","rgb_join",{{"a",1},{"b",0},{"t",0}}});
            graph.nodes.push_back({"map","color_blocks",{{"paletteGroup",6},{"blend",0},{"smoothRadius",1},
                {"candidates",QJsonArray{QJsonObject{{"block","minecraft:grass_block"},{"color",0xff0000}},
                                        QJsonObject{{"block","minecraft:stone"},{"color",0x0000ff}}}}}});
            graph.connections.push_back({"tint","value","map","value"});
            graph.connections.push_back({"map","value","out","t"});
            PcgVolume v;v.id="choice";v.graphId=graph.id;v.scope="scene";v.min={-64,-63,-64};v.max={64,319,64};
            world.creation.graphs={graph};world.creation.volumes={v};
            check(world.rebuildCreation(error) && world.block(-1,24,0)==Grass && world.block(0,24,0)==Grass &&
                world.block(0,22,0)==Sand,"custom top swatches span pages and preserve depth");
            auto &params=world.creation.graphs.front().nodes.back().parameters;
            auto beforeTable=params;
            {
                QJsonObject grass{{"block","minecraft:grass_block"},{"color",0xff0000}};
                QJsonObject redSoil{{"block","minecraft:stone"},{"color",0x0000ff},
                    {"mixture",QJsonArray{QJsonObject{{"block","minecraft:red_terracotta"},{"weight",3}},
                                          QJsonObject{{"block","minecraft:terracotta"},{"weight",1}}}}};
                const auto tone=materialTone(world,redSoil);
                check(tone.fallback && tone.spread>0 && tone.color==qRgb(148,69,52),
                      "mixture replaces the parent and uses the weighted top colour");
                params["candidates"]=QJsonArray{grass,redSoil};
                params["metric"]=2;
                check(world.rebuildCreation(error) && world.block(-1,24,0)!=Grass &&
                      world.block(0,24,0)!=Stone && world.block(0,22,0)==Sand,
                      "resource matching uses the actual warm mixture across pages");
                auto copy=world;
                const auto file=dir.filePath("resource-match.wbench");
                check(saveProject(file,copy,error) && loadProject(file,copy,error) &&
                      copy.creation.graphs.front().nodes.back().parameters==params &&
                      copy.rebuildCreation(error) && copy.block(-1,24,0)==world.block(-1,24,0),
                      "resource match keeps original manual colours through reopen");
                params["metric"]=0;
                check(world.rebuildCreation(error) && world.block(0,24,0)==Grass,
                      "switching back recovers the original manual match");
                params=beforeTable;
            }
            const auto initialCreation=world.creation;
            QJsonArray table;
            for(int i=0;i<70;++i)table.append(QJsonObject{{"block",i?"minecraft:grass_block":"minecraft:stone"},{"color",0xff0000}});
            params["candidates"]=table;params["wpOrder"]=true;params["metric"]=1;
            check(world.rebuildCreation(error) && world.block(0,24,0)==Stone,"ordered palette preserves all 70 rows and first tied sample");
            table.prepend(QJsonObject{{"block","minecraft:grass_block"},{"color",0xff0000}});
            params["candidates"]=table;
            check(world.rebuildCreation(error) && world.block(-1,24,0)==Grass,"palette row order controls RGB ties");
            params["wpStrength"]=1.1;
            check(!validateCreation(world.creation,error),"invalid smoothing rejected");
            error.clear();params=beforeTable;
            check(world.creation==initialCreation,"table diagnostics leave original graph intact");
            params["landformAware"]=true;
            QJsonObject sand{{"block","minecraft:sand"},{"color",0xff0000}};
            QJsonObject rock{{"block","minecraft:stone"},{"color",0x0000ff}};
            params["candidates"]=QJsonArray{sand,rock};
            check(world.rebuildCreation(error) && world.block(0,24,0)==Stone,
                  "legacy custom excludes inland sand");
            params["habitatRule"]=4;
            check(world.rebuildCreation(error) && world.block(0,24,0)==Sand,
                  "custom desert keeps inland sand");
            rock["color"]=0x222222;
            params["candidates"]=QJsonArray{rock,sand};
            check(world.rebuildCreation(error) && world.block(0,24,0)==Sand &&
                  world.block(-1,24,0)==Sand,"editing an unrelated stone keeps sand on both pages");
            for(int group:{1,2,3,4,5}) {
                QJsonObject preset{{"paletteGroup",group}};
                auto entries=paletteEntries(preset);
                params["paletteGroup"]=group;
                params.remove("habitatRule");
                check(world.rebuildCreation(error),"legacy habitat");
                const auto original=world.block(0,24,0);
                params["paletteGroup"]=6;
                params["candidates"]=entries;
                params["habitatRule"]=paletteRule(preset);
                check(world.rebuildCreation(error) && world.block(0,24,0)==original,
                      "copying a preset to custom preserves its habitat");
            }
            const QJsonObject wood{{"block","minecraft:oak_planks"},{"color",0xff0000}};
            params["candidates"]=QJsonArray{wood};
            check(!validateCreation(world.creation,error),"reject all filtered natural list");
            error.clear();
            params["naturalOnly"]=false;
            params["habitatRule"]=0;
            params["candidates"]=QJsonArray{rock,wood};
            check(world.rebuildCreation(error) && world.block(0,24,0)!=Stone,
                  "explicit artificial candidate competes when natural filter is off");
            params["naturalOnly"]=true;
            check(world.rebuildCreation(error) && world.block(0,24,0)==Stone,
                  "natural filter excludes artificial candidate");
            params["naturalOnly"]=false;
            for(int rule:{-1,2,4}) {
                params["habitatRule"]=rule;
                params["inheritedRule"]=rule>=0;
                check(world.rebuildCreation(error) && world.block(0,24,0)==Stone,
                      "legacy and copied preset rules exclude artificial candidates");
            }
            params.remove("inheritedRule");
            params["naturalOnly"]=true;
            params["legacyNatural"]=true;
            params["candidates"]=QJsonArray{QJsonObject{{"block","minecraft:calcite"},{"color",0xff0000}}};
            check(!validateCreation(world.creation,error),"empty inherited natural list is rejected");
            error.clear();
            params["legacyNatural"]=false;
            check(world.rebuildCreation(error),"expanded list allows calcite");
            params["candidates"]=QJsonArray{rock,QJsonObject{{"block","minecraft:grass_block"},{"color",0xff0000},{"weight",0}}};
            params["blend"]=.8;
            check(world.rebuildCreation(error) && world.block(0,24,0)==Stone,"disabled output weight stays disabled after copy");
            // Equal and near-equal swatches reveal selection bias without
            // depending on a particular resource pack or noise distribution.
            params["landformAware"]=false;
            params["patchSize"]=6;
            params["seed"]=71;
            QJsonObject nearRed{{"block","minecraft:stone"},{"color",0xfe0000},{"weight",2}};
            QJsonObject red{{"block","minecraft:grass_block"},{"color",0xff0000},{"weight",1}};
            QJsonObject blue{{"block","minecraft:dirt"},{"color",0x0000ff},{"weight",1000000}};
            params["candidates"]=QJsonArray{nearRed,red,blue};
            auto renderPalette=[&](double mix) {
                params["blend"]=mix;
                check(world.rebuildCreation(error),"near-colour test rebuild");
                std::vector<Block> result;
                for(int z=-64;z<64;++z)for(int x=-64;x<64;++x)result.push_back(world.block(x,24,z));
                return result;
            };
            // One explicit material, independent of nearest-colour competition.
            QJsonObject swatch=nearRed;
            swatch["mixture"]=QJsonArray{QJsonObject{{"block","minecraft:stone"},{"weight",2}},
                                            QJsonObject{{"block","minecraft:dirt"},{"weight",1}}};
            auto mixture=[&](int size) {
                if(size>=0)swatch["mixtureSize"]=size;
                params["candidates"]=QJsonArray{swatch};
                return renderPalette(0);
            };
            auto edges=[](const auto &blocks,int stride) {
                int changes=0;
                for(int i=stride;i<128*128;++i)if(stride==128 || i%128)
                    changes+=blocks[i]!=blocks[i-stride];
                return changes;
            };
            const auto dots=mixture(-1);
            check(mixture(0)==dots && mixture(1)==dots,"old member seed retained without clustering");
            const auto patches=mixture(12);
            check(patches==mixture(12) && patches!=dots,"stable member patches");
            const int n=int(std::count(patches.begin(),patches.end(),Dirt));
            check(n>2500 && n<9000 && edges(patches,1)*4<edges(dots,1) &&
                  edges(patches,128)*4<edges(dots,128),"coherent weighted mixtures on both world axes");
            params["seed"]=72;
            check(mixture(12)!=patches,"mixture field follows mapping seed");
            params["seed"]=71;
            for(double bad:{-1.,1.5,65537.}) {
                swatch["mixtureSize"]=bad;
                params["candidates"]=QJsonArray{swatch};
                check(!validateCreation(world.creation,error),"invalid member size rejected");
                error.clear();
            }
            params["candidates"]=QJsonArray{nearRed,red,blue};
            const auto pure=renderPalette(0);
            check(std::count(pure.begin(),pure.end(),Grass)==16384 && pure==renderPalette(.000001),
                  "low blend approaches nearest colour without a random jump");
            const auto weak=renderPalette(.01);
            const auto mixed=renderPalette(.65);
            auto countStone=[](const auto &v){return std::count(v.begin(),v.end(),Stone);};
            check(countStone(weak)<500 && countStone(mixed)>2000 && countStone(mixed)<15000 &&
                  std::count(mixed.begin(),mixed.end(),Dirt)==0,"mix increases local variation without remote outliers");
            params["candidates"]=QJsonArray{blue,red,nearRed};
            check(renderPalette(.65)==mixed && renderPalette(.65)==mixed,"palette order and repeats preserve patches");
            params["candidates"]=QJsonArray{QJsonObject{{"block","minecraft:dirt"},{"weight",0},{"color",0xff0000}},nearRed};
            const auto disabled=renderPalette(.65);
            check(countStone(disabled)==16384,"disabled first custom swatch cannot win");
            params["landformAware"]=true;
            params["candidates"]=QJsonArray{QJsonObject{{"block","minecraft:mossy_cobblestone"},{"color",0xff0000}},wood,rock};
            params["habitatRule"]=0;
            check(world.rebuildCreation(error) && world.block(0,24,0)==Stone,"legacy natural filter keeps mossy stone out");
            params["habitatRule"]=9;
            check(world.rebuildCreation(error) && world.palette.at(world.block(0,24,0)).name=="minecraft:mossy_cobblestone",
                  "explicit transition rule permits mossy stone, never wood");
            params.remove("habitatRule");
            params.remove("candidates");
            for(int group=7;group<=13;++group) {
                params["paletteGroup"]=group;
                check(world.rebuildCreation(error),"regional palette builds");
                const auto name=world.palette.at(world.block(0,24,0)).name;
                check(blockGroup(group).contains(name.section(':',-1)) && world.block(0,22,0)==Sand,
                      "regional palette honours the explicit substrate and candidate set");
            }
            params["paletteGroup"]=5;params["landformAware"]=true;
            check(world.rebuildCreation(error),"expanded natural palette without external resources");
            params["smoothRadius"]=1.2;
            check(!validateCreation(world.creation,error),"reject fractional sample radius");
            error.clear();
        }
        {
            // Two overlapping instances form a 1:12 meadow across a partition
            // boundary. A real cut in the same surface must still reject grass.
            auto w=World::create(WorldOptions{128,42,-60,24,0,true});
            auto split=std::make_shared<WorldPartitions>();
            split->bounds=QRect(-64,-64,128,128);
            split->regions={{"west",QRect(-64,-64,64,128)},{"east",QRect(0,-64,64,128)}};
            split->stride=8;
            for(int i=0;i<64;++i)split->owners.push_back(i%8<4?1:2);
            w.heights.partitions=split;
            auto mat=surface();
            mat.nodes.push_back({"color","rgb_join",{{"a",.35},{"b",.46},{"t",.21}}});
            mat.nodes.push_back({"map","color_blocks",{{"paletteGroup",6},{"landformAware",true},{"blend",0},
                {"smoothRadius",3},{"preserveSlope",24},
                {"candidates",QJsonArray{QJsonObject{{"block","minecraft:grass_block"},{"color",0x597536}},
                                        QJsonObject{{"block","minecraft:stone"},{"color",0x787878}}}}}});
            mat.connections.push_back({"color","value","map","value"});
            mat.connections.push_back({"map","value","out","t"});
            PcgVolume v;v.id="slopes";v.graphId=mat.id;v.scope="scene";
            v.min={-64,-63,-64};v.max={64,319,64};
            w.creation.graphs={mat};w.creation.volumes={v};
            for(int offset:{0,3,6,9}) {
                TerrainInstance slope;
                slope.id="ramp";slope.x=slope.z=-64;slope.width=slope.depth=128;
                slope.low=0;slope.high=96;slope.feather=0;
                auto image=std::make_shared<HeightmapData>();
                image->width=128;image->depth=2;
                for(int i=0;i<256;++i)image->values.push_back(uint16_t(qRound(
                    (24.+(i%128+offset)/12.+(i%128>=96?6:0))*65535/96.)));
                slope.image=image;
                auto second=slope;
                second.id="upper";second.y=3;second.opacity=25;
                w.heights.instances={slope,second};
                check(w.rebuildCreation(error),"composed slope builds");
                int steps=0;
                bool matched=true;
                for(int x=-64;x<64;++x) {
                    const int k=w.column(x,0),h=w.heights[k];
                    if(x>-64 && h!=w.heights[k-1])++steps;
                    matched &= h==surfaceElevation(w.heights,k).block &&
                        w.block(x,h,0)==(x==31 || x==32 ? Stone : Grass) && w.block(x,h-2,0)==Sand;
                }
                check(matched && steps>8,"sub-block offsets preserve grass across terraces and rock on cliffs");
            }
            // Drive the colour itself from slope. A rounded step would
            // select stone even when palette filtering sees a gentle ramp.
            auto &mapped = w.creation.graphs.front();
            for(auto &n:mapped.nodes) {
                if(n.id=="color") {
                    n.type="color_ramp";
                    n.parameters={{"stops",QJsonArray{QJsonArray{0,0x597536},QJsonArray{.4,0x597536},
                                                       QJsonArray{.6,0x787878},QJsonArray{1,0x787878}}}};
                }
                if(n.id=="map") {
                    n.parameters["landformAware"]=false;
                    n.parameters["smoothRadius"]=0;
                }
            }
            mapped.nodes.push_back({"angle","slope",{}});
            mapped.nodes.push_back({"unit","remap",{{"inMin",0},{"inMax",32},{"outMin",0},{"outMax",1}}});
            mapped.connections.push_back({"angle","value","unit","value"});
            mapped.connections.push_back({"unit","value","color","value"});
            check(w.rebuildCreation(error),"slope-driven palette without habitat costs builds");
            bool aligned=true;
            for(int x=-64;x<64;++x)
                aligned &= w.block(x,w.height(x,0),0)==(x==31 || x==32 ? Stone : Grass);
            check(aligned,"slope-driven target colour follows continuous relief across partitions");
            w.heights.set(w.column(0,0),52);
            check(w.rebuildCreation(error,{},false,false,QRect(0,0,1,1)) &&
                  w.block(-1,w.height(-1,0),0)==Stone && w.block(1,w.height(1,0),0)==Stone,
                  "a real sculpted cut updates the slopes on both sides of the page boundary");
        }
        auto graph = surface();
        {
            CreationState original;
            original.assets = {tree()};
            PcgGraph scatter;
            scatter.id = "forest";
            scatter.nodes = {{"trees", "output_scatter", {{"assetId", "tree"}}}};
            original.graphs = {scatter};
            PcgVolume v;
            v.id = "bounds";
            v.graphId = scatter.id;
            auto oldAsset = original.assets.front().toJson();
            QJsonObject embedded{{"type", "pcg-volume"},           {"version", 1},
                                 {"id", "forest-preset"},          {"name", "forest preset"},
                                 {"graph", scatter.toJson()},      {"volume", v.toJson()},
                                 {"assets", QJsonArray{oldAsset}}, {"caveMarkers", QJsonArray{}}};
            auto legacy = saveCreation(original);
            legacy["pcgAssets"] = QJsonArray{embedded};
            CreationState indexed;
            check(loadCreation(legacy, indexed, error) && indexed.assets.size() == 1 &&
                      indexed.graphs.size() == 1,
                  "legacy embedded range links existing graph and asset");
            oldAsset["pivot"] = QJsonArray{0, 0, 0};
            embedded["assets"] = QJsonArray{oldAsset};
            legacy["pcgAssets"] = QJsonArray{embedded};
            check(loadCreation(legacy, indexed, error) && indexed.assets.size() == 2 &&
                      indexed.graphs.size() == 2,
                  "legacy preset with edited pivot preserves its distinct dependency");
            const auto linked = indexed.pcgAssets.front().volume.graphId;
            QString id;
            check(indexGraph(indexed, embedded, id, error) && id == linked && indexed.graphs.size() == 2 &&
                      indexed.assets.size() == 2,
                  "reimport reuses migrated variant");
            auto saved = saveCreation(indexed);
            check(!saved["pcgAssets"].toArray().first().toObject().contains("assets") &&
                      loadCreation(saved, original, error) && original == indexed,
                  "project round trip contains each dependency once");
        }
        {
            const PerlinStrip strip{-531,-12,513,137,1,1,1.f/46.f,2,.5f,193,4};
            std::vector<float> field(strip.width*strip.rows);
            const bool gpu=computePerlin(strip,field.data());
            std::cout << "Perlin compute " << (gpu ? "D3D11" : "CPU fallback") << std::endl;
            if (gpu) {
                double worst=0;
                for (int z=0; z<strip.rows; ++z)
                    for (int x=0; x<strip.width; ++x) {
                        double ref=0,total=0,weight=1;
                        for (unsigned i=0;i<strip.octaves;++i) {
                            ref+=weight*perlin2D((x+strip.x)/46.*(1<<i),(z+strip.z)/46.*(1<<i),strip.seed+i*7919);
                            total+=weight;
                            weight*=.5;
                        }
                        const float sample=field[z*strip.width+x];
                        check(std::isfinite(sample),"GPU noise is finite");
                        worst=std::max(worst,std::abs(ref/total-sample));
                    }
                std::cout << "maximum noise delta " << worst << std::endl;
                check(worst<.0001,"GPU noise near CPU reference across negative coordinates");
            }
            check(!computePerlin(strip,nullptr),"missing compute destination falls back");
        }
        check(graph.validate(error), "graph validation");
        check(graph.evaluate(0, 0, 24, 0, 1) == 1, "output evaluation");
        auto cycle = graph;
        cycle.nodes.push_back({"sum", "add", {}});
        cycle.connections.push_back({"sum", "value", "sum", "a"});
        check(!cycle.validate(error), "cycle rejection");
        auto badPort = graph;
        badPort.connections.front().toPort = "missing";
        check(!badPort.validate(error), "typed port rejection");
        auto noise = graph;
        noise.nodes[0].type = "noise";
        noise.nodes[0].parameters = {{"scale", 16}, {"octaves", 4}};
        double n = noise.evaluate(-13, 27, 12, 0, 451);
        check(n == noise.evaluate(-13, 27, 12, 0, 451), "deterministic negative-coordinate noise");
        check(n != noise.evaluate(-13, 27, 12, 0, 452), "seed changes noise");
        WorldOptions options;
        options.width = 64;
        options.depth = 64;
        options.flat = true;
        options.baseHeight = 24;
        options.seaLevel = 4;
        World world = World::create(options);
        {
            auto placed = World::create(options);
            auto asset = tree();
            asset.groundBlend = 2;
            asset.category = "plant";
            placed.creation.assets = {asset};
            AssetPreset instance;
            instance.id = "root-test";
            instance.assetId = asset.id;
            instance.position = {0, 25, 0};
            placed.creation.presets = {instance};
            check(placed.rebuildCreation(error), "tree ground blend fixture");
            check(placed.block(1, 28, 0) == Air && placed.block(1, 27, 0) == Air,
                  "canopy must not create floating stone foundation");
            auto raised = placed;
            raised.creation.presets.front().position.setY(27);
            check(raised.rebuildCreation(error) && raised.block(0, 26, 0) == Air,
                  "legacy two-block foundation leaves a hovering plant root untouched");
            raised.creation.assets.front().category = "building";
            check(raised.rebuildCreation(error) && raised.block(0, 26, 0) == Stone &&
                      raised.block(0, 25, 0) == Stone, "requested building foundation reaches ground");
            raised.creation.presets.front().position.setY(40);
            check(raised.rebuildCreation(error) && raised.block(0, 39, 0) == Air &&
                      raised.block(0, 38, 0) == Air, "floating building has no hanging foundation");
            const auto ground = placed.raycast({.5f, 55, .5f}, {0, -1, 0}, 100, true);
            check(ground.valid && ground.y == 24 && placed.raycast({.5f, 55, .5f}, {0, -1, 0}).y == 29,
                  "terrain pick passes through the canopy and trunk");
            for (int tool = 0; tool < 6; ++tool) {
                auto working = placed;
                Stroke stroke(working);
                stroke.stamp(ground, tool, 4, 4, Planks, false);
                for (const auto &[key, block] : placed.generated->cells) {
                    int x, y, z;
                    placed.decode(key, x, y, z);
                    check(working.block(x, y, z) == block && !working.explicitOverride(key),
                          "brush preserves placed asset cells");
                }
            }
            auto original = placed.generated->cells;
            auto meshes = buildCreationMeshes(placed, 1);
            check(meshes.size() == 1 && !meshes[0].mesh->opaque.empty(), "asset has independent mesh");
            bool simplified = false;
            for (auto &lod : meshes[0].lods)
                simplified |=
                    !lod->opaqueIndices.empty() && lod->opaqueIndices.size() < meshes[0].mesh->opaque.size();
            check(simplified, "distant asset simplifies triangle count");
            check(original == placed.generated->cells, "LOD keeps authoritative generated blocks");
            placed.setBlock(0, 26, 0, Air);
            auto edited = buildCreationMeshes(placed, 2);
            check(edited[0].mesh->opaque.size() != meshes[0].mesh->opaque.size(),
                  "manual carve honored by independent asset mesh");
        }
        {
            WorldOptions wide = options;
            wide.width = wide.depth = 256;
            auto placed = World::create(wide);
            auto asset = tree();
            asset.width = 161;
            asset.depth = asset.height = 1;
            asset.pivot = {80,0,0};
            asset.blocks.clear();
            for (int x = 0; x < 161; ++x)
                asset.blocks.push_back({x,0,0,"minecraft:stone"});
            AssetPreset instance;
            instance.id = "long-wall";
            instance.assetId = asset.id;
            instance.position = {0,42,0};
            placed.creation.assets = {asset};
            placed.creation.presets = {instance};
            check(placed.rebuildCreation(error), "long wall fixture");
            MeshScene cached;
            cached.worldArea = QRect(placed.originX, placed.originZ, placed.width, placed.depth);
            cached.assets = placed.assets;
            cached.objects = buildCreationMeshes(placed, 1);
            check(cached.objects.size() == 6, "independent 32-column LOD sections");
            size_t vertices = 0;
            for (const auto &o : cached.objects) {
                vertices += o.mesh->opaque.size();
                check(o.ownerId == instance.id && !o.lods.empty(), "same owner and distant geometry");
            }
            check(vertices == (161*4+2)*6, "section seams cull internal faces");
            auto reused = buildCreationMeshes(placed, 2, nullptr, &cached);
            check(reused.size() == cached.objects.size(), "reuse every section");
            for (size_t i = 0; i < reused.size(); ++i)
                check(reused[i].mesh == cached.objects[i].mesh, "reuse corresponding tile");
        }
        world.creation.graphs.push_back(graph);
        world.creation.volumes.push_back(
            {"volume", "Paint", graph.id, {-16, 0, -16}, {16, 64, 16}, 0, 7, true, true});
        check(world.rebuildCreation(error), "PCG generate");
        check(world.block(0, 24, 0) == Stone && world.block(0, 23, 0) == Sand,
              "PCG writes real surface and subsurface blocks");
        check(world.block(22, 24, 22) == Grass, "volume bounds leave exterior intact");
        {
            auto painted = world;
            auto hit = painted.raycast({.5f, 40, .5f}, {0, -1, 0}, 100, true);
            check(hit.y == 24 && hit.block == Grass, "brush target sees terrain under PCG surface");
            Stroke stroke(painted);
            stroke.stamp(hit, 4, 2, 4, Planks, false);
            check(painted.block(0, 24, 0) == Stone && painted.terrainBlock(0, 24, 0, 24) == Planks,
                  "paint remains underneath procedural output");
            painted.creation.volumes.front().enabled = false;
            check(painted.rebuildCreation(error) && painted.block(0, 24, 0) == Planks,
                  "hiding PCG reveals terrain paint");
            wb::World savedPaint;
            check(saveProject(dir.filePath("layer-paint.wbench"), painted, error) &&
                      loadProject(dir.filePath("layer-paint.wbench"), savedPaint, error) &&
                      savedPaint.terrainOverrideKeys == painted.terrainOverrideKeys,
                  "paint ownership survives save/load");
            savedPaint.creation.volumes.front().enabled = true;
            check(savedPaint.rebuildCreation(error) && savedPaint.block(0, 24, 0) == Stone,
                  "restored PCG covers saved paint");
            auto cmd = stroke.finish("paint");
            painted.apply(cmd, false);
            check(painted.block(0, 24, 0) == Grass, "terrain paint undoes");
            painted.apply(cmd, true);
            check(painted.terrainOverrideKeys.contains(painted.key(0, 24, 0)),
                  "redo restores layer ownership");
        }
        world.setBlock(0, 24, 0, Planks);
        check(world.rebuildCreation(error) && world.block(0, 24, 0) == Planks,
              "manual edits remain above procedural material");
        world.creation.volumes[0].enabled = false;
        check(world.rebuildCreation(error) && world.block(1, 24, 1) == Grass &&
                  world.block(0, 24, 0) == Planks,
              "hidden PCG restores base and preserves manual edit");
        world.creation.volumes[0].enabled = true;
        world.creation.assets.push_back(tree());
        PcgGraph scatter;
        scatter.id = "scatter";
        scatter.nodes = {{"out", "output_scatter", {{"assetId", "tree"}, {"spacing", 8}, {"density", 1}}}};
        world.creation.graphs.push_back(scatter);
        auto volume = world.creation.volumes[0];
        volume.id = "forest";
        volume.graphId = "scatter";
        world.creation.volumes.push_back(volume);
        check(world.rebuildCreation(error) && !world.generated->scatterPoints.empty(),
              "scatter produces structures");
        {
            auto forest = world;
            auto &range = forest.creation.volumes.back();
            range.min = {-48, -63, -48};
            range.max = {48, 319, 48};
            range.transition = 0;
            check(forest.rebuildCreation(error), "dense forest fixture");
            const auto meshes = buildCreationMeshes(forest, 1, nullptr, nullptr, {}, 1024 * 1024);
            check(meshes.size() == forest.generated->scatterPoints.size() && meshes.size() > 40,
                  "dense forest fits narrow budget with every placement");
            std::set<const ChunkMesh *> unique;
            for (const auto &obj : meshes) {
                auto center = obj.mesh->center + obj.meshOffset;
                check(obj.instanced && (center - obj.placement.position).length() < 5,
                      "shared tree remains at its own coordinates");
                unique.insert(obj.mesh.get());
            }
            check(unique.size() < meshes.size(), "repeated trees share vertex data");
            bool refused = false;
            try { buildCreationMeshes(forest, 2, nullptr, nullptr, {}, 1); }
            catch (const std::runtime_error &) { refused = true; }
            check(refused, "insufficient scene allowance still protects the process");
        }
        auto points = world.generated->scatterPoints;
        auto cells = world.generated->cells;
        check(world.rebuildCreation(error) && world.generated->scatterPoints == points &&
                  world.generated->cells == cells,
              "scatter identical across rebuilds");
        for (size_t i = 0; i < points.size(); ++i) {
            check(points[i].y() == 25, "roots lie on surface");
            for (size_t j = i + 1; j < points.size(); ++j)
                check((points[i] - points[j]).length() >= 4, "scatter spacing");
        }
        { // Moving onto (or uncovering) a candidate must re-run scatter collision resolution.
            auto occupied = world;
            AssetPreset manual;
            manual.id = "probe";
            manual.assetId = "tree";
            manual.position = {0, 110, 0};
            occupied.creation.presets.push_back(manual);
            check(occupied.rebuildCreation(error), "prepare reserved placement probe");
            auto onto = manual;
            onto.position = points.front();
            check(!canReuseScatter(occupied, manual, onto),
                  "occupied scatter footprint invalidates the prefix");
            occupied.creation.presets.back() = onto;
            check(occupied.rebuildCreation(error) && !canReuseScatter(occupied, onto, manual),
                  "uncovering a rejected scatter candidate invalidates the prefix");
            auto beside = manual;
            beside.position = points.front() - QVector3D(4, 0, 0);
            occupied.creation.presets.back() = beside;
            check(occupied.rebuildCreation(error), "scaling reservation fixture");
            auto expanded = beside; expanded.scale = {8, 1, 8};
            check(!canReuseScatter(occupied, beside, expanded),
                  "scaling into scatter requires collision reevaluation");
            occupied.creation.presets.back() = expanded;
            check(occupied.rebuildCreation(error) && !canReuseScatter(occupied, expanded, beside),
                  "shrinking reserved footprint restores rejected scatter candidates");
        }
        auto first = points.front();
        check(world.palette[world.block(int(first.x()), 25, int(first.z()))].name == "minecraft:oak_log",
              "generated structure visible to block reader");
        world.creation.graphs.back().nodes[0].parameters["embed"] = 2;
        check(world.rebuildCreation(error) && !world.generated->scatterPoints.empty() &&
                  world.generated->scatterPoints.front().y() == 23,
              "embed roots through procedural soil");
        world.creation.graphs.back().nodes[0].parameters["embed"] = 0;
        auto building = tree();
        building.id = "building";
        building.width = building.depth = 32;
        building.height = 40;
        building.pivot = {16, 0, 16};
        building.groundBlend = 0;
        world.creation.assets.push_back(building);
        AssetPreset buildingInstance;
        buildingInstance.id = "reserved-building";
        buildingInstance.assetId = building.id;
        buildingInstance.position = {0, 24, 0};
        world.creation.presets.push_back(buildingInstance);
        check(world.rebuildCreation(error) && world.generated->scatterPoints.empty(),
              "buildings reserve full bounds before scattering");
        world.creation.presets.clear();
        world.creation.assets.pop_back();
        check(world.rebuildCreation(error), "restore forest after collision test");
        auto mesh = buildChunkMesh(world, floorDiv(int(first.x()), 16), floorDiv(int(first.z()), 16), 1);
        check(mesh->upper.y() > 29 && mesh->opaque.size() > 0,
              "generated structures have actual mesh geometry");

        check(dir.isValid(), "temp directory");
        check(saveProject(dir.filePath("generated.wbench"), world, error), "save generated project");
        World loaded;
        check(loadProject(dir.filePath("generated.wbench"), loaded, error) &&
                  loaded.creation == world.creation,
              "creation round trip");
        check(loaded.generated->cells == world.generated->cells, "reopen reproduces generated result");
        auto invalid = saveCreation(world.creation);
        auto volumes = invalid["volumes"].toArray();
        auto v = volumes[0].toObject();
        v["graphId"] = "missing";
        volumes[0] = v;
        invalid["volumes"] = volumes;
        CreationState rejected;
        check(!loadCreation(invalid, rejected, error), "dangling graph rejected");
        auto legacyWorld = World::create(options);
        auto legacyData = saveCreation(legacyWorld.creation);
        legacyData["roadStyles"] = QJsonArray{QJsonObject{{"id", "style"}}};
        legacyData["roadNodes"] = QJsonArray{QJsonObject{{"id", "a"}}, QJsonObject{{"id", "b"}}};
        legacyData["roadEdges"] = QJsonArray{QJsonObject{{"id", "ab"}, {"from", "a"}, {"to", "b"}}};
        check(loadCreation(legacyData, legacyWorld.creation, error) && legacyWorld.rebuildCreation(error),
              "removed network data is inert");
        check(legacyWorld.block(0, 24, 0) == Grass && saveCreation(legacyWorld.creation) == legacyData,
              "legacy metadata survives without generating blocks");
        StructureAsset cave;
        cave.id = "cave";
        cave.name = "cave";
        cave.width = cave.height = cave.depth = 5;
        cave.pivot = {0, 0, 0};
        cave.placement = "cave";
        for (int y = 0; y < 5; ++y)
            for (int z = 0; z < 5; ++z)
                for (int x = 0; x < 5; ++x)
                    if ((x == 0 || x == 4 || y == 0 || y == 4 || z == 0 || z == 4) &&
                        !(x == 0 && y == 2 && z == 2))
                        cave.blocks.push_back({x, y, z, "minecraft:stone"});
        CaveMarker seed;
        seed.id = "seed";
        seed.assetId = "cave";
        seed.kind = "interior";
        seed.position = seed.end = {2, 2, 2};
        auto leak = analyzeAssetCave(cave, {seed});
        check(!leak.valid && leak.labels[(2 * 5 + 2) * 5 + 2] == 3,
              "X boundary leak detected and seed cannot override flood");
        CaveMarker portal;
        portal.id = "portal";
        portal.assetId = "cave";
        portal.position = portal.end = {0, 2, 2};
        auto closed = analyzeAssetCave(cave, {seed, portal});
        check(closed.valid && closed.labels[(2 * 5 + 2) * 5] == 2, "virtual portal seals analysis only");
        auto sealed = cave;
        sealed.blocks.push_back({0, 2, 2, "minecraft:stone"});
        auto unconfirmed = analyzeAssetCave(sealed, {});
        check(!unconfirmed.valid && unconfirmed.unconfirmedChambers == 1,
              "isolated chamber requires explicit seed confirmation");
        check(analyzeAssetCave(sealed, {seed}).valid, "seed confirms isolated chamber");
        auto caveWorld = World::create(options);
        caveWorld.creation.assets = {cave};
        caveWorld.creation.caveMarkers = {seed, portal};
        AssetPreset cp;
        cp.id = "placed-cave";
        cp.assetId = "cave";
        cp.position = {0, 8, 0};
        caveWorld.creation.presets.push_back(cp);
        caveWorld.setBlock(2, 10, 2, Planks);
        check(caveWorld.rebuildCreation(error), "underground cave place");
        auto movedCave = caveWorld;
        movedCave.creation.presets.front().position.setX(8);
        check(movedCave.rebuildCreation(error) && movedCave.block(2, 10, 2) == Planks &&
                  caveWorld.blockAtHeight(2, 10, 2, 24) == Air,
              "confirmed chamber masks explicit edit until cave moves away");
        check(caveWorld.block(2, 10, 2) == Air && caveWorld.block(0, 10, 2) == Air,
              "internal and entrance air carved");
        check(caveWorld.block(-1, 10, 2) == Stone, "external terrain preserved");
        {
            auto working = caveWorld;
            auto hit = working.raycast({2.5f, 40, 2.5f}, {0, -1, 0}, 100, true);
            Stroke stroke(working);
            stroke.stamp(hit, 2, 16, 4, Stone, false);
            for (const auto &[key, block] : working.generated->cells) {
                int x, y, z;
                working.decode(key, x, y, z);
                check(working.block(x, y, z) == block, "subsurface cave shell and carved air are protected");
            }
        }
        {
            auto rotated = World::create(options);
            rotated.creation.graphs = {graph};
            PcgVolume bar;
            bar.id = "bar";
            bar.graphId = graph.id;
            bar.min = {-12, 20, -2};
            bar.max = {12, 30, 2};
            bar.transition = 0;
            rotated.creation.volumes = {bar};
            check(rotated.rebuildCreation(error) && rotated.block(8, 24, 0) == Stone &&
                      rotated.block(0, 24, 8) == Grass,
                  "unrotated rectangular material footprint");
            rotated.creation.volumes.front().rotation.setY(90);
            check(rotated.rebuildCreation(error) && rotated.block(8, 24, 0) == Grass &&
                      rotated.block(0, 24, 8) == Stone,
                  "rotated footprint evaluates in local space");
            PcgVolume saved;
            check(PcgVolume::fromJson(rotated.creation.volumes.front().toJson(), saved, error) &&
                      saved.rotation.y() == 90,
                  "volume orientation round trip");
            auto shell = buildCreationMeshes(caveWorld, 1);
            check(shell.size() == 1 && !shell.front().lods.empty() &&
                      shell.front().lods.front()->opaqueIndices.size() < shell.front().mesh->opaque.size(),
                  "closed structure shell generates an asset-specific simplified mesh");
        }
        // Minimal real Minecraft NBT asset (one block, palette, size, no JSON shortcut).
        QByteArray nbt;
        tag(nbt, 10, "");
        tag(nbt, 9, "size");
        nbt.append(char(3));
        integer(nbt, 3);
        integer(nbt, 1);
        integer(nbt, 1);
        integer(nbt, 1);
        tag(nbt, 9, "palette");
        nbt.append(char(10));
        integer(nbt, 1);
        tag(nbt, 8, "Name");
        nbt += nbtString("minecraft:stone");
        nbt.append(char(0));
        tag(nbt, 9, "blocks");
        nbt.append(char(10));
        integer(nbt, 1);
        tag(nbt, 3, "state");
        integer(nbt, 0);
        tag(nbt, 9, "pos");
        nbt.append(char(3));
        integer(nbt, 3);
        integer(nbt, 0);
        integer(nbt, 0);
        integer(nbt, 0);
        nbt.append(char(0));
        nbt.append(char(0));
        QFile f(dir.filePath("one.nbt"));
        check(f.open(QIODevice::WriteOnly) && f.write(nbt) == nbt.size(), "write NBT fixture");
        f.close();
        StructureAsset imported;
        check(importStructure(f.fileName(), imported, error) && imported.blocks.size() == 1 &&
                  imported.blocks[0].state == "minecraft:stone",
              "real NBT import");
        QFile hdr(dir.filePath("sky.hdr"));
        check(hdr.open(QIODevice::WriteOnly), "HDR fixture open");
        hdr.write("#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 2\n");
        hdr.write(QByteArray::fromHex("8040208280402082"));
        hdr.close();
        auto sky = loadSkyImage(hdr.fileName(), error);
        check(!sky.isNull() && sky.format() == QImage::Format_RGBA32FPx4 &&
                  reinterpret_cast<const float *>(sky.constBits())[0] > 1.9f,
              "HDR preserves scene-linear values above one");
        auto heldHdr = sky;
        const auto *hdrData = sky.constBits();
        float floats[8] = {4, 2, 1, 1, 8, 4, 2, 1};
        const char *exrError = nullptr;
        auto exrPath = dir.filePath("sky.exr").toLocal8Bit();
        check(SaveEXR(floats, 2, 1, 4, 0, exrPath.constData(), &exrError) == 0, "EXR fixture saved");
        sky = loadSkyImage(QString::fromLocal8Bit(exrPath), error);
        check(!sky.isNull() && reinterpret_cast<const float *>(sky.constBits())[0] > 3.9f,
              "EXR preserves HDR range");
        check(heldHdr.constBits() == hdrData && reinterpret_cast<const float *>(heldHdr.constBits())[0] > 1.9f,
              "shared sky allocation survives replacement");
        auto changedSky = sky;
        reinterpret_cast<float *>(changedSky.bits())[0] = 0;
        check(changedSky.constBits() != sky.constBits() && reinterpret_cast<const float *>(sky.constBits())[0] > 3.9f,
              "modifying a copy detaches the decoder allocation");
        QFile exrFixture(QString::fromLocal8Bit(exrPath));
        check(exrFixture.open(QIODevice::ReadOnly), "read EXR header fixture");
        auto oversizedExr = exrFixture.readAll();
        exrFixture.close();
        const auto validExr = oversizedExr;
        const QByteArray windowTag("dataWindow\0box2i\0", 17);
        const auto windowOffset = oversizedExr.indexOf(windowTag);
        check(windowOffset >= 0, "find EXR data window");
        // Width 2^32 must be rejected before the decoder or signed int arithmetic.
        const auto windowData = windowOffset + windowTag.size() + 4;
        oversizedExr.replace(windowData, 4, QByteArray::fromHex("00000080"));
        oversizedExr.replace(windowData + 8, 4, QByteArray::fromHex("ffffff7f"));
        QFile malformedExr(dir.filePath("oversized.exr"));
        check(malformedExr.open(QIODevice::WriteOnly) &&
                  malformedExr.write(oversizedExr) == oversizedExr.size(), "write oversized EXR");
        malformedExr.close();
        check(loadSkyImage(malformedExr.fileName(), error).isNull() && !error.isEmpty(),
              "overflowing EXR data window rejected safely");
        for (bool missingChannel : {false, true}) {
            auto broken = validExr;
            if (missingChannel) {
                const QByteArray redChannel("R\0\x02\0\0\0", 6);
                const auto channelAt = broken.indexOf(redChannel);
                check(channelAt >= 0, "find EXR red channel");
                broken[channelAt] = 'X';
            } else {
                broken.chop(4);
            }
            check(malformedExr.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
                      malformedExr.write(broken) == broken.size(), "write damaged EXR");
            malformedExr.close();
            check(loadSkyImage(malformedExr.fileName(), error).isNull() && !error.isEmpty(),
                  "damaged EXR fails safely after decoder allocation");
        }

        // Scalar subgraphs and per-instance exposed parameters use the same plan.
        PcgGraph field;
        field.id = "field";
        field.nodes = {{"in", "input", {}},
                       {"factor", "parameter", {{"name", "gain"}, {"default", 2}}},
                       {"mul", "multiply", {}}};
        field.connections = {{"in", "value", "mul", "a"}, {"factor", "value", "mul", "b"}};
        PcgGraph parent;
        parent.id = "parent";
        parent.nodes = {{"v", "constant", {{"value", .2}}}, {"sub", "subgraph", {{"graph", field.toJson()}}}};
        parent.connections = {{"v", "value", "sub", "value"}};
        PcgPlan plan;
        check(compileGraph(parent, plan, error), "compile portable subgraph");
        PcgSample sample;
        QJsonObject overrideParameters{{"gain", 3}};
        sample.parameters = &overrideParameters;
        check(std::abs(plan.evaluate(sample) - .6) < 1e-9, "subgraph input and instance override");
        auto cancelled = world.generated;
        int callbacks = 0;
        check(!world.rebuildCreation(error, [&](int, const QString &) { return ++callbacks < 3; }) &&
                  world.generated == cancelled,
              "cancelled generation never publishes partial cells");
        auto copy = tree();
        auto shared = copy;
        check(copy.blocks.identity() == shared.blocks.identity(), "asset snapshots share block payload");
        copy.blocks.push_back({0, 0, 0, "minecraft:stone"});
        check(copy.blocks.size() == shared.blocks.size() + 1 &&
                  copy.blocks.identity() != shared.blocks.identity(),
              "voxel edits detach payload");
        auto invalidScale = world.creation;
        AssetPreset invalidAsset;
        invalidAsset.id = "invalid-scale";
        invalidAsset.assetId = "tree";
        invalidAsset.scale = {1.3f, 1, 1};
        invalidScale.presets.push_back(invalidAsset);
        check(!validateCreation(invalidScale, error), "fractional voxel scale rejected");
        auto clipped = World::create(options);
        clipped.creation.assets.push_back(tree());
        AssetPreset edgeAsset;
        edgeAsset.id = "edge";
        edgeAsset.assetId = "tree";
        edgeAsset.position = {31, 25, 31};
        clipped.creation.presets.push_back(edgeAsset);
        check(!clipped.rebuildCreation(error), "explicit asset is not silently clipped at border");
        auto badSky = dir.filePath("bad.hdr");
        QFile badFile(badSky);
        check(badFile.open(QIODevice::WriteOnly), "bad sky fixture");
        badFile.write("#?RADIANCE\nbroken");
        badFile.close();
        check(loadSkyImage(badSky, error).isNull() && !error.isEmpty(), "malformed HDR diagnosed");
        // Real gzip-compressed Sponge and numeric MCEdit input, independent of JSON.
        auto gzipBytes = [](const QByteArray &input) {
            z_stream z{};
            if (deflateInit2(&z, 6, Z_DEFLATED, 15 + 16, 8, Z_DEFAULT_STRATEGY) != Z_OK)
                throw std::runtime_error("gzip setup");
            QByteArray output(compressBound(input.size()) + 32, 0);
            z.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(input.data()));
            z.avail_in = input.size();
            z.next_out = reinterpret_cast<Bytef *>(output.data());
            z.avail_out = output.size();
            int r = deflate(&z, Z_FINISH);
            output.resize(z.total_out);
            deflateEnd(&z);
            if (r != Z_STREAM_END)
                throw std::runtime_error("gzip encode");
            return output;
        };
        auto shortTag = [&](QByteArray &bytes, QString name, int n) {
            tag(bytes, 2, name);
            char value[2];
            qToBigEndian<qint16>(qint16(n), value);
            bytes.append(value, 2);
        };
        QByteArray sponge;
        tag(sponge, 10, "");
        tag(sponge, 3, "Version");
        integer(sponge, 2);
        shortTag(sponge, "Width", 1);
        shortTag(sponge, "Height", 1);
        shortTag(sponge, "Length", 1);
        tag(sponge, 10, "Palette");
        tag(sponge, 3, "minecraft:stone");
        integer(sponge, 0);
        sponge.append(char(0));
        tag(sponge, 7, "BlockData");
        integer(sponge, 1);
        sponge.append(char(0));
        sponge.append(char(0));
        QFile schem(dir.filePath("one.schem"));
        check(schem.open(QIODevice::WriteOnly), "Sponge file open");
        schem.write(gzipBytes(sponge));
        schem.close();
        check(importStructure(schem.fileName(), imported, error) && imported.blocks.size() == 1 &&
                  imported.blocks[0].state == "minecraft:stone",
              "Sponge v2 gzip import");
        QByteArray sponge3;
        tag(sponge3, 10, "");
        tag(sponge3, 10, "Schematic");
        tag(sponge3, 3, "Version");
        integer(sponge3, 3);
        shortTag(sponge3, "Width", 1);
        shortTag(sponge3, "Height", 1);
        shortTag(sponge3, "Length", 1);
        tag(sponge3, 10, "Blocks");
        tag(sponge3, 10, "Palette");
        tag(sponge3, 3, "minecraft:rail[shape=north_south,waterlogged=false]");
        integer(sponge3, 0);
        sponge3.append(char(0));
        tag(sponge3, 7, "Data");
        integer(sponge3, 1);
        sponge3.append(QByteArray(4, 0));
        QFile v3(dir.filePath("rail.schem"));
        check(v3.open(QIODevice::WriteOnly), "v3 fixture open");
        v3.write(gzipBytes(sponge3));
        v3.close();
        check(importStructure(v3.fileName(), imported, error) && imported.blocks.size() == 1,
              "Sponge v3 nested Blocks import");
        auto rotatedWorld = World::create(options);
        imported.id = "rail";
        imported.pivot = {};
        imported.groundBlend = 0;
        rotatedWorld.creation.assets.push_back(imported);
        AssetPreset rotated;
        rotated.id = "rail-instance";
        rotated.assetId = "rail";
        rotated.position = {0, 25, 0};
        rotated.rotation = {0, 90, 0};
        rotatedWorld.creation.presets.push_back(rotated);
        check(rotatedWorld.rebuildCreation(error) &&
                  rotatedWorld.palette[rotatedWorld.block(0, 25, 0)].properties["shape"] == "east_west",
              "quarter-turn rail state matches rotated geometry");
        QByteArray legacy;
        tag(legacy, 10, "");
        shortTag(legacy, "Width", 1);
        shortTag(legacy, "Height", 1);
        shortTag(legacy, "Length", 1);
        tag(legacy, 7, "Blocks");
        integer(legacy, 1);
        legacy.append(char(1));
        tag(legacy, 7, "Data");
        integer(legacy, 1);
        legacy.append(char(0));
        legacy.append(char(0));
        QFile mcEdit(dir.filePath("one.schematic"));
        check(mcEdit.open(QIODevice::WriteOnly), "legacy file open");
        mcEdit.write(gzipBytes(legacy));
        mcEdit.close();
        check(importStructure(mcEdit.fileName(), imported, error) &&
                  imported.blocks[0].state == "minecraft:stone",
              "legacy numeric mapping uses checked registry");
        // Preserve byte-exact unknown block-entity tags while replacing coordinates.
        QByteArray payload = nbtText("id", "minecraft:chest") + nbtText("CustomName", "{\"text\":\"Kept\"}") +
                             nbtInt("x", 99) + QByteArray(1, 0);
        auto patched = patchNbtPayload(payload, {{"x", nbtInt("x", 3)}});
        check(patched.contains("Kept") && patched.contains(nbtInt("x", 3)) &&
                  !patched.contains(nbtInt("x", 99)),
              "NBT patch preserves metadata and replaces coordinate once");
        auto entityWorld = World::create(options);
        StructureAsset chest;
        chest.id = "data-asset";
        chest.width = chest.height = chest.depth = 1;
        chest.blocks.push_back(
            {0, 0, 0, "minecraft:chest[facing=north,type=single,waterlogged=false]", payload});
        QByteArray entity =
            nbtText("id", "minecraft:armor_stand") + nbtVector("Pos", {.5f, 1, .5f}) + QByteArray(1, 0);
        chest.entities.push_back({{.5f, 1, .5f}, entity});
        entityWorld.creation.assets.push_back(chest);
        AssetPreset place;
        place.id = "data-instance";
        place.assetId = chest.id;
        place.position = {4, 25, 5};
        entityWorld.creation.presets.push_back(place);
        check(entityWorld.rebuildCreation(error), "entity generation");
        check(entityWorld.generated->blockEntities.begin()->second.contains(nbtInt("x", 4)),
              "block entity transformed");
        check(entityWorld.generated->entities[0].position == QVector3D(4.5f, 26, 5.5f),
              "entity position transformed");
        auto entities = entityWorld.generated->entities;
        check(entityWorld.rebuildCreation(error) && entityWorld.generated->entities == entities,
              "entity UUID is stable across regeneration");
        auto library = std::make_shared<AssetLibrary>();
        library->version = "1.20.1";
        CatalogBlock chestCatalog;
        chestCatalog.name = "minecraft:chest";
        chestCatalog.options = {{"facing", {"north", "south", "east", "west"}},
                                {"type", {"single", "left", "right"}},
                                {"waterlogged", {"false", "true"}}};
        library->catalog[chestCatalog.name] = chestCatalog;
        entityWorld.setAssets(library);
        auto exported = exportMinecraft(entityWorld, dir.filePath("entity-export"));
        check(exported.ok && QFile::exists(dir.filePath("entity-export/entities/r.0.0.mca")),
              "separate Java entity regions exported");
        check(saveProject(dir.filePath("entity-data.wbench"), entityWorld, error) &&
                  loadProject(dir.filePath("entity-data.wbench"), loaded, error) &&
                  loaded.creation == entityWorld.creation,
              "NBT data survives project serialization");
        bool attachmentRejected = false;
        try {
            transformEntityNbt(nbtText("id", "minecraft:item_frame") + nbtInt("TileX", 0) + QByteArray(1, 0),
                               {}, 0, false, false, "test");
        } catch (const std::exception &) {
            attachmentRejected = true;
        }
        check(attachmentRejected, "unsupported attached entity rejects rather than losing attachment data");
        auto largeWorld = World::create(options);
        StructureAsset bulk;
        bulk.id = "bulk";
        bulk.width = 256;
        bulk.depth = 256;
        bulk.height = 5;
        for (int y = 0; y < 5; ++y)
            for (int z = 0; z < 256; ++z)
                for (int x = 0; x < 256; ++x)
                    bulk.blocks.push_back({x, y, z, "minecraft:stone"});
        largeWorld.creation.assets.push_back(bulk);
        check(QJsonDocument(saveCreation(largeWorld.creation)).toJson(QJsonDocument::Compact).size() >
                  16 * 1024 * 1024,
              "fixture exceeds old manifest limit");
        auto bulkPath = dir.filePath("bulk.wbench");
        check(saveProject(bulkPath, largeWorld, error) && loadProject(bulkPath, loaded, error) &&
                  loaded.creation == largeWorld.creation,
              "large assets use checksummed creation chunks");
        QFile corrupt(bulkPath);
        check(corrupt.open(QIODevice::ReadWrite) && corrupt.seek(64), "corrupt fixture accessible");
        auto byte = corrupt.read(1);
        byte[0] ^= 0x40;
        corrupt.seek(64);
        corrupt.write(byte);
        corrupt.close();
        auto unchanged = loaded.creation;
        check(!loadProject(bulkPath, loaded, error) && loaded.creation == unchanged,
              "corrupt creation storage cannot replace current world");
        {
            auto local = World::create(WorldOptions{256, 42, -60, 24, 0, true});
            auto graph = surface();
            graph.nodes.push_back({"scatter", "output_scatter", {{"assetId", "tree"}, {"spacing", 6}, {"density", .8}}});
            graph.connections.push_back({"constant", "value", "scatter", "value"});
            local.creation.graphs.push_back(graph); local.creation.assets.push_back(tree());
            PcgVolume volume; volume.id="cache-test";volume.graphId=graph.id;volume.min={-100,-63,-100};volume.max={100,319,100};
            local.creation.volumes.push_back(volume);
            check(local.rebuildCreation(error), "build local dependency cache fixture");
            TerrainStroke stroke(local,"terrain-foundation");
            check(stroke.stamp({true,0,24,0,{}, {0,1,0},Grass},0,4,8,Stone,false),"change terrain below PCG");
            const auto change=stroke.finish("local pcg");
            auto full=local;
            check(local.rebuildCreation(error,{},false,false,change.heightArea)&&full.rebuildCreation(error),"local and full procedural regeneration complete");
            check(local.generated->cells==full.generated->cells&&local.generated->heights==full.generated->heights&&
                local.generated->scatterPoints==full.generated->scatterPoints&&local.generated->objectCells==full.generated->objectCells,
                "local surface/scatter sampling exactly matches full generation including collisions");
            check(local.generated->evaluatedSurfaceColumns<1000&&full.generated->evaluatedSurfaceColumns==40000&&
                local.generated->sampledScatterColumns<full.generated->sampledScatterColumns/4,
                "terrain dependency cache avoids unrelated material and scatter height sampling");
            local.apply(change,false); full.apply(change,false);
            check(local.rebuildCreation(error,{},false,false,change.heightArea)&&full.rebuildCreation(error)&&
                local.generated->cells==full.generated->cells&&local.generated->scatterPoints==full.generated->scatterPoints,
                "cached regeneration undo matches independent full rebuild");
            // Valley search can extend far beyond the endpoints. A reach edit
            // should paint the actual detour, not the whole search rectangle.
            {
                auto channel=local;
                for(int z=-128;z<51;++z)for(int x=-4;x<=4;++x)
                    channel.heights.set(channel.column(x,z),70);
                channel.creation.waterNodes={{"a","A",{-64,24,0},5,2},{"b","B",{64,24,0},5,2}};
                channel.creation.waterEdges={{"r","a","b","auto",82}};
                check(channel.rebuildCreation(error)&&channel.generated->channels,"automatic detour and scatter");
                auto previous=channel.creation;
                channel.creation.waterNodes[0].position.setZ(4);
                const auto patch=waterFootprint(channel.creation,{},&previous).united(waterFootprint(previous,{},&channel.creation));
                const QRect bend(-3,51,6,8);
                check(!patch.intersects(bend) && !waterFootprint(channel.creation,bend).isEmpty(),
                      "terrain brush dependency is wider than the initial edit");
                auto cold=channel;
                check(channel.rebuildCreation(error,{},false,false,patch) && cold.rebuildCreation(error) &&
                      channel.generated->cells==cold.generated->cells && channel.generated->heights==cold.generated->heights &&
                      channel.generated->scatterPoints==cold.generated->scatterPoints &&
                      channel.generated->objectCells==cold.generated->objectCells &&
                      channel.generated->evaluatedSurfaceColumns<cold.generated->evaluatedSurfaceColumns,
                      "curved river local repaint and vegetation agree with a full rebuild");
            }
            // A connected fill can extend far beyond the seed. Changes to the
            // far bank must still be included even with a tiny seed dirty hint.
            for (int z=-3;z<=3;++z) for (int x=-45;x<46;++x)
                local.heights.set(local.column(x,z),18);
            WaterNode lake{"lake","Lake",{-44,20,0}};
            lake.basin=true;
            local.creation.waterNodes.push_back(lake);
            check(local.rebuildCreation(error),"lake and PCG fixture");
            local.creation.waterNodes.front().position.setY(17);
            full=local;
            check(local.rebuildCreation(error,{},false,false,QRect(-46,-2,5,5)) && full.rebuildCreation(error) &&
                  local.generated->evaluatedSurfaceColumns<5000 &&
                  local.generated->cells==full.generated->cells && local.generated->heights==full.generated->heights &&
                  local.generated->scatterPoints==full.generated->scatterPoints &&
                  local.generated->objectCells==full.generated->objectCells,
                  "draining a long lake updates distant bank and matches full PCG without a full repaint");
        }
        {
            auto terrain = World::create(WorldOptions{512, 42, -60, 24, 0, true});
            auto graph = surface();
            graph.name = dir.path().section('/', -1);
            terrain.creation.graphs.push_back(graph);
            PcgVolume v;
            v.id = "persistent";
            v.transition = 0; // Assert full coverage even at the outermost column.
            v.graphId = graph.id;
            v.min = {-256, -63, -256};
            v.max = {256, 319, 256};
            terrain.creation.volumes.push_back(v);
            const auto path = dir.filePath("tiles.wbench");
            World cold, warm;
            check(terrain.rebuildCreation(error) && saveProject(path, terrain, error) &&
                  loadProject(path, cold, error) && loadProject(path, warm, error),
                  "reopen dense material graph twice");
            check(cold.generated->evaluatedSurfaceColumns == 262144 &&
                  warm.generated->evaluatedSurfaceColumns == 0 &&
                  warm.block(-192, 24, 64) == Stone && warm.block(255, 23, 255) == Sand,
                  "persisted tiles preserve surfaces and subsurface across boundaries");
            terrain.creation.graphs.front().nodes.back().parameters["block"] = "minecraft:sand";
            check(terrain.rebuildCreation(error) && saveProject(path, terrain, error) &&
                  loadProject(path, warm, error) && warm.generated->evaluatedSurfaceColumns == 262144 &&
                  warm.block(-192, 24, 64) == Sand, "material changes invalidate the file cache");
        }
        {
            // Tiled material changes and sparse vegetation edits must agree with a
            // cold build, including across neighbouring chunks and paint pages.
            auto w = World::create(WorldOptions{512, 42, -60, 24, 0, true});
            auto graph = surface();
            PcgGraph vegetation;
            vegetation.id = "trees";
            vegetation.nodes = {{"scatter", "output_scatter", {{"assetId","tree"}, {"spacing",9}, {"density",1.}}}};
            w.creation.graphs = {graph, vegetation};
            w.creation.assets = {tree()};
            PcgVolume v;
            v.id = "paint"; v.transition = 0; v.graphId = graph.id;
            v.min = {-256,-63,-256}; v.max = {256,319,256};
            w.creation.volumes.push_back(v);
            v.id = "stand"; v.graphId = vegetation.id;
            w.creation.volumes.push_back(v);
            check(w.rebuildCreation(error) && w.generated->scatterPoints.size()>100,
                  "dense material with independent tree output");
            auto verify = [&](const World &edited) {
                auto cold = edited;
                check(cold.rebuildCreation(error), "rebuild edited vegetation from scratch");
                const auto &a = *edited.generated, &b = *cold.generated;
                check(a.cells == b.cells && a.geometryCells == b.geometryCells && a.objectCells == b.objectCells &&
                      a.scatterPoints == b.scatterPoints && a.paint.size() == b.paint.size(),
                      "incremental vegetation, occupancy and surface match independent generation");
                for (const auto &[id,t] : a.paint) {
                    const auto &other = *b.paint.at(id);
                    check(t->heads == other.heads && t->layers == other.layers,
                          "updated tile border and soil layers are exact");
                }
            };
            const auto old = w.generated;
            w.creation.graphs.front().nodes.back().parameters["block"] = "minecraft:sand";
            check(w.rebuildCreation(error,{},false,true) && w.generated->sampledScatterColumns == 0 &&
                  w.generated->geometryIdentity == old->geometryIdentity && w.block(0,24,0) == Sand &&
                  *old->paintAt(256,24,256) == Stone, "repaint preserves old scene and vegetation");
            verify(w);
            auto it = std::find_if(w.generated->scatterPoints.begin(),w.generated->scatterPoints.end(),
                [](QVector3D p){ return !(int(p.x()) & 15) && std::abs(p.z()) < 230 && std::abs(p.x()) < 230; });
            check(it != w.generated->scatterPoints.end(), "tree canopy crosses chunk boundary");
            const auto root = *it;
            const int x = int(root.x()), z = int(root.z());
            {
                auto river = w;
                river.creation.waterNodes = {{"in","Source",{0,24,-60}}, {"out","Outlet",{0,24,60}}};
                river.creation.waterEdges = {{"channel","in","out","river",0}};
                if (!river.rebuildCreation(error)) throw std::runtime_error(error.toStdString());
                const auto start = river.generated;
                MeshScene prior;
                prior.worldArea = QRect(river.originX,river.originZ,river.width,river.depth);
                prior.assets = river.assets;
                prior.generated = river.generated;
                prior.objects = buildCreationMeshes(river, 1);
                bool changed = false;
                const auto firstMesh = prior.objects.front().mesh;
                for (int offset : {16, -23, 7, 0}) {
                    river.creation.waterNodes.front().position.setX(offset);
                    check(river.rebuildCreation(error,{},false,false,QRect(-35,-74,66,148)) &&
                          river.generated->sampledScatterColumns < 500,
                          "moving river only resamples nearby vegetation");
                    changed |= river.generated->scatterPoints != start->scatterPoints;
                    verify(river);
                    const auto reused = buildCreationMeshes(river, 2, nullptr, &prior);
                    const auto fresh = buildCreationMeshes(river, 3);
                    check(reused.size() == fresh.size(), "all trees remain after updating the river");
                    for (size_t i=0; i<fresh.size(); ++i)
                        check(reused[i].id == fresh[i].id && *reused[i].shape == *fresh[i].shape &&
                              reused[i].mesh->center + reused[i].meshOffset ==
                                  fresh[i].mesh->center + fresh[i].meshOffset,
                              "reused riverbank trees match fresh meshes at their final positions");
                    check(reused.front().mesh == firstMesh, "unchanged bank trees keep the original GPU mesh");
                    prior.objects = reused;
                    prior.generated = river.generated;
                }
                check(changed && river.generated->scatterPoints == start->scatterPoints,
                      "river replay removes, restores and reorders vegetation exactly");
            }
            w.heights.set(w.column(x,z), 27);
            check(w.rebuildCreation(error,{},false,false,QRect(x,z,1,1)) &&
                  w.generated->sampledScatterColumns < 30 && w.generated->evaluatedSurfaceColumns <= 16384,
                  "small ground edit resamples only local candidates");
            verify(w);
            {
                auto moved = w;
                TerrainInstance hill;
                hill.id = "mesa"; hill.x = -127; hill.z = -63;
                hill.width = 64; hill.depth = 64; hill.low = 24; hill.high = 50; hill.feather = 0;
                auto image = std::make_shared<HeightmapData>();
                image->width = image->depth = 2;
                image->values = {65535,65535,65535,65535};
                hill.image = image;
                moved.heights.instances = {hill};
                check(moved.rebuildCreation(error), "terrain instance before moving");
                Command move;
                move.terrainBefore = std::make_shared<const std::vector<TerrainInstance>>(moved.heights.instances);
                hill.x += 137;
                move.terrainAfter = std::make_shared<const std::vector<TerrainInstance>>(1, hill);
                for (bool forward : {true, false}) {
                    moved.apply(move, forward);
                    const auto area = terrainChangeArea(moved, move);
                    check(area.contains(-127,-63) && area.contains(73,0) &&
                          moved.rebuildCreation(error, {}, false, false, area) &&
                          moved.generated->evaluatedSurfaceColumns < 100000,
                          "move and undo repaint old and new footprints including the final column");
                    verify(moved);
                }
                moved.creation.volumes.front().sourceId = hill.id;
                check(terrainChangeArea(moved, move).isEmpty(), "bound PCG retains full regeneration");
            }
            // A new obstruction invalidates the old winner and requires ordered replay.
            w.setBlock(x,28,z,Stone);
            check(w.rebuildCreation(error,{},false,false,QRect(x,z,1,1)) &&
                  w.generated->scatterPoints.size()+1 == old->scatterPoints.size() &&
                  w.generated->reusedScatterObjects > 100,
                  "collision removes an entire tree, not just the obstructed block");
            verify(w);
            // Restore the missing winner and remap subsequent owners back to
            // cold-build order. Pages retained by the previous state stay immutable.
            const auto obstructed = w;
            w.overrides.erase(w.key(x,28,z));
            check(w.rebuildCreation(error,{},false,false,QRect(x,z,1,1)) &&
                  w.generated->scatterPoints.size() == old->scatterPoints.size() &&
                  w.generated->reusedScatterObjects > 100, "removed obstruction admits the rejected tree");
            verify(w);
            verify(obstructed);
        }
        std::cout << "Creation tests passed: " << checks << "\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "FAIL after " << checks << ": " << e.what() << "\n";
        return 1;
    }
}
