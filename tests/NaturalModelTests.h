#pragma once
#include "core/TerrainErosion.h"
#include "core/TerrainRivers.h"
#include "core/VectorBlocks.h"
#include "core/World.h"
#include <QFile>
#include <QTemporaryDir>
#include <stdexcept>

// A weather graph is evaluated once per terrain, before the scene is
// partitioned. A curved gorge places both rock faces and their deposits
// across the boundary. The source is deliberately rectangular.
inline wb::World weatherPartitionFixture(int side) {
    using namespace wb;
    auto image=std::make_shared<HeightmapData>();
    image->width=side*2-1;
    image->depth=side;
    for(int z=0;z<side;++z)for(int x=0;x<image->width;++x) {
        const double s=(x-side+1)*2./(side-1);
        const double d=std::abs((z*2./(side-1)-1.)*1024.-74.*std::sin(3.*s));
        const double h=450.+.176327*std::min(d,200.)+1.428148*std::max(0.,d-200.);
        image->values.push_back(uint16_t(std::round(65535.*h/3333.)));
    }
    image->buildBounds();
    TerrainInstance t;
    t.id="gorge";t.name="Gorge";t.image=t.original=image;t.feather=0;
    t.x=-128;t.z=-64;t.width=257;t.depth=129;t.low=0;t.high=208;
    PcgGraph graph;
    graph.id=t.id;graph.name="Curved gorge";
    graph.nodes={{"bed","grayscale",{}},{"slide","weather",{{"iterations",36},{"repose",30},
        {"production",.63},{"massBalance",.2},{"talusSize",.2},{"talusScour",.1}}},
        {"height","output_height",{}},{"scree","output_talus_mask",{}},
        {"color","palette",{{"component",1},{"colorA",0x484249},{"colorB",0xe3c798}}},
        {"face","output_albedo",{}}};
    graph.connections={{"bed","value","slide","value"},{"slide","value","height","value"},
        {"slide","field3","scree","value"},{"slide","field3","color","value"},
        {"color","value","face","value"}};
    std::atomic_bool stop{false};
    QString error;
    if(!bakeTerrain(t,graph.toJson(),error,stop,image->width) || !t.material[5] || !t.hasAlbedo())
        throw std::runtime_error(("weather partition bake "+error).toStdString());
    const auto &talus=t.material[5]->values;
    if(*image==*t.image || *std::min_element(talus.begin(),talus.end())==*std::max_element(talus.begin(),talus.end()))
        throw std::runtime_error("empty rockfall or constant coverage");
    auto scene=World::create(WorldOptions{256,42,-60,24,0,true,128});
    scene.heights.instances.push_back(t);
    scene.refreshTerrainCells();
    PcgGraph layers;
    layers.id="terrain-paint";layers.name="Terrain paint";layers.surfaceMaterial=true;
    layers.nodes={{"field","scene_color",{}},{"weight","constant",{{"value",1}}},
        {"edit","edit_mask",{}},{"mark","rgb_join",{{"a",.99},{"b",.12},{"t",.02}}},
        {"paint","color_layers",{}},{"map","color_blocks",{{"blend",.4},{"patchSize",5}}},
        {"out","output_surface",{{"block","minecraft:stone"},{"under","minecraft:dirt"},{"depth",3},
        {"alternatives",QJsonArray{QJsonObject{{"block","minecraft:sand"},{"weight",1}}}}}}};
    layers.connections={{"field","value","paint","a"},{"mark","value","paint","b"},
        {"edit","value","paint","t"},{"paint","value","map","value"},
        {"weight","value","out","value"},{"map","value","out","t"}};
    PcgVolume v;
    v.id="layer";v.graphId=layers.id;v.scope="scene";
    v.min={-128,-63,-64};v.max={128,319,64};
    scene.creation.graphs={layers};scene.creation.volumes={v};
    if(!scene.rebuildCreation(error))throw std::runtime_error(("weather paint "+error).toStdString());
    return scene;
}

inline void checkWeatherPartitions() {
    using namespace wb;
    auto require=[](bool ok,const char *msg){if(!ok)throw std::runtime_error(msg);};
    const auto whole=weatherPartitionFixture(65);
    auto tiled=whole;
    QString error;
    auto region=[](const char *id,int x) {
        return QJsonObject{{"id",id},{"x",x},{"z",-64},{"width",128},{"depth",128}};
    };
    require(tiled.applyLayout({{"regions",QJsonArray{region("west",-128),region("east",0)}}},error)
         && tiled.heights.partitions && tiled.heights.partitions->owner(-1,0)!=tiled.heights.partitions->owner(0,0),
         "gorge straddles two regions");
    auto compare=[&](const World &other) {
        for(const auto &[key,page]:other.generated->paint) {
            auto i=tiled.generated->paint.find(key);
            require(i!=tiled.generated->paint.end() && page->baseColors.size()==4096 &&
                page->baseColors==i->second->baseColors,"partition changed scree paint");
        }
        for(int z=-64;z<64;++z)for(int x=-128;x<128;++x) {
            const int y=other.height(x,z);
            require(tiled.height(x,z)==y && tiled.block(x,y,z)==other.block(x,y,z),
                    "local rebuild changed gorge relief or top block");
        }
    };
    tiled.generated.reset();
    require(tiled.rebuildCreation(error) && tiled.generated->paint.size()==8,"gorge crosses eight material pages");
    compare(whole);

    // An author may also split already baked maps into distinct assets.
    // Keep the endpoint at x=0 in each half. Each instance must sample its
    // own crop even when they have a common source and touch on a page edge.
    const auto source=tiled.heights.instances.front();
    auto half=[&](int start) {
        auto crop=[&](const TerrainInstance::Image &input) {
            auto out=std::make_shared<HeightmapData>();
            out->width=(input->width+1)/2;
            out->depth=input->depth;
            for(int z=0;z<input->depth;++z) {
                const auto row=input->values.begin()+z*input->width+start*(out->width-1);
                out->values.insert(out->values.end(),row,row+out->width);
            }
            out->buildBounds();
            return out;
        };
        TerrainInstance part;
        part.id=start?"east":"west";part.librarySourceId=source.id;
        part.x=source.x+start*128;part.z=source.z;
        part.width=part.depth=129;part.low=source.low;part.high=source.high;part.feather=0;
        part.image=part.original=crop(source.image);
        for(int k=5;k<9;++k)part.material[k]=crop(source.material[k]);
        return part;
    };
    auto joined=tiled;
    joined.heights.instances={half(0),half(1)};
    joined.refreshTerrainCells();
    joined.generated.reset();
    require(joined.rebuildCreation(error),"render adjoining terrain crops");
    compare(joined);
    auto &west=joined.heights.instances.front();
    west.y=7;
    require(joined.height(-1,0)==whole.height(-1,0)+7 && joined.height(1,0)==whole.height(1,0),
            "changing one cropped instance also moved the other");

    for(int x:{-1,0})tiled.heights.set(tiled.column(x,0),tiled.height(x,0)+4);
    auto full=tiled;
    full.generated.reset();
    require(tiled.rebuildCreation(error,{},false,false,QRect(-1,0,2,1)) && full.rebuildCreation(error)
        && tiled.generated->evaluatedSurfaceColumns==4*4096,"only adjacent pages repainted");
    compare(full);
    for(int x:{-1,0}) {
        const int key=GeneratedCreation::tileKey(x+128,64);
        require(whole.generated->paint.at(key)->baseColors!=tiled.generated->paint.at(key)->baseColors,
            "a cross-region edit must reach both sides");
    }
}

inline void naturalModelChecks() {
    checkWeatherPartitions();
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
    // A shallow gully fills below a blanket of snow. Recomposition
    // changes the surface but must not double-count hidden relief as snow.
    {
        Grid trough(9*9,.5f),surface(9*9),thickness,visibility;
        trough[40]-=.004f;
        QJsonObject winter{{"lineY",0},{"fallDepth",1},{"travel",1},{"angleLimit",80},{"fullCover",2}};
        QString error;
        Op snowfall{9,9,stop,winter,[](const char*)->const Grid* {return nullptr;},&trough,nullptr,surface,
                    1ull<<18,error,0,32,0};
        require(solveSnow(snowfall,{1,1,32,0},&thickness,&visibility) && thickness[40]==1 &&
                visibility[40]==.5f && surface[40]>trough[40]+1./32.,"snow bridge changed depth or coverage");
        winter["removeDepth"]=1.;
        require(solveSnow(snowfall,{1,1,32,0},&thickness,&visibility) && surface==trough,
                "thaw left a phantom snow bridge");
    }
    params={{"lineY",0},{"fallDepth",.75},{"travel",0},{"fullCover",1}};
    Grid baseDepth,baseCover,cutDepth,cutCover;
    require(solveSnow(o,scale,&baseDepth,&baseCover),"depth and coverage baseline");
    params["softCover"]=1;
    require(solveSnow(o,scale,&cutDepth,&cutCover) && cutDepth==baseDepth &&
            cutCover[mid]>baseCover[mid],"coverage curve must not alter snow depth");
    params["removeDepth"]=.5;
    require(solveSnow(o,scale,&cutDepth,&cutCover) && cutDepth[mid]==.25f &&
            cutCover[mid]<.25f && out[mid]==src[mid]+.25f/scale.rise,
            "removal updates height, depth and smooth coverage");
    params["removeDepth"]=1;
    require(solveSnow(o,scale,&cutDepth,&cutCover) && out==src &&
            volume(cutDepth)==0 && volume(cutCover)==0,"snow cannot become negative");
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
    {
        constexpr int side=65;
        Grid heights(side*side),output(side*side),mask(side*side,1.f);
        QJsonObject p{{"iterations",8},{"repose",45},{"production",.7},{"strength",1},
                      {"creep",0},{"depositRate",1}};
        const auto empty=[](const char *)->const Grid *{return nullptr;};
        Op sample{side,side,stop,p,empty,&heights,nullptr,output,1ull<<20,failure,0,64,0};
        const auto solve=[&](const char *name,SnowScale s) {
            failure.clear();
            require(erodeWorld(name,sample,s) && failure.isEmpty(),"metric solver failed");
            return output;
        };
        // A physical cone changes stability when the same raw samples
        // represent twice the height. Halving raw heights restores it.
        const SnowScale normal{1,1,64,0},tall{1,1,128,0};
        for(int z=0;z<side;++z)for(int x=0;x<side;++x)
            heights[z*side+x]=float(std::max(0.,24.-.75*std::hypot(x-32,z-32))/64.);
        require(solve("weather",normal)==heights,"subcritical cone moved");
        const auto collapse=solve("weather",tall);
        require(collapse[32*side+32]<heights[32*side+32],"vertical range must affect repose");
        for(auto &v:heights)v*=.5f;
        require(solve("weather",tall)==heights,"unchanged physical cone must stay stable");

        for(int z=0;z<side;++z)for(int x=0;x<side;++x) {
            heights[z*side+x]=x<32?.75f:.25f;
            if(x==32)mask[z*side+x]=0;
        }
        sample.mask=&mask;
        require(solve("weather",normal)==heights,"long slips crossed an excluded column");
        sample.mask=nullptr;
        auto relaxed=solve("weather",normal);
        const natural::GridMetric cells(side,side,normal);
        double change=0;
        for(int i=0;i<side*side;++i) {
            change+=(relaxed[i]-heights[i])*cells.weight(i);
            require(relaxed[i]>=.25f && relaxed[i]<=.75f,"talus formed a new extremum");
        }
        require(std::abs(change)<1.e-4 && relaxed!=heights,"closed talus volume changed");

        p["iterations"]=32;
        const auto shortSlide=solve("weather",normal);
        p["iterations"]=36;
        const auto looseRock=solve("weather",normal);
        require(shortSlide!=looseRock,"thermal duration truncated at 32 steps");
        p["massBalance"]=.2;
        p["talusScour"]=.15;
        p["talusSize"]=.5;
        p["applyDisplacement"]=0;
        const auto expanded=solve("weather",normal);
        p["field"]=3;
        const auto coverage=solve("weather",normal);
        p["applyDisplacement"]=1;
        require(solve("weather",normal)==coverage && *std::max_element(coverage.begin(),coverage.end())>0,
                "talus mask depends on height displacement");
        p["field"]=1;
        const auto linearTalus=solve("weather",normal);
        for(int i=0;i<side*side;++i) {
            require(linearTalus[i]>=0 && (linearTalus[i]>0)==(coverage[i]>0),
                    "linear talus and visible debris support disagree");
        }
        p["field"]=0;
        const auto scoured=solve("weather",normal);
        require(scoured!=expanded,"grain size and scour did not affect the deposit");
        p["massBalance"]=-.2;
        p["applyDisplacement"]=0;
        const auto packed=solve("weather",normal);
        require(packed!=looseRock && expanded!=looseRock,"mass balance control ignored");
        for(int i=0;i<side*side;++i) {
            const auto exchanged=std::abs(looseRock[i]-heights[i]);
            require(packed[i]<=looseRock[i] && expanded[i]>=looseRock[i] &&
                    expanded[i]<=looseRock[i]+exchanged+1.e-6 && scoured[i]<=expanded[i] &&
                    coverage[i]>=0 && coverage[i]<=1,"thermal dilation or coverage out of bounds");
        }

        p={{"featureScale",12},{"iterations",3},{"bedStrength",0},{"strength",.85},
           {"transport",.6},{"soilDepth",.5},{"soilScour",.75},{"depositRate",.25}};
        const auto bed=solve("erode",normal);
        p["field"]=2;
        const auto cut=solve("erode",normal);
        p["field"]=3;
        const auto fill=solve("erode",normal);
        p["field"]=4;
        const auto stock=solve("erode",normal);
        p["field"]=5;
        const auto bedrock=solve("erode",normal);
        p["field"]=6;
        const auto cutMask=solve("erode",normal);
        p["field"]=7;
        const auto fillMask=solve("erode",normal);
        double budget=0;
        for(int i=0;i<side*side;++i) {
            budget+=(cut[i]-fill[i])*cells.weight(i);
            require(std::abs(bed[i]-heights[i]+cut[i]-fill[i])<1.e-6 &&
                    std::abs(stock[i]-.5/normal.rise+cut[i]-bedrock[i]-fill[i])<1.e-6,
                    "open hillslope water and soil inventories diverged");
            require(cutMask[i]>=0 && cutMask[i]<=1 && fillMask[i]>=0 && fillMask[i]<=1 &&
                    (cut[i]>0)==(cutMask[i]>0) && (fill[i]>0)==(fillMask[i]>0),
                    "normalized erosion output lost the exchange footprint");
        }
        require(budget>0,"open erosion created sediment");
        // Crossing any one of the sheet-activation limits must not change
        // the whole solve or light up a distant visual mask. Use the same
        // input and seed for each pair, including the closed corner.
        {
            const auto saved=p;
            auto endpoint=[&](double carry,double settling,double width,int channel) {
                p["transport"]=carry;
                p["depositRate"]=settling;
                p["featureScale"]=width;
                p["field"]=channel;
                return solve("erode",normal);
            };
            const double e=1.e-6;
            for(int f:{0,2,3,4,5,6,7}) {
                const auto close=[&](const Grid &a,const Grid &b) {
                    return std::equal(a.begin(),a.end(),b.begin(),
                        [](float x,float y){return std::abs(x-y)<2.e-5;});
                };
                require(close(endpoint(0,.25,12,f),endpoint(e,.25,12,f)) &&
                        close(endpoint(.6,1,12,f),endpoint(.6,1-e,12,f)) &&
                        close(endpoint(.6,.25,4,f),endpoint(.6,.25,4+e,f)) &&
                        close(endpoint(0,1,12,f),endpoint(e,1-e,12,f)),
                        "unresolved water sheet caused a discontinuous output");
                // A tiny positive transport value must not reroute an
                // entire tributary after rounding the intermediate surface.
                const auto dry=endpoint(0,.25,12,f);
                const auto full=endpoint(.01,.25,12,f);
                const auto slight=endpoint(.0001,.25,12,f);
                for(size_t i=0;i<dry.size();++i)
                    require(std::abs(slight[i]-dry[i])<=.0003*std::abs(full[i]-dry[i])+1.e-7,
                            "transport onset changed a distant channel");
            }
            for(double width:{4.5,12.}) {
                const auto elevation=endpoint(.005,.995,width,0);
                const auto erosion=endpoint(.005,.995,width,2);
                const auto sediment=endpoint(.005,.995,width,3);
                require(elevation==endpoint(.005,.995,width,0),"transition is not repeatable");
                double residual=0;
                for(int k=0;k<side*side;++k)
                    residual=std::max(residual,std::abs(double(elevation[k])-heights[k]+erosion[k]-sediment[k]));
                require(residual<1.e-6,"sheet transition lost material");
            }
            p=saved;
        }
        // Follow a finite load on an open plain and a shallow bowl. Only
        // the latter has room to receive sediment. No water or soil stock
        // may create additional sediment, even at a masked boundary.
        {
            const auto saved=p;
            const auto before=heights;
            p={{"field",3},{"pathLength",10},{"soilDepth",0}};
            auto unload=[&](bool basin,bool wall,double reach) {
                p["pathLength"]=reach;
                Grid soil(side*side),landed(soil),load(soil),next(soil),low(soil),
                     scratch(soil),arrivals(soil),barrier(side*side,1.f);
                for(int z=0;z<side;++z)for(int x=0;x<side;++x) {
                    const auto k=z*side+x;
                    heights[k]=basin?float(.3+.003*std::hypot(x-32.,z-32.)):.5f;
                    if(x==27)barrier[k]=0;
                }
                sample.mask=wall?&barrier:nullptr;
                sample.out=heights;
                load[32*side+17]=1.f;
                natural::settleRunout(sample,cells,soil,landed,load,next,low,scratch,arrivals,
                                      5,5,5,.5,.25,5);
                double total=0,landedDownstream=0;
                for(int i=0;i<side*side;++i) {
                    require(landed[i]>=0 && landed[i]==soil[i] &&
                            std::abs(sample.out[i]-heights[i]-landed[i])<1.e-6,
                            "runout bed, soil and sediment do not agree");
                    total+=landed[i]*cells.weight(i);
                    if(i%side>=27)landedDownstream+=landed[i]*cells.weight(i);
                }
                require(total<=1.+1.e-6,"a confined basin gained unsupported material");
                sample.mask=nullptr;
                return landedDownstream;
            };
            require(unload(true,false,10)>0 && unload(true,true,10)==0 &&
                    unload(false,false,10)==0 && unload(true,false,0)==0,
                    "suspended sediment missed the basin or crossed a barrier");
            heights=before;
            p=saved;
        }
        p["maskStrength"]=0;
        const auto quiet=solve("erode",normal);
        require(*std::max_element(quiet.begin(),quiet.end())==0,"deposit mask gain ignored");
        p["field"]=0;
        require(solve("erode",normal)==bed,"mask gain changed the bed");
        p["field"]=2;
        require(solve("erode",normal)==cut,"mask gain changed cumulative excavation");
        p["field"]=3;
        require(solve("erode",normal)==fill,"mask gain changed cumulative deposition");
        p["field"]=0;
        p["soilScour"]=-1;
        const auto recycled=solve("erode",normal);
        double returned=0;
        for(int i=0;i<side*side;++i)returned+=(recycled[i]-bed[i])*cells.weight(i);
        require(returned>0,"lower soil scour must return more sediment across the basin");
        p["featureScale"]=0;
        require(solve("erode",normal)!=recycled,"physical feature width ignored");
        p["featureScale"]=12;
        p["soilDepth"]=0;
        p["bedStrength"]=1;
        require(solve("erode",normal)==heights,"an impermeable hillslope produced sediment");
        p["bedStrength"]=0;
        sample.mask=&mask;
        const auto blocked=solve("erode",normal);
        for(int z=0;z<side;++z)require(blocked[z*side+32]==heights[z*side+32],
                                       "hillslope wash changed a protected column");
        sample.mask=nullptr;

        // A sediment pulse moving down a long face should spread onto
        // the shallower apron. Its position, width and integrated volume
        // should stay comparable when the same extent is sampled twice.
        {
            auto apron=[&](int n) {
                const double pitch=128./(n-1);
                Grid slope(n*n),out(n*n),soil(n*n),sediment(n*n),load(n*n),
                     next(n*n),bed(n*n),scratch(n*n),arrivals(n*n);
                for(int z=0;z<n;++z)for(int x=0;x<n;++x) {
                    const double u=x*pitch-64.;
                    slope[z*n+x]=float(.4+(.3*std::max(-u,0.)-.02*std::max(u,0.))/64.);
                }
                out=slope;
                QJsonObject params{{"field",3},{"pathLength",6}};
                QString message;
                Op event{n,n,stop,params,empty,&slope,nullptr,out,1ull<<24,message,0,64,0};
                const natural::GridMetric samples(n,n,{pitch,pitch,64,0});
                load[(n/2)*n+(n-1)/8]=float(1./(pitch*pitch));
                const int radius=int(6./pitch);
                natural::settleRunout(event,samples,soil,sediment,load,next,bed,scratch,arrivals,
                                      radius,radius,6,.25,.25,5);
                double total=0,foot=0,moment=0;
                for(int k=0;k<n*n;++k) {
                    const double mass=sediment[k]*samples.weight(k)*pitch*pitch;
                    const double x=(k%n)*pitch;
                    require(mass>=0 && sediment[k]==soil[k],"transport deposited negative sediment");
                    total+=mass;
                    moment+=x*mass;
                    if(x>=64)foot+=mass;
                }
                require(total<=1.+1.e-6 && foot>.25,"pulse failed to reach the apron or created mass");
                return std::pair{total,moment/total};
            };
            const auto coarse=apron(129);
            const auto fine=apron(257);
            require(std::abs(coarse.first-fine.first)<.02 && std::abs(coarse.second-fine.second)<1.,
                    "doubling the sampling density changed the runout on a fixed slope");
        }

        // The two receiving faces must follow the true fall line, including
        // a 22.5 degree direction midway between cardinal and diagonal edges.
        const auto originalCliff=heights;
        for(const auto spacing:{normal,SnowScale{2.,.75,64.,0.}}) {
            natural::GridMetric metric2(side,side,spacing);
            const int center=32*side+32;
            Drainage basin;
            basin.down.assign(side*side,center+1);
            basin.filled.resize(side*side);
            for(int a=0;a<16;++a) {
                const double u=std::cos(turn*a/16.),v=std::sin(turn*a/16.);
                for(int z=0;z<side;++z)for(int x=0;x<side;++x)
                    basin.filled[z*side+x]=float(.5-((x-32)*spacing.dx*u+(z-32)*spacing.dz*v)/256.);
                const natural::Runoff path(metric2,basin,nullptr,center);
                Grid flow(side*side);
                path.spread(flow,1.);
                double sum=0,dx=0,dz=0;
                for(int k=0;k<int(flow.size());++k) {
                    sum+=flow[k];
                    dx+=flow[k]*(k%side-32)*spacing.dx;
                    dz+=flow[k]*(k/side-32)*spacing.dz;
                }
                require(std::abs(sum-1.)<1.e-6 && std::abs(dx*v-dz*u)<2.e-5 && dx*u+dz*v>0,
                        "water leaves the physical gradient or loses volume");
                heights=basin.filled;
                require(std::abs(natural::crossSlope(sample,metric2,32,32))<1.e-5,
                        "a flat cross section acquired artificial rills");
            }
        }

        // With particles off, reversing or rotating a tilted surface and
        // its shallow side channels must also transform the erosion field.
        auto surface=[&](int rotation,bool flip) {
            for(int z=0;z<side;++z)for(int x=0;x<side;++x) {
                const int u=rotation?z:x,v=rotation?side-1-x:z;
                const int s=flip?side-1-u:u;
                heights[z*side+x]=float(.9-.006*s-.003*v+.004*std::sin(.47*v-.18*s));
            }
        };
        p={{"featureScale",12},{"iterations",1},{"bedStrength",.5},{"strength",.5},
           {"transport",.4},{"particleShare",0},{"depositRate",.25}};
        surface(0,false);
        const auto forward=solve("erode",normal);
        require(forward!=heights,"gradient storm did not affect the test slope");
        for(bool rotate:{true,false}) {
            surface(rotate,!rotate);
            const auto result=solve("erode",normal);
            double deviation=0;
            for(int z=1;z<side-1;++z)for(int x=1;x<side-1;++x) {
                const int ref=rotate?(side-1-x)*side+z:z*side+side-1-x;
                deviation+=std::abs(result[z*side+x]-forward[ref]);
            }
            require(deviation<1.e-3,"rotating or reflecting the hillside changed channel cuts");
        }
        heights=originalCliff;
        // Grain displacement should not terrace every deposit at an
        // exact multiple of the grain diameter.
        p={{"iterations",16},{"repose",34.},{"production",.33},{"creep",.05},
           {"talusSize",.4},{"talusScour",.1},{"applyDisplacement",1}};
        const auto young=solve("weather",normal);
        p["production"]=.8;
        const auto mature=solve("weather",normal);
        double early=0,late=0;
        bool fractional=false;
        for(int i=0;i<side*side;++i) {
            early+=std::abs(young[i]-heights[i]);
            late+=std::abs(mature[i]-heights[i]);
            const auto grains=(mature[i]-heights[i])*normal.rise/.4;
            if(grains>0 && std::abs(grains-std::round(grains))>.02)fractional=true;
        }
        require(early>0 && early<late && fractional,"thermal transfer lost maturity or sub-grain heights");

        // A mature talus fan must spill onto its gentler apron. Check
        // the same physical slope after changing horizontal orientation,
        // including half-cell areas at the rim and a closed boundary.
        p={{"iterations",36},{"repose",30.},{"production",.7},{"strength",.6},
           {"creep",.05},{"depositRate",1},{"applyDisplacement",0}};
        auto apron=[&](bool transpose) {
            for(int z=0;z<side;++z)for(int x=0;x<side;++x) {
                const double i=transpose?z:x;
                heights[z*side+x]=float((12.+std::max(0.,32.-i)*1.25-.19*(i-32.))/64.);
            }
            const auto y=solve("weather",normal);
            double budget=0,delivered=0;
            for(int z=0;z<side;++z)for(int x=0;x<side;++x) {
                const int k=z*side+x;
                const double volume=(y[k]-heights[k])*cells.weight(k);
                budget+=volume;
                if((transpose?z:x)>32)delivered+=volume;
                require(y[k]>=heights.back() && y[k]<=heights.front(),"talus escaped bed extrema");
            }
            require(std::abs(budget)<2.e-4 && delivered>0,"mature talus failed to reach the apron conservatively");
            return y;
        };
        const auto alongX=apron(false),alongZ=apron(true);
        for(int z=0;z<side;++z)for(int x=0;x<side;++x)
            require(std::abs(alongX[z*side+x]-alongZ[x*side+z])<1.e-5,"talus transfer depends on axis order");

        // On a long, initially planar cliff debris can enter the slope
        // before a receiving pocket has formed. Retain all the material.
        p={{"iterations",16},{"repose",34.},{"production",.33},{"strength",.55},
           {"creep",0},{"depositRate",1},{"applyDisplacement",0}};
        for(int z=0;z<side;++z)for(int x=0;x<side;++x)
            heights[z*side+x]=float((side-1-x)/64.);
        const SnowScale cliff{.625,.625,64,0};
        const auto slide=solve("weather",cliff);
        double balance=0,foot=0;
        for(int i=0;i<side*side;++i) {
            const double moved=(slide[i]-heights[i])*cells.weight(i);
            balance+=moved;
            if(i%side>side*3/4)foot+=moved;
        }
        require(foot>0 && std::abs(balance)<2.e-4,"steep planar slide lost its receiving slope or mass");

        // Fresh debris on a continuous cliff must travel beyond the first
        // cell at the toe, even when no local pocket feeds that cell.
        constexpr int toe=38;
        auto cliffWithApron=[&](bool rotate,bool sealed,double apronGrade) {
            for(int z=0;z<side;++z)for(int x=0;x<side;++x) {
                const int i=rotate?z:x;
                heights[z*side+x]=float((10.+1.42*std::max(0,toe-i)-apronGrade*std::max(0,i-toe))/80.);
                mask[z*side+x]=sealed && i==toe?0.f:1.f;
            }
            sample.mask=sealed?&mask:nullptr;
            const auto result=solve("weather",SnowScale{1,1,80,0});
            sample.mask=nullptr;
            double net=0,release=0,fan=0;
            for(int z=0;z<side;++z)for(int x=0;x<side;++x) {
                const int k=z*side+x,i=rotate?z:x;
                const double d=(result[k]-heights[k])*cells.weight(k);
                net+=d;
                if(i>=toe/3 && i<=2*toe/3)release-=d;
                if(i>=toe+4)fan+=d;
                if(sealed && i>=toe)require(result[k]==heights[k],"cliff debris crossed a closed toe");
                require(result[k]>=heights.back() && result[k]<=heights.front(),"rockfall created an extremum");
            }
            require(std::abs(net)<3.e-4,"cliff-to-apron mass changed in a closed domain");
            if(!sealed)require(fan>.1 && release>.1,"the central rock face did not feed the distal apron");
            return result;
        };
        for(double grade:{0.,.18}) {
            const auto east=cliffWithApron(false,false,grade);
            // Crossing zero on the volume control must not switch an
            // entire debris fan on or off.
            for(double change:{-.0001,.0001}) {
                p["massBalance"]=change;
                const auto adjusted=solve("weather",SnowScale{1,1,80,0});
                for(int k=0;k<side*side;++k)
                    require(std::abs(adjusted[k]-east[k])<.0001,"cliff fan jumped at zero expansion");
            }
            p.remove("massBalance");
            const auto south=cliffWithApron(true,false,grade);
            for(int z=0;z<side;++z)for(int x=0;x<side;++x)
                require(std::abs(east[z*side+x]-south[x*side+z])<1.e-5,"cliff fan depends on axis order");
            cliffWithApron(false,true,grade);
        }
        std::fill(mask.begin(),mask.end(),1.f);


        // More production on a sustained cliff should leave a loose
        // layer on the exposed source and a distinct fan below the toe.
        // Neither the layer nor its coverage may depend on displacement.
        p={{"iterations",36},{"repose",30},{"production",.63},{"massBalance",.2},
           {"talusSize",.08},{"talusScour",.04},{"applyDisplacement",1}};
        for(int z=0;z<side;++z)for(int x=0;x<side;++x)
            heights[z*side+x]=float((8.+1.43*std::max(0,toe-x)-.18*std::max(0,x-toe))/80.);
        const SnowScale apronScale{1,1,80,0};
        const auto terrain=solve("weather",apronScale);
        p["field"]=1;
        const auto layer=solve("weather",apronScale);
        p["field"]=3;
        const auto visible=solve("weather",apronScale);
        p["applyDisplacement"]=0;
        require(visible==solve("weather",apronScale),"talus coverage moved with the height toggle");
        p["field"]=1;
        require(layer==solve("weather",apronScale),"talus thickness moved with the height toggle");
        int looseFace=0,looseApron=0;
        for(int i=0;i<side*side;++i) {
            require(layer[i]>=0 && visible[i]>=0 && visible[i]<=1,"invalid mobile layer or coverage");
            if(i%side<toe-4 && terrain[i]<heights[i] && visible[i]>.5f)++looseFace;
            if(i%side>toe+4 && terrain[i]>heights[i] && visible[i]>.5f)++looseApron;
        }
        require(looseFace>side && looseApron>side,"debris did not survive at both ends of the slide");
        // A long run clears the upper rock face. Check the crest and
        // apron separately so a uniform change in mask gain cannot pass.
        for(int steps:{16,36}) {
            p["iterations"]=steps;
            p["applyDisplacement"]=1;
            p["field"]=3;
            const auto cover=solve("weather",apronScale);
            require(cover==solve("weather",apronScale),"non-repeatable rockfall cover");
            double crest=0,foot=0;
            for(int z=0;z<side;++z)for(int j=1;j<=toe/6;++j) {
                crest+=cover[z*side+j];
                foot+=cover[z*side+toe+j];
            }
            const double count=side*(toe/6);
            require(crest<.4*count && foot>.75*count,"mature rockfall buried the crest or starved the toe");
        }

        // Two 55-degree faces share a narrow 10-degree floor. Debris
        // should build an apron without forming a steeper central ridge.
        for(int z=0;z<side;++z)for(int x=0;x<side;++x) {
            const double run=std::abs(z-side/2);
            heights[z*side+x]=float((10.+std::min(run,4.)*.1763+std::max(0.,run-4.)*1.428)/80.);
        }
        for(int steps:{16,36}) {
            p={{"iterations",steps},{"repose",30},{"production",.63},{"massBalance",.2},
               {"talusSize",.08},{"talusScour",.04},{"applyDisplacement",1}};
            const auto valley=solve("weather",apronScale);
            double rise=0;
            for(int k=side;k<side*side;++k) {
                rise=std::max(rise,80.*(valley[k]-heights[k]));
                require(80.*std::abs(valley[k]-valley[k-side])<1.6,"rockfall formed a spike in the gorge");
            }
            require(rise>.5 && rise<5.,"confined apron is empty or overfilled");
        }

        // With an open wet deposit, sum the gross exchange independently
        // at each scale. Each returned load appears in both channels.
        surface(0,false);
        p={{"iterations",3},{"featureScale",14},{"soilDepth",.8},{"transport",.75},
           {"depositRate",.3},{"soilScour",.7},{"particleShare",0},{"strength",.72}};
        for(int levels:{1,3}) {
            p["scales"]=levels;
            p["field"]=0;
            const auto changed=solve("erode",normal);
            p["field"]=2;
            const auto lifted=solve("erode",normal);
            p["field"]=3;
            const auto landed=solve("erode",normal);
            double recycled=0;
            for(int i=0;i<side*side;++i) {
                require(lifted[i]>=0 && landed[i]>=0,"negative gross exchange");
                require(std::abs(changed[i]-heights[i]+lifted[i]-landed[i])<1.e-6,
                        "sediment recirculation changed the volume ledger");
                recycled+=std::min(lifted[i],landed[i]);
            }
            require(recycled>0,"wet regolith was not recycled");
        }

        // The catchment floor depends on relief. Adding an altitude
        // offset alone must leave the pattern of incision unchanged.
        surface(0,false);
        p={{"featureScale",10},{"iterations",3},{"bedStrength",.3},{"strength",.5},
           {"particleShare",0},{"soilDepth",.75},{"transport",.5},{"depositRate",.35}};
        const auto original=solve("erode",normal);
        for(auto &v:heights)v+=.25f;
        const auto raised=solve("erode",normal);
        double offsetError=0;
        for(int k=0;k<side*side;++k)offsetError+=std::abs(raised[k]-original[k]-.25);
        require(offsetError/(side*side)<1.e-5,"altitude offset changed catchment relief");
        p["depositRate"]=0;
        p["field"]=3;
        for(float depth:solve("erode",normal))
            require(depth==0,"dry settling film displaced pre-existing soil");
        heights=originalCliff;

        // A particle footprint wider than its travel distance should not
        // subdivide the rainfall available to the smaller active scales.
        p={{"iterations",1},{"scales",1},{"pathLength",1.5},{"particleShare",1},
           {"strength",1},{"bedStrength",0},{"depositRate",1},{"transport",1}};
        const auto oneBand=solve("erode",normal);
        p["scales"]=4;
        require(oneBand==solve("erode",normal),"unresolved parcel scales altered the result");
        const SnowScale dense{.5,.5,64,0};
        const auto twoBands=solve("erode",dense);
        p["scales"]=1;
        require(twoBands!=solve("erode",dense),"finer spacing failed to resolve the next scale");

        // Feed a whole hillside to each boundary outlet. The retained
        // sediment must spread upstream instead of piling up at the rim.
        for(int z=0;z<side;++z)for(int x=0;x<side;++x)
            heights[z*side+x]=float(1.-x/64.);
        p["particleShare"]=0;p["pathLength"]=32;
        const auto retained=solve("erode",normal);
        change=0;
        for(int i=0;i<side*side;++i) {
            change+=(retained[i]-heights[i])*cells.weight(i);
            require(retained[i]-heights[i]<=1./64.+1.e-6,"outlet formed a sediment spike");
        }
        require(std::abs(change)<1.e-4 && retained!=heights,"closed storm lost sediment");
    }
    o.available=16;
    require(erodeWorld("erode",o,scale) && !failure.isEmpty(),"refuse insufficient storm memory");
}
