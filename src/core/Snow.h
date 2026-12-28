#pragma once
#include "TerrainOps.h"

namespace wb::terrain {
struct SnowScale {
    double dx, dz, rise, yaw;
};

// The outer samples represent half cells. Transfer volume, then convert it
// back to local depth using the receiving cell's control area.
inline bool solveSnow(const Op &o, SnowScale scale, Grid *depth, Grid *cover, bool surface=true) {
    const auto [dx,dz,rise,yaw]=scale;
    if(o.stop.load())return false;
    if(!o.src || !(rise>0) || !(dx>0) || !(dz>0)) {
        o.error="世界尺度积雪需要高度输入和正的高度范围";
        return false;
    }
    const auto size=o.out.size();
    if(o.w<1 || o.h<1 || size!=size_t(o.w)*o.h || o.src->size()!=size) {
        o.error="积雪输入尺寸不符";
        return false;
    }
    const auto supply=o.get("supply"), domain=o.get("domain"), sun=o.get("sun");
    for(const auto field:{supply,domain,sun,o.mask})if(field && field->size()!=size) {
        o.error="积雪输入尺寸不符";
        return false;
    }
    const double line=o.num("lineY"), band=o.num("transition"), snowfall=o.num("fallDepth");
    const double tangent=std::tan(o.num("angleLimit")*turn/360.);
    const double adhesion=o.num("adhesion"), travel=o.num("travel");
    const double wind=o.num("drift"), angle=(o.num("windDirection")+yaw)*turn/360.;
    const double thaw=o.num("thaw"), solar=o.num("sunMelt"), full=o.num("fullCover");
    const double pitch=std::min(o.w==1?dz:dx,o.h==1?dx:dz);
    const double needed=std::ceil(travel/pitch);
    if(!std::isfinite(needed) || needed>256 || needed<0 || !(full>0)) {
        o.error="积雪滑移超过 256 个子步，请缩短搬运距离或降低分辨率";
        return false;
    }
    const int steps=int(needed);
    const bool fill=surface && steps && snowfall>0 && o.w>2 && o.h>2;
    if(!o.room(size*sizeof(float)*((fill?4:2)+int(depth!=nullptr)+int(cover!=nullptr))))return false;
    auto valid=[&](int k){return !domain || (*domain)[k]>.5f;};
    auto area=[&](int x,int z) {
        return ((o.w>1 && (x==0||x==o.w-1))?.5:1.)*((o.h>1 && (z==0||z==o.h-1))?.5:1.);
    };
    Grid snow(size), next(size);
    for(int z=0;z<o.h;++z) {
        if(o.stop.load())return false;
        for(int x=0;x<o.w;++x) {
            int k=z*o.w+x;
            if(!valid(k))continue;
            const double y=o.low+rise*(*o.src)[k];
            const double fraction=band>0?ease(.5+(y-line)/band):double(y>=line);
            snow[k]=float(snowfall*fraction*unit(readAt(supply,k,1)));
        }
    }
    // A slab which breaks free travels farther than slow local creep.
    // Trace a finite downhill ray in world space, spreading the volume
    // along its runout to avoid concentrating it at one landing cell.
    // The local relaxation below
    // handles the remaining loose layer and wind.
    const double runout=std::clamp(o.num("runout",1.),0.,4.);
    if(runout>0 && travel>0 && snowfall>0 && tangent>0) {
        next=snow;
        const double reach=std::min(64.*pitch,runout*std::min(travel,snowfall)*32.*(1.-adhesion));
        for(int z=0;z<o.h && reach>0;++z) {
            if(o.stop.load())return false;
            for(int x=0;x<o.w;++x) {
                const int k=z*o.w+x;
                if(snow[k]<=0)continue;
                const double gx=(o.at(x-1,z)-o.at(x+1,z))*rise/((x>0 && x+1<o.w?2.:1.)*dx);
                const double gz=(o.at(x,z-1)-o.at(x,z+1))*rise/((z>0 && z+1<o.h?2.:1.)*dz);
                const double grade=std::hypot(gx,gz);
                const double release=ease((grade/tangent-.45)/.7);
                if(release<=0)continue;
                const double path=reach*std::sqrt(release);
                const int samples=std::max(1,int(std::ceil(path/pitch)));
                const double amount=snow[k]*release*(1.-.5*adhesion)/samples;
                int prev=k;
                double moved=0;
                for(int j=1;j<=samples;++j) {
                    const double t=path*j/samples/grade;
                    const double px=x+gx*t/dx,pz=z+gz*t/dz;
                    if(px<0 || px>o.w-1 || pz<0 || pz>o.h-1)break;
                    const int ix=int(px+.5),iz=int(pz+.5),target=iz*o.w+ix;
                    if(!valid(target) || !valid(iz*o.w+prev%o.w) || !valid(prev/o.w*o.w+ix)
                        || (*o.src)[target]>(*o.src)[prev])break;
                    if(domain && (!valid(int(pz)*o.w+int(px)) || !valid(int(std::ceil(pz))*o.w+int(px)) ||
                                  !valid(int(pz)*o.w+int(std::ceil(px))) || !valid(int(std::ceil(pz))*o.w+int(std::ceil(px)))))break;
                    prev=target;
                    const double fx=px-int(px),fz=pz-int(pz);
                    for(int row=0;row<2;++row)for(int col=0;col<2;++col) {
                        const double share=(col?fx:1.-fx)*(row?fz:1.-fz);
                        if(share<=0)continue;
                        const int u=int(px)+col,v=int(pz)+row,dest=v*o.w+u;
                        if(dest==k || (*o.src)[dest]>(*o.src)[k])continue;
                        next[dest]+=float(amount*share*area(x,z)/area(u,v));
                        moved+=amount*share;
                    }
                }
                next[k]-=float(moved);
            }
        }
        snow.swap(next);
    }
    struct Direction {int x,z; double distance,drift;};
    Direction dirs[8];
    int n=0;
    for(int z=-1;z<=1;++z)for(int x=-1;x<=1;++x)if(x||z) {
        const double d=std::hypot(x*dx,z*dz);
        dirs[n++]={x,z,d,wind*std::max(0.,(x*dx*std::cos(angle)+z*dz*std::sin(angle))/d)};
    }
    for(int step=0;step<steps;++step) {
        if(o.stop.load())return false;
        next=snow;
        const double duration=std::min(pitch,travel-step*pitch);
        for(int z=0;z<o.h;++z) {
            if(o.stop.load())return false;
            for(int x=0;x<o.w;++x) {
                const int k=z*o.w+x;
                if(snow[k]<=0)continue;
                double demand[8]{}, sum=0;
                for(int j=0;j<8;++j) {
                    const auto &d=dirs[j];
                    const int tx=x+d.x,tz=z+d.z,b=tz*o.w+tx;
                    if(tx<0||tx>=o.w||tz<0||tz>=o.h||!valid(b))continue;
                    if(d.x && d.z && (!valid(z*o.w+tx)||!valid(tz*o.w+x)))continue;
                    const double drop=rise*((*o.src)[k]-(*o.src)[b])+snow[k]-snow[b];
                    const double excess=std::max(0.,drop-tangent*d.distance);
                    const double slip=excess*(1.-adhesion/(1.+excess/d.distance));
                    // Advect on exposed surfaces. A step facing into the wind
                    // shields the receiving cell and intercepts drifting snow.
                    const double uphill=std::max(0.,-drop/d.distance);
                    const double exposed=d.drift*snow[k]/(1.+uphill*uphill);
                    demand[j]=(slip+exposed)*duration/d.distance;
                    sum+=demand[j];
                }
                if(sum==0)continue;
                const double moved=std::min(double(snow[k])*.5*duration/pitch,sum/8.);
                next[k]-=float(moved);
                for(int j=0;j<8;++j)if(demand[j]>0) {
                    const int tx=x+dirs[j].x,tz=z+dirs[j].z;
                    next[tz*o.w+tx]+=float(moved*(demand[j]/sum)*area(x,z)/area(tx,tz));
                }
            }
        }
        snow.swap(next);
    }
    const double removal=std::max(0.,o.num("removeDepth"));
    const bool soft=o.num("softCover")!=0;
    if(depth)depth->resize(size);
    if(cover)cover->resize(size);
    for(size_t k=0;k<size;++k) {
        if(!(k%16384) && o.stop.load())return false;
        const double thermal=std::min(double(snow[k]),thaw);
        const double radiation=std::min(snow[k]-thermal,solar*unit(readAt(sun,int(k),1)));
        const double visible=std::max(0.,(snow[k]-thermal-radiation)*unit(readAt(o.mask,int(k),1))-removal);
        if(depth && visible>65535./1024.) {
            o.error="雪厚超过保存范围，请减少降雪或搬运距离";
            return false;
        }
        if(depth)(*depth)[k]=float(visible);
        if(cover)(*cover)[k]=float(soft?ease(visible/full):unit(visible/full));
        snow[k]=float(visible/rise);
        o.out[k]=float((*o.src)[k]+visible/rise);
    }
    if(!fill || o.stop.load())return !o.stop.load();

    // A settled layer can bridge a narrow depression. Separate the relief
    // hidden under that layer from the transported depth and its coverage.
    // An undecimated pyramid preserves the phase of thin gullies. A hole
    // wider than the physical runout cannot be bridged by this pass.
    Grid coarse=*o.src, support(size);
    const int radius=std::min(std::min(o.w,o.h)/2,64);
    const double reach=std::min(travel*8.,snowfall*48.);
    const auto open=[&](int k){return valid(k) && readAt(o.mask,k,1)>0;};
    const bool bound=domain || o.mask;
    for(int r=1;r<=radius && r*pitch<=reach;r*=2) {
        const int rx=std::min(o.w-1,int(std::round(r*pitch/dx)));
        const int rz=std::min(o.h-1,int(std::round(r*pitch/dz)));
        auto smooth=[&](const Grid &input,Grid &dest,int step,int count,int stride) {
            bands(o.w,o.h,[&](int first,int end) {
                for(int z=first;z<end && !o.stop.load();++z)for(int x=0;x<o.w;++x) {
                    const int k=z*o.w+x,i=stride==1?x:z;
                    auto tap=[&](int sign) {
                        if(i+sign*step<0 || i+sign*step>=count)return input[k];
                        if(bound)for(int j=1;j<=step;++j)
                            if(!open(k+sign*j*stride))return input[k];
                        return input[k+sign*step*stride];
                    };
                    dest[k]=.5f*input[k]+.25f*(tap(-1)+tap(1));
                }
            });
        };
        smooth(snow,next,rx,o.w,1);
        if(o.stop.load())return false;
        smooth(next,snow,rz,o.h,o.w);
        if(o.stop.load())return false;
        smooth(coarse,next,rx,o.w,1);
        if(o.stop.load())return false;
        smooth(next,support,rz,o.h,o.w);
        if(o.stop.load())return false;
        for(size_t k=0;k<size;++k) {
            if((k&16383)==0 && o.stop.load())return false;
            const float gap=support[k]-coarse[k];
            if(gap>0 && gap<snow[k] && o.out[k]>(*o.src)[k])
                o.out[k]+=gap*float(unit(readAt(o.mask,int(k),1)));
        }
        coarse.swap(support);
    }
    return !o.stop.load();
}
}
