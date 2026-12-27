#pragma once
#include "core/TerrainErosion.h"
#include "core/TerrainRivers.h"
#include "core/VectorBlocks.h"
#include "core/WorldCreation.h"
#include <QFile>
#include <QTemporaryDir>
#include <stdexcept>

inline void naturalModelChecks() {
    using namespace wb::terrain;
    auto require=[](bool ok,const char *msg){if(!ok)throw std::runtime_error(msg);};
    constexpr int w=11,h=9,n=w*h,mid=4*w+5;
    const SnowScale scale{2,1,32,0};
    const natural::GridMetric metric(w,h,scale);
    Grid src(n),out(n),rain(n),hard(n),domain(n,1.f);
    Grid guide(n),factor(n),sources(n);
    bool useCurve=false,useSource=false;
    QJsonObject params;
    QString failure;
    std::atomic_bool stop{false};
    const auto input=[&](const char *id)->const Grid *{
        const auto key=QByteArray(id);
        if(key=="rain" || key=="supply")return &rain;
        if(key=="hardness")return &hard;
        if(key=="domain")return &domain;
        if(key=="guide")return &guide;
        if(key=="depthMap" && useCurve)return &factor;
        if(key=="sources" && useSource)return &sources;
        return nullptr;
    };
    Op o{w,h,stop,params,input,&src,nullptr,out,1ull<<20,failure,0,32,0};
    o.dx=scale.dx;o.dz=scale.dz;o.rise=scale.rise;
    auto run=[&](const QString &op){
        Drainage d;
        failure.clear();
        const bool known=erodeWorld(op,o,scale) || drainageWorld(op,o,d,scale) || rivers(op,o);
        require(known && failure.isEmpty(),"natural model execution failed");
        for(float v:out)require(std::isfinite(v),"non-finite natural model output");
        return out;
    };
    auto volume=[&](const Grid &g){
        double total=0;
        for(int i=0;i<n;++i)total+=g[i]*metric.weight(i)*scale.dx*scale.dz;
        return total;
    };
    for(int z=0;z<h;++z)for(int x=0;x<w;++x)src[z*w+x]=float(w-x)/w;
    rain[mid]=1;
    params={{"convergence",0},{"rawArea",1}};
    auto single=run("flow");
    require(single[mid+1]==2 && single[mid+w+1]==0,"single receiver uses the steepest world descent");
    params["convergence"]=1.5;
    auto split=run("flow");
    require(split[mid+w+1]>0 && split[mid+1]<2,"rain spreads along multiple downhill directions");
    double exits=0;
    for(int z=0;z<h;++z)for(int x=0;x<w;++x)
        if(!x||!z||x==w-1||z==h-1)exits+=split[z*w+x];
    require(std::abs(exits-2)<1.e-5,"contributing area conserved at outlets");
    const auto moist=run("moisture");
    std::fill(rain.begin(),rain.end(),0.f);
    auto dry=run("moisture");
    require(dry[mid+1]==0 && moist[mid+1]>0,"rain raises wetness downstream");
    params={{"iterations",2},{"strength",1},{"depositRate",1},{"transport",1}};
    require(run("erode")==src,"zero rainfall does not erode");
    rain[mid]=1;
    std::fill(hard.begin(),hard.end(),1.f);
    require(run("erode")==src,"hard bedrock resists hydraulic erosion");
    std::fill(hard.begin(),hard.end(),0.f);
    const auto eroded=run("erode");
    params["field"]=2;
    const auto wear=run("erode");
    params["field"]=3;
    const auto deposit=run("erode");
    require(wear[mid]>0 && deposit[mid+5]>0,"sediment passes several cells before settling");
    require(std::abs(volume(src)-volume(eroded))<1.e-4,"all suspended mass settles when retention is one");
    for(int k=0;k<n;++k)
        require(std::abs(eroded[k]-src[k]+wear[k]-deposit[k])<1.e-6,"cumulative hydraulic exchange balances");
    std::fill(src.begin(),src.end(),.25f);
    src[mid]=.875f;
    params={{"iterations",3},{"talus",0},{"production",0},{"depositRate",1},{"strength",1}};
    require(run("weather")==src,"no debris manufactured in slide-only mode");
    params["debris"]=2;
    const auto moved=run("weather");
    require(moved[mid]<src[mid] && std::abs(volume(src)-volume(moved))<1.e-4,"thermal debris stays in domain");
    params["field"]=1;
    const auto debris=run("weather");
    require(std::abs(volume(debris)-2.*(w-1)*(h-1)*2./scale.rise)<1.e-5,"mobile inventory conserved");
    std::fill(src.begin(),src.end(),.75f);
    for(int z=2;z<h-2;++z)for(int x=2;x<w-2;++x)src[z*w+x]=.25f;
    src[w+5]=.5f;src[5]=.125f;
    params={{"field",0}};
    require(run("drainage")[mid]==.5f,"closed basin fills to saddle");
    params["breach"]=9;
    const auto notch=run("drainage");
    require(notch[mid]==.25f && notch[w+5]==.25f,"lower excavation cost opens a shallow notch");
    params["breach"]=4;
    require(run("drainage")[mid]==.5f,"depth cap protects a high sill");
    std::fill(src.begin(),src.end(),.25f);
    params={{"lineY",0},{"fallDepth",1},{"travel",1},{"angleLimit",70},
            {"fullCover",1},{"drift",1},{"windDirection",0}};
    Grid left,right;
    require(solveSnow(o,scale,&right,nullptr),"eastward snow");
    params["windDirection"]=180;
    require(solveSnow(o,scale,&left,nullptr),"westward snow");
    require(right[mid+1]>left[mid+1] && left[mid-1]>right[mid-1] &&
            std::abs(volume(right)-2)<1.e-6,"wind reverses while maintaining snow volume");
    std::fill(rain.begin(),rain.end(),1.f);
    for(int z=0;z<h;++z)for(int x=0;x<w;++x) {
        const int k=z*w+x;
        src[k]=float(.85-.04*x-.015*z+.03*std::sin(x+z));
        guide[k]=float(x)/(w-1);
    }
    params={{"iterations",2},{"strength",1},{"depositRate",1},{"transport",.65},
            {"scales",3},{"particleShare",1},{"soilDepth",.08},{"bedStrength",.3}};
    const auto mixed=run("erode");
    require(mixed==run("erode"),"particle seeds are repeatable");
    params["field"]=2;
    const auto excavation=run("erode");
    params["field"]=3;
    const auto sediment=run("erode");
    params["field"]=4;
    const auto regolith=run("erode");
    params["field"]=5;
    const auto rock=run("erode");
    require(std::abs(volume(mixed)-volume(src))<1.e-4 && volume(rock)>0 && volume(sediment)>0,
            "multi-scale sediment retained in a closed storm");
    for(int k=0;k<n;++k){
        require(std::abs(mixed[k]-src[k]+excavation[k]-sediment[k])<1.e-6 &&
                std::abs(regolith[k]-.08/scale.rise+excavation[k]-rock[k]-sediment[k])<1.e-6,
                "soil and bedrock have independent balances");
    }
    params["field"]=0;params["scales"]=1;
    require(mixed!=run("erode"),"coarse particle footprints change the bed");
    params["scales"]=3;params["particleShare"]=0;
    require(mixed!=run("erode"),"particle erosion augments the catchment solver");
    params={{"iterations",1},{"debris",1},{"production",0},{"repose",85},{"creep",0}};
    require(run("weather")==src,"stable debris below repose");
    params["creep"]=.8;
    const auto creep=run("weather");
    require(creep!=src && std::abs(volume(creep)-volume(src))<1.e-4,"conservative subcritical creep");
    std::fill(src.begin(),src.end(),.5f);
    params={{"start",.25},{"middle",.5},{"end",.75}};
    factor=run("river_params");
    require(factor[0]==.25f && factor[mid]==.5f && factor[w-1]==.75f,"river control knots");
    params={{"width",8},{"depth",4},{"stage",.5},{"bankWidth",2}};
    useCurve=true;
    const auto riverBed=run("river");
    params["field"]=3;
    const auto waterDepth=run("river");
    params["field"]=4;
    const auto level=run("river");
    params["field"]=2;
    const auto bank=run("river");
    require(riverBed[mid]==.4375f && riverBed[mid+2]==.5f &&
            waterDepth[mid]==.03125f && level[mid]==level[mid+1] &&
            bank[mid+2]>.99f && bank[mid]==0,"river curve, cross-section and level in world space");
    hard[mid]=1;
    params["field"]=0;
    require(run("river")[mid]==src[mid],"hardness protects the manual river bed");
    hard[mid]=0;
    useCurve=false;
    params={{"field",0},{"breach",9},{"breachWidth",12}};
    std::fill(src.begin(),src.end(),.75f);
    for(int z=2;z<h-2;++z)for(int x=2;x<w-2;++x)src[z*w+x]=.25f;
    src[w+5]=.5f;src[5]=.125f;
    require(run("drainage")[w+4]<.75f,"a cut has sloping shoulders");
    std::fill(rain.begin(),rain.end(),0.f);
    for(int z=0;z<h;++z)for(int x=0;x<w;++x)src[z*w+x]=float(w-x)/w;
    useSource=true;sources[mid]=1;
    params={{"rawArea",1},{"sourceFlow",7},{"convergence",0}};
    require(run("flow")[mid+2]==7,"point source injects physical area");
    params={{"area",.03},{"width",6},{"stage",1},{"cut",.08}};
    const auto wide=run("waterways");
    params["width"]=0;
    require(wide[mid+w]>.1f && run("waterways")[mid+w]==0,"river width covers adjacent cells");
    params["width"]=6;params["field"]=1;
    const auto bed=run("waterways");
    params["field"]=5;
    const auto depth=run("waterways");
    params["field"]=6;
    const auto head=run("waterways");
    require(depth[mid]>0 && std::abs(depth[mid]+bed[mid]-head[mid])<1.e-6,"hydrology balances water head");
    params["stage"]=0;params["field"]=5;
    require(run("waterways")[mid]<1.e-7,"dry channel stage");
    useSource=false;
    params={{"humidity",.25}};
    std::fill(src.begin(),src.end(),.25f);
    for(int z=0;z<h;++z)for(int x=0;x<w;++x)rain[z*w+x]=x<5?1.f:0.f;
    require(run("moisture")==rain,"a flat rain boundary does not spread across the divide");
    for(int z=0;z<h;++z)for(int x=0;x<w;++x)src[z*w+x]=float(w-x)/w;
    std::fill(rain.begin(),rain.end(),0.f);rain[mid]=1;
    params={{"lineY",0},{"fallDepth",1},{"travel",1},{"angleLimit",45},{"adhesion",.25},{"fullCover",1}};
    Grid slab,local;
    require(solveSnow(o,scale,&slab,nullptr),"snow slab transport");
    params["runout"]=0;
    require(solveSnow(o,scale,&local,nullptr) && slab!=local &&
            std::abs(volume(slab)-2.)<1.e-5,"runout moves snow farther and preserves volume");
    params["runout"]=4;
    domain[mid+1]=0;
    require(solveSnow(o,scale,&slab,nullptr) && slab[mid+1]==0 && slab[mid+2]==0 &&
            std::abs(volume(slab)-2.)<1.e-5,"slabs stop at a void boundary");
    domain[mid+1]=1;
    QJsonArray catalog;
    addRiverOps(catalog);
    require(catalog.size()==2 && catalog.last().toObject()["choices"].toObject()["field"].toArray().size()==7,
            "manual river fields are available in the node catalog");
    const auto oldGet=o.get;
    o.src=nullptr;
    o.get=[](const char*)->const Grid*{return nullptr;};
    params={};
    require(run("river_params").front()<.5f && run("river")[mid]<0,"unwired river preview");
    o.src=&src;o.get=oldGet;
    stop=true;
    const auto frozen=out;
    require(run("river")==frozen && run("erode")==frozen && run("waterways")==frozen,
            "cancelled work leaves the output untouched");
    stop=false;
    {
        // Two ledges over the same X/Z columns joined by a vertical wall.
        // No height field can preserve both surfaces and the empty gap.
        QTemporaryDir tmp;
        require(tmp.isValid(),"block export scratch directory");
        const QString path=tmp.filePath("overhang.schem");
        Grid y{0,0,1,1,0,0,1,1},dx{-4,-1,-2,-7,-4,-1,-2,-7},unused;
        const auto meshInput=[&](const char *id)->const Grid * {
            return QByteArray(id)=="dx"?&dx:nullptr;
        };
        Op mesh{4,2,stop,params,meshInput,&y,nullptr,unused,1ull<<20,failure,-32,-26,0,1,2,6,0};
        require(exportVectorBlocks(path,mesh),"export folded VDM surface to Sponge");
        wb::StructureAsset asset;
        require(wb::importStructure(path,asset,failure) && asset.width==5 && asset.height==7 &&
                asset.depth==3 && asset.blocks.size()==45,"read folded surface through structure importer");
        bool solid[7][3][5]{};
        for(const auto &b:asset.blocks) {
            require(b.state=="minecraft:stone" && !solid[b.y][b.z][b.x],"unique stone shell");
            solid[b.y][b.z][b.x]=true;
        }
        for(int z=0;z<3;++z)for(int x=0;x<5;++x)for(int j=0;j<7;++j)
            require(solid[j][z][x]==(j==0 || j==6 || x==4),"vertical wall and both ledges enclose air");
        auto bytes=[&](){
            QFile f(path);
            require(f.open(QIODevice::ReadOnly),"read back atomic block export");
            return f.readAll();
        };
        const auto snapshot=bytes();
        stop=true;
        require(!exportVectorBlocks(path,mesh) && bytes()==snapshot,"cancel leaves previous structure untouched");
        stop=false;
        mesh.available=16;
        require(!exportVectorBlocks(path,mesh) && bytes()==snapshot,"voxel budget failure leaves previous structure");
        mesh.available=1ull<<20;
        dx.front()=-1024;
        require(!exportVectorBlocks(path,mesh) && bytes()==snapshot,"oversized structure never replaces a valid file");
        dx.front()=std::numeric_limits<float>::quiet_NaN();
        require(!exportVectorBlocks(path,mesh) && bytes()==snapshot,"reject non-finite offset before rasterization");
        failure.clear();
    }
    o.available=16;
    require(erodeWorld("erode",o,scale) && !failure.isEmpty(),"refuse insufficient storm memory");
}
