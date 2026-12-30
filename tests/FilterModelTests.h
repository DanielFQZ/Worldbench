#pragma once
#include "core/TerrainOps.h"
#include "core/TerrainColor.h"
#include <stdexcept>

inline void filterModelChecks() {
    using namespace wb::terrain;
    auto require=[](bool pass,const char *name) {
        if(!pass)throw std::runtime_error(name);
    };
    constexpr int w=33,h=17,mid=(h/2)*w+w/2;
    Grid source(w*h),mask(w*h),other(w*h),out(w*h);
    std::atomic_bool stop{false};
    QString error;
    QJsonObject p;
    const Grid *isolation=nullptr;
    const Grid *guide=nullptr;
    const Grid *extra=nullptr;
    Op o{w,h,stop,p,[&](const char *name)->const Grid*{
        if(!qstrcmp(name,"a")||!qstrcmp(name,"dx")||!qstrcmp(name,"density"))return guide;
        if(!qstrcmp(name,"b"))return extra;
        return nullptr;
    },&source,nullptr,out,1ull<<20,error,0,64,32,1,2,64,0};
    auto run=[&](QString name,QJsonObject params={}) {
        p=params;
        o.mask=isolation;
        std::fill(out.begin(),out.end(),-1.f);
        require(filters(name,o)&&error.isEmpty(),"terrain filter accepted its parameters");
        for(auto y:out)require(std::isfinite(y),"filter values finite");
    };
    auto fill=[&](float value){std::fill(source.begin(),source.end(),value);};
    auto close=[](double a,double b){return std::abs(a-b)<1.e-5;};
    auto flat=[&](double value) {return std::all_of(out.begin(),out.end(),[&](float v){return close(v,value);});};

    for(int z=0;z<h;++z)for(int x=0;x<w;++x)source[z*w+x]=float(z*2)/64;
    run("slope",{{"min",.499},{"max",.501},{"feather",0}});
    require(flat(1),"45 degree slope includes both one-sided edges");
    run("slope",{{"rawGradient",1}});
    require(flat(17./16),"raw gradient uses samples per span independently on Z");
    run("roughness",{{"radius",4}});
    require(flat(0),"inclined plane is smooth");
    run("curvature",{{"radius",4}});
    require(flat(.5),"inclined plane is not curved");
    run("aspect",{{"direction",270},{"elevation",45},{"tolerance",2}});
    require(flat(1),"normal points down the slope");
    o.yaw=90;
    run("aspect",{{"field",2}});
    require(flat(-1),"rotated downhill component");
    o.yaw=0;
    fill(.5f);
    run("aspect",{{"field",1}});
    require(flat(0),"flat cells have no aspect");
    run("worldheight",{{"relative",1},{"min",0},{"max",0},{"feather",0}});
    require(flat(1),"world height relative to sea");
    o.sea=31;
    run("worldheight",{{"relative",1},{"min",0},{"max",0},{"feather",0}});
    require(flat(0),"only relative height follows sea");
    o.sea=32;
    run("altitude",{{"min",.5},{"max",1},{"feather",.125},{"fadeDirection",1}});
    require(flat(1),"outward fade keeps exact threshold");
    for(int z=0;z<h;++z)for(int x=0;x<w;++x)
        source[z*w+x]=float(.5+(sq(x-w/2)+sq(2*(z-h/2)))/1024);
    run("curvature",{{"radius",2}});
    require(out[mid]<.5f,"bowl has negative curvature");
    run("occlusion",{{"radius",8}});
    require(out[mid]<.95f,"bowl sees a raised horizon");
    for(auto &y:source)y=1-y;
    run("curvature",{{"radius",2}});
    require(out[mid]>.5f,"dome has positive curvature");
    for(int z=0;z<h;++z)for(int x=0;x<w;++x)
        source[z*w+x]=float(.5+(sq(x-w/2)-sq(2*(z-h/2)))/1024);
    run("curvature",{{"radius",2},{"field",3}});
    require(out[mid]<.5f,"saddle has negative Gaussian curvature");

    fill(0);source[mid]=1;
    run("blur",{{"radius",3},{"units",2}});
    require(out[mid+w+1]>0 && close(out[mid+1],out[mid+w]),"2D Gaussian reaches diagonals");
    run("blur",{{"radius",4},{"units",1}});
    require(close(out[mid+2],out[mid+w]),"Gaussian radius measured in blocks");
    run("blur",{{"radius",.25},{"units",1}});
    require(out[mid+1]>0 && out[mid+1]<out[mid],"subcell blur integrates the sampled field");
    run("blur",{{"radius",31},{"units",2}});
    require(out[mid+10]>0 && out[mid]<.01f,"wide blur reaches beyond a small stencil");
    std::fill(mask.begin(),mask.end(),1.f);
    mask[mid]=0;
    isolation=&mask;
    for(int mode:{0,1,2}) {
        run("blur",{{"radius",4},{"units",2},{"blurMode",mode},{"direction",32}});
        require(source==out,"excluded impulse never leaks across mask");
    }
    isolation=nullptr;
    run("morph",{{"radius",1},{"units",2},{"operation",1}});
    require(flat(0),"opening discards one cell spur");
    fill(1);source[mid]=0;
    run("morph",{{"radius",1},{"units",2},{"operation",2}});
    require(flat(1),"closing fills one cell void");
    fill(0);source[mid]=1;
    guide=&other;
    std::fill(other.begin(),other.end(),1.f);
    run("displace",{{"vectorMode",2},{"distance",2}});
    require(out[mid-2]==1 && out[mid]==0,"positive source offset moves feature left");
    run("transform",{{"translateX",.25}});
    require(out[mid+8]==1,"translation respects the horizontal extent");
    guide=nullptr;
    for(int z=0;z<h;++z)for(int x=0;x<w;++x)source[z*w+x]=float(x)/32;
    auto original=source;
    run("flip",{{"axis",1}});
    source=out;
    run("flip",{{"axis",1}});
    require(out==original,"two integer flips preserve all codes");
    source=original;
    run("invert");source=out;
    run("invert");
    require(out==original,"double complement is identity");
    source=original;
    run("curve",{{"exponent",2}});source=out;
    run("curve",{{"exponent",2},{"inverse",1}});
    require(out==original,"inverse power recovers samples");
    source=original;
    run("biasgain",{{"bias",.5},{"gain",.5}});
    require(out==source,"neutral bias and gain preserve samples");
    run("levels",{{"inMin",1},{"inMax",0},{"outMin",0},{"outMax",1}});
    require(out.front()==1 && out.back()==0,"reversed level range");
    run("limit_height",{{"min",.4},{"max",.4}});
    require(flat(.4),"equal clip bounds give a constant");
    run("point_curve",{{"interpolation",1},{"points",QJsonArray{QJsonArray{0,0},QJsonArray{.25,.25},QJsonArray{1,1}}}});
    require(out==source,"collinear knots stay linear");
    run("terrace",{{"steps",4},{"softness",0}});
    require(out[1]==0 && out[7]==.25f && out[16]==.5f,"uniform steps keep plateau centers");
    {
        const auto old=out;
        QJsonObject ledge{{"steps",4},{"softness",0},{"lacunarity",2},{"profile",0}};
        run("terrace",ledge);
        require(out==old,"old terrace graphs retain their original step profile");
        ledge["profile"]=1;
        run("terrace",ledge);
        require(close(out[4],.0625)&&close(out[8],.25)&&out[7]>out[6]&&out[1]>0,
                "a ledge has a sloping floor and returns to its band edge");
        ledge["layers"]=2;
        run("terrace",ledge);
        require(close(out[2],.00390625)&&close(out[8],.25),"small ledges follow the larger slope");
        ledge["lacunarity"]=1.5;
        run("terrace",ledge);
        require(!close(out[2],.00390625)&&std::is_sorted(out.begin(),out.begin()+w),
                "frequency spacing changes the relief without inverting the slope");
        ledge["softness"]=.5;
        ledge["layers"]=8;
        ledge["variation"]=.8;
        run("terrace",ledge);
        require(out==source,"neutral ledges do not introduce a phase-dependent elevation offset");
        ledge["softness"]=.25;
        isolation=&mask;
        std::fill(mask.begin(),mask.end(),0);
        run("terrace",ledge);
        require(out==source,"the outer isolation mask also applies to sloping ledges");
        isolation=nullptr;
        fill(.35f);
        o.sampleX=-7;
        run("terrace",ledge);
        const auto left=out;
        o.sampleX+=(w-1)*o.dx;
        run("terrace",ledge);
        require(out!=left,"ledge disturbance follows the sampling origin");
        for(int z=0;z<h;z++)
            require(out[z*w]==left[z*w+w-1],"world-space ledges agree at adjacent sample boundaries");
        o.sampleX=0;
        source=original;
        ledge["lacunarity"]=.25;
        QString reason;
        require(!validateParams("terrace",ledge,reason),"reject unsupported frequency spacing");
        ledge["lacunarity"]=2;
        ledge["profile"]=.5;
        require(!validateParams("terrace",ledge,reason),"reject fractional terrace profiles");
    }
    run("ramp",{{"period",.5},{"offset",.125},{"skew",.5}});
    require(out[0]==out[16] && out[0]==.5f,"negative ramp offset wraps");
    run("chance",{{"density",0}});
    require(flat(0),"zero probability");
    run("addnoise",{{"positive",1},{"noiseMode",1},{"strength",.5}});
    for(size_t i=0;i<out.size();++i)require(out[i]>=source[i],"positive noise cannot lower a sample");
    run("strata",{{"period",.25},{"field",1},{"layers",3}});
    require(close(out[0],out[8])&&!close(out[0],out[4]),"horizontal strata repeat at the specified height");
    fill(.75f);
    run("equalize");
    require(out==source,"equalized plateau keeps its elevation");
    fill(.8f);source[mid]=.45f;
    for(int z=0;z<h;++z)source[z*w]=.4f;
    run("coast",{{"strength",1},{"depositRate",1},{"direction",180},{"width",.2}});
    require(out[mid]==source[mid] && out[1]<source[1] && out[0]>=source[0],"coastal erosion leaves inland lake unchanged");
    fill(.4f);
    run("coast",{{"strength",1},{"depositRate",1},{"direction",180},{"width",.2}});
    require(out==source,"open ocean with no shoreline does not accumulate material");
    fill(0);
    guide=&source;
    extra=&other;
    run("switch",{{"cycle",1},{"t",0},{"feather",.5}});
    const auto start=out[mid];
    run("switch",{{"cycle",1},{"t",1},{"feather",.5}});
    require(out[mid]==start && close(start,.5),"cyclic chooser joins its endpoints");
    o.available=1;
    require(filters("morph",o)&&error.isEmpty(),"zero radius requires no workspace");
    p={{"radius",3},{"units",2}};
    require(filters("morph",o)&&!error.isEmpty(),"morphology respects the scratch budget");
}
