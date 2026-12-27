#include "TerrainGenerators.h"
#include <array>
#include <bit>
#include <limits>
#include <unordered_map>

namespace wb::terrain {
namespace {
using generator::Extent;

double profile(double x,int shape) {
    const double t=unit(x);
    switch(shape) {
    case 1:return t;
    case 2:return t*t;
    case 3:return t*(2-t);
    case 4:return std::sqrt(t*(2-t));
    default:return ease(t);
    }
}

struct Segment {
    double x,z,dx,dz,inv;
};
struct Shape {
    int kind,mode,falloff;
    double rise,opacity,inside,outside,rough,width,cx=0,cz=0,rx=0,rz=0,c,s;
    std::vector<Segment> edges;
    std::vector<QPointF> vertices;
    std::vector<double> heights;
    Shape(QJsonObject a,const Extent &extent,double tolerance,int globalProfile) {
        auto n=[&](const char *k,double d=0.){return a.value(k).toDouble(d);};
        kind=a.value("kind").toInt(0);mode=int(n("operation"));falloff=int(n("profile",globalProfile));
        rise=n("height",1);opacity=unit(n("opacity",1));
        inside=unit(n("inside",.02));outside=unit(n("outside",.02));
        rough=unit(n("rough"));width=unit(n("width",.04));
        const double angle=n("angle")*turn/360;
        c=std::cos(angle);s=std::sin(angle);
        bool varying=false;
        for(auto v:a["points"].toArray()) {
            const auto key="height"+QString::number(vertices.size());
            varying|=a.contains(key);
            vertices.push_back(extent.project(v.toArray()));
            heights.push_back(a.value(key).toDouble(rise));
        }
        if(!varying)heights.clear();
        if(kind>=3) {
            const QPointF mid=(vertices[0]+vertices[1])*.5;
            cx=mid.x();cz=mid.y();
            rx=std::abs(vertices[0].x()-cx);rz=std::abs(vertices[0].y()-cz);
            return;
        }
        auto path=kind==1?generator::curve(vertices,true,tolerance):vertices;
        if(kind==0)path.push_back(path.front());
        for(size_t i=1;i<path.size();++i) {
            const auto &a=path[i-1];
            const auto v=path[i]-a;
            const double d=QPointF::dotProduct(v,v);
            if(d>1e-16)edges.push_back({a.x(),a.y(),v.x(),v.y(),1/d});
        }
    }
    double elevation(double x,double z) const {
        if(heights.empty())return rise;
        double value=0,total=0;
        for(size_t i=0;i<vertices.size();++i) {
            double d=sq(vertices[i].x()-x)+sq(vertices[i].y()-z);
            if(d<1.e-16)return heights[i];
            const double weight=1./(d*d);
            total+=weight;
            value+=heights[i]*weight;
        }
        return value/total;
    }
    double distance(double u,double v) const {
        if(kind==3)return std::max(rx,rz)-std::sqrt(sq(u-cx)+sq(v-cz));
        if(kind==4) {
            const double x=std::abs((u-cx)*c+(v-cz)*s)-rx,z=std::abs((v-cz)*c-(u-cx)*s)-rz;
            return -std::sqrt(sq(std::max(0.,x))+sq(std::max(0.,z)))-std::min(0.,std::max(x,z));
        }
        double best=4.;bool in=false;
        for(const auto &e:edges) {
            const double x=u-e.x,z=v-e.z;
            if((z>=0)!=(z>=e.dz) && x<e.dx*z/e.dz)in=!in;
            const double t=unit((x*e.dx+z*e.dz)*e.inv);
            best=std::min(best,sq(x-e.dx*t)+sq(z-e.dz*t));
        }
        return kind==2?width-std::sqrt(best):(in?1:-1)*std::sqrt(best);
    }
};

// Seed distances from the actual zero-set of the composed layout. Sweep the
// upwind eikonal equation in each diagonal order with independent X/Z pitch.
void redistance(const Op &o,const Extent &extent) {
    if(!o.room(o.out.size()*sizeof(float)))return;
    const double dx=o.dx/extent.span,dz=o.dz/extent.span;
    const double ax=1/sq(dx),az=1/sq(dz),den=ax+az;
    Grid d(o.out.size(),4.f);
    bool seeded=false;
    for(int z=0;z<o.h;++z) {
        if(o.stop.load())return;
        for(int x=0;x<o.w;++x) {
            const int k=z*o.w+x;
            auto edge=[&](int i,double step) {
                const double a=o.out[k],b=o.out[i];
                if((a>=0)==(b>=0))return;
                seeded=true;
                const double t=a/(a-b);
                d[k]=std::min(d[k],float(step*t));
                d[i]=std::min(d[i],float(step*(1-t)));
            };
            if(x>0)edge(k-1,dx);
            if(z>0)edge(k-o.w,dz);
        }
    }
    if(!seeded)return;
    for(int vz:{1,-1})for(int vx:{1,-1})
        for(int z=vz>0?0:o.h-1;z>=0&&z<o.h;z+=vz) {
            if(o.stop.load())return;
            for(int x=vx>0?0:o.w-1;x>=0&&x<o.w;x+=vx) {
                const int k=z*o.w+x;
                const double a=std::min(x?d[k-1]:4.f,x+1<o.w?d[k+1]:4.f);
                const double b=std::min(z?d[k-o.w]:4.f,z+1<o.h?d[k+o.w]:4.f);
                double t=std::min(a+dx,b+dz);
                if(t>std::max(a,b))t=(ax*a+az*b+std::sqrt(std::max(0.,den-ax*az*sq(a-b))))/den;
                d[k]=std::min(d[k],float(t));
            }
        }
    for(size_t k=0;k<d.size();++k) {
        if(!(k%65536)&&o.stop.load())return;
        o.out[k]=o.out[k]<0?-d[k]:d[k];
    }
}

void layout(const Op &o,const Extent &extent,unsigned seed,int field,double scale) {
    const int group=int(o.num("group")),falloff=int(o.num("profile"));
    const double tolerance=std::min(o.dx,o.dz)/extent.span*.25;
    std::vector<Shape> shapes;
    bool rough=false;
    for(auto v:o.params.value("shapes").toArray()) {
        const auto object=v.toObject();
        if(group && object["group"].toInt()!=group)continue;
        shapes.emplace_back(object,extent,tolerance,falloff);
        rough|=shapes.back().rough>0;
    }
    const bool invert=o.num("invert")!=0;
    const auto *uMap=o.get?o.get("u"):nullptr,*vMap=o.get?o.get("v"):nullptr;
    const double clip=unit(o.num("softClip"))*.5,background=o.num("background");
    o.map([&](int k,int x,int z,double u,double v,double){
        const auto pos=extent.project(readAt(uMap,k,u),readAt(vMap,k,v));
        double d=-4,value=0,alpha=0;
        double breakup=0;
        if(rough) {
            const double a=x*o.dx/scale,b=z*o.dz/scale;
            breakup=(perlin2D(a,b,seed)-.5)*1.5+(perlin2D(2*a,2*b,seed+1)-.5)*.5;
        }
        for(const auto &f:shapes) {
            if(!f.opacity)continue;
            const double sd=f.distance(pos.x(),pos.y())+f.rough*breakup;
            const double range=f.inside+f.outside;
            const double weight=f.opacity*(range>0?profile((sd+f.outside)/range,f.falloff):double(sd>=0));
            const double h=f.elevation(pos.x(),pos.y());
            switch(f.mode) {
            case 1:d=std::min(d,-sd);alpha*=1-weight;value*=1-weight;break;
            case 2:d=std::min(d,sd);alpha=std::min(alpha,weight);value=std::min(value,weight*h);break;
            case 3:d=std::max(d,sd);alpha=std::lerp(alpha,1.,weight);value=std::lerp(value,h,weight);break;
            case 4:d=std::max(d,sd);alpha=unit(alpha+weight);value+=weight*h;break;
            case 5:d=std::min(d,-sd);alpha=unit(alpha-weight);value-=weight*h;break;
            default:d=std::max(d,sd);alpha=std::max(alpha,weight);value=std::max(value,weight*h);break;
            }
        }
        if(field==1)return alpha;
        if(field==2)return 1-alpha;
        if(field==3)return d;
        if(field==4)return 1-ease(std::abs(d)/std::max(.01,tolerance*4));
        value+=(1-alpha)*readAt(o.src,k,background);
        if(invert)value=1-value;
        if(clip>0) {
            if(value<clip)value=clip*std::exp((value-clip)/clip);
            else if(value>1-clip)value=1-clip*std::exp((1-value-clip)/clip);
        }
        return value;
    },false);
    if(field==3 && (rough||shapes.size()>1||uMap||vMap) && !o.stop.load())redistance(o,extent);
}

struct Cell {
    std::array<double,4> d{100,100,100,100};
    double id=0;
};
Cell cells(double x,double z,unsigned seed,double jitter,int metric,int neighbors=2) {
    const int a=int(std::floor(x)),b=int(std::floor(z));
    Cell hit;
    for(int r=1;r<=4;++r) {
        // Unseen features are in the next square shell. Its nearest face
        // bounds all three distance metrics, including the F4 search.
        if(r>1 && hit.d[neighbors-1]<r-1+std::min({x-a,1-(x-a),z-b,1-(z-b)}))break;
        for(int j=b-r;j<=b+r;++j)for(int i=a-r;i<=a+r;++i) {
            if(r>1 && std::abs(i-a)<r && std::abs(j-b)<r)continue;
            const double dx=std::abs(i+.5+(randomAt(i,j,seed)-.5)*jitter-x);
            const double dz=std::abs(j+.5+(randomAt(i,j,seed+443)-.5)*jitter-z);
            const double distance=metric==1?dx+dz:metric==2?std::max(dx,dz):std::sqrt(dx*dx+dz*dz);
            if(distance>=hit.d[neighbors-1])continue;
            int k=neighbors-1;
            while(k && distance<hit.d[k-1]){hit.d[k]=hit.d[k-1];--k;}
            hit.d[k]=distance;
            if(!k)hit.id=randomAt(i,j,seed+7349);
        }
    }
    return hit;
}

void cellular(const Op &o,unsigned seed,int field,double scale) {
    const int metric=std::clamp(int(o.num("metric")),0,2);
    int levels=field==3?1:std::clamp(int(o.num("octaves",1)),1,8);
    const double jitter=unit(o.num("jitter",1)),gain=unit(o.num("persistence",.5));
    if(field>=0 && field<3 && o.out.size()>=65536) {
        const int rows=std::max(1,(524288/levels)/o.w);
        bool success=true;
        for(int z=0;z<o.h && success;z+=rows) {
            if(o.stop.load())return;
            const PerlinStrip strip{0,z,o.w,std::min(o.h-z,rows),float(o.dx),float(o.dz),
                float(1/scale),2.f,float(gain),seed,uint32_t(levels)};
            success=computeVoronoi(strip,float(jitter),metric,field,o.out.data()+size_t(z)*o.w);
        }
        if(success)return;
    }
    o.map([&](int,int x,int z,double,double,double) {
        double sum=0,total=0,g=1,f=1./scale;
        for(int j=0;j<levels;++j) {
            const auto a=cells(x*o.dx*f,z*o.dz*f,seed+j*7919u,jitter,metric,
                               field==4||field==5?4:2);
            double value=a.d[1]-a.d[0];
            switch(field) {
            case 0:value=a.d[0];break;
            case 1:value=a.d[1];break;
            case 3:return a.id;
            case 4:value=a.d[2];break;
            case 5:value=a.d[3];break;
            case 6:value=a.d[1]>0?a.d[0]/a.d[1]:0;break;
            }
            sum+=g*value;total+=g;g*=gain;f*=2;
        }
        return sum/total;
    });
}

struct LatticePoint {
    int i,j;
    double x,z,margin;
    uint64_t key() const {return (uint64_t(uint32_t(j))<<32)|uint32_t(i);}
};
struct Summary {
    double sum=0;
    float lo=std::numeric_limits<float>::max(),hi=std::numeric_limits<float>::lowest();
    size_t count=0,offset=0;
};

// Bounded cancellation latency for a single cell spanning millions of
// samples. Each pass resolves one byte of the ordered IEEE-754 key.
float largeOrderStatistic(const Op &o,Grid::const_iterator first,Grid::const_iterator last,size_t rank) {
    uint32_t prefix=0,mask=0;
    for(int shift=24;shift>=0;shift-=8) {
        std::array<size_t,256> histogram{};
        for(auto it=first;it!=last;++it) {
            if(!((it-first)%16384)&&o.stop.load())return 0;
            const auto bits=std::bit_cast<uint32_t>(*it);
            const auto code=bits&0x80000000u?~bits:bits^0x80000000u;
            if((code&mask)==prefix)++histogram[(code>>shift)&255u];
        }
        for(uint32_t b=0;b<256;++b) {
            if(rank<histogram[b]) {prefix|=b<<shift;break;}
            rank-=histogram[b];
        }
        mask|=255u<<shift;
    }
    return std::bit_cast<float>(prefix&0x80000000u?prefix^0x80000000u:~prefix);
}

// Each pixel belongs to exactly one cell. Build statistics in lookup order
// so strip boundaries and thread count cannot perturb the cell mean.
void crystal(const Op &o,const Extent &extent) {
    const double size=std::clamp(o.num("cellSize",26),.125,4096.);
    const double a=o.num("direction")*turn/360, c=std::cos(a),s=std::sin(a);
    const bool hex=!o.num("grid");
    const int steps=std::clamp(int(o.num("steps")),0,4096),field=int(o.num("field"));
    const int statistic=std::clamp(int(o.num("statistic",1)),0,5);
    const double gap=unit(o.num("gap"))*.5,bevel=unit(o.num("bevel"))*.5;
    const double variation=o.num("variation"),cut=o.num("cut");
    const unsigned seed=unsigned(int(o.num("seed")));
    auto input=o.get?o.get("sample"):nullptr;
    if(!input)input=o.src;
    const auto shiftX=o.get?o.get("dx"):nullptr,shiftZ=o.get?o.get("dz"):nullptr;
    const auto cell=[&](int k,int col,int row)->LatticePoint {
        constexpr double h=.8660254037844386;
        const double u=(col*o.dx-extent.width*.5)/size+std::clamp(readAt(shiftX,k),-1.,1.);
        const double v=(row*o.dz-extent.depth*.5)/size+std::clamp(readAt(shiftZ,k),-1.,1.);
        const double x=c*u+s*v,z=c*v-s*u;
        int j=int(std::round(hex?z/h:z)),i=int(std::round(x-(hex?(j&1)*.5:0)));
        double px=i+(hex?(j&1)*.5:0.),pz=hex?j*h:j;
        if(hex) {
            const int r=j+(z>pz?1:-1),q=int(std::round(x-(r&1)*.5));
            const double bx=q+(r&1)*.5,bz=r*h;
            if(sq(x-bx)+sq(z-bz)<sq(x-px)+sq(z-pz)) {px=bx;pz=bz;i=q;j=r;}
        }
        const double dx=std::abs(x-px),dz=std::abs(z-pz);
        const double margin=.5-std::max(dx,hex?.5*dx+h*dz:dz);
        return {i,j,px,pz,margin};
    };
    const bool aggregate=field==0 && statistic && input;
    const bool quantile=statistic>=4;
    const double rank=statistic==4?.5:unit(o.num("percentile",.9));
    std::unordered_map<uint64_t,Summary> summary;
    if(aggregate) {
        const size_t extra=quantile?sizeof(float)*o.out.size():0;
        constexpr size_t perCell=sizeof(Summary)+96;
        if(!o.room(extra+perCell))return;
        for(int z=0;z<o.h;++z) {
            if(o.stop.load())return;
            for(int x=0;x<o.w;++x) {
                const int k=z*o.w+x;
                const auto key=cell(k,x,z).key();
                auto &stat=summary[key];
                if(!stat.count && !o.room(extra+perCell*summary.size()))return;
                const float value=(*input)[k];
                stat.sum+=value;
                stat.lo=std::min(stat.lo,value);
                stat.hi=std::max(stat.hi,value);
                ++stat.count;
            }
        }
        if(quantile) {
            Grid ordered(o.out.size());
            size_t base=0;
            for(auto &[key,stat]:summary) {
                if(o.stop.load())return;
                stat.offset=base;
                base+=stat.count;
                stat.count=0;
            }
            for(int z=0;z<o.h;++z) {
                if(o.stop.load())return;
                for(int x=0;x<o.w;++x) {
                    const int k=z*o.w+x;
                    auto &stat=summary.at(cell(k,x,z).key());
                    ordered[stat.offset+stat.count++]=(*input)[k];
                }
            }
            for(auto &[key,stat]:summary) {
                if(o.stop.load())return;
                auto first=ordered.begin()+stat.offset,last=first+stat.count;
                const double pos=rank*(stat.count-1);
                if(stat.count>65536) {
                    const double lower=largeOrderStatistic(o,first,last,size_t(pos));
                    if(o.stop.load())return;
                    const double upper=pos>size_t(pos)?largeOrderStatistic(o,first,last,size_t(pos)+1):lower;
                    stat.sum=std::lerp(lower,upper,pos-size_t(pos));
                    continue;
                }
                auto pivot=first+size_t(pos);
                std::nth_element(first,pivot,last);
                const double upper=pos>size_t(pos)?*std::min_element(pivot+1,last):*pivot;
                stat.sum=std::lerp(double(*pivot),upper,pos-size_t(pos));
            }
        }
    }
    const auto &table=summary;
    o.map([&](int k,int x,int z,double,double,double) {
        const auto point=cell(k,x,z);
        const double top=bevel>0?ease((point.margin-gap)/bevel):double(point.margin>=gap);
        const double id=randomAt(point.i,point.j,seed);
        if(field==1)return id;
        if(field==2)return 1-top;
        if(field==3)return top;
        double base=0;
        if(aggregate) {
            const auto &stat=table.at(point.key());
            base=statistic==2?stat.lo:statistic==3?stat.hi:quantile?stat.sum:stat.sum/stat.count;
        } else {
            base=o.sample(input,.5+size*(c*point.x-s*point.z)/extent.width,
                                .5+size*(s*point.x+c*point.z)/extent.depth);
        }
        if(steps>0)base=std::round(base*steps)/steps;
        return base+variation*(2*id-1)-cut*(1-top);
    },field!=1);
}
}

bool landforms(const QString &type,const Op &o) {
    const auto seed=unsigned(int(o.num("seed")));
    const double scale=std::clamp(o.num("scale",64),1.,4096.);
    const int field=int(o.num("field"));
    const Extent extent(o);
    if(type=="shapes")layout(o,extent,seed,field,scale);
    else if(type=="shelf") {
        const double sea=o.sea+o.num("seaOffset"),rise=o.num("landRise"),shelf=o.num("shelfDepth"),deep=o.num("oceanDepth");
        const double w=std::max(1e-6,o.num("shelfWidth")),s=std::max(1e-6,o.num("slopeWidth")),l=std::max(1e-6,o.num("landWidth"));
        if(o.rise==0) {o.error="大陆架需要非零高度范围";return true;}
        o.map([&](int,int,int,double,double,double d) {
            const double y=d>=0?rise*ease(d/l):d>=-w?-shelf*ease(-d/w):-std::lerp(shelf,deep,ease((-d-w)/s));
            return (sea+y-o.low)/o.rise;
        });
    } else if(type=="crystallize")crystal(o,extent);
    else if(type=="voronoi")cellular(o,seed,field,scale);
    else if(type=="linear_gradient") {
        const auto pts=o.params.value("points").toArray();
        const auto start=extent.project(pts.at(0).toArray());
        const auto axis=extent.project(pts.at(1).toArray())-start;
        const double length2=QPointF::dotProduct(axis,axis);
        if(length2==0) {o.error="线性渐变起点与终点不能相同";return true;}
        const double m=o.num("repeat",1)/length2;
        const int boundary=int(o.num("boundary")),shape=int(o.num("profile"));
        auto width=o.get?o.get("width"):nullptr,guide=o.get?o.get("guide"):nullptr;
        o.map([&](int k,int,int,double u,double v,double){
            const double scale=std::max(.0001,readAt(width,k,1));
            const double d=Op::wrap(QPointF::dotProduct(extent.project(u,v)-start,axis)*m/scale,boundary);
            const double t=profile(d,shape==0?1:shape==1?0:shape);
            return guide?unit(o.sample(guide,t,.5)):t;
        });
    } else {
        enum Kind { Ring,Volcano,Craters,Dunes,Fault,Ranges,Islands };
        static const QStringList ids{"ring","volcano","craters","dunes","fault","ranges","islands"};
        const int kind=int(ids.indexOf(type));if(kind<0)return false;
        const double amp=o.num("amplitude",.85),warp=std::clamp(o.num("warp"),-512.,512.)/extent.span;
        const double freq=extent.span/scale;
        const double radius=std::clamp(o.num("radius"),.001,2.),cx=unit(o.num("centerX",.5)),cz=unit(o.num("centerZ",.5));
        const double angle=o.num("direction")*turn/360,c=std::cos(angle),s=std::sin(angle);
        const double rx=std::max(.0001,o.num("radiusX")),rz=std::max(.0001,o.num("radiusZ"));
        const double ring=unit(o.num("ring")),power=std::clamp(o.num("exponent",1),.01,32.);
        const double innerPower=std::clamp(o.num("innerPower",1),.01,32.);
        const int repeat=std::clamp(int(o.num("repeat",1)),1,256);
        const double mouth=std::clamp(o.num("mouth"),.01,.95),rim=o.num("rim"),skew=std::clamp(o.num("skew"),.01,.99);
        const double soft=std::max(.001,o.num("softness"));
        const bool rift=o.num("rift")!=0;
        o.map([&](int,int,int,double u,double v,double) {
            const auto p=extent.project(u-cx,v-cz);
            double x=p.x()*c+p.y()*s,z=p.y()*c-p.x()*s;
            if(kind==Ring) {
                const double d=std::sqrt(sq(x/rx)+sq(z/rz));
                if(d>1)return 0.;
                const double r=repeat==1?d:Op::wrap(d*repeat,1);
                const double slope=std::abs(r-ring)/std::max(.001,r<ring?ring:1-ring);
                return std::pow(1-ease(slope),r<ring?innerPower:power);
            }
            const double n=perlin2D(x*6,z*6,seed)-.5;
            const double wobble=warp*(n*2+perlin2D(x*19,z*19,seed+7)-.5);
            z+=wobble;
            if(kind==Volcano) {
                const double d=std::sqrt(x*x+z*z)/radius;
                const double basin=std::lerp(.4,1.,ease(d/mouth));
                const double outer=std::pow(1-unit((d-mouth)/(1-mouth)),1.8);
                return amp*basin*outer+rim*std::exp(-sq((d-mouth)/std::max(.015,.2*mouth)));
            }
            if(kind==Craters) {
                const auto hit=cells(x*freq,z*freq,seed,.9,0);
                const double d=hit.d[0]/(.18+.3*hit.id);
                return .65-amp*.58*(1-ease(d))+rim*std::exp(-sq((d-1)/.18));
            }
            if(kind==Dunes) {
                double t=z*freq+.22*std::sin(x*freq*2);
                t-=std::floor(t);
                return amp*(t<skew?ease(t/skew):ease((1-t)/(1-skew)));
            }
            if(kind==Fault)return amp*ease(.5+((rift?std::abs(z)*freq-.2:z*freq)/soft));
            z+=std::sin(15*x+seed%12)*warp*2;
            if(kind==Ranges) {
                const double t=std::abs(z)/radius;
                const double spur=1-std::abs(std::sin((x+std::abs(z)*.8)*freq*3+2*n));
                return amp*unit((1-ease(t))*(1+.24*n)+.62*spur*(1-ease(t*.65))*ease(t*3.));
            }
            const int nearest=int(std::round(x*freq));
            double height=0;
            for(int i=nearest-1;i<=nearest+1;++i) {
                const double d=std::sqrt(sq(x-i/freq)+sq(z+(randomAt(i,3,seed)-.5)*radius))/
                                    (radius*(.45+.6*randomAt(i,1,seed)));
                height=std::max(height,1-ease(d));
            }
            return amp*height*(.9+.35*n);
        });
    }
    return true;
}
}
