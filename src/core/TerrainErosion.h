#pragma once
#include <limits>
#include "Drainage.h"
#include "Snow.h"

namespace wb::terrain {
bool drainageWorld(const QString &type,const Op &o,Drainage &d,SnowScale scale);
namespace natural {
bool catchment(const Op &o,SnowScale scale);
bool storm(const Op &o,SnowScale scale,Drainage &d);

// Cell-centred material quantities use half areas at endpoint samples.
// Flow routing and erosion share the same horizontal metric.
struct GridMetric {
    int w,h;
    SnowScale scale;
    int offsets[8]{};
    double distance[8]{};
    GridMetric(int width,int height,SnowScale s):w(width),h(height),scale(s) {
        int i=0;
        for(int z=-1;z<=1;++z) for(int x=-1;x<=1;++x) if(x || z) {
            offsets[i]=z*w+x;
            distance[i++]=std::hypot(x*s.dx,z*s.dz);
        }
    }
    double weight(int x,int z) const {
        return (w>1 && (!x || x==w-1)?.5:1.)*(h>1 && (!z || z==h-1)?.5:1.);
    }
    double weight(int k) const {return weight(k%w,k/w);}
    template<class F> void adjacent(int x,int z,int step,F f) const {
        const int k=z*w+x;
        if(x>=step && z>=step && x<w-step && z<h-step) {
            for(int j=0;j<8;++j)f(k+step*offsets[j],step*distance[j]);
        } else {
            int j=0;
            for(int b=-1;b<=1;++b) for(int a=-1;a<=1;++a) if(a || b) {
                if(x+a*step>=0 && x+a*step<w && z+b*step>=0 && z+b*step<h)f(k+step*offsets[j],step*distance[j]);
                ++j;
            }
        }
    }
    template<class F> void adjacent(int x,int z,F f) const {adjacent(x,z,1,f);}
};

// Separable box filter over each connected run of the current scanline.
// A height average renormalizes the partial window. A sediment budget
// counts the missing part as exported material, never as extra supply.
inline void smoothCatchment(const Op &o,const Grid &src,Grid &dst,int radius,bool rows,bool sediment=false) {
    const int n=rows?o.w:o.h,count=rows?o.h:o.w,step=rows?1:o.w;
    const int r=std::min(radius,n-1);
    bands(n,count,[&](int first,int last) {
        for(int j=first;j<last && !o.stop.load();++j) {
            const int origin=rows?j*o.w:j;
            auto open=[&](int i) {return !o.mask || (*o.mask)[origin+i*step]>0;};
            for(int begin=0;begin<n;) {
                if(!open(begin)) {
                    dst[origin+begin*step]=0;
                    ++begin;
                    continue;
                }
                int end=begin+1;
                while(end<n && open(end))++end;
                double sum=0,weight=0;
                auto update=[&](int i,double sign) {
                    const double area=(!i || i==n-1)?.5:1.;
                    sum+=sign*area*src[origin+i*step];
                    weight+=sign*area;
                };
                for(int k=begin;k<std::min(end,begin+r+1);++k)update(k,1.);
                for(int i=begin;i<end;++i) {
                    dst[origin+i*step]=float(sum/(sediment?2*r+1:weight));
                    if(i-r>=begin)update(i-r,-1.);
                    if(i+r+1<end)update(i+r+1,1.);
                }
                begin=end;
            }
        }
    });
}

// Fracture on a sustained cliff can feed a fan far below the source.
// The local neighbour exchange alone cancels almost everywhere along
// a uniform incline. Integrate the released volume along each run,
// including material crossing the break in grade onto the apron.
inline void rockfall(const Op &o,const GridMetric &metric,const Grid *hard,const Grid *deposit,
                     Grid &mobile,Grid &delta,Grid &surfaceStock,double reach,double repose,
                     double exposure,double retention,double duration,double dilation) {
    const double rise=metric.scale.rise;
    const double dx=metric.scale.dx,dz=metric.scale.dz;
    const double critical=std::max(1.,repose*rise);
    // Both scratch grids are consumed even when the fan is sub-pixel.
    std::fill(surfaceStock.begin(),surfaceStock.end(),0.f);
    std::fill(delta.begin(),delta.end(),0.f);
    if(exposure<=0 || reach<3.*std::max(dx,dz))return;
    const auto &src=*o.src;
    auto scan=[&](int x,int z,int ax,int az) {
        const int columns=ax==0?o.h:ax>0?o.w-x:x+1;
        const int rows=az==0?o.w:az>0?o.h-z:z+1;
        const int n=std::min(columns,rows);
        const int off=z*o.w+x,step=az*o.w+ax;
        const double pitch=std::hypot(ax*dx,az*dz);
        const int span=std::max(1,int(std::round(reach/pitch)));
        if(n<3*span)return;
        auto idx=[&](int i){return off+i*step;};
        auto open=[&](int i){return readAt(o.mask,idx(i),1)>0;};
        auto grade=[&](int i){return (src[idx(i)]-src[idx(i+1)])*rise/pitch;};
        for(int start=0;start+1<n;) {
            if(!open(start) || !open(start+1) || grade(start)<=critical) {++start;continue;}
            int toe=start+1;
            while(toe+1<n && open(toe+1) && grade(toe)>critical)++toe;
            const int first=start;
            start=toe;
            if(toe-first<2*span || toe+1==n || !open(toe+1) || grade(toe)>=repose*rise)continue;
            const int top=std::max(first,toe-10*span);
            const double slope=(src[idx(top)]-src[idx(toe)])*rise/((toe-top)*pitch);
            // Compensate a diagonal for the shorter domain available
            // along oblique runs ending at the sides of the grid.
            const double bearing=ax && az?1.12:1.;
            const double activity=bearing*ease((toe-top-2.*span)/(3.*span))*ease((slope-critical)/.52);
            if(activity<=0)continue;
            const double slopeFoot=unit(std::max(0.,grade(toe))/std::max(.01,repose*rise));
            const double momentum=unit(std::sqrt(duration)/5.);
            // An expanding granular flow spreads onto the apron and
            // mantles the lower source. Increase its reach until the toe
            // enters a closed basin or an uphill segment.
            const double glide=1.3+3.48*momentum+3.*sq(slopeFoot)+
                dilation*(13.+4.*momentum+1.7*exposure);
            int last=toe;
            // A fan meeting the opposite bank has less room to move.
            // Integrate the usable run in sample units. Ease into a barrier
            // so a one-cell change does not release an entire cliff at once.
            const double fall=repose*rise;
            const double clearance=span*std::min(glide,6.);
            const double brake=std::max(.01,.2*fall);
            double run=0,flow=1.;
            while(last+1<n && last<toe+glide*span && open(last+1)) {
                const double g=grade(last);
                flow=std::min(flow,ease(1.+g/brake)*ease((fall-g)/brake));
                if(flow<=0)break;
                run+=flow;
                ++last;
            }
            if(run<=0)continue;
            const double room=ease(run/clearance);
            // Keep at least one source even on short, strongly dilating
            // slopes. The receiving wedge must stay inside the open run.
            const int head=std::max(top+1,toe-int(std::round(span*(1.+7.*dilation))));
            // As the fan dilates, spread the same released volume across
            // the lower cliff and apron instead of piling it at the toe.
            const double backShape=std::max(.5,1.5-6.0*dilation);
            const double frontShape=std::max(1.25,2.55-4.*dilation-.65*sq(slopeFoot));
            auto weight=[&](int i) {
                const double away=(i-toe)*pitch/reach;
                const double shape=away<0?backShape:frontShape;
                return std::pow(unit(1.-std::abs(away)/(away<0?1.+7.*dilation:glide)),shape)*
                       metric.weight(idx(i))*unit(readAt(o.mask,idx(i),1));
            };
            double sum=0;
            for(int i=head;i<=last;++i)sum+=weight(i);
            // Reduce supply on a partially covered receiving area.
            if(sum<=0)continue;
            // Restrict detachment at the source as the receiving wedge
            // narrows in length, width and depth. Unreleased rock stays on
            // the slope. The same budget drives the cut and the deposit.
            const double depth=exposure*activity*reach/rise*unit(sum/span)*sq(room)*room;
            const double skin=std::min(.08,.65*dilation);
            const double release=std::max(.5,1.-dilation);
            // A long active run clears loose material from the crest.
            // Use relative travel along the cliff, independent of grid pitch.
            const double clearing=std::min(2.75,.03+.32*sq(sq(exposure)));
            const double bias=std::min(.7,5.4*dilation);
            double total=0;
            for(int i=top;i<head;++i) {
                const int k=idx(i);
                const double t=(i-top)/double(head-top);
                // Intense fracture lays a broader apron back up the lower
                // face. A steep cliff and a short-lived slip stay local.
                // Cap the downhill taper by available material. A
                // negative cut would create debris on an exposed face.
                const double exposed=std::max(0.,.15+.85*std::sin(turn*.5*t)+bias*(.5-t));
                const double cut=depth*exposed*unit(readAt(o.mask,k,1))*(1.-unit(readAt(hard,k)));
                total+=cut*metric.weight(k);
                // Only the detached share moves. The rest is loose
                // material on the source, not a second height addition.
                const double trapped=std::lerp(.03,1.4,ease(t/clearing));
                surfaceStock[k]+=float(trapped*release*cut);
                mobile[k]+=float(std::min(1.-release,skin*trapped)*cut);
                delta[k]-=float(cut*release);
            }
            for(int i=head;i<=last;++i) {
                const int k=idx(i);
                delta[k]+=float((total/sum)*weight(i)/metric.weight(k)*retention*unit(readAt(deposit,k,1)));
            }
        }
    };
    for(int az=-1;az<=1;++az)for(int ax=-1;ax<=1;++ax)if(ax || az) {
        if(az)for(int x=0;x<o.w;++x) {
            if(o.stop.load())return;
            scan(x,az>0?0:o.h-1,ax,az);
        }
        if(ax)for(int z=int(az>0);z<o.h-int(az<0);++z) {
            if(o.stop.load())return;
            scan(ax>0?0:o.w-1,z,ax,az);
        }
    }
    for(size_t i=0;i<delta.size();++i) {
        if((i&8191)==0 && o.stop.load())return;
        o.out[i]+=delta[i];
        mobile[i]+=std::max(0.f,delta[i]);
    }
}


// The mobile stock is cut out of the surface. Its thickness may change
// without changing total elevation until a neighbouring cell receives it.
inline void weather(const Op &o,const GridMetric &metric,const Grid *hard) {
    const auto size=o.out.size();
    auto deposit=o.get("deposit"),stock=o.get("soil");
    for(auto g:{deposit,stock})if(g && g->size()!=size) {o.error="碎石输入尺寸不符";return;}
    const double dx=metric.scale.dx,dz=metric.scale.dz,rise=metric.scale.rise;
    const int field=int(o.num("field"));
    const double talus=std::max(0.,o.num("talus",.012));
    // The original parameter is a relative drop over 1/512 of the extent.
    const double span=std::max(dx*std::max(1,o.w-1),dz*std::max(1,o.h-1));
    const double angle=std::clamp(o.num("repose"),0.,89.);
    const double repose=angle>0?std::tan(angle*turn/360.)/rise:talus*512./span;
    const double creep=unit(o.num("creep",.08));
    const double strength=unit(o.num("strength",.55));
    const double production=unit(o.num("production",1));
    const double retention=unit(o.num("depositRate",1));
    const double initial=std::max(0.,o.num("debris"))/rise;
    const int duration=std::clamp(int(o.num("iterations",6)),0,64);
    // Convert final pore fraction to relative dilation. A negative value
    // compacts the deposited material. Bound the maximum void ratio.
    const double porosity=std::clamp(o.num("massBalance"),-1.,1.);
    const double expansion=porosity/std::max(.5,1.-porosity);
    // Stronger weathering spreads debris beyond the first protected
    // pockets. Pre-existing loose stock can move immediately.
    const double maturity=initial>0?1.:unit(sq(production)*duration/12.);
    const double fracture=std::sqrt(maturity);
    const double reach=std::min((o.w-1)*dx,(o.h-1)*dz)/16.;
    const bool runout=production>0 && duration>0 && strength>0 && initial==0 && reach>2.*std::max(dx,dz);
    const bool localFans=runout && maturity<1;
    if(!o.room(size*(2+int(runout))*sizeof(float)))return;
    Grid mobile(size),delta(size),capture;
    if(localFans) {
        // Fresh scree preferentially settles in a hollow at the foot of
        // a long incline. Estimate its shoulders with two world-size
        // passes. Reuse the uninitialized stock and flux as scratch.
        const int rx=std::max(1,int(std::round(reach/(std::sqrt(3.)*dx))));
        const int rz=std::max(1,int(std::round(reach/(std::sqrt(3.)*dz))));
        for(int pass=0;pass<2;++pass) {
            smoothCatchment(o,pass?mobile:*o.src,delta,rx,true,false);
            if(o.stop.load())return;
            smoothCatchment(o,delta,mobile,rz,false,false);
            if(o.stop.load())return;
        }
        capture.resize(size);
        for(int z=0;z<o.h;++z) {
            if(o.stop.load())return;
            for(int x=0;x<o.w;++x) {
                const int k=z*o.w+x;
                auto value=[&](int i){return readAt(o.mask,i,1)>0?mobile[i]:mobile[k];};
                const double gx=(value(k+int(x+1<o.w))-value(k-int(x>0)))/(2.*dx);
                const double gz=(value(k+int(z+1<o.h)*o.w)-value(k-int(z>0)*o.w))/(2.*dz);
                const double grade=std::hypot(gx,gz)*rise;
                const double gap=std::max(0.,double(mobile[k]-(*o.src)[k]))*rise;
                // A sheltered depth of a few percent of the runout at
                // unit grade gives this receiving face its full capacity.
                // On a sustained steep run, weathered grains may cross
                // a planar face even before reaching a concave pocket.
                // Grade is measured over the whole fan, so a lone steep
                // sample does not open a route across a gentle hillside.
                const double pocket=ease(grade*gap/(.0375*reach));
                const double slide=ease(2.*(grade-1.));
                const double receptivity=std::max(pocket,slide);
                capture[k]=float(std::lerp(receptivity,1.,maturity));
            }
        }
    }
    if(localFans || initial>0)std::fill(mobile.begin(),mobile.end(),float(initial));
    if(stock)for(size_t i=0;i<size;++i) {
        if((i&8191)==0 && o.stop.load())return;
        mobile[i]*=float(unit((*stock)[i]));
    }
    o.out=*o.src;
    int levels=1;
    while(levels<duration && (1<<levels)*std::max(dx,dz)<=reach)++levels;
    bool barriers=false;
    if(o.mask && levels>1)for(size_t k=0;k<size;++k) {
        if((k&16383)==0 && o.stop.load())return;
        if((*o.mask)[k]<=0) {barriers=true;break;}
    }
    const double normalization=2./dx+2./dz+4./std::hypot(dx,dz);
    // A longer route splits one weathering period into fewer passes at
    // each resolution. Compensate young deposits for the shorter local
    // exposure, with full production remaining bounded by loose stock.
    const double integration=1.+.18*std::clamp(std::log2(reach/(32.*std::max(dx,dz))),0.,2.)*(1.-maturity);
    for(int pass=0;pass<duration && strength>0;++pass) {
        if(o.stop.load())return;
        const int step=1<<std::max(0,levels-1-pass*(levels+1)/duration);
        auto visible=[&](int from,int to) {
            if(!o.mask)return true;
            if(!barriers || step==1)return (*o.mask)[to]>0;
            const int stride=(to-from)/step;
            for(int i=from+stride;i!=to;i+=stride)if((*o.mask)[i]<=0)return false;
            return (*o.mask)[to]>0;
        };
        // Produce debris against a single, immutable height field.
        if(production>0)bands(o.w,o.h,[&](int begin,int end){
            for(int z=begin;z<end && !o.stop.load();++z)for(int x=0;x<o.w;++x) {
                const int k=z*o.w+x;
                const double rate=unit(production*strength*fracture*integration)*unit(readAt(o.mask,k,1))*
                                  (1.-unit(readAt(hard,k)));
                if(rate<=0)continue;
                double exposure=0;
                metric.adjacent(x,z,step,[&](int b,double dist){
                    const double grade=(o.out[k]-o.out[b])/dist;
                    if(grade<=repose || !visible(k,b))return;
                    // Use the excess grade, not the diagonal drop, when
                    // comparing competing fracture directions. Rock near
                    // repose breaks slowly until it is sufficiently exposed.
                    const double excess=(grade-repose)*rise;
                    const double failure=std::lerp(unit(excess),1.,maturity);
                    exposure+=sq(excess*failure);
                });
                const double available=std::sqrt(.65*exposure)*step*std::sqrt(dx*dz)/rise;
                mobile[k]+=float(std::max(0.,available-mobile[k])*rate);
            }
        });
        if(o.stop.load())return;
        // Both endpoints evaluate the same face. Convex directional
        // weights bound the height even where all eight neighbours feed
        // the same pit. Exchange uses the smaller of the two cell areas.
        bands(o.w,o.h,[&](int begin,int end){
            for(int z=begin;z<end && !o.stop.load();++z)for(int x=0;x<o.w;++x) {
                const int k=z*o.w+x;
                const double area=metric.weight(x,z);
                double change=0;
                metric.adjacent(x,z,step,[&](int b,double dist){
                    const bool outgoing=o.out[k]>o.out[b];
                    const int from=outgoing?k:b,to=outgoing?b:k;
                    if(mobile[from]<=0)return;
                    const double drop=o.out[from]-o.out[to];
                    const double unstable=std::max(0.,drop-repose*dist);
                    const double slip=unstable+(step==1?creep*(drop-unstable):0.);
                    if(slip<=0 || !visible(from,to))return;
                    const double amount=std::min(double(mobile[from]),strength*slip)*
                        unit(readAt(o.mask,from,1))*unit(readAt(o.mask,to,1));
                    // Both endpoints use the same receiving capacity, so
                    // rejecting a deposit keeps the unspent stock uphill.
                    const double accepted=capture.empty()?1.:capture[to];
                    const double flux=amount*step/(normalization*dist)*std::min(area,metric.weight(b))*accepted;
                    change+=outgoing?-flux:flux*retention*unit(readAt(deposit,k,1));
                });
                delta[k]=float(change/area);
            }
        });
        if(o.stop.load())return;
        for(size_t k=0;k<size;++k) {
            if((k&16383)==0 && o.stop.load())return;
            o.out[k]+=delta[k];
            mobile[k]=std::max(0.f,mobile[k]+delta[k]);
        }
    }
    // Fresh debris which landed above repose can run farther. Only
    // material actually delivered to a cell is available to this stage.
    if(runout) {
        capture.resize(size);
        // Reuse the fan grid as a per-donor multiplier.
        // A mature slide carries momentum into gentler receiving slopes.
        // Shorten the stride as it comes to rest. On masked maps with
        // barriers, resolve every intervening cell instead of jumping it.
        const double dynamicGrade=std::lerp(.86,.35,maturity)*repose;
        const double mobility=strength*std::lerp(.85,.19,maturity);
        // Strides grow as the grid is refined. Giving a mature
        // slide one pass per four samples as well would increase the
        // physical travel distance on every subdivision.
        const double count=reach/(4.*std::max(dx,dz));
        const double travel=std::lerp(count,std::min(count,8.),sq(maturity));
        const int passes=std::min(duration,1+int(std::round(travel)));
        const int startLevel=int(std::round(maturity*(levels-2)));
        for(int pass=0;pass<passes;++pass) {
            if(o.stop.load())return;
            const int stride=barriers?1:1<<std::max(0,startLevel-pass*levels/passes);
            bands(o.w,o.h,[&](int begin,int end){
                for(int z=begin;z<end && !o.stop.load();++z)for(int x=0;x<o.w;++x) {
                    const int k=z*o.w+x;
                    const double available=std::min(double(mobile[k]),std::max(0.,double(o.out[k]-(*o.src)[k])));
                    if(available<=0){capture[k]=0;continue;}
                    double sum=0,best=0;
                    metric.adjacent(x,z,stride,[&](int b,double d){
                        if(readAt(o.mask,b,1)<=0)return;
                        const double slope=std::max(0.,(o.out[k]-o.out[b])/d);
                        sum+=slope*slope*unit(readAt(o.mask,b,1));
                        best=std::max(best,slope);
                    });
                    const double rate=unit((best-dynamicGrade)*rise*4.)*mobility;
                    capture[k]=sum>1.e-24?float(available*rate*unit(readAt(o.mask,k,1))*metric.weight(k)/sum):0.f;
                }
            });
            if(o.stop.load())return;
            bands(o.w,o.h,[&](int begin,int end){
                for(int z=begin;z<end && !o.stop.load();++z)for(int x=0;x<o.w;++x) {
                    const int k=z*o.w+x;
                    double change=0;
                    metric.adjacent(x,z,stride,[&](int b,double d){
                        const int from=o.out[k]>o.out[b]?k:b,to=from==k?b:k;
                        if(capture[from]<=0)return;
                        const double drop=o.out[from]-o.out[to];
                        // Cap each face by one eighth of its drop. Even a
                        // receiving pit fed by all neighbours stays bounded.
                        const double capacity=drop*.125*std::min(metric.weight(from),metric.weight(to));
                        const double amount=std::min(capacity,capture[from]*sq(drop/d)*unit(readAt(o.mask,to,1)));
                        change+=from==k?-amount:amount*retention*unit(readAt(deposit,k,1));
                    });
                    delta[k]=float(change/metric.weight(k));
                }
            });
            if(o.stop.load())return;
            for(size_t k=0;k<size;++k) {
                if((k&8191)==0 && o.stop.load())return;
                o.out[k]+=delta[k];
                mobile[k]=std::max(0.f,mobile[k]+delta[k]);
            }
        }
    }
    // Resolve the loose layer separately from bedrock. After a slide
    // the change in surface need not equal the depth of loose material.
    // Only net arrivals can initiate this second, shallow flow. Carry
    // the remainder as fractured substrate on a still-exposed face.
    if(runout) {
        const double looseness=unit(std::max(0.,porosity)*5.)*ease((production-.3)/.35);
        const double exposure=std::min(2.,.30*production*strength*
            std::sqrt(double(duration))*ease(duration/9.)*(1.+1.9*looseness));
        rockfall(o,metric,hard,deposit,mobile,delta,capture,reach,repose,exposure,retention,
                 duration,.65*looseness*std::max(0.,porosity));
        if(o.stop.load())return;
        // The fan storage now holds the immobile bed. A fraction of the
        // exposed stock stays loose even when its source was lowered.
        const double fines=.026*sq(maturity);
        for(size_t i=0;i<size;++i) {
            if((i&16383)==0 && o.stop.load())return;
            const double net=std::max(0.,double(o.out[i]-(*o.src)[i]));
            const double settled=std::min(double(mobile[i]),net);
            const double exposed=std::min(double(capture[i]),1.4*std::max(0.,-double(delta[i])));
            // Keep a shallow veneer where the same slide lowered the
            // bed. It is included in the existing inventory.
            const double veneer=std::min(double(mobile[i])-settled,exposed*looseness*.055);
            mobile[i]=float(std::lerp(settled+veneer,double(mobile[i]),fines));
            capture[i]=o.out[i]-mobile[i];
        }
        // Face fluxes are paired, area weighted and bounded separately
        // by the donor inventory and half the surface drop. No second
        // angle threshold is needed for grains already in motion.
        const int relax=std::min(4,(duration+3)/4);
        const double mobility=.15*strength;
        for(int pass=0;pass<relax;++pass) {
            bands(o.w,o.h,[&](int first,int last){
                for(int z=first;z<last && !o.stop.load();++z)for(int x=0;x<o.w;++x) {
                    const int k=z*o.w+x;
                    const double area=metric.weight(x,z);
                    double change=0;
                    auto exchange=[&](int b,double pitch) {
                        const double drop=double(capture[k])-capture[b]+double(mobile[k])-mobile[b];
                        const bool donor=drop>0;
                        const double available=mobile[donor?k:b];
                        if(available<=0 || drop==0)return;
                        const double flow=mobility*std::min(available,.5*std::abs(drop))*
                            std::min(area,metric.weight(b))*std::min(dx,dz)/pitch*
                            unit(readAt(o.mask,k,1))*unit(readAt(o.mask,b,1));
                        change+=donor?-flow:flow*retention*unit(readAt(deposit,k,1));
                    };
                    if(x)exchange(k-1,dx);
                    if(x+1<o.w)exchange(k+1,dx);
                    if(z)exchange(k-o.w,dz);
                    if(z+1<o.h)exchange(k+o.w,dz);
                    delta[k]=float(change/area);
                }
            });
            if(o.stop.load())return;
            for(size_t i=0;i<size;++i) {
                if((i&16383)==0 && o.stop.load())return;
                mobile[i]=std::max(0.f,mobile[i]+delta[i]);
                o.out[i]+=delta[i];
            }
        }
    }
    const double grain=std::max(0.,o.num("talusSize"))/rise;
    const double loss=std::max(0.,o.num("talusScour"))/rise;
    const bool displaced=o.num("applyDisplacement",1)!=0;
    // Distinguish transported deposits from the full mobile inventory,
    // which also includes material just fractured on the source cliff.
    // Split expansion between the fractured face and the new deposit.
    // Initial loose stock and compaction affect only the receiving bed.
    const double sourceShare=production>0 && expansion>0?.5*retention:0.;
    if(field==3 || expansion!=0 || ((field==1 || (field==0 && displaced)) && (grain>0 || loss>0))) {
        for(size_t k=0;k<size;++k) {
            if((k&8191)==0 && o.stop.load())return;
            const double change=double(o.out[k]-(*o.src)[k]);
            const double added=std::max(0.,change);
            const double stockDepth=initial*unit(readAt(stock,int(k),1));
            // Dilate the final deposit once. Applying the void ratio at
            // every hop makes the same grain grow as it moves downhill.
            const double swelling=added*expansion*(1.-sourceShare);
            const double heave=std::max(0.,-change)*sourceShare*expansion;
            mobile[k]+=float(swelling);
            const double surface=runout?double(mobile[k]):std::min(double(mobile[k]),added+swelling+stockDepth);
            const double retained=std::max(0.,surface-loss);
            const double threshold=grain>0?grain:.1*std::sqrt(dx*dz)/rise;
            // The linear thickness is the same layer used to draw
            // stones. A Poisson footprint converts it to covered area.
            const double packed=grain>0?retained*retained/(retained+.5*grain):retained;
            if(field==3) {
                o.out[k]=float(-std::expm1(-packed/std::max(1.e-12,.23*threshold)));
            } else if(field==1 && runout) {
                mobile[k]=float(packed);
            } else if(field==0) {
                const double removed=displaced?std::min(added+swelling,surface-packed):0.;
                o.out[k]+=float(swelling+heave-removed);
            }
        }
    }
    if(field==1)o.out.swap(mobile);
    if(field==2)o.map([&](int k,int,int,double,double,double){
        return 1.-ease(mobile[k]*rise/std::sqrt(dx*dz));
    },false);
}

// Area-weighted tent footprints couple several scales of moving parcels to
// the same bed and soil inventory. A wide parcel reads a low-pass gradient
// and exchanges mass with the whole footprint rather than skipping cells.
// Changes are committed in a fixed seed order for deterministic cold builds.
inline void parcels(const Op &o,const GridMetric &m,Grid &soil,Grid &process,
                    const Grid *rain,const Grid *water,const Grid *hard,int iteration,double transport,double settle) {
    const double strength=unit(o.num("particleShare",.35))*unit(o.num("strength",.45));
    const double reach=std::max(0.,o.num("pathLength",24));
    if(strength<=0 || reach<=0 || o.w<3 || o.h<3)return;
    // The requested count is a ceiling. A footprint has to fit both the
    // raster and the physical trip before it can share the rainfall.
    int scales=std::clamp(int(o.num("scales",3)),1,5);
    while(scales>1) {
        const int radius=1<<(scales-1);
        if(radius<std::min(o.w,o.h) && radius*std::max(m.scale.dx,m.scale.dz)<=reach)break;
        --scales;
    }
    const int field=int(o.num("field"));
    const double resistant=1.-unit(o.num("bedStrength",.75));
    const unsigned seed=unsigned(int(o.num("seed",42)))+0xa511e9b3u*unsigned(iteration);
    const double dx=m.scale.dx,dz=m.scale.dz;
    for(int level=scales-1;level>=0;--level) {
        const int r=1<<level,spacing=4*r;
        const double pitch=r*std::min(dx,dz);
        const int steps=std::min(48,int(std::ceil(std::min(48.,reach/pitch))));
        const unsigned salt=seed+unsigned(level)*0xc2b2ae35u;
        // Sum volumes in units of a full cell. Tent weights and geometric
        // control area are distinct, especially on the outer half samples.
        auto footprint=[&](double x,double z,auto visit) {
            const int x0=std::max(0,int(x)-r+1),x1=std::min(o.w-1,int(x)+r);
            const int z0=std::max(0,int(z)-r+1),z1=std::min(o.h-1,int(z)+r);
            for(int v=z0;v<=z1;++v)for(int u=x0;u<=x1;++u) {
                const double weight=(1.-std::abs(v-z)/r)*(1.-std::abs(u-x)/r);
                if(weight>0)visit(v*o.w+u,weight,m.weight(u,v));
            }
        };
        for(int j=0;j<o.h;j+=spacing)for(int i=0;i<o.w;i+=spacing) {
            if(o.stop.load(std::memory_order_relaxed))return;
            double x=i+randomAt(i,j,salt)*std::min(spacing,o.w-1-i);
            double z=j+randomAt(i,j,salt+1)*std::min(spacing,o.h-1-j);
            double discharge=0;
            footprint(x,z,[&](int k,double w,double a) {
                discharge+=a*w*(unit(readAt(rain,k,water?0.:1.))+unit(readAt(water,k))*4.);
            });
            if(discharge<=0)continue;
            double load=0,ux=0,uz=0,energy=0;
            for(int step=0;step<=steps;++step) {
                if(r>=8 && o.stop.load(std::memory_order_relaxed))return;
                double gx=0,gz=0,weight=0;
                footprint(x,z,[&](int k,double w,double a){
                    const int u=k%o.w,v=k/o.w;
                    const int l=std::min(r,u),right=std::min(r,o.w-1-u);
                    const int t=std::min(r,v),b=std::min(r,o.h-1-v);
                    gx+=w*a*(o.out[k-l]-o.out[k+right])/((l+right)*dx);
                    gz+=w*a*(o.out[k-t*o.w]-o.out[k+b*o.w])/((t+b)*dz);
                    weight+=w*a;
                });
                const double grade=std::hypot(gx,gz);
                if(grade>0) {
                    ux=.4*ux+.6*gx/grade;
                    uz=.4*uz+.6*gz/grade;
                }
                const double speed=std::hypot(ux,uz);
                const double advance=std::min(pitch,std::max(0.,reach-step*pitch));
                const double tx=x+advance*ux/(std::max(1.e-12,speed)*dx);
                const double tz=z+advance*uz/(std::max(1.e-12,speed)*dz);
                const bool terminal=step==steps || grade==0 || speed<1.e-6 ||
                                    tx<0 || tz<0 || tx>o.w-1 || tz>o.h-1;
                const double fall=terminal?0.:std::max(0.,advance*(gx*ux+gz*uz)/(weight*speed));
                energy=.5*energy+fall;
                // Crossing the same footprint twice increases residence
                // time but provides no second fresh bed to cut. Settle a
                // share of the suspended load back into that footprint.
                const bool local=!terminal && int(tx/r)==int(x/r) && int(tz/r)==int(z/r);
                const double capacity=terminal?0.:strength*discharge*energy/scales;
                const double rest=local?unit(transport*advance/pitch):0.;
                const double demand=(1.-rest)*std::min(std::max(0.,capacity-load)/weight,fall*.2);
                const double excess=std::max(0.,load-capacity);
                const double settleVolume=settle*(excess+(load-excess)*(1.-transport*(1.-rest)));
                if(demand>0 || settleVolume>0)footprint(x,z,[&](int k,double w,double a){
                    const double coverage=unit(readAt(o.mask,k,1))*w;
                    const double take=demand*coverage;
                    const double loose=std::min(double(soil[k]),take);
                    const double rock=(take-loose)*resistant*(1.-unit(readAt(hard,k)));
                    const double placed=settleVolume*coverage/weight;
                    const double scour=loose+rock;
                    soil[k]=float(soil[k]-loose+placed);
                    o.out[k]+=float(placed-scour);
                    load+=(scour-placed)*a;
                    if(field==2 || field==6)process[k]+=float(scour);
                    if(field==3 || field==7)process[k]+=float(placed);
                    if(field==5)process[k]+=float(rock);
                });
                if(terminal)break;
                load=std::max(0.,load);
                discharge*=.985;
                x=tx;z=tz;
            }
        }
    }
}

// Profile across a streamline using two bilinear shoulders. Signed
// curvature separates small gullies from convex spurs without selecting
// a lattice direction. Skip unresolved or protected neighbourhoods.
inline double crossSlope(const Op &o,const GridMetric &m,int x,int z) {
    if(!x || !z || x+1>=o.w || z+1>=o.h)return 0.;
    const int k=z*o.w+x,w=o.w;
    if(o.mask)for(int i:m.offsets)if((*o.mask)[k+i]<=0)return 0.;
    const auto &y=*o.src;
    const double dx=m.scale.dx,dz=m.scale.dz;
    const double u=(y[k+1]-y[k-1])/dx,v=(y[k+w]-y[k-w])/dz;
    const double grade=std::sqrt(sq(u)+sq(v));
    if(grade<=0)return 0.;
    const int i=v>0?-1:1,j=u>0?w:-w;
    const double pitch=std::min(dx,dz);
    const double tx=std::abs(v)*pitch/(dx*grade),tz=std::abs(u)*pitch/(dz*grade);
    auto flank=[&](int sign) {
        const int ix=sign*i,iz=sign*j;
        return std::lerp(std::lerp(y[k],y[k+ix],tx),std::lerp(y[k+iz],y[k+ix+iz],tx),tz);
    };
    return std::clamp((flank(-1)+flank(1)-2.*y[k])*m.scale.rise/pitch,-1.,1.);
}

// Carry the sheet's unclaimed sediment down the catchment, after
// the first local capture. Advect volume (not depth) between samples.
// A slowing stream unloads in concavities, without levelling the basin.
inline void settleRunout(const Op &o,const GridMetric &m,Grid &soil,Grid &process,
                          Grid &load,Grid &next,Grid &bed,Grid &scratch,Grid &arrival,
                          int rx,int rz,double feature,double settling,double suspension,int duration) {
    const double step=2.25*std::min(feature,std::max(0.,o.num("pathLength",24)));
    if(step<=0 || duration<2)return;
    const double dx=m.scale.dx,dz=m.scale.dz,rise=m.scale.rise;
    const int field=int(o.num("field"));
    const int sx=std::max(1,rx/3),sz=std::max(1,rz/3);
    smoothCatchment(o,*o.src,scratch,rx,true);
    if(o.stop.load())return;
    smoothCatchment(o,scratch,bed,rz,false);
    if(o.stop.load())return;
    std::fill(arrival.begin(),arrival.end(),0.f);
    // A four-degree grade defines the transition to rapid transport.
    // The moving layer is thinner where a stock of soil is already present.
    constexpr double alpha=.07;
    const double stock=std::max(0.,o.num("soilDepth"));
    const auto stockMap=o.get("soil");
    const double activeDepth=.5*alpha*feature;
    const double transient=1.-suspension*(1.-settling);
    auto blocked=[&](int x,int z,double tx,double tz) {
        if(!o.mask)return false;
        const int n=int(std::ceil(std::max(std::abs(tx-x),std::abs(tz-z))));
        for(int i=1;i<=n;++i) {
            if((i&255)==0 && o.stop.load())return true;
            const int j=int(std::round(x+(tx-x)*i/n))+o.w*int(std::round(z+(tz-z)*i/n));
            if((*o.mask)[j]<=0)return true;
        }
        return false;
    };
    // Resolve two transport segments per rain pulse. The finite horizon
    // bounds both work and the physical transport distance on long storms.
    for(int pass=0;pass<std::min(2*duration,10);++pass) {
        std::fill(next.begin(),next.end(),0.f);
        for(int z=0;z<o.h;++z) {
            if(o.stop.load())return;
            for(int x=0;x<o.w;++x) {
                const int k=x+z*o.w;
                if(load[k]<=0)continue;
                const double mask=unit(readAt(o.mask,k,1));
                if(!mask)continue;
                auto fall=[&](int a,int b,double spacing){
                    if((a!=k && readAt(o.mask,a,1)<=0)||(b!=k && readAt(o.mask,b,1)<=0))return 0.;
                    return (bed[a]-bed[b])*rise/((a!=k && b!=k?2.:1.)*spacing);
                };
                const double gx=fall(k-int(x>0),k+int(x+1<o.w),dx);
                const double gz=fall(k-o.w*int(z>0),k+o.w*int(z+1<o.h),dz);
                const double speed=std::sqrt(gx*gx+gz*gz+alpha*alpha);
                const double dt=step/speed;
                double tx=x+dt*gx/dx,tz=z+dt*gz/dz;
                // Predict the bed drop over the proposed physical step.
                // A grade break compresses the horizontal travel, while
                // a uniform slope retains its full transport distance.
                const bool outside=tx<0 || tx>o.w-1 || tz<0 || tz>o.h-1;
                const bool barrier=!outside && blocked(x,z,tx,tz);
                if(barrier && o.stop.load())return;
                if(!outside && !barrier) {
                    const int a=int(tx),b=int(tz);
                    const int i=a+b*o.w,j=i+(a+1<o.w),r=b+1<o.h?o.w:0;
                    auto sample=[&](int at){return readAt(o.mask,at,1)>0?bed[at]:bed[k];};
                    const double end=std::lerp(std::lerp(sample(i),sample(j),tx-a),
                                               std::lerp(sample(i+r),sample(j+r),tx-a),tz-b);
                    const double expected=dt*(gx*gx+gz*gz);
                    const double drop=(bed[k]-end)*rise;
                    const double ratio=unit(drop/std::max(1.e-10,expected));
                    const double brake=std::lerp(.5+.5*ease(ratio),1.,ease(speed-1.));
                    tx=std::lerp(double(x),tx,brake);
                    tz=std::lerp(double(z),tz,brake);
                }
                const double inverse=alpha/speed;
                const double slow=inverse*inverse*inverse;
                // Material approaching an open outlet can leave before settling.
                const double margin=std::min(std::min(x,o.w-1-x)*dx,std::min(z,o.h-1-z)*dz);
                const double interior=ease(margin/(2.*step));
                const double trapped=pass?mask*slow*unit(3.*settling)*interior:0.;
                arrival[k]+=float(load[k]*trapped);
                if(outside || barrier)continue;
                const double mass=load[k]*(1.-trapped)*m.weight(k);
                const int ix=int(tx),iz=int(tz);
                for(int j=iz;j<=std::min(iz+1,o.h-1);++j)
                    for(int i=ix;i<=std::min(ix+1,o.w-1);++i) {
                        const int b=j*o.w+i;
                        if(readAt(o.mask,b,1)<=0)continue;
                        const double frac=(1.-std::abs(i-tx))*(1.-std::abs(j-tz));
                        if(bed[b]>bed[k]) {
                            // The upslope share stops here. Retain only the amount
                            // which can settle in this wetted footprint.
                            arrival[k]+=float(load[k]*(1.-trapped)*frac*settling*slow*interior*mask);
                        } else next[b]+=float(mass*frac/m.weight(b));
                    }
            }
        }
        smoothCatchment(o,next,scratch,sx,true,true);
        if(o.stop.load())return;
        smoothCatchment(o,scratch,load,sz,false,true);
        if(o.stop.load())return;
    }
    // Measure how much room the surrounding valley offers independently
    // of the small bed used for advection. Supply remains the hard limit.
    smoothCatchment(o,*o.src,scratch,8*rx,true);
    if(o.stop.load())return;
    smoothCatchment(o,scratch,next,8*rz,false);
    if(o.stop.load())return;
    // Spread the incoming volume. Two passes avoid a square
    // edge on a concentrated plume at the bottom of a hollow.
    for(int pass=0;pass<2;++pass) {
        smoothCatchment(o,pass?load:arrival,scratch,2*rx,true,true);
        if(o.stop.load())return;
        smoothCatchment(o,scratch,load,2*rz,false,true);
        if(o.stop.load())return;
    }
    for(int k=0;k<int(load.size());++k) {
        if((k&8191)==0 && o.stop.load())return;
        const double room=std::max(0.,double(next[k]-bed[k]));
        const double cover=stock*unit(readAt(stockMap,k,1));
        const double fraction=activeDepth/(activeDepth+cover);
        const double tail=transient*fraction*std::lerp(.25,1.,std::sqrt(fraction));
        // A sliding sum may undershoot zero by a few ulps after a
        // concentrated pulse passes. It cannot remove material here.
        const float added=float(std::clamp(double(load[k])*tail,0.,room)*unit(readAt(o.mask,k,1)));
        o.out[k]+=added;
        soil[k]+=added;
        if(field==3 || field==7)process[k]+=added;
    }
}

// A storm moves both individual grains and sheets of loose soil. Resolve
// sheets at their physical width, so increasing the raster size cannot
// shrink a full trip into a one-pixel drop. Merge the two inventories
// after transport to preserve the per-cell bed and soil identities.
inline void sheetWash(const Op &o,const GridMetric &m,const Grid *hard,
                      Grid &soil,Grid &process,int duration,double feature,const Grid &waterFlux,
                      double footprint,Grid &maskFactor,double sheetWeight,double capacity) {
    const int field=int(o.num("field"));
    const double dx=m.scale.dx,dz=m.scale.dz,rise=m.scale.rise,pitch=std::sqrt(dx*dz);
    const auto rain=o.get("rain"),channels=o.get("water"),stock=o.get("soil");
    const double settling=unit(o.num("depositRate",.25)),strength=unit(o.num("strength",.45));
    const double scourBias=std::clamp(o.num("soilScour",.75),-1.,1.);
    // At high intensity the sheet breaks into incised rills that are
    // more sensitive to local discharge and pocket retention.
    const double rills=unit(2.*(strength-.5));
    const double mix=std::max(0.,1.-(2.+2.5*rills)*pitch/feature)*(1.-settling*settling)*sheetWeight;
    const double shelter=unit(o.num("bedStrength",.75));
    if(!duration || !strength || !mix || field==1 || o.w<3 || o.h<3 || capacity<=0)return;
    const auto size=o.out.size();
    Grid low(size),scratch(size),cut(size),supply(size),blanket(size),drift(size);
    if(field==6 || field==7)maskFactor.assign(size,1.f);
    auto radius=[&](int n,double step){return int(std::round(std::min(double(n-1),feature/step)));};
    const int rx=radius(o.w,dx),rz=radius(o.h,dz);
    // Resolve the basin floor independently of a single rill. Measure
    // against surrounding shoulders so shifting the base altitude has
    // no effect. Reuse this storage for the deposited blanket below.
    for(int pass=0;pass<2;++pass) {
        smoothCatchment(o,pass?blanket:*o.src,scratch,6*rx,true);
        if(o.stop.load())return;
        smoothCatchment(o,scratch,blanket,6*rz,false);
        if(o.stop.load())return;
    }
    const double slopeMix=.14*(1.-rills);
    const double slopeResponse=.35*(1.-rills);
    const double basinShield=.125*rills;
    const double fill=.03+.16*rills;
    const double turnover=.02+.04*rills;
    // Retain a second, narrower cross section for rills on the flanks
    // of a wide valley. The supply grid is free until transport begins.
    smoothCatchment(o,*o.src,scratch,std::max(1,rx/2),true);
    if(o.stop.load())return;
    smoothCatchment(o,scratch,supply,std::max(1,rz/2),false);
    if(o.stop.load())return;
    for(int k=0;k<2;++k) {
        smoothCatchment(o,k?low:*o.src,scratch,rx,true);
        if(o.stop.load())return;
        smoothCatchment(o,scratch,low,rz,false);
        if(o.stop.load())return;
    }
    const double initial=std::max(0.,o.num("soilDepth"))/rise;
    const double rate=std::sqrt(1.-unit(o.num("bedStrength",.75)));
    const double width=feature/rise;
    // Only the upper fraction of a loose cover is exposed to moving rills.
    const double activeSkin=width*.125;
    const double energy=std::min(2.,std::sqrt(strength)*duration*.25)*std::pow(capacity,.35);
    bands(o.w,o.h,[&](int first,int last){
        for(int z=first;z<last && !o.stop.load();++z)for(int x=0;x<o.w;++x) {
            const int k=z*o.w+x;
            const double mask=unit(readAt(o.mask,k,1));
            if(!mask) {scratch[k]=0;continue;}
            const double water=unit(readAt(rain,k,channels?0.:1.))+unit(readAt(channels,k))*4.;
            const double soil0=initial*unit(readAt(stock,k,1));
            auto gradient=[&](const Grid &grid,int i,int n,int step,double length){
                const int a=int(i>0 && readAt(o.mask,k-step,1)>0);
                const int b=int(i+1<n && readAt(o.mask,k+step,1)>0);
                if(!a && !b)return 0.;
                return (grid[k+b*step]-grid[k-a*step])*rise/((a+b)*length);
            };
            const auto slope=[&](const Grid &grid) {
                return std::hypot(gradient(grid,x,o.w,1,dx),gradient(grid,z,o.h,o.w,dz));
            };
            const double fine=slope(supply);
            const double grade=std::lerp(slope(low),fine,slopeMix);
            const double basin=std::clamp((blanket[k]-low[k])/width,-1.,1.);
            // Record the response separately from the physical stocks.
            // Discharge strips convex shoulders, and flat channels below a
            // steep catchment keep a stronger imprint of their suspended load.
            if(field==6 || field==7) {
                const double local=slope(*o.src);
                const double depression=(low[k]-(*o.src)[k])/width;
                const double shoulder=(1.-footprint)*.28+.1*rills;
                const double wear=1.-shoulder*basin+std::lerp(.25*(local-grade)-.25*(grade-.4),
                    .5*depression+.6*(grade-.5),rills);
                const double hollow=unit(2.*depression);
                const double settled=1.+.65*footprint*basin+1.5*depression
                    +.65*(local-.5)-.65*footprint*(grade-.5)*(1.-rills)
                    +rills*(1.-.65*footprint)*(3.*hollow-.65);
                // At fine spacing a resolved tributary can leave an
                // imprint on a steep valley side. Estimate the bend
                // across the narrow section, in units of feature width.
                // Keep this optical response separate from mass balance.
                const double bend=(supply[k]-(*o.src)[k])/width;
                const double tributary=std::clamp(1.+(1.-footprint)*
                    (1.5*(fine-.55)+6.*bend),.25,3.);
                maskFactor[k]=float(std::clamp(field==6?wear:settled,.35,2.5)*
                    (field==7?tributary:1.));
            }
            const double rim=std::max(0.,double((*o.src)[k])-blanket[k]);
            blanket[k]=float(basin);
            const double relief=(*o.src)[k]-low[k];
            const double localRelief=(*o.src)[k]-supply[k];
            // A thicker blanket shields the bed. Concavities retain
            // unstable sediment, increasing exchange even during net cut.
            const double drive=energy*mask*water;
            // Local water concentration draws narrow rills into the coarser
            // hillslope wash. A bounded response avoids trenching outlets.
            double channel=waterFlux[k],weight=1.;
            m.adjacent(x,z,[&](int j,double length) {
                if(readAt(o.mask,j,1)<=0)return;
                const double w=.5*dx*dz/(length*length);
                channel+=w*waterFlux[j];
                weight+=w;
            });
            channel=std::lerp(channel/weight,double(waterFlux[k]),.28);
            const double focus=crossSlope(o,m,x,z);
            // A single rill erodes its own fraction of a broader sheet.
            const double localDrop=grade*width*(.59+.4*std::min(2.,channel))+.49*relief;
            // Slow water over a shallow reach shields the bed from
            // further incision and leaves more room for deposits.
            const double shielding=unit(1.-2.2*grade);
            const double valley=std::max(0.,localRelief-relief);
            const double wide=grade*width*(.72+.21*std::min(2.4,channel))
                +std::lerp(.46*relief,.22*relief+.14*localRelief,footprint)-.5*shelter*valley;
            const double force=std::max(0.,std::lerp(wide,std::lerp(grade*width+relief,localDrop,footprint),rills));
            const double exposed=1./(1.+soil0/width);
            // Exposed ridgelines resist sheet wash on hard beds. Rills
            // can incise a weak crest, but runoff on a steep face has
            // less time to strip it than the raw height drop suggests.
            const double ridge=unit(relief*3./width);
            const double pressure=(1.-shelter*ridge)*(1.+.12*rills*unit(2.*ridge));
            const double saturation=std::max(0.,grade-.75);
            // Sustained steep faces shed a loose sheet faster than the
            // rolling surface below. Rill detachment already responds
            // to the local drop, so only boost the broad component.
            // A shallow stream that meets the same cell repeatedly
            // loses some suspension capacity before the next incision.
            // Estimate its residence from the resolved world gradient.
            const double gx=gradient(supply,x,o.w,1,dx),gz=gradient(supply,z,o.h,o.w,dz);
            const double residence=1.-std::max(std::abs(gx),std::abs(gz))/std::max(1.e-9,fine);
            // A turn or a change in gradient breaks a long track.
            // Use the two cross sections to tell a steady run from an
            // isolated diagonal on the side of a gully.
            const double bends=std::abs(relief)+std::abs(localRelief);
            const double steady=unit(1.-12.*bends/width)*unit(1.-6.*std::abs(fine-grade));
            const double dwell=unit(residence)*steady*unit(2.*fine)*(1.-rills);
            // Material can be lifted and redeposited in the same footprint.
            // Track that turnover separately from the net loss of height.
            const double renewal=capacity/(capacity+.3);
            const double revisit=dwell*renewal;
            const double residenceGain=1.+revisit*(.70*ease(capacity*2.5));
            const double slide=residenceGain*(1.+.225*ease((grade-.9)*2.)*unit(1.-2.*rills));
            const double sheet=slide*drive*force*(.75-.2*shelter)*exposed*(1.-rills*.7*shielding)*pressure*
                               (1.+.05*rills)/(1.+.7*saturation)*
                               (1.+turnover-basinShield*basin+slopeResponse*(.5-unit(fine)));
            // Damp single-cell grooves on gentle fine-scale slopes.
            const double channelGain=std::lerp(1.-.85*unit(1.-fine),1.,rills);
            const double rill=channelGain*focus*std::min(.25*sheet,.5*pitch/rise);
            const double spur=std::max(0.,localRelief)*unit(1.-6.*std::abs(relief)/width);
            // On uninterrupted slopes a shallow sheet has a longer reach
            // over exposed rock. Limit additional entrainment on soil and
            // where the sediment is already efficiently transported.
            const double mobileSkin=activeSkin/(activeSkin+soil0);
            const double bare=sq(rills*mobileSkin);
            const double sweep=steady*ease(grade*3.)*bare*(1.-capacity);
            const double budget=std::min(sheet+rill+.5*(1.-rills)*drive*spur,force)*(1.+.5*sweep);
            // A high, steep headwall also sheds material from the upper
            // face. Use only the remaining relief above the catchment.
            const double head=ease(grade-1.)*ease(rim/width)*bare*(1.-capacity);
            const double demand=budget+head*unit(drive)*std::max(0.,rim-budget);
            const double loose=std::min(demand,soil0);
            const double rock=(demand-loose)*rate*(1.-unit(readAt(hard,k)));
            cut[k]=float(loose+rock);
            if(field==6 && !maskFactor.empty()) {
                // Weight repeated stripping only while the film is active.
                const double exposure=revisit*ease(capacity*3.)*unit(channel*2.);
                maskFactor[k]*=float(1.+2.1*exposure);
            }
            // Capture is greatest in deep troughs but falls gradually on
            // their flanks. A sharp break here produces diagonal bands.
            const double depth=std::max(0.,-relief+.7*(1.-rills)*localRelief+fill*basin*width);
            const double ramp=depth/(depth+(.4-.3*rills)*grade*width+1.e-12);
            scratch[k]=float(depth*ramp*drive*(1.+.35*unit((.38-grade)*4.)));
        }
    });
    if(o.stop.load())return;
    smoothCatchment(o,cut,low,rx,true,true);
    if(o.stop.load())return;
    smoothCatchment(o,low,supply,rz,false,true);
    if(o.stop.load())return;
    const double recycle=unit(settling*(1.-scourBias));
    const double capture=std::sqrt(recycle)*(3.+3.75*rills);
    // Retain the shallow, widespread sheet and route the rest toward
    // sheltered pockets. Prefer flat receiving faces over steep gullies.
    // Narrow rills leave less of their suspended load in those pockets.
    const double diverted=.85-.39*rills;
    const double escape=.001+.012*sq(rills);
    const double relax=unit(4.*settling)*unit(mix*energy*3.)*sq(1.-rills);
    bands(o.w,o.h,[&](int first,int last){
        for(int z=first;z<last && !o.stop.load();++z)for(int x=0;x<o.w;++x) {
            const int k=z*o.w+x;
            const double basin=blanket[k];
            const double space=scratch[k]*capture;
            // Only the part not already assigned to the blanket may travel.
            const double uncovered=std::max(0.,supply[k]-space);
            drift[k]=float((1.-diverted)*uncovered);
            blanket[k]=float(std::min(std::max(0.,double(supply[k])),space));
            const double depth=std::max(0.,space-cut[k]*(1.-.3*rills));
            scratch[k]=0;
            if(depth<=0)continue;
            const double gx=(o.at(x+1,z)-o.at(x-1,z))*rise/(2.*dx);
            const double gz=(o.at(x,z+1)-o.at(x,z-1))*rise/(2.*dz);
            scratch[k]=float(depth/width/(1.+12.*(gx*gx+gz*gz))*std::exp(.5*basin));
        }
    });
    if(o.stop.load())return;
    smoothCatchment(o,scratch,low,std::max(1,rx/5),true);
    if(o.stop.load())return;
    smoothCatchment(o,low,supply,std::max(1,rz/5),false);
    if(o.stop.load())return;
    // Gather receiver weights in reverse order to form the adjoint
    // of the two transport passes. This normalizes each donor even at
    // half cells and barriers. The unclaimed fraction can leave the map.
    smoothCatchment(o,supply,low,rz,false,true);
    if(o.stop.load())return;
    smoothCatchment(o,low,scratch,rx,true,true);
    if(o.stop.load())return;
    for(size_t k=0;k<size;++k) {
        if((k&8191)==0 && o.stop.load())return;
        scratch[k]=float(cut[k]/(std::max(0.f,scratch[k])+escape));
        // The donor normalization left this fraction without a receiver.
        drift[k]=float((drift[k]+diverted*escape*scratch[k])*(1.-recycle)*mix);
    }
    smoothCatchment(o,scratch,low,rx,true,true);
    if(o.stop.load())return;
    smoothCatchment(o,low,scratch,rz,false,true);
    if(o.stop.load())return;
    bands(o.w,o.h,[&](int first,int last){
        for(int z=first;z<last && !o.stop.load();++z)for(int x=0;x<o.w;++x) {
            const int k=z*o.w+x;
            const double soil0=initial*unit(readAt(stock,k,1));
            const double wear=cut[k],loose=std::min(wear,soil0),rock=wear-loose;
            const double pool=std::clamp(double(scratch[k])*supply[k],0.,width);
            const double pocket=std::lerp(double(blanket[k]),pool,diverted);
            const double sediment=wear*recycle+(1.-recycle)*pocket;
            const double height=(*o.src)[k]+sediment-wear;
            o.out[k]=float(std::lerp(double(o.out[k]),height,mix));
            soil[k]=float(std::lerp(double(soil[k]),soil0+sediment-loose,mix));
            if(field==2 || field==6)process[k]=float(std::lerp(double(process[k]),wear,mix));
            if(field==3)process[k]=float(std::lerp(double(process[k]),sediment,mix));
            if(field==7) {
                // A thin sheet stains its contact area before concentrating
                // in a pocket. The mass channel above counts only final fill.
                const double contact=wear*recycle+(1.-recycle)*blanket[k];
                const double stain=std::lerp(sediment,contact,diverted*(1.-rills));
                process[k]=float(std::lerp(double(process[k]),stain,mix));
            }
            if(field==5)process[k]=float(std::lerp(double(process[k]),rock,mix));
            // Fresh deposits mobilize loose soil on wet valley floors.
            // Both dry faces and protected cells stop this exchange.
            if(relax>0) {
                const double water=unit(readAt(rain,k,channels?0.:1.))+unit(readAt(channels,k))*4.;
                const double gx=(o.at(x+1,z)-o.at(x-1,z))*rise/(2.*dx);
                const double gz=(o.at(x,z+1)-o.at(x,z-1))*rise/(2.*dz);
                const double saturated=unit((soil[k]-soil0+mix*loose)*rise/(.6*pitch));
                const double calm=unit(1.2-std::sqrt(gx*gx+gz*gz));
                cut[k]=float(saturated*calm*unit(readAt(o.mask,k,1))*unit(water));
            }
        }
    });
    if(settling>0) {
        settleRunout(o,m,soil,process,drift,low,scratch,supply,blanket,rx,rz,feature,settling,capacity,duration);
        if(o.stop.load())return;
    }
    // Relax a thin film of mobile sediment. Exchange each face against
    // an immutable bed, in volume units. Reuse low and cut as scratch.
    for(int pass=0;pass<std::min(duration,4) && relax>0;++pass) {
        if(o.stop.load())return;
        bands(o.w,o.h,[&](int first,int last){
            for(int z=first;z<last && !o.stop.load();++z)for(int x=0;x<o.w;++x) {
                const int k=z*o.w+x;
                if(cut[k]<=0){low[k]=0;continue;}
                const double area=m.weight(x,z);
                double exchanged=0;
                m.adjacent(x,z,[&](int b,double d){
                    if(cut[b]<=0)return;
                    const double drop=o.out[k]-o.out[b];
                    const int donor=drop>0?k:b;
                    const double amount=std::min(std::abs(drop),double(soil[donor]));
                    const double volume=amount*.125*relax*std::min(area,m.weight(b))*
                        std::min(dx,dz)/d*std::min(cut[k],cut[b]);
                    exchanged+=drop>0?volume:-volume;
                });
                low[k]=float(exchanged/area);
            }
        });
        for(size_t k=0;k<size;++k) {
            if((k&8191)==0 && o.stop.load())return;
            const float loss=low[k];
            o.out[k]-=loss;
            soil[k]=std::max(0.f,soil[k]-loss);
            if(field==2 || field==6)process[k]+=std::max(0.f,loss);
            if(field==3 || field==7)process[k]+=std::max(0.f,-loss);
        }
    }
}

// Let runoff fan out on broad hills. The two opposite side shares
// cancel transversely, and each diagonal share redirected to a pair
// of axial neighbours preserves the direction of the blended velocity.
// Restrict to downhill faces and renormalize around obstacles.
struct Runoff {
    int target[4],count=0;
    double part[4],grade=0,length=0;
    Runoff(const GridMetric &m,const Drainage &d,const Grid *mask,int k) {
        if(d.down[k]<0 || readAt(mask,k,1)<=0)return;
        const auto &y=d.filled;
        const double dx=m.scale.dx,dz=m.scale.dz;
        double sum=0;
        auto add=[&](int offset,double dist,double share) {
            const int b=k+offset;
            if(share<=0 || y[k]<=y[b] || readAt(mask,b,1)<=0)return;
            grade+=(y[k]-y[b])*share/dist;
            length+=dist*share;
            sum+=share;
            target[count]=b;
            part[count++]=share;
        };
        const int w=m.w;
        // All perimeter cells are outlets for this storm.
        if(k>=w && k<int(y.size())-w && k%w && k%w+1<w) {
            auto sample=[&](int j){return readAt(mask,j,1)>0?y[j]:y[k];};
            // Smooth the two transverse components with a 1:2:1 stencil.
            // One pitch converts height to grade, the other to grid velocity.
            const double gx=(2.*(sample(k-1)-sample(k+1))+(sample(k-w-1)-sample(k-w+1))
                             +(sample(k+w-1)-sample(k+w+1)))/sq(dx);
            const double gz=(2.*(sample(k-w)-sample(k+w))+(sample(k-w-1)-sample(k+w-1))
                             +(sample(k-w+1)-sample(k+w+1)))/sq(dz);
            const int i=gx>0?1:-1,j=gz>0?w:-w;
            const bool alongX=std::abs(gx)>std::abs(gz);
            const double dominant=std::max(std::abs(gx),std::abs(gz));
            if(dominant>0) {
                const double t=std::min(std::abs(gx),std::abs(gz))/dominant;
                const int forward=alongX?i:j, lateral=alongX?j:i;
                constexpr double spread=.22;
                const double diagonal=t*(1.-spread);
                // Never use a single side of a symmetric pair. On
                // stretched grids, one of those faces may be uphill.
                const double side=sample(k+forward-lateral)<y[k] && sample(k+forward+lateral)<y[k]
                    ?.55*spread*(1.-t):0.;
                add(forward,alongX?dx:dz,1.-diagonal-2.*side);
                add(lateral,alongX?dz:dx,t-diagonal);
                add(forward+lateral,m.distance[0],diagonal+side);
                add(forward-lateral,m.distance[0],side);
            }
        }
        if(sum>0) {
            grade/=sum;
            length/=sum;
            for(int j=0;j<count;++j)part[j]/=sum;
        } else if(readAt(mask,d.down[k],1)>0) {
            target[0]=d.down[k];
            part[0]=1.;
            count=1;
            const int step=std::abs(k-target[0]);
            length=step==1?dx:step==w?dz:m.distance[0];
            grade=std::max(0.,double(y[k]-y[target[0]]))/length;
        }
    }
    void spread(Grid &field,double volume) const {
        for(int i=0;i<count;++i)field[target[i]]+=float(part[i]*volume);
    }
    double excess(const Grid &field) const {
        if(count==0)return 1.;
        double share=0;
        for(int i=0;i<count;++i)share+=part[i]*field[target[i]];
        return share;
    }
};

// Sediment moves on the bed. A priority flood raises every point of a
// closed basin to its spill altitude, which makes tie order, rather than
// actual relief, decide the route. Here a hollow collects its load and can
// spill only after its bed is raised in a subsequent storm. Strictly lower
// neighbours always precede their donors, including beside flat ledges.
inline bool bedOrder(const Op &o,const GridMetric &m,Drainage &d) {
    const auto size=o.out.size();
    d.filled=o.out;
    d.flow.resize(size);
    d.order.clear();
    d.order.reserve(size);
    d.down.resize(size);
    for(int z=0;z<m.h;++z) {
        if(o.stop.load())return false;
        for(int x=0;x<m.w;++x) {
            const int k=z*m.w+x;
            int target=-1,count=0;
            if(x && z && x+1<m.w && z+1<m.h && readAt(o.mask,k,1)>0) {
                double peak=0;
                m.adjacent(x,z,[&](int b,double distance){
                    if(o.out[k]<=o.out[b] || readAt(o.mask,b,1)<=0)return;
                    ++count;
                    const double slope=(o.out[k]-o.out[b])/distance;
                    if(slope>peak){target=b;peak=slope;}
                });
            }
            d.down[k]=target;
            d.flow[k]=float(count);
            if(!count)d.order.push_back(k);
        }
    }
    for(size_t i=0;i<d.order.size();++i) {
        if((i&8191)==0 && o.stop.load())return false;
        const int k=d.order[i];
        if(readAt(o.mask,k,1)<=0)continue;
        m.adjacent(k%m.w,k/m.w,[&](int b,double){
            if(d.down[b]>=0 && o.out[b]>o.out[k] && --d.flow[b]==0)d.order.push_back(b);
        });
    }
    if(d.order.size()==size)return true;
    o.error="流水侵蚀排水拓扑无效";
    return false;
}

// Re-entrain part of an alluvial deposit at successively finer pitches.
// Work in volumes so that material leaving an endpoint can only cover
// half the depth of a full neighbouring cell. Each pass reads one frozen
// surface. Traversing the graph in a different order leaves the bed intact.
inline void reworkSediment(const Op &o,const GridMetric &m,Grid &soil,Grid &process,
                            const Grid &flux,double feature,double transport,double strength,int duration) {
    const double dx=m.scale.dx,dz=m.scale.dz,rise=m.scale.rise;
    const int field=int(o.num("field"));
    if(flux.empty() || duration<1 || transport<=0 || strength<=0)return;
    const double scour=unit(o.num("soilScour",.75));
    // Never move a pre-existing layer in a wash with settling disabled.
    // Limit the sum of eight per-face transfers to less than one stock.
    const double rate=.12*strength*transport*scour*unit(4.*o.num("depositRate",.25));
    if(rate==0)return;
    const int levels=std::clamp(int(o.num("scales",3)),1,5);
    int stride=1;
    while(stride<1<<(levels-1) && 4.*stride*std::max(dx,dz)<=feature)stride*=2;
    // A protected strip must intercept the flow even on the coarsest
    // level. Use local steps throughout whenever there is a cutout.
    if(o.mask)stride=1;
    Grid take(soil.size()),give(soil.size()),path(soil.size()),trap(soil.size());
    bands(o.w,o.h,[&](int first,int last){
        for(int z=first;z<last && !o.stop.load();++z)for(int x=0;x<o.w;++x) {
            const int k=z*m.w+x;
            // Water follows a hollow but loses carrying capacity at a
            // break in grade. Measure convergence across the stream and
            // downstream deceleration independently, in world units.
            const double hollow=crossSlope(o,m,x,z);
            const double convergence=unit(.5+hollow);
            const double gradient=std::hypot((o.at(x+1,z)-o.at(x-1,z))*.5*rise/dx,
                                             (o.at(x,z+1)-o.at(x,z-1))*.5*rise/dz);
            const double brakes=unit(1.-gradient);
            const double stream=unit(double(flux[k]));
            trap[k]=float(.25+.75*brakes*convergence);
            path[k]=float(stream*(.5+.5*convergence));
        }
    });
    for(;stride;stride/=2) {
        if(o.stop.load())return;
        bands(o.w,o.h,[&](int begin,int end) {
            for(int z=begin;z<end && !o.stop.load();++z)for(int x=0;x<o.w;++x) {
                const int k=z*m.w+x;
                const double area=m.weight(x,z);
                double removed=0,stored=0;
                m.adjacent(x,z,stride,[&](int b,double d){
                    const int from=o.out[k]>o.out[b]?k:b;
                    const int to=from==k?b:k;
                    if(soil[from]<=0 || flux[from]<=0)return;
                    const double fall=o.out[from]-o.out[to];
                    if(fall<=0)return;
                    const double load=std::min(double(soil[from]),fall*.5);
                    const double gradient=fall*rise/d;
                    // Steep uninterrupted reaches pass more sediment on.
                    // A flat confluence collects it over a shorter run.
                    const double contact=path[from]*unit(gradient*3.)*
                        (.45+.55*trap[to])*(1.-.5*trap[from]);
                    const double amount=rate*contact*load*std::min(area,m.weight(b))*
                        unit(readAt(o.mask,k,1))*unit(readAt(o.mask,b,1));
                    if(from==k)removed+=amount;
                    else stored+=amount;
                });
                take[k]=float(removed/area);
                give[k]=float(stored/area);
            }
        });
        if(o.stop.load())return;
        for(size_t k=0;k<soil.size();++k) {
            if((k&16383)==0 && o.stop.load())return;
            const float change=give[k]-take[k];
            soil[k]+=change;
            o.out[k]+=change;
            // Part of this new deposit is stripped back into suspension
            // in place. Returning it to the same cell leaves the surface
            // unchanged but contributes to both gross exchange records.
            const float cycled=float(give[k]*path[k]*(1.-trap[k])*transport);
            if(field==2 || field==6)process[k]+=take[k]+cycled;
            if(field==3 || field==7)process[k]+=give[k]+cycled;
        }
    }
}


// A wide catchment exchanges sediment on two different scales. At source,
// use both the local relief and the grade sustained over a reach. At the
// receiving end a sequence of overlapping flood pulses shares the available
// volume among neighbouring valleys. No elevation datum is involved.
enum class ReachFilter { Floor, Head, Flux };
inline void reachPass(const Op &o,const Grid &src,Grid &dst,int radius,bool rows,ReachFilter mode) {
    const int n=rows?o.w:o.h,lines=rows?o.h:o.w,step=rows?1:o.w;
    const int r=std::min(radius,n-1);
    bands(n,lines,[&](int begin,int end) {
        std::vector<int> low(mode==ReachFilter::Floor?n:0);
        for(int j=begin;j<end && !o.stop.load();++j) {
            const int origin=rows?j*o.w:j;
            auto sample=[&](int i){return src[origin+i*step];};
            auto open=[&](int i){return readAt(o.mask,origin+i*step,1)>0;};
            for(int a=0;a<n;) {
                if(!open(a)) {
                    dst[origin+a*step]=mode==ReachFilter::Flux?0:sample(a);
                    ++a;continue;
                }
                int b=a+1;
                while(b<n && open(b))++b;
                if(mode==ReachFilter::Floor) {
                    int head=0,tail=0,next=a;
                    for(int i=a;i<b;++i) {
                        while(head<tail && low[head]<i-r)++head;
                        while(next<std::min(i+r+1,b)) {
                            while(head<tail && sample(low[tail-1])>=sample(next))--tail;
                            low[tail++]=next++;
                        }
                        dst[origin+i*step]=sample(low[head]);
                    }
                } else {
                    // Head extrapolates the last open surface. Flux uses
                    // zero extension, making each 1-D kernel self-adjoint.
                    auto get=[&](int i)->double {
                        if(i>=a && i<b)return sample(i);
                        if(mode==ReachFilter::Flux)return 0.;
                        return sample(std::clamp(i,a,b-1));
                    };
                    double sum=mode==ReachFilter::Head?r*double(sample(a)):0.;
                    for(int i=a;i<std::min(a+r+1,b);++i)sum+=sample(i);
                    if(mode==ReachFilter::Head && a+r>=b)sum+=(a+r+1-b)*double(sample(b-1));
                    for(int i=a;i<b;++i) {
                        dst[origin+i*step]=float((mode==ReachFilter::Flux?std::max(0.,sum):sum)/(2*r+1));
                        sum-=get(i-r);
                        sum+=get(i+r+1);
                    }
                }
                a=b;
            }
        }
    });
}

inline void alluvialSolve(const Op &o,const GridMetric &m,const Grid *hard,bool preserve) {
    const int field=int(o.num("field"));
    const auto rain=o.get("rain"),channels=o.get("water"),stock=o.get("soil");
    const auto size=o.src->size();
    for(auto g:{rain,channels,stock})if(g && g->size()!=size) {o.error="流水侵蚀输入尺寸不符";return;}
    const double dx=m.scale.dx,dz=m.scale.dz,rise=m.scale.rise,pitch=std::sqrt(dx*dz);
    const auto exposure=unit(o.num("strength",.45));
    const int duration=std::clamp(int(o.num("iterations",4)),0,32);
    const int scales=std::clamp(int(o.num("scales",3)),1,5);
    const double feature=std::max(0.,o.num("featureScale",24));
    const double travel=std::max(0.,o.num("pathLength",24));
    const double rock=1.-unit(o.num("bedStrength",.75));
    const double transport=unit(o.num("transport",1));
    const double settling=unit(o.num("depositRate",.25));
    const double mixing=unit(o.num("particleShare",.35));
    const double sensitivity=std::clamp(o.num("maskStrength",1),0.,16.);
    const double depth=std::max(0.,o.num("soilDepth"))/rise;
    const double scour=std::clamp(o.num("soilScour",.75),-1.,1.);
    const double extent=std::min((o.w-1)*dx,(o.h-1)*dz);
    const auto loose=[&](int k){return depth*unit(readAt(stock,k,1));};
    o.out=*o.src;
    if(!duration || exposure<=0 || transport<=0 || travel<=0 || extent<=0) {
        if(field)o.map([&](int k,int,int,double,double,double){return field==4?loose(k):0.;},false);
        return;
    }
    // The maximum occurs while estimating fan divergence or when
    // back-propagating a saturated receiving cell's rejected share.
    const auto lineBytes=size_t(10)*std::max(o.w,o.h)*sizeof(int);
    if(!o.room((field==1?5:9)*size*sizeof(float)+lineBytes))return;
    const double width=std::min(extent*.25,std::max(pitch,feature));
    const double bandsWide=double(1<<(scales-1));
    const double reach=std::min(extent*.3,width*(1.+.2*std::sqrt(bandsWide)+2.*bandsWide*sq(transport)));
    const double energy=duration*exposure;
    const double drift=std::lerp(3.15*std::sqrt(energy),4.65,transport);
    const double spread=std::min(extent*.4,travel*std::sqrt(bandsWide)*drift);
    const auto radius=[](double metres,double cell,int samples) {
        return std::clamp(int(std::round(std::min(double(samples-1),metres/cell))),0,samples-1);
    };
    const auto fraction=[&](int x,int z) {
        const double edge=std::min(std::min(x,o.w-1-x)*dx,std::min(z,o.h-1-z)*dz);
        const double fade=preserve?ease(edge/width):1.;
        return fade*unit(readAt(o.mask,z*o.w+x,1));
    };
    // Route mobile rain in rainfall-cell equivalents. Multiplying by dx*dz
    // gives the effective contributing area after infiltration. The
    // display exposure never feeds back into this stock.
    auto runoff=[&](Grid &volume,Grid &heightScratch,Grid &flowScratch) {
        Drainage bed;
        bed.filled.swap(heightScratch);
        bed.flow.swap(flowScratch);
        if(!bedOrder(o,m,bed))return false;
        const double decay=std::max(pitch,width*.7);
        std::fill(bed.flow.begin(),bed.flow.end(),0.f);
        for(size_t i=size;i-->0;) {
            if((i&8191)==0 && o.stop.load())return false;
            const int k=bed.order[i];
            const Runoff channel(m,bed,o.mask,k);
            const double grade=channel.grade*rise;
            const double mobile=grade/(grade+.035);
            const double rainRate=unit(readAt(rain,k,channels?0.:1.))*mobile+4.*unit(readAt(channels,k));
            const double water=bed.flow[k]+rainRate*m.weight(k)*unit(readAt(o.mask,k,1));
            const double leakage=std::exp(-channel.length/decay);
            channel.spread(bed.flow,water*leakage);
            volume[k]=field==1?float(water):float(water*pitch/width);
        }
        bed.filled.swap(heightScratch);
        bed.flow.swap(flowScratch);
        return true;
    };
    Grid wet(size),head,temp;
    if(!runoff(wet,head,temp))return;
    if(field==1) {
        reachPass(o,wet,temp,radius(.14*width,dx,o.w),true,ReachFilter::Head);
        reachPass(o,temp,head,radius(.14*width,dz,o.h),false,ReachFilter::Head);
        // Flow is an exposure, not the slope-normalized concentration used
        // to erode the bed. Attenuate diffuse sheet runoff continuously
        // and roll off high discharge only once, at the mask output.
        o.map([&](int k,int x,int z,double,double,double){
            const double flux=std::lerp(double(wet[k]),double(head[k]),.5);
            const double channel=flux*flux/(flux+4.);
            const double intensity=sensitivity*channel;
            return fraction(x,z)*intensity/(7.+intensity);
        },false);
        return;
    }
    Grid cut(size),floor(size);
    reachPass(o,*o.src,temp,radius(reach,dx,o.w),true,ReachFilter::Floor);
    reachPass(o,temp,floor,radius(reach,dz,o.h),false,ReachFilter::Floor);
    for(int i=0;i<2;++i) {
        reachPass(o,i?head:*o.src,temp,radius(.55*reach,dx,o.w),true,ReachFilter::Head);
        reachPass(o,temp,head,radius(.55*reach,dz,o.h),false,ReachFilter::Head);
    }
    if(o.stop.load())return;
    // With short transport, suspended sediment progressively armours
    // the next pass. Limit the cumulative attack without reversing it.
    const double attack=(.148-.011*transport)*std::sqrt(energy/(1.+.71*(1.-transport)*energy))*
                        (-std::expm1(-45.*transport));
    const auto seed=unsigned(int(o.num("seed",42)));
    // Only reaches spanning multiple local catchments need a second
    // drainage solve. Use a provisional bed to locate new downstream
    // paths, but charge the soil and bedrock ledgers only once.
    const double feedback=ease((reach/width-2.)/3.)*std::sqrt(mixing);
    const double limit=.8*width/rise;
    Grid supply(size),rockCut(size);
    // Sparse runoff has little effect. A concentrated reach can spend
    // more of the local energy budget, with a bound for steep faces.
    auto pressure=[](double q){return (q-.3)/(q+.3)*(q/(q+.12));};
    auto adjust=[&](double demand,double shear) {
        return demand*std::max(0.,1.+1.7*feedback*shear*limit/(limit+demand));
    };
    auto gather=[&](const Grid &src,Grid &dest) {
        reachPass(o,src,temp,radius(.08*width,dx,o.w),true,ReachFilter::Head);
        reachPass(o,temp,dest,radius(.08*width,dz,o.h),false,ReachFilter::Head);
    };
    auto excavate=[&](int k,double relief,double demand) {
        const double soil=std::min({loose(k),relief,demand*(1.+scour)});
        const double bed=std::max(0.,demand-soil)*rock*(1.-unit(readAt(hard,k)));
        return std::pair{soil,bed};
    };
    auto debit=[&](int k,double cap,double relief,double demand) {
        const auto [soil,bed]=excavate(k,relief,demand);
        rockCut[k]=float(cap*bed);
        cut[k]=float(cap*soil+rockCut[k]);
        o.out[k]=(*o.src)[k]-cut[k];
        // Fine material remains suspended, depending on travel and grade.
        const double mobile=unit(relief*rise/(3.*width));
        const double loss=(1.-settling)*std::lerp(.77*mobile*mobile,.37*unit(.3+mobile),transport);
        supply[k]=float(cut[k]*(1.-loss)*m.weight(k));
    };
    if(feedback>0) {
        // Before debiting material, the unused supply and rockCut buffers
        // hold the local runoff and bed mean for a bounded convexity term.
        gather(wet,supply);
        reachPass(o,*o.src,temp,radius(.25*width,dx,o.w),true,ReachFilter::Head);
        reachPass(o,temp,rockCut,radius(.25*width,dz,o.h),false,ReachFilter::Head);
    }
    bands(o.w,o.h,[&](int begin,int end) {
        for(int z=begin;z<end && !o.stop.load();++z)for(int x=0;x<o.w;++x) {
            const int k=x+z*o.w;
            const double cap=fraction(x,z);
            const double relief=std::max(0.,double((*o.src)[k]-floor[k]));
            if(!cap || !relief)continue;
            auto grade=[&](int prev,int next,double cell) {
                return (head[next]-head[prev])/(2.*cell);
            };
            const double gx=grade(k-(x>0),k+(x+1<o.w),dx);
            const double gz=grade(k-o.w*(z>0),k+o.w*(z+1<o.h),dz);
            const double slope=std::hypot(gx,gz);
            const double length=reach/(slope+.012/rise);
            const double downstream=o.sample(&head,(x-gx*length/dx)/(o.w-1),(z-gz*length/dz)/(o.h-1));
            const double fall=std::max(0.,head[k]-downstream);
            const double velocity=std::sqrt(slope*rise);
            const double power=std::sqrt(relief*fall)*velocity*(.35+2.*velocity);
            const double local=.65*std::sqrt(relief*reach*slope)+.35*relief;
            const double intensity=std::lerp(local,power,.75*sq(transport));
            const double rainRate=unit(readAt(rain,k,channels?0.:1.))+4.*unit(readAt(channels,k));
            const double drive=std::lerp(rainRate,std::min(2.,double(wet[k])),.15*mixing);
            const double grain=1.+.005*mixing*(randomAt(x,z,seed)-.5);
            const double demand=attack*drive*intensity*grain;
            if(feedback>0) {
                const double smooth=std::clamp(((*o.src)[k]-rockCut[k])*feedback,-demand*.5,demand*.5);
                cut[k]=float(demand+smooth);
                const double pilot=std::min(relief,adjust(cut[k],pressure(supply[k])));
                const auto [soil,bed]=excavate(k,relief,pilot);
                // Sub-grid drainage follows the surrounding hydraulic head
                // across ledges. Discard this provisional surface after routing.
                const double offset=(*o.src)[k]-head[k];
                o.out[k]-=float(cap*((soil+bed)/3.+.55*offset));
            } else debit(k,cap,relief,std::min(relief,demand));
        }
    });
    if(o.stop.load())return;
    if(feedback>0) {
        // Reuse the two head buffers for topology scratch and the empty
        // bedrock ledger for new discharge. Peak remains nine grids.
        if(!runoff(rockCut,head,temp))return;
        gather(rockCut,head);
        bands(o.w,o.h,[&](int begin,int end) {
            for(int z=begin;z<end && !o.stop.load();++z)for(int x=0;x<o.w;++x) {
                const int k=x+z*o.w;
                const double relief=std::max(0.,double((*o.src)[k]-floor[k]));
                const double shear=.25*pressure(supply[k])+.75*pressure(head[k]);
                debit(k,fraction(x,z),relief,std::min(relief,adjust(cut[k],shear)));
            }
        });
        if(o.stop.load())return;
    }
    if(field==5){o.out.swap(rockCut);return;}
    if(field==2){o.out.swap(cut);return;}
    double low=std::numeric_limits<double>::max(),high=-low;
    for(size_t k=0;k<size;++k) {
        if((k&8191)==0 && o.stop.load())return;
        if(readAt(o.mask,int(k),1)<=0)continue;
        low=std::min(low,double(o.out[k]));
        high=std::max(high,double((*o.src)[k]));
    }
    const double loadHeight=(.082+.238*transport)*width/rise;
    const int pulses=std::min(10,2*duration);
    // A compact fan travelling along a convex, divergent spur has less
    // opportunity to settle there than on its sheltered, converging flanks.
    // Measure convergence on the surrounding head, not on individual rills.
    Grid residence;
    const double retention=std::max(.3*feedback,1.-sq(transport));
    if(retention>0) {
        residence.resize(size);
        auto pair=[&](const Grid &input,Grid &dest,double span) {
            reachPass(o,input,temp,radius(span,dx,o.w),true,ReachFilter::Head);
            reachPass(o,temp,dest,radius(span,dz,o.h),false,ReachFilter::Head);
        };
        pair(*o.src,head,width*2.5);
        pair(head,head,width*2.5);
        Grid sx(size);
        bands(o.w,o.h,[&](int begin,int end) {
            for(int z=begin;z<end && !o.stop.load();++z)for(int x=0;x<o.w;++x) {
                const int k=x+z*o.w;
                auto h=[&](int b){return readAt(o.mask,b,1)>0?head[b]:head[k];};
                const double gx=(h(k+(x+1<o.w))-h(k-(x>0)))/(2.*dx);
                const double gz=(h(k+o.w*(z+1<o.h))-h(k-o.w*(z>0)))/(2.*dz);
                const double norm=std::hypot(gx,gz)+.018/rise;
                sx[k]=float(gx/norm);floor[k]=float(gz/norm);
            }
        });
        bands(o.w,o.h,[&](int begin,int end) {
            for(int z=begin;z<end && !o.stop.load();++z)for(int x=0;x<o.w;++x) {
                const int k=x+z*o.w;
                head[k]=float(width*((sx[k+(x+1<o.w)]-sx[k-(x>0)])/(2.*dx)+
                                (floor[k+o.w*(z+1<o.h)]-floor[k-o.w*(z>0)])/(2.*dz)));
                residence[k]=float(unit(wet[k]*2.));
            }
        });
        pair(head,floor,width);
        pair(residence,head,width*.7);
        for(size_t k=0;k<size;++k) {
            if((k&8191)==0 && o.stop.load())return;
            const double convergence=std::exp(std::clamp(18.*(floor[k]+.025),-3.,0.));
            residence[k]=float(std::lerp(1.,convergence*(1.+1.75*head[k]),retention));
        }
        pair(residence,residence,width*.4);
    }
    // D maps a receiving weight to its accessible area at each source.
    // Sending a volume v across D^T(v / D(weight)) * weight conserves the
    // mobilized volume even at the edges. Recompute the weights after
    // each pulse: a deepening fan becomes less attractive to the next.
    Grid share(size);
    for(int i=0;i<pulses;++i) {
        const double phase=(i+.5)/pulses-.5;
        const double spreadNow=spread*std::exp2(phase*(scales-1)*1.42);
        const int rx=radius(spreadNow,dx,o.w),rz=radius(spreadNow,dz,o.h);
        auto &weight=floor;
        bands(o.w,o.h,[&](int first,int last) {
            for(int z=first;z<last && !o.stop.load();++z)for(int x=0;x<o.w;++x) {
                const int k=x+z*o.w;
                const double exponent=std::clamp((o.out[k]-low)/loadHeight,0.,21.);
                weight[k]=float(m.weight(x,z)*fraction(x,z)*std::exp(-exponent)*(residence.empty()?1.f:residence[k]));
            }
        });
        if(o.stop.load())return;
        auto distribute=[&](const Grid &source,bool forward) {
            for(int pass=0;pass<2 && !o.stop.load();++pass) {
                reachPass(o,pass?head:source,temp,forward?rx:rz,forward,ReachFilter::Flux);
                reachPass(o,temp,head,forward?rz:rx,!forward,ReachFilter::Flux);
            }
        };
        distribute(weight,true);
        for(size_t k=0;k<size;++k) {
            if((k&8191)==0 && o.stop.load())return;
            share[k]=head[k]>0?supply[k]/head[k]:0.f;
        }
        distribute(share,false);
        // A point sink must not become a spike. Limit the mobile depth
        // per pulse, reserving room for any future load returned to each
        // donor. The rejected fraction is routed back through D, rather
        // than clipping heights and losing the excess mass.
        bool rejected=false;
        for(size_t k=0;k<size;++k) {
            if((k&8191)==0 && o.stop.load())return;
            const double volume=pulses*m.weight(int(k));
            const double proposed=head[k]*weight[k]/volume;
            const double reserve=supply[k]*(pulses-i)/volume;
            const double space=std::clamp(high-o.out[k]-reserve,0.,2.*loadHeight);
            if(proposed>space) {
                o.out[k]+=float(space);
                weight[k]*=float(1.-space/proposed);
                rejected=true;
            } else {
                o.out[k]+=float(proposed);
                weight[k]=0;
            }
        }
        if(rejected) {
            distribute(weight,true);
            for(size_t k=0;k<size;++k) {
                if((k&8191)==0 && o.stop.load())return;
                o.out[k]+=float(share[k]*head[k]/(pulses*m.weight(int(k))));
            }
        }
    }
    if(!field)return;
    if(field>=6) {
        const double span=(field==7?.3:.14)*width;
        reachPass(o,wet,temp,radius(span,dx,o.w),true,ReachFilter::Head);
        reachPass(o,temp,head,radius(span,dz,o.h),false,ReachFilter::Head);
        reachPass(o,cut,temp,radius(width,dx,o.w),true,ReachFilter::Head);
        reachPass(o,temp,supply,radius(width,dz,o.h),false,ReachFilter::Head);
        reachPass(o,*o.src,temp,radius(2.*width,dx,o.w),true,ReachFilter::Floor);
        reachPass(o,temp,floor,radius(2.*width,dz,o.h),false,ReachFilter::Floor);
        if(field==7) {
            reachPass(o,*o.src,temp,radius(.75*width,dx,o.w),true,ReachFilter::Head);
            reachPass(o,temp,share,radius(.75*width,dz,o.h),false,ReachFilter::Head);
        }
    }
    o.map([&](int k,int x,int z,double,double,double y) {
        const double landed=std::max(0.,o.out[k]-y+cut[k]);
        if(field==3)return landed;
        if(field==4)return std::max(0.,loose(k)+landed+rockCut[k]-cut[k]);
        // Optical exposures are dimensionless and independent of the raw
        // erosion/settling ledgers. Stream contact brightens active bars.
        const double activity=fraction(x,z)*unit(supply[k]*rise/(.006*width));
        if(field==6) {
            const double discharge=std::lerp(double(wet[k]),double(head[k]),.4);
            const double slope=std::hypot((o.at(x+1,z)-o.at(x-1,z))/(2.*dx),(o.at(x,z+1)-o.at(x,z-1))/(2.*dz))*rise;
            const double shear=slope/(1.+.25*slope*slope);
            const double abrasion=.42*cut[k]*rise/width+.17*activity*discharge*shear;
            return -std::expm1(-sensitivity*abrasion);
        }
        // A converging reach can form a bar only where the bed offers
        // accommodation. A large discharge alone is not a sediment stock.
        const double headroom=std::max(0.,y-floor[k])*rise/width;
        const double hollow=std::max(0.,share[k]-y)*rise/width;
        const double shelter=.06+hollow/(hollow+.1875);
        const double discharge=.5*(double(wet[k])+double(head[k]));
        const double contact=sq(discharge/(discharge+.3));
        const double settlingArea=.08*landed*rise/width+
            activity*shelter*contact*std::exp(-.8*headroom);
        return -std::expm1(-sensitivity*settlingArea);
    },false);
}

// One storm per iteration. A parcel can cross the entire catchment within
// a storm.
// Loose soil, carried sediment and cumulative exchange are distinct stocks.
inline void hydraulicSolve(const Op &o,const GridMetric &metric,const Grid *hard,double amount) {
    const auto size=o.out.size();
    const int field=int(o.num("field"));
    const auto rain=o.get("rain"),channels=o.get("water"),stock=o.get("soil");
    for(auto grid:{rain,channels,stock})if(grid && grid->size()!=size) {
        o.error="流水侵蚀输入尺寸不符";return;
    }
    const int duration=std::clamp(int(o.num("iterations",4)),0,32);
    const double strength=unit(o.num("strength",.45));
    const double retention=unit(o.num("depositRate",.25));
    const double travel=std::max(0.,o.num("pathLength",24));
    const double rise=metric.scale.rise;
    const double area=metric.scale.dx*metric.scale.dz;
    const double pitch=std::sqrt(area);
    const double carryLength=std::max(1.,travel/pitch);
    const double extent=std::min((o.w-1)*metric.scale.dx,(o.h-1)*metric.scale.dz);
    const double feature=std::clamp(o.num("featureScale",24),0.,extent*.25);
    const double span=std::max(0.,(feature-4.*pitch)/pitch);
    // Fade the sheet across the first resolved cell. Don't enable new
    // optical neighbours until their weight is representable on a float grid.
    const auto coverage=[](double x) {
        constexpr double eps=std::numeric_limits<float>::epsilon();
        return std::max(0.,(ease(ease(x))-eps)/(1.-eps));
    };
    // Ease the nearest percentage point. Taper that interval to zero
    // at each other closed face so its existing no-sheet solve stays exact.
    const auto support=[&](double value,double other) {
        const double width=std::min(.01,std::sqrt(std::min(span,other)));
        return value>=width?1.:coverage(value/width);
    };
    const double carry=support(amount,1.-retention),mobile=support(1.-retention,amount);
    const double transport=amount*carry;
    const double settling=std::lerp(1.,retention,mobile);
    const double sheet=field!=1 && strength>0 && duration>0 && amount>0 && retention<1?
        coverage(span)*carry*mobile:0.;
    const bool sheets=sheet>0.;
    // Settling is a fraction per trip. Compose the survival fraction
    // along each physical segment, including diagonals on stretched maps.
    const auto segment=[&](double length) {
        // Fade survival after taking the root. Applying the fade inside
        // pow makes a long trip unload abruptly at full retention.
        return length<travel?1.-mobile*std::pow(1.-retention,length/travel):settling;
    };

    // At high resolution a sheet crosses more cells per trip. Normalize
    // the routed area per unit width by the narrowest resolved rill.
    const double footprint=pitch/std::max(pitch,feature/16.);
    const bool diagnostic=field!=0 && field!=4;
    const double rockRate=1.-unit(o.num("bedStrength",.75));
    const double sheetTravel=std::lerp(std::sqrt(carryLength),carryLength,.55*unit(2.*strength-1.));
    const double travelFactor=std::lerp(carryLength,sheetTravel,sheet);
    // Routing needs four grids, sediment, backfill space and soil.
    // Once the basin is freed, sheet routing uses six scratch grids.
    // Soil, runoff history, the diagnostic and a visual mask factor
    // bring the maximum to ten grids.
    if(!o.room((7+2*int(sheets)+int(diagnostic))*size*sizeof(float)))return;
    o.out=*o.src;
    Grid soil(size,float(std::max(0.,o.num("soilDepth"))/rise));
    if(stock)for(size_t k=0;k<size;++k) {
        if((k&8191)==0 && o.stop.load())return;
        soil[k]*=float(unit((*stock)[k]));
    }
    Grid process(diagnostic?size:0);
    Drainage basin;
    Grid waterFlux;
    for(int pass=0;pass<duration;++pass) {
        if(o.stop.load())return;
        parcels(o,metric,soil,process,rain,channels,hard,pass,transport,settling);
        if(o.stop.load() || !bedOrder(o,metric,basin))return;
        // Replace dependency counts with cell runoff in area units.
        for(int k=0;k<int(size);++k) {
            if((k&8191)==0 && o.stop.load())return;
            const double local=unit(readAt(rain,k,channels?0.:1.))*metric.weight(k);
            basin.flow[k]=float(local+4.*unit(readAt(channels,k)));
        }
        Grid suspended(size),freeSpace(size);
        if(sheets && !pass)waterFlux.resize(size);
        bool spilled=false;
        for(size_t pos=size;pos-->0;) {
            if((pos&8191)==0 && o.stop.load())return;
            const int k=basin.order[pos];
            const Runoff flow(metric,basin,o.mask,k);
            const double local=metric.weight(k);
            const double discharge=basin.flow[k];
            flow.spread(basin.flow,discharge);
            if(!waterFlux.empty())waterFlux[k]+=float(std::log1p(discharge*footprint)*.5/duration);
            const double q=discharge*area;
            const double gradient=flow.grade*rise;
            const double deposit=flow.count?segment(flow.length):settling;
            const double fall=flow.grade*flow.length;
            const double mask=unit(readAt(o.mask,k,1));
            const double speed=gradient/std::sqrt(1.+gradient*gradient);
            const double capacity=strength*std::sqrt(q)*speed/rise*travelFactor;
            const double load=suspended[k]/local;
            const double demand=std::max(0.,capacity-load)*mask;
            const double limit=std::min(demand,fall*strength);
            const double loose=std::min(limit,double(soil[k]));
            const double scour=loose+(limit-loose)*(1.-unit(readAt(hard,k)))*rockRate;
            const double available=load+scour;
            const double still=std::max(0.,available-capacity);
            // Sediment surviving an outlet is exported. A closed pit catches
            // sediment according to settling, with excess able to overflow.
            const double requested=mask*deposit*(still+(available-still)*(1.-transport));
            // Refill the cut plus at most one pitch of new relief.
            // The original bed elevations are needed again on backfill.
            const double room=scour+mask*pitch/rise;
            const double placed=std::min(requested,room);
            if(!flow.count && placed<requested)spilled=true;
            freeSpace[k]=float((room-placed)*local);
            const double carried=std::max(0.,available-placed);
            soil[k]=float(soil[k]-loose+placed);
            o.out[k]+=float(placed-scour);
            flow.spread(suspended,carried*local);
            basin.flow[k]=float((flow.count?carried:requested-placed)*local);
            if(field==1)process[k]=float(unit(std::log1p(q/area)/std::log1p(double(size))));
            if(field==2 || field==6)process[k]+=float(scour);
            if(field==3 || field==7)process[k]+=float(placed);
            if(field==5)process[k]+=float(scour-loose);
        }
        // When an outlet cannot hold the retained sediment, assign its
        // excess to tributaries in proportion to what they delivered.
        // Each cell can always take back its own cut. The parent fraction
        // replaces the incoming load once all children have routed.
        if(!spilled)continue;
        for(size_t pos=0;pos<size;++pos) {
            if((pos&8191)==0 && o.stop.load())return;
            const int k=basin.order[pos];
            const Runoff flow(metric,basin,o.mask,k);
            const double incoming=suspended[k];
            const double excess=basin.flow[k]*flow.excess(suspended);
            const double stored=std::min(excess,double(freeSpace[k]));
            suspended[k]=incoming>0?float(unit((excess-stored)/incoming)):0.f;
            const float depth=float(stored/metric.weight(k));
            soil[k]+=depth;
            o.out[k]+=depth;
            if(field==3 || field==7)process[k]+=depth;
        }
    }
    basin={};
    Grid maskFactor;
    if(sheets) {
        sheetWash(o,metric,hard,soil,process,duration,feature,waterFlux,footprint,maskFactor,sheet,amount);
        if(o.stop.load())return;
        reworkSediment(o,metric,soil,process,waterFlux,feature,transport*sheet,strength,duration);
    }
    if(o.stop.load())return;
    if(field==6 || field==7) {
        const double sensitivity=std::clamp(o.num("maskStrength",1),0.,16.);
        const double reference=std::max(pitch,feature)/rise;
        // Saturation belongs only to the optical fields. Physical
        // excavation and sediment remain linear throughout the solve.
        const double cover=std::max(0.,o.num("soilDepth"));
        const auto stockMap=o.get("soil");
        const double gain=field==6?.51/std::max(.55,strength):
            1.22*std::lerp(1.,.58,ease((strength-.5)/.4));
        // A shoulder stripped at the width of the feature remains exposed
        // even when runoff has left it behind. Measure that relief before
        // converting accumulated material to a visual mask.
        const double sheetWeight=unit(2.*(1.-strength));
        Grid shoulders;
        if(field==6 && sheets) {
            const int rx=std::max(1,int(std::round(.6*feature/metric.scale.dx)));
            const int rz=std::max(1,int(std::round(.6*feature/metric.scale.dz)));
            shoulders.resize(size);
            smoothCatchment(o,*o.src,soil,rx,true);
            if(o.stop.load())return;
            smoothCatchment(o,soil,shoulders,rz,false);
            if(o.stop.load())return;
        }
        bands(o.w,o.h,[&](int begin,int end){
            for(int z=begin;z<end && !o.stop.load();++z)for(int x=0;x<o.w;++x) {
                const int k=z*o.w+x;
                double signal=process[k]*sensitivity/reference;
                const double direct=signal;
                if(!waterFlux.empty()) {
                    double supply=waterFlux[k],weight=1.;
                    metric.adjacent(x,z,[&](int j,double length){
                        if(readAt(o.mask,j,1)<=0)return;
                        const double w=.5*area/(length*length);
                        supply+=waterFlux[j]*w;
                        weight+=w;
                    });
                    supply/=weight;
                    // High-intensity storms abrade the whole bed. In a
                    // lighter storm, emphasize concentrated stream paths.
                    const double activity=field==6?std::lerp(.5+.4*std::min(3.,supply),1.,strength):
                                                 std::lerp(.08+.18*std::min(12.,sq(supply)),1.,sq(strength));
                    const double focus=crossSlope(o,metric,x,z);
                    const double response=field==6?.32*(1.-strength)*footprint:.7*footprint;
                    const double localBowl=(o.at(x+1,z)+o.at(x-1,z)+o.at(x,z+1)+o.at(x,z-1)-4.*(*o.src)[k])*rise/pitch;
                    const double slope=field==6?focus:std::lerp(focus,.5*localBowl,.6);
                    const double ramp=std::clamp(1.+2.*response*slope,.1,2.5);
                    signal*=activity*ramp;
                    const double gx=(o.at(x+1,z)-o.at(x-1,z))*rise/(2.*metric.scale.dx);
                    const double gz=(o.at(x,z+1)-o.at(x,z-1))*rise/(2.*metric.scale.dz);
                    if(field==6) {
                        const double incision=std::max(0.,double((*o.src)[k]-o.out[k]));
                        signal=std::lerp(signal,incision*sensitivity/reference,.3*strength);
                        const double grade=std::sqrt(gx*gx+gz*gz);
                        const double relief=((*o.src)[k]-shoulders[k])/reference;
                        signal*=std::clamp(1.+std::lerp(1.2,3.,sheetWeight)*relief,.4,1.8);
                        signal*=std::clamp(1.+.3*sheetWeight*(grade-.6),.5,1.6);
                        signal*=std::clamp(1.-.18*sheetWeight*localBowl,.5,1.5);
                        // A thin cover leaves sharp shoulders exposed. The
                        // four-face height residual vanishes on a plane.
                        const double exposed=unit(1.-cover*unit(readAt(stockMap,k,1))/pitch);
                        signal*=1.-.5*exposed*unit(2.*strength-1.)*std::clamp(localBowl,-1.,1.);
                    }
                    // Deposition on slow, sheltered valley floors remains
                    // visible. Thin exchanges on steep rock wash through.
                    if(field==7) {
                        const double settlingZone=1./(1.+4.*footprint*footprint*(gx*gx+gz*gz));
                        signal*=std::lerp(.18+1.35*settlingZone,1.,sq(strength));
                    }
                    if(!maskFactor.empty())signal*=maskFactor[k];
                    if(field==7) {
                        // Optical deposits depend on contact with water,
                        // even where the next pass cut back into the bed.
                        const double concentration=std::log1p(std::max(0.,double(waterFlux[k])));
                        const double retained=unit(.5+focus);
                        const double response=std::clamp(.83+.22*concentration+.10*retained,.75,1.22);
                        signal*=std::lerp(1.,response,unit(2.*strength-1.));
                    }
                    signal=std::lerp(direct,signal,sheet);
                }
                // Raw exchange remains available in fields 2 and 3. Only
                // the visual response is clipped and area sampled.
                const double depth=std::max(0.,signal*gain);
                // A second layer covers less new area than the first.
                soil[k]=float(field==7?std::lerp(unit(depth),-std::expm1(-depth),sheet):unit(depth));
            }
        });
        // Area sample the cell and the four faces. Symmetric exchange
        // with active neighbours alone preserves support even on cutouts.
        bands(o.w,o.h,[&](int begin,int end) {
            for(int z=begin;z<end && !o.stop.load();++z)for(int x=0;x<o.w;++x) {
                const int k=z*o.w+x;
                const double centre=soil[k];
                if(centre==0) {process[k]=0;continue;}
                const auto sample=[&](int j){return soil[j]>0?soil[j]:centre;};
                const double pairX=sample(k-int(x>0))+sample(k+int(x+1<o.w));
                const double pairZ=sample(k-int(z>0)*o.w)+sample(k+int(z+1<o.h)*o.w);
                process[k]=float(.5*centre+.125*(pairX+pairZ));
            }
        });
    }
    if(field==4)o.out.swap(soil);
    else if(diagnostic)o.out.swap(process);
}

inline void hydraulic(const Op &o,const GridMetric &metric,const Grid *hard) {
    const double transport=unit(o.num("transport",1));
    const double settling=unit(o.num("depositRate",.25));
    const double pitch=std::sqrt(metric.scale.dx*metric.scale.dz);
    const double extent=std::min((o.w-1)*metric.scale.dx,(o.h-1)*metric.scale.dz);
    const double feature=std::clamp(o.num("featureScale",24),0.,extent*.25);
    // At very small displacements even a rounding error can flip the
    // drainage of a catchment. Interpolate two fully routed states near
    // the closed end, with identical weights for soil, exchange and bed.
    const double width=.01*ease((feature-4.*pitch)/pitch)*ease((1.-settling)*100.);
    if(transport<=0 || transport>=width || o.num("strength",.45)<=0 || o.num("iterations",4)<1) {
        hydraulicSolve(o,metric,hard,transport);
        return;
    }
    hydraulicSolve(o,metric,hard,0.);
    if(o.stop.load() || !o.error.isEmpty())return;
    const auto bytes=o.out.size()*sizeof(float);
    if(!o.room(bytes))return;
    Grid first(o.out.size());
    first.swap(o.out);
    Op followup=o;
    followup.available-=bytes;
    hydraulicSolve(followup,metric,hard,width);
    if(o.stop.load() || !o.error.isEmpty())return;
    const double fraction=ease(transport/width);
    for(size_t k=0;k<first.size();++k) {
        if((k&8191)==0 && o.stop.load())return;
        o.out[k]=float(std::lerp(double(first[k]),double(o.out[k]),fraction));
    }
}
}
inline bool erodeWorld(const QString &op,const Op &o,SnowScale scale) {
    if(op!="weather" && op!="erode" && op!="flow")return false;
    if(o.stop.load())return true;
    if(!o.src || o.w<1 || o.h<1 || o.src->size()!=size_t(o.w)*o.h || o.out.size()!=o.src->size() ||
       !(scale.dx>0) || !(scale.dz>0)) {
        o.error="自然模拟需要有效高度输入和采样格距";
        return true;
    }
    if(op=="flow")return natural::catchment(o,scale);
    if(!(scale.rise>0))scale.rise=1;
    const auto hard=o.get("hardness");
    if((hard && hard->size()!=o.src->size()) || (o.mask && o.mask->size()!=o.src->size())) {
        o.error="自然模拟输入尺寸不符";
        return true;
    }
    const natural::GridMetric metric(o.w,o.h,scale);
    if(op=="weather")natural::weather(o,metric,hard);
    else if(o.num("alluvial")>0)natural::alluvialSolve(o,metric,hard,o.num("alluvial")==2);
    else natural::hydraulic(o,metric,hard);
    return true;
}
}
