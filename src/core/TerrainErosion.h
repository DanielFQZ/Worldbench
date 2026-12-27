#pragma once
#include "Drainage.h"
#include "Snow.h"

namespace wb::terrain {
bool drainageWorld(const QString &type,const Op &o,Drainage &d,SnowScale scale);
namespace natural {
bool catchment(const Op &o,SnowScale scale);
bool storm(const Op &o,SnowScale scale,Drainage &d);

// Cell-centred material quantities use half areas at endpoint samples.
// Flow routing and erosion share the same horizontal metric.
struct GridMetric {
    int w,h;
    SnowScale scale;
    int offsets[8]{};
    double distance[8]{};
    GridMetric(int width,int height,SnowScale s):w(width),h(height),scale(s) {
        int i=0;
        for(int z=-1;z<=1;++z) for(int x=-1;x<=1;++x) if(x || z) {
            offsets[i]=z*w+x;
            distance[i++]=std::hypot(x*s.dx,z*s.dz);
        }
    }
    double weight(int x,int z) const {
        return (w>1 && (!x || x==w-1)?.5:1.)*(h>1 && (!z || z==h-1)?.5:1.);
    }
    double weight(int k) const {return weight(k%w,k/w);}
    template<class F> void adjacent(int x,int z,int step,F f) const {
        const int k=z*w+x;
        if(x>=step && z>=step && x<w-step && z<h-step) {
            for(int j=0;j<8;++j)f(k+step*offsets[j],step*distance[j]);
        } else {
            int j=0;
            for(int b=-1;b<=1;++b) for(int a=-1;a<=1;++a) if(a || b) {
                if(x+a*step>=0 && x+a*step<w && z+b*step>=0 && z+b*step<h)f(k+step*offsets[j],step*distance[j]);
                ++j;
            }
        }
    }
    template<class F> void adjacent(int x,int z,F f) const {adjacent(x,z,1,f);}
};

// The mobile stock is cut out of the surface. Its thickness may change
// without changing total elevation until a neighbouring cell receives it.
inline void weather(const Op &o,const GridMetric &metric,const Grid *hard) {
    const auto size=o.out.size();
    if(!o.room(size*2*sizeof(float)))return;
    auto deposit=o.get("deposit"),stock=o.get("soil");
    for(auto g:{deposit,stock})if(g && g->size()!=size) {o.error="碎石输入尺寸不符";return;}
    const double dx=metric.scale.dx,dz=metric.scale.dz,rise=metric.scale.rise;
    const int field=int(o.num("field"));
    const double talus=std::max(0.,o.num("talus",.012));
    // The original parameter is a relative drop over 1/512 of the extent.
    const double span=std::max(dx*std::max(1,o.w-1),dz*std::max(1,o.h-1));
    const double angle=std::clamp(o.num("repose"),0.,89.);
    const double repose=angle>0?std::tan(angle*turn/360.)/rise:talus*512./span;
    const double creep=unit(o.num("creep",.08));
    const double strength=unit(o.num("strength",.55));
    const double production=unit(o.num("production",1));
    const double retention=unit(o.num("depositRate",1));
    const double initial=std::max(0.,o.num("debris"))/rise;
    const int duration=std::clamp(int(o.num("iterations",6)),0,32);
    Grid mobile(size,float(initial)), delta(size);
    if(stock)for(size_t i=0;i<size;++i) {
        if((i&8191)==0 && o.stop.load())return;
        mobile[i]*=float(unit((*stock)[i]));
    }
    o.out=*o.src;
    // Keep the number of updates fixed. Wider stencils shed debris from
    // long slopes first. The last updates settle local, single-cell talus.
    int levels=1;
    const double reach=std::min((o.w-1)*dx,(o.h-1)*dz)/16.;
    while(levels<duration && (1<<levels)*std::max(dx,dz)<=reach)++levels;
    bool barriers=false;
    if(o.mask && levels>1)for(size_t k=0;k<size;++k) {
        if((k&16383)==0 && o.stop.load())return;
        if((*o.mask)[k]<=0) {barriers=true;break;}
    }
    const double normalization=2./dx+2./dz+4./std::hypot(dx,dz);
    for(int pass=0;pass<duration && strength>0;++pass) {
        if(o.stop.load())return;
        const int step=1<<std::max(0,levels-1-pass*(levels+1)/duration);
        auto visible=[&](int from,int to) {
            if(!o.mask)return true;
            if(!barriers || step==1)return (*o.mask)[to]>0;
            const int stride=(to-from)/step;
            for(int i=from+stride;i!=to;i+=stride)if((*o.mask)[i]<=0)return false;
            return (*o.mask)[to]>0;
        };
        // Produce debris against a single, immutable height field.
        if(production>0)bands(o.w,o.h,[&](int begin,int end){
            for(int z=begin;z<end && !o.stop.load();++z)for(int x=0;x<o.w;++x) {
                const int k=z*o.w+x;
                const double rate=production*strength*unit(readAt(o.mask,k,1))*
                                  (1.-unit(readAt(hard,k)));
                if(rate<=0)continue;
                double exposure=0;
                metric.adjacent(x,z,step,[&](int b,double dist){
                    const double excess=o.out[k]-o.out[b]-repose*dist;
                    if(excess>exposure && visible(k,b))exposure=excess;
                });
                mobile[k]+=float(std::max(0.,exposure-mobile[k])*rate);
            }
        });
        if(o.stop.load())return;
        // Both endpoints evaluate the same face. Convex directional
        // weights bound the height even where all eight neighbours feed
        // the same pit. Exchange uses the smaller of the two cell areas.
        bands(o.w,o.h,[&](int begin,int end){
            for(int z=begin;z<end && !o.stop.load();++z)for(int x=0;x<o.w;++x) {
                const int k=z*o.w+x;
                const double area=metric.weight(x,z);
                double change=0;
                metric.adjacent(x,z,step,[&](int b,double dist){
                    const bool outgoing=o.out[k]>o.out[b];
                    const int from=outgoing?k:b,to=outgoing?b:k;
                    if(mobile[from]<=0)return;
                    const double drop=o.out[from]-o.out[to];
                    const double unstable=std::max(0.,drop-repose*dist);
                    const double slip=unstable+(step==1?creep*(drop-unstable):0.);
                    if(slip<=0 || !visible(from,to))return;
                    const double amount=std::min(double(mobile[from]),strength*slip)*
                        unit(readAt(o.mask,from,1))*unit(readAt(o.mask,to,1));
                    const double flux=amount*step/(normalization*dist)*std::min(area,metric.weight(b));
                    change+=outgoing?-flux:flux*retention*unit(readAt(deposit,k,1));
                });
                delta[k]=float(change/area);
            }
        });
        if(o.stop.load())return;
        for(size_t k=0;k<size;++k) {
            if((k&16383)==0 && o.stop.load())return;
            o.out[k]+=delta[k];
            mobile[k]=std::max(0.f,mobile[k]+delta[k]);
        }
    }
    if(field==1)o.out.swap(mobile);
    if(field==2)o.map([&](int k,int,int,double,double,double){
        return 1.-ease(mobile[k]*rise/std::sqrt(dx*dz));
    },false);
}

// Area-weighted tent footprints couple several scales of moving parcels to
// the same bed and soil inventory. A wide parcel reads a low-pass gradient
// and exchanges mass with the whole footprint rather than skipping cells.
// Changes are committed in a fixed seed order for deterministic cold builds.
inline void parcels(const Op &o,const GridMetric &m,Grid &soil,Grid &process,
                    const Grid *rain,const Grid *water,const Grid *hard,int iteration) {
    const double strength=unit(o.num("particleShare",.35))*unit(o.num("strength",.45));
    const double reach=std::max(0.,o.num("pathLength",24));
    if(strength<=0 || reach<=0 || o.w<3 || o.h<3)return;
    // The requested count is a ceiling. A footprint has to fit both the
    // raster and the physical trip before it can share the rainfall.
    int scales=std::clamp(int(o.num("scales",3)),1,5);
    while(scales>1) {
        const int radius=1<<(scales-1);
        if(radius<std::min(o.w,o.h) && radius*std::max(m.scale.dx,m.scale.dz)<=reach)break;
        --scales;
    }
    const int field=int(o.num("field"));
    const double settle=unit(o.num("depositRate",.25)),transport=unit(o.num("transport",1));
    const double resistant=1.-unit(o.num("bedStrength",.75));
    const unsigned seed=unsigned(int(o.num("seed",42)))+0xa511e9b3u*unsigned(iteration);
    const double dx=m.scale.dx,dz=m.scale.dz;
    for(int level=scales-1;level>=0;--level) {
        const int r=1<<level,spacing=4*r;
        const double pitch=r*std::min(dx,dz);
        const int steps=std::min(48,int(std::ceil(std::min(48.,reach/pitch))));
        const unsigned salt=seed+unsigned(level)*0xc2b2ae35u;
        // Sum volumes in units of a full cell. Tent weights and geometric
        // control area are distinct, especially on the outer half samples.
        auto footprint=[&](double x,double z,auto visit) {
            const int x0=std::max(0,int(x)-r+1),x1=std::min(o.w-1,int(x)+r);
            const int z0=std::max(0,int(z)-r+1),z1=std::min(o.h-1,int(z)+r);
            for(int v=z0;v<=z1;++v)for(int u=x0;u<=x1;++u) {
                const double weight=(1.-std::abs(v-z)/r)*(1.-std::abs(u-x)/r);
                if(weight>0)visit(v*o.w+u,weight,m.weight(u,v));
            }
        };
        for(int j=0;j<o.h;j+=spacing)for(int i=0;i<o.w;i+=spacing) {
            if(o.stop.load(std::memory_order_relaxed))return;
            double x=i+randomAt(i,j,salt)*std::min(spacing,o.w-1-i);
            double z=j+randomAt(i,j,salt+1)*std::min(spacing,o.h-1-j);
            double discharge=0;
            footprint(x,z,[&](int k,double w,double a) {
                discharge+=a*w*(unit(readAt(rain,k,water?0.:1.))+unit(readAt(water,k))*4.);
            });
            if(discharge<=0)continue;
            double load=0,ux=0,uz=0,energy=0;
            for(int step=0;step<=steps;++step) {
                if(r>=8 && o.stop.load(std::memory_order_relaxed))return;
                double gx=0,gz=0,weight=0;
                footprint(x,z,[&](int k,double w,double a){
                    const int u=k%o.w,v=k/o.w;
                    const int l=std::min(r,u),right=std::min(r,o.w-1-u);
                    const int t=std::min(r,v),b=std::min(r,o.h-1-v);
                    gx+=w*a*(o.out[k-l]-o.out[k+right])/((l+right)*dx);
                    gz+=w*a*(o.out[k-t*o.w]-o.out[k+b*o.w])/((t+b)*dz);
                    weight+=w*a;
                });
                const double grade=std::hypot(gx,gz);
                if(grade>0) {
                    ux=.4*ux+.6*gx/grade;
                    uz=.4*uz+.6*gz/grade;
                }
                const double speed=std::hypot(ux,uz);
                const double advance=std::min(pitch,std::max(0.,reach-step*pitch));
                const double tx=x+advance*ux/(std::max(1.e-12,speed)*dx);
                const double tz=z+advance*uz/(std::max(1.e-12,speed)*dz);
                const bool terminal=step==steps || grade==0 || speed<1.e-6 ||
                                    tx<0 || tz<0 || tx>o.w-1 || tz>o.h-1;
                const double fall=terminal?0.:std::max(0.,advance*(gx*ux+gz*uz)/(weight*speed));
                energy=.5*energy+fall;
                const double capacity=terminal?0.:strength*discharge*energy/scales;
                const double demand=std::min(std::max(0.,capacity-load)/weight,fall*.2);
                const double excess=std::max(0.,load-capacity);
                const double settleVolume=settle*(excess+(load-excess)*(1.-transport));
                if(demand>0 || settleVolume>0)footprint(x,z,[&](int k,double w,double a){
                    const double coverage=unit(readAt(o.mask,k,1))*w;
                    const double take=demand*coverage;
                    const double loose=std::min(double(soil[k]),take);
                    const double rock=(take-loose)*resistant*(1.-unit(readAt(hard,k)));
                    const double placed=settleVolume*coverage/weight;
                    const double scour=loose+rock;
                    soil[k]=float(soil[k]-loose+placed);
                    o.out[k]+=float(placed-scour);
                    load+=(scour-placed)*a;
                    if(field==2)process[k]+=float(scour);
                    if(field==3)process[k]+=float(placed);
                    if(field==5)process[k]+=float(rock);
                });
                if(terminal)break;
                load=std::max(0.,load);
                discharge*=.985;
                x=tx;z=tz;
            }
        }
    }
}

// One storm per iteration. A parcel can cross the entire catchment within
// a storm. The priority flood supplies an acyclic traversal even on flats.
// Loose soil, carried sediment and cumulative exchange are distinct stocks.
inline void hydraulic(const Op &o,const GridMetric &metric,const Grid *hard) {
    const auto size=o.out.size();
    const int field=int(o.num("field"));
    const auto rain=o.get("rain"),channels=o.get("water"),stock=o.get("soil");
    for(auto grid:{rain,channels,stock})if(grid && grid->size()!=size) {
        o.error="流水侵蚀输入尺寸不符";return;
    }
    const int duration=std::clamp(int(o.num("iterations",4)),0,32);
    const double strength=unit(o.num("strength",.45));
    const double transport=unit(o.num("transport",1));
    const double settling=unit(o.num("depositRate",.25));
    const double travel=std::max(0.,o.num("pathLength",24));
    const double rise=metric.scale.rise;
    const double area=metric.scale.dx*metric.scale.dz;
    const double pitch=std::sqrt(area);
    const double carryLength=std::max(1.,travel/pitch);
    // Settling is a fraction per trip. Compose the survival fraction
    // along each physical segment, including diagonals on stretched maps.
    const auto segment=[&](double length) {
        return length<travel?1.-std::pow(1.-settling,length/travel):settling;
    };
    const double diagonal=std::hypot(metric.scale.dx,metric.scale.dz);
    const double dropX=segment(metric.scale.dx),dropZ=segment(metric.scale.dz);
    const double dropDiagonal=segment(diagonal);
    const bool diagnostic=field!=0 && field!=4;
    const double rockRate=1.-unit(o.num("bedStrength",.75));
    // Heap and routed flow have disjoint lifetimes. The flood uses 5 grids
    // at its peak and the routing phase retains 4 grids plus sediment.
    if(!o.room((6+int(diagnostic))*size*sizeof(float)))return;
    o.out=*o.src;
    Grid soil(size,float(std::max(0.,o.num("soilDepth"))/rise));
    if(stock)for(size_t k=0;k<size;++k) {
        if((k&8191)==0 && o.stop.load())return;
        soil[k]*=float(unit((*stock)[k]));
    }
    Grid process(diagnostic?size:0);
    Drainage basin;
    for(int pass=0;pass<duration;++pass) {
        if(o.stop.load())return;
        parcels(o,metric,soil,process,rain,channels,hard,pass);
        if(o.stop.load() || !storm(o,metric.scale,basin))return;
        const auto &down=basin.down;
        Grid suspended(size,0.f);
        for(size_t pos=size;pos-->0;) {
            if((pos&8191)==0 && o.stop.load())return;
            const int k=basin.order[pos],b=down[k];
            const double local=metric.weight(k);
            const double discharge=basin.flow[k];
            const double q=discharge*area;
            double gradient=0,fall=0,deposit=settling;
            if(b>=0) {
                const int offset=std::abs(b-k);
                const double length=offset==1?metric.scale.dx:offset==o.w?metric.scale.dz:diagonal;
                deposit=offset==1?dropX:offset==o.w?dropZ:dropDiagonal;
                fall=std::max(0.,double(o.out[k])-o.out[b]);
                gradient=fall*rise/length;
            }
            const double mask=unit(readAt(o.mask,k,1));
            const double speed=gradient/std::sqrt(1.+gradient*gradient);
            const double capacity=strength*std::sqrt(q)*speed/rise*carryLength;
            const double load=suspended[k]/local;
            const double demand=std::max(0.,capacity-load)*mask;
            const double limit=std::min(demand,fall*strength);
            const double loose=std::min(limit,double(soil[k]));
            const double scour=loose+(limit-loose)*(1.-unit(readAt(hard,k)))*rockRate;
            const double available=load+scour;
            const double still=std::max(0.,available-capacity);
            // Sediment surviving an outlet is exported. A closed pit catches
            // sediment according to settling, with excess able to overflow.
            const double requested=mask*deposit*(still+(available-still)*(1.-transport));
            // Refill the cut plus at most one pitch of new relief.
            // Reuse the flood buffers for free storage and routed load.
            const double room=scour+mask*pitch/rise;
            const double placed=std::min(requested,room);
            basin.filled[k]=float((room-placed)*local);
            const double carried=std::max(0.,available-placed);
            soil[k]=float(soil[k]-loose+placed);
            o.out[k]+=float(placed-scour);
            if(b>=0)suspended[b]+=float(carried*local);
            basin.flow[k]=float((b>=0?carried:requested-placed)*local);
            if(field==1)process[k]=float(unit(std::log1p(q/area)/std::log1p(double(size))));
            if(field==2)process[k]+=float(scour);
            if(field==3)process[k]+=float(placed);
            if(field==5)process[k]+=float(scour-loose);
        }
        // When an outlet cannot hold the retained sediment, assign its
        // excess to tributaries in proportion to what they delivered.
        // Each cell can always take back its own cut. The parent fraction
        // replaces the incoming load once all children have routed.
        for(size_t pos=0;pos<size;++pos) {
            if((pos&8191)==0 && o.stop.load())return;
            const int k=basin.order[pos],b=down[k];
            const double incoming=suspended[k];
            const double excess=basin.flow[k]*(b>=0?suspended[b]:1.f);
            const double stored=std::min(excess,double(basin.filled[k]));
            suspended[k]=incoming>0?float(unit((excess-stored)/incoming)):0.f;
            const float depth=float(stored/metric.weight(k));
            soil[k]+=depth;
            o.out[k]+=depth;
            if(field==3)process[k]+=depth;
        }
    }
    if(field==4)o.out.swap(soil);
    else if(diagnostic)o.out.swap(process);
}
}
inline bool erodeWorld(const QString &op,const Op &o,SnowScale scale) {
    if(op!="weather" && op!="erode" && op!="flow")return false;
    if(o.stop.load())return true;
    if(!o.src || o.w<1 || o.h<1 || o.src->size()!=size_t(o.w)*o.h || o.out.size()!=o.src->size() ||
       !(scale.dx>0) || !(scale.dz>0)) {
        o.error="自然模拟需要有效高度输入和采样格距";
        return true;
    }
    if(op=="flow")return natural::catchment(o,scale);
    if(!(scale.rise>0))scale.rise=1;
    const auto hard=o.get("hardness");
    if((hard && hard->size()!=o.src->size()) || (o.mask && o.mask->size()!=o.src->size())) {
        o.error="自然模拟输入尺寸不符";
        return true;
    }
    const natural::GridMetric metric(o.w,o.h,scale);
    if(op=="weather")natural::weather(o,metric,hard);
    else natural::hydraulic(o,metric,hard);
    return true;
}
}
