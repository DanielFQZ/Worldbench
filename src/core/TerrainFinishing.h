#pragma once
#include "TerrainOps.h"
#include <array>
#include <numeric>

namespace wb::terrain::finish {
// The native height equalizer remains in TerrainFilters. The fixed table
// treats the signal as a normalized scalar, the other modes use its extent.
inline bool equalize(const Op &o,Grid &v,int mode,const Grid *mask=nullptr,double amount=1.) {
    if(v.empty() || amount==0)return true;
    const bool adaptive=mode==3;
    const int size=adaptive?std::max(2,int(std::ceil(16*std::sqrt(std::sqrt(double(v.size())))))):256;
    if(!o.room((size+1)*sizeof(double)))return false;
    double low=INFINITY,high=-INFINITY;
    for(size_t i=0;i<v.size();++i) {
        if(!(i%16384) && o.stop.load())return false;
        if(mask && (*mask)[i]<=0)continue;
        low=std::min(low,double(v[i]));
        high=std::max(high,double(v[i]));
    }
    if(low>high)return true;
    std::vector<double> table(size+1);
    const auto index=[&](double h){
        const double y=mode==1?h:low<high?(h-low)/(high-low):0.;
        return (size-1)*unit(y);
    };
    for(size_t i=0;i<v.size();++i) {
        if(!(i%16384) && o.stop.load())return false;
        const double u=index(v[i]),weight=unit(readAt(mask,int(i),1.));
        const int left=int(u);
        const double spill=adaptive?weight*(u-left):0.;
        table[left+int(adaptive)]+=weight-spill;
        if(spill>0)table[left+2]+=spill;
    }
    std::partial_sum(table.begin(),table.end(),table.begin());
    auto lookup=[&](double h) {
        const double t=adaptive?std::min(double(size),index(h)*size/(size-1)):index(h);
        const int i=int(t);
        return std::lerp(table[i],table[std::min(i+1,size)],t-i);
    };
    const double start=adaptive?0.:lookup(low),range=lookup(high)-start;
    bands(o.w,o.h,[&](int first,int end) {
        for(int z=first;z<end && !o.stop.load();++z)for(int i=z*o.w;i<(z+1)*o.w;++i) {
            const double sample=v[i];
            double rank=range>0?unit((lookup(sample)-start)/range):1.;
            if(adaptive && sample<=low)rank=0.;
            v[i]=float(std::lerp(sample,rank,amount*unit(readAt(mask,i,1.))));
        }
    });
    return !o.stop.load();
}

struct Axis {
    std::array<int,5> at{};
    std::array<double,5> weight{};
    Axis(int index,int samples,int target,bool reduce) {
        const double x=index*double(samples-1)/std::max(1,target-1);
        const int cell=int(x);
        if(samples==target) {at[0]=index;weight[0]=1.;return;}
        if(reduce) {
            const int anchor=cell-2;
            double sum=0;
            for(int j=0;j<5;++j) {
                at[j]=std::clamp(anchor+j,0,samples-1);
                weight[j]=std::exp(-sq(.5*(x-anchor-j)));
                sum+=weight[j];
            }
            for(auto &k:weight)k/=sum;
        } else {
            // Cubic B-spline reconstruction with repeated edge samples.
            for(int j=0;j<4;++j)at[j]=std::clamp(cell-1+j,0,samples-1);
            const double f=x-cell,g=1-f;
            weight={g*g*g/6.,(4+3*f*f*(f-2))/6.,(4+3*g*g*(g-2))/6.,f*f*f/6.,0};
        }
    }
    double sample(const float *values,int stride=1) const {
        double sum=0;
        for(int j=0;j<5;++j)sum+=weight[j]*values[at[j]*stride];
        return sum;
    }
};
struct Level {
    int w,h;
    Grid data;
    Level(int x,int z):w(x),h(z),data(size_t(x)*z) {}
    static int reduced(int n) {return n<=2?n:1+n/2;}
    // Separable convolution. Store a single intermediate strip per worker.
    bool reduce(const Op &o,const Grid &src,int width,int depth) {
        std::vector<Axis> axis;
        axis.reserve(w);
        for(int x=0;x<w;++x)axis.emplace_back(x,width,w,true);
        bands(w,h,[&](int first,int end) {
            Grid row(width);
            for(int z=first;z<end && !o.stop.load();++z) {
                const Axis az(z,depth,h,true);
                for(int x=0;x<width;++x)row[x]=float(az.sample(src.data()+x,width));
                for(int x=0;x<w;++x)data[z*w+x]=float(axis[x].sample(row.data()));
            }
        });
        return !o.stop.load();
    }
    void expand(const Op &o,Grid &dst,double mix) const {
        std::vector<Axis> axis;
        axis.reserve(o.w);
        for(int x=0;x<o.w;++x)axis.emplace_back(x,w,o.w,false);
        bands(o.w,o.h,[&](int first,int end) {
            Grid row(w);
            for(int z=first;z<end && !o.stop.load();++z) {
                const Axis az(z,h,o.h,false);
                for(int x=0;x<w;++x)row[x]=float(az.sample(data.data()+x,w));
                for(int x=0;x<o.w;++x) {
                    float &out=dst[z*o.w+x];
                    out=float(std::lerp(double(out),axis[x].sample(row.data()),mix));
                }
            }
        });
    }
};
inline bool soften(const Op &o,Grid &v,double radius,size_t occupied) {
    if(!(radius>0))return true;
    const double depth=std::log2(1+radius);
    int w=o.w,h=o.h;
    Level current(0,0);
    for(int step=1;step<=std::ceil(depth);++step) {
        if(o.stop.load())return false;
        const int nx=Level::reduced(w),nz=Level::reduced(h);
        if(nx==w && nz==h)break;
        const size_t overhead=size_t(o.w)*(sizeof(Axis)+10*sizeof(float));
        if(!o.room(occupied+overhead+sizeof(float)*(current.data.size()+size_t(nx)*nz)))return false;
        Level smaller(nx,nz);
        if(!smaller.reduce(o,step==1?v:current.data,w,h))return false;
        current=std::move(smaller);w=nx;h=nz;
        const bool last=w<=2 && h<=2;
        if(step+1>depth || last)current.expand(o,v,std::min(1.,depth-step+1));
    }
    return !o.stop.load();
}

inline double samplePitch(const Op &o) {
    return std::sqrt(o.dx*o.dz*(1.-1./std::max(2,o.w))*(1.-1./std::max(2,o.h)));
}
inline void blur(const Op &o) {
    if(!o.src)return;
    const double amount=std::clamp(o.num("radius"),0.,4096.);
    const int units=int(o.num("units",1));
    const double radius=units==2?amount:units==1?amount/std::max(1.e-8,samplePitch(o)):
        amount*std::sqrt(double(o.w)*o.h)/512;
    o.out=*o.src;
    if(!radius)return;
    if(!o.mask){soften(o,o.out,radius,0);return;}
    const size_t occupied=o.out.size()*sizeof(float);
    if(!o.room(occupied))return;
    Grid support(o.out.size());
    for(size_t k=0;k<support.size();++k) {
        if(!(k%16384) && o.stop.load())return;
        support[k]=float(unit((*o.mask)[k]));
        o.out[k]*=support[k];
    }
    if(!soften(o,o.out,radius,occupied)||!soften(o,support,radius,occupied))return;
    o.map([&](int k,int,int,double,double,double h){
        return support[k]>1.e-7?o.out[k]/support[k]:h;
    });
}
}
