#pragma once
#include "core/TerrainRelief.h"
#include <stdexcept>

inline void outcropChecks() {
    using namespace wb::terrain;
    const auto check=[](bool ok,const char *why){if(!ok)throw std::runtime_error(why);};
    constexpr int w=121,h=67,mid=(h/2)*w+w/2;
    Grid ramp(w*h),result(w*h),mask(w*h,1.f),guide(w*h,.5f);
    QJsonObject p{{"uplift",1},{"layers",2},{"period",.06},{"strength",.002},{"warp",.06}};
    QString error;
    std::atomic_bool cancel{false};
    Op o{w,h,cancel,p,[&](const char *){return &guide;},&ramp,&mask,result,
         1u<<22,error,0,100,0,.5,1.,100};
    for(int i=0;i<w*h;++i)ramp[i]=float(.1+.005*(i%w));
    relief::outcrop(o);
    const Grid fractional=result;
    check(result[mid]>ramp[mid] && result[mid]<ramp[mid+1],"fractional uphill support in physical units");
    guide[mid+1]=.75f;
    relief::outcrop(o);
    check(result[mid]!=fractional[mid],"layer hardness sampled on the uphill ledge");
    guide[mid+1]=.5f;
    mask[mid]=0;
    mask[mid+1]=.5f;
    relief::outcrop(o);
    check(result[mid]==ramp[mid] && std::abs(result[mid+1]-.5f*(ramp[mid+1]+fractional[mid+1]))<1e-6,
          "protect masked columns and blend the final outcrop once");
    std::fill(mask.begin(),mask.end(),1.f);
    p["strength"]=.06;
    relief::outcrop(o);
    const Grid full=result;
    for(int i=0;i<w*h;++i) {
        const int ahead=std::min(w-1-i%w,12);
        check(full[i]>=ramp[i] && full[i]<=ramp[i+ahead]+1e-6f,"layer thickness bounds uphill support");
    }
    check(full[mid]>fractional[mid],"stronger uplift extends uphill reach");
    std::reverse(ramp.begin(),ramp.end());
    relief::outcrop(o);
    check(std::equal(result.rbegin(),result.rend(),full.begin()),"unwarped ramp mirrors with its slope");
    p["strength"]=0.;
    relief::outcrop(o);
    check(result==ramp,"zero strength is identity");
    p["strength"]=.025;
    p["field"]=2;
    relief::outcrop(o);
    check(result[mid]>0 && result[mid]<=1,"exposure remains an independent mask");
    p["field"]=0;
    for(int i=0;i<w*h;++i)ramp[i]=float(.05+.004*(i%w)+.005*(i/w));
    relief::outcrop(o);
    const Grid both=result;
    mask[mid]=.5f;
    relief::outcrop(o);
    check(both[mid]>ramp[mid] && std::abs(result[mid]-.5f*(ramp[mid]+both[mid]))<1e-6,
          "rectangular two-axis uplift keeps the final feather");
    std::fill(ramp.begin(),ramp.end(),.4f);
    relief::outcrop(o);
    check(result==ramp && error.isEmpty(),"flat beds remain unchanged");
}
