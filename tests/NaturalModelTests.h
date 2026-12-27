#pragma once
#include "core/TerrainErosion.h"
#include <stdexcept>

inline void naturalModelChecks() {
    using namespace wb::terrain;
    auto require=[](bool ok,const char *msg){if(!ok)throw std::runtime_error(msg);};
    constexpr int w=11,h=9,n=w*h,mid=4*w+5;
    const SnowScale scale{2,1,32,0};
    const natural::GridMetric metric(w,h,scale);
    Grid src(n),out(n),rain(n),hard(n),domain(n,1.f);
    QJsonObject params;
    QString failure;
    std::atomic_bool stop{false};
    const auto input=[&](const char *id)->const Grid *{
        const auto key=QByteArray(id);
        if(key=="rain" || key=="supply")return &rain;
        if(key=="hardness")return &hard;
        if(key=="domain")return &domain;
        return nullptr;
    };
    Op o{w,h,stop,params,input,&src,nullptr,out,1ull<<20,failure,0,32,0};
    auto run=[&](const QString &op){
        Drainage d;
        failure.clear();
        const bool known=erodeWorld(op,o,scale) || drainageWorld(op,o,d,scale);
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
    o.available=16;
    require(erodeWorld("erode",o,scale) && !failure.isEmpty(),"refuse insufficient storm memory");
}
