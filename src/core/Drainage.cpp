#include "TerrainErosion.h"
#include <bit>
#include <queue>

namespace wb::terrain {
namespace {
bool accumulate(Drainage &d,const Grid *rain,const Grid *sources,float sourceFlow,
                const std::atomic_bool &stop) {
    const int n=int(d.order.size());
    d.flow.resize(n);
    if(!rain&&!sources)std::fill(d.flow.begin(),d.flow.end(),1.f);
    else for(int k=0;k<n;++k) {
        if((k&16383)==0 && stop.load())return false;
        d.flow[k]=float(unit(readAt(rain,k,1))+unit(readAt(sources,k))*sourceFlow);
    }
    for(int i=n-1;i>=0;--i) {
        if((i&16383)==0 && stop.load())return false;
        const int k=d.order[i],b=d.down[k];
        if(b>=0)d.flow[b]+=d.flow[k];
    }
    return !stop.load();
}
// Compare heights in the heap itself. Looking up both heights in the
// full terrain grid for every heap comparison is expensive on large rasters.
// Keep the original ordering of equal heights, including signed zero.
using Key=uint64_t;
Key spillKey(float y,int k) {
    const uint32_t bits=std::bit_cast<uint32_t>(y==0.f?0.f:y);
    const uint32_t sorted=(bits>>31)?~bits:(bits^0x80000000u);
    return (Key(sorted)<<32)|uint32_t(k);
}
bool flood(const Grid &height,int w,int h,const Grid *preserve,const std::atomic_bool &stop,
           Drainage &d,const std::function<void()> &checkpoint, double dx=1,double dz=1) {
    if(w<1||h<1||w>16384||h>16384||height.size()!=size_t(w)*h||stop.load())return false;
    const int n=w*h;
    if(preserve && preserve->size()!=height.size())return false;
    // The frontier and flow grid have disjoint lifetimes.
    Grid().swap(d.flow);
    d.filled=height;
    d.down.assign(n,-2);d.order.clear();d.order.reserve(n);
    std::vector<Key> heap;heap.reserve(n);
    auto outlet=[&](int k) {
        d.down[k]=-1;
        heap.push_back(spillKey(d.filled[k],k));
    };
    for(int z=0;z<h;++z) {
        if(stop.load())return false;
        const int row=z*w;
        if(!z||z+1==h) {
            for(int x=0;x<w;++x)outlet(row+x);
        } else {
            outlet(row);
            if(w>1)outlet(row+w-1);
            if(preserve)for(int x=1;x+1<w;++x)if((*preserve)[row+x]>.5f)outlet(row+x);
        }
    }
    std::priority_queue<Key,std::vector<Key>,std::greater<Key>> q(std::greater<Key>{},std::move(heap));
    // The unprocessed tail of the topological order doubles as a FIFO.
    // A flooded neighbour at or below this spill elevation cannot be reached
    // at a lower level. Finish that flat before extracting another minimum.
    size_t head=0;
    while(head<d.order.size()||!q.empty()) {
        if((head&4095)==0) {
            if(checkpoint)checkpoint();
            if(stop.load())return false;
        }
        if(head==d.order.size()) {
            d.order.push_back(int(uint32_t(q.top())));
            q.pop();
        }
        const int k=d.order[head++],x=k%w,z=k/w;
        auto visit=[&](int b) {
            if(d.down[b]!=-2)return;
            d.down[b]=k;
            if(d.filled[b]<=d.filled[k]) {
                d.filled[b]=d.filled[k];
                d.order.push_back(b);
            } else q.push(spillKey(d.filled[b],b));
        };
        if(x && z && x+1<w && z+1<h) {
            visit(k-w-1);visit(k-w);visit(k-w+1);
            visit(k-1);             visit(k+1);
            visit(k+w-1);visit(k+w);visit(k+w+1);
        } else for(int j=-1;j<=1;++j)for(int i=-1;i<=1;++i) {
            if(z+j>=0 && z+j<h && x+i>=0 && x+i<w)visit(k+j*w+i);
        }
    }
    // Strict descents always leave the flood queue first. Resolve them in
    // cache-friendly row order. Flat cells retain their discovery parents.
    const double invX=1./dx,invZ=1./dz,invD=1./std::hypot(dx,dz);
    auto slopes=[&](int first,int end) {
        for(int z=std::max(1,first);z<std::min(end,h-1);++z) {
            if(stop.load(std::memory_order_relaxed))return;
            for(int k=z*w+1;k<(z+1)*w-1;++k) {
                if(d.down[k]<0)continue;
                double best=0;
                for(int j=-1;j<=1;++j)for(int i=-1;i<=1;++i) {
                    const int b=k+j*w+i;
                    const double slope=(d.filled[k]-d.filled[b])*(i&&j?invD:(i?invX:invZ));
                    if(slope>best) {d.down[k]=b;best=slope;}
                }
            }
        }
    };
    if(checkpoint)slopes(0,h);
    else bands(w,h,slopes);
    return !stop.load();
}
}
bool route(const Grid &height,int w,int h,const Grid *preserve,const Grid *rain,const Grid *sources,
           float sourceFlow,const std::atomic_bool &stop,Drainage &d,const std::function<void()> &checkpoint) {
    for(auto a:{rain,sources})if(a && a->size()!=height.size())return false;
    return flood(height,w,h,preserve,stop,d,checkpoint) && accumulate(d,rain,sources,sourceFlow,stop);
}
namespace natural {
namespace {
// Only strictly lower neighbours receive fractions. On a flooded flat,
// discovery parents supply the last, acyclic path to a real outlet.
bool distribute(Drainage &d,const GridMetric &m,const std::atomic_bool &stop,
                double convergence,Grid *slope) {
    if(slope)slope->assign(d.order.size(),0.f);
    for(size_t i=d.order.size();i-->0;) {
        if((i&4095)==0 && stop.load())return false;
        const int k=d.order[i],b=d.down[k];
        if(b<0)continue;
        if(convergence<=0 && !slope) {
            d.flow[b]+=d.flow[k];
            continue;
        }
        const int x=k%m.w,z=k/m.w;
        double gradient[8],weights[8],sum=0,peak=0;
        int targets[8],count=0;
        m.adjacent(x,z,[&](int other,double dist){
            const double drop=double(d.filled[k])-d.filled[other];
            if(drop<=0)return;
            const double grade=drop/dist;
            peak=std::max(peak,grade);
            gradient[count]=grade;
            targets[count++]=other;
        });
        if(count==0) {
            d.flow[b]+=d.flow[k];
            continue;
        }
        if(convergence<=0) {
            d.flow[b]+=d.flow[k];
            (*slope)[k]=float(peak*m.scale.rise);
            continue;
        }
        for(int j=0;j<count;++j) {
            const auto r=gradient[j]/peak;
            const double p=convergence==1.5?r*std::sqrt(r):std::pow(r,convergence);
            weights[j]=p;
            sum+=p;
        }
        double weighted=0;
        for(int j=0;j<count;++j) {
            const double share=weights[j]/sum;
            d.flow[targets[j]]+=float(share*d.flow[k]);
            weighted+=share*gradient[j];
        }
        if(slope)(*slope)[k]=float(weighted*m.scale.rise);
    }
    return !stop.load();
}

bool rainfall(const Op &o,const GridMetric &m,Drainage &d,const Grid *rain,
              const Grid *sources,double sourceVolume,bool ambient=true) {
    d.flow.resize(o.out.size());
    for(int z=0;z<o.h;++z) {
        if(o.stop.load())return false;
        for(int x=0;x<o.w;++x) {
            const int k=z*o.w+x;
            const double supply=unit(readAt(rain,k,ambient?1.:0.));
            d.flow[k]=float(m.weight(x,z)*supply+unit(readAt(sources,k))*sourceVolume);
        }
    }
    return true;
}
}

bool storm(const Op &o,SnowScale scale,Drainage &d) {
    const GridMetric m(o.w,o.h,scale);
    if(!flood(o.out,o.w,o.h,nullptr,o.stop,d,{},scale.dx,scale.dz)) {
        if(!o.stop.load())o.error="流水侵蚀排水拓扑无效";
        return false;
    }
    const auto channels=o.get("water");
    return rainfall(o,m,d,o.get("rain"),channels,4,!channels) &&
           distribute(d,m,o.stop,0,nullptr);
}

bool catchment(const Op &o,SnowScale scale) {
    if(!o.room(o.out.size()*20))return true;
    Drainage d;
    const auto rain=o.get("rain"),sources=o.get("sources"),preserve=o.get("preserve");
    if((rain && rain->size()!=o.src->size()) || (sources && sources->size()!=o.src->size()) ||
       !flood(*o.src,o.w,o.h,preserve,o.stop,d,{},scale.dx,scale.dz)) {
        if(!o.stop.load())o.error="汇流高度或降雨尺寸无效";
        return true;
    }
    const GridMetric m(o.w,o.h,scale);
    const double sourceArea=std::max(0.,o.num("sourceFlow",16))/(scale.dx*scale.dz);
    if(!rainfall(o,m,d,rain,sources,sourceArea) ||
       !distribute(d,m,o.stop,std::clamp(o.num("convergence",1.5),0.,24.),nullptr))return true;
    const double strength=std::max(0.,o.num("strength",1));
    const bool raw=o.num("rawArea")!=0;
    const double cellArea=scale.dx*scale.dz;
    const double denominator=std::log1p(cellArea*std::max(1,o.w-1)*double(std::max(1,o.h-1)));
    o.map([&](int k,int,int,double,double,double){
        const double catchmentArea=d.flow[k]*cellArea;
        return raw?catchmentArea:unit(strength*std::log1p(catchmentArea)/denominator);
    },false);
    return true;
}
}

namespace {
void bankDistance(Grid &dist,int w,int h,const std::atomic_bool &stop,SnowScale scale) {
    const auto dx=float(scale.dx),dz=float(scale.dz),diagonal=std::hypot(dx,dz);
    for(int s:{1,-1}) {
        for(int z=s>0?0:h-1;z>=0&&z<h;z+=s) {
            if(stop.load())return;
            for(int x=s>0?0:w-1;x>=0&&x<w;x+=s) {
                int k=z*w+x;
                if(x-s>=0&&x-s<w)dist[k]=std::min(dist[k],dist[k-s]+dx);
                if(z-s>=0&&z-s<h) {
                    int b=k-s*w;
                    dist[k]=std::min(dist[k],dist[b]+dz);
                    if(x)dist[k]=std::min(dist[k],dist[b-1]+diagonal);
                    if(x+1<w)dist[k]=std::min(dist[k],dist[b+1]+diagonal);
                }
            }
        }
    }
}

// Consider a notch only if it removes less material than filling the
// connected depression. Re-flood the carved terrain to resolve nested
// basins and avoid creating a second closed depression behind a ridge.
bool breach(const Op &o,Drainage &d,SnowScale scale,double limit) {
    const natural::GridMetric m(o.w,o.h,scale);
    const auto preserve=o.get("preserve");
    const int n=o.w*o.h;
    if(!o.room(size_t(n)*20))return false;
    o.out=*o.src;
    bool altered=false;
    {
        Grid().swap(d.flow);
        std::vector<unsigned char> visited(n,0);
        std::vector<int> basin;
        basin.reserve(n);
        for(int seed=0;seed<n;++seed) {
            if((seed&4095)==0 && o.stop.load())return false;
            if(visited[seed] || d.filled[seed]<=(*o.src)[seed])continue;
            basin.clear();
            basin.push_back(seed);
            visited[seed]=1;
            int pit=seed;
            double fill=0;
            for(size_t pos=0;pos<basin.size();++pos) {
                if((pos&4095)==0 && o.stop.load())return false;
                const int k=basin[pos];
                fill+=(d.filled[k]-(*o.src)[k])*m.weight(k);
                if((*o.src)[k]<(*o.src)[pit])pit=k;
                m.adjacent(k%o.w,k/o.w,[&](int b,double){
                    if(!visited[b] && d.filled[b]>(*o.src)[b] && d.filled[k]==d.filled[b]) {
                        visited[b]=1;
                        basin.push_back(b);
                    }
                });
            }
            const float level=(*o.src)[pit];
            if(d.filled[pit]-level>limit)continue;
            double cost=0;
            int k=d.down[pit];
            size_t count=0;
            bool blocked=false;
            while(k>=0 && o.out[k]>=level) {
                if((++count&4095)==0 && o.stop.load())return false;
                const double cut=o.out[k]-level;
                cost+=cut*m.weight(k);
                if(cost>=fill || cut>limit || readAt(preserve,k)>.5){blocked=true;break;}
                k=d.down[k];
            }
            if(blocked || !count)continue;
            for(int b=d.down[pit];b!=k;b=d.down[b]) {
                if((--count&4095)==0 && o.stop.load())return false;
                if(o.out[b]>level) {o.out[b]=level;altered=true;}
            }
        }
    }
    // Widen the selected cuts by propagating their remaining excavation
    // depth down a bank ramp. The original elevation and protected cells
    // stay immutable. This temporary occupies the unused flow allocation.
    const double halfWidth=.5*std::max(0.,o.num("breachWidth"));
    if(altered && halfWidth>0) {
        Grid excavation(n);
        for(int k=0;k<n;++k) {
            if((k&8191)==0 && o.stop.load())return false;
            excavation[k]=(*o.src)[k]-o.out[k];
        }
        const double ramp=limit/halfWidth;
        for(int sign:{1,-1})for(int z=sign>0?0:o.h-1;z>=0 && z<o.h;z+=sign) {
            if(o.stop.load())return false;
            for(int x=sign>0?0:o.w-1;x>=0 && x<o.w;x+=sign) {
                const int k=z*o.w+x;
                if(readAt(preserve,k)>.5)continue;
                m.adjacent(x,z,[&](int b,double distance){
                    excavation[k]=std::max(excavation[k],float(excavation[b]-ramp*distance));
                });
                o.out[k]=(*o.src)[k]-excavation[k];
            }
        }
    }
    if(altered && !flood(o.out,o.w,o.h,preserve,o.stop,d,{},scale.dx,scale.dz))return false;
    o.out=d.filled;
    // A changed result no longer belongs to the input topology.
    if(altered)d={};
    return true;
}
}

bool drainageWorld(const QString &type,const Op &o,Drainage &d,SnowScale scale) {
    const bool reshape=type=="drainage",wet=type=="moisture";
    if(!reshape&&!wet&&type!="waterways")return false;
    const size_t size=size_t(o.w)*o.h;
    const auto rain=o.get("rain"),sources=o.get("sources"),hard=o.get("hardness");
    const auto water=o.get("water"),preserve=o.get("preserve");
    if(!o.src || o.src->size()!=size || o.out.size()!=size || !(scale.dx>0) || !(scale.dz>0)) {
        o.error="水文分析需要有效高度输入和采样格距";return true;
    }
    for(auto a:{rain,sources,hard,water,preserve}) if(a && a->size()!=size) {
        o.error="水文输入尺寸不符";return true;
    }
    const int field=wet?8:int(o.num("field"));
    if(o.stop.load())return true;
    const bool channel=!reshape && field!=2 && field!=3 && field!=8 && field!=11 &&
                       o.num("width",6)>0 && !(field==7 && water);
    const bool extra=field==8 || channel || (reshape && o.num("breach")>0);
    if(!o.room(size*(d.order.empty()||extra?20:16)))return true;
    if(d.order.empty() && !flood(*o.src,o.w,o.h,preserve,o.stop,d,{},scale.dx,scale.dz)) {
        d.order.clear();
        if(!o.stop.load())o.error="水文拓扑不可用";
        return true;
    }
    if(reshape) {
        const double maxCut=o.num("breach")/std::max(1.e-6,scale.rise);
        if(field==0) {
            if(maxCut>0)breach(o,d,scale,maxCut);
            else o.out=d.filled;
        } else if(field==1)o.map([&](int k,int,int,double,double,double a){return d.filled[k]-a;},false);
        else {
            std::fill(o.out.begin(),o.out.end(),0.f);
            for(int k:d.order) {
                if((k&16383)==0 && o.stop.load())return true;
                const int b=d.down[k];
                if(field==2) {
                    if(b>=0 && d.filled[k]>(*o.src)[k] && d.filled[b]==(*o.src)[b])o.out[b]=1;
                } else {
                    o.out[k]=b<0?float((k+1.)/(size+1.)):o.out[b];
                }
            }
        }
        return true;
    }

    const natural::GridMetric metric(o.w,o.h,scale);
    const double area=std::max(1.,unit(o.num("area",.006))*size);
    const double cut=unit(o.num("cut",.04));
    const double radius=std::max(.001,o.num("radius",12));
    const double rise=std::max(1.e-6,scale.rise);
    const double pitch=std::sqrt(scale.dx*scale.dz);
    const double logArea=std::log1p(double(size));
    Grid slope;
    if(field==8) {
        if(!natural::rainfall(o,metric,d,rain,sources,area) ||
           !natural::distribute(d,metric,o.stop,std::clamp(o.num("convergence",1.5),0.,24.),&slope))return true;
    } else if(field!=3 && field!=11 && !(field==7 && water)) {
        const double exponent=std::clamp(o.num("convergence"),0.,24.);
        if(exponent>0) {
            if(!natural::rainfall(o,metric,d,rain,sources,area) ||
               !natural::distribute(d,metric,o.stop,exponent,nullptr))return true;
        } else if(!accumulate(d,rain,sources,float(area),o.stop))return true;
    }
    // World-space floodplain. Each cell stores one index into the flow grid,
    // avoiding a separate distance, width, stage and bed raster per outlet.
    std::vector<int> reach;
    const double width=std::max(0.,o.num("width",6)),stage=unit(o.num("stage",.75));
    auto range=[&](int k,int seed) {
        return std::hypot((k%o.w-seed%o.w)*scale.dx,(k/o.w-seed/o.w)*scale.dz);
    };
    auto radiusAt=[&](int seed) {
        return .5*width*std::pow(std::min(256.,d.flow[seed]/area),.25);
    };
    if(channel) {
        reach.resize(size,-1);
        for(size_t k=0;k<size;++k) {
            if((k&8191)==0 && o.stop.load())return true;
            if(d.flow[k]>.5*area)reach[k]=int(k);
        }
        for(int sign:{1,-1}) {
            for(int z=sign>0?0:o.h-1;z>=0 && z<o.h;z+=sign) {
                if(o.stop.load())return true;
                for(int x=sign>0?0:o.w-1;x>=0 && x<o.w;x+=sign) {
                    const int k=z*o.w+x;
                    if(reach[k]==k)continue;
                    auto offer=[&](int adjacent) {
                        const int seed=reach[adjacent];
                        if(seed<0 || seed==reach[k])return;
                        const double dist=range(k,seed);
                        if(dist>2.*width+radius)return;
                        if(reach[k]<0 || dist<range(k,reach[k]))reach[k]=seed;
                    };
                    if(x-sign>=0 && x-sign<o.w)offer(k-sign);
                    if(z-sign>=0 && z-sign<o.h) {
                        offer(k-sign*o.w);
                        if(x)offer(k-sign*o.w-1);
                        if(x+1<o.w)offer(k-sign*o.w+1);
                    }
                }
            }
        }
    }
    if(field==7 && channel) {
        o.map([&](int k,int,int,double,double,double base){
            if(d.filled[k]>base)return 0.;
            const int seed=reach[k];
            return seed<0?1.:unit((range(k,seed)-radiusAt(seed))/radius);
        },false);
        return true;
    }
    if(field==7 || field==8) {
        o.map([&](int k,int,int,double,double,double a){
            const bool bank=water?(*water)[k]>.5:d.flow[k]>=area || (d.filled[k]>a && d.flow[k]>0);
            return bank?0.:1.e8;
        },false);
        bankDistance(o.out,o.w,o.h,o.stop,scale);
    }
    const double humidity=unit(o.num("humidity",.25));
    const double extent=pitch*std::sqrt(double(std::max(1,o.w-1))*std::max(1,o.h-1));
    const double drainageLength=extent*.5*(1.-humidity)/std::max(1.e-6,humidity);
    o.map([&](int k,int x,int z,double,double,double base){
        if(field==7)return unit(o.out[k]/radius);
        if(field==11)return double(d.filled[k]>base);
        const int center=channel && reach[k]>=0?reach[k]:k;
        const int b=d.down[center];
        const double vx=b<0?0:(b%o.w-center%o.w)*scale.dx;
        const double vz=b<0?0:(b/o.w-center/o.w)*scale.dz;
        if(field==3) {
            if(b<0)return 0.;
            const double bearing=.5+std::atan2(vz,vx)/turn-scale.yaw/360.;
            return bearing-std::floor(bearing);
        }
        const double q=d.flow[center],ratio=q/area;
        if(field==2)return unit(std::log1p(q)/logArea);
        if(field==8) {
            if(water && (*water)[k]>.5f)return 1.;
            if(q<=0 || humidity<=0)return 0.;
            // Compare specific catchment length with a slope-dependent
            // drainage length. Endpoints need a one-sided gradient since
            // they are outlets in the flood topology.
            double grade=slope[k];
            if(b<0)metric.adjacent(x,z,[&](int j,double dist){
                grade=std::max(grade,std::abs(d.filled[k]-d.filled[j])*rise/dist);
            });
            const double flux=q*pitch;
            const double ratioWet=flux/(flux+grade*drainageLength);
            const double saturation=std::pow(ratioWet,.75);
            const double margin=1.-ease(o.out[k]/radius);
            return unit(saturation+(1.-saturation)*margin*unit(q/area)*humidity);
        }
        const double section=channel && reach[k]>=0?1.-sq(unit(range(k,center)/radiusAt(center))):1.;
        const double stream=ease(ratio-.5)*section;
        if(field==0)return stream;
        const double grade=b<0?0:(d.filled[center]-d.filled[b])*rise/std::hypot(vx,vz);
        const double hydraulicRadius=std::cbrt(ratio);
        const double velocity=std::sqrt(grade)*hydraulicRadius;
        const double speed=velocity/(1.+velocity);
        if(field==4)return speed*stream;
        const double pool=d.filled[k]-base;
        const double incision=cut*ease(ratio-.5)*hydraulicRadius/(1.+hydraulicRadius);
        const double thalweg=(*o.src)[center]-incision*(.5+.5*speed);
        const double resistance=std::max(unit(readAt(hard,k)),double(readAt(preserve,k)>.5));
        const double scour=incision>0?std::max(0.,base-thalweg)*section*(1.-resistance):0.;
        const double silt=scour*(1.-speed)*.5;
        const double bed=base-scour+silt;
        const double surface=pool>0?double(d.filled[k]):
            d.filled[center]-(1.-stage)*incision*sq(.5+.5*speed);
        const double depth=pool>0 || (stream>0 && scour>0 && stage>0)?std::max(0.,surface-bed):0.;
        if(field==5)return depth;
        if(field==6)return depth>0?surface:0.;
        if(field==9)return scour;
        if(field==10)return silt;
        return bed;
    },false);
    return true;
}

bool drainage(const QString &type,const Op &o,Drainage &d) {
    return drainageWorld(type,o,d,{o.dx,o.dz,o.rise,o.yaw});
}
}
