#pragma once
#include "core/MapMarkerData.h"
#include "SeamFeatures.h"

// Opt-in, large on-disk fixture. Use the real graph evaluator and project
// serializer, then let the desktop editor import the result into Content.
namespace seam {
using namespace wb;
using Json = QJsonObject;
const std::vector<QRect> plots{
    {3840,-128,128,128},{3584,-256,256,256},{3072,-512,512,512},
    {2048,-1024,1024,1024},{0,-2048,2048,2048},{0,0,4096,4096},
    {-8192,-4096,8192,8192}
};
const QStringList names{"归帆港","盐晶台","风蚀岬","赤砂岭","碧湖高地","霜石原","星环大陆"};

void require(bool ok,const QString &message) {
    if (!ok) throw std::runtime_error(message.toStdString());
}
void makeTerrain(World &w,const QString &folder,QString &error) {
    auto input=std::make_shared<HeightmapData>();
    input->width=input->depth=512;
    QImage stripes(512,512,QImage::Format_Grayscale16);
    for(int z=0;z<512;++z)for(int x=0;x<512;++x) {
        const auto h=quint16(32767+16380*std::sin(x*.025+std::sin(z*.033))+14900*std::cos((x+z)*.036));
        input->values.push_back(h);
        reinterpret_cast<quint16*>(stripes.scanLine(z))[x]=h;
    }
    input->buildBounds();
    const auto file=folder+"/waves.png";
    check(stripes.save(file),"save source raster");
    const auto token=terrain::bindBitmap(file,error,true);
    require(!token.isEmpty(),error);
    std::atomic_bool stop{false};
    QJsonArray audit;
    QMap<QString,int> totals;
    for(int i=0;i<int(plots.size());++i) {
        QSet<QString> types;
        const auto &r=plots[i];
        int n=r.width();
        // The first two plots overlap, the third is detached. A fourth
        // landform cuts across the longest seam, on both sides of X=0.
        const int size[]={n*3/4,n*7/16,n*3/16,768};
        const int left[]={n/16,n*5/16,n*13/16,-384};
        const int top[]={n/16,n*7/16,n*13/16,1024};
        for(int j=0;j<(i==5?4:3);++j) {
            TerrainInstance t;
            t.id=QString("seam-%1-%2").arg(n).arg(j);
            t.name=QString("%1 · %2 · %3").arg(n).arg(names[i],QStringList{"主峰","叠岭","离岛","跨区山口"}[j]);
            t.x=r.x()+left[j];t.z=r.y()+top[j];
            t.width=t.depth=size[j];t.low=8;t.high=std::clamp(n/(j==2?6:3)+40,64,190)+j*4;
            t.feather=2;t.blend=j==1?4:0;
            t.image=t.original=input;
            const int family=(i+j)%4;
            auto graph=continents::province(family,t,token);
            for(auto &node:graph.nodes) {
                if(node.type=="worldheight"){node.parameters["min"]=t.low+10;node.parameters["max"]=t.high-8;}
                if(node.parameters.contains("seed"))node.parameters["seed"]=node.parameters["seed"].toInt()+71*i+131*j;
            }
            const auto recipe=graph.toJson();
            require(validateDraft(recipe,error),error);
            clearTerrainCache();
            int visited=0;
            auto inspect=[&](const QString &id,const QString &type,const terrain::Grid &g,const terrain::Grid *before,double ms) {
                ++visited;
                types.insert(type);
                ++totals[type];
                float lo=1.e30f,hi=-1.e30f;
                size_t changed=0;
                for(size_t k=0;k<g.size();++k) {
                    if(!std::isfinite(g[k]))throw std::runtime_error("nonfinite terrain sample");
                    lo=std::min(lo,g[k]);hi=std::max(hi,g[k]);
                    if(before && g[k]!=(*before)[k])++changed;
                }
                const bool active=(hi>lo || type=="constant") && (!before || type.startsWith("output_") || changed);
                audit.append(Json{{"terrain",t.id},{"id",id},{"type",type},{"ms",ms},{"min",lo},{"max",hi},
                                  {"changed",qint64(changed)},{"active",active}});
                if(!active)std::cout<<"inspect "<<t.id.toStdString()<<" "<<id.toStdString()<<" "<<lo<<" "<<hi<<std::endl;
            };
            int edge=std::clamp(t.width,384,j==0?1024:512);
            require(bakeTerrain(t,recipe,error,stop,edge,{},w.seaLevel,0,inspect),error);
            check(visited==graph.nodes.size(),"disconnected terrain graph");
            for(const auto &image:t.rasters())if(image) {
                auto range=std::minmax_element(image->values.begin(),image->values.end());
                check(*range.second>*range.first,"flat output raster");
            }
            if(j==0) {
                auto snow=t;
                snow.original=t.image;
                const auto extra=continents::snowGraph(snow);
                visited=0;
                require(bakeTerrain(snow,extra.toJson(),error,stop,edge,{},w.seaLevel,0,inspect),error);
                check(visited==extra.nodes.size() && snow.snowDepth && snow.snowCover,"atlas snow graph");
            }
            w.heights.instances.push_back(t);
        }
        QMap<QString,int> extra;
        QJsonArray extraAudit;
        continents::supplementalChecks(terrainCatalog(),input,stop,extra,extraAudit);
        for(auto it=extra.cbegin();it!=extra.cend();++it) {
            check(it.value()>=2,"two supplemental atlas recipes");
            totals[it.key()]+=it.value();
            types.insert(it.key());
        }
        for(const QJsonValue value:extraAudit) {
            auto row=value.toObject();
            row["active"]=row["ok"];
            row["terrain"]=QString("supplement-%1").arg(n);
            audit.append(row);
        }
        for(const auto entry:terrainCatalog()) {
            auto type=entry.toObject()["type"].toString();
            require(types.contains(type),"terrain type missing in "+names[i]+" "+type);
        }
        std::cout<<"plot "<<n<<" types "<<types.size()<<" total nodes "<<audit.size()<<std::endl;
    }
    clearTerrainCache();
    QSaveFile record(folder+"/nodes.json");
    auto bytes=QJsonDocument(audit).toJson();
    check(record.open(QIODevice::WriteOnly)&&record.write(bytes)==bytes.size()&&record.commit(),"write node audit");
    for(auto row:audit)check(row.toObject()["active"].toBool(),"constant output or inactive node");
    require(validateTerrain(w.heights.instances,error),error);
    w.refreshTerrainCells();
}

void mark(World &w,QString &error) {
    QJsonArray marks;
    auto add=[&](QString kind,QString name,QJsonArray xy,Json params={}) {
        params["id"]="atlas-"+QString::number(marks.size()+1);
        params["name"]=name;params["kind"]=kind;params["points"]=xy;marks.append(params);
    };
    const QStringList biomes{"beach","stony_shore","meadow","badlands","forest","snowy_slopes","taiga"};
    for(int i=0;i<int(plots.size());++i) {
        const auto r=plots[i];
        auto at=[&](int a,int b){return QJsonArray{r.x()+r.width()*a/32,r.y()+r.width()*b/32};};
        auto id=QString("atlas_%1").arg(r.width());
        add("place",names[i],{at(4,8),at(14,4),at(22,7),at(24,15),at(13,21),at(4,15)},
            {{"regionId",id+"_place"},{"priority",1},{"greeting","进入"+names[i]},{"farewell","离开"+names[i]},
             {"subtitle",QString("%1 格分区").arg(r.width())},{"protect",false}});
        add("region",names[i]+"保护区",{at(8,14),at(14,10),at(21,14),at(18,19),at(22,23),at(9,24)},
            {{"regionId",id+"_keep"},{"priority",20},{"protect",true},{"minY",-32},{"maxY",248}});
        add("biome",names[i]+"群系",{at(13,17),at(23,11),at(26,19),at(18,26),at(10,25)},
            {{"biome","minecraft:"+biomes[i]},{"priority",5}});
        add("note",QString("%1 · 离岛").arg(r.width()),QJsonArray{QJsonValue(at(29,29))},{{"note","主峰与叠岭相交，东南离岛独立。"}});
    }
    add("region","双界山口", {QJsonArray{-252,1256},QJsonArray{88,1096},QJsonArray{280,1370},
        QJsonArray{90,1464},QJsonArray{136,1650},QJsonArray{-184,1628}},
        {{"regionId","atlas_pass"},{"protect",true},{"priority",30},{"greeting","跨过分区接缝"}});
    add("fill","外海",{QJsonArray{2560,-1536},QJsonArray{3071,-1025}},{{"mode","ocean"},{"priority",1}});
    add("fill","虚空窗",{QJsonArray{2688,-1408},QJsonArray{2815,-1281}},{{"mode","void"},{"priority",2}});
    add("fill","种子区",{QJsonArray{2880,-1408},QJsonArray{3007,-1281}},{{"mode","vanilla"},{"priority",2}});
    QPoint start;
    for(int radius=0;radius<=200 && start.isNull();++radius) {
        for(int z=-radius;z<=radius && start.isNull();++z)for(int x=-radius;x<=radius;++x) {
            if(std::max(std::abs(x),std::abs(z))!=radius)continue;
            mapdata::Shape point;
            auto p=QPoint(0,1408)+QPoint(x,z);
            if(w.height(p.x(),p.y())<24)continue;
            point.points.push_back(p);
            int y=0;
            if(mapdata::spawnLocation(w,point,y,error)&&y==w.height(p.x(),p.y())+1) {start=p;break;}
        }
    }
    check(!start.isNull(),"spawn on dry ground near seam");
    add("spawn","山口营地",QJsonArray{QJsonValue(QJsonArray{start.x(),start.y()})},{{"yaw",35}});
    auto layout=w.layout;
    layout["markers"]=marks;
    require(w.applyLayout(layout,error),error);
    require(validateMapSpawn(w,error),error);
    std::cout<<"spawn "<<start.x()<<" "<<start.y()<<" markers "<<marks.size()<<std::endl;
}
void run(const QString &folder) {
    QTemporaryDir settings;
    check(settings.isValid()&&!folder.isEmpty()&&!QFileInfo::exists(folder)&&QDir().mkpath(folder),
          "seam benchmark requires an unused output folder");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,settings.path());
    auto w=World::create(WorldOptions{128,3199,16,8,0,true,128});
    QJsonArray regions;
    for(int i=0;i<int(plots.size());++i) {
        const auto r=plots[i];
        regions.append(Json{{"id","zone-"+QString::number(r.width())},{"name",names[i]},
            {"x",r.x()},{"z",r.y()},{"width",r.width()},{"depth",r.height()},{"extend",true}});
    }
    QString error;
    QElapsedTimer timer;timer.start();
    require(w.applyLayout({{"regions",regions},{"outside","vanilla"},{"seed64","4182907417"}},error),error);
    w.environment.enabled=true;
    w.environment.water=true;
    makeTerrain(w,folder,error);
    std::cout<<"terrain "<<timer.elapsed()<<" ms"<<std::endl;
    addSeamFeatures(w,plots);
    require(w.rebuildCreation(error),error);
    checkSeamFeatures(w);
    std::cout<<"scatter "<<w.generated->scatterPoints.size()<<" objects "<<w.generated->objects.size()
             <<" volumes "<<w.creation.volumes.size()<<" water "<<w.creation.waterNodes.size()
             <<" river edges "<<w.creation.waterEdges.size()<<" road edges "<<w.creation.roadEdges.size()<<std::endl;
    for(const auto &v:w.creation.volumes)if(v.id.startsWith("seam-paint-"))
        std::cout<<v.id.toStdString()<<" "<<(v.min.x()+v.max.x())/2<<" "<<(v.min.z()+v.max.z())/2<<std::endl;
    mark(w,error);
    w.savedCamera={{"position",QJsonArray{260,520,1970}},{"yaw",-25},{"pitch",-37}};
    const auto file=folder+"/SeamAtlas.wbench";
    require(saveProject(file,w,error),error);
    World copy;
    require(loadProject(file,copy,error),error);
    check(w.heights.instances==copy.heights.instances&&copy.layout==w.layout&&copy.width==12288&&copy.depth==8192,
          "terrain and markers round trip");
    require(validateMapSpawn(copy,error),error);
    checkSeamFeatures(copy);
    mapdata::Markers regionsCheck;
    require(regionsCheck.parse(copy.layout,error),error);
    check(regionsCheck.guards.size()==15&&regionsCheck.biomes.size()==7&&regionsCheck.fills.size()==3&&
          regionsCheck.spawn.has_value(),"all marker categories reload");
    const auto yaml=mapdata::regionFile(regionsCheck.guards,QRect(copy.originX,copy.originZ,copy.width,copy.depth),false);
    check(yaml.contains("atlas_pass")&&yaml.contains("atlas_128_keep")&&yaml.contains("atlas_8192_place"),
          "exported WorldGuard regions");
    QFile report(folder+"/regions.yml");
    check(report.open(QIODevice::WriteOnly)&&report.write(yaml)==yaml.size(),"save region export");
    std::cout<<"project "<<QFileInfo(file).size()<<" bytes, total "<<timer.elapsed()<<" ms"<<std::endl;
}
} // namespace seam
