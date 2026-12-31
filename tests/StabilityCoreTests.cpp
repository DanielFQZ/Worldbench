#include "core/World.h"
#include "core/Perlin.h"
#include "core/TerrainSurface.h"
#include "core/WorldCreation.h"
#include "core/Project.h"
#include "core/MinecraftExport.h"
#include "core/NbtPayload.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QPolygonF>
#include <QTemporaryDir>
#include <QtEndian>
#include <iostream>
#include <numbers>
#include <stdexcept>

namespace {
int checks = 0;
void check(bool ok, const char *message) {
    ++checks;
    if(qEnvironmentVariableIsSet("WORLDBENCH_TRACE_CHECKS"))std::cerr<<checks<<" "<<message<<std::endl;
    if (!ok) throw std::runtime_error(message);
}
void polygonVolumeChecks(const QTemporaryDir &temp) {
    using namespace wb;
    QString error;
    PcgVolume volume;
    volume.id = "paint-area";
    volume.graphId = "paint";
    volume.min.setY(26);
    volume.max.setY(27);
    volume.transition = 0;
    const auto legacy = volume.toJson();
    const std::vector<QPointF> shape{{-24,-24},{24,-24},{24,0},{0,0},{0,24},{-24,24}};
    check(volume.setPolygon(shape, error) && volume.polygonPoints() == shape &&
          volume.min == QVector3D(-24,26,-24) && volume.max == QVector3D(24,27,24),
          "concave volume sets XZ bounds and preserves both height limits");
    auto edited = volume;
    check(!edited.setPolygon({{0,0},{10,10},{0,10},{10,0}},error) && edited == volume &&
          !edited.setPolygon({{0,0},{10,0},{10,0},{0,10}},error) && edited == volume &&
          !edited.setPolygon({{0,0},{10,0},{20,0}},error) && edited == volume,
          "failed shape edits cannot move the original instance");
    auto invalid = volume.toJson();
    invalid["polygon"] = QJsonArray{QJsonArray{0,0},QJsonArray{1,0},QJsonArray{1,2}};
    check(!PcgVolume::fromJson(invalid,edited,error), "reject corrupt local coordinates");
    check(PcgVolume::fromJson(legacy,edited,error) && edited.polygon.empty() &&
          edited.polygonPoints().size()==4 && edited.toJson()==legacy,
          "legacy volume keeps exact rectangular serialization");
    edited = volume;
    edited.transition = 4;
    const PcgVolumeMask mask(edited);
    check(mask.sample({-2,26,8}) == .5 && mask.sample({2,26,8}) == 0 &&
          mask.sample({-10,26,8}) == 1 && mask.sample({-10,27,8}) == 0 &&
          mask.sample({-10,25,8}) == 0, "transition follows concave edge and height interval is half open");
    edited.min.setX(100); edited.max.setX(196);
    check(edited.polygonPoints().at(3)==QPointF(148,0), "contour follows translated nonuniform scale");
    edited.max.setZ(edited.min.z());
    check(PcgVolumeMask(edited).sample({120,26,0})==0, "collapsed live preview is empty");
    edited=volume;
    edited.polygon[1]={0,0};
    check(!edited.validPolygon(error) && PcgVolumeMask(edited).sample({-10,26,8})==0,
          "duplicate edge cannot paint enclosing box");
    std::vector<QPointF> star;
    for (size_t i=0;i<PcgVolume::MaxPolygonPoints;++i) {
        const auto a=2*std::numbers::pi*i/PcgVolume::MaxPolygonPoints;
        const double r=(i&1)?31:55;
        star.emplace_back(r*std::cos(a),r*std::sin(a));
    }
    for (int winding=0;winding<2;++winding) {
        std::reverse(star.begin(),star.end());
        check(edited.setPolygon(star,error),"maximum-sized concave volume");
        QPolygonF reference;
        for (auto p:edited.polygonPoints()) reference.append(p);
        const PcgVolumeMask field(edited);
        bool same=true;
        for (int z=-56;z<56;++z)
            for (int x=-56;x<56;++x)
                same &= (field.sample({x+.5f,26,z+.5f})>0) ==
                        reference.containsPoint({x+.5,z+.5},Qt::OddEvenFill);
        check(same,"banded polygon mask matches independent odd-even test in either winding");
    }
    star.emplace_back(58,-1);
    check(!edited.setPolygon(star,error),"reject oversized contour before allocating edge bands");

    WorldOptions options;
    options.width=options.depth=128; options.flat=true; options.baseHeight=26; options.seaLevel=-60;
    auto w=World::create(options);
    PcgGraph paint, trees;
    paint.id="paint"; paint.surfaceMaterial=true;
    paint.nodes={{"one","constant",{{"value",1}}},
                 {"out","output_surface",{{"block","minecraft:stone"},{"depth",1}}}};
    paint.connections={{"one","value","out","value"}};
    trees.id="trees";
    trees.nodes={{"out","output_scatter",{{"assetId","sapling"},{"spacing",4},{"density",1}}}};
    StructureAsset asset;
    asset.id="sapling"; asset.name="Sapling"; asset.category="open";
    asset.width=asset.depth=asset.height=1;
    asset.blocks.push_back({0,0,0,"minecraft:oak_log[axis=y]"});
    w.creation.assets={asset};
    w.creation.graphs={paint,trees};
    auto grove=volume;
    grove.id="forest"; grove.graphId=trees.id;
    w.creation.volumes={volume,grove};
    w.creation.pcgAssets={{"template","Grove",grove}};
    check(w.rebuildCreation(error) && w.block(-8,26,8)==Stone && w.block(8,26,-8)==Stone &&
          w.block(8,26,8)==Grass && w.block(-25,26,-8)==Grass,
          "concave paint skips its notch and bounds exterior");
    const auto roots=w.generated->scatterPoints;
    check(roots.size()>40 && std::all_of(roots.begin(),roots.end(),[](const auto &p){
              return (p.x()<0 || p.z()<0) && p.x()>=-24 && p.x()<24 && p.z()>=-24 && p.z()<24;
          }), "all scatter anchors are in the same polygon as the material");
    World reopened;
    const auto path=temp.filePath("polygon.wbench");
    check(saveProject(path,w,error) && loadProject(path,reopened,error) &&
          reopened.creation.volumes==w.creation.volumes && reopened.creation.pcgAssets==w.creation.pcgAssets &&
          reopened.generated->scatterPoints==roots && reopened.block(8,26,8)==Grass &&
          reopened.block(-8,26,8)==Stone, "saved contours and library template regenerate identical output");
    Command edit;
    edit.creationBefore=std::make_shared<CreationState>(w.creation);
    for (auto &v:w.creation.volumes) {
        v.min.setY(20);
        v.max.setY(26);
    }
    edit.creationAfter=std::make_shared<CreationState>(w.creation);
    check(w.rebuildCreation(error) && w.generated->scatterPoints.empty() && w.block(-8,26,8)==Grass,
          "lowering upper contour removes both outputs");
    w.apply(edit,false);
    check(w.rebuildCreation(error) && w.generated->scatterPoints==roots && w.block(-8,26,8)==Stone,
          "undo restores generated paint and exact scatter locations");
    for (auto &v:w.creation.volumes) v.rotation.setY(90);
    check(w.rebuildCreation(error) && w.block(8,26,8)==Stone && w.block(8,26,-8)==Grass &&
          !w.generated->scatterPoints.empty() && std::all_of(w.generated->scatterPoints.begin(),
              w.generated->scatterPoints.end(), [](const auto &p){return p.x()<0 || p.z()>=0;}),
          "rotating a concave volume moves the notch for paint and scatter together");
}
QByteArray entityChunk(const QString &path, int cx, int cz) {
    QFile f(path + QString("/entities/r.%1.%2.mca").arg(wb::floorDiv(cx, 32)).arg(wb::floorDiv(cz, 32)));
    check(f.open(QIODevice::ReadOnly), "entity region present");
    const auto data = f.readAll();
    const int entry = ((cx % 32 + 32) % 32 + (cz % 32 + 32) % 32 * 32) * 4;
    const auto offset = (qFromBigEndian<quint32>(data.constData() + entry) >> 8) * 4096;
    check(offset >= 8192 && offset + 5 < quint32(data.size()), "entity chunk location valid");
    const auto size = qFromBigEndian<quint32>(data.constData() + offset);
    QByteArray framed(4, '\0');
    qToBigEndian<quint32>(1024 * 1024, framed.data());
    framed += data.mid(offset + 5, size - 1);
    const auto raw = qUncompress(framed);
    check(!raw.isEmpty(), "entity NBT decompresses");
    return raw;
}
}
#include "TerrainDesignTests.h"
#include "TerrainStressTests.h"
#include "ContinentsTests.h"
#include "SeamAtlas.h"
#include "NaturalModelTests.h"
#include "GeneratorModelTests.h"
#include "PerlinBandsTests.h"
#include "MorphologyTests.h"
#include "ReliefTests.h"
#include "OutcropTests.h"
#include "AlluvialTests.h"
#include "FilterModelTests.h"
#include "VectorModelTests.h"
#include "StudioModelTests.h"
#include "ScatterModelTests.h"
#include "TerrainGallery.h"
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir temp;
    try {
        if(app.arguments().contains("--terrain-gallery")) {
            gallery::run(app.arguments().value(app.arguments().indexOf("--terrain-gallery")+1));
            return 0;
        }
        if(app.arguments().contains("--seam-atlas")) {
            seam::run(app.arguments().value(app.arguments().indexOf("--seam-atlas")+1));
            std::cout<<"PASS "<<checks<<" seam atlas checks"<<std::endl;
            return 0;
        }
        if(app.arguments().contains("--continents")) {
            const auto path=app.arguments().value(app.arguments().indexOf("--continents")+1);
            check(!path.isEmpty(),"set a fresh output directory for the continents fixture");
            continents::run(path,app.arguments().contains("--full")?4096:384);
            std::cout<<"PASS "<<checks<<" continents checks"<<std::endl;
            return 0;
        }
        if(app.arguments().contains("--terrain-stress")) {
            terrainStressChecks();
            if(!app.arguments().contains("--include-core")) {
                std::cout<<"PASS "<<checks<<" terrain stress checks"<<std::endl;
                return 0;
            }
        }
        naturalModelChecks();
        vectorModelChecks();
        studioModelChecks();
        scatterModelChecks();
        generatorModelChecks();
        perlinBandsChecks();
        morphologyChecks();
        reliefChecks();
        outcropChecks();
        testAlluvial();
        filterModelChecks();
        terrainDesignChecks();
        terrainWaterChecks();
        polygonVolumeChecks(temp);
        wb::StructureAsset asset;
        asset.id = "audit-asset"; asset.name = "Audit";
        asset.width = asset.height = asset.depth = 4;
        asset.blocks.push_back({1, 1, 1, "minecraft:stone"});
        const auto valid = asset.toJson();
        QString error;
        {
            wb::TerrainInstance example;
            example.id="math";example.name="Math";
            wb::PcgGraph graph;
            graph.id=example.id;graph.name=example.name;
            graph.nodes={{"a","constant",{{"value",.25}}},{"sum","add",{{"b",.25},{"uiX",160}}},
                         {"map","remap",{{"inMin",0},{"inMax",.25},{"outMin",0},{"outMax",.4}}},
                         {"limit","clamp",{{"min",.1},{"max",.7}}},{"height","output_height",{}}};
            graph.connections={{"a","value","sum","a"},{"sum","value","map","value"},
                               {"map","value","limit","value"},{"limit","value","height","value"}};
            example.recipe=example.draft=graph.toJson();
            wb::upgradeTerrainGraph(example);
            const auto upgraded=example.recipe;
            wb::upgradeTerrainGraph(example);
            check(example.recipe==upgraded && example.draft==upgraded &&
                  upgraded["connections"]==graph.toJson()["connections"] &&
                  upgraded["nodes"].toArray()[1].toObject()["parameters"].toObject()["uiX"]==160,
                  "user math graph retains layout, wiring and draft");
            std::atomic_bool stop{false};
            check(wb::bakeTerrain(example,upgraded,error,stop,64) && example.image &&
                  std::abs(int(example.image->values[0])-45875)<=1,
                  "old add, extended remap and clamp preserve height");
        }
        {
            check(std::abs(wb::perlin2D(-1.000001,.33,7)-wb::perlin2D(-.999999,.33,7))<.00001,
                  "gradient field is continuous across negative cell boundaries");
            wb::TerrainInstance hill;
            hill.id="hill"; hill.name="Hill";
            wb::PcgGraph g;
            g.id=hill.id;g.name=hill.name;
            g.nodes={{"p","perlin",{{"seed",19},{"scale",84},{"octaves",4}}},
                     {"height","output_height",{}},{"prior","constant",{{"value",.6}}},
                     {"keep","isolate",{{"centerX",.5},{"centerZ",.5},{"radiusX",.35},{"radiusZ",.3},{"feather",.3}}},
                     {"out","output_coverage",{}}};
            g.connections={{"p","value","height","value"},{"prior","value","keep","value"},{"keep","value","out","value"}};
            std::atomic_bool stop{false};
            check(wb::bakeTerrain(hill,g.toJson(),error,stop,64) && hill.coverage && hill.image,"bake isolated hill");
            const auto priorHeight = hill.image, priorCoverage = hill.coverage;
            auto field=hill.image->values;
            check(hill.coverage->sample(.5,.5)>.59 && hill.coverage->sample(.5,.5)<.61 &&
                  hill.coverage->sample(.8,.5)>.1 && hill.coverage->sample(.8,.5)<.5 &&
                  hill.apply(12,hill.x+2,hill.z+2)==12,"combine upstream mask, feather and preserve surrounding terrain");
            check(wb::bakeTerrain(hill,g.toJson(),error,stop,64) && field==hill.image->values,"reproducible Perlin bake");
            check(hill.image == priorHeight && hill.coverage == priorCoverage,
                  "unchanged height and coverage share the committed planes");
            g.nodes.front().parameters["seed"]=20;
            check(wb::bakeTerrain(hill,g.toJson(),error,stop,64) && field!=hill.image->values,"seed changes Perlin field");
            check(hill.coverage == priorCoverage && hill.image != priorHeight && priorHeight->values == field,
                  "changed height preserves prior samples and shares only the unchanged coverage");
        }
        {
            wb::WorldOptions options;
            options.width=options.depth=128;options.flat=true;options.baseHeight=26;options.seaLevel=-60;
            auto w=wb::World::create(options);
            {
                auto basin=w;
                basin.seaLevel=24;
                for (int x=-12;x<=12;++x) for (int z=-10;z<=10;++z)
                    basin.heights.set(basin.column(x,z),x<-5?15:20);
                basin.heights.set(basin.column(0,0),25);
                basin.heights.set(basin.column(14,0),18);
                wb::WaterNode dry{"dry","Exclude",{1,20,0}};
                dry.excludeSea=true;
                basin.creation.waterNodes={dry};
                check(basin.rebuildCreation(error) && basin.seaExcluded(1,0) && !basin.seaExcluded(0,0) &&
                      basin.block(2,24,0)==wb::Air && basin.block(14,24,0)==wb::Water &&
                      basin.blockAtHeight(-12,16,0,15)==wb::Air && basin.height(2,0)==20,
                      "exclude only the connected basin below sea, preserve ground, island and second basin");
                check(wb::waterSystems(basin.creation).empty(),"sea exclusion is not a river endpoint");
                const auto dryLayer=basin.generated;
                const auto tile=wb::planSurfaceTiles(basin).front();
                const auto materials=wb::surfaceMaterials(basin);
                const auto distant=wb::buildSurfaceMesh(basin,tile,materials,1);
                check(!distant->water.empty() && std::none_of(distant->water.begin(),distant->water.end(),
                      [](const auto &v){return v.x<14;}),"only the separate pond retains distant sea geometry");
                check(wb::buildChunkMesh(basin,-1,0,1)->water.empty(),"near mesh has no automatic water");
                {
                    auto edited=basin;
                    edited.setBlock(2,22,2,wb::Stone);
                    std::set<int> overlays;
                    check(wb::editedTerrainChunks(edited,&overlays).empty() && overlays.size()==1 &&
                          !wb::buildChunkMesh(edited,0,0,1,false,false,true,true)->opaque.empty(),
                          "far overlay preserves an added block below sea in a dry basin");
                }
                basin.setBlock(1,23,0,wb::Water);
                wb::WaterNode lake{"lake","Lake",{-9,18,0}};
                lake.basin=true;
                basin.creation.waterNodes.push_back(lake);
                basin.creation.waterNodes.push_back({"river","River",{6,20,0},3,2});
                check(basin.rebuildCreation(error) && basin.block(-9,18,0)==wb::Water &&
                      basin.block(-9,19,0)==wb::Air && basin.block(6,20,0)==wb::Water &&
                      basin.block(6,21,0)==wb::Air && basin.block(1,23,0)==wb::Water,
                      "exclusion keeps lake, river and explicit water at authored levels");
                const auto low=wb::buildSurfaceMesh(basin,tile,wb::surfaceMaterials(basin),2);
                check(std::any_of(low->water.begin(),low->water.end(),[](auto v){return v.ny>.5f && v.y==18.875f;}) &&
                      std::any_of(low->water.begin(),low->water.end(),[](auto v){return v.ny>.5f && v.y==20.875f;}),
                      "far water retains authored levels below the excluded sea");
                wb::CreationState copy;
                check(wb::loadCreation(wb::saveCreation(basin.creation),copy,error) && copy==basin.creation,
                      "exclude sea survives project creation state round-trip");
                copy.waterEdges.push_back({"bad","dry","lake"});
                check(!wb::validateWater(copy,error),"exclusion cannot join a river network");
                basin.creation.waterNodes.front().enabled=false;
                check(basin.rebuildCreation(error) && basin.block(2,24,0)==wb::Water &&
                      basin.blockAtHeight(2,24,0,20,dryLayer.get())==wb::Air,
                      "hiding exclusion restores sea while previous snapshot stays dry");
                basin.creation.waterNodes.front().enabled=true;
                for(int x=13;x<64;++x) basin.heights.set(basin.column(x,0),20);
                check(basin.rebuildCreation(error) && !basin.seaExcluded(1,0) && basin.block(1,24,0)==wb::Water,
                      "opening basin to map edge restores ocean without deleting marker");
                basin.heights.set(basin.column(13,0),24);
                check(basin.rebuildCreation(error) && basin.seaExcluded(1,0) && !basin.seaExcluded(14,0),
                      "sea-level sill closes basin again");
            }
            {
                auto lake=w;
                lake.creation.waterNodes={{"source","Lake",{0,26,0},9,4,true,"minecraft:stone"}};
                check(lake.rebuildCreation(error),"build brush lake");
                auto pick=[&](int x) {
                    return lake.raycast({float(x)+.5f,48,.5f},{0,-1,0},64,true);
                };
                const auto hit=pick(0);
                const auto slant=lake.raycast({-2.f,48,.5f},{.1f,-1,0},64,true);
                check(hit.valid && hit.y==22 && hit.block==wb::Stone && slant.valid && slant.y==22 &&
                      lake.raycast({.5f,48,.5f},{0,-1,0},64).block==wb::Water,"only brushes pierce water");
                auto brush=[&](int x,int strength,bool down,int tool=0) {
                    wb::TerrainStroke stroke(lake,"terrain-foundation");
                    wb::BrushOptions opt;
                    opt.selectionEnabled=true;
                    opt.selectionMinX=opt.selectionMaxX=x;
                    opt.selectionMinZ=opt.selectionMaxZ=0;
                    check(stroke.stamp(pick(x),tool,1,strength,wb::Sand,down,opt),"bed stamp");
                    const auto preview=lake.height(x,0);
                    auto cmd=stroke.finish("river brush");
                    check(lake.rebuildCreation(error) && lake.height(x,0)==preview,"preview matches committed bed");
                    return cmd;
                };
                wb::TerrainStroke mixed(lake,"terrain-foundation");
                check(mixed.stamp(pick(10),0,2,1,wb::Stone,true),"brush spans bank and unmodified land");
                const auto both=mixed.finish("mixed");
                check(both.creationAfter && both.editsAfter && lake.rebuildCreation(error) &&
                      lake.height(9,0)==25 && lake.height(11,0)==25,"both sides committed");
                lake.apply(both,false);
                check(lake.rebuildCreation(error) && lake.height(9,0)==26 && lake.height(11,0)==26,
                      "one undo restores both sides");
                auto dig=brush(0,2,true);
                check(lake.height(0,0)==20 && lake.heights[lake.column(0,0)]==26 &&
                      lake.block(0,26,0)==wb::Water && lake.height(1,0)==22,"deepen with fixed surface and selection");
                lake.apply(dig,false);
                check(lake.rebuildCreation(error) && lake.height(0,0)==22,"undo lake sculpt");
                lake.apply(dig,true);
                check(lake.rebuildCreation(error) && pick(0).y==20,"redo lake sculpt");
                brush(0,4,false,4);
                check(pick(0).block==wb::Sand,"paint on submerged bed");
                brush(7,2,true);
                check(lake.block(7,26,0)==wb::Air,"dry depression behind intact bank");
                brush(5,2,true);
                check(lake.block(5,26,0)==wb::Water && lake.block(7,26,0)==wb::Air,"expand by one column");
                brush(6,2,true);
                check(lake.block(7,26,0)==wb::Water,"connected depression fills");
                brush(5,3,false);
                check(lake.block(5,27,0)!=wb::Air && lake.block(7,26,0)==wb::Air,"raised barrier stops water");
                wb::CreationState copy;
                check(wb::loadCreation(wb::saveCreation(lake.creation),copy,error) && copy==lake.creation,
                      "round-trip river edits");
                lake.creation.waterNodes.clear();
                check(lake.rebuildCreation(error) && lake.height(0,0)==26 && lake.block(0,26,0)!=wb::Water,
                      "no remnant water after deleting source");
            }
            {
                auto basin=w;
                for(int z=-6;z<=6;++z) for(int x=-10;x<=10;++x)
                    if(x!=3 || z!=2) basin.heights.restoreDelta("terrain-base-1",basin.column(x,z),-7);
                basin.heights.restoreDelta("terrain-base-1",basin.column(15,0),-7);
                check(wb::basinLevel(basin,0,0)==26,"auto water level at spill crest");
                auto &state=basin.creation;
                wb::WaterNode lake{"lake","Basin",{0,24,0},5,2,true,"minecraft:stone"};
                lake.basin=true;
                auto legacy=lake.toJson();
                legacy.remove("basin");
                legacy["name"]="湖泊 · 1";
                legacy["followGround"]=true;
                check(wb::WaterNode::fromJson(legacy,lake,error) && lake.basin,
                      "early lakes use fill mode without excavation");
                lake.shore="minecraft:sand";
                state.waterNodes.push_back(lake);
                check(basin.rebuildCreation(error),"enclosed lake");
                check(basin.height(0,0)==19 && basin.height(11,0)==26 && basin.block(11,26,0)==wb::Sand &&
                      basin.block(10,24,0)==wb::Water && basin.block(10,25,0)==wb::Air &&
                      basin.height(3,2)==26 && basin.block(15,24,0)==wb::Air,"no excavation, preserve island and disconnected pit");
                state.waterNodes.front().position.setY(27);
                check(basin.rebuildCreation(error) && basin.block(0,24,0)==wb::Air,"do not flood open map");
                state.waterNodes.front().position.setY(24);
                wb::PcgGraph g;
                g.id="shore";g.version=2;g.surfaceMaterial=true;
                g.nodes={{"one","constant",{{"value",1}}},{"top","output_surface",{{"block","minecraft:dirt"},{"depth",1}}}};
                g.connections={{"one","value","top","value"}};
                state.graphs={g};
                state.waterNodes.front().shoreGraph=g.id;
                check(basin.rebuildCreation(error) && basin.block(11,26,0)==wb::Dirt && basin.block(0,19,0)==wb::Stone,
                      "shore graph replaces only shore");
                state.waterNodes.front().bedGraph=g.id;
                state.waterNodes.push_back({"in","Stream",{-41,33,0},5,2,true,"minecraft:stone"});
                state.waterEdges.push_back({"feed","in","lake","river",0});
                check(basin.rebuildCreation(error) && basin.block(0,19,0)==wb::Dirt,"bed graph");
                check(!lake.toJson().contains("width") && !lake.toJson().contains("depth") &&
                      !lake.toJson().contains("followGround"),"lake persists only fill settings");
                check(basin.height(0,0)==19 && basin.height(3,2)==26,"river stops at shore without cutting through lake");
                for(int x=-11;x<=10;++x)
                    check(basin.block(x,24,0)==wb::Water && basin.block(x,25,0)==wb::Air,
                          "river meets a level lake");
                {
                    auto outlet=basin;
                    auto &stream=outlet.creation.waterNodes.back();
                    stream.width=9;stream.position.setX(-15);
                    for (int x=-20;x<=-12;++x) for (int z=-4;z<=4;++z)
                        outlet.heights.set(outlet.column(x,z),21);
                    outlet.creation.waterEdges.front().mode="auto";
                    check(outlet.rebuildCreation(error),"short low outlet builds");
                    for (int x=-15;x<=-10;++x) for (int z=-3;z<=3;++z)
                        check(outlet.block(x,24,z)==wb::Water && outlet.block(x,25,z)==wb::Air &&
                              outlet.height(x,z)<=outlet.heights[outlet.column(x,z)],"wide outlet matches lake without an embankment");
                    for(int x=-15;x<=-10;++x)
                        check(outlet.height(x,0)==19 && outlet.block(x,20,0)==wb::Water,
                              "lake outlet cuts through the submerged sill to stream depth");
                    check(outlet.height(0,0)==19 && outlet.height(3,2)==26,"preserve lake floor and island");
                    std::swap(outlet.creation.waterEdges.front().from,outlet.creation.waterEdges.front().to);
                    check(outlet.rebuildCreation(error) && outlet.block(-15,24,0)==wb::Water &&
                          outlet.height(-11,0)==19,"reversed outlet level and bed");
                    for (int width:{8,9}) {
                        auto longer=outlet;
                        auto &river=longer.creation.waterNodes.back();
                        river.position.setX(-36);
                        river.width=width;
                        for (int x=-39;x<=-12;++x) for(int z=-5;z<=5;++z)
                            longer.heights.set(longer.column(x,z),x>=-18?26:21);
                        check(longer.rebuildCreation(error),"river beyond a raised shoreline");
                        for(int x=-22;x<=-10;++x) for(int z=-2;z<=2;++z)
                            check(longer.height(x,z)==19 && longer.block(x,20,z)==wb::Water,
                                  "even and odd outlets clear the bed across the channel");
                        check(longer.height(-13,8)==26 && longer.height(3,2)==26,"dry bank and island remain");
                    }
                    // Short uphill reach. A full-width lake stamp used to
                    // overrun the node and cut a six-block step into the river.
                    for(int width:{12,13}) {
                        auto inlet=basin;
                        auto &node=inlet.creation.waterNodes.back();
                        node.width=width;node.depth=3;node.position.setX(-15);
                        inlet.creation.waterEdges.front().mode="auto";
                        inlet.creation.waterNodes.push_back({"up","Upstream",{-36,32,0},width,3,true,"minecraft:stone"});
                        inlet.creation.waterEdges.push_back({"approach","up","in","auto",0});
                        for (int x=-42;x<-10;++x) for (int z=-10;z<=10;++z)
                            inlet.heights.set(inlet.column(x,z),24+std::min(8,-x-11));
                        check(inlet.rebuildCreation(error),"high inlet builds");
                        for (int z=-2;z<=2;++z) {
                            int last=24;
                            for (int x=-11;x>=-24;--x) {
                                const auto *c=inlet.channel(inlet.column(x,z));
                                check(c && c->level>=last && c->level<=last+1 && c->curtain==c->level,
                                      "a short inlet has no upstream lake pit or false falls");
                                last=c->level;
                            }
                            for (int x=-11;x>=-24;--x) {
                                const auto *c=inlet.channel(inlet.column(x,z));
                                check(c && c->bed>=c->level-3 && c->bed<c->level,"ramped inlet keeps a shallow bed");
                            }
                            check(inlet.height(-15,z)>=25 && inlet.height(-15,z)<28 && inlet.height(-20,z)==29,
                                  "upstream bed keeps design depth without a pit");
                        }
                        const auto original=inlet;
                        auto &edge=inlet.creation.waterEdges.front();
                        std::swap(edge.from,edge.to);
                        check(inlet.rebuildCreation(error),"reverse high inlet builds");
                        for(int x=-24;x<=-11;++x) for(int z=-2;z<=2;++z) {
                            const auto *a=inlet.channel(inlet.column(x,z)),*b=original.channel(original.column(x,z));
                            check(a && b && a->level==b->level && a->bed==b->bed,"reversing an inlet preserves graded surface and depth");
                        }
                        const auto *c=inlet.channel(inlet.column(-15,0));
                        const int bed=c->bed;
                        inlet.creation.bedEdits[{-15,0}]={c->owner,bed-2,"minecraft:sand",bed};
                        check(inlet.rebuildCreation(error) && inlet.height(-15,0)==bed-2 &&
                              inlet.block(-15,bed-2,0)==wb::Sand,"inlet ramp preserves a manual excavation and paint");
                    }
                    auto diagonal=outlet;
                    diagonal.creation.waterNodes.back().position={-18,21,-36};
                    for(int z=-40;z<=-13;++z)for(int x=-23;x<=0;++x)
                        diagonal.heights.set(diagonal.column(x,z),21);
                    check(diagonal.rebuildCreation(error),"diagonal outlet builds");
                    for(int z=-7;z>=-18;--z)
                        check(diagonal.height(qRound(z*.5),z)==19,"no sill on diagonal centreline");
                    const int i=diagonal.column(-5,-10);
                    const auto *channel=diagonal.channel(i);
                    check(channel && channel->reference==19,"new stroke references graded bed");
                    diagonal.creation.bedEdits[{-5,-10}]={channel->owner,18,"minecraft:sand",19};
                    check(diagonal.rebuildCreation(error) && diagonal.height(-5,-10)==18 &&
                          diagonal.block(-5,18,-10)==wb::Sand,"manual bed changes survive grading");
                }
                wb::CreationState copy;
                check(wb::loadCreation(wb::saveCreation(state),copy,error) && copy==state,"lake style and level round trip");
                check(wb::splitWater(basin,state,"feed","bend","more",error) && wb::waterSystems(state).size()==1,
                      "insert bend in water system");
                state.waterNodes.back().position.setZ(12);
                check(basin.rebuildCreation(error) && basin.block(qRound(state.waterNodes.back().position.x()),
                      qRound(state.waterNodes.back().position.y()),12)==wb::Water,"river goes through moved bend");
            }
            {
                auto cut=w;
                auto &river=cut.creation;
                river.waterNodes={{"r","River",{0,150,0},9,3,true,"minecraft:dirt"}};
                auto &style=river.waterNodes.front();
                style.side="minecraft:stone";style.sideWidth=2;
                style.shore="minecraft:sand";style.bank=2;style.bedLayers=2;
                cut.heights.set(cut.column(5,0),21);
                check(cut.rebuildCreation(error) && cut.height(0,0)==23 &&
                      cut.block(0,23,0)==wb::Dirt && cut.block(0,22,0)==wb::Dirt &&
                      cut.block(3,cut.height(3,0),0)==wb::Stone &&
                      cut.height(5,0)==21 && cut.block(5,21,0)==wb::Sand &&
                      cut.block(7,26,0)!=wb::Sand,"profile separates bottom, side and untouched outer terrain");
                for (const auto &[i,h]:cut.generated->heights)
                    check(h<=cut.heights[i],"a channel never fills above terrain");
                {
                    auto custom=cut;
                    wb::RiverProfile profile;
                    profile.id="profile";profile.name="Gravel";profile.width=9;profile.depth=5;
                    profile.depths={5,4,2,2,1};profile.bedLayers=2;profile.side="minecraft:stone";
                    profile.paint={{16,"minecraft:sand"},{17,"minecraft:stone"}};
                    custom.creation.riverProfiles.push_back(profile);
                    auto &channel=custom.creation.waterNodes.front();
                    channel.useProfile=true;channel.profileId=profile.id;
                    check(custom.rebuildCreation(error) && custom.height(0,0)==21 &&
                          custom.block(1,22,0)==wb::Sand && custom.block(-1,21,0)==wb::Stone &&
                          custom.height(-2,0)==24,"custom mirrored section with a painted sublayer");
                    wb::CreationState saved;
                    check(wb::loadCreation(wb::saveCreation(custom.creation),saved,error) && saved==custom.creation,
                          "river section round trip");
                    custom.creation.riverProfiles.clear();
                    check(!custom.rebuildCreation(error),"reject missing profile");
                }
                auto hit=cut.raycast({.5f,60,.5f},{0,-1,0},100,true);
                wb::TerrainStroke brush(cut,"terrain-foundation");
                check(brush.stamp(hit,0,1,1,wb::Stone,true),"deepen terrain-relative bed");
                brush.finish("brush");
                cut.heights.fill(31);
                style.depth=5;style.bed="minecraft:sand";
                check(cut.rebuildCreation(error) && cut.height(0,0)==25 &&
                      cut.block(0,25,0)==wb::Sand,"brush follows elevation and depth without pinning materials");
                wb::CreationState roundTrip;
                check(wb::loadCreation(wb::saveCreation(river),roundTrip,error) && roundTrip==river,
                      "profile and relative bed edits persist");
            }
            auto &s=w.creation;
            s.waterNodes={{"a","Source",{-36,34,0},11,4,true,"minecraft:stone"},
                          {"b","Lake",{36,16,0},18,5,true,"minecraft:sand"}};
            s.waterEdges={{"flow","a","b","falls",0,40}};
            auto pair=s;
            pair.waterEdges.clear();
            pair.waterNodes.back().position.setX(6000);
            check(wb::waterFootprint(pair,QRect(2200,0,20,20)).isEmpty(),
                  "dry land between unrelated lakes requires no channel rebuild");
            auto changed=pair;
            changed.waterNodes.front().depth+=1;
            const auto impact=wb::waterFootprint(changed,{},&pair);
            check(impact.contains(-36,0) && !impact.contains(6000,0) &&
                  wb::waterFootprint(s,QRect(-1,0,2,1)).contains(36,0),
                  "refresh the edited lake and both ends of affected rivers only");
            // A real plateau supplies the lip. No artificial elevation under the river.
            for(int z=-64;z<64;++z) for(int x=-64;x<64;++x)
                w.heights.set(w.column(x,z),x<22?34:16);
            check(w.rebuildCreation(error),"waterfall builds");
            check(w.height(-36,0)==30 && w.block(-36,30,0)==wb::Stone && w.block(-36,34,0)==wb::Water &&
                  w.block(-36,35,0)==wb::Air && w.height(36,0)==11 && w.block(36,11,0)==wb::Sand,
                  "depth, material and water level at both endpoints");
            int fall=0;
            for(int x=-36;x<=36;++x) {
                const int bottom=w.height(x,0);
                check(w.block(x,bottom+1,0)==wb::Water,"continuous riverbed");
                if(bottom<16 && w.block(x,34,0)==wb::Water)fall=x;
            }
            check(fall>=-9 && fall<=-5,"vertical curtain at forty percent");
            {
                auto lower=w;
                const auto *lip=lower.channel(lower.column(fall,0));
                check(lip && lip->level==16 && lip->curtain==34,"fall lip separates water level and spray");
                wb::TerrainStroke stroke(lower,"terrain-foundation");
                auto point=lower.raycast({float(fall)+.5f,50,.5f},{0,-1,0},64,true);
                check(stroke.stamp(point,0,1,1,wb::Sand,true),"dig under waterfall");
                stroke.finish("lower");
                check(lower.rebuildCreation(error) && lower.height(fall,0)==point.y-1 &&
                      lower.channel(lower.column(fall,0))->level==16 && lower.block(fall,34,0)==wb::Water,
                      "digging below falls keeps downstream level and curtain");
            }
            for (int tool : {0,1,5}) {
                auto copy=w;
                wb::TerrainStroke brush(copy,"terrain-foundation");
                const auto hit=copy.raycast({float(fall)-.5f,50,.5f},{0,-1,0},64,true);
                for(int pass=0;pass<6;++pass) brush.stamp(hit,tool,16,4,wb::Stone,false);
                auto intact=[&] {
                    for(int dx=-16;dx<=15;++dx)
                        if(copy.block(fall+dx,dx<0?34:16,0)!=wb::Water) return false;
                    for(int z=-2;z<=2;++z) {
                        if(copy.height(fall-1,z)>=34 || copy.height(fall,z)>=16) return false;
                        for(int y=16;y<=34;++y)
                            if(copy.block(fall,y,z)!=wb::Water) return false;
                    }
                    return true;
                };
                check(intact(),"waterfall remains continuous in the brush preview");
                if(tool==5) check(copy.height(fall,0)==w.height(fall,0),"smoothing ignores opposite cliff");
                brush.finish("edit across falls");
                check(copy.rebuildCreation(error) && intact(),"waterfall survives committed brush");
            }
            {
                auto damaged=w;
                damaged.creation.bedEdits.insert({fall,0},{"flow",28,{}});
                damaged.creation.bedEdits.insert({fall-1,0},{"flow",36,{}});
                check(damaged.rebuildCreation(error) && damaged.block(fall,34,0)==wb::Water &&
                      damaged.block(fall,16,0)==wb::Water && damaged.block(fall-1,34,0)==wb::Water,
                      "rebuild repairs old submerged waterfall edits");
            }
            const auto exact=wb::buildChunkMesh(w,-3,0,1,false,false,true);
            check(std::any_of(exact->water.begin(),exact->water.end(),[](auto v){
                return v.ny>.5 && v.y==34.875f && std::abs(v.a*64-4)<.001;
            }),"high river encodes its actual depth above the global sea");
            const auto tile=wb::planSurfaceTiles(w).front();
            const auto surfaces=wb::surfaceMaterials(w);
            auto distant=wb::buildSurfaceMesh(w,tile,surfaces,2);
            check(std::any_of(distant->water.begin(),distant->water.end(),[](auto v){
                return v.ny>.5 && v.y==34.875f && v.x<0;
            }) && std::any_of(distant->water.begin(),distant->water.end(),[](auto v){
                return v.nx>.5 && v.x>-10 && v.x<0 && v.y==34.875f;
            }),"distant river and waterfall face");
            distant=wb::buildSurfaceMesh(w,tile,surfaces,3,.5f,nullptr,QRect(-64,-64,128,128));
            check(distant->water.empty(),"far river excluded under near voxels");
            const auto original=w.generated->heights;
            wb::CreationState restored;
            check(wb::loadCreation(wb::saveCreation(s),restored,error) && restored==s,"water channel round trip");
            s.waterEdges.front().fallAt=75;
            check(w.rebuildCreation(error) && w.height(0,0)>20,"moving waterfall changes cliff");
            std::swap(s.waterEdges.front().from,s.waterEdges.front().to);
            s.waterEdges.front().fallAt=40;
            check(w.rebuildCreation(error) && w.generated->heights==original,"water flows downhill in both drag directions");
            check(w.height(-36,6)==34 && w.height(-36,9)==34 && w.height(-36,14)==34,
                  "banks retain original hillside");
            s.waterNodes.front().position.setY(120);
            check(w.rebuildCreation(error) && w.generated->heights==original,"source Y cannot raise a channel");
            s.waterEdges.push_back({"duplicate","a","b"});
            check(!w.rebuildCreation(error) && w.generated->heights==original,"reject repeated connection atomically");
            s.waterEdges.clear();
            check(w.rebuildCreation(error) && w.height(0,0)==34 && w.block(0,35,0)==wb::Air,"disconnect restores natural ground");
            w.heights.fill(26);
            check(w.rebuildCreation(error) && w.height(-36,0)==22,"source follows unmodified terrain");
            s.waterNodes.front().enabled=false;
            check(w.rebuildCreation(error) && w.height(-36,0)==26,"hidden source removes excavated basin");
            s.waterNodes.front().enabled=true;
            s.waterEdges={{"natural","a","b","auto",0,50}};
            for(int z=-64;z<64;++z) for(int x=-64;x<0;++x)w.heights.set(w.column(x,z),48);
            check(w.rebuildCreation(error) && w.block(-6,48,0)==wb::Water && w.block(6,48,0)==wb::Air &&
                  w.block(6,26,0)==wb::Water,"auto cliff places fall at terrain step");
            s.waterEdges.front().mode="falls";
            w.heights.fill(26);
            check(w.rebuildCreation(error) && w.block(0,26,0)==wb::Water,"flattening a cliff leaves a usable channel");
            s.waterEdges.front().mode="river";
            for (int width : {2,3,4,12}) {
                for (auto &node : s.waterNodes) node.width=width;
                check(w.rebuildCreation(error),"narrow channel builds");
                int span=0;
                for (int z=-12;z<=12;++z) span+=w.block(0,26,z)==wb::Water;
                check(span==width,"straight channel keeps odd and even widths");
            }
            s.waterEdges.front().meander=100;
            check(w.rebuildCreation(error),"meandering level channel");
            const auto meanders=w.generated->heights;
            std::swap(s.waterEdges.front().from,s.waterEdges.front().to);
            check(w.rebuildCreation(error) && w.generated->heights==meanders,
                  "level channel follows the same course regardless of drag direction");
        }
        {
            wb::PcgGraph body;
            body.id="shape";body.nodes={{"offset","add",{{"b",.2}}},{"limit","clamp",{{"min",0},{"max",1}}}};
            body.connections={{"offset","value","limit","value"}};
            auto def=body.toJson();
            def["terrain"]=false;def["result"]="limit";
            def["inputs"]=QJsonArray{QJsonObject{{"node","offset"},{"port","a"},{"key","in0"}}};
            def["fields"]=QJsonArray{QJsonObject{{"node","offset"},{"param","b"},{"key","m0"}}};
            check(wb::checkMacro(def,error),"portable macro definition");
            wb::PcgGraph g;g.id="g";g.nodes={{"source","constant",{{"value",.3}}},
                {"nested","macro",{{"definition",def},{"m0",.4}}},{"out","output_surface",{}}};
            g.connections={{"source","value","nested","in0"},{"nested","value","out","value"}};
            wb::PcgPlan plan;
            check(wb::compileGraph(g,plan,error) && std::abs(plan.evaluate({})-.7)<1e-6,
                  "external wire and exposed field evaluate inside macro");
            auto expanded=g.toJson();
            check(wb::expandMacros(expanded,false,error,"nested") && expanded["nodes"].toArray().size()==4,"expand graph");
            wb::PcgGraph unpacked;
            check(wb::PcgGraph::fromJson(expanded,unpacked,error) && std::abs(unpacked.evaluate(1,1,1,1,1)-.7)<1e-6,
                  "unpack preserves value and external wires");
            auto bad=def;
            bad["result"]="missing";
            check(!wb::checkMacro(bad,error),"reject missing exit");
            auto outer=def;
            outer["nodes"]=QJsonArray{
                QJsonObject{{"id","inner"},{"type","macro"},{"parameters",QJsonObject{{"definition",def},{"m0",.12}}}},
                QJsonObject{{"id","limit"},{"type","multiply"},{"parameters",QJsonObject{{"b",.5}}}}};
            outer["inputs"]=QJsonArray{QJsonObject{{"key","in0"},{"node","inner"},{"port","in0"}}};
            outer["connections"]=QJsonArray{QJsonObject{{"fromNode","inner"},{"fromPort","value"},{"toNode","limit"},{"toPort","a"}}};
            outer["fields"]=QJsonArray{QJsonObject{{"node","inner"},{"param","m0"},{"key","m0"}}};
            check(wb::checkMacro(outer,error),"a macro can itself expose another macro");
            g.nodes[1].parameters["definition"]=outer;
            g.nodes[1].parameters["m0"]=.4;
            wb::PcgGraph nested;
            check(wb::PcgGraph::fromJson(g.toJson(),nested,error) &&
                  std::abs(nested.evaluate(0,0,0,0,0)-.35)<.00001,"nested binding and connection reach the inner field");
            auto opened=nested.toJson();
            check(wb::expandMacros(opened,false,error,"nested") && opened["nodes"].toArray().at(1)["type"]=="macro" &&
                  wb::expandMacros(opened,false,error) && opened["nodes"].toArray().size()==5,
                  "open one level for editing, flatten all levels for evaluation");
            def["terrain"]=true;
            def["nodes"]=QJsonArray{QJsonObject{{"id","offset"},{"type","levels"},{"parameters",QJsonObject{
                {"inMin",0},{"inMax",1},{"outMin",0},{"outMax",.75}}}}};
            def["connections"]=QJsonArray{};def["inputs"]=QJsonArray{QJsonObject{{"node","offset"},{"port","value"},{"key","in0"}}};
            def["fields"]=QJsonArray{QJsonObject{{"node","offset"},{"param","outMax"},{"key","m0"}}};
            def["result"]="offset";
            g.nodes[1].parameters={{"definition",def},{"m0",.5}};
            g.nodes[2].type="output_height";
            wb::TerrainInstance t;
            std::atomic_bool stop{false};
            check(wb::checkMacro(def,error) && wb::bakeTerrain(t,g.toJson(),error,stop,64) &&
                  std::abs(t.image->sample(.5,.5)-.15)<.001,"terrain macro in final bake");
        }
        wb::StructureAsset decoded;
        check(wb::StructureAsset::fromJson(valid, decoded, error), "valid coordinates accepted");
        for (const auto &key : {"x", "y", "z"}) {
            for (const auto &value : QJsonArray{"invalid", 1.5, true, QJsonValue(), -1, 4, 1e20}) {
                auto bad = valid;
                auto blocks = bad["blocks"].toArray();
                auto block = blocks[0].toObject(); block[key] = value;
                blocks[0] = block; bad["blocks"] = blocks;
                check(!wb::StructureAsset::fromJson(bad, decoded, error), "malformed block coordinate rejected");
            }
        }
        for (const auto &key : {"width", "height", "depth", "groundBlend"}) {
            auto bad = valid; bad[key] = "invalid";
            check(!wb::StructureAsset::fromJson(bad, decoded, error), "non-numeric dimension rejected");
        }
        wb::CaveMarker marker;
        marker.id = "marker"; marker.assetId = asset.id; marker.kind = "portal";
        marker.position = marker.end = {2, 2, 2};
        auto json = marker.toJson(); json["end"] = QJsonArray{1, "invalid", 1};
        wb::CaveMarker parsed;
        check(!wb::CaveMarker::fromJson(json, parsed, error), "malformed cave endpoint rejected");
        json.remove("end");
        check(wb::CaveMarker::fromJson(json, parsed, error) && parsed.end == marker.position,
              "legacy missing endpoint retains position");
        wb::StructureAsset large;
        large.width = large.depth = 512; large.height = 61;
        int checkpoints = 0;
        const auto cancelled = wb::analyzeAssetCave(large, {}, [&] { return ++checkpoints < 3; });
        check(cancelled.cancelled && cancelled.labels.empty() && !cancelled.valid,
              "large cave analysis cancels without publishing partial labels");
        for (int side : {-1, 1}) {
            auto world = wb::World::create(wb::WorldOptions{32, 1, -60, 10, 0, true});
            auto generated = std::make_shared<wb::GeneratedCreation>(32, 32);
            const int coordinate = side < 0 ? -15 : 1, selected = side < 0 ? -16 : 0;
            const auto entity = wb::nbtText("id", "minecraft:armor_stand") +
                                wb::nbtVector("Pos", {float(coordinate), 12, float(coordinate)}) + QByteArray(1, '\0');
            generated->entities.push_back({{float(coordinate), 12, float(coordinate)}, entity});
            // An entity in the adjacent chunk must remain excluded.
            generated->entities.push_back({{float(side < 0 ? 1 : -1), 12, float(coordinate)},
                                          wb::nbtText("id", "minecraft:pig") + QByteArray(1, '\0')});
            world.generated = generated;
            auto partial = wb::exportMinecraft(world, temp.filePath(QString("partial%1").arg(side)),
                                                nullptr, {}, QRect(selected, selected, 1, 1));
            auto aligned = wb::exportMinecraft(world, temp.filePath(QString("aligned%1").arg(side)),
                                                nullptr, {}, QRect(selected, selected, 16, 16));
            check(partial.ok && aligned.ok && partial.chunks == 1 && aligned.chunks == 1,
                  "partial and aligned selections export the same chunk");
            const int c = side < 0 ? -1 : 0;
            auto raw = entityChunk(partial.path, c, c);
            check(raw == entityChunk(aligned.path, c, c) && raw.contains("minecraft:armor_stand") &&
                      !raw.contains("minecraft:pig"), "entities match effective chunk bounds");
        }
        std::cout << "PASS " << checks << " stability core checks\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "FAIL after " << checks << " stability checks: " << e.what() << '\n';
        return 1;
    }
}
