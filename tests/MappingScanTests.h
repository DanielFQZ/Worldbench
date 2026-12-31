#pragma once
#include "core/MappingScan.h"
#include <stdexcept>

inline void runMappingScanTests() {
    using namespace wb;
    auto check=[](bool ok,const char *message) {
        if(!ok)throw std::runtime_error(message);
    };
    std::atomic_bool stop=false;
    auto w=World::create(WorldOptions{64,123,-60,24,0,true,32});
    auto scan=[&](const QString &kind,const QString &id={},const QJsonArray &rows={},int limit=256) {
        return scanMappingColors(w,kind,id,rows,limit,stop);
    };
    check(!canScanMappingColors(w,"scene",{}) && !scan("scene").error.isEmpty(),
          "block defaults must not become continuous colours");
    auto plane=[](int width,std::initializer_list<uint16_t> values) {
        auto p=std::make_shared<HeightmapData>();
        p->width=width;p->depth=int(values.size())/width;
        p->values=values;
        return p;
    };
    TerrainInstance t;
    t.id="island";t.name="Island";t.libraryOnly=true;
    t.image=plane(3,{0,0,0,0,0,0});
    t.material[6]=plane(3,{0,65535,0,0,0,65535});
    t.material[7]=plane(3,{0,0,65535,0,0,65535});
    t.material[8]=plane(3,{0,0,0,65535,65535,65535});
    t.coverage=plane(3,{1,1,0,1,1,1});
    t.mask=plane(2,{65535,65535,65535,0});
    w.heights.instances={t};
    check(canScanMappingColors(w,"terrain",t.id) && !canScanMappingColors(w,"terrain","missing") &&
          !canScanMappingColors(w,"scene",{}),"unplaced library terrain has its own RGB source");
    auto r=scan("terrain",t.id);
    check(r.error.isEmpty() && r.distinct==3 && r.samples==4 && r.colors.size()==3 &&
          r.colors.contains(0) && r.colors.contains(0xff0000) && r.colors.first().toInt()==0x0000ff,
          "read native grid, preserve black and respect two independent mask resolutions");
    check(scan("terrain",t.id,{QJsonObject{{"color",0xff0000}},0x0000fe}).colors==QJsonArray{0},
          "suppress nearby and exact matches to existing targets");
    check(scan("terrain",t.id,{},1).colors==QJsonArray{0xff},"dominant colour survives a one-row budget");
    QJsonArray full;
    while(full.size()<255)full.append(QJsonObject{});
    check(scan("terrain",t.id,full).colors.size()==1,"preserve room for all existing rows");
    full.append(0);
    check(scan("terrain",t.id,full).colors.isEmpty(),"never overfill the mapping");
    w.heights.instances[0].material[8]=plane(2,{1,2,3,4});
    check(!canScanMappingColors(w,"terrain",t.id) && !scan("terrain",t.id).error.isEmpty(),
          "mismatched RGB planes cannot be read");
    t.mask.reset();t.coverage.reset();t.libraryOnly=false;
    t.x=w.originX;t.z=w.originZ;t.width=3;t.depth=2;t.feather=0;
    w.heights.instances={t};
    auto paint=std::make_shared<GeneratedCreation>(w.width,w.depth);
    auto page=std::make_shared<GeneratedCreation::PaintTile>();
    paint->paint[0]=page;
    page->baseColors.resize(4096);
    page->baseColors[1]=qRgb(0,0,0);
    page->baseColors[4]=qRgb(54,28,73);
    w.generated=paint;
    r=scan("scene");
    check(r.samples==7 && r.distinct==5 && !r.colors.contains(0xff0000) &&
          r.colors.contains(0) && r.colors.contains(0x361c49),
          "winning continuous input takes precedence, then sample transformed terrain");
    w.heights.instances[0].enabled=false;
    check(scan("scene").samples==2,"disabled terrain cannot leak into scene sampling");
    w.heights.instances.clear();
    w.generated.reset();
    QString error;
    auto part=[](const char *id,int x) {
        return QJsonObject{{"id",id},{"x",x},{"z",-16},{"width",16},{"depth",32}};
    };
    check(w.applyLayout({{"regions",QJsonArray{part("west",-32),part("east",16)}}},error),
          "sparse scan fixture");
    PcgGraph graph;
    graph.id="paint";graph.surfaceMaterial=true;
    graph.nodes={{"red","rgb_join",{{"a",1}}},{"mapping","color_blocks",{}},
                 {"out","output_surface",{{"block","minecraft:stone"}}}};
    graph.connections={{"red","value","mapping","value"}};
    w.creation.graphs={graph};
    check(!canScanMappingColors(w,"graph","paint") && !scan("graph","paint").error.isEmpty(),
          "unconnected colour branch is not an output");
    graph.connections.push_back({"mapping","value","out","t"});
    w.creation.graphs={graph};
    const auto original=w.generated;
    const auto creation=w.creation;
    const auto palette=w.palette.size();
    r=scan("graph","paint");
    if(!r.error.isEmpty())throw std::runtime_error(r.error.toStdString());
    check(canScanMappingColors(w,"graph","paint") && r.colors==QJsonArray{0xff0000} &&
          r.samples==1024 && r.distinct==1,"actual graph result over disjoint partitions");
    check(w.generated==original && creation==w.creation && w.palette.size()==palette,
          "scan must leave generation, graph instances and block palette untouched");
    PcgVolume v;
    v.id="local";v.graphId=graph.id;v.transition=0;
    v.min={-32,0,-16};v.max={-16,100,16};
    w.creation.volumes={v};
    check(scan("graph","paint").samples==512,"bound graph respects actual placement");
    auto narrow=v;
    narrow.id="template";narrow.max.setZ(0);
    w.creation.pcgAssets.push_back({"saved-area","Saved area",narrow});
    const auto range=scan("graph","saved-area");
    if(!range.error.isEmpty())throw std::runtime_error(range.error.toStdString());
    check(range.samples==256 && scan("graph","paint").samples==512,
          "saved material range ignores unrelated placements of its graph");
    w.creation.pcgAssets.clear();
    auto &pending=w.creation.graphs[0].nodes[1].parameters;
    pending={{"paletteGroup",6},{"candidates",QJsonArray{QJsonObject{{"block",""},{"color",0xff}}}}};
    check(scan("graph","paint").colors==QJsonArray{0xff0000} &&
          pending["candidates"].toArray().first().toObject()["block"].toString().isEmpty(),
          "bootstrap from the input of a pending mapping without altering the graph");
    w.creation.graphs[0].nodes.push_back({"off","constant",{{"value",0}}});
    w.creation.graphs[0].connections.push_back({"off","value","mapping","t"});
    check(!scan("graph","paint").error.isEmpty(),"masked output cannot expose a hidden source");
    stop=true;
    r=scan("graph","paint");
    check(r.cancelled && r.error.isEmpty() && r.colors.isEmpty() && !r.samples && !r.distinct,
          "cancelled scan never publishes a partial table");
    stop=false;
    mapping_scan::Histogram spectrum;
    for(int i=0;i<256;++i)spectrum.add(qRgb(i,i,i));
    const auto grouped=spectrum.consolidate({},12,stop);
    check(spectrum.distinct==256 && grouped.size()==12 && grouped==spectrum.consolidate({},12,stop),
          "deterministic bounded consolidation with exact statistics");
    for(const auto &value:grouped) {
        const auto rgb=value.toInt();
        check(qRed(rgb)==qGreen(rgb) && qRed(rgb)==qBlue(rgb),"return only observed colours");
    }
    mapping_scan::Histogram nearby;
    nearby.add(0x7f7f7f);nearby.add(0x808080);
    check(nearby.distinct==2 && nearby.consolidate({},256,stop).size()==1,
          "perceptually close colours merge across adjacent bins");
}
