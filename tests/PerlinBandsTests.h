#pragma once
#include "core/TerrainGenerators.h"
#include <stdexcept>

inline void perlinBandsChecks() {
    using namespace wb::terrain;
    const auto require=[](bool ok,const char *message) {
        if(!ok)throw std::runtime_error(message);
    };
    auto solve=[](const QJsonObject &p,int n=17,double dx=1.,double x=0.,double z=0.) {
        Grid output(n*n);
        std::atomic_bool stop{false};
        QString error;
        Op op{n,n,stop,p,{},nullptr,nullptr,output,1ull<<24,error,0,64,10,dx,dx,64,0,x,z};
        generator::perlinField(op);
        return output;
    };
    QJsonObject p{{"seed",127},{"octaves",4},{"scale",13.25},{"noiseStyle",1},
                  {"firstStyle",4},{"firstStyleCount",2},{"firstAmplitude",.2}};
    const auto old=solve(p);
    p["octaveBands"]=QJsonArray{};
    require(solve(p)==old,"empty overrides must preserve existing Perlin controls");
    p["octaveBands"]=QJsonArray{QJsonArray{3,.2},QJsonArray{3,1}};
    p["firstStyle"]=0;
    p["firstAmplitude"]=1;
    require(solve(p)==old,"equivalent band overrides must preserve the leading style");

    // Muting an individual octave does not renormalize other octaves.
    auto second=[&](int style,double gain) {
        p["octaveBands"]=QJsonArray{QJsonArray{2,.3},QJsonArray{style,gain}};
        return solve(p);
    };
    const auto muted=second(9,0),ridge=second(9,1),billow=second(10,1),half=second(10,.5);
    require(muted!=ridge && muted!=billow && ridge!=second(3,1),"distinct rounded octave profiles");
    for(size_t i=0;i<ridge.size();++i) {
        require(std::abs(ridge[i]+billow[i]-2*muted[i])<1.e-6,"rounded profiles are complementary");
        require(std::abs(half[i]-.5*(billow[i]+muted[i]))<1.e-6,"independent band amplitude");
    }

    p["detailPower"]=.82;
    p["leadIn"]=1;
    const auto base=solve(p);
    p["direction"]=90;
    const auto quarter=solve(p);
    for(int z=0;z<17;++z)for(int x=0;x<17;++x)
        require(std::abs(quarter[z*17+x]-base[x*17+16-z])<1.e-6,"noise rotation uses world orientation");
    p["direction"]=31;
    p["anchorX"]=21.5;
    p["anchorZ"]=-43.75;
    const auto left=solve(p),right=solve(p,17,1,16),coarse=solve(p,9,2);
    for(int z=0;z<17;++z)
        require(left[z*17+16]==right[z*17],"rotating a noise field keeps neighboring windows continuous");
    for(int z=0;z<9;++z)for(int x=0;x<9;++x)
        require(left[2*z*17+2*x]==coarse[z*9+x],"a fixed rotated stack is stable at shared samples");

    // Isolate just the fractional eleventh band, with all weights equal.
    QJsonArray fine;
    for(int i=0;i<10;++i)fine.append(QJsonArray{0,0});
    fine.append(QJsonArray{0,1});
    p={{"octaveBands",fine},{"octaves",0},{"scale",1024*std::sqrt(2.)},
       {"persistence",1.},{"lacunarity",2.},{"seed",71}};
    const auto fractional=solve(p);
    const auto isolated=solve({{"scale",std::sqrt(2.)},{"seed",71},{"octaves",1}});
    for(size_t i=0;i<fractional.size();++i)
        require(std::abs(fractional[i]-.5-(isolated[i]-.5)/20.)<1.e-6,"fractional octave uses full-band normalization");
    auto accepted=[&](QJsonValue bands) {
        QString reason;
        QJsonObject q{{"octaveBands",bands}};
        return validateParams("perlin",q,reason);
    };
    require(accepted(QJsonArray{}) && accepted(fine),"valid octave list");
    for(auto pair:{QJsonArray{0},QJsonArray{1.5,1},QJsonArray{11,1},QJsonArray{2,4.01}})
        require(!accepted(QJsonArray{pair,QJsonArray{2,1}}),"invalid octave pair");
    while(fine.size()<17)fine.append(QJsonArray{1,1});
    require(!accepted(fine) && !accepted(0),"invalid octave count or type");
    QString reason;
    QJsonObject limits{{"anchorX",30000000},{"anchorZ",-30000000}};
    require(validateParams("perlin",limits,reason),"anchor bounds match the graph editor");
    for(auto bad:{QJsonObject{{"anchorX",-30000001}},QJsonObject{{"anchorZ","0"}},QJsonObject{{"scale",10000001}}})
        require(!validateParams("perlin",bad,reason),"only numeric world anchors have extended range");
}
