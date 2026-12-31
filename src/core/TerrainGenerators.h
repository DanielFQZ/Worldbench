#pragma once
#include "GpuPerlin.h"
#include "Perlin.h"
#include "TerrainOps.h"
#include <QPointF>
#include <array>
#include <random>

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
    int64_t i=int64_t(std::floor(x)),j=int64_t(std::floor(z));
    auto fade=[](double t){return t*t*t*(10+t*(6*t-15));};
    const double fx=fade(x-i),fz=fade(z-j);
    auto row=[&](int64_t r){return std::lerp(randomAt(int(i),int(r),seed),randomAt(int(i+1),int(r),seed),fx);};
    return std::lerp(row(j),row(j+1),fz);
}

// Ken Perlin's canonical permutation for improved noise. A horizontal
// slice through its 3-D gradient lattice gives continuous world sampling.
// Offset the sampling plane by a seed-dependent fractional translation.
struct GradientPlane {
    static constexpr unsigned char permutation[256]={
        151,160,137,91,90,15,131,13,201,95,96,53,194,233,7,225,
        140,36,103,30,69,142,8,99,37,240,21,10,23,190,6,148,
        247,120,234,75,0,26,197,62,94,252,219,203,117,35,11,32,
        57,177,33,88,237,149,56,87,174,20,125,136,171,168,68,175,
        74,165,71,134,139,48,27,166,77,146,158,231,83,111,229,122,
        60,211,133,230,220,105,92,41,55,46,245,40,244,102,143,54,
        65,25,63,161,1,216,80,73,209,76,132,187,208,89,18,169,
        200,196,135,130,116,188,159,86,164,100,109,198,173,186,3,64,
        52,217,226,250,124,123,5,202,38,147,118,126,255,82,85,212,
        207,206,59,227,47,16,58,17,182,189,28,42,223,183,170,213,
        119,248,152,2,44,154,163,70,221,153,101,155,167,43,172,9,
        129,22,39,253,19,98,108,110,79,113,224,232,178,185,112,104,
        218,246,97,228,251,34,242,193,238,210,144,12,191,179,162,241,
        81,51,145,235,249,14,239,107,49,192,214,31,181,199,106,157,
        184,84,204,176,115,121,50,45,127,4,150,254,138,236,205,93,
        222,114,67,29,24,72,243,141,128,195,78,66,215,61,156,180
    };
    double xOffset,zOffset;

    explicit GradientPlane(unsigned seed) {
        // The two draws use the standard 15-bit Windows C rand sequence
        // without touching global state, even on concurrent graph builds.
        std::linear_congruential_engine<uint32_t,214013,2531011,0> rng(seed);
        auto phase=[&](){return ((rng()>>16)&32767)/256.;};
        xOffset=phase();
        zOffset=phase();
    }
    static double gradient(unsigned x,unsigned z,double dx,double dz) {
        static constexpr int axisX[]{1,-1,1,-1,1,-1,1,-1,0,0,0,0,1,0,-1,0};
        static constexpr int axisZ[]{1,1,-1,-1,0,0,0,0,1,-1,1,-1,1,-1,1,-1};
        const unsigned col=permutation[x&255];
        const unsigned direction=permutation[permutation[(col+z)&255]]&15;
        return dx*axisX[direction]+dz*axisZ[direction];
    }
    double sample(double x,double z) const {
        x+=xOffset;
        z+=zOffset;
        const double a=std::floor(x),b=std::floor(z);
        const auto i=unsigned(int64_t(a)),j=unsigned(int64_t(b));
        const double u=x-a,v=z-b;
        const auto fade=[](double t){return t*t*t*(10+t*(6*t-15));};
        const double s=fade(u),t=fade(v);
        auto row=[&](unsigned r,double q) {
            return (1.-s)*gradient(i,r,u,q)+s*gradient(i+1,r,u-1,q);
        };
        return (1.-t)*row(j,v)+t*row(j+1,v-1.);
    }
};

struct PerlinBand {
    double frequency;
    int style;
    double amplitude=1;

    double signal(const GradientPlane &plane,double x,double z) const {
        // Scale a typical projected peak of 0.70 to full relief. Folded
        // profiles start one octave lower to compensate doubling.
        const double n=(10./7.)*plane.sample(x*frequency,z*frequency);
        const double d=std::abs(n);
        switch(style) {
        case 1:return 1-2*d;
        case 2:return 2*d-1;
        case 3:return std::cos(turn*.6*d);
        case 4:return -std::cos(turn*.6*d);
        case 5:return 2*sq(1-d)-1;
        case 6:return n*d;
        case 7:return std::copysign(std::sqrt(d),n);
        case 8:return 2*sq(sq(.5+.5*n))-1;
        case 9:
        case 10: {
            // One lobe of a raised cosine, cubed to flatten the skirt.
            // Keep the existing smooth pair available to older graphs.
            const double q=std::cos(turn*.25*unit(d));
            const double crest=2*q*q*q-1;
            return style==9?crest:-crest;
        }
        default:return n;
        }
    }
};

// Fit the slope and center in separate steps. Steepness controls the width
// of the transition through the middle. Elevation sets the height at its pivot.
struct PerlinCurve {
    const double steepness,elevation;
    const double shape=steepness<1 ? -std::log2(1-steepness) : 0;
    const double exponent=elevation>0 ? -std::log2(elevation) : 0;

    double operator()(double signal) const {
        if(!steepness || elevation==0 || elevation==1)return elevation;
        if(steepness==1)return signal>0 ? 1. : 0.;
        double x=std::clamp(signal,-1.,1.);
        if(shape!=1)x=std::copysign(1-std::pow(1-std::abs(x),shape),x);
        const double linear=.5+.5*x;
        return exponent==1 ? linear : std::pow(linear,exponent);
    }
};

constexpr int maxPerlinBands=16;
inline double perlinLayers(double scale,double spacing) {
    // Auto appends a partial detail layer. The nominal range belongs to
    // complete layers, so the fraction only changes the new detail.
    if(!(spacing>0))return 1;
    return std::clamp(std::log2(scale/spacing),1.,double(maxPerlinBands));
}

inline void perlinField(const Op &o) {
    const auto seed=unsigned(int(o.num("seed")));
    const double scale=std::max(1.,o.num("scale",96));
    const double lac=std::clamp(o.num("lacunarity",2.07),1.,3.5);
    const double persistence=unit(o.num("persistence",.51));
    const double warp=std::clamp(o.num("warp"),-4096.,4096.);
    const double amplitude=o.num("amplitude",1),midpoint=o.num("midpoint",.5);
    const auto guide=o.get?o.get("guide"):nullptr;
    const auto roughness=o.get?o.get("roughness"):nullptr;
    const auto *uMap=o.get?o.get("u"):nullptr,*vMap=o.get?o.get("v"):nullptr;
    const double spacing=std::max(o.w>1?o.dx:0.,o.h>1?o.dz:0.);
    const int fixed=std::clamp(int(o.num("octaves",4)),0,10);
    const double layers=fixed?fixed:perlinLayers(scale,spacing);
    const int count=int(std::ceil(layers));
    const int global=std::clamp(int(o.num("noiseStyle")),0,10);
    const int first=std::clamp(int(o.num("firstStyle")),0,11);
    const int styledCount=std::clamp(int(o.num("firstStyleCount",1)),1,10);
    const double firstAmplitude=std::clamp(o.num("firstAmplitude",1),0.,4.);
    const auto curve=PerlinCurve{unit(o.num("steepness",.5)),unit(o.num("elevation",.5))};
    const int lead=std::clamp(int(o.num("leadIn")),0,10);
    const double power=unit(o.num("detailPower"));
    const double contrast=2*unit(o.num("detailGain",.5));
    const double threshold=2*unit(o.num("detailOffset",.5))-1;
    std::array<PerlinBand,maxPerlinBands> octaves;
    const auto overrides=o.params.value("octaveBands").toArray();
    const GradientPlane plane(seed);
    const double originX=o.num("anchorX"),originZ=o.num("anchorZ");
    const double angle=std::remainder(o.num("direction"),360.)*turn/360.;
    const double c=std::cos(angle),s=std::sin(angle);
    double frequency=1./scale;
    for(int i=0;i<count;++i,frequency*=lac) {
        // Overrides replace a prefix of the normal band stack. Only style
        // and amplitude change, never the wavelength or nominal range.
        int profile=(i<styledCount && first)?first-1:global;
        double gain=i==0?firstAmplitude:1;
        if(i<overrides.size()) {
            const auto band=overrides.at(i).toArray();
            profile=band.at(0).toInt(profile);
            gain=band.at(1).toDouble(gain);
        }
        const bool folded=(profile>=1 && profile<=5) || profile>=9;
        octaves[i]={folded ? .5*frequency : frequency,profile,gain};
    }
    const double sx=(o.w-1)*o.dx,sz=(o.h-1)*o.dz;
    o.map([&](int k,int col,int row,double,double,double) {
        double x=o.sampleX-originX+(uMap?unit((*uMap)[k])*sx:col*o.dx)-.5*sx;
        double z=o.sampleZ-originZ+(vMap?unit((*vMap)[k])*sz:row*o.dz)-.5*sz;
        // Rotate at the generator anchor, in world distances rather than
        // normalized UVs. Sampling windows share the same rotation origin.
        if(angle!=0) {
            const double next=c*x-s*z;
            z=s*x+c*z;
            x=next;
        }
        if(warp!=0) {
            const double u=x/scale,v=z/scale;
            const double strength=2*warp*unit(readAt(guide,k,1));
            x+=strength*(perlin2D(u,v,seed+9)-.5);
            z+=strength*(perlin2D(u,v,seed+11)-.5);
        }
        // Normalize to a near-dyadic reference wavelength ratio measured
        // across the two sample extents. Keep the nominal detail weights
        // independent of actual signal, guidance and fractional coverage.
        const double decay=unit(2.05*unit(readAt(roughness,k,persistence))/lac);
        double weight=1,detail=1,total=0,sum=0;
        for(int i=0;i<count;++i) {
            const double fraction=std::min(1.,layers-i);
            const double signal=octaves[i].signal(plane,x,-z)*octaves[i].amplitude;
            sum+=signal*weight*detail*fraction;
            if(fraction==1)total+=weight;
            if(i>=lead && power>0) {
                // The pivot separates upright and inverted detail. Retain
                // its sign so a valley can carry tributaries across scales.
                // Clamp the gain to keep the nominal octave envelope bounded.
                const double response=contrast*(signal*detail-threshold);
                detail*=std::clamp(std::lerp(1.,response,power),-1.,1.);
            }
            weight*=decay;
        }
        return midpoint+amplitude*(curve(sum/total)-.5);
    });
}

inline void noiseField(const QString &op,const Op &o) {
    if(op=="perlin") {perlinField(o);return;}
    const bool ridge=op=="ridge";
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
    const bool automatic=limit==0;
    if(automatic)limit=lac>1?10:1;
    std::array<double,10> frequency{},weight{};
    double freq=1./scale;
    int count=0;
    // Keep a partially resolved octave but fade it out at Nyquist. Never
    // promote an unresolved higher octave to the role of the fundamental.
    for(int i=0;i<limit;++i,freq*=lac) {
        const double pass=automatic?1.-ease((freq*spacing-.25)*4):1.;
        if(pass==0 && i)break;
        weight[i]=pass;
        frequency[i]=freq;
        ++count;
    }
    const double warpScale=automatic?std::max(scale,4*spacing):scale;
    o.map([&](int k,int col,int row,double,double,double){
        double x=uMap?unit((*uMap)[k])*(o.w-1)*o.dx:col*o.dx;
        double z=vMap?unit((*vMap)[k])*(o.h-1)*o.dz:row*o.dz;
        x+=o.sampleX;
        z+=o.sampleZ;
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
            double sample=valueNoise(u,v,layer);
            if(ridge) {
                const double crest=unit(1-std::abs(2*sample-1));
                sample=(sharpness==2?crest*crest:std::pow(crest,sharpness))*feedback;
                feedback=std::lerp(1.,unit(2*sample),continuity);
            }
            sum+=gain*weight[i]*(sample-.5);
            total+=gain*(i?weight[i]:1.);
            gain*=decay;
            const double next=.8*x-.6*z;
            z=.6*x+.8*z;
            x=next;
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
            auto p=extent.project(readAt(uMap,k,u)-cx+o.sampleX/extent.width,
                                  readAt(vMap,k,v)-cz+o.sampleZ/extent.depth)/radius;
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
