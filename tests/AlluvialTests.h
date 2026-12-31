#pragma once
#include "core/TerrainErosion.h"
#include <stdexcept>

inline void testAlluvial() {
    using namespace wb::terrain;
    const auto require=[](bool ok,const char *message) {
        if(!ok)throw std::runtime_error(message);
    };
    constexpr int w=73,h=53;
    const SnowScale scale{1.3,2.2,135.,0.};
    const natural::GridMetric cells(w,h,scale);
    std::atomic_bool stop=false;
    Grid bed(w*h),out(w*h),rain(w*h,1),mask(w*h,1);
    for(int z=0;z<h;++z)for(int x=0;x<w;++x) {
        const double dx=(x-34.)/16.,dz=(z-22.)/11.;
        bed[x+w*z]=float(.08+.82*std::exp(-dx*dx-dz*dz));
    }
    QJsonObject p{{"alluvial",2},{"strength",.42},{"transport",.15},{"iterations",4},
                  {"featureScale",8},{"depositRate",1},{"soilDepth",.02},{"bedStrength",.2}};
    QString error;
    Op op{w,h,stop,p,[&](const char *port)->const Grid *{
        return QString::fromLatin1(port)=="rain"?&rain:nullptr;
    },&bed,nullptr,out,1ull<<20,error,0,135,0,scale.dx,scale.dz,scale.rise};
    auto run=[&](int field) {
        p["field"]=field;
        require(erodeWorld("erode",op,scale) && error.isEmpty(),"alluvial solve");
        return out;
    };
    auto checkVolume=[&](const Grid &surface) {
        double diff=0;
        for(int k=0;k<w*h;++k)diff+=cells.weight(k)*(surface[k]-bed[k]);
        require(std::abs(diff)/(w*h)<1.e-6,"alluvial volume with full retention");
    };
    const auto result=run(0);
    require(result!=bed && run(0)==result,"alluvial deterministic erosion");
    checkVolume(result);
    const auto flow=run(1),cut=run(2),fill=run(3),soil=run(4),rock=run(5);
    const auto wear=run(6),bars=run(7);
    for(int k=0;k<w*h;++k) {
        const int x=k%w,z=k/w;
        if(!x || x==w-1 || !z || z==h-1)
            require(result[k]==bed[k] && flow[k]==0 && wear[k]==0 && bars[k]==0,"alluvial protected edge");
        require(cut[k]>=rock[k] && rock[k]>=0 && fill[k]>=0 && soil[k]>=0,"alluvial stocks");
        require(std::abs(result[k]-bed[k]+cut[k]-fill[k])<2.e-6,"alluvial gross exchange");
        require(std::abs(soil[k]-.02/scale.rise+cut[k]-rock[k]-fill[k])<2.e-6,"alluvial soil balance");
    }
    for(const auto *signal:{&flow,&wear,&bars}) {
        const auto [lo,hi]=std::minmax_element(signal->begin(),signal->end());
        require(*lo==0 && *hi>0 && *hi<=1,"distinct alluvial visual signals");
    }
    p["maskStrength"]=0;
    require(run(0)==result && run(2)==cut && run(3)==fill,"visual contrast independent of sediment");
    for(int f:{1,6,7})require(run(f)==Grid(w*h,0),"alluvial mask gain");
    p["maskStrength"]=1;
    for(int z=0;z<h;++z)for(int x=w/2;x<w;++x)rain[x+z*w]=0;
    for(int z=0;z<h;++z)mask[w/2+z*w]=0;
    op.mask=&mask;
    const auto separated=run(0);
    checkVolume(separated);
    for(int z=0;z<h;++z)for(int x=w/2;x<w;++x)
        require(separated[x+z*w]==bed[x+z*w],"alluvial barrier prevents sediment transfer");
    op.mask=nullptr;
    std::fill(rain.begin(),rain.end(),0.f);
    require(run(0)==bed && run(1)==Grid(w*h,0),"dry alluvial bed");
    std::fill(rain.begin(),rain.end(),1.f);
    p["transport"]=0;
    require(run(0)==bed,"no alluvial transport");
    p["transport"]=1;
    p["alluvial"]=1;
    p["strength"]=1;
    p["iterations"]=8;
    p["featureScale"]=2;
    // Exercise the long-range solver on a non-square, partially
    // masked catchment, including a protected seam across the steep flank.
    op.mask=&mask;
    const auto storm=run(0),detached=run(2),deposited=run(3),suspended=run(7);
    checkVolume(storm);
    require(storm!=bed && run(0)==storm,"storm deterministic");
    for(int k=0;k<w*h;++k) {
        require(std::abs(storm[k]-bed[k]+detached[k]-deposited[k])<2.e-6,
                "cut and deposit balance in the erosion ledger");
        if(!mask[k])require(storm[k]==bed[k] && suspended[k]==0,"deposition respects barrier");
    }
    p["maskStrength"]=.25;
    require(storm==run(0) && detached==run(2) && deposited==run(3) && suspended!=run(7),
            "optical gain independent of sediment balance");
    p["maskStrength"]=1;
    op.mask=nullptr;
    std::fill(rain.begin(),rain.end(),0.f);
    require(run(0)==bed && run(1)==Grid(w*h,0) && run(7)==Grid(w*h,0),
            "no bed change or masks in a dry catchment");
    std::fill(rain.begin(),rain.end(),1.f);

    // Fixed world width and gradient. Finer sampling resolves a longer
    // contributing reach. A change of world units must leave it unchanged.
    const auto flowOnRamp=[&](int n,double unitScale) {
        Grid input(n*n),rampOut(n*n);
        const double pitch=96.*unitScale/(n-1);
        for(int z=0;z<n;++z)for(int x=0;x<n;++x)input[z*n+x]=float(1.-.7*z/(n-1.));
        QJsonObject options{{"alluvial",1},{"field",1},{"featureScale",12.*unitScale},
                            {"maskStrength",.35},{"transport",.5}};
        Op probe{n,n,stop,options,[](const char *)->const Grid *{return nullptr;},
                 &input,nullptr,rampOut,2ull<<20,error,0,48,0,pitch,pitch,48.*unitScale};
        require(erodeWorld("erode",probe,{pitch,pitch,48.*unitScale,0.}) && error.isEmpty(),
                "physical discharge ramp");
        return rampOut[n*n/2];
    };
    const float coarse=flowOnRamp(49,1.),mid=flowOnRamp(73,1.),fine=flowOnRamp(97,1.);
    require(coarse>0 && coarse<mid && mid<fine && fine<1 && fine==flowOnRamp(97,2.),
            "Flow responds to resolved upstream rain, invariant to world unit");
    // Equal total runoff, once spread across a sheet and once focused in
    // a narrow branch. Low flows must remain unchanged in either case.
    const auto visible=[](double center,double nearby) {
        return natural::alluvialFlowMask(center,nearby,1.);
    };
    require(std::abs(visible(2.,2.)-2./23.)<1.e-12 && visible(2.,2.)==visible(3.,1.),
            "Flow preserves low-intensity runoff");
    require(visible(16.,16.)<visible(28.,4.) && visible(16.,16.)>visible(8.,8.) &&
            visible(24.,16.)>visible(16.,16.) && visible(1.e6,1.e6)<1.,
            "Flow keeps narrow branches above strong sheet runoff");
    std::fill(bed.begin(),bed.end(),1.f);
    require(run(0)==bed && run(1)==Grid(w*h,0),"flat bed produces no artificial flow");
    bed[w*h/2]=0;
    const auto pit=run(0);
    require(pit[w*h/2]>0 && *std::max_element(pit.begin(),pit.end())<=1.00001f,
            "point sinks receive bounded sediment pulses");
    checkVolume(pit);
    // A tributary must remain visible across a bench, without cutting
    // anything on the other side of a sealed divide. Preserve volume on
    // a non-square grid and keep display controls out of the bed solve.
    p["featureScale"]=8;
    p["bedStrength"]=.2;
    p["particleShare"]=.5;
    p["scales"]=3;
    p["alluvial"]=2;
    op.mask=&mask;
    for(int z=0;z<h;++z)for(int x=0;x<w;++x) {
        const double channel=std::exp(-sq((x-17.)/5.));
        bed[z*w+x]=float(.9-.55*z/h+.03*std::floor((h-z)/8.)-.05*channel);
        rain[z*w+x]=x<w/2?1.f:0.f;
    }
    const auto bench=run(0),gullyCut=run(2),fan=run(3);
    checkVolume(bench);
    require(bench==run(0),"repeatable local bench routing");
    double middle=0,flank=0;
    for(int z=0;z<h;++z)for(int x=0;x<w;++x) {
        const int k=z*w+x;
        if(x>=w/2 || !x || !z || z+1==h)
            require(bench[k]==bed[k],"bench runoff stays on its side and respects preserved edges");
        require(std::abs(bench[k]-bed[k]+gullyCut[k]-fan[k])<2.e-6,"local cut and deposit accounting");
        if(z>8 && z+8<h) {
            if(x==17)middle+=gullyCut[k];
            if(x==11 || x==23)flank+=.5*gullyCut[k];
        }
    }
    require(middle>flank,"tributary cuts the terrace more than its flanks");
    p["maskStrength"]=0;
    require(bench==run(0),"changing the Flow display leaves the bench intact");
    op.mask=nullptr;
    op.available=8;
    require(erodeWorld("erode",op,scale) && !error.isEmpty(),"alluvial scratch budget");
    stop=true;
    error.clear();
    out=bed;
    require(erodeWorld("erode",op,scale) && error.isEmpty() && out==bed,"alluvial cancellation");
}
