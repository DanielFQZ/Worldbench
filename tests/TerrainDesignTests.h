#pragma once
#include "core/Drainage.h"
#include "core/Snow.h"
#include "core/GpuPerlin.h"
#include "core/TerrainColor.h"
#include <QSettings>
#include <chrono>
#include <future>

namespace {
void terrainDesignChecks() {
    using namespace wb;
    using namespace wb::terrain;
    QString error;
    std::atomic_bool stop{false};
    {
        Grid height(33*21,.6f);
        for(int z=5;z<16;z++)for(int x=5;x<24;x++)height[z*33+x]=.2f;
        Drainage d;
        check(route(height,33,21,nullptr,nullptr,nullptr,0,stop,d),"closed basin resolves");
        double volume=0;
        bool valid=true;
        for(int i=0;i<int(height.size());++i) {
            int k=i,guard=0;
            while(k>=0&&guard++<int(height.size()))k=d.down[k];
            valid&=k<0;
            if(d.down[i]<0)volume+=d.flow[i];
        }
        check(valid && volume==height.size() && d.filled[10*33+12]==.6f,"flats drain once without loops");
        Grid preserve(height.size()),rain(height.size());
        preserve[10*33+12]=1;rain[10*33+13]=1;
        check(route(height,33,21,&preserve,&rain,nullptr,0,stop,d)&&
            d.filled[10*33+12]==.2f&&d.flow[10*33+12]==1,"protected sink receives only the local rainfall");
        // Verify fill depth against independent iterative outlet relaxation on
        // terraced noise, including a preserved interior sink and negative pits.
        for(int seed=0;seed<5;++seed) {
            Grid ref(height.size(),2.f),sources(height.size());
            double incoming=0;
            for(int k=0;k<int(height.size());++k) {
                height[k]=float(int(randomAt(k,seed,47)*12)-5)*.125f;
                rain[k]=float((k+seed)%4)*.25f;
                sources[k]=(k+seed)%129==0?1.f:0.f;
                incoming+=rain[k]+sources[k]*7;
                if(k%33==0||k%33==32||k<33||k>=33*20||preserve[k])ref[k]=height[k];
            }
            bool more=true;
            while(more) {
                more=false;
                for(int z=1;z<20;++z)for(int x=1;x<32;++x) {
                    int k=z*33+x;
                    for(int step:{-34,-33,-32,-1,1,32,33,34}) {
                        float level=std::max(height[k],ref[k+step]);
                        if(level<ref[k]){more=true;ref[k]=level;}
                    }
                }
            }
            check(route(height,33,21,&preserve,&rain,&sources,7,stop,d)&&d.filled==ref,"spill levels match independent solver");
            std::vector<bool> visited(height.size());
            double outlets=0;
            for(int k:d.order) {
                int b=d.down[k];
                if(visited[k]||(b>=0&&(!visited[b]||ref[b]>ref[k])))throw std::runtime_error("invalid drainage order");
                visited[k]=true;
                if(b<0)outlets+=d.flow[k];
            }
            check(d.order.size()==ref.size()&&outlets==incoming,"source and rainfall conservation on terraces");
            Drainage rerouted;
            check(route(ref,33,21,&preserve,&rain,&sources,7,stop,rerouted) && rerouted.order==d.order &&
                  rerouted.down==d.down && rerouted.flow==d.flow,"filled surface preserves reusable topology");
        }
        std::fill(height.begin(),height.end(),0.f);
        std::fill(preserve.begin(),preserve.end(),1.f);
        for(size_t i=0;i<height.size();i+=2)height[i]=-0.f;
        height[18]=-.125f;
        check(route(height,33,21,&preserve,nullptr,nullptr,0,stop,d) && d.order.front()==18 &&
              std::is_sorted(d.order.begin()+1,d.order.end()),"negative heights and signed zero retain stable outlet order");
        QJsonObject params{{"field",0}};
        Grid out(height.size());
        Drainage shared;
        Op op{33,21,stop,params,[&](const char *id)->const Grid * {
            return QByteArray(id)=="preserve"?&preserve:nullptr;
        },&height,nullptr,out,1ull<<20,error,0,128,12};
        check(drainage("drainage",op,shared) && out==d.filled && shared.flow.empty(),
              "depression fill skips unused accumulation");
        for(int field:{3,11}) {
            params["field"]=field;
            check(drainage("waterways",op,shared) && shared.flow.empty() && shared.order==d.order,
                  "direction and lake mask share topology without flow");
        }
        params["field"]=2;
        check(drainage("waterways",op,shared) && shared.flow==d.flow,"a later discharge field computes flow on demand");
        stop=true;
        check(!route(height,33,21,nullptr,nullptr,nullptr,0,stop,d),"hydrology cancellation");
        stop=false;
    }
    {
        Grid gpu(383*127);
        const PerlinStrip strip{0,0,383,127,512.f/382,512.f/126,1.f/54,2,.5f,984u,3u};
        check(!computeVoronoi(strip,1,0,3,gpu.data()),"categorical field uses CPU only");
        if(computeVoronoi(strip,.92f,0,2,gpu.data())) {
            Grid cpu(gpu.size());
            QJsonObject params{{"field",2},{"scale",54},{"seed",984},{"jitter",.92},{"octaves",3},{"persistence",.5}};
            Op op{383,127,stop,params,{},nullptr,nullptr,cpu,1ull<<30,error,0,128,12};
            op.dx=strip.stepX;op.dz=strip.stepZ;
            op.sampleX=.5*(op.w-1)*op.dx;
            op.sampleZ=.5*(op.h-1)*op.dz;
            check(landforms("voronoi",op),"CPU Voronoi reference");
            float maxError=0;
            for(size_t k=0;k<cpu.size();++k)maxError=std::max(maxError,std::abs(cpu[k]-gpu[k]));
            std::cout<<"Voronoi GPU max error "<<maxError<<std::endl;
            check(maxError<.0001f,"GPU matches CPU for rectangular Voronoi samples");
            auto shifted=strip;
            shifted.x=-125;shifted.z=-240;shifted.width=911;shifted.rows=753;
            Grid full(shifted.width*shifted.rows),parts(full.size());
            check(computeVoronoi(shifted,.88f,1,1,full.data()),"negative coordinate GPU raster");
            for(int z=0;z<shifted.rows;z+=113) {
                auto slice=shifted;
                slice.z+=z;slice.rows=std::min(113,shifted.rows-z);
                check(computeVoronoi(slice,.88f,1,1,parts.data()+size_t(z)*slice.width),"partial GPU raster");
            }
            check(full==parts,"GPU strips have identical samples across negative-coordinate boundaries");
        }
    }
    TerrainInstance base;
    base.id="map";base.name="Test";base.low=-36;base.high=108;
    auto image=std::make_shared<HeightmapData>();image->width=127;image->depth=63;
    image->values.resize(127*63);
    for(int z=0;z<63;++z)for(int x=0;x<127;++x)image->values[z*127+x]=uint16_t(x*400+z*90);
    image->buildBounds();base.image=image;
    auto graph=[&](QString type,QJsonObject params={},bool link=true) {
        PcgGraph g;g.id=base.id;g.name="Test";
        g.nodes={{"a","grayscale",{}},{"b",type,params},{"h","output_height",{}}};
        if(link)g.connections.push_back({"a","value","b","value"});
        g.connections.push_back({"b","value","h","value"});
        return g;
    };
    {
        auto t=base;
        auto g=graph("invert").toJson();
        auto corrupt=std::make_shared<HeightmapData>();
        t.image=corrupt;
        check(!bakeTerrain(t,g,error,stop,4096) && t.image==corrupt,"reject zero sized source before rescale");
        t.image=image;t.original=corrupt;
        corrupt->width=63;corrupt->depth=49;
        check(!previewHeight(t,g,{},-1,stop)&&terrainBitmap(t,g,{},0,stop,error).isNull(),"short raster cannot be sampled");
        t.original.reset();
        check(!bakeTerrain(t,g,error,stop,4096,{},12,65536) && t.image==image &&
              error.contains("预算"),"configured budget rejects oversized output before evaluation");
        check(!bakeTerrain(t,g,error,stop,512,[&](int n,QString){if(n>=93)stop=true;}) && t.image==image,
              "cancel at publish boundary preserves previous raster");
        stop=false;
    }
    {
        auto g=graph("snow_world_v1",{{"lineY",-100},{"fallDepth",2.125},{"travel",0},{"fullCover",4}});
        g.nodes.push_back({"d","output_snow_depth",{}});
        g.nodes.push_back({"c","output_snow_cover",{}});
        g.connections.push_back({"b","depth","d","value"});
        g.connections.push_back({"b","cover","c","value"});
        auto t=base;
        t.feather=0;
        int simulations=0;
        auto audit=[&](const QString &,const QString &type,const Grid &,const Grid *,double){
            simulations+=type=="snow_world_v1";
        };
        check(bakeTerrain(t,g.toJson(),error,stop,0,{},12,0,audit) && simulations==1,"three outlets, one solve");
        check(t.snowDepth && t.snowCover && t.snowDepth->values[0]==2176 &&
              t.snowCover->values[0]==34815,"depth in blocks and independent weight");
        auto fields=terrainChannelsAt({t},40,40,t.id);
        check(fields[5]==2.125 && fields[7] && fields[8] && !terrainChannelsAt({base},40,40,t.id)[7],
              "snow depth and presence sampled separately");
        std::vector<TerrainInstance> restored;
        check(loadTerrain(saveTerrain({t}),restored,error) && restored.size()==1 && restored.front()==t,
              "versioned snow fields round trip");
        g.connections.back().fromPort="depth";
        check(!validateDraft(g.toJson(),error),"depth cannot drive a weight terminal");
        g.connections.back().fromPort="cover";
        g.nodes[1].parameters["fullCover"]=0;
        check(!validateDraft(g.toJson(),error),"zero cover threshold rejected");
        g.nodes[1].parameters["fullCover"]=4;
        check(bakeTerrain(t,g.toJson(),error,stop) && bakeTerrain(t,g.toJson(),error,stop) &&
              t.snowDepth->values[0]==2176,"repeated build retains secondary fields");
        check(bakeTerrain(t,graph("invert",{}).toJson(),error,stop) && !t.snowDepth && !t.snowCover,
              "disconnected snow fields retired");
    }
    {
        Grid floor(9),supply(9),domain(9,1),surface(9),depth,cover;
        floor[4]=supply[4]=1;
        QJsonObject p{{"lineY",-1},{"fallDepth",1},{"travel",1},{"angleLimit",30},{"fullCover",1}};
        Op op{3,3,stop,p,[&](const char *key)->const Grid * {
            return QByteArray(key)=="supply"?&supply:QByteArray(key)=="domain"?&domain:nullptr;
        },&floor,nullptr,surface,4096,error,0,16,0};
        check(solveSnow(op,{1,2,16,0},&depth,&cover) && depth[0]>0 && depth[4]<1,
              "dry neighbors can receive snow on a rectangular grid");
        double mass=0;
        for(int i=0;i<9;++i)mass+=depth[i]*(i%3==1?1.:.5)*(i/3==1?1.:.5);
        check(std::abs(mass-1)<1.e-6,"closed boundary conserves volume including half cells");
        domain[1]=domain[3]=0;
        check(solveSnow(op,{1,2,16,0},&depth,&cover) && depth[0]==0 && depth[1]==0 && depth[3]==0,
              "diagonal transport cannot cut through voids");
        p["travel"]=0;p["thaw"]=.25;p["sunMelt"]=.5;
        check(solveSnow(op,{1,2,16,0},&depth,&cover)&&depth[4]==.25f,"thermal and solar melt");
        p["sunMelt"]=2;
        check(solveSnow(op,{1,2,16,0},&depth,&cover)&&depth[4]==0,"bounded melt");
    }
    {
        auto g=graph("snowpack",{{"snowLine",0},{"thickness",.01},{"iterations",0},{"drift",0}});
        auto current=graph("snow_world_v1",{{"lineY",-36},{"transition",14.4},{"fallDepth",1.44},{"travel",0}});
        auto x=base,y=base;
        check(bakeTerrain(x,g.toJson(),error,stop) && bakeTerrain(y,current.toJson(),error,stop) &&
              *x.image==*y.image,"historic normalized snow controls run through current solver");
        Grid left{.35f,.25f},right{.15f,0},out(2);
        QJsonObject p{{"mode",9}};
        Op op{2,1,stop,p,[&](const char *k)->const Grid *{
            return QByteArray(k)=="a"?&left:QByteArray(k)=="b"?&right:nullptr;
        },nullptr,nullptr,out,4096,error,0,100,0};
        check(composite("combine",op)&&std::abs(out[0]-7./3)<1.e-5&&out[1]==0,"finite divide and zero");
        p["mode"]=11;
        check(composite("combine",op),"extract detail");
        auto reference=left;
        left=right;right=out;p["mode"]=12;
        check(composite("combine",op)&&std::abs(out[0]-reference[0])<1.e-6,"reconstruct detail");
        p["rgb"]=1;left[0]=float(packed(255,0,0));right[0]=float(packed(0,0,255));
        check(composite("mix",op)&&qRed(rgb(out[0]))==128&&qBlue(rgb(out[0]))==128&&qGreen(rgb(out[0]))==0,
              "independent color channels in a mix");
    }
    {
        auto g=graph("river",{{"depth",9},{"width",20}});
        g.nodes.push_back({"bank","output_riverbank",{}});
        g.connections.insert(g.connections.begin(),PcgConnection{"b","field2","bank","value"});
        auto t=base;
        check(bakeTerrain(t,g.toJson(),error,stop) && t.channels[4],"river bank outlet before upstream links");
        const auto bed=t.image;
        auto separate=graph("river",{{"depth",9},{"width",20},{"field",2}});
        auto bank=base;
        check(bakeTerrain(bank,separate.toJson(),error,stop)&& *bank.image==*t.channels[4] &&
              *bank.image!=*bed,"independent river outputs");
        std::vector<TerrainInstance> restored;
        check(loadTerrain(saveTerrain({t}),restored,error)&&restored.front()==t,"river survives legacy migration");
        g.connections.push_back({"b","field1","b","guide"});
        check(!validateDraft(g.toJson(),error),"cycle through river secondary port");
    }
    {
        auto g=graph("vdm_primitive",{{"pinch",.45}});
        g.nodes.push_back({"v","vdm_output",{}});
        g.nodes.push_back({"projected","vdm_to_hf",{}});
        g.connections[1].fromNode="projected";
        g.connections.push_back({"b","value","v","value"});
        g.connections.push_back({"v","value","projected","value"});
        auto t=base;
        check(bakeTerrain(t,g.toJson(),error,stop),"implicit vector axes");
        auto projected=t.image;
        for(auto axis:{"dx","dz"})g.connections.push_back({"b",axis,"v",axis});
        check(bakeTerrain(t,g.toJson(),error,stop)&&*projected==*t.image,"explicit axes override implicit links");
        QTemporaryDir temp;
        const auto path=temp.filePath("surface.pfm");
        check(exportTerrainVector(t,g.toJson(),"v",0,stop,path).isEmpty() &&
              QFileInfo(path).size()>t.image->width*t.image->depth*12,"all vector components exported");
    }
    for(int width:{128,512}) {
        WorldOptions opt;
        opt.width=opt.depth=width;opt.seaLevel=-20;opt.flat=true;opt.baseHeight=10;
        auto w=World::create(opt);
        auto t=base;
        t.width=t.depth=width;t.x=w.originX;t.z=w.originZ;t.low=10;t.high=90;t.feather=0;
        auto g=graph("snow_world_v1",{{"lineY",-100},{"fallDepth",2.125},{"travel",0}});
        g.nodes[0].type="constant";g.nodes[0].parameters={{"value",.25}};
        g.nodes.push_back({"depth","output_snow_depth",{}});
        g.connections.push_back({"b","depth","depth","value"});
        check(bakeTerrain(t,g.toJson(),error,stop),"layered snow map");
        w.heights.instances.push_back(t);
        w.refreshTerrainCells();
        int y=w.height(0,0);
        PcgGraph material;
        material.id=material.name="snow";material.surfaceMaterial=true;material.version=2;
        material.nodes={{"paint","output_surface",{{"snowLayers",true},{"value",1}}}};
        w.creation.graphs.push_back(material);
        PcgVolume vol;
        vol.id=vol.name="test";vol.graphId=material.id;vol.transition=0;
        vol.min={float(w.originX),0,float(w.originZ)};vol.max={float(w.originX+width),110,float(w.originZ+width)};
        w.creation.volumes.push_back(vol);
        if(!w.rebuildCreation(error))throw std::runtime_error(error.toStdString());
        auto at=[&](int dy){return w.palette.at(w.block(0,y+dy,0));};
        check(w.height(0,0)==y && at(0).name=="minecraft:snow" && at(0).properties.value("layers")=="1" &&
              at(-1).name=="minecraft:snow_block" && at(-2).name=="minecraft:snow_block" &&
              at(-3).name!="minecraft:snow_block","fractional snow above two solid layers");
    }
    {
        auto t=base;
        t.feather=0;
        auto g=graph("quick_texture",{{"colorA",0xff0000},{"colorB",0x00ff00},{"colorC",0x0000ff}});
        g.connections.back().fromNode="a";
        g.connections.push_back({"a","value","b","wear"});
        g.connections.push_back({"a","value","b","talus"});
        const QStringList terminals{"albedo","grass_weight","scree_weight","rock_weight","wear_mask"};
        for(int k=0;k<terminals.size();++k) {
            g.nodes.push_back({terminals[k],"output_"+terminals[k],{}});
            g.connections.push_back({"b",k?QString("field%1").arg(k):QString("value"),terminals[k],"value"});
        }
        check(bakeTerrain(t,g.toJson(),error,stop) && t.hasAlbedo() && *t.image==*image,
              "albedo and named weights leave elevation intact");
        {
            auto extended=g;
            extended.nodes.push_back({"wet","output_wetness",{}});
            extended.connections.push_back({"b","field5","wet","value"});
            for(int i=6;i<=8;++i) {
                const auto name=QString("surface%1").arg(i);
                extended.nodes.push_back({name,"output_named_mask",{{"maskName",name}}});
                extended.connections.push_back({"b",QString("field%1").arg(i),name,"value"});
            }
            auto extra=t;
            check(bakeTerrain(extra,extended.toJson(),error,stop) && extra.namedMasks.size()==3 &&
                  *extra.image==*t.image && *extra.material[6]==*t.material[6],"wetness and process outputs preserve RGB and height");
            extended.nodes.push_back({"custom","palette",{{"component",1}}});
            extended.nodes.push_back({"finish","quick_texture",{}});
            extended.connections.push_back({"b","field7","custom","value"});
            extended.connections.push_back({"a","value","finish","value"});
            extended.connections.push_back({"b","field5","finish","wetness"});
            extended.connections.push_back({"custom","value","finish","gradientColor"});
            check(validateDraft(extended.toJson(),error),"custom ramp can read independently typed quick outputs");
            extended.connections.back().toPort="rain";
            check(!validateDraft(extended.toJson(),error),"reject a color texture as precipitation");
        }
        auto bmp=terrainBitmap(t,g.toJson(),"albedo",12,stop,error);
        check(!bmp.isNull() && bmp.format()==QImage::Format_RGB32,"albedo exported as sRGB");
        for(int k=0;k<127*63;++k) {
            int total=0;
            for(int c=0;c<3;++c) {
                const auto weight=t.material[c]->values[k];
                total+=weight;
                check(std::abs(int(t.material[c+6]->values[k])-weight)<=130,"RGB basis matches material weights");
            }
            check(std::abs(total-65535)<=1,"three weights sum to one");
            check(qGreen(bmp.pixel(k%127,k/127))*257==t.material[7]->values[k],"export matches green plane");
        }
        check(t.material[3]->values[70]>image->values[70],"talus increases partial wear");
        auto fields=terrainChannelsAt({t},40,40,t.id);
        check(fields[12]>0 && std::abs(fields[9]+fields[10]+fields[11]-1)<.00002,"surface weights sampled at world position");
        std::vector<TerrainInstance> restored;
        auto data=saveTerrain({t});
        check(loadTerrain(data,restored,error) && restored.size()==1 && restored.front()==t,"surface planes round trip");
        auto row=data["instances"].toArray().first().toObject();
        auto material=row["material"].toObject();
        auto planes=material["fields"].toArray();
        planes.replace(7,-1);
        material["fields"]=planes;
        row["material"]=material;
        data["instances"]=QJsonArray{row};
        check(!loadTerrain(data,restored,error),"reject partial RGB plane set");
        TerrainInstance view=t;
        auto preview=previewHeight(t,g.toJson(),"b",.5,stop,63,12,&view);
        auto relief=previewHeight(t,g.toJson(),"h",-1,stop,63,12);
        check(preview && relief && *preview==*relief && view.hasAlbedo(),"RGB preview preserves the same surface");
        auto before=t;
        check(!bakeTerrain(t,g.toJson(),error,stop,513,{},12,262144) && t==before,"budget failure retains material and height");
        g.connections.back().fromPort="value";
        check(!validateDraft(g.toJson(),error),"RGB cannot enter a scalar terminal");
        g.connections.back().fromPort="field4";
        g.nodes[1].parameters["colorC"]=16777216;
        check(!validateDraft(g.toJson(),error),"invalid RGB rejected before build");
        check(bakeTerrain(t,graph("invert").toJson(),error,stop) && !t.hasAlbedo() && !t.material[0],
              "removing material terminals retires all fields");
    }
    {
        auto t=base;
        auto g=graph("invert");
        for(int k=0;k<2;++k) {
            const auto id=QString("custom%1").arg(k);
            g.nodes.push_back({id,"output_named_mask",{{"maskName",k?"Rock":"Tree"}}});
            g.connections.push_back({k?"a":"b","value",id,"value"});
        }
        check(bakeTerrain(t,g.toJson(),error,stop) && t.namedMasks.size()==2 &&
              *t.namedMasks.value("Tree")==*t.image && *t.namedMasks.value("Rock")==*image,
              "named masks preserve both independent 16-bit values");
        TerrainInstance view;
        check(previewHeight(t,g.toJson(),"h",-1,stop,65,12,&view) && view.namedMasks.size()==2 &&
              view.namedMasks.value("Tree")->width==65,"preview also refreshes named masks");
        std::vector<TerrainInstance> restored;
        check(loadTerrain(saveTerrain({t}),restored,error) && restored.size()==1 && restored[0]==t,
              "custom mask names and planes survive save and reopen");
        const auto saved=t;
        for(const QString &bad:QStringList{"","Tree","../a","a\\b"," spaced",QString(33,'x')}) {
            g.nodes.back().parameters["maskName"]=bad;
            check(!validateDraft(g.toJson(),error) && !bakeTerrain(t,g.toJson(),error,stop) && t==saved,
                  "duplicate or invalid name preserves old planes");
        }
        g.nodes.back().parameters["maskName"]="Rock";
        auto missing=g;
        missing.connections.pop_back();
        check(!bakeTerrain(t,missing.toJson(),error,stop) && t==saved,"named output must have an input");
        for(int i=2;i<=MaxNamedMasks;++i)
            g.nodes.push_back({QString("m%1").arg(i),"output_named_mask",{{"maskName",QString("Mask %1").arg(i)}}});
        check(!validateDraft(g.toJson(),error),"limit named masks independently of graph size");
        check(bakeTerrain(t,graph("invert").toJson(),error,stop) && t.namedMasks.isEmpty(),"retire disconnected masks");
    }
    {
        auto g=graph("weightmap");
        for(auto key:{"b","c","d"})g.connections.push_back({"a","value","b",key});
        const auto data=terrainBitmap(base,g.toJson(),"b",0,stop,error,7);
        QTemporaryDir dir;
        const auto path=dir.filePath("weights.png");
        check(!data.isNull() && data.hasAlphaChannel() && data.save(path),"export normalized RGBA weights");
        const QImage png(path);
        check(!png.isNull() && png.pixel(0,0)==qRgba(255,0,0,0),"transparent texels keep their RGB weights");
        const auto c=png.pixel(80,10);
        check(qRed(c)+qGreen(c)+qBlue(c)+qAlpha(c)==255 &&
              std::min({qRed(c),qGreen(c),qBlue(c),qAlpha(c)})>=63,"read all four weights with a unit sum");
        check(terrainBitmap(base,g.toJson(),"a",0,stop,error,7).isNull() && !error.isEmpty(),"reject RGBA on scalar input");
        error.clear();
    }
    {
        auto g=graph("palette",{{"colors",4},{"component",1},
            {"stops",QJsonArray{QJsonArray{0,0xff0000},QJsonArray{.5,0x00ff00},QJsonArray{1,0x0000ff}}}});
        g.connections.back().fromNode="a";
        auto map=terrainBitmap(base,g.toJson(),"b",0,stop,error);
        check(!map.isNull() && map.pixel(0,0)==qRgb(255,0,0) && qGreen(map.pixel(82,0))>=254 &&
              qBlue(map.pixel(126,62))>170,"ordered RGB stops drive independent color ranges");
        g.nodes.push_back({"paint","quick_texture",{{"pigmentVariation",0},{"reliefDetail",0}}});
        g.nodes.push_back({"ink","output_albedo",{}});
        g.connections.push_back({"a","value","paint","value"});
        for(auto key:{"grassColor","screeColor","rockColor"})g.connections.push_back({"b","value","paint",key});
        g.connections.push_back({"paint","value","ink","value"});
        auto t=base;
        check(bakeTerrain(t,g.toJson(),error,stop) && terrainBitmap(t,g.toJson(),"ink",0,stop,error)==map,
              "independent RGB links override each swatch without affecting terrain height");
        g.nodes[1].parameters["component"]=0;
        check(!validateDraft(g.toJson(),error),"a scalar cannot replace an RGB layer");
        g.nodes[1].parameters["component"]=1;
        g.nodes[1].parameters["stops"]=QJsonArray{QJsonArray{.5,1},QJsonArray{.5,2}};
        check(!validateDraft(g.toJson(),error),"reject coincident custom color stops before rendering");
    }
    for(auto item:terrainCatalog()) {
        auto spec=item.toObject();
        const QString id=spec["type"].toString();
        if(id.startsWith("output_")||id=="image_input")continue;
        auto g=graph(id,{},spec["inputs"].toArray().contains("value"));
        if(id=="quick_texture") {
            g.connections.back().fromNode="a";
            g.nodes.push_back({"ink","output_albedo",{}});
            g.connections.push_back({"b","value","ink","value"});
        }
        auto t=base;
        if(!bakeTerrain(t,g.toJson(),error,stop))throw std::runtime_error((id+" "+error).toStdString());
        check(t.image && t.image->width==127 && t.image->depth==63,"non-square field");
        auto pixels=t.image;
        const auto previous=t.recipe;
        upgradeTerrainGraph(t);
        check(previous==t.recipe,"current nodes survive legacy migration");
        check(bakeTerrain(t,g.toJson(),error,stop) && *pixels==*t.image,"repeatable terrain field");
    }
    {
        QTemporaryDir temp;
        check(temp.isValid(),"isolated bitmap directory");
        auto path=temp.filePath("height.png");
        auto g=graph("palette",{{"colorA",0x336699},{"colorB",0xfff0c7},{"colors",1}});
        const auto colors=terrainBitmap(base,g.toJson(),"b",12,stop,error);
        check(!colors.isNull()&&colors.pixel(21,10)==qRgb(51,102,153),"RGB export preserves channels");
        auto mapped=g;
        mapped.nodes.push_back({"key","select_color",{{"colorA",0x336699},{"tolerance",.01}}});
        mapped.connections[1].fromNode="key";
        mapped.connections.push_back({"b","value","key","value"});
        auto t=base;
        check(bakeTerrain(t,mapped.toJson(),error,stop)&&t.image->values.front()==65535,"target color selected");
        auto data=terrainBitmap(base,g.toJson(),"a",12,stop,error,1);
        check(!data.isNull() && data.save(path,"PNG"),"write grayscale 16");
        QCoreApplication::setOrganizationName("WorldbenchTest");
        QCoreApplication::setApplicationName("TerrainDesign");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,temp.path());
        const auto token=bindBitmap(path,error);
        auto input=graph("image_input",{{"component",0},{"bitmap",token}},false);
        check(!token.isEmpty() && bakeTerrain(t,input.toJson(),error,stop)&&*t.image==*image,"16-bit PNG roundtrip");
        check(!QJsonDocument(input.toJson()).toJson().contains(path.toUtf8()),"graph stores no local path");
        auto embedded=bindBitmap(path,error,true);
        check(embedded.startsWith("png:"),"embed source PNG");
        check(bakeTerrain(t,input.toJson(),error,stop,128),"cache external raster");
        check(terrainCacheBytes()>0 && bitmapCacheBytes()>0 && tryClearTerrainCache() &&
              !terrainCacheBytes() && !bitmapCacheBytes(),
              "idle project switch releases cached terrain");
        for (int cutoff:{1,3}) {
            bool clearedDuringBuild=false;
            check(bakeTerrain(t,input.toJson(),error,stop,128,[&](int n,QString){
                if (n>=cutoff && !clearedDuringBuild) clearedDuringBuild=tryClearTerrainCache();
            }) && clearedDuringBuild && !terrainCacheBytes() && !bitmapCacheBytes(),
                  "retired evaluation cannot repopulate raster or PNG cache");
        }
        const auto savedImage=t.image;
        check(!bakeTerrain(t,input.toJson(),error,stop,128,[&](int n,QString){
            if (n>=3) stop=true;
        }) && stop && error.isEmpty() && t.image==savedImage && !terrainCacheBytes() && !bitmapCacheBytes(),
              "cancel before image input leaves the preview and caches untouched");
        stop=false;
        check(previewHeight(t,input.toJson(),"a",-1,stop,128) && !bitmapCacheBytes(),
              "previewing a separate branch skips image input");
        auto inverted=input;
        inverted.nodes.push_back({"inverse","invert",{}});
        inverted.connections[0].fromNode="inverse";
        inverted.connections.push_back({"b","value","inverse","value"});
        check(bakeTerrain(t,inverted.toJson(),error,stop,128) && bitmapCacheBytes()>0 &&
              t.image->values.back()!=65535,"warm a dependent field after project switch");
        QImage replaced(32,32,QImage::Format_Grayscale16);
        replaced.fill(Qt::black);
        check(replaced.save(path,"PNG") && bakeTerrain(t,input.toJson(),error,stop,128) &&
              std::all_of(t.image->values.begin(),t.image->values.end(),[](auto v){return v==0;}),
              "replaced local PNG invalidates decoded pixels and cached terrain fields");
        check(bakeTerrain(t,inverted.toJson(),error,stop,128) &&
              std::all_of(t.image->values.begin(),t.image->values.end(),[](auto v){return v==65535;}),
              "PNG revision propagates through a cached dependent node");
        check(QFile::remove(path),"detach embedded source PNG");
        check(!bakeTerrain(t,input.toJson(),error,stop,128),"removed PNG cannot be served from either cache");
        error.clear();
        t=base;
        clearTerrainCache();
        auto portable=graph("image_input",{{"component",0},{"bitmap",embedded}},false);
        check(bakeTerrain(t,portable.toJson(),error,stop)&&*t.image==*image,"embedded PNG without local file");
        portable.nodes[1].parameters["bitmap"]="png:iVBORw0KGgo!";
        check(!bakeTerrain(t,portable.toJson(),error,stop)&&*t.image==*image,"invalid embedded PNG leaves relief intact");
        error.clear();
        auto missing=graph("image_input",{{"bitmap",QString(32,'0')}},false);
        auto before=t.image;
        check(!bakeTerrain(t,missing.toJson(),error,stop)&&t.image==before,"missing bitmap preserves relief");
        error.clear();
        auto bad=graph("image_input",{{"bitmap","file.png"}},false);
        check(!validateDraft(bad.toJson(),error),"reject unbound filenames");
        bad.nodes[1].parameters["bitmap"]=42;
        check(!validateDraft(bad.toJson(),error),"reject non-text resource token");
        error.clear();
        t.channels[0]=image;
        t.channels[1]=image;
        const auto packed=terrainBitmap(t,input.toJson(),"b",12,stop,error,2);
        check(qBlue(packed.pixel(62,30))==0 && qRed(packed.pixel(62,30))==qGreen(packed.pixel(62,30)),"channel combination export");
    }
    for(int style=7;style<=10;++style) {
        auto t=base;auto g=terrainRecipe(t,style);
        check(bakeTerrain(t,g,error,stop,257),"new preset bakes");
        auto [lo,hi]=std::minmax_element(t.image->values.begin(),t.image->values.end());
        check(*hi>*lo+4000 && t.recipe==g,"editable preset has relief");
        auto saved=t.image;
        stop=true;
        check(!bakeTerrain(t,g,error,stop,4096)&&t.image==saved,"cancelled build does not publish");
        stop=false;
    }
    {
        auto t=base;
        auto g=graph("displace",{{"vectorMode",2},{"distance",0}});
        g.connections.push_back({"a","value","b","dx"});
        check(bakeTerrain(t,g.toJson(),error,stop)&&*t.image==*image,"zero displacement identity");
        g.nodes[1].parameters["distance"]=128;
        g.nodes[1].parameters["boundary"]=1;
        check(bakeTerrain(t,g.toJson(),error,stop)&&!(*t.image==*image),"axis displacement changes relief");
        g.nodes.push_back({"zero","constant",{{"value",0}}});
        g.connections.push_back({"zero","value","b","mask"});
        check(bakeTerrain(t,g.toJson(),error,stop)&&*t.image==*image,"black mask identity");
        auto invalid=graph("shapes",{{"shapes",QJsonArray{QJsonObject{{"kind",4},{"points",QJsonArray{}}}}}},false);
        check(!validateDraft(invalid.toJson(),error),"empty controls rejected");
        auto badCurve=graph("point_curve",{{"points",QJsonArray{QJsonArray{.4,0},QJsonArray{.4,1}}}});
        check(!validateDraft(badCurve.toJson(),error),"duplicate input coordinates rejected");
        auto m=graph("morph",{{"radius",512}});
        check(bakeTerrain(t,m.toJson(),error,stop)&&t.image->values.front()==image->values.back(),"max window fills complete map");
        m.nodes[1].parameters["radius"]=-512;
        check(bakeTerrain(t,m.toJson(),error,stop)&&t.image->values.back()==image->values.front(),"min window fills complete map");
    }
    {
        auto t=base;
        auto g=terrainRecipe(t,7);
        check(bakeTerrain(t,g,error,stop,256),"shelf baseline");
        const auto start=t.image;
        auto nodes=g["nodes"].toArray();
        auto n=nodes.at(1).toObject(),p=n["parameters"].toObject();
        p["shelfWidth"]=.23;n["parameters"]=p;nodes[1]=n;g["nodes"]=nodes;
        check(bakeTerrain(t,g,error,stop,256),"independent shelf width");
        int changed=0,land=0;
        for(size_t k=0;k<t.image->values.size();++k) {
            const auto a=start->values[k],b=t.image->values[k];
            if(a>21845)land+=a!=b;
            changed+=a!=b;
        }
        check(changed>100 && !land,"shelf width moves seabed only");
        auto before=t.image;
        check(bakeTerrain(t,g,error,stop,256,{},30)&&!(*before==*t.image),"sea level invalidates field cache");
    }
    {
        bool caught=false;
        try {bands(512,512,[](int,int){throw std::runtime_error("worker");});}
        catch(const std::runtime_error &){caught=true;}
        check(caught,"worker exceptions join and propagate");
        auto t=base;
        auto g=graph("waterways");
        auto future=std::async(std::launch::async,[&]{return bakeTerrain(t,g.toJson(),error,stop,1536,
            [&](int,QString s){if(s.contains("创建水系"))stop.store(true);});});
        check(!future.get()&&t.image==image,"mid-build abort leaves instance intact");
        stop=false;
    }
}
void terrainWaterChecks() {
    using namespace wb;
    WorldOptions opts;
    opts.width=opts.depth=256;opts.flat=true;opts.baseHeight=26;opts.seaLevel=20;
    World w=World::create(opts);
    QString error;
    for(int z=-127;z<42;++z)for(int x=-8;x<=8;++x)w.heights.set(w.column(x,z),90);
    auto &s=w.creation;
    {
        auto pair=World::create(opts);
        pair.creation.waterNodes={{"a","A",{-72,26,-20},5,2},{"b","B",{-72,26,20},5,2},
                                  {"c","C",{72,26,-20},5,2},{"d","D",{72,26,20},5,2}};
        pair.creation.waterEdges={{"west","a","b"},{"east","c","d"}};
        auto verify=[&](size_t reused,const char *label) {
            check(pair.rebuildCreation(error) && pair.generated->channels->routes.reused==reused,label);
            auto cold=pair;
            cold.generated.reset();
            const auto &channels=*pair.generated->channels;
            check(cold.rebuildCreation(error) && cold.generated->channels->lines==channels.lines &&
                  cold.generated->channels->cuts==channels.cuts && cold.generated->channels->top==channels.top,
                  "edited valley matches cold reconstruction");
        };
        verify(0,"two disjoint reaches build");
        const auto straight=pair.generated->channels->lines;
        pair.heights.set(pair.column(0,0),50);
        verify(2,"off-window brush preserves both routes");
        pair.heights.set(pair.column(-52,0),80);
        verify(1,"off-channel brush inside the western search window still reroutes");
        pair.heights.set(pair.column(-72,0),80);
        verify(1,"one modified page cannot invalidate an unrelated reach in the same row");
        check(pair.generated->channels->lines!=straight,"fixture diverts the river around a raised column");
        pair.heights.set(pair.column(-72,0),26);
        verify(1,"undo compares old and new contents on an existing page");
        auto foundation=std::make_shared<TerrainEdits>(256,256);
        foundation->heights.set(pair.column(72,0),60);
        foundation->updateBounds();
        pair.heights.foundation=foundation;
        verify(1,"foundation edits invalidate their search windows");
        pair.heights.foundation.reset();
        verify(1,"undo of the last foundation edit removes a whole page");

        TerrainInstance terrain;
        terrain.id="rotated";terrain.name="Rotated";
        terrain.x=terrain.z=-127;terrain.width=terrain.depth=255;
        terrain.rotationY=90;terrain.scaleZ=150;
        terrain.low=0;terrain.high=10;terrain.blend=1;terrain.feather=0;
        auto image=std::make_shared<HeightmapData>();
        image->width=image->depth=2;image->values.assign(4,0);
        terrain.image=image;
        pair.heights.instances={terrain};
        verify(0,"adding a terrain instance conservatively resets the cache");
        auto edits=std::make_shared<TerrainEdits>(65,65);
        edits->heights.set(20*65+32,70);
        edits->updateBounds();
        pair.heights.instances.front().edits=edits;
        check(pair.heights[pair.column(-72,0)]>60,"rotated sparse edit actually raises the western valley");
        verify(1,"rotated, scaled bilinear height edit only invalidates the touched valley");
        pair.heights.instances.front().edits=std::make_shared<TerrainEdits>(*edits);
        verify(2,"identical sparse height pages keep both valleys");
        pair.heights.instances.front().edits.reset();
        verify(1,"undo removes the rotated sparse edit");

        auto saved=pair.generated;
        for(int z=-96;z<=96;++z)pair.heights.set(pair.column(72,z),60);
        RiverRoutes pending;
        bool cancelled=false;
        try {carveWater(pair,[]{throw std::runtime_error("cancel");},nullptr,nullptr,nullptr,&pending);}
        catch(const std::runtime_error &){cancelled=true;}
        check(cancelled && !pending.cache && pair.generated==saved,"cancel leaves the last complete route cache intact");
        pair.heights.set(pair.column(-72,0),60);
        verify(0,"next brush includes edits skipped by a cancelled rebuild");
    }
    {
        auto large=opts;
        large.width=large.depth=512;
        auto ridge=World::create(large);
        ridge.creation.waterNodes={{"a","A",{-180,26,0},3,2},{"b","B",{180,26,0},3,2}};
        ridge.creation.waterEdges={{"r","a","b","natural",55}};
        check(ridge.rebuildCreation(error),"long reach builds on flat ground");
        // The 2-block coarse grid misses every cell of this ridge.
        for(int z=-10;z<=10;++z)ridge.heights.set(ridge.column(7,z),90);
        check(ridge.rebuildCreation(error) && !ridge.generated->channels->routes.reused &&
              ridge.generated->channels->cuts.value("r")==0 && ridge.height(7,0)==90,
              "natural channel detours around a ridge missed by the coarse grid");
        const auto &surface=ridge.generated->channels->top;
        bool bypass=false;
        for(int z=-64;z<=64;++z)if(std::abs(z)>10 && surface.contains(ridge.column(7,z)))bypass=true;
        check(bypass,"narrow ridge is crossed outside its ends");
        ridge.creation.waterEdges.front().meander=0;
        check(!ridge.rebuildCreation(error) && error.contains("下切"),"straight mode preserves its cut limit");
    }
    {
        auto slope=World::create(opts);
        for(int z=-4;z<=4;++z)for(int x=-68;x<=68;++x)
            slope.heights.set(slope.column(x,z),26+(68-x)/8);
        auto &water=slope.creation;
        water.waterNodes={{"a","A",{-64,42,0},3,1},{"b","B",{64,26,0},3,1}};
        water.waterEdges={{"r","a","b","auto",0}};
        for(auto mode:{"auto","natural","river"}) {
            water.waterEdges.front().mode=mode;
            check(slope.rebuildCreation(error),"one-deep stepped river builds");
            const auto &surface=slope.generated->channels->surface;
            int steps=0;
            for(int x=-63;x<=64;++x) {
                const auto &left=surface.at(slope.column(x-1,0)),&right=surface.at(slope.column(x,0));
                const int y=std::min(left.curtain,right.curtain);
                steps+=left.level!=right.level;
                check(y>std::max(left.bed,right.bed) && slope.block(x-1,y,0)==Water && slope.block(x,y,0)==Water,
                      "one-deep steps share wet voxel faces");
                check(!left.fallChannel && !right.fallChannel && left.curtain==left.level && right.curtain==right.level,
                      "gentle steps stay brushable and retain their water levels");
            }
            check(steps>8,"sloping fixture exercises many shallow transitions");
        }
        water.bedEdits.insert({0,0},{"r",50});
        check(slope.rebuildCreation(error) && slope.channel(slope.column(0,0))->bed==50 &&
              slope.channel(slope.column(0,0))->curtain<50,"face repair respects manually dried cells");
    }
    {
        auto gorge=World::create(opts);
        // Straight across the scarp drops 72 blocks. The only gentle descent
        // starts 48 blocks to the side, beyond the old 32-block search.
        for(int z=-128;z<128;++z)for(int x=-128;x<128;++x) {
            int h=x<0?98:26;
            if(z>=48 && z<=72)h=std::clamp(62-x/2,26,98);
            gorge.heights.set(gorge.column(x,z),h);
        }
        auto &water=gorge.creation;
        water.waterNodes={{"a","A",{-102,98,0},5,2},{"b","B",{102,26,0},5,2}};
        water.waterEdges={{"r","a","b"}};
        check(gorge.rebuildCreation(error),"ordinary drag builds a downhill channel");
        auto first=gorge.generated->channels;
        const auto points=first->lines.value("r");
        int drop=0,rise=0;
        bool valley=false;
        for(const auto &[i,c]:first->surface)if(c.level>c.bed && c.owner=="r") {
            drop=std::max(drop,c.curtain-c.level);
            valley|=i%256==128 && i/256>=176;
        }
        for(size_t i=1;i<points.size();++i)rise+=points[i].y()>points[i-1].y();
        std::cout<<"auto river: maximum curtain "<<drop<<", route points "<<points.size()<<std::endl;
        check(points.size()>10 && valley && drop<4 && !rise && !first->guides.contains("r") &&
              !gorge.channel(gorge.column(0,0)),"side valley avoids cliff, routes downhill without a forced fall");
        auto divided=water;
        check(splitWater(gorge,divided,"r","c","s",error) && divided.waterNodes.back().position.z()>=48,
              "new bend sits on the actual curved reach");
        std::swap(water.waterEdges.front().from,water.waterEdges.front().to);
        check(gorge.rebuildCreation(error)&&first->top==gorge.generated->channels->top &&
              gorge.generated->channels->routes.reused==1,"reverse drawing reuses the same canonical valley");
        water.waterNodes.push_back({"d","D",{-104,98,-50},5,2});
        water.waterEdges.push_back({"branch","a","d"});
        check(gorge.rebuildCreation(error) && gorge.generated->channels->routes.reused==1,
              "new branch preserves existing route");
        water.waterNodes.back().position.setZ(-63);
        check(gorge.rebuildCreation(error) && gorge.generated->channels->routes.reused==1,
              "moving one endpoint reroutes only its incident edge");
        auto fresh=gorge;
        fresh.generated.reset();
        check(fresh.rebuildCreation(error) && fresh.generated->channels->top==gorge.generated->channels->top &&
              fresh.generated->channels->lines==gorge.generated->channels->lines,"warm edit matches cold route");
        const auto caller=std::this_thread::get_id();
        std::atomic_bool workerCallback{false};
        fresh.generated.reset();
        RiverRoutes pending;
        bool cancelled=false;
        try {
            carveWater(fresh,[&]{
                if(std::this_thread::get_id()!=caller)workerCallback=true;
                throw std::runtime_error("cancel");
            },nullptr,nullptr,nullptr,&pending);
        } catch(const std::runtime_error &) {cancelled=true;}
        check(cancelled && !workerCallback && !pending.cache,"cancellation never publishes a partial route cache");
        water.waterNodes.pop_back();
        water.waterEdges.pop_back();
        ++gorge.seaLevel;
        check(gorge.rebuildCreation(error) && !gorge.generated->channels->routes.reused,
              "sea-level change invalidates valley routing");
        --gorge.seaLevel;
        check(gorge.rebuildCreation(error) && !gorge.generated->channels->routes.reused,
              "undo cannot inherit the alternate sea level");
        water.waterEdges.front().automatic=true;
        water.waterEdges.front().locked=true;
        CreationState saved;
        check(loadCreation(saveCreation(water),saved,error)&&saved==water,"pre57 network stays editable");
        int calls=0;bool aborted=false;
        try {carveWater(gorge,[&]{if(++calls==6)throw std::runtime_error("stop");});}
        catch(const std::exception &){aborted=true;}
        check(aborted && calls==6,"local drainage can be interrupted");
        for(int z=48;z<=72;++z)for(int x=-128;x<128;++x)
            gorge.heights.set(gorge.column(x,z),x<0?98:26);
        check(gorge.rebuildCreation(error) && !gorge.generated->channels->guides.contains("r") &&
              !gorge.generated->channels->routes.reused && gorge.block(-16,98,0)==Water && gorge.block(16,26,0)==Water,
              "unavoidable cliff remains at its real position without an automatic waterfall tool");
        water.waterEdges.front().mode="falls";
        check(gorge.rebuildCreation(error)&&gorge.generated->channels->guides.contains("r"),
              "explicit waterfall retains its handle");
    }
    s.waterNodes={{"a","A",{-102,26,0},5,2},{"b","B",{102,26,0},5,2}};
    s.waterEdges={{"river","a","b","natural",95}};
    if(!w.rebuildCreation(error))throw std::runtime_error(("natural channel "+error).toStdString());
    bool around=false;
    for(int z=42;z<110;++z)around|=w.block(0,26,z)==Water;
    check(around && w.height(0,0)==90,"route beyond original 32 block corridor");
    auto copy=s;
    check(splitWater(w,copy,"river","c","d",error)&&copy.waterNodes.back().position.z()>=42,"split follows actual route");
    s.waterEdges[0].meander=0;
    check(!w.rebuildCreation(error)&&error.contains("下切"),"over-cut channel rejected");
    w=World::create(opts);
    for(int x=-21;x<-7;++x)for(int z=-7;z<8;++z)w.heights.set(w.column(x,z),10);
    WaterNode lake{"lake","Lake",{-12,16,0}};
    lake.lava=true;lake.basin=true;lake.glow=80;
    s.waterNodes={lake,{"river","R",{19,26,0},5,3}};
    if(!w.rebuildCreation(error))throw std::runtime_error(("lava: "+error).toStdString());
    check(w.palette[w.block(-12,16,0)].name=="minecraft:lava" &&
          w.block(-12,17,0)==Air && w.block(-12,20,0)==Air && w.block(19,26,0)==Water,
          "authored lava lake below sea coexists with river");
    {
        QTemporaryDir save;
        const auto path=save.filePath("lava");
        check(save.isValid(),"local mixed export directory");
        const auto result=exportMinecraft(w,path,nullptr,{},QRect(-32,-16,64,32));
        check(result.ok && result.chunks==8,"mixed lava and water export");
    }
    auto ch=w.generated->channels;
    check(!ch->top.contains(w.column(-12,0)) && ch->top.contains(w.column(19,0)) && w.columnTop(-12,0,10)==16,
          "lava surface visible without registering a reflection level");
    CreationState loaded;
    check(loadCreation(saveCreation(s),loaded,error)&&loaded==s,"fluid state roundtrip");
    auto malformed=lake.toJson();
    malformed["fluid"]=QJsonObject{{"speed",0}};
    check(!WaterNode::fromJson(malformed,lake,error),"invalid flow speed rejected");
    auto &flow=s.waterNodes.front();
    flow.crust=100;
    check(w.rebuildCreation(error)&&w.palette[w.block(-12,16,0)].name=="minecraft:blackstone" &&
          w.palette[w.block(-12,15,0)].name=="minecraft:lava","crust keeps hot interior");
    flow.crust=0;flow.lava=false;
    check(w.rebuildCreation(error)&&w.block(-12,16,0)==Water,"revert to water");
    w=World::create(opts);
    s.waterNodes={{"z","A",{-52,26,0},5,4},{"m","B",{0,26,0},5,4},{"a","C",{0,26,52},5,4}};
    s.waterEdges={{"ab","z","m","river",0},{"bc","m","a","river",0}};
    for(auto &n:s.waterNodes){n.lava=true;n.cooling=60;n.viscosity=0;}
    check(w.rebuildCreation(error),"connected lava cooling build");
    const auto &surface=w.generated->channels->surface;
    check(surface.at(w.column(0,17)).flowDistance>67 &&
          w.palette[w.block(0,26,17)].name=="minecraft:blackstone" &&
          w.palette[w.block(-52,26,0)].name=="minecraft:lava","cooling follows authored path across flat bends");
    std::reverse(s.waterEdges.begin(),s.waterEdges.end());
    check(w.rebuildCreation(error)&&w.palette[w.block(0,26,52)].name=="minecraft:blackstone",
          "cooling independent of reach iteration order");
    s.waterEdges.clear();
    s.waterNodes={{"a","Lava",{0,26,0},5,3},{"b","Water",{5,26,0},5,3}};
    s.waterNodes[0].lava=true;s.waterNodes[0].contact=1;
    check(w.rebuildCreation(error) && w.palette[w.block(2,26,0)].name=="minecraft:obsidian" &&
          w.block(3,26,0)==Water && w.palette[w.block(1,26,0)].name=="minecraft:lava","contact seals only molten border");
}
}
