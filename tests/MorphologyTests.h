#pragma once
#include "core/TerrainOps.h"
#include <stdexcept>

inline void morphologyChecks() {
    using namespace wb::terrain;
    const auto require=[](bool ok,const char *message) {
        if(!ok)throw std::runtime_error(message);
    };
    constexpr int w=23,h=15,mid=w*(h/2)+w/2;
    Grid src(w*h),out(w*h),mask(w*h);
    std::atomic_bool stop=false;
    QString error;
    QJsonObject p;
    Op o{w,h,stop,p,{},&src,nullptr,out,1ull<<20,error,0,100,0,2.,1.};
    auto run=[&](int kernel,double radius,int units=2) {
        p={{"morphKernel",kernel},{"radius",radius},{"units",units}};
        require(filters("morph",o)&&error.isEmpty(),"morphology calculation");
    };
    src[mid]=1;
    for(double r:{.2,.9,1.,1.7,2.,2.6,3.6,4.}) {
        run(3,r,1);
        for(int j=0;j<h;++j)for(int i=0;i<w;++i)
            require(out[j*w+i]==float(2*std::abs(i-w/2)<=r && std::abs(j-h/2)<=r),
                    "whole sample footprint respects both physical axes");
    }
    run(0,1.7,1);
    require(out[mid+1]==1 && out[mid+2*w]==1,"rounded square retains fractional world radius");
    run(1,3);
    require(std::abs(out[mid+w+2]-2./9.)<1.e-6 && out[mid+3]==0,"separable tent footprint");
    run(2,2,1);
    const double sigmaX=double(w)/(w-1),sigmaZ=2.*h/(h-1);
    require(std::abs(out[mid+w+1]-std::exp(-.5*(sq(1/sigmaX)+sq(1/sigmaZ))))<1.e-6,
            "Gaussian attenuation uses the sampling density on each axis");
    mask[mid+1]=.25f;
    o.mask=&mask;
    run(1,2);
    require(out[mid+1]==.125f && out[mid-1]==0 && out[mid]==1,"blend only after both passes");
    o.mask=nullptr;
    // Compare the optimized envelope against a direct 2D footprint search.
    for(int i=0;i<w*h;++i)src[i]=float((i*i+13*i)%31)/30.f;
    for(int kernel:{1,2})for(double r:{.45,2.75,5.,29.})for(int sign:{1,-1}) {
        run(kernel,sign*r);
        const auto span=std::ceil(r*(kernel==2?4.:1.));
        auto weight=[&](int d) {
            if(d>span)return 0.;
            return kernel==2?std::exp(-.5*sq(d/r)):1.-d/span;
        };
        for(int i=0;i<w*h;++i) {
            double expected=0;
            for(int j=0;j<w*h;++j) {
                const auto v=sign>0?src[j]:1.-src[j];
                expected=std::max(expected,v*weight(std::abs(i%w-j%w))*weight(std::abs(i/w-j/w)));
            }
            require(std::abs(out[i]-(sign>0?expected:1.-expected))<1.e-6,
                    "weighted expansion and contraction agree with exhaustive search");
        }
    }
    o.available=0;
    run(2,0);
    require(src==out,"neutral Gaussian is a copy");
    p["radius"]=1;
    require(filters("morph",o)&&!error.isEmpty(),"weighted profiles obey scratch memory budget");
}
