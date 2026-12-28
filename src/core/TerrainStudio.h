#pragma once
#include "TerrainColor.h"
#include <array>
#include <limits>

namespace wb::terrain {
namespace studio_detail {
using Triple=std::array<double,3>;

inline Triple unpack(double value) {
    const QRgb c=rgb(value);
    return {qRed(c)/255.,qGreen(c)/255.,qBlue(c)/255.};
}
inline double pack(const Triple &c) {
    return packed(qRound(unit(c[0])*255),qRound(unit(c[1])*255),qRound(unit(c[2])*255));
}
inline double luma(const Triple &c) {return .2126*c[0]+.7152*c[1]+.0722*c[2];}
inline Triple hsv(const Triple &c) {
    const auto [low,high]=std::minmax_element(c.begin(),c.end());
    const double chroma=*high-*low;
    if(chroma==0)return {0,0,*high};
    double h;
    if(c[0]==*high)h=(c[1]-c[2])/chroma;
    else if(c[1]==*high)h=(c[2]-c[0])/chroma+2;
    else h=(c[0]-c[1])/chroma+4;
    return {h<0?h/6+1:h/6,chroma/(*high),*high};
}
inline Triple fromHsv(double hue,double saturation,double value) {
    auto primary=[&](double phase) {
        double x=std::abs(std::fmod(6*(hue-std::floor(hue))+phase,6.)-3)-1;
        return value*std::lerp(1.,unit(x),unit(saturation));
    };
    return {primary(0),primary(4),primary(2)};
}
inline double transfer(double v,int mode,double gamma) {
    v=unit(v);
    if(mode==0)return v<=.04045?v/12.92:std::pow((v+.055)/1.055,2.4);
    if(mode==1)return v<=.0031308?12.92*v:1.055*std::pow(v,1/2.4)-.055;
    return std::pow(v,mode==2?gamma:1/gamma);
}

// Match equal-valued samples as a group. A single-valued input maps to
// the median of its guide. Signed residuals use their own data range.
constexpr int bins=4097;
inline void distribution(const Op &o,Grid &source,const Grid *guide,double amount) {
    if(amount==0 || o.stop.load())return;
    struct Ranks {
        double lo=std::numeric_limits<double>::max(),hi=-lo;
        std::vector<double> cdf=std::vector<double>(bins);
        int bin(double value) const {
            return hi==lo?0:qRound(unit((value-lo)/(hi-lo))*(bins-1));
        }
        void build(const Grid &g,const std::atomic_bool &stop) {
            for(size_t k=0;k<g.size();++k) {
                if(!(k%16384)&&stop.load())return;
                lo=std::min(lo,double(g[k]));
                hi=std::max(hi,double(g[k]));
            }
            for(size_t k=0;k<g.size();++k) {
                if(!(k%16384)&&stop.load())return;
                ++cdf[bin(g[k])];
            }
            double total=0;
            for(auto &v:cdf) {
                double count=v;
                v=(total+.5*count)/g.size();
                total+=count;
            }
        }
    } from,to;
    from.build(source,o.stop);
    if(guide)to.build(*guide,o.stop);
    if(o.stop.load() || (!guide&&from.hi==from.lo))return;
    int upper=0;
    for(auto &q:from.cdf) {
        if(!guide)continue;
        while(upper<bins-1&&to.cdf[upper]<q)++upper;
        int lower=std::max(0,upper-1);
        const double a=to.cdf[lower],b=to.cdf[upper];
        double coordinate=b==a?upper:lower+unit((q-a)/(b-a));
        q=std::lerp(to.lo,to.hi,coordinate/(bins-1));
    }
    for(size_t k=0;k<source.size();++k) {
        if(!(k%16384)&&o.stop.load())return;
        source[k]=float(std::lerp(double(source[k]),from.cdf[from.bin(source[k])],amount));
    }
}

struct Level {
    int w,h;
    size_t size() const {return size_t(w)*h;}
    Level smaller() const {return {(w+1)/2,(h+1)/2};}
    // Low pass with a symmetric tent. The reduction keeps both endpoints
    // aligned, including even and non-square grids.
    void reduce(const Grid &input,Grid &output,const std::atomic_bool &stop) const {
        const auto low=smaller();
        bands(low.w,low.h,[&](int start,int end) {
            for(int j=start;j<end && !stop.load();++j)for(int i=0;i<low.w;++i) {
                const double x=i*(w-1.)/std::max(1,low.w-1),z=j*(h-1.)/std::max(1,low.h-1);
                double sum=0;
                for(int r=int(z)-1;r<=int(z)+2;++r) {
                    const int row=w*std::clamp(r,0,h-1);
                    double line=0;
                    for(int u=int(x)-1;u<=int(x)+2;++u)
                        line+=(2-std::abs(x-u))*input[row+std::clamp(u,0,w-1)];
                    sum+=(2-std::abs(z-r))*line;
                }
                output[j*low.w+i]=float(sum/16);
            }
        });
    }
    // Uniform cubic B-spline with clamped extension at the outer edge.
    double expand(const Grid &low,int x,int z) const {
        const Level s=smaller();
        auto kernel=[](double t) {
            const double u=1-t;
            return std::array<double,4>{u*u*u,4-6*t*t+3*t*t*t,4-6*u*u+3*u*u*u,t*t*t};
        };
        const double u=x*(s.w-1.)/std::max(1,w-1),v=z*(s.h-1.)/std::max(1,h-1);
        const auto a=kernel(u-int(u)),b=kernel(v-int(v));
        double sum=0;
        for(int j=0;j<4;++j) {
            int row=std::clamp(int(v)+j-1,0,s.h-1)*s.w;
            double line=0;
            for(int i=0;i<4;++i)line+=a[i]*low[row+std::clamp(int(u)+i-1,0,s.w-1)];
            sum+=line*b[j];
        }
        return sum/36;
    }
    size_t scratch(int depth) const {
        if(depth<=0||w<=2||h<=2)return 0;
        Level low=smaller();
        return 3*low.size()+std::max(size(),low.scratch(depth-1));
    }
    void match(const Op &o,const Grid &a,const Grid &b,Grid &result,int depth,double roughness) const {
        if(o.stop.load())return;
        if(depth<=0||w<=2||h<=2) {result=a;return;}
        Level low=smaller();
        Grid baseA(low.size()),baseB(low.size()),corrected(low.size());
        reduce(a,baseA,o.stop);
        reduce(b,baseB,o.stop);
        low.match(o,baseA,baseB,corrected,depth-1,roughness);
        if(o.stop.load())return;
        Grid guide(size());
        bands(w,h,[&](int start,int end) {
            for(int z=start;z<end && !o.stop.load();++z)for(int x=0;x<w;++x) {
                const int i=z*w+x;
                result[i]=float(a[i]-expand(baseA,x,z));
                guide[i]=float(b[i]-expand(baseB,x,z));
            }
        });
        distribution(o,result,&guide,roughness);
        bands(w,h,[&](int start,int end) {
            for(int z=start;z<end && !o.stop.load();++z)for(int x=0;x<w;++x)
                result[z*w+x]+=float(expand(corrected,x,z));
        });
    }
};
inline void mimic(const Op &o) {
    const Grid *reference=o.get("reference");
    const double height=unit(o.num("elevations",.8)),detail=unit(o.num("roughness",.6));
    const int levels=reference && detail>0?std::clamp(int(o.num("layers",4)),0,16):0;
    const Level base{o.w,o.h};
    if(o.src==reference || (height==0&&!levels)){o.out=*o.src;return;}
    if(!o.room(base.scratch(levels)*sizeof(float)+2*bins*sizeof(double)))return;
    if(levels)base.match(o,*o.src,*reference,o.out,levels,detail);
    else o.out=*o.src;
    distribution(o,o.out,reference,height);
    if(o.mask&&!o.stop.load())o.map([&](int i,int,int,double,double,double){return o.out[i];});
}

inline void weightmap(const Op &o,int field) {
    const auto b=o.get("b"),c=o.get("c"),d=o.get("d");
    const int order=int(o.num("favor"));
    const double priority=order==0?0.:unit(o.num("priority",.5));
    const double exclusion=unit(o.num("exclusion"));
    const double power=1+10*exclusion;
    const double hard=unit(4*exclusion-3);
    o.map([&](int k,int,int,double,double,double v) {
        std::array<double,4> w{unit(v),unit(readAt(b,k,c||d?0.:1.-v)),unit(readAt(c,k)),unit(readAt(d,k))};
        const double sum=w[0]+w[1]+w[2]+w[3];
        std::array<int,4> rank{0,1,2,3};
        if(order==3 || order==4)
            std::sort(rank.begin(),rank.end(),[&](int x,int y){return w[x]==w[y]?x<y:w[x]<w[y];});
        if(order==2 || order==4)std::reverse(rank.begin(),rank.end());
        double left=1,total=0;
        int dominant=rank[0];
        for(int i:rank) {
            double claim=std::lerp(w[i]/std::max(1.,sum),w[i],priority);
            double paid=std::min(left,claim);
            left-=paid;
            w[i]=exclusion?std::pow(paid,power):paid;
            total+=w[i];
            if(w[i]>w[dominant])dominant=i;
        }
        if(sum==0)dominant=0;
        if(field==4)return dominant/3.;
        for(int i=0;i<4;++i)
            w[i]=total>0?std::lerp(w[i]/total,double(i==dominant),hard):double(i==dominant);
        if(field!=5)return w[field];
        // Quantize cumulative boundaries. The unused byte budget is precisely
        // the fourth weight, even if all four would round upwards separately.
        const int r=qRound(255*w[0]),rg=qRound(255*(w[0]+w[1]));
        const int rgbSum=qRound(255*(w[0]+w[1]+w[2]));
        return packed(r,rg-r,rgbSum-rg);
    },false);
}

inline Triple normalized(double x,double z,double up) {
    const double length=std::sqrt(x*x+z*z+up*up);
    return length>0?Triple{x/length,z/length,up/length}:Triple{0,0,1};
}
// RGB encodes local +X, +Z and up. World-space output undoes asset yaw.
inline Triple normal(const Op &o,int x,int z,double strength) {
    const int l=std::max(0,x-1),r=std::min(o.w-1,x+1),t=std::max(0,z-1),b=std::min(o.h-1,z+1);
    return normalized((o.at(l,z)-o.at(r,z))*o.rise*strength/std::max(1.e-8,(r-l)*o.dx),
                      (o.at(x,t)-o.at(x,b))*o.rise*strength/std::max(1.e-8,(b-t)*o.dz),1.);
}
inline double encode(const Triple &n) {
    return pack({.5+.5*n[0],.5+.5*n[1],.5+.5*n[2]});
}
inline Triple decode(double color) {
    const Triple c=unpack(color);
    // A stored byte 128 is exactly neutral, so repeated combinations of a
    // flat normals map never introduce a systematic tilt.
    auto signedByte=[](double v){return (255*v-128)/(v>=.5?127.:128.);};
    return normalized(signedByte(c[0]),signedByte(c[1]),signedByte(c[2]));
}
inline void normalMap(const Op &o,int field) {
    const double strength=std::clamp(o.num("strength",1),0.,256.);
    const double yaw=o.num("worldSpace")?o.yaw*turn/360.:0;
    const double ca=std::cos(yaw),sa=std::sin(yaw);
    const double flip=o.num("flipGreen")?-1.:1.;
    o.map([&](int,int x,int z,double,double,double) {
        Triple n=normal(o,x,z,strength);
        Triple result{ca*n[0]+sa*n[1],flip*(ca*n[1]-sa*n[0]),n[2]};
        return field?result[field-1]*.5+.5:encode(result);
    },false);
}
inline void combineNormals(const Op &o) {
    const Grid *detail=o.get("b");
    const double strength=std::clamp(o.num("strength",.5),0.,8.);
    o.map([&](int k,int,int,double,double,double value) {
        const double f=strength*unit(readAt(o.mask,k,1.));
        if(!f)return value;
        const auto a=decode(value),b=decode(readAt(detail,k,value));
        // Rotate the detail normal into the tangent frame of the base by
        // the shortest rotation carrying the up direction onto the base.
        const double dx=f*b[0],dz=f*b[1],up=std::lerp(1.,b[2],std::min(f,1.));
        if(a[2]<=-1.+1.e-9)return encode(normalized(dx,-dz,-up));
        const double dot=a[0]*dx+a[1]*dz;
        const double scale=up-dot/(1+a[2]);
        return encode(normalized(dx+scale*a[0],dz+scale*a[1],up*a[2]-dot));
    },false);
}
inline void light(const Op &o,int field) {
    const Grid *color=o.get("color");
    const double azimuth=(o.num("direction",315)+o.yaw)*turn/360.;
    const double elevation=std::clamp(o.num("elevation",42),0.,90.)*turn/360.;
    const double ambient=unit(o.num("ambient",.24));
    const double gain=std::clamp(o.num("exposure",1.),0.,16.);
    const double softness=std::clamp(o.num("softness",2),0.,45.)*turn/360.;
    const double radius=std::clamp(o.num("distance",36),0.,4096.);
    const double xdir=std::cos(azimuth),zdir=std::sin(azimuth);
    const double px=xdir/std::max(o.dx,1.e-8),pz=zdir/std::max(o.dz,1.e-8);
    const double first=1/std::max(std::abs(px),std::abs(pz));
    const double nx=xdir*std::cos(elevation),nz=zdir*std::cos(elevation),ny=std::sin(elevation);
    const double steep=std::tan(std::min(turn*.25,elevation+softness));
    const double low=std::tan(std::max(0.,elevation-softness));
    o.map([&](int k,int x,int z,double,double,double h) {
        const Triple n=normal(o,x,z,1.);
        const double diffuse=std::max(0.,n[0]*nx+n[1]*nz+n[2]*ny);
        double visible=1;
        // Dense near the surface, bounded cost in the far field. Distance
        // is measured along the ray in world blocks, not texels.
        if(elevation<turn*.25 && (diffuse>0||field==2)) {
            for(double d=first;d<=radius;d+=std::max(first,d/12)) {
                const double u=x+d*px,v=z+d*pz;
                if(u<0||v<0||u>o.w-1||v>o.h-1)break;
                const double y=o.sample(o.src,u/std::max(1,o.w-1),v/std::max(1,o.h-1));
                const double slope=(y-h)*o.rise/d;
                if(slope>steep){visible=0;break;}
                if(slope>low && steep>low)
                    visible=std::min(visible,1.-ease((slope-low)/(steep-low)));
            }
        }
        if(field==2)return 1.-visible;
        double power=unit(gain*(ambient+(1-ambient)*diffuse*visible));
        if(field==0)return power;
        Triple albedo=color?unpack((*color)[k]):Triple{1,1,1};
        for(double &c:albedo)c=transfer(transfer(c,0,1)*power,1,1);
        return pack(albedo);
    },false);
}

inline void compare(const Op &o) {
    const int mode=int(o.num("comparison")),direction=int(o.num("position",1));
    const int curve=int(o.num("falloff"));
    const Grid *b=o.get("b");
    const double target=o.num("target",.5),width=std::max(0.,o.num("feather",.08));
    auto response=[&](double x) {
        if(curve==2)return ease(x);
        if(curve==1)return 1-std::exp(-std::max(0.,x)*3.);
        return unit(x);
    };
    o.map([&](int k,int,int,double,double,double a) {
        const double delta=a-readAt(b,k,target)*unit(readAt(o.mask,k,1.));
        if(mode==2||mode==3) {
            const double diff=width>0?response(std::abs(delta)/width):double(delta!=0.);
            return mode==2?1-diff:diff;
        }
        const double d=mode==0?-delta:delta;
        if(width==0)return double(d>0);
        if(mode==4)return ease(.5+d/width);
        if(direction==0)return 1-response(-d/width);
        if(direction==2)return response(d/width);
        return .5+std::copysign(.5*response(2*std::abs(d)/width),d);
    },false);
}
inline void ids(const Op &o,int field,bool select) {
    const int maximum=std::clamp(int(o.num("count",4)),2,65536)-1;
    const bool integer=o.num("integer")!=0,range=o.num("range")!=0;
    const int lo=int(o.num("firstId",1)),hi=range?int(o.num("lastId",2)):lo;
    o.map([&](int,int,int,double,double,double v) {
        const int id=qRound(integer?std::clamp(v,0.,double(maximum)):unit(v)*maximum);
        if(select)return double(id>=lo && id<=hi);
        if(field==1)return pack(fromHsv(id*.6180339887498949,.67,.94));
        return field==2?double(id):double(id)/maximum;
    },false);
}
inline void splitHeight(const Op &o,int field) {
    const double a=o.num("min",0.),b=o.num("max",1.);
    if(a>b){o.error="高度拆分下限不能超过上限";return;}
    const int clip=int(o.num("clipping",2));
    const double lo=std::lerp(a,b,field*.25),hi=std::lerp(a,b,(field+1)*.25);
    o.map([&](int,int,int,double,double,double v) {
        if(clip==1)return std::clamp(v,lo,hi);
        return v>=lo&&v<=hi?(clip==0?v:1.):0.;
    },false);
}

inline void color(const QString &type,const Op &o,int field) {
    const int mode=int(o.num("method"));
    if(type=="split_color") {
        o.map([&](int,int,int,double,double,double v) {
            auto c=unpack(v);
            return field<3?c[field]:field==3?luma(c):hsv(c)[field-4];
        },false);
        return;
    }
    if(type=="pack_color") {
        const Grid *green=o.get("green"),*blue=o.get("blue");
        o.map([&](int k,int,int,double,double,double v) {
            auto g=readAt(green,k,v),b=readAt(blue,k,v);
            return pack(mode?fromHsv(v,g,b):Triple{v,g,b});
        },false);
        return;
    }
    const bool layers=type=="layers",gamma=type=="gamma",adjust=type=="adjust_color";
    const Grid *b=layers?o.get("b"):nullptr;
    const auto dye=unpack(o.num("colorA",0xd4a664)/16777215.);
    const double strength=unit(o.num("strength",layers?.55:.7)),bias=unit(o.num("bias",.5));
    const double hue=o.num("hue",20.)/360.,sat=std::clamp(o.num("saturation",1.2),0.,8.);
    const double light=o.num("brightness"),contrast=o.num("contrast",1.);
    const double exponent=std::clamp(o.num("exponent",2.2),.01,100.);
    const double width=std::max(0.,o.num("feather",.2));
    if(gamma && !o.num("rgb",1)) {
        o.map([&](int,int,int,double,double,double v){return transfer(v,mode,exponent);});
        return;
    }
    o.map([&](int k,int,int,double,double,double v) {
        const Triple base=unpack(v);
        Triple result=base;
        double t=unit(readAt(o.mask,k,1.));
        if(adjust) {
            const auto h=hsv(base);
            result=fromHsv(h[0]+hue,h[1]*sat,h[2]);
            for(auto &c:result)c=unit(.5+contrast*(c-.5)+light);
        } else if(gamma) {
            for(auto &c:result)c=transfer(c,mode,exponent);
        } else if(layers) {
            t*=strength;
            result=b?unpack((*b)[k]):dye;
            if(mode==1)t*=1.-luma(base);
            if(mode==4) {
                const double diff=luma(result)-luma(base)+2*bias-1;
                t*=width?ease(.5+diff/width):double(diff>=0);
            }
            for(int ch=0;ch<3;++ch) {
                if(mode==2)result[ch]+=base[ch];
                if(mode==3)result[ch]*=base[ch];
                const double a=base[ch],b=result[ch];
                if(mode==5)result[ch]=1-(1-a)*(1-b);
                if(mode==6)result[ch]=a<.5?2*a*b:1-2*(1-a)*(1-b);
                if(mode==7) {
                    const double light=a<=.25?((16*a-12)*a+4)*a:std::sqrt(a);
                    result[ch]=b<=.5?a-(1-2*b)*a*(1-a):a+(2*b-1)*(light-a);
                }
            }
        } else {
            t*=strength;
            if(mode==2) {
                const auto h=hsv(dye);
                result=fromHsv(h[0],h[1],hsv(base)[2]);
            } else for(int ch=0;ch<3;++ch)result[ch]=dye[ch]*(mode==0?base[ch]:luma(base));
        }
        for(int ch=0;ch<3;++ch)result[ch]=std::lerp(base[ch],result[ch],t);
        return pack(result);
    },false);
}
} // namespace studio_detail

inline void addStudioOps(QJsonArray &catalog) {
    using Array=QJsonArray;
    using Object=QJsonObject;
    const Array yesno{"关","开"};
    auto add=[&](const char *id,const char *name,const char *category,const char *help,Array inputs,
                 Object defaults,Object labels,Object choices,Array types) {
        if(choices.contains("field")){labels["field"]="输出内容";defaults["field"]=0;}
        catalog.append(Object{{"type",id},{"name",name},{"category",category},{"description",help},
            {"inputs",inputs},{"parameters",defaults},{"labels",labels},{"choices",choices},{"outputTypes",types}});
    };
    add("mimic","地形仿配","塑形","按参考图的高度分布和各尺度的起伏调整地形。未接参考图时均衡高度。",
        {"value","reference","mask"},{{"elevations",.8},{"roughness",.6},{"layers",4}},
        {{"elevations","高度匹配"},{"roughness","起伏匹配"},{"layers","细节层数"}},{},{"height"});
    add("weightmap","材质权重","合成","按优先级分配四层权重，总和为一。只接首层时第二层取反。编号为 0 至 3 除以 3。",
        {"value","b","c","d"},{{"favor",0},{"priority",.5},{"exclusion",0}},
        {{"favor","优先顺序"},{"priority","优先程度"},{"exclusion","排他程度"}},
        {{"favor",Array{"等权","上层优先","下层优先","较小优先","较大优先"}},
         {"field",Array{"第一层","第二层","第三层","第四层","材质编号","前三层 RGB"}}},
        {"weight","weight","weight","weight","scalar","color"});
    add("bake_light","光照烘焙","合成","按世界格距和高差计算斜射光与地形阴影。可接调色板，距离为格，角度为度。",
        {"value","color"},{{"direction",315},{"elevation",42},{"ambient",.24},{"exposure",1},{"softness",2},{"distance",36}},
        {{"direction","光源方位角"},{"elevation","太阳仰角"},{"ambient","环境光"},{"exposure","曝光"},{"softness","半影角"},{"distance","投影距离"}},
        {{"field",Array{"光强","光照颜色","阴影"}}},{"weight","color","weight"});
    add("normal_map","法线贴图","合成","红、绿、蓝分别编码 X、Z 和向上分量。中灰代表零，平地显示蓝紫色。",
        {"value"},{{"strength",1},{"worldSpace",0},{"flipGreen",0}},
        {{"strength","高差倍数"},{"worldSpace","世界方向"},{"flipGreen","反转绿通道"}},
        {{"worldSpace",yesno},{"flipGreen",yesno},{"field",Array{"法线 RGB","X 分量","Z 分量","向上分量"}}},
        {"color","scalar","scalar","scalar"});
    add("normal_combine","法线合成","合成","把细节法线旋转到基础法线的切平面。只接一张法线贴图时叠加自身。",
        {"value","b","mask"},{{"strength",.5}},{{"strength","细节强度"}},{},{"color"});
    add("split_height","高度拆分","塑形","在上下限内等分为四个高度带。区间两端包含边界，可保留高度、截断或输出覆盖蒙版。",
        {"value"},{{"min",0},{"max",1},{"clipping",2}},{{"min","下限"},{"max","上限"},{"clipping","区间处理"}},
        {{"clipping",Array{"区间外归零","截到边界","覆盖蒙版"}},{"field",Array{"低地","中低地","中高地","高地"}}},
        {"scalar","scalar","scalar","scalar"});
    add("select_id","编号选择","选区","选择单个编号或闭区间内的编号。归一值按编号数量还原，从 0 开始。",
        {"value"},{{"count",4},{"integer",0},{"range",0},{"firstId",1},{"lastId",2}},
        {{"count","编号数量"},{"integer","输入格式"},{"range","选择方式"},{"firstId","起始编号"},{"lastId","结束编号"}},
        {{"integer",Array{"归一编号","整数编号"}},{"range",Array{"单个","区间"}}},{"weight"});
    add("select_compare","比较选择","选区","比较两张高度图，未接第二张时使用目标值。蒙版只调制第二个值。",
        {"value","b","mask"},{{"comparison",0},{"position",1},{"target",.5},{"feather",.08},{"falloff",0}},
        {{"comparison","比较方法"},{"position","羽化方向"},{"target","目标值"},{"feather","羽化宽度"},{"falloff","过渡"}},
        {{"comparison",Array{"小于","大于","相等","不等","高度混合"}},{"position",Array{"向外","居中","向内"}},
         {"falloff",Array{"线性","指数","平滑"}}},{"weight"});
    add("id_convert","编号转换","合成","将输入量化为从 0 开始的编号。归一编号适合存入地形通道，整数用于后续比较。",
        {"value"},{{"count",4},{"integer",0}},{{"count","编号数量"},{"integer","输入格式"}},
        {{"integer",Array{"归一编号","整数编号"}},{"field",Array{"归一编号","编号颜色","整数编号"}}},{"scalar","color","scalar"});
    add("layers","图层叠加","合成","第二张颜色图覆盖基础颜色。未连接时使用图层色。高度混合比较两层亮度。",
        {"value","b","mask"},{{"method",0},{"strength",.55},{"bias",.5},{"feather",.2},{"colorA",0xd4a664}},
        {{"method","叠加方式"},{"strength","不透明度"},{"bias","高度偏向"},{"feather","羽化宽度"},{"colorA","图层色"}},
        {{"method",Array{"覆盖","填暗部","相加","正片叠底","高度混合","滤色","叠加","柔光"}}},{"color"});
    add("split_color","颜色拆分","合成","从 RGB 颜色分别提取通道、亮度或 HSV 分量。色相以一圈为单位。",
        {"value"},{},{},{{"field",Array{"红","绿","蓝","亮度","色相","饱和度","明度"}}},
        {"scalar","scalar","scalar","scalar","scalar","scalar","scalar"});
    add("pack_color","颜色打包","合成","三路标量分别表示 RGB 或 HSV 分量。空缺分量使用第一路。",
        {"value","green","blue"},{{"method",0}},{{"method","输入分量"}},{{"method",Array{"RGB","HSV"}}},{"color"});
    add("adjust_color","颜色调整","合成","调整 RGB 颜色的色相、饱和度、亮度和对比度。色相为旋转角度。",
        {"value","mask"},{{"hue",20},{"saturation",1.2},{"brightness",0},{"contrast",1}},
        {{"hue","色相偏移"},{"saturation","饱和度倍数"},{"brightness","亮度偏移"},{"contrast","对比度倍数"}},{},{"color"});
    add("tint","染色","合成","对 RGB 颜色叠加色调，可保留原亮度或明度。",
        {"value","mask"},{{"method",0},{"colorA",0xd4a664},{"strength",.7}},
        {{"method","染色方式"},{"colorA","目标色"},{"strength","强度"}},
        {{"method",Array{"相乘","按亮度","保留明度"}}},{"color"});
    add("gamma","伽马校正","合成","在 sRGB 与线性空间之间转换，也可以施加自定义指数或逆变换。",
        {"value","mask"},{{"method",0},{"exponent",2.2},{"rgb",1}},{{"method","转换方式"},{"exponent","指数"},{"rgb","输入格式"}},
        {{"method",Array{"sRGB 转线性","线性转 sRGB","幂","逆幂"}},{"rgb",Array{"灰度","RGB"}}},{"color"});
}

inline bool studio(const QString &type,const Op &o) {
    using namespace studio_detail;
    const bool colors=type=="split_color" || type=="pack_color" || type=="adjust_color" ||
                      type=="layers" || type=="tint" || type=="gamma";
    if(!colors && type!="mimic" && type!="weightmap" && type!="normal_map" && type!="normal_combine" &&
       type!="bake_light" && type!="split_height" && type!="select_id" && type!="select_compare" && type!="id_convert")
        return false;
    if(o.stop.load())return true;
    if(!o.src){o.error="请连接节点的主输入";return true;}
    const int field=o.params.value("field").toInt(o.params.contains("field")?-1:0);
    const int count=type=="weightmap"?6:type=="split_color"?7:
        type=="bake_light"||type=="id_convert"?3:type=="split_height"||type=="normal_map"?4:1;
    if(field<0||field>=count){o.error="节点输出编号无效";return true;}
    if(colors)color(type,o,field);
    else if(type=="mimic")mimic(o);
    else if(type=="weightmap")weightmap(o,field);
    else if(type=="normal_map")normalMap(o,field);
    else if(type=="normal_combine")combineNormals(o);
    else if(type=="bake_light")light(o,field);
    else if(type=="split_height")splitHeight(o,field);
    else if(type=="select_compare")compare(o);
    else ids(o,field,type=="select_id");
    return true;
}
} // namespace wb::terrain
