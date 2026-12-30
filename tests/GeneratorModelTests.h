#pragma once
#include "core/TerrainGenerators.h"
#include <stdexcept>

inline void generatorModelChecks() {
    using namespace wb::terrain;
    const auto require=[](bool ok,const char *message) {
        if(!ok)throw std::runtime_error(message);
    };
    const auto close=[](double x,double y){return std::abs(x-y)<1.e-5;};
    std::atomic_bool stop{false};
    QString error;
    auto bake=[&](QString type,QJsonObject p,int w,int h,double dx,double dz,const Grid *src=nullptr) {
        Grid result(size_t(w)*h);
        Op op{w,h,stop,p,{},src,nullptr,result,1ull<<24,error,0,64,10,dx,dz,64};
        if(!generateWorld(type,op) && !landforms(type,op))throw std::runtime_error("unknown generator");
        if(!error.isEmpty())throw std::runtime_error(error.toStdString());
        for(float value:result)require(std::isfinite(value),"nonfinite generator sample");
        return result;
    };
    {
        QJsonObject p{{"seed",149},{"octaves",6},{"scale",21},{"noiseStyle",6},
                      {"steepness",.8},{"elevation",.37},{"firstStyle",1},{"firstAmplitude",1},
                      {"detailPower",.28},{"detailGain",.61},{"detailOffset",.55}};
        auto solve=[&](QJsonObject params) {return bake("perlin",params,65,33,1,1);};
        const auto edited=solve(p);
        {
            auto leading=p;
            leading["firstStyleCount"]=1;
            require(solve(leading)==edited,"old projects retain a single overridden octave");
            leading["firstStyleCount"]=2;
            const auto two=solve(leading);
            require(two!=edited && solve(leading)==two,"a second styled octave changes detail deterministically");
            leading["firstStyleCount"]=10;
            auto all=p;
            all["firstStyle"]=0;
            all["noiseStyle"]=0;
            require(solve(leading)==solve(all),"style count cannot add octaves");
            leading["firstStyle"]=0;
            auto inherited=p;
            inherited["firstStyle"]=0;
            require(solve(leading)==solve(inherited),"global style ignores the count");
            for(double invalid:{0.,1.5,11.}) {
                leading["firstStyleCount"]=invalid;
                QString reason;
                require(!validateParams("perlin",leading,reason) && !reason.isEmpty(),"invalid leading style count");
            }
        }
        p["firstStyle"]=0;
        const auto flattened=solve(p);
        require(flattened!=edited,"overriding the first band's style changes the macro relief");
        p["firstStyle"]=7;
        require(solve(p)==flattened,"first band inherits the same shape as the global style");
        p["firstAmplitude"]=0;
        require(solve(p)!=flattened,"first-band amplitude is independent of the octave ratio");
        p["firstAmplitude"]=1;
        p["steepness"]=0;
        for(float v:solve(p))require(close(v,.37),"zero steepness returns the elevation pivot");
        p["steepness"]=1;
        auto binary=solve(p);
        require(*std::min_element(binary.begin(),binary.end())==0 &&
                *std::max_element(binary.begin(),binary.end())==1,"hard contrast preserves both height ranges");
        for(float v:binary)require(v==0 || v==1,"full steepness selects a binary height");
        p["elevation"]=0;
        for(float v:solve(p))require(!v,"zero elevation flattens the field");
        p["steepness"]=.5;p["elevation"]=.5;p["firstStyle"]=0;
        p["detailPower"]=0;
        const auto ungated=solve(p);
        p["detailGain"]=0;
        require(solve(p)==ungated,"gain cannot change the normalization of an ungated field");
        p["detailPower"]=.7;
        require(solve(p)!=ungated,"low signal regions attenuate detail");
        p["leadIn"]=6;
        require(solve(p)==ungated,"lead-in can exempt the entire stack");
        std::vector<Grid> styles;
        for(int style=0;style<9;++style) {
            p["noiseStyle"]=style;
            auto samples=solve(p);
            for(const auto &other:styles)require(other!=samples,"style has its own shape");
            styles.push_back(std::move(samples));
        }
        for(int i=0;i<65*33;++i) {
            require(close(styles[1][i]+styles[2][i],1),"ridge and billow use complementary profiles");
            require(close(styles[3][i]+styles[4][i],1),"smooth ridge and billow remain complementary");
        }
    }
    {
        // Isolate the second octave with equal weights. A negative first
        // band should reverse local relief without silencing it or adding energy.
        QJsonObject p{{"seed",53},{"scale",17},{"octaves",1},{"lacunarity",2.},
                      {"persistence",1.},{"detailGain",.5},{"detailOffset",.5}};
        const auto base=bake("perlin",p,65,33,1,1);
        p["octaves"]=2;
        const auto free=bake("perlin",p,65,33,1,1);
        p["detailPower"]=1.;
        const auto gated=bake("perlin",p,65,33,1,1);
        int valleys=0,hills=0;
        for(size_t i=0;i<base.size();++i) {
            const double mid=(base[i]+.5)*.5;
            const double raw=free[i]-mid,detail=gated[i]-mid;
            if(std::abs(base[i]-.5)<.04 || std::abs(raw)<.01)continue;
            require(std::abs(detail)<=std::abs(raw)+1.e-6,"detail exceeds octave envelope");
            if(base[i]<.5) {
                require(detail*raw<0,"lost the inverted detail in a valley");
                ++valleys;
            } else {
                require(detail*raw>0,"lost the upright detail on a hill");
                ++hills;
            }
        }
        require(valleys>40 && hills>40,"noise fixture must exercise both sides of the pivot");
    }
    {
        // A feature covers 2^3.5 samples. Check the half layer before contrast shaping.
        QJsonObject p{{"seed",83},{"scale",8*std::sqrt(2.)},{"lacunarity",2.},
                      {"persistence",.5},{"octaves",0}};
        auto partial=bake("perlin",p,65,33,1,1);
        p["octaves"]=3;
        auto coarse=bake("perlin",p,65,33,1,1);
        p["octaves"]=4;
        auto fine=bake("perlin",p,65,33,1,1);
        require(partial!=coarse && partial!=fine,"fractional detail is not rounded to an integer");
        for(size_t i=0;i<partial.size();++i) {
            const double r=.5*2.05/2.,sum=1+r+r*r;
            const double coarseSum=(coarse[i]-.5)*sum,fineSum=(fine[i]-.5)*(sum+r*r*r);
            require(close((partial[i]-.5)*sum,.5*(coarseSum+fineSum)),"partial last layer contributes half its signal");
        }
        p["octaves"]=0;
        p["noiseStyle"]=6;p["firstStyle"]=1;p["detailPower"]=.25;
        Grid neighbor(65*33);
        Op right{65,33,stop,p,{},nullptr,nullptr,neighbor,1ull<<24,error,0,64,10,1,1,64,0,64,0};
        require(generateWorld("perlin",right),"neighboring window builds");
        const auto left=bake("perlin",p,65,33,1,1);
        for(int z=0;z<33;++z)require(left[z*65+64]==neighbor[z*65],"matching sample offsets give a seamless boundary");
        // Raster positions grow south. A northward shift of the noise
        // origin must match the same shift of the window to the south.
        p["anchorX"]=143.625;
        p["anchorZ"]=-207.125;
        const auto anchored=bake("perlin",p,65,33,1,1);
        require(anchored!=left,"moving the generator origin had no effect");
        p["anchorX"]=0.;
        p["anchorZ"]=0.;
        right.sampleX=-143.625;
        right.sampleZ=207.125;
        require(generateWorld("perlin",right) && neighbor==anchored,"world and generator offsets disagree");
        right.sampleX=55.;
        right.sampleZ=91.;
        p["anchorX"]=55.;
        p["anchorZ"]=91.;
        require(generateWorld("perlin",right) && neighbor==left,"translating both frames must preserve the field");
        const auto single=bake("perlin",p,1,1,1,1);
        require(single.size()==1,"automatic layers accept a singleton grid");
    }
    // A fixed octave stack is continuous at all shared endpoints.
    // Cover both a non-dyadic wavelength ratio and a custom first band.
    {
        QJsonObject p{{"seed",131},{"scale",27},{"octaves",5},{"lacunarity",1.83},
                      {"firstStyle",1},{"noiseStyle",6},{"steepness",.84},{"elevation",.29},
                      {"detailPower",.12},{"detailGain",.68},{"detailOffset",.53}};
        const auto base=bake("perlin",p,33,17,2,2);
        for(int ratio:{2,4}) {
            const int width=32*ratio+1;
            const auto refined=bake("perlin",p,width,16*ratio+1,2./ratio,2./ratio);
            for(int z=0;z<17;++z)for(int x=0;x<33;++x)
                require(close(base[z*33+x],refined[(z*width+x)*ratio]),
                        "advanced fixed layers moved at a common world sample");
        }
    }
    for(auto name:{"perlin","ridge","fractal","voronoi"}) {
        QJsonObject p{{"scale",32},{"octaves",2},{"warp",3},{"seed",59},{"field",2}};
        const auto coarse=bake(name,p,33,17,2,2);
        const auto fine=bake(name,p,65,33,1,1);
        for(int z=0;z<17;++z)for(int x=0;x<33;++x)
            require(close(coarse[z*33+x],fine[z*2*65+x*2]),"resolved octaves stay fixed between resolutions");
        p["seed"]=60;
        require(bake(name,p,33,17,2,2)!=coarse,"different seed changes noise");
    }
    {
        QJsonObject p{{"scale",4},{"octaves",1},{"jitter",0}};
        auto distance=[&](int field) {
            p["field"]=field;
            return bake("voronoi",p,9,9,1,1)[2*9+2];
        };
        require(distance(0)==0 && distance(1)==1 && distance(4)==1 && distance(5)==1,
                "F1 through F4 at regular feature center");
        p["field"]=3;
        auto ids=bake("voronoi",p,9,9,1,1);
        p["octaves"]=5;
        require(ids==bake("voronoi",p,9,9,1,1),"categorical IDs are never blended across octaves");
    }
    {
        QJsonObject p{{"cellSize",4},{"grid",1},{"variation",0},{"cut",0}};
        Grid source(81);
        source[3*9+3]=1;
        auto sample=[&](int statistic) {
            p["statistic"]=statistic;
            return bake("crystallize",p,9,9,1,1,&source)[4*9+4];
        };
        require(sample(0)==0 && close(sample(1),1./9) && sample(2)==0 && sample(3)==1 && sample(4)==0,
                "cell statistics include off-center isolated peaks");
        p["percentile"]=1.;
        require(sample(5)==1,"upper percentile preserves peak");
        Grid large(257*257);
        for(int i=0;i<int(large.size());++i)large[i]=float(i-40000);
        p["cellSize"]=1024;
        p["percentile"]=.5;
        auto median=bake("crystallize",p,257,257,1,1,&large);
        require(median.front()==-6976 && median.back()==-6976,"large cell preserves signed order statistics");
    }
    {
        const QJsonArray corners{QJsonArray{.1,.1},QJsonArray{.9,.9}};
        const QJsonArray hole{QJsonArray{.4,.4},QJsonArray{.6,.6}};
        const QJsonArray objects{QJsonObject{{"kind",4},{"points",corners},{"height",.75}},
                                 QJsonObject{{"kind",3},{"points",hole},{"operation",1}}};
        QJsonObject p{{"shapes",objects}};
        Grid slope(33*33);
        for(int k=0;k<int(slope.size());++k)slope[k]=float(k%33)/32;
        auto shape=[&](int field) {
            p["field"]=field;
            return bake("shapes",p,33,33,1,1,&slope);
        };
        auto height=shape(0),alpha=shape(1),distance=shape(3);
        require(close(height[16*33+16],.5) && close(height[16*33+8],.75) && height.back()==1,
                "shape and subtracted hole reveal the complete sloped background");
        require(distance[16*33+16]<0 && distance[16*33+8]>0 && distance.back()<0,
                "signed distance preserves holes and exterior");
        p["invert"]=1;
        require(alpha==shape(1) && height!=shape(0),"inversion preserves layout coverage");
    }
    {
        QJsonObject p{{"radius",.25},{"profile",3}};
        auto disk=bake("radial",p,65,33,1,1);
        require(close(disk[16*65+40],.5) && close(disk[24*65+32],.5),
                "radial distance follows physical axes");
        p={{"radiusX",.25},{"radiusZ",.125},{"direction",90},{"ring",.5}};
        auto ring=bake("ring",p,65,33,1,1);
        require(close(ring[24*65+32],1) && close(ring[16*65+36],1),
                "rotated ellipse keeps physical radii");
        p={{"points",QJsonArray{QJsonArray{0,0},QJsonArray{1,1}}}};
        auto ramp=bake("linear_gradient",p,65,33,1,1);
        require(close(ramp[64],.8) && close(ramp.back(),1),"physical projection of a diagonal ramp");
        p["points"]=QJsonArray{QJsonArray{.25,.25},QJsonArray{.75,.25},QJsonArray{.75,.75},QJsonArray{.25,.75}};
        p["closed"]=1;
        p["radius"]=.08;
        auto band=bake("spline",p,33,33,1,1);
        for(int x:{8,24})for(int z:{8,24})
            require(close(band[z*33+x],1),"closed curve interpolates every knot");
        require(band[16*33+16]==0 && band[16*33+6]>.8f,"closed path keeps a continuous left edge");
    }
}
