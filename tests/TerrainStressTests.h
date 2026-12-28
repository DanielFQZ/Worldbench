#pragma once
#include <chrono>
#include <future>
#include <QElapsedTimer>
#include <QJsonDocument>
#include "core/GpuPerlin.h"
#include "core/Drainage.h"
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#endif
namespace {
void terrainStressChecks() {
    using namespace wb;
    std::atomic_bool stop{false};
    auto memory=[]()->double{
#ifdef _WIN32
        PROCESS_MEMORY_COUNTERS_EX c{};
        if(GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&c),sizeof(c)))
            return c.PrivateUsage/1048576.;
#endif
        return 0;
    };
    QElapsedTimer t;
    t.start();
    QString error;
    for(int style:{7,8,9,10}) {
        TerrainInstance i;
        i.id="perf";i.name="Test";i.low=-36;i.high=108;
        auto g=terrainRecipe(i,style);
        t.restart();
        const bool built=bakeTerrain(i,g,error,stop,2048);
        if(!built)std::cerr<<error.toStdString()<<std::endl;
        check(built,"build 2K preset");
        auto a=t.restart();
        auto before=i.image;
        int hits=0;
        check(bakeTerrain(i,g,error,stop,2048,[&](int,QString s){hits+=s.startsWith("复用");}),"repeat 2K preset");
        auto b=t.restart();
        check(*i.image==*before && hits>0,"repeat builds reuse raster data");
        std::cout<<"preset "<<style<<" 2048 ms "<<a<<" repeat "<<b<<" private MiB "<<memory()<<std::endl;
    }
    auto recipe=[](int seed) {
        PcgGraph g;
        g.id="perf";
        g.nodes={{"noise","perlin",{{"seed",seed}}},{"cells","voronoi",{{"seed",seed},{"octaves",2}}},
            {"move","displace",{{"vectorMode",2},{"distance",36}}},{"hex","crystallize",{{"gap",.06}}},
            {"out","output_height",{}}};
        g.connections={{"noise","value","move","value"},{"cells","value","move","dx"},
            {"move","value","hex","value"},{"hex","value","out","value"}};
        return g.toJson();
    };
    TerrainInstance i;
    i.id="perf";i.name="Perf";
    t.restart();
    check(bakeTerrain(i,recipe(1),error,stop,4096),"4K terrain build");
    std::cout<<"4096 build ms "<<t.restart()<<" private MiB "<<memory()<<std::endl;
    std::vector<double> times;
    double warm=0;
    for(int j=0;j<192;++j) {
        auto g=recipe(501+j);
        t.restart();
        auto view=previewHeight(i,g,{},-1,stop,320);
        check(bool(view),"preview edit produces a field");
        times.push_back(t.nsecsElapsed()/1.e6);
        if(j==143)warm=memory();
    }
    std::sort(times.begin(),times.end());
    std::cout<<"192 previews 320 P50 "<<times[96]<<" P95 "<<times[182]<<" max "<<times.back()
        <<" private MiB "<<warm<<" -> "<<memory()<<std::endl;
    if(warm)check(memory()<warm+96,"bounded memory after repeated edits");
    // Allow slow CPU-only builders. Catch repeated interactive stalls and
    // avoid treating a one-off scheduler spike as a preview regression.
    check(times[182]<150,"95 percent of 320px preview edits finish within 150ms");
    auto before=i.image;
    int worst=0;
    double plateau=0;
    for(int j=0;j<80;++j) {
        stop=false;
        std::promise<void> started;
        auto future=std::async(std::launch::async,[&]{
            bool sent=false;
            return bakeTerrain(i,recipe(j+70),error,stop,2048,[&](int percent,QString){
                if(!sent && percent>=3){sent=true;started.set_value();}
            });
        });
        check(started.get_future().wait_for(std::chrono::seconds(10))==std::future_status::ready,"worker launches");
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        t.restart();stop=true;
        check(!future.get() && i.image==before,"cancel leaves 4K pixels untouched");
        worst=std::max(worst,int(t.elapsed()));
        if((j+1)%20==0) {
            std::cout<<j+1<<" interrupts max ms "<<worst<<" private MiB "<<memory()
                <<" field cache MiB "<<terrainCacheBytes()/1048576.<<std::endl;
            if(j==39)plateau=memory()-terrainCacheBytes()/1048576.;
        }
    }
    check(terrainCacheBytes()<=(256ull<<20),"raster cache capacity");
    clearTerrainCache();
    std::cout<<"cache cleared private MiB "<<memory()<<std::endl;
    check(!terrainCacheBytes()&&(!plateau||memory()<plateau+96),"bounded private memory after cancellation");
    check(worst<1500,"short cancellation latency");
}
}
