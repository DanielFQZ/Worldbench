#pragma once
#include "core/TerrainRelief.h"
#include "core/TerrainColor.h"

inline void reliefChecks() {
    using namespace wb::terrain;
    constexpr int w=43,h=39;
    const auto check=[](bool success,const char *why){ if(!success)throw std::runtime_error(why); };
    Grid source(w*h,.8f),result(source.size()),mask(source.size(),1.f);
    std::atomic_bool stopped{false};
    QJsonObject params{{"shoreMode",1},{"strength",1.},{"depositRate",1.},{"shoreHeight",.5},
                       {"beachWidth",.15},{"landWidth",.25},{"fillRadius",2.}};
    QString error;
    Op o{w,h,stopped,params,[](const char *)->const Grid *{return nullptr;},&source,&mask,result,
         1u<<22,error,0,100,40,.5,1.,100};
    constexpr int mid=(h/2)*w+w/2;
    for(int z=9;z<h-9;++z)for(int x=9;x<w-9;++x)source[z*w+x]=.32f;
    source[mid]=.18f;
    source[mid+4]=.399f;
    source[mid-3]=.4001f;
    mask[mid-3]=0;
    params["depositRate"]=0;
    relief::shore(o);
    const auto without=result;
    params["depositRate"]=1;
    relief::shore(o);
    check(result[mid]>without[mid] && result[mid+4]>.4 && result[mid-3]==source[mid-3] &&
          result.front()==source.front(),"closed shore fills a depression and honors protected columns");
    for(size_t i=0;i<result.size();++i)check(result[i]>=without[i],"underwater fill only raises the bed");
    params["field"]=1;relief::shore(o);
    check(result[mid]==1 && result.front()==0,"submerged shelf has water coverage");
    params["field"]=3;relief::shore(o);
    check(std::abs(result[mid]-.22)<1e-5 && result.front()==0,"relative water depth precedes basin smoothing");
    params["field"]=2;relief::shore(o);
    check(result[mid]==0 && result[mid+4]>0,"beach weight is distinct from water coverage");
    params={{"period",.05},{"strength",.04},{"layers",3},{"uplift",1}};
    for(int z=0;z<h;++z)for(int x=0;x<w;++x)source[z*w+x]=float(.02*x);
    relief::outcrop(o);
    check(result[mid]>source[mid] && result[mid-3]==source[mid-3],"uplift follows the positive gradient only");
    for(int z=0;z<h;++z)for(int x=0;x<w;++x) {
        int i=z*w+x;
        check(result[i]>=source[i] && result[i]<=source[z*w+w-1],"no local excavation or new summit");
    }
    params={{"wetModel",2},{"moisture",.5},{"metersPerBlock",8}};
    check(colorFields("moisture",o,0) && result.front()>result[w-1],"domain runoff follows slope");
    const auto runoff=result;
    std::reverse(source.begin(),source.end());
    check(colorFields("moisture",o,0),"mirrored runoff");
    for(size_t i=0;i<source.size();++i)
        check(std::abs(runoff[i]-result[result.size()-1-i])<1.e-5,"mirrored edge and interior agree");
    Grid plain(source.size(),.2f),broad;
    check(relief::lowpass(o,plain,broad,50) && plain==broad,"large support preserves constant fields");
    o.available=1;
    relief::outcrop(o);
    check(!error.isEmpty(),"relief scratch space respects the budget");
    for(auto spec:std::initializer_list<std::pair<QString,QJsonObject>>{
            {"coast",{{"shoreHeight",0}}},{"coast",{{"fillRadius",-1}}},{"strata",{{"uplift",1.1}}},
            {"moisture",{{"wetModel",3}}},{"morph",{{"morphKernel",4}}},{"erode",{{"alluvial",3}}}})
        check(!validateParams(spec.first,spec.second,error),"invalid relief options rejected");
}
