#pragma once
#include "core/World.h"
#include <stdexcept>

inline void scatterModelChecks() {
    using namespace wb;
    auto require=[](bool ok,const char *why){if(!ok)throw std::runtime_error(why);};
    QString error;
    WorldOptions options;
    options.width=options.depth=256;
    options.baseHeight=10;options.seaLevel=-20;options.flat=true;
    auto world=World::create(options);
    for(auto id:{"first","last"}) {
        StructureAsset asset;
        asset.id=asset.name=id;asset.category="open";
        asset.width=asset.depth=asset.height=1;
        asset.blocks.push_back({0,0,0,"minecraft:stone"});
        world.creation.assets.push_back(asset);
    }
    PcgGraph graph;
    graph.id=graph.name="patches";
    QJsonArray alternatives{QJsonObject{{"block","minecraft:sand"},{"weight",1}},
                            QJsonObject{{"block","minecraft:gravel"},{"weight",0}}};
    QJsonArray assets{QJsonObject{{"id","first"},{"weight",1}},QJsonObject{{"id","last"},{"weight",1}}};
    graph.nodes={{"x","world_x",{}},{"east","compare",{{"threshold",0}}},
        {"depth","constant",{{"value",.5}}},
        {"paint","output_surface",{{"depth",6},{"baseWeight",1},{"block","minecraft:stone"},
                                  {"under","minecraft:dirt"},{"alternatives",alternatives}}},
        {"trees","output_scatter",{{"density",1},{"spacing",8},{"jitter",0},{"assets",assets}}}};
    graph.connections={{"x","value","east","value"},{"east","value","paint","t"},
                       {"depth","value","paint","b"},{"east","value","trees","t"}};
    world.creation.graphs.push_back(graph);
    PcgVolume volume;
    volume.id=volume.name="area";volume.graphId=graph.id;
    volume.min={-48,0,-48};volume.max={48,25,48};
    volume.seed=123;volume.transition=0;
    world.creation.volumes.push_back(volume);
    auto build=[&](QRect area=QRect{}) {
        error.clear();
        if(!world.rebuildCreation(error,{},false,false,area))throw std::runtime_error(error.toStdString());
    };
    build();
    const auto first=world.generated;
    require(first && first->materialRuns && !first->materialRuns->empty(),"expected material paint");
    auto west=world.block(-11,10,0),east=world.block(11,10,0);
    require(west!=east,"surface selector changes blocks");
    for(auto &run:*first->materialRuns) {
        require(run.depth==3,"thickness input scales depth");
        if(run.x!=0)require(run.surface==(run.x<0?west:east),"field selects matching layer");
    }
    require(first->scatterPoints.size()==144,"one point at each 8-block center");
    for(auto &p:first->scatterPoints)
        require((int(p.x())+48)%8==4 && (int(p.z())+48)%8==4,"zero jitter anchored across negative coordinates");
    require(!first->objects.empty(),"asset selector produces objects");
    for(auto &object:first->objects)
        require(object.placement.assetId==(object.placement.position.x()<0?"first":"last"),"selector controls asset variant");
    auto &recipe=world.creation.graphs.front();
    auto &surface=recipe.nodes[3].parameters;
    auto &scatter=recipe.nodes[4].parameters;
    recipe.connections.erase(recipe.connections.begin()+1);
    surface["patchSize"]=18;
    surface["seed"]=137;
    scatter["jitter"]=1;
    scatter["seed"]=4;
    scatter["patchSize"]=16;
    scatter["patchStrength"]=1;
    build();
    const auto patched=world.generated;
    require(!patched->scatterPoints.empty() && patched->scatterPoints.size()<144,"patch field modulates occupancy");
    build(QRect(-11,-7,20,24));
    require(world.generated->cells==patched->cells && world.generated->scatterPoints==patched->scatterPoints,
            "partial vs full rebuild across grid origin");
    build();
    require(world.generated->cells==patched->cells && world.generated->scatterPoints==patched->scatterPoints,
            "repeat generation is deterministic");
    scatter["seed"]=5;
    build();
    require(world.generated->scatterPoints!=patched->scatterPoints,"independent scatter seed");
    scatter["jitter"]=1.1;
    PcgPlan plan;
    require(!compileGraph(recipe,plan,error)&&!error.isEmpty(),"reject invalid jitter");
    scatter.remove("jitter");
    surface["baseWeight"]=-1;
    require(!compileGraph(recipe,plan,error),"reject negative base contribution");
    surface["baseWeight"]=1;
    surface["biome"]=1;
    scatter["density"]=0;
    build();
    require(!world.generated->paint.empty()&&world.generated->scatterPoints.empty(),"dense tile mode and zero density");
    for(int z=-47;z<48;++z)for(int x=-47;x<48;++x) {
        auto key=world.key(x,10,z);
        require(patched->cells.contains(key)&&world.block(x,10,z)==patched->cells.at(key),
                "sparse and tiled material choices agree");
    }
}
