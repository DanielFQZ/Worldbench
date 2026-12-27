#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <thread>
#include <vector>

namespace wb::terrain {
using Grid = std::vector<float>;
using Input = std::function<const Grid *(const char *)>;
constexpr double turn = 6.283185307179586;
inline double unit(double v) { return std::clamp(v,0.,1.); }
inline double ease(double v) { v=unit(v); return v*v*(3-2*v); }
inline double sq(double x) { return x*x; }
inline double randomAt(int x,int z,unsigned seed) {
    unsigned h=unsigned(x)*0x8da6b343u ^ unsigned(z)*0xd8163841u ^ seed;
    h^=h>>16; h*=0x7feb352du; h^=h>>15; h*=0x846ca68bu; h^=h>>16;
    return double(h)/4294967296.;
}
inline double readAt(const Grid *field,int i,double fallback=0.) {
    return field ? (*field)[i] : fallback;
}
// Jobs own disjoint stripes, never the source. Always join before a captured
// reference expires. Propagate worker errors to the caller on its own thread.
template <class F> void bands(int w,int h,F run) {
    const int n=std::max(1,std::min({int(std::thread::hardware_concurrency()),10,h/16,w*h/16384}));
    if(n==1) {run(0,h);return;}
    std::exception_ptr errors[10]{};
    auto stripe=[&](int i) {
        try { run(i*h/n,(i+1)*h/n); }
        catch(...) { errors[i]=std::current_exception(); }
    };
    {
        std::vector<std::jthread> jobs;
        jobs.reserve(n-1);
        for(int i=1;i<n;++i) jobs.emplace_back(stripe,i);
        stripe(0);
    }
    for(auto &error:errors) if(error) std::rethrow_exception(error);
}
struct Op {
    int w,h;
    const std::atomic_bool &stop;
    const QJsonObject &params;
    Input get;
    const Grid *src,*mask;
    Grid &out;
    uint64_t available;
    QString &error;
    int low,high,sea;
    double dx=1,dz=1,rise=128,yaw=0;
    double sampleX=0,sampleZ=0;
    double num(const char *key,double def=0.) const { return params.value(key).toDouble(def); }
    bool room(size_t bytes) const {
        if(bytes<=available) return true;
        error="地形分析超出工作内存预算，请降低分辨率或减少分支";
        return false;
    }
    double at(int x,int z) const {
        return readAt(src,std::clamp(z,0,h-1)*w+std::clamp(x,0,w-1));
    }
    static double wrap(double x,int mode) {
        if(mode==1) { x-=2*std::floor(x*.5); return x>1?2-x:x; }
        if(mode==2) return x>=0 && x<=1 ? x : x-std::floor(x);
        return unit(x);
    }
    double sample(const Grid *a,double u,double v,int mode=0) const {
        if(!a) return 0;
        const double x=wrap(u,mode)*(w-1), z=wrap(v,mode)*(h-1);
        const int i=int(x), j=int(z), b=std::min(w-1,i+1);
        auto row=[&](int r){return std::lerp(double((*a)[r*w+i]),double((*a)[r*w+b]),x-i);};
        return std::lerp(row(j),row(std::min(h-1,j+1)),z-j);
    }
    template<class F> void map(F f,bool blend=true) const {
        const double dx=1./std::max(1,w-1), dz=1./std::max(1,h-1);
        bands(w,h,[&](int first,int end){
            for(int z=first;z<end && !stop.load(std::memory_order_relaxed);++z) {
                for(int x=0;x<w;++x) {
                    int k=z*w+x;
                    double r=f(k,x,z,x*dx,z*dz,readAt(src,k));
                    if(blend && mask) r=std::lerp(readAt(src,k),r,unit((*mask)[k]));
                    out[k]=float(std::isfinite(r)?std::clamp(r,-1e8,1e8):0);
                }
            }
        });
    }
};
void addTerrainOps(QJsonArray &catalog);
bool validateParams(const QString &type,QJsonObject &params,QString &error);
bool landforms(const QString &type,const Op &op);
bool filters(const QString &type,const Op &op);
}
