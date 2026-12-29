#pragma once
#include "core/MapMarkers.h"
#include "core/MinecraftExport.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QFile>

inline void checkMapMarkers(const QString &base, void (*test)(bool,const char *)) {
    using namespace wb;
    QString error;
    auto w=World::create(WorldOptions{96,7,12,24,0,true,32});
    auto layout=QJsonDocument::fromJson(R"({
        "seed64":"-9223372036854775808","outside":"vanilla",
        "regions":[
            {"id":"west","x":-48,"z":-16,"width":32,"depth":32,"unloaded":true},
            {"id":"east","x":16,"z":-16,"width":32,"depth":32}
        ],
        "markers":[
            {"id":"s","kind":"spawn","name":"start","points":[[30,2]],"yaw":-90},
            {"id":"w","kind":"place","name":"King's Port","regionId":"North_Port","subtitle":"east","points":[[17,-2],[40,-2],[40,15],[17,10]]},
            {"id":"c","kind":"region","name":"Fort","regionId":"fort","points":[[-19,4],[-46,-14]],"minY":2,"maxY":105,"priority":9},
            {"id":"b","kind":"biome","name":"snow","biome":"minecraft:snowy_plains","points":[[-48,-16],[-17,15]]},
            {"id":"p","kind":"biome","name":"start","biome":"minecraft:cherry_grove","points":[[-48,-16],[-32,-16],[-48,0]],"priority":2},
            {"id":"o","kind":"fill","name":"sea","mode":"ocean","points":[[-26,-8],[-4,-2]]},
            {"id":"v","kind":"fill","name":"empty","mode":"void","points":[[1,2],[14,14]]},
            {"id":"n","kind":"note","name":"pit","points":[[30,2]]}
        ]})").object();
    test(!layout.isEmpty() && validateMapMarkers(layout,error) && w.applyLayout(layout,error),"marker scene with disjoint partitions");
    test(validateMapSpawn(w,error),"spawn rests on safe ground");
    test(w.biomeAt(-47,-15)==34 && w.biomeAt(-20,-15)==12 &&
         w.biomeAt(-17,15)==12 && w.markedBiomeAt(16,-16)==World::Unmarked,
         "render and export agree on negative quarts, overlap priority and unmarked ground");
    const auto original=w;
    auto moved=layout;
    auto areas=moved["markers"].toArray();
    auto marker=areas.at(4).toObject();
    marker["points"]=QJsonArray{QJsonArray{18,-14},QJsonArray{22,-10}};
    areas[4]=marker;moved["markers"]=areas;
    test(w.applyLayout(moved,error) && w.biomeAt(-47,-15)==12 && w.biomeAt(16,-16)==34 &&
         w.biomeAt(23,-9)==34 && w.biomeAt(24,-9)==0 && original.biomeAt(-47,-15)==34,
         "moving a marker restores the old area and does not mutate the previous snapshot");
    areas.removeAt(4);moved["markers"]=areas;
    test(w.applyLayout(moved,error) && w.biomeAt(16,-16)==0 &&
         w.applyLayout(layout,error) && w.biomeAt(-47,-15)==34,
         "removing a marker restores the original material without replacing blocks");
    int completed=0,goal=0;
    auto result=exportMinecraft(w,base+"/marked",nullptr,[&](int i,int n){completed=i;goal=n;});
    test(result.ok && result.chunks==10 && completed==10 && goal==10,"skip unowned gaps, include explicit ocean and void");
    QFile guard(base+"/marked/WorldGuard/regions.yml");
    test(guard.open(QIODevice::ReadOnly),"WorldGuard companion export");
    const auto data=guard.readAll();
    test(data.contains("type: poly2d") && data.contains("'north_port'") && data.contains("passthrough: allow") &&
         data.contains("greeting-title: 'King''s Port\\neast'") && data.contains("min: {x: -46, y: 2, z: -14}") &&
         data.count("passthrough:")==1,"WorldGuard polygon, cuboid, quote escaping and protection");
    auto markers=layout.value("markers").toArray();
    auto replace=[&](int i,const char *field,QJsonValue value) {
        auto list=markers;
        auto mark=list.at(i).toObject();
        mark[field]=value;
        list[i]=mark;
        auto modified=layout;
        modified["markers"]=list;
        return modified;
    };
    const auto raised=replace(7,"iconHeight",1024);
    test(validateMapMarkers(replace(7,"iconHeight",0),error) && w.applyLayout(raised,error) &&
         w.layout.value("markers")==raised.value("markers") && validateMapSpawn(w,error),
         "changing the note height preserves its ground point and co-located spawn");
    test(!validateMapMarkers(replace(7,"iconHeight",-1),error) &&
         !validateMapMarkers(replace(7,"iconHeight",1025),error) &&
         !validateMapMarkers(replace(7,"iconHeight",1.5),error) &&
         !validateMapMarkers(replace(7,"iconHeight","12"),error),"reject malformed note heights");
    test(!validateMapMarkers(replace(2,"regionId","NORTH_port"),error),"WorldGuard IDs are case insensitive");
    test(!validateMapMarkers(replace(1,"regionId","__global__"),error),"reserved global region rejected");
    test(!validateMapMarkers(replace(1,"greeting","hello\n  owners:"),error),"multiline flag rejected");
    test(!validateMapMarkers(replace(4,"biome","minecraft:imaginary"),error),"unknown biome rejected");
    test(!validateMapMarkers(replace(1,"points",QJsonArray{QJsonArray{0,0},QJsonArray{10,10},QJsonArray{0,10},QJsonArray{10,0}}),error),"crossed polygon rejected");
    test(!validateMapMarkers(replace(1,"priority",0.25),error),"fractional priority rejected");
    w.layout=replace(0,"points",QJsonArray{QJsonArray{0,0}});
    test(!validateMapSpawn(w,error),"spawn cannot be inside ungenerated hole");
    w.layout=replace(0,"points",QJsonArray{QJsonArray{4096,-512}});
    test(!exportMinecraft(w,base+"/removed-partition").ok,"full export refuses a stale spawn after cropping");
    w.layout=replace(0,"y",24);
    test(!validateMapSpawn(w,error) && !exportMinecraft(w,base+"/unsafe-spawn").ok &&
         !QFile::exists(base+"/unsafe-spawn"),"obstructed spawn cancels export atomically");
    w.layout=layout;
    w.setBlock(30,25,2,Water);
    test(!validateMapSpawn(w,error),"submerged spawn rejected");
    w.setBlock(30,25,2,Air);
    auto selection=exportMinecraft(w,base+"/marker-selection",nullptr,{},QRect(-48,-16,64,32));
    test(selection.ok && selection.chunks==6,"selection retains intersected chunks and supported fills");
    auto ocean=layout;
    ocean["outside"]="ocean";
    ocean["markers"]=QJsonArray{};
    test(w.applyLayout(ocean,error) && exportMinecraft(w,base+"/marker-ocean").ok,"ocean generator, spawn in nearest partition");
    ocean["outside"]="void";
    test(w.applyLayout(ocean,error) && exportMinecraft(w,base+"/marker-void").ok,"void generator");
    test(!exportMinecraft(w,base+"/marker-gap",nullptr,{},QRect(-16,-16,32,32)).ok,"empty selection has no valid spawn");
}
