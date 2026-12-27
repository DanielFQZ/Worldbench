#pragma once
#include "GpuPerlin.h"
#include "Perlin.h"
#include "TerrainOps.h"
#include <QPointF>
#include <array>

namespace wb::terrain {
namespace generator {

// Distances in the layout editor are fractions of the longer extent. A
// control point's two coordinates remain fractions of their respective axes.
struct Extent {
    double width,depth,span;
    explicit Extent(const Op &o)
        : width(std::max(1,o.w-1)*o.dx),depth(std::max(1,o.h-1)*o.dz),span(std::max(width,depth)) {}
    QPointF project(double u,double v) const { return {u*width/span,v*depth/span}; }
    QPointF project(QJsonArray p) const { return project(p.at(0).toDouble(),p.at(1).toDouble()); }
};

// Quintic interpolation of hashed values complements the gradient basis in
// Perlin. Rotating successive octaves prevents long axis-aligned ridges.
inline double valueNoise(double x,double z,unsigned seed) {
    int i=int(std::floor(x)),j=int(std::floor(z));
    auto fade=[](double t){return t*t*t*(10+t*(6*t-15));};
    const double fx=fade(x-i),fz=fade(z-j);
    auto row=[&](int r){return std::lerp(randomAt(i,r,seed),randomAt(i+1,r,seed),fx);};
    return std::lerp(row(j),row(j+1),fz);
}

inline void noiseField(const QString &op,const Op &o) {
    const bool perlin=op=="perlin",ridge=op=="ridge";
    const auto seed=unsigned(int(o.num("seed")));
    const double scale=std::max(1.,o.num("scale",96)),warp=std::clamp(o.num("warp"),-4096.,4096.);
    const double spacing=std::max(o.w>1?o.dx:0.,o.h>1?o.dz:0.);
    const double lac=std::clamp(o.num("lacunarity",2.07),1.,3.5);
    const double persistence=unit(o.num("persistence",.51));
    const double amplitude=o.num("amplitude",1),midpoint=o.num("midpoint",.5);
    const double sharpness=std::clamp(o.num("sharpness",2),.125,16.);
    const double continuity=unit(o.num("continuity",.75));
    const auto guide=o.get?o.get("guide"):nullptr;
    const auto roughness=o.get?o.get("roughness"):nullptr;
    const auto *uMap=o.get?o.get("u"):nullptr,*vMap=o.get?o.get("v"):nullptr;
    int limit=std::clamp(int(o.num("octaves",4)),0,10);
    if(!limit)limit=lac>1?10:1;
    std::array<double,10> frequency{},weight{};
    double freq=1./scale;
    int count=0;
    // Keep a partially resolved octave but fade it out at Nyquist. Never
    // promote an unresolved higher octave to the role of the fundamental.
    for(int i=0;i<limit;++i,freq*=lac) {
        const double pass=1.-ease((freq*spacing-.25)*4);
        if(pass==0 && i)break;
        weight[i]=pass;
        frequency[i]=freq;
        ++count;
    }
    if(perlin && !uMap && !vMap && !warp && !roughness && weight[count-1]==1. && o.out.size()>=65536) {
        const int rows=std::max(1,1048576/o.w);
        bool success=true;
        for(int z=0;z<o.h && success;z+=rows) {
            if(o.stop.load())return;
            const PerlinStrip strip{0,z,o.w,std::min(rows,o.h-z),float(o.dx),float(o.dz),float(1/scale),
                float(lac),float(persistence),seed,uint32_t(count)};
            success=computePerlin(strip,o.out.data()+size_t(z)*o.w);
        }
        if(success) {
            if(amplitude!=1 || midpoint!=.5 || o.mask)
                o.map([&](int k,int,int,double,double,double){return midpoint+amplitude*(o.out[k]-.5);});
            return;
        }
    }
    const double warpScale=std::max(scale,4*spacing);
    o.map([&](int k,int col,int row,double,double,double){
        double x=uMap?unit((*uMap)[k])*(o.w-1)*o.dx:col*o.dx;
        double z=vMap?unit((*vMap)[k])*(o.h-1)*o.dz:row*o.dz;
        if(warp!=0) {
            const double u=x/warpScale,v=z/warpScale;
            const double strength=2*warp*unit(readAt(guide,k,1));
            x+=strength*(perlin2D(u,v,seed+9)-.5);
            z+=strength*(perlin2D(u,v,seed+11)-.5);
        }
        double gain=1,feedback=1,total=0,sum=0;
        const double decay=unit(readAt(roughness,k,persistence));
        for(int i=0;i<count;++i) {
            const double u=x*frequency[i],v=z*frequency[i];
            const unsigned layer=seed+i*7919u;
            double sample=perlin?perlin2D(u,v,layer):valueNoise(u,v,layer);
            if(ridge) {
                const double crest=unit(1-std::abs(2*sample-1));
                sample=(sharpness==2?crest*crest:std::pow(crest,sharpness))*feedback;
                feedback=std::lerp(1.,unit(2*sample),continuity);
            }
            sum+=gain*weight[i]*(sample-.5);
            total+=gain*(i?weight[i]:1.);
            gain*=decay;
            if(!perlin) {
                const double next=.8*x-.6*z;
                z=.6*x+.8*z;
                x=next;
            }
        }
        return midpoint+amplitude*sum/total;
    });
}

// Flatten a centripetal cubic path to a geometric tolerance. Parameter steps
// depend on chord length, so a tiny segment after a long one cannot loop back.
inline std::vector<QPointF> curve(const std::vector<QPointF> &pts,bool closed,double tolerance) {
    std::vector<QPointF> path;
    if(pts.empty())return path;
    const int n=int(pts.size());
    auto p=[&](int i){return pts[closed?(i+n)%n:std::clamp(i,0,n-1)];};
    auto length=[](QPointF x){return std::sqrt(QPointF::dotProduct(x,x));};
    auto tangent=[&](QPointF left,QPointF right,double step) {
        const double a=std::sqrt(length(left)),b=std::sqrt(length(right));
        if(a==0 || b==0)return QPointF{};
        return (left*(b/a)+right*(a/b))*(step/(a+b));
    };
    path.push_back(pts.front());
    for(int i=0;i<(closed?n:n-1);++i) {
        const auto a=p(i),b=p(i+1),chord=b-a;
        const double step=std::sqrt(length(chord));
        if(step==0)continue;
        const auto m=tangent(a-p(i-1),chord,step),q=tangent(chord,p(i+2)-b,step);
        const double curvature=std::max(length(6*chord-4*m-2*q),length(-6*chord+2*m+4*q));
        const int segments=int(std::clamp(std::ceil(std::sqrt(curvature/(8*tolerance))),1.,64.));
        for(int j=1;j<=segments;++j) {
            const double t=double(j)/segments;
            path.push_back(a+(3-2*t)*t*t*chord+t*(1-t)*((1-t)*m-t*q));
        }
    }
    return path;
}

inline void spline(const Op &o,const Extent &extent) {
    const bool closed=o.num("closed")!=0;
    const double stepX=o.dx/extent.span,stepZ=o.dz/extent.span;
    const double radius=std::clamp(o.num("radius",.075),.0001,1.);
    const double softness=unit(o.num("softness",.8));
    const double endWidth=std::clamp(o.num("endWidth",1),0.,8.);
    const double endHeight=unit(o.num("endHeight",1));
    std::vector<QPointF> points;
    for(auto v:o.params.value("points").toArray()) {
        const auto p=extent.project(v.toArray());
        if(points.empty() || points.back()!=p)points.push_back(p);
    }
    if(closed && points.size()>1 && points.back()==points.front())points.pop_back();
    if(points.size()<(closed?3u:2u)) {o.error="样条需要足够的不同控制点";return;}
    const auto path=curve(points,closed,std::min(stepX,stepZ)*.25);
    std::vector<double> distance(path.size(),0.);
    for(size_t j=1;j<path.size();++j) {
        auto line=path[j]-path[j-1];
        distance[j]=distance[j-1]+std::sqrt(QPointF::dotProduct(line,line));
    }
    if(distance.back()<=0) {o.error="样条长度为零";return;}
    std::fill(o.out.begin(),o.out.end(),0.f);
    for(size_t j=1;j<path.size();++j) {
        const auto a=path[j-1],b=path[j],line=b-a;
        const double norm=QPointF::dotProduct(line,line);
        if(norm<=0)continue;
        const double outer=radius*std::max(1.,endWidth);
        auto bound=[](double t,int count){return int(std::clamp(t,0.,double(count-1)));};
        const int x0=bound((std::min(a.x(),b.x())-outer)/stepX,o.w);
        const int x1=bound((std::max(a.x(),b.x())+outer)/stepX+1,o.w);
        const int z0=bound((std::min(a.y(),b.y())-outer)/stepZ,o.h);
        const int z1=bound((std::max(a.y(),b.y())+outer)/stepZ+1,o.h);
        for(int z=z0;z<=z1;++z) {
            if(o.stop.load())return;
            for(int x=x0;x<=x1;++x) {
                const auto offset=QPointF(x*stepX,z*stepZ)-a;
                const double t=unit(QPointF::dotProduct(offset,line)/norm);
                const auto normal=offset-line*t;
                const double d=std::sqrt(QPointF::dotProduct(normal,normal));
                double along=std::lerp(distance[j-1],distance[j],t)/distance.back();
                if(closed)along=1-std::abs(1-2*along);
                const double r=radius*std::lerp(1.,endWidth,along);
                if(d>=r)continue;
                const double alpha=softness>0?ease((1-d/r)/softness):1;
                auto &pixel=o.out[z*o.w+x];
                pixel=std::max(pixel,float(alpha*std::lerp(1.,endHeight,along)));
            }
        }
    }
}
}

inline bool generateWorld(const QString &op,const Op &o) {
    if(op=="perlin" || op=="ridge" || op=="fractal") {
        generator::noiseField(op,o);
        return true;
    }
    const generator::Extent extent(o);
    if(op=="spline"){generator::spline(o,extent);return true;}
    const double cx=o.num("centerX",.5),cz=o.num("centerZ",.5);
    const double feather=unit(o.num("feather",.2));
    const auto fade=[&](double d){return feather==0?double(d>=0):ease(d/feather);};
    if(op=="radial") {
        const auto *uMap=o.get?o.get("u"):nullptr,*vMap=o.get?o.get("v"):nullptr;
        const int profile=int(o.num("profile"));
        const double radius=std::max(.0001,o.num("radius",.46));
        o.map([&](int k,int,int,double u,double v,double) {
            auto p=extent.project(readAt(uMap,k,u)-cx,readAt(vMap,k,v)-cz)/radius;
            if(profile==4)return unit(1-std::abs(p.x())-std::abs(p.y()));
            if(profile==5)return unit(1-std::max(std::abs(p.x()),std::abs(p.y())));
            const double d2=QPointF::dotProduct(p,p);
            if(d2>=1)return 0.;
            if(profile==1)return std::sqrt(1-d2);
            if(profile==2)return (std::exp(-4*d2)-std::exp(-4.))/(1-std::exp(-4.));
            if(profile==3)return 1-std::sqrt(d2);
            return 1-ease(std::sqrt(d2));
        });
    } else if(op=="footprint") {
        const double inset=unit(o.num("inset",.03));
        o.map([&](int,int,int,double u,double v,double) {
            return fade(std::min(u,1-u)*extent.width/extent.span-inset)*
                   fade(std::min(v,1-v)*extent.depth/extent.span-inset);
        });
    } else if(op=="isolate") {
        const double rx=std::max(.0001,o.num("radiusX",.34)),rz=std::max(.0001,o.num("radiusZ",.34));
        o.map([&](int,int,int,double u,double v,double value) {
            const auto p=extent.project(u-cx,v-cz);
            const double r=std::sqrt(sq(p.x()/rx)+sq(p.y()/rz));
            return (o.src?value:1.)*fade(1-r);
        });
    } else if(op=="divide") {
        const auto seed=unsigned(int(o.num("seed")));
        const double warp=std::clamp(o.num("warp"),-4096.,4096.);
        const double wavelength=std::max(1.,extent.span/4.);
        for(int z=0;z<o.h;++z) {
            if(o.stop.load())return true;
            const double v=z*o.dz/wavelength;
            const double bend=2*perlin2D(.5,v,seed)-1+.5*(perlin2D(.25,3*v,seed+1)-.5);
            const double boundary=cx*extent.width+warp*bend;
            for(int x=0;x<o.w;++x)
                o.out[z*o.w+x]=float(fade((x*o.dx-boundary)/extent.span+feather*.5));
        }
    } else return false;
    return true;
}
}
