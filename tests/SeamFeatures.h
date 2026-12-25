#pragma once
#include "core/World.h"
#include "core/WorldPartitions.h"
#include <QJsonArray>
#include <QSet>
#include <algorithm>
#include <cmath>
#include <stdexcept>

// A bounded test site per partition keeps a cold open practical on a 16K canvas.
// Locate it on actual land, including when the coast has shifted under an overlap.
namespace seam_features {
using namespace wb;
inline QPoint findLand(const World &w, const QRect &r, int radius) {
    const QPoint c(r.x()+r.width()/2,r.y()+r.height()/2);
    int best=-1;
    QPoint site=c;
    const int span=r.width()/2-radius-4;
    for (int j=-8;j<=8;++j) for (int i=-8;i<=8;++i) {
        const QPoint p=c+QPoint(i*span/8,j*span/8);
        int score=0;
        for (int v=-3;v<=3;++v) for (int u=-3;u<=3;++u) {
            const int h=w.height(p.x()+u*radius/4,p.y()+v*radius/4);
            if (h>w.seaLevel) score+=300-std::min(120,std::abs(h-64));
        }
        score-=i*i+j*j;
        if (score>best) { best=score; site=p; }
    }
    return site;
}

inline void makeAssets(CreationState &s) {
    StructureAsset fir;
    fir.id="seam-fir"; fir.name="云岭 · 冷杉"; fir.category="open";
    fir.width=fir.depth=5; fir.height=9; fir.pivot={2,0,2};
    for(int y=0;y<7;++y) fir.blocks.push_back({2,y,2,"minecraft:spruce_log[axis=y]"});
    for(int y=3;y<=8;++y) {
        const int r=y==3||y==5 ? 2 : (y==8?0:1);
        for(int z=-r;z<=r;++z) for(int x=-r;x<=r;++x) {
            if ((!x && !z && y<7) || x*x+z*z>r*r+1) continue;
            fir.blocks.push_back({2+x,y,2+z,"minecraft:spruce_leaves[persistent=true]"});
        }
    }
    s.assets.push_back(fir);
    StructureAsset cairn;
    cairn.id="seam-cairn"; cairn.name="风蚀石柱"; cairn.category="open";
    cairn.width=cairn.depth=1; cairn.height=3;
    cairn.blocks.push_back({0,0,0,"minecraft:andesite"});
    cairn.blocks.push_back({0,1,0,"minecraft:cobblestone"});
    cairn.blocks.push_back({0,2,0,"minecraft:mossy_cobblestone"});
    s.assets.push_back(cairn);
    for (bool lit:{false,true}) {
        StructureAsset path;
        path.id=lit ? "seam-lit" : "seam-paving";
        path.name=lit ? "驿道 · 嵌灯" : "驿道 · 石板";
        path.category="open"; path.width=5; path.height=1; path.depth=3;
        path.pivot={2,0,1};
        for(int x=0;x<5;++x) for(int z=0;z<3;++z) {
            if (x!=0 && x!=4)
                path.blocks.push_back({x,0,z,(x+z)%3?"minecraft:stone_bricks":"minecraft:andesite"});
            else if(z==1)
                path.blocks.push_back({x,0,z,lit?"minecraft:sea_lantern":"minecraft:mossy_stone_bricks"});
        }
        s.assets.push_back(path);
    }
    PcgGraph scatter;
    scatter.id="seam-grove"; scatter.name="风蚀石柱与针叶林"; scatter.version=2;
    scatter.nodes={
        {"cluster","community",{{"scale",42},{"threshold",.36},{"feather",.22},{"uiX",0},{"uiY",0}}},
        {"meadow","meadow",{{"min",16},{"max",170},{"maxSlope",55},{"uiX",0},{"uiY",260}}},
        {"stand","multiply",{{"uiX",280},{"uiY",0}}},
        {"trees","output_scatter",{{"assetId",fir.id},{"density",.72},{"spacing",13},{"uiX",560},{"uiY",0}}},
        {"stones","output_scatter",{{"assetId",cairn.id},{"density",.25},{"spacing",15},{"uiX",560},{"uiY",370}}}
    };
    scatter.connections={{"cluster","value","stand","a"},{"meadow","value","stand","b"},
                         {"stand","value","trees","value"}};
    s.graphs.push_back(scatter);
}

inline PcgGraph surface(int index) {
    // Two complementary strata, weathered cliffs, scree pockets and windblown snow.
    // Each stratum keeps its own weighted inclusions at the edge of the transition.
    const QStringList palettes[]={
        {"grass_block","moss_block","coarse_dirt","gravel","andesite"},
        {"sand","sandstone","terracotta","red_sand","granite"},
        {"grass_block","podzol","moss_block","coarse_dirt","stone"},
        {"snow_block","calcite","andesite","gravel","diorite"},
        {"red_sand","orange_terracotta","brown_terracotta","terracotta","granite"},
        {"tuff","basalt","blackstone","deepslate","polished_basalt"},
        {"grass_block","moss_block","podzol","andesite","stone"}
    };
    const auto &palette=palettes[index];
    PcgGraph g;
    g.version=2; g.surfaceMaterial=true; g.id="seam-strata-"+QString::number(index);
    g.name=QString("地貌着色 · %1").arg(128<<index);
    auto block=[&](int i){return "minecraft:"+palette[i];};
    auto paint=[&](QString id,QString source,int lead,int row) {
        QJsonArray choices;
        for(int i=0;i<4;++i) {
            choices.append(QJsonObject{{"block",block((lead+i)%5)},{"weight",i?1:28}});
        }
        g.nodes.push_back({id,"output_surface",{{"block",block(lead)},{"under","minecraft:stone"},
            {"probability",true},{"alternatives",choices},{"depth",3},{"uiX",340},{"uiY",row*330}}});
        if(!source.isEmpty()) g.connections.push_back({source,"value",id,"value"});
    };
    g.nodes={{"patch","noise",{{"scale",12+index*6},{"octaves",3},{"uiX",0},{"uiY",330}}},
             {"rock","cliff",{{"minSlope",28},{"feather",30},{"uiX",0},{"uiY",660}}},
             {"snow","snowline",{{"altitude",148},{"warp",13},{"feather",24},{"uiX",0},{"uiY",990}}}};
    paint("base","",0,0);
    paint("variation","patch",2,1);
    paint("cliff","rock",4,2);
    g.nodes.push_back({"ice","output_surface",{{"probability",true},{"block","minecraft:snow_block"},
                       {"under","minecraft:stone"},{"depth",2},{"uiX",340},{"uiY",990}}});
    g.connections.push_back({"snow","value","ice","value"});
    return g;
}

inline void volumePair(CreationState &s, QPoint p, int radius, int index) {
    const auto g=surface(index);
    s.graphs.push_back(g);
    for(bool forest:{false,true}) {
        const QString tag=QString::number(128<<index);
        PcgVolume v;
        v.id=(forest?"seam-wood-":"seam-paint-")+tag;
        v.name=(forest?"散布 · ":"着色 · ")+tag;
        v.graphId=forest?"seam-grove":g.id;
        v.min={float(p.x()-radius),-63,float(p.y()-radius)};
        v.max={float(p.x()+radius),319,float(p.y()+radius)};
        v.seed=2026+index*117; v.transition=radius*.12f;
        s.volumes.push_back(v);
    }
}

// Shape a closed bowl in the editable height layer. The outside lip blends back
// into the procedural surface. This avoids flood-filling a whole ocean by mistake.
inline void bowl(World &w, QPoint p, int level, int radius, bool lava, bool dry) {
    const int rim=radius+4, end=rim+14;
    for(int z=-end; z<=end; ++z) for(int x=-end; x<=end; ++x) {
        const double d=std::hypot(x,z);
        if(d>end) continue;
        const int k=w.column(p.x()+x,p.y()+z);
        const double inner=std::clamp(d/radius,0.,1.);
        const double outer=std::clamp((d-rim)/14.,0.,1.);
        const double h=level-9+12*inner*inner;
        w.heights.set(k,qRound(std::lerp(h,double(w.heights[k]),outer*outer*(3-2*outer))));
    }
    WaterNode n;
    n.id=dry?"seam-dry":lava?"seam-caldera":"seam-lake";
    n.name=dry?"盐碱地 · 排除海水":lava?"熔岩湖 · 火山口":"冰川湖 · 碧潭";
    n.position={float(p.x()),float(level),float(p.y())};
    n.basin=!dry; n.excludeSea=dry; n.lava=lava;
    n.bed=lava?"minecraft:blackstone":"minecraft:gravel";
    n.bank=2;
    w.creation.waterNodes.push_back(n);
}

// The same connected trunk gets tributaries, automatic terrain routing,
// a prescribed reach and a waterfall. Lava uses a separate system.
inline void watershed(World &w, QPoint c, bool lava) {
    auto &s=w.creation;
    const QString prefix=lava?"seam-lava-":"seam-stream-";
    const int count=lava?7:19;
    auto make=[&](QString id,QPoint p,int width){
        WaterNode n;
        n.id=prefix+id;
        n.name=(lava?"熔岩河 · ":"山溪 · ")+id;
        n.position={float(p.x()),float(w.height(p.x(),p.y())),float(p.y())};
        n.depth=lava?3:4; n.width=width; n.bank=3;
        n.lava=lava;
        n.bed=lava?"minecraft:basalt":"minecraft:gravel";
        n.shore=lava?"minecraft:blackstone":"minecraft:sand";
        n.side=lava?"minecraft:tuff":"minecraft:clay";
        s.waterNodes.push_back(n);
        return n.id;
    };
    auto join=[&](QString a,QString b,QString mode){
        WaterEdge e;
        e.id=prefix+"reach-"+QString::number(s.waterEdges.size());
        e.from=a; e.to=b; e.mode=mode; e.maxCut=384; e.meander=29;
        s.waterEdges.push_back(e);
    };
    QString prior;
    for(int i=0;i<count;++i) {
        const QPoint at=c+QPoint(21*(i-(count-1)/2),qRound(16*std::sin(i*.75)));
        const int width=lava?7:7+2*(i/6);
        auto id=make(QString::number(i+1),at,width);
        if(i) join(prior,id,i%4==0?"river":i%5==0?"natural":"auto");
        prior=id;
        if(!lava && i>0 && i+1<count) {
            const int sign=i%2?1:-1;
            const QPoint source=at+QPoint(-12,sign*48);
            const QPoint upper=source+QPoint(-8,sign*24);
            const QString branch=QString::number(i)+"B";
            const auto mid=make(branch,source,5);
            const auto head=make(branch+"2",upper,4);
            join(head,mid,i==1?"falls":"auto");
            join(mid,id,"auto");
        }
    }
}

// Three independent networks exercise the three stamp operations. Give each
// road a narrow graded shelf so even an abrupt generator seam can be crossed.
inline void road(World &w,QPoint c,int index) {
    const int base=std::clamp(w.height(c.x(),c.y()),w.seaLevel+6,135);
    const int radius=112;
    for(int z=-44;z<=44;++z) for(int x=-radius-18;x<=radius+18;++x) {
        const int k=w.column(c.x()+x,c.y()+z);
        const double taper=std::clamp(std::max(std::abs(x)-radius,std::abs(z)-26)/18.,0.,1.);
        const double grade=base+3*std::sin(x*.051)+2*std::sin(z*.11);
        w.heights.set(k,qRound(std::lerp(grade,double(w.heights[k]),taper*taper*(3-2*taper))));
    }
    auto &s=w.creation;
    QString last;
    for(int i=0;i<=12;++i) {
        RoadNode n;
        n.network="seam-route-"+QString::number(index);
        n.id=n.network+"-"+QString::number(i);
        n.name=QString("%1 · %2").arg(index==0?"相交石道":index==1?"抬升栈道":"开凿沟渠").arg(i+1);
        const auto p=c+QPoint((i-6)*16,qRound(13*std::sin(i*.83)));
        n.followTerrain=index!=1;
        n.position={float(p.x()),float(w.height(p.x(),p.y())+(n.followTerrain?0:3)),float(p.y())};
        n.common.assets={{"seam-paving",7.},{"seam-lit",1.}};
        n.common.density=.55; n.common.bend=47; n.common.widthOverflow=4;
        n.common.seed=91+index; n.common.blend=index==0?"intersect":index==1?"normal":"difference";
        n.settings=n.common;
        if(i==6) { n.individual=true; n.settings.bend=90; n.settings.density=.92; }
        s.roadNodes.push_back(n);
        if(i) s.roadEdges.push_back({"link-"+n.id,last,n.id});
        last=n.id;
    }
}
} // namespace seam_features

inline void addSeamFeatures(wb::World &w, const std::vector<QRect> &regions) {
    if(regions.size()!=7) throw std::runtime_error("Expected seven benchmark regions");
    seam_features::makeAssets(w.creation);
    for(int i=0;i<7;++i) {
        if(regions[i].size()!=QSize(128<<i,128<<i))
            throw std::runtime_error("Benchmark regions must be ordered by side length");
        const int r=std::min(256,(128<<i)/2-8);
        const auto p=seam_features::findLand(w,regions[i],r);
        seam_features::volumePair(w.creation,p,r,i);
        if(i>=4) seam_features::road(w,p+QPoint(0,-146),i-4);
        if(i==4) seam_features::bowl(w,p+QPoint(0,76),w.seaLevel,38,false,true);
        if(i==5) {
            seam_features::bowl(w,p+QPoint(0,141),45,33,true,false);
            seam_features::watershed(w,p,true);
        }
        if(i==6) {
            seam_features::bowl(w,p+QPoint(0,158),38,43,false,false);
            seam_features::watershed(w,p,false);
        }
    }
}

inline void checkSeamFeatures(const wb::World &w) {
    if(!w.generated || !w.heights.partitions) throw std::runtime_error("Missing procedural scene");
    const auto &out=*w.generated;
    int paints=0;
    for(const auto &v:w.creation.volumes) if(v.id.startsWith("seam-paint-")) {
        ++paints;
        const QRect area(int(v.min.x()),int(v.min.z()),int(v.max.x()-v.min.x()),int(v.max.z()-v.min.z()));
        const auto &layout=*w.heights.partitions;
        const int owner=layout.owner(area.center().x(),area.center().y());
        if(owner<0 || !layout.regions[owner].area.contains(area))
            throw std::runtime_error("PCG area straddled a benchmark partition");
        QSet<wb::Block> colors;
        for(int z=area.top();z<=area.bottom() && colors.size()<4;z+=2)
            for(int x=area.left();x<=area.right();x+=2) {
                const int h=w.height(x,z);
                const auto *t=out.paintAt(x-w.originX,h,z-w.originZ);
                if(t && *t==w.block(x,h,z)) colors.insert(*t);
            }
        if(colors.size()<4) throw std::runtime_error(("Insufficient visible paint in "+v.id).toStdString());
        if(std::none_of(out.scatterPoints.begin(),out.scatterPoints.end(),[&](const QVector3D &p){
            return area.contains(qRound(p.x()),qRound(p.z()));
        })) throw std::runtime_error(("No accepted scatter in "+v.id).toStdString());
    }
    if(paints!=7 || out.scatterPoints.empty()) throw std::runtime_error("Missing PCG regions");
    if(w.creation.roadEdges.size()!=36) throw std::runtime_error("Missing road links");
    for(const auto &e:w.creation.roadEdges)
        if(out.roadSamples.value(e.id).size()<2 || out.roadLines.value(e.id).size()<2)
            throw std::runtime_error(("Route failed for "+e.id+" "+out.diagnostics.join(" ")).toStdString());
    if(std::none_of(out.objects.begin(),out.objects.end(),[](const auto &o) {
        return o.placement.assetId=="seam-paving";
    })) throw std::runtime_error("Road structure samples never became objects");
    if(!out.channels || !out.hasMolten || !out.excludedSea || w.creation.waterEdges.size()!=58)
        throw std::runtime_error("Incomplete hydrology");
    QSet<QString> wet;
    for(const auto &n:w.creation.waterNodes) {
        const int x=qRound(n.position.x()),z=qRound(n.position.z());
        if(n.excludeSea) {
            if(!out.excludedSea->contains(x,z) || w.block(x,w.seaLevel,z)!=wb::Air)
                throw std::runtime_error("Sea reached the enclosed salt flat");
            wet.insert("excluded");
            continue;
        }
        const int k=w.column(x,z);
        const auto found=out.channels->surface.find(k);
        if(found==out.channels->surface.end() || found->second.curtain<=found->second.bed) continue;
        const auto block=w.block(x,found->second.curtain,z);
        if(w.palette[block].name!=(n.lava?"minecraft:lava":"minecraft:water")) continue;
        wet.insert(n.basin?n.id:n.lava?"magma":"river");
    }
    if(wet.size()<5) throw std::runtime_error("Missing lake, river, lava or dry basin in generated voxels");
}
