#pragma once
#include "TerrainOps.h"

namespace wb::terrain {
inline void addRiverOps(QJsonArray &catalog) {
    const QJsonObject labels{
        {"guide","引导图"},{"profile","断面形状"},{"width","河宽（格）"},{"depth","下切深度（格）"},
        {"stage","充水比例"},{"center","中心等值线"},{"bankWidth","河岸宽度（格）"},
        {"start","起点"},{"middle","中点"},{"end","终点"},{"reverse","反向"},{"field","输出"},
        {"soilDepth","松土厚度（格）"},{"soil","松土分布"},{"bedStrength","基岩抗蚀性"},
        {"particleShare","粒子强度"},{"pathLength","粒子行程（格）"},{"scales","模拟尺度数"},
        {"seed","种子"},{"repose","安息角（度，0 沿用坡差）"},{"creep","缓坡蠕移"},
        {"humidity","湿润度"},{"convergence","汇流集中度"},{"breachWidth","切口宽度（格）"},
        {"sourceFlow","源流量（格²）"},{"sources","点水源"},{"preserve","保留区"},
        {"runout","雪崩扩展"},{"widthMap","河宽曲线"},{"depthMap","下切曲线"},{"stageMap","水位曲线"}
    };
    auto extend=[&](const char *id,QJsonObject defaults,QJsonArray ports={},QJsonArray results={}) {
        for(int i=0;i<catalog.size();++i) {
            auto s=catalog.at(i).toObject();
            if(s["type"].toString()!=id)continue;
            auto p=s["parameters"].toObject(),names=s["labels"].toObject(),choices=s["choices"].toObject();
            auto inputs=s["inputs"].toArray();
            for(auto it=defaults.begin();it!=defaults.end();++it)if(!p.contains(it.key()))p[it.key()]=it.value();
            for(auto q:ports)if(!inputs.contains(q))inputs.append(q);
            if(!results.isEmpty())choices["field"]=results;
            for(auto it=labels.begin();it!=labels.end();++it)
                if(defaults.contains(it.key()) || ports.contains(it.key()))names[it.key()]=it.value();
            s["parameters"]=p;s["inputs"]=inputs;s["choices"]=choices;s["labels"]=names;
            catalog.replace(i,s);
            return;
        }
    };
    extend("erode",{{"soilDepth",0},{"bedStrength",.75},{"scales",3},{"particleShare",.35},
                    {"pathLength",24},{"seed",42}},{"soil"},
           {"冲刷后高度","流量","侵蚀量","沉积量","松土厚度","基岩侵蚀量","冲刷蒙版","沉积蒙版"});
    extend("weather",{{"repose",0},{"creep",.08}},{"soil"});
    extend("moisture",{{"humidity",.25}});
    extend("flow",{{"sourceFlow",16}},{"sources","preserve"});
    extend("drainage",{{"breachWidth",0}});
    extend("waterways",{{"width",6},{"stage",.75},{"convergence",0},{"humidity",.25}});
    extend("snow_world_v1",{{"runout",1}});
    auto add=[&](const char *id,const char *name,const char *description,QJsonArray ports,
                 QJsonObject params,QJsonObject options) {
        QJsonObject names;
        for(auto it=labels.begin();it!=labels.end();++it)
            if(params.contains(it.key()) || ports.contains(it.key()))names[it.key()]=it.value();
        catalog.append(QJsonObject{{"type",id},{"name",name},{"category","侵蚀"},
            {"description",description},{"inputs",ports},{"parameters",params},
            {"choices",options},{"labels",names}});
    };
    add("river_params","河道参数","用起点、中点和终点绘制平滑变化的比例曲线。按引导图或输入灰度取样，未接线时沿纵向变化。可接河流的河宽、下切或水位曲线。",
        {"value","guide"},{{"start",.25},{"middle",.6},{"end",1},{"reverse",0}},
        {{"reverse",QJsonArray{"正向","反向"}}});
    add("river","河流","沿引导图的中心等值线开挖。可接线性渐变，未接引导时生成弯曲河道。河宽与深度按世界格计，曲线控制各处比例。水深按地形高度范围归一化。",
        {"value","guide","widthMap","depthMap","stageMap","hardness","mask"},
        {{"center",.5},{"width",12},{"depth",4},{"stage",.75},{"bankWidth",4},{"profile",0},{"field",0}},
        {{"profile",QJsonArray{"抛物线","梯形","三角形"}},
         {"field",QJsonArray{"河床地形","水面蒙版","河岸权重","水深","水位","开挖量","中心线"}}});
}

// The contour's normal is measured in world units. Sample the thalweg once
// per cross section so that a sloping bank does not tilt the water surface.
inline bool rivers(const QString &op,const Op &o) {
    const bool curve=op=="river_params";
    if(!curve && op!="river")return false;
    if(o.stop.load())return true;
    const auto guide=o.get("guide"),widthMap=o.get("widthMap"),depthMap=o.get("depthMap");
    const auto stageMap=o.get("stageMap"),hard=o.get("hardness");
    if(o.w<=0 || o.h<=0 || o.out.size()!=size_t(o.w)*o.h ||
       !(o.dx>0 && o.dz>0 && o.rise>0)) {o.error="河道需要有效的世界尺度";return true;}
    for(auto g:{guide,widthMap,depthMap,stageMap,hard,o.src,o.mask}) {
        if(g && g->size()!=o.out.size()) {o.error="河道输入尺寸不符";return true;}
    }
    if(curve) {
        const double a=unit(o.num("start",.25)),m=unit(o.num("middle",.6)),b=unit(o.num("end",1));
        const bool reversed=o.num("reverse")!=0;
        o.map([&](int k,int,int,double,double v,double base){
            const double p=unit(readAt(guide,k,o.src?base:v)),t=reversed?1.-p:p;
            return t<=.5?std::lerp(a,m,ease(t*2)):std::lerp(m,b,ease(2*t-1));
        },false);
        return true;
    }
    const int field=int(o.num("field")),profile=int(o.num("profile"));
    const double half=.5*std::max(0.,o.num("width",12)),depth=std::max(0.,o.num("depth",4))/o.rise;
    const double stage=unit(o.num("stage",.75)),bank=std::max(0.,o.num("bankWidth",4));
    const double contour=unit(o.num("center",.5));
    const double sx=std::max(1,o.w-1)*o.dx,sz=std::max(1,o.h-1)*o.dz;
    o.map([&](int k,int x,int z,double u,double v,double base) {
        double gx=1./sx,gz=-.12*turn*std::cos(turn*v)/sz;
        double offset=u-contour-.12*std::sin(turn*v);
        if(guide) {
            const int l=x>0,r=x+1<o.w,t=z>0,b=z+1<o.h;
            gx=((*guide)[k+r]-(*guide)[k-l])/(o.dx*std::max(1,l+r));
            gz=((*guide)[k+b*o.w]-(*guide)[k-t*o.w])/(o.dz*std::max(1,t+b));
            offset=(*guide)[k]-contour;
        }
        const double slope=std::hypot(gx,gz);
        if(slope<=1.e-12)return field==0?base:0.;
        const double d=offset/slope,nx=gx/slope,nz=gz/slope;
        const double delta=std::abs(d),pixel=std::hypot(nx*o.dx,nz*o.dz);
        if(delta>half+bank+pixel)return field==0?base:0.;
        const double cu=unit(u-d*nx/sx),cv=unit(v-d*nz/sz);
        auto sample=[&](const Grid *g){return g?unit(o.sample(g,cu,cv)):1.;};
        const double radius=half*sample(widthMap);
        if(radius<=0)return field==0?base:0.;
        const double axis=std::max(0.,1.-delta/pixel);
        const double p=unit(delta/radius);
        const double cross=profile==1?1.-ease(2.*p-1.):profile==2?1.-p:1.-p*p;
        const double section=std::max(cross,axis*std::min(1.,radius*2./pixel));
        const double amount=unit(readAt(o.mask,k,1))*(1.-unit(readAt(hard,k)));
        const double incision=depth*sample(depthMap);
        const double bottom=o.sample(o.src,cu,cv)-incision;
        const double cut=std::max(0.,base-bottom)*section*amount;
        const double bed=base-cut;
        const double head=bottom+incision*stage*sample(stageMap);
        const double water=cut>0 && head>bottom?std::max(0.,head-bed):0.;
        switch(field) {
        case 1:return ease(water/std::max(1.e-9,incision*.1));
        case 2:return bank>0?(1.-ease(std::abs(delta-radius)/bank))*amount:0.;
        case 3:return water;
        case 4:return water>0?head:0.;
        case 5:return cut;
        case 6:return axis;
        default:return bed;
        }
    },false);
    return true;
}
}
