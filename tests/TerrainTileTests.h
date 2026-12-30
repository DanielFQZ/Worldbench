#pragma once
#include "core/Project.h"
#include "core/SceneSurface.h"
#include <QJsonArray>

inline void terrainTileChecks(auto check,const QString &temp) {
    using namespace wb;
    QString error;
    std::atomic_bool stop=false;
    TerrainInstance src;
    src.id="ridge";src.name="Ridge";src.x=-64;src.z=-48;
    src.sampleX=71;src.sampleZ=-155;src.width=128;src.depth=97;
    src.blend=1;src.feather=7;src.opacity=84;src.low=4;src.high=149;
    auto pixels=std::make_shared<HeightmapData>();
    pixels->width=2;pixels->depth=2;pixels->values={50000,64000,56000,65535};
    pixels->buildBounds();src.mask=src.image=src.original=pixels;
    PcgGraph graph;
    graph.id=src.id;
    graph.nodes={{"bed","perlin",{{"scale",24},{"seed",132}}},
                 {"wash","erode",{{"iterations",3},{"featureScale",8}}},
                 {"fall","weather",{{"iterations",5}}},
                 {"tone","palette",{{"component",1}}},{"snow","snow_world_v1",{}},
                 {"power","constant",{{"value",.8}}}};
    graph.connections={{"bed","value","wash","value"},{"wash","value","fall","value"},
                       {"fall","value","tone","value"},{"fall","value","snow","value"}};
    auto output=[&](QString name,QString from,QString port="value") {
        graph.nodes.push_back({name,"output_"+name,{}});
        graph.connections.push_back({from,port,name,"value"});
    };
    output("height","fall");output("albedo","tone");output("coverage","power");
    output("region","bed");output("wetness","wash","field1");
    output("erosion","wash","field2");output("sediment","wash","field3");
    output("rockiness","fall","field2");output("riverbank","wash");
    output("snow_depth","snow","depth");output("snow_cover","snow","cover");
    output("wear_mask","wash","field6");output("deposit_mask","wash","field7");
    output("talus_mask","fall","field3");output("grass_weight","bed");
    output("scree_weight","wash");output("rock_weight","fall");
    output("named_mask","power");graph.nodes.back().parameters["maskName"]="Zone";
    check(bakeTerrain(src,graph.toJson(),error,stop,65),"bake erosion, scree, snow, RGB and masks");
    auto world=World::create({128,42,-60,8,0,true,96});
    world.heights.instances={src};
    PcgGraph paint;
    paint.id="paint";paint.surfaceMaterial=true;
    paint.nodes={{"input","scene_color",{}},{"map","color_blocks",{}},
                 {"zone","named_mask",{{"maskName","Zone"}}},
                 {"out","output_surface",{{"block","minecraft:stone"},{"threshold",.08}}}};
    paint.connections={{"input","value","map","value"},{"map","value","out","t"},
                       {"zone","value","out","value"}};
    PcgVolume layer;
    layer.id="sides";layer.graphId=paint.id;layer.sourceId=src.id;layer.scope="terrain";layer.transition=4;
    world.creation.graphs={paint};world.creation.volumes={layer};
    if(!world.rebuildCreation(error))throw std::runtime_error(error.toStdString());
    check(world.generated->paint.size()==4,"source materials span four pages");
    auto equivalent=[&](const World &whole,const World &tiled) {
        const auto &a=whole.heights.instances,&b=tiled.heights.instances;
        for(int z=-48;z<48;++z)for(int x=-64;x<64;++x) {
            if(whole.height(x,z)!=tiled.height(x,z) ||
               terrainChannelsAt(a,x,z,src.id)!=terrainChannelsAt(b,x,z,src.id) ||
               regionAt(a,x,z,src.id)!=regionAt(b,x,z,src.id))return false;
            PcgSample l{},r{};
            l.x=r.x=x;l.z=r.z=z;
            sampleAlbedo(whole,l,src.id);sampleAlbedo(tiled,r,src.id);
            if(l.albedo!=r.albedo || l.contribution!=r.contribution)return false;
        }
        if(whole.generated->paint.size()!=tiled.generated->paint.size())return false;
        for(const auto &[key,p]:whole.generated->paint) {
            const auto &q=tiled.generated->paint.at(key);
            if(q->heads!=p->heads || q->layers!=p->layers || q->baseColors!=p->baseColors)return false;
        }
        return true;
    };
    for(auto [nx,nz]:{std::pair{2,1},std::pair{1,2},std::pair{2,2}}) {
        auto sliced=world;
        auto &parts=sliced.heights.instances;
        check(splitTerrain(parts,src.id,nx,nz,world.seaLevel,error) && int(parts.size())==nx*nz,
              "create linked X, Z or four-way views");
        check(parts.front().id==src.id && terrainMemoryBytes(parts)==terrainMemoryBytes({src}) &&
              parts.back().rasters()==src.rasters() && parts.back().gridSize()==src.gridSize() &&
              parts.back().sampling(12)==src.sampling(12),"one grid, no duplicated raster storage");
        check(sliced.rebuildCreation(error) && equivalent(world,sliced),"all channels and source-bound paint survive odd/even cuts");
        const auto prior=parts;
        check(!splitTerrain(parts,src.id,2,1,12,error) && parts==prior,"reject nested split atomically");
        check(!publishTerrainTiles(parts,parts.back(),error) && parts==prior,"followers cannot replace the source");
        std::swap(parts.front(),parts.back());
        check(!validateTerrain(parts,error),"reject reordered linked tiles");
        parts=prior;parts.back().x++;
        check(!validateTerrain(parts,error),"reject independent tile translations");
        parts=prior;parts.pop_back();
        check(!validateTerrain(parts,error),"reject missing tile");
        parts=prior;
        if(nx*nz==4) {
            graph.nodes[0].parameters["seed"]=451;
            parts.front().draft=graph.toJson();
            const auto file=temp+"/domain.wbench";
            World loaded;
            check(saveProject(file,sliced,error) && loadProject(file,loaded,error) && loaded.heights.instances==parts,
                  "persist common domain and only the leader draft");
            parts=loaded.heights.instances;
            check(parts.front().rasters()==parts.back().rasters(),"loaded tiles share raster identity");
            auto baked=parts.front();
            stop=true;
            check(!bakeTerrain(baked,baked.draft,error,stop,97) && baked==parts.front(),"cancel preserves tile group");
            stop=false;
            const auto next=baked.draft;
            check(bakeTerrain(baked,next,error,stop,97) && publishTerrainTiles(parts,baked,error) &&
                  parts.back().rasters()==baked.rasters() && !parts.back().scalePending(12),
                  "rebuild once and publish linked outputs atomically");
            check(bakeTerrain(world.heights.instances.front(),next,error,stop,97) &&
                  world.rebuildCreation(error) && sliced.rebuildCreation(error) && equivalent(world,sliced),
                  "linked rebuild equals an unsplit build at a different resolution");
        }
        check(mergeTerrainTiles(parts,parts.back().id,error) && parts==world.heights.instances,
              "merge from a follower restores the source and retains edits");
    }
    auto copy=world.heights.instances;
    copy.front().rotationY=20;
    check(!splitTerrain(copy,src.id,2,1,12,error) && copy.size()==1,"no implicit rotated crop");
    copy.front().rotationY=0;copy.front().edits=std::make_shared<TerrainEdits>(128,97);
    check(!splitTerrain(copy,src.id,2,1,12,error) && copy.front().edits,"never drop local brush records");
    TerrainInstance imported;
    imported.id=imported.name="imported";
    imported.image=pixels;
    copy={imported};
    check(splitTerrain(copy,imported.id,2,1,12,error),"tile a raw import without a baked signature");
    auto data=saveTerrain(copy);
    std::vector<TerrainInstance> loaded;
    check(loadTerrain(data,loaded,error) && loaded==copy && loaded.front().builtScale.isEmpty(),
          "inline tile storage with an empty old sampling signature");
    auto entries=data["instances"].toArray();
    auto leader=entries.first().toObject();
    auto scale=leader["builtScale"].toObject();
    auto tile=scale["domainTile"].toObject();
    tile["columns"]=0;
    scale["domainTile"]=tile;
    leader["builtScale"]=scale;
    entries[0]=leader;
    data["instances"]=entries;
    check(!loadTerrain(data,loaded,error) && loaded==copy,"invalid tile grid never replaces an open project");
    check(mergeTerrainTiles(copy,imported.id,error) && saveTerrain(copy)==saveTerrain({imported}),
          "merge restores legacy serialization exactly");
}
