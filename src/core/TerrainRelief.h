#pragma once
#include "TerrainOps.h"

namespace wb::terrain::relief {

// A physical footprint, independent of pixel density. The input remains
// immutable for tiled worker reads, including the end points of each row.
inline bool lowpass(const Op &o,const Grid &source,Grid &dest,double sigma) {
    const size_t n=size_t(o.w)*o.h;
    if(!o.room(2*n*sizeof(float)+2048*sizeof(double)))return false;
    Grid temp(n);
    dest.resize(n);
    for(int axis=0;axis<2;++axis) {
        const int count=axis?o.h:o.w, stride=axis?o.w:1;
        const double scale=sigma/(axis?o.dz:o.dx);
        const auto &input=axis?temp:source;
        auto &output=axis?dest:temp;
        if(scale>16) {
            // Three moving averages approximate a Gaussian at large radii.
            // Reuse a single row per worker, not another full terrain.
            if(!o.room(2*n*sizeof(float)+10*size_t(count)*sizeof(float)))return false;
            const int radius=int(std::min(double(count-1),std::round(scale-.5)));
            const int lines=axis?o.w:o.h;
            bands(count,lines,[&](int a,int b) {
                Grid row(count);
                for(int line=a;line<b && !o.stop.load();++line) {
                    const int offset=axis?line:line*o.w;
                    auto average=[&](const float *from,int step,float *to,int next) {
                        double sum=radius*double(from[0]);
                        for(int j=0;j<=radius;++j)sum+=from[j*step];
                        for(int j=0;j<count;++j) {
                            to[j*next]=float(sum/(2*radius+1));
                            sum+=double(from[std::min(count-1,j+radius+1)*step])-from[std::max(0,j-radius)*step];
                        }
                    };
                    average(input.data()+offset,stride,output.data()+offset,stride);
                    average(output.data()+offset,stride,row.data(),1);
                    average(row.data(),1,output.data()+offset,stride);
                }
            });
            if(o.stop.load())return false;
            continue;
        }
        const int r=int(std::min(std::ceil(3*scale),double(count-1)));
        std::vector<double> kernel(r+1);
        double weight=0;
        for(int j=0;j<=r;++j) {
            kernel[j]=std::exp(-.5*sq(j/std::max(1.e-8,scale)));
            weight+=(j?2:1)*kernel[j];
        }
        bands(o.w,o.h,[&](int a,int b){
            for(int z=a;z<b && !o.stop.load();++z)
                for(int x=0;x<o.w;++x) {
                    const int i=z*o.w+x, pos=axis?z:x;
                    double value=input[i];
                    for(int j=1;j<=r;++j)
                        value+=kernel[j]*(input[i-stride*std::min(j,pos)]+input[i+stride*std::min(j,count-pos-1)]);
                    output[i]=float(value/weight);
                }
        });
        if(o.stop.load())return false;
    }
    return true;
}

// Bring exposed rock forward along each principal slope. Each source
// sample has its own travel budget, so a resistant layer uphill can
// form a sharp ledge without raising a summit.
inline void outcrop(const Op &o) {
    if(!o.src){o.error="地层上挤需要连接高度";return;}
    const int field=int(o.num("field"));
    const double thickness=std::max(.00001,o.num("period",.08)), rise=std::max(.001,std::abs(o.rise));
    const double scale=thickness*rise, travel=std::min(scale,unit(o.num("strength",.025))*rise);
    const double lx=std::max(1,o.w-1)*o.dx,lz=std::max(1,o.h-1)*o.dz;
    const double angle=o.num("direction")*turn/360;
    const int layers=std::clamp(int(o.num("layers",3)),1,8);
    const auto guide=o.get("guide");
    const double tilt=o.num("tilt"),warp=o.num("warp");
    if(!field && !travel){o.out=*o.src;return;}
    Grid slope;
    // Keep the diagnostic exposure field on its original smoothing radius.
    const double radius=scale*(field==2 ? .25 : .225);
    if(field!=1 && !lowpass(o,*o.src,slope,radius))return;
    if(field==2) {
        o.map([&](int k,int x,int z,double,double,double){
            const double gx=(slope[k+(x<o.w-1)]-slope[k-(x>0)])*rise/(2*o.dx);
            const double gz=(slope[k+o.w*(z<o.h-1)]-slope[k-o.w*(z>0)])*rise/(2*o.dz);
            return ease(std::hypot(gx,gz)/std::tan(50*turn/360));
        },false);
        return;
    }
    const size_t n=size_t(o.w)*o.h;
    if(!field && !o.room((2*n+10*size_t(std::max(o.w,o.h)))*sizeof(float)))return;
    Grid reach(field?0:n);
    o.map([&](int k,int,int,double u,double v,double y){
        const double offset=((u-.5)*lx*std::cos(angle)+(v-.5)*lz*std::sin(angle))/std::max(lx,lz);
        const double phase=(y+offset*tilt+warp*(readAt(guide,k,.5)-.5))/thickness;
        double sum=0,total=0;
        for(int i=0;i<layers;++i) {
            const double rate=double(1<<i);
            sum+=std::cos(turn*phase*rate+double(i))/rate;
            total+=1/rate;
        }
        const double hard=unit(.5+.5*sum/total);
        if(field==1)return hard;
        // A thin toe cannot carry the same ledge as a high bed. The fourth
        // root gives diminishing returns as overburden increases.
        reach[k]=float(travel*std::sqrt(std::sqrt(unit(y)))*std::lerp(.9,1.5,hard));
        return y;
    },false);
    if(field || o.stop.load())return;
    for(int axis=0;axis<2;++axis) {
        const int count=axis?o.h:o.w,stride=axis?o.w:1,lines=axis?o.w:o.h;
        const double pitch=axis?o.dz:o.dx;
        // Workers own disjoint lines. Freeze one profile for each worker
        // so ledges cannot propagate again during the same sweep.
        bands(count,lines,[&](int a,int b){
            Grid profile(count);
            for(int line=a;line<b && !o.stop.load();++line) {
                const int base=axis?line:line*o.w;
                for(int j=0;j<count;++j)profile[j]=o.out[base+j*stride];
                for(int j=0;j<count;++j) {
                    if(!(j%128) && o.stop.load(std::memory_order_relaxed))return;
                    const int i=base+j*stride;
                    const double grade=(slope[i+stride*(j+1<count)]-slope[i-stride*(j>0)])*rise/(2*pitch);
                    // A 3:4 slope fully exposes a face. The quadratic
                    // falloff keeps the two axis contributions smooth.
                    const double exposure=unit(sq(grade/.75));
                    const int uphill=grade>0?1:-1;
                    const double support=std::min(scale,1.5*travel*exposure)/pitch;
                    const int limit=int(std::min(double(uphill>0?count-1-j:j),std::ceil(support)));
                    double top=profile[j];
                    for(int d=1;d<=limit;++d) {
                        const int s=j+d*uphill;
                        if(profile[s]<=top)continue;
                        const double span=std::min(scale,reach[base+s*stride]*exposure)/pitch;
                        const double share=unit(span-(d-1));
                        top=std::max(top,std::lerp(double(profile[j]),double(profile[s]),share));
                    }
                    o.out[i]=float(top);
                }
            }
        });
        if(o.stop.load())return;
    }
    // Blend once, after both passes, to preserve the original mask boundary.
    if(o.mask)o.map([&](int k,int,int,double,double,double){return double(o.out[k]);});
}

// The cross section is specified vertically. A submerged shoal can occur
// inside a closed basin as well as beside the boundary of the map.
inline void shore(const Op &o) {
    if(!o.src || !(o.rise>0)) {o.error="海岸需要有效高程范围和高度输入";return;}
    const int field=int(o.num("field"));
    const double sea=(o.sea+o.num("seaOffset")-o.low)/o.rise;
    const double ledge=o.num("shoreHeight",1)/o.rise;
    const double shoal=o.num("beachWidth",.05), inland=o.num("landWidth",.09);
    const auto hard=o.get("hardness");
    const double power=unit(o.num("strength",.6));
    const double fill=unit(o.num("depositRate",.5));
    const double radius=o.num("fillRadius",2.);
    o.map([&](int k,int,int,double,double,double h){
        const double delta=h-sea, span=delta<0?shoal:inland;
        const double q=span>0?unit(1-std::abs(delta)/span):0.;
        // A shallow shelf has a gentler underwater shoulder than the
        // landward bank. Retain the original surface beyond either span.
        const double influence=delta<0?std::lerp(ease(q),q*q,.375):ease(q);
        const double mix=power*(1-unit(readAt(hard,k)))*unit(readAt(o.mask,k,1.));
        const double y=std::lerp(h,sea+ledge,mix*influence);
        const double band=(y-sea)/ledge;
        if(field==1)return unit(-band);
        if(field==2)return delta>=0?0.:(band<0?unit(1+band):unit(1-std::exp(std::log(256.)*(std::min(1.,band)-1))));
        if(field==3)return std::max(0.,sea-y);
        return y;
    },false);
    if(field || !fill || !power || radius<=0 || o.stop.load())return;
    Grid shelf;
    if(!lowpass(o,o.out,shelf,radius))return;
    o.map([&](int k,int,int,double,double,double){
        const double y=o.out[k];
        const double amount=fill*power*unit((sea-y)/ledge)*unit(readAt(o.mask,k,1.))*(1-unit(readAt(hard,k)));
        return y+amount*std::max(0.,shelf[k]-y);
    },false);
}
inline bool evaluate(const QString &type,const Op &o) {
    if(type=="strata" && (o.num("uplift")==1 || o.num("field")==2))outcrop(o);
    else if(type=="coast" && o.num("shoreMode")==1)shore(o);
    else if(type=="coast" && o.num("field")>0) {
        // Keep the existing lateral solver and derive diagnostics from its actual profile.
        filters(type,o);
        if(o.stop.load() || !o.error.isEmpty() || !o.src || !(o.rise>0))return true;
        const auto sea=(o.sea+o.num("seaOffset")-o.low)/o.rise;
        o.map([&](int k,int,int,double,double,double){
            const double depth=sea-o.out[k],fraction=depth*o.rise/o.num("shoreHeight",1.);
            if(o.num("field")==1)return unit(fraction);
            if(o.num("field")==2)return unit(1-std::abs(fraction));
            return std::max(0.,depth);
        },false);
    } else return false;
    return true;
}
}
