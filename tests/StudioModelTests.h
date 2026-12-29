#pragma once
#include "core/TerrainStudio.h"
#include <stdexcept>

inline void studioModelChecks() {
    using namespace wb::terrain;
    auto require=[](bool ok,const char *why){if(!ok)throw std::runtime_error(why);};
    constexpr int w=33,h=16,mid=(h/2)*w+w/2;
    Grid a(w*h),b(w*h),c(w*h),d(w*h),mask(w*h),out(w*h);
    QString error;
    std::atomic_bool stop{false};
    QJsonObject p;
    bool many=false;
    Op op{w,h,stop,p,[&](const char *name)->const Grid * {
        if(!many)return nullptr;
        if(!qstrcmp(name,"b")||!qstrcmp(name,"green")||!qstrcmp(name,"color")||!qstrcmp(name,"reference"))return &b;
        if(!qstrcmp(name,"c")||!qstrcmp(name,"blue"))return &c;
        if(!qstrcmp(name,"d"))return &d;
        return nullptr;
    },&a,nullptr,out,1<<20,error,0,64,10,1,2,64,0};
    auto run=[&](QString type,QJsonObject params={}) {
        p=params;
        std::fill(out.begin(),out.end(),-100.f);
        require(studio(type,op)&&error.isEmpty(),"studio invocation");
        for(double x:out)require(std::isfinite(x)&&x!=-100,"studio finite result");
    };
    auto nearlyEqual=[](double x,double y){return std::abs(x-y)<.00001;};
    auto fill=[](Grid &g,double x){std::fill(g.begin(),g.end(),float(x));};
    auto flat=[&](double expected){return std::all_of(out.begin(),out.end(),[&](double x){return nearlyEqual(expected,x);});};
    for(int i=0;i<w*h;++i)a[i]=(i%w)/32.f;
    QJsonArray catalog;
    addStudioOps(catalog);
    require(catalog.size()==15,"studio catalog count");
    for(auto node:catalog) {
        const auto spec=node.toObject();
        auto params=spec["parameters"].toObject();
        for(auto key:params.keys())require(spec["labels"].toObject().contains(key),"localized studio parameter");
        const auto fields=spec["choices"].toObject()["field"].toArray();
        const auto types=spec["outputTypes"].toArray();
        require(types.size()==std::max<qsizetype>(fields.size(),1),"all studio fields typed");
        for(int i=0;i<types.size();++i) {
            params["field"]=i;
            require(isRgb(spec["type"].toString(),params)==(types[i]=="color"),"studio preview type");
            run(spec["type"].toString(),params);
        }
    }
    run("split_height",{{"field",1}});
    require(out[7]==0&&out[8]==1&&out[16]==1&&out[17]==0,"inclusive band edges");
    run("split_height",{{"field",1},{"clipping",1}});
    require(out[0]==.25f&&out[12]==.375f&&out[32]==.5f,"band clamp");
    run("split_height",{{"field",1},{"clipping",0}});
    require(out[0]==0&&out[12]==.375f&&out[32]==0,"band clipping");
    run("normal_map",{{"field",1}});
    require(flat(.5-1/std::sqrt(5.)),"normal honors rise and one-sided edges");
    op.yaw=90;
    run("normal_map",{{"field",2},{"worldSpace",1}});
    require(flat(.5+1/std::sqrt(5.)),"rotated normal");
    op.yaw=0;
    fill(a,.125);
    run("normal_map");
    require(rgb(out[mid])==qRgb(128,128,255),"flat RGB normal");
    run("bake_light",{{"elevation",30},{"ambient",0}});
    require(flat(.5),"horizontal diffuse illumination");
    a[mid+3]=.75;
    run("bake_light",{{"field",2},{"direction",0},{"elevation",30}});
    require(out[mid]==1&&out[mid+5]==0,"ridge casts directional terrain shadow");
    run("bake_light",{{"field",2},{"direction",0},{"distance",1}});
    require(out[mid]==0,"bounded shadow reach");
    many=true;
    fill(a,packed(128,128,255));fill(b,packed(204,128,230));
    run("normal_combine",{{"strength",1}});
    require(std::abs(qRed(rgb(out[mid]))-204)<=1&&std::abs(qBlue(rgb(out[mid]))-230)<=1,"flat base preserves detail normal");
    for(int k=0;k<w*h;++k) {
        a[k]=float(k%w)/32.f;
        b[k]=.25f+.5f*a[k];
    }
    run("mimic",{{"roughness",0},{"elevations",1}});
    require(out==b,"reference quantiles preserve sample order");
    for(int k=0;k<w*h;++k)b[k]+=(k&1)?.15f:-.15f;
    run("mimic",{{"roughness",1},{"elevations",0}});
    auto first=out;
    require(first!=a,"mimic transfers detail independently of elevation");
    run("mimic",{{"roughness",1},{"elevations",0}});
    require(first==out,"mimic deterministic");
    op.mask=&mask;
    run("mimic");
    require(out==a,"mimic respects black mask");
    op.mask=nullptr;
    op.available=16;
    require(studio("mimic",op)&&!error.isEmpty(),"mimic rejects unavailable scratch");
    op.available=1<<20;error.clear();
    fill(a,.4);fill(b,.9);fill(c,.2);fill(d,.8);
    for(int favor=0;favor<5;++favor) {
        double total=0;
        for(int field=0;field<4;++field) {
            run("weightmap",{{"field",field},{"favor",favor},{"priority",1}});
            total+=out[mid];
            if(favor==1&&field==1)require(flat(.6),"upper priority uses remaining budget");
            if(favor==4&&field==3)require(flat(.1),"highest raw claim goes first");
        }
        require(nearlyEqual(total,1.),"normalized material weights");
    }
    run("weightmap",{{"field",4}});
    a=out;
    run("select_id",{{"firstId",1}});
    require(flat(1),"normalized weightmap ID selection");
    run("id_convert",{{"field",2}});
    require(flat(1),"material integer identifier");
    run("select_compare",{{"comparison",0},{"feather",0}});
    require(flat(1),"compare fields");
    op.mask=&mask;
    run("select_compare",{{"comparison",0},{"feather",0}});
    require(flat(0),"comparison mask modulates second value");
    op.mask=nullptr;
    fill(a,packed(17,161,230));
    run("split_color",{{"field",1}});b=out;
    run("split_color",{{"field",2}});c=out;
    run("split_color");a=out;
    run("pack_color");
    require(rgb(out[mid])==qRgb(17,161,230),"RGB split and pack");
    fill(a,packed(255,0,0));fill(b,packed(0,0,255));
    run("layers",{{"strength",.5}});
    require(rgb(out[mid])==qRgb(128,0,128),"layer opacity interpolates channels");
    run("layers",{{"method",5},{"strength",1}});
    require(rgb(out[mid])==qRgb(255,0,255),"screen preserves complementary light");
    for(int method:{6,7}) {
        run("layers",{{"method",method},{"strength",1}});
        require(rgb(out[mid])==qRgb(255,0,0),"overlay and soft light preserve black and white endpoints");
    }
    fill(mask,.25);op.mask=&mask;
    run("layers",{{"method",5},{"strength",.5}});
    require(rgb(out[mid])==qRgb(255,0,32),"layer opacity and mask multiply before compositing");
    op.mask=nullptr;
    run("adjust_color",{{"hue",120}});
    require(rgb(out[mid])==qRgb(0,255,0),"HSV hue rotation");
    run("tint",{{"colorA",255},{"method",2},{"strength",1}});
    require(rgb(out[mid])==qRgb(0,0,255),"tint replaces hue");
    fill(a,.5);
    run("gamma",{{"rgb",0},{"method",0}});
    require(flat(.21404114),"sRGB to linear");
    a=out;
    run("gamma",{{"rgb",0},{"method",1}});
    require(flat(.5),"linear to sRGB");
    // Surface processes are independent of palette, elevation offsets and illumination.
    {
        const auto ports=op.get;
        const Grid *direct=nullptr,*rain=nullptr,*dye=nullptr,*ramp=nullptr;
        op.get=[&](const char *port)->const Grid * {
            if(!qstrcmp(port,"wetness"))return direct;
            if(!qstrcmp(port,"rain"))return rain;
            if(!qstrcmp(port,"erosionColor"))return dye;
            if(!qstrcmp(port,"gradientColor"))return ramp;
            return nullptr;
        };
        auto quick=[&](int port,QJsonObject params={}) {
            p=params;
            p["field"]=port;
            require(colorFields("quick_texture",op,bitmapCacheGeneration())&&error.isEmpty(),"surface texture evaluation");
            return out;
        };
        for(int k=0;k<w*h;++k)a[k]=.8f-float(k%w)/64.f;
        auto wet=quick(5);
        require(wet[mid]>wet[mid-w/2] && wet[mid+2]>wet[mid],"wetness gathers downhill");
        p={{"wetModel",1}};
        require(colorFields("moisture",op,bitmapCacheGeneration()) && out[0]>wet[0] && out[mid]>wet[mid],
                "endpoint spacing and boundary slopes differ between drainage modes");
        const double baseWet=out[mid];
        // A uniform slope loses some runoff along its lateral boundary,
        // receives part of it back farther downhill and stays symmetric.
        require(out[w/2]<baseWet && out[w/2]>out[0] &&
                std::abs(out[w/2]-out[(h-1)*w+w/2])<1.e-6,
                "lateral runoff on a long rectangular slope");
        const auto drainage=out;
        for(int z=0;z<h;++z)std::reverse(a.begin()+z*w,a.begin()+(z+1)*w);
        colorFields("moisture",op,bitmapCacheGeneration());
        for(int k=0;k<w*h;++k)
            require(std::abs(out[k]-drainage[k/w*w+w-1-k%w])<1.e-5,"rain follows mirrored slopes");
        for(int z=0;z<h;++z)std::reverse(a.begin()+z*w,a.begin()+(z+1)*w);
        p["metersPerBlock"]=20;
        colorFields("moisture",op,bitmapCacheGeneration());
        require(out[mid]<baseWet,"physical catchment area changes with sample scale");
        fill(c,0);rain=&c;
        colorFields("moisture",op,bitmapCacheGeneration());
        require(flat(0),"zero precipitation excludes independent flow");
        require(quick(5)[mid]>0,"embedded rainfall retains a dry soil floor");
        rain=nullptr;
        require(quick(5,{{"moisture",.05}})[mid]<wet[mid],"lower moisture dries the soil");
        fill(c,.5);rain=&c;
        require(quick(5)[mid]<wet[mid],"rainfall changes local drainage");
        rain=nullptr;
        require(quick(8)[mid]==.5f,"constant slope has neutral bend");
        a[mid]+=.05f;
        require(quick(8)[mid]>.5f,"convex crest is positive");
        a[mid]-=.1f;
        require(quick(8)[mid]<.5f,"valley is negative");
        fill(a,.125);
        auto low=quick(0);
        fill(a,.75);
        require(quick(0)==low,"constant heights shade without an absolute altitude band");
        quick(6);
        require(flat(0),"absent process mask bypasses stain");
        op.mask=&mask;
        for(double value:{0.,.5,1.}) {
            fill(mask,value);quick(6);
            require(flat(1),"connected constant receives a single inclusive rank");
        }
        for(double bottom:{0.,.2}) {
            for(int k=0;k<w*h;++k)mask[k]=float(k<w?bottom:.8);
            quick(6);
            require(out[0]==0 && out[w]==1,"small tied floor and majority plateau have distinct ranks");
        }
        for(int k=0;k<w*h;++k)mask[k]=.2f+.3f*(k%3);
        quick(6);
        require(out[0]==0 && std::abs(out[1]-.5)<.01 && out[2]==1,"three plateaus span the rank interval");
        fill(mask,0);mask[mid]=.7f;
        quick(6);require(out[mid]==1 && out[mid-1]==0,"isolated fragments preserve zero background");
        for(int k=0;k<w*h;++k)mask[k]=float(k%w)/32.f;
        quick(6);
        require(out[mid]==out[mid+w] && out[mid]<out[mid+1] && out[w-1]==1,"tied scores share the same cumulative rank");
        quick(4);require(out==mask,"raw process signal survives equalization");
        direct=&c;fill(c,.2);quick(5);
        require(flat(.2),"linked moisture is not equalized");
        require(quick(7,{{"slopeInfluence",0}})==c,"independent gradient input");
        fill(b,packed(68,91,165));ramp=&b;
        fill(d,packed(0,0,0));dye=&d;
        quick(0);
        require(rgb(out[mid])==qRgb(68,91,165),"black erosion tint and neutral relief preserve a linked gradient");
        fill(d,packed(255,0,0));
        quick(0);
        const auto red=rgb(out[mid]);
        require(qRed(red)>68 && qGreen(red)==91 && qBlue(red)==165,"stain acts on independent RGB channels");
        p={{"field",0}};op.mask=nullptr;op.get=ports;
        auto finish=[&](QString opName,QJsonObject parameters) {
            p=parameters;
            require(colorFields(opName,op,bitmapCacheGeneration()) && error.isEmpty(),"finishing operation");
        };
        fill(a,.25);
        finish("palette",{{"contrast",1},{"colorA",0},{"colorB",0xffffff},{"component",5},{"alphaA",0},{"alphaB",1}});
        require(flat(.005),"alpha follows the local contrast of the ramp");
        finish("palette",{{"contrast",-1},{"colorA",0},{"colorB",0xffffff},{"component",5},{"alphaA",0},{"alphaB",1}});
        require(flat(.495),"negative contrast opens both ends");
        fill(a,.5);
        finish("palette",{{"colorA",0},{"colorB",0xffffff},{"component",1}});
        require(rgb(out[mid])==qRgb(128,128,128),"encoded RGB midpoint");
        finish("palette",{{"colorA",0},{"colorB",0xffffff},{"component",1},{"linearLight",1}});
        require(rgb(out[mid])==qRgb(188,188,188),"linear-light RGB midpoint");
        fill(a,.5);
        finish("equalize",{{"equalizationMode",3}});
        require(flat(0),"adaptive equalization maps a constant to zero");
        finish("equalize",{{"equalizationMode",2}});
        require(flat(1),"normalized fixed equalization maps a constant to one");
        fill(a,.2);a[mid]=.8;
        finish("equalize",{{"equalizationMode",1}});
        require(out[mid]==1 && out[0]==0,"two-level normalization");
        fill(a,0);a[mid]=1;
        finish("blur",{{"blurMode",3},{"radius",.5},{"units",2}});
        require(out[mid]>.4 && out[mid]<1 && out[mid-1]>0 && nearlyEqual(out[mid-1],out[mid+1]),
                "fractional pyramid radius preserves a symmetric fine-scale core");
        op.mask=&mask;fill(mask,1);mask[mid]=0;
        finish("blur",{{"blurMode",3},{"radius",8},{"units",2}});
        require(out==a,"masked samples cannot bleed into the pyramid");
        op.mask=nullptr;
        const auto savedBudget=op.available;
        op.available=1;
        p={{"field",0}};
        require(colorFields("quick_texture",op,bitmapCacheGeneration()) && !error.isEmpty(),"drainage respects graph memory limit");
        op.available=savedBudget;error.clear();
    }
    p={{"field",8}};
    require(studio("weightmap",op)&&!error.isEmpty(),"out of range field rejected");
    p={};error.clear();stop=true;
    fill(out,.37);
    require(studio("mimic",op)&&flat(.37),"cancelled operation leaves destination untouched");
    require(!studio("unknown",op),"unknown studio type remains available for dispatch");
}
