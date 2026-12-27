#pragma once
#include "core/Project.h"
#include "core/TerrainColor.h"
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QSaveFile>
#include <iostream>

namespace gallery {
using namespace wb;
inline void run(const QString &folder) {
    if(folder.isEmpty() || QFileInfo::exists(folder) || !QDir().mkpath(folder))
        throw std::runtime_error("gallery requires a fresh folder");
    constexpr int pitch=208, edge=192,columns=10;
    const auto catalog=terrainCatalog();
    const int depth=pitch*((int(catalog.size())+columns-1)/columns);
    World world=World::create(WorldOptions{pitch*columns,4817,16,4,0,true,depth});
    world.environment.enabled=true;
    world.environment.water=true;
    QString error;
    std::atomic_bool stop{false};
    auto original=std::make_shared<HeightmapData>();
    original->width=original->depth=edge;
    QImage png(edge,edge,QImage::Format_Grayscale16);
    for(int z=0;z<edge;++z)for(int x=0;x<edge;++x) {
        const double u=(x+.5)/edge-.5,v=(z+.5)/edge-.5;
        const double peak=std::exp(-9*(u*u+v*v));
        const double ridges=std::sin(34*u+4*std::sin(8*v))*std::cos(21*v);
        auto value=quint16(65535*terrain::unit(.18+.58*peak+.10*ridges+.12*u));
        original->values.push_back(value);
        reinterpret_cast<quint16*>(png.scanLine(z))[x]=value;
    }
    original->buildBounds();
    QTemporaryDir scratch;
    const auto file=scratch.filePath("input.png");
    if(!png.save(file))throw std::runtime_error("gallery source");
    const auto token=terrain::bindBitmap(file,error,true);
    if(token.isEmpty())throw std::runtime_error(error.toStdString());
    QJsonArray records;
    int plot=0;
    // Keep the first edition's 73 numbers, then append the new devices.
    for(bool extra:{false,true})
    for(const auto &category:QStringList{"生成","塑形","侵蚀","选区","合成","输出"})for(const auto entry:catalog) {
        const auto spec=entry.toObject();
        if(spec["category"]!=category)continue;
        const QString type=spec["type"].toString();
        if(continents::extraPlot(type)!=extra)continue;
        TerrainInstance t;
        const int i=plot++;
        const auto number=QString::number(i+1).rightJustified(2,'0');
        t.id="sample-"+number;
        t.name=number+" · "+category+" · "+spec["name"].toString();
        t.x=world.originX+(i%columns)*pitch+8;t.z=world.originZ+(i/columns)*pitch+8;
        t.low=8;t.high=104;t.width=t.depth=edge;t.feather=5;t.image=t.original=original;
        continents::Graph r;r.g.id=t.id;r.g.name=t.name;
        const auto source=r.node("grayscale");
        const auto guide=r.node("linear_gradient");
        QString result,highlight,height=source;
        QJsonObject params;
        const bool terminal=type.startsWith("output_");
        if(type=="image_input")params["bitmap"]=token;
        if(type=="constant")params["value"]=.48;
        if(type=="biasgain"){params["bias"]=.3;params["gain"]=.7;}
        if(type=="weather"){params["iterations"]=15;params["talus"]=.003;}
        if(type=="erode"){params["iterations"]=8;params["strength"]=.78;}
        if(type=="blur")params["radius"]=6;
        if(type=="islands"){params["scale"]=38;params["radius"]=.17;params["warp"]=6;}
        if(type=="ring")params["ring"]=.5;
        if(type=="worldheight"){params["min"]=25;params["max"]=52;params["relative"]=0;}
        if(extra) {
            continents::extraRecipe(r,type,source,guide,height,highlight);
        } else if(type=="snow_world_v1"||type.startsWith("output_snow_")) {
            result=r.op("snow_world_v1",source,{{"lineY",52},{"fallDepth",3},{"drift",.65},{"travel",8}});
            r.op("output_snow_depth",result);r.g.connections.back().fromPort="depth";
            r.op("output_snow_cover",result);r.g.connections.back().fromPort="cover";
            height=result;highlight=result;
        } else if(terminal) {
            if(type!="output_height")r.op(type,guide);
            highlight=type=="output_region"?QString{}:guide;
        } else {
            if(type=="shelf")result=r.op(type,r.node("shapes",{{"field",3}}),{{"landRise",50}});
            else if(type=="palette"||type=="select_color") {
                auto colors=r.op("palette",source,{{"colors",2}});
                result=r.op("select_color",colors,{{"colorA",0x558955},{"tolerance",.08},{"feather",.15}});
            } else if(type=="displace")result=r.node(type,{{"distance",23}},{{"value",source},{"guide",r.node("perlin",{{"scale",39}})}});
            else if(type=="switch")result=r.node(type,{},{{"a",source},{"b",r.node("ridge")},{"c",r.node("voronoi")},{"t",guide}});
            else if(type=="mix")result=r.node(type,{},{{"a",source},{"b",r.node("ridge")},{"t",guide}});
            else if(category=="合成")result=r.pair(type,source,guide);
            else if(type=="grayscale")result=source;
            else if(type=="linear_gradient")result=guide;
            else if(type=="waterways")result=r.op(type,source,{{"area",.001},{"field",0}});
            else if(spec["inputs"].toArray().contains("value") && type!="shapes")result=r.op(type,source,params);
            else result=r.node(type,params);
            const bool mask=category=="选区" || type=="waterways" || type=="palette";
            height=mask?source:result;
            highlight=result;
        }
        if(!highlight.isEmpty())r.op("output_region",highlight);
        r.op("output_height",height);
        if(type!="output_coverage")r.op("output_coverage",r.node("footprint",{{"feather",.085},{"inset",.01}}));
        QSet<QString> active;
        QJsonArray metrics;
        auto audit=[&](const QString &,const QString &kind,const terrain::Grid &values,const terrain::Grid *,double ms){
            active.insert(kind);
            auto [lo,hi]=std::minmax_element(values.begin(),values.end());
            for(float f:values)if(!std::isfinite(f))throw std::runtime_error("gallery field not finite");
            metrics.append(QJsonObject{{"type",kind},{"min",*lo},{"max",*hi},{"ms",ms}});
        };
        if(!bakeTerrain(t,r.g.toJson(),error,stop,edge,{},world.seaLevel,0,audit)||!active.contains(type))
            throw std::runtime_error((type+" "+error).toStdString());
        world.heights.instances.push_back(t);
        PcgGraph material;
        material.id="surface-"+number;material.name=t.name;material.surfaceMaterial=true;material.version=2;
        const auto channel=type=="vdm_to_hf"?QString("rockiness"):type=="output_snow_depth"?QString("snow_depth"):
            type.startsWith("output_snow_")||type=="snow_world_v1"?QString("snow_cover"):
            QStringList{"output_wetness","output_erosion","output_sediment","output_rockiness","output_riverbank"}.contains(type)?type.mid(7):QString("region");
        const bool snowy=channel.startsWith("snow_") || type=="snowpack";
        double threshold=type=="islands"?.18:type=="snowpack"?.60:type=="waterways"?.08:type=="subtract"?.15:type=="constant"?.4:
                               type=="flow"?.25:type=="multiply"?.2:type=="occlusion"?.7:.48;
        // Balance the coloured area of continuous fields while keeping each
        // binary mask's natural boundary. Save the actual threshold in the graph.
        if(extra && channel=="region" && t.region) {
            auto samples=t.region->values;
            const auto middle=samples.begin()+samples.size()/2;
            std::nth_element(samples.begin(),middle,samples.end());
            if(*middle>0&&*middle<65535)threshold=double(*middle)/65535;
        }
        material.nodes={{"field",channel,{{"uiX",0},{"uiY",0}}},
            {"paint","output_surface",{{"block",snowy?"minecraft:snow_block":i%2==0?"minecraft:dirt":"minecraft:sand"},
              {"under","minecraft:stone"},{"depth",2},{"threshold",threshold},{"uiX",280},{"uiY",0}}}};
        material.connections={{"field","value","paint","value"}};
        world.creation.graphs.push_back(material);
        PcgVolume vol;
        vol.id="plot-"+number;vol.name=t.name;vol.graphId=material.id;vol.transition=0;vol.sourceId=t.id;
        vol.min={float(t.x),4,float(t.z)};vol.max={float(t.x+edge),112,float(t.z+edge)};
        world.creation.volumes.push_back(vol);
        records.append(QJsonObject{{"index",i+1},{"name",t.name},{"type",type},{"x",t.x},{"z",t.z},{"channel",channel},{"threshold",threshold},{"fields",metrics}});
    }
    if(plot!=catalog.size())throw std::runtime_error("unrepresented gallery category");
    world.refreshTerrainCells();
    if(!world.rebuildCreation(error))throw std::runtime_error(error.toStdString());
    world.savedCamera={{"position",QJsonArray{0,depth*1.12,depth*.09}},{"yaw",0},{"pitch",-85}};
    const auto path=folder+"/Worldbench-Terrain-Gallery.wbench";
    World reopened;
    if(!saveProject(path,world,error)||!loadProject(path,reopened,error))throw std::runtime_error(error.toStdString());
    if(reopened.heights.instances!=world.heights.instances||reopened.creation.graphs.size()!=size_t(plot))
        throw std::runtime_error("gallery round trip");
    for(int n=0;n<plot;++n) {
        const auto &t=reopened.heights.instances[n];
        auto record=records[n].toObject();
        auto replay=t;
        const auto target=record["type"].toString();
        bool observed=false;
        auto inspect=[&](const QString &,const QString &kind,const terrain::Grid &values,const terrain::Grid *,double) {
            if(kind!=target)return;
            const auto [lo,hi]=std::minmax_element(values.begin(),values.end());
            observed|=(*lo<*hi || target=="constant")&&
                std::all_of(values.begin(),values.end(),[](float f){return std::isfinite(f);});
        };
        if(!bakeTerrain(replay,t.recipe,error,stop,edge,{},world.seaLevel,0,inspect)||!observed||!(replay==t))
            throw std::runtime_error(("gallery replay "+target+" "+error).toStdString());
        record["rebuildVerified"]=true;
        int painted=0;
        const auto block=reopened.creation.graphs[n].nodes.back().parameters["block"].toString();
        for(int z=t.z;z<t.z+edge;z+=2)for(int x=t.x;x<t.x+edge;x+=2) {
            if(reopened.palette[reopened.block(x,reopened.height(x,z),z)].name==block)++painted;
        }
        record["paintedSamples"]=painted;
        record["block"]=block;
        records.replace(n,record);
        if(painted<100 || painted==(edge/2)*(edge/2))throw std::runtime_error("empty material "+t.name.toStdString());
    }
    QSaveFile report(folder+"/nodes.json");
    if(!report.open(QIODevice::WriteOnly)||report.write(QJsonDocument(records).toJson())<0||!report.commit())
        throw std::runtime_error("gallery evidence");
    std::cout<<"gallery "<<plot<<" plots, "<<QFileInfo(path).size()<<" bytes"<<std::endl;
}
}
