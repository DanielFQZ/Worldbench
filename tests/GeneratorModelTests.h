#pragma once
#include "core/TerrainGenerators.h"
#include <stdexcept>

inline void generatorModelChecks() {
    using namespace wb::terrain;
    const auto require=[](bool ok,const char *message) {
        if(!ok)throw std::runtime_error(message);
    };
    const auto close=[](double x,double y){return std::abs(x-y)<1.e-5;};
    std::atomic_bool stop{false};
    QString error;
    auto bake=[&](QString type,QJsonObject p,int w,int h,double dx,double dz,const Grid *src=nullptr) {
        Grid result(size_t(w)*h);
        Op op{w,h,stop,p,{},src,nullptr,result,1ull<<24,error,0,64,10,dx,dz,64};
        if(!generateWorld(type,op) && !landforms(type,op))throw std::runtime_error("unknown generator");
        if(!error.isEmpty())throw std::runtime_error(error.toStdString());
        for(float value:result)require(std::isfinite(value),"nonfinite generator sample");
        return result;
    };
    for(auto name:{"perlin","ridge","fractal","voronoi"}) {
        QJsonObject p{{"scale",32},{"octaves",2},{"warp",3},{"seed",59},{"field",2}};
        const auto coarse=bake(name,p,33,17,2,2);
        const auto fine=bake(name,p,65,33,1,1);
        for(int z=0;z<17;++z)for(int x=0;x<33;++x)
            require(close(coarse[z*33+x],fine[z*2*65+x*2]),"resolved octaves stay fixed between resolutions");
        p["seed"]=60;
        require(bake(name,p,33,17,2,2)!=coarse,"different seed changes noise");
    }
    {
        QJsonObject p{{"scale",4},{"octaves",1},{"jitter",0}};
        auto distance=[&](int field) {
            p["field"]=field;
            return bake("voronoi",p,9,9,1,1)[2*9+2];
        };
        require(distance(0)==0 && distance(1)==1 && distance(4)==1 && distance(5)==1,
                "F1 through F4 at regular feature center");
        p["field"]=3;
        auto ids=bake("voronoi",p,9,9,1,1);
        p["octaves"]=5;
        require(ids==bake("voronoi",p,9,9,1,1),"categorical IDs are never blended across octaves");
    }
    {
        QJsonObject p{{"cellSize",4},{"grid",1},{"variation",0},{"cut",0}};
        Grid source(81);
        source[3*9+3]=1;
        auto sample=[&](int statistic) {
            p["statistic"]=statistic;
            return bake("crystallize",p,9,9,1,1,&source)[4*9+4];
        };
        require(sample(0)==0 && close(sample(1),1./9) && sample(2)==0 && sample(3)==1 && sample(4)==0,
                "cell statistics include off-center isolated peaks");
        p["percentile"]=1.;
        require(sample(5)==1,"upper percentile preserves peak");
        Grid large(257*257);
        for(int i=0;i<int(large.size());++i)large[i]=float(i-40000);
        p["cellSize"]=1024;
        p["percentile"]=.5;
        auto median=bake("crystallize",p,257,257,1,1,&large);
        require(median.front()==-6976 && median.back()==-6976,"large cell preserves signed order statistics");
    }
    {
        const QJsonArray corners{QJsonArray{.1,.1},QJsonArray{.9,.9}};
        const QJsonArray hole{QJsonArray{.4,.4},QJsonArray{.6,.6}};
        const QJsonArray objects{QJsonObject{{"kind",4},{"points",corners},{"height",.75}},
                                 QJsonObject{{"kind",3},{"points",hole},{"operation",1}}};
        QJsonObject p{{"shapes",objects}};
        Grid slope(33*33);
        for(int k=0;k<int(slope.size());++k)slope[k]=float(k%33)/32;
        auto shape=[&](int field) {
            p["field"]=field;
            return bake("shapes",p,33,33,1,1,&slope);
        };
        auto height=shape(0),alpha=shape(1),distance=shape(3);
        require(close(height[16*33+16],.5) && close(height[16*33+8],.75) && height.back()==1,
                "shape and subtracted hole reveal the complete sloped background");
        require(distance[16*33+16]<0 && distance[16*33+8]>0 && distance.back()<0,
                "signed distance preserves holes and exterior");
        p["invert"]=1;
        require(alpha==shape(1) && height!=shape(0),"inversion preserves layout coverage");
    }
    {
        QJsonObject p{{"radius",.25},{"profile",3}};
        auto disk=bake("radial",p,65,33,1,1);
        require(close(disk[16*65+40],.5) && close(disk[24*65+32],.5),
                "radial distance follows physical axes");
        p={{"radiusX",.25},{"radiusZ",.125},{"direction",90},{"ring",.5}};
        auto ring=bake("ring",p,65,33,1,1);
        require(close(ring[24*65+32],1) && close(ring[16*65+36],1),
                "rotated ellipse keeps physical radii");
        p={{"points",QJsonArray{QJsonArray{0,0},QJsonArray{1,1}}}};
        auto ramp=bake("linear_gradient",p,65,33,1,1);
        require(close(ramp[64],.8) && close(ramp.back(),1),"physical projection of a diagonal ramp");
        p["points"]=QJsonArray{QJsonArray{.25,.25},QJsonArray{.75,.25},QJsonArray{.75,.75},QJsonArray{.25,.75}};
        p["closed"]=1;
        p["radius"]=.08;
        auto band=bake("spline",p,33,33,1,1);
        for(int x:{8,24})for(int z:{8,24})
            require(close(band[z*33+x],1),"closed curve interpolates every knot");
        require(band[16*33+16]==0 && band[16*33+6]>.8f,"closed path keeps a continuous left edge");
    }
}
