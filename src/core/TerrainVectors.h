#pragma once
#include "TerrainOps.h"
#include <QSaveFile>
#include <QtEndian>
#include <array>
#include <bit>
#include <limits>

namespace wb::terrain {
inline void addVectorOps(QJsonArray &catalog) {
    // Give existing layout and noise nodes optional, composable UV inputs.
    for(int i=0;i<catalog.size();++i) {
        auto spec=catalog.at(i).toObject();
        const auto id=spec["type"].toString();
        if(id!="shapes"&&id!="perlin"&&id!="ridge"&&id!="fractal"&&id!="radial")continue;
        auto ports=spec["inputs"].toArray();
        for(const auto name:{"u","v"})if(!ports.contains(name))ports.append(name);
        spec["inputs"]=ports;
        catalog.replace(i,spec);
    }
    const QJsonArray vec{"value","dx","dz"},components{"高度","X 位移（格）","Z 位移（格）"};
    const QJsonArray units{"height","scalar","scalar"}, boundary{"钳制","镜像","循环"};
    auto add=[&](const char *id,const char *name,const char *cat,const char *help,QJsonArray in,
                 QJsonObject p,QJsonObject options,QJsonArray ports,QJsonArray labels,QJsonArray types) {
        p["field"]=0;
        options["field"]=labels;
        catalog.append(QJsonObject{{"type",id},{"name",name},{"category",cat},{"description",help},
           {"inputs",in},{"parameters",p},{"choices",options},{"outputs",ports},{"outputTypes",types}});
    };
    auto surface=[&](const char *id,const char *name,const char *help,QJsonObject p,
                     QJsonObject options={},QJsonArray extra={}) {
        QJsonArray input=vec;
        for(auto key:extra)input.append(key);
        add(id,name,"塑形",help,input,p,options,vec,components,units);
    };
    add("coordinate","坐标生成器","生成","U 沿 X，V 沿 Z。可绕中心旋转，或按实际格距和实例朝向生成坐标。",
        {},{{"centerX",.5},{"centerZ",.5},{"direction",0},{"zoomX",1},{"zoomZ",1},{"translateX",0},{"translateZ",0},{"units",0},{"scale",128}},
        {{"units",QJsonArray{"图幅","格距与朝向"}}},{"value","v","radius","angle"},{"U 坐标","V 坐标","径向距离","方位圈数"},
        {"scalar","scalar","scalar","weight"});
    add("distortion","坐标扭曲","塑形","组合两路坐标，按引导强度在平面内扭转、鼓起或起伏。结果接 UV 重映射。",
        {"value","u","v","mask"},{{"centerX",.5},{"centerZ",.5},{"strength",.45},{"radius",.5},{"mode",0},{"repeat",3}},
        {{"mode",QJsonArray{"旋涡","膨胀","波纹"}}},{"value","v"},{"U 坐标","V 坐标"},{"scalar","scalar"});
    add("uv_remap","UV 重映射","塑形","按 U、V 坐标双线性重采样。未接坐标时按原位置读取。",
        {"value","u","v","mask"},{{"boundary",0},{"relative",0}},{{"boundary",boundary},{"relative",QJsonArray{"绝对坐标","相对偏移"}}},
        {"value","coverage"},{"重采样高度","图内范围"},{"height","weight"});
    add("curve_generator","曲线生成器","生成","沿指定方向或输入值生成重复剖面。斜率输出以一个周期为单位。",
        {"value","phase"},{{"direction",0},{"period",.5},{"offset",0},{"skew",.5},{"profile",0},{"amplitude",1}},
        {{"profile",QJsonArray{"余弦","三角波","锯齿","脉冲","钟形"}}},{"value","slope"},{"剖面","斜率"},{"height","scalar"});
    add("vdm_from_hf","高度转矢量地形","塑形","高度保持归一化。X、Z 水平偏移以格计，未连接时为零。",
        {"value","dx","dz"},{{"amplitude",1},{"offset",0}},{},vec,components,units);
    add("vdm_primitive","矢量地貌基元","生成","在输入地形上生成可收腰的三维凸体或陡崖。接矢量投影查看上表面和下表面。",
        {"value","mask"},{{"kind",0},{"radius",.36},{"amplitude",.38},{"pinch",.32},{"centerX",.5},{"centerZ",.5},{"direction",0}},
        {{"kind",QJsonArray{"球冠","超椭球","方台","悬崖"}}},vec,components,units);
    surface("vdm_displace","矢量位移","沿变形表面法线或指定方向移动顶点，距离以格计。引导图控制幅度。",
        {{"distance",6},{"direction",35},{"elevation",25},{"mode",0},{"bipolar",0}},
        {{"mode",QJsonArray{"法线","水平法线","指定方向","局部切线"}}},{"guide","mask"});
    surface("vdm_noise","矢量噪声","在变形后的三维位置计算连续噪声，沿各轴或法向推动顶点。",
        {{"strength",4},{"seed",42},{"scale",32},{"octaves",3},{"mode",0}},
        {{"mode",QJsonArray{"三轴","法线","水平"}}},{"mask"});
    surface("vdm_detail","矢量细节筛选","分离指定格距附近的细节，调节保留量。结构权重越高越保留原貌。",
        {{"radius",5},{"strength",.65},{"mode",0},{"axis",0}},
        {{"mode",QJsonArray{"抑制细节","增强细节","保留细节"}},{"axis",QJsonArray{"三轴","仅高度","仅水平"}}},{"structure","mask"});
    surface("vdm_repair","矢量表面修复","检测倒置和退化的投影三角形，渐次收回问题处水平位移。可固定边界。",
        {{"iterations",12},{"strength",.8},{"pin",1},{"band",1}},
        {{"pin",QJsonArray{"自由","固定边界法向","固定边界双轴"}}},{"mask"});
    surface("vdm_optimize","矢量网格优化","按邻边长度重新分配顶点。沿切平面松弛，并以结构权重保护细节。",
        {{"iterations",5},{"strength",.5},{"pin",1}},
        {{"pin",QJsonArray{"自由","固定边界"}}},{"structure","mask"});
    add("vdm_analyze","矢量表面分析","选区","在实际格距下计算三维法线、坡度、折叠和面积比。法线各轴保留符号。",
        vec,{{"strength",1}},{},{"value","nx","ny","nz","fold","stretch","area"},
        {"坡度","法线 X","法线 Y","法线 Z","折叠","拉伸","面积比"},{"weight","scalar","scalar","scalar","weight","weight","scalar"});
    add("vdm_compare","矢量表面对比","选区","比较同一顶点的三维距离、分轴变化与法线夹角。未接第二表面时与基准平面比较。",
        {"value","dx","dz","b","bx","bz"},{{"scale",24}},{},{"value","distance","height","horizontal","angle","signed"},
        {"差异权重","距离（格）","高度差（格）","水平距离（格）","法线夹角","法向偏差（格）"},
        {"weight","scalar","scalar","scalar","weight","scalar"});
    add("vdm_to_hf","矢量投影与悬崖","塑形","把变形后的三角网格投回高度图。重叠处可选上表面或下表面。覆盖输出标出有效投影。",
        vec,{{"mode",0},{"cliffAngle",60},{"fill",0}},
        {{"mode",QJsonArray{"上表面","下表面"}},{"fill",QJsonArray{"原高","最近邻","零"}}},
        {"value","cliff","bottom","coverage","span"},{"投影高度","悬崖","下表面","覆盖","上下高差（格）"},
        {"height","weight","height","weight","scalar"});
    add("vdm_remap","矢量表面重映射","塑形","把顶点属性投到场景，或从场景采样到顶点。默认属性为输入高度。",
        {"value","dx","dz","sample"},{{"mode",0},{"fill",0},{"boundary",0}},
        {{"mode",QJsonArray{"投影到场景","采样到顶点","投影下表面"}},{"fill",QJsonArray{"原值","最近邻","零"}},{"boundary",boundary}},
        {"value","coverage"},{"映射结果","覆盖"},{"height","weight"});
    surface("vdm_output","矢量网格输出","调整水平位移与垂直高度比例。接矢量投影用于场景，导出网格时保留三维顶点。",
        {{"horizontal",1},{"amplitude",1},{"offset",0}});
}

namespace vdm {
struct Point {
    double x=0,y=0,z=0;
    Point operator+(Point p)const {return {x+p.x,y+p.y,z+p.z};}
    Point operator-(Point p)const {return {x-p.x,y-p.y,z-p.z};}
    Point operator*(double a)const {return {x*a,y*a,z*a};}
    double dot(Point b)const {return x*b.x+y*b.y+z*b.z;}
    double length()const {return std::sqrt(dot(*this));}
    Point cross(Point b)const {return {y*b.z-z*b.y,z*b.x-x*b.z,x*b.y-y*b.x};}
    Point normal(Point fallback)const {
        const double len=length();
        return len>1.e-12?*this*(1/len):fallback;
    }
    double component(int field,double rise)const {return field==1?x:field==2?z:y/rise;}
};
struct Surface {
    const Op &o;
    const Grid *h,*x,*z;
    double sx,sz,rise;
    Surface(const Op &op,bool other=false):o(op),h(other?input("b"):op.src),x(input(other?"bx":"dx")),
        z(input(other?"bz":"dz")),sx(std::max(op.dx,1.e-8)),sz(std::max(op.dz,1.e-8)),rise(std::max(op.rise,1.e-8)){}
    const Grid *input(const char *port)const {return o.get?o.get(port):nullptr;}
    Point offset(int k)const {return {readAt(x,k),readAt(h,k)*rise,readAt(z,k)};}
    Point base(int k)const {return {k%o.w*sx,0,k/o.w*sz};}
    Point position(int k)const {return base(k)+offset(k);}
    Point tangent(int k,bool alongZ)const {
        const int n=alongZ?o.h:o.w,stride=alongZ?o.w:1,i=alongZ?k/o.w:k%o.w;
        if(n==1)return alongZ?Point{0,0,1}:Point{1,0,0};
        int a=i?k-stride:k,b=i+1<n?k+stride:k;
        return (position(b)-position(a))*(1./((a==k||b==k?1:2)*(alongZ?sz:sx)));
    }
    Point area(int k)const {return tangent(k,true).cross(tangent(k,false));}
    Point normal(int k)const {return area(k).normal({0,1,0});}
    bool folded(int k)const {
        const int ix=k%o.w,iz=k/o.w;
        for(int row=std::max(0,iz-1);row<=std::min(o.h-2,iz);++row)
            for(int col=std::max(0,ix-1);col<=std::min(o.w-2,ix);++col) {
                const int a=row*o.w+col,b=a+1,c=a+o.w,d=c+1;
                const auto diagonal=position(d)-position(a);
                if((k!=c && diagonal.cross(position(b)-position(a)).y<=1.e-6*sx*sz) ||
                   (k!=b && (position(c)-position(a)).cross(diagonal).y<=1.e-6*sx*sz))return true;
            }
        return false;
    }
};

// Evaluate a continuous lattice in deformed XYZ so noise follows an overhang.
inline double noise(Point p,unsigned seed) {
    auto index=[](double a){return int(std::fmod(std::floor(a),1073741824.));};
    const int i=index(p.x),j=index(p.y),k=index(p.z);
    const double u=ease(p.x-std::floor(p.x)),v=ease(p.y-std::floor(p.y)),w=ease(p.z-std::floor(p.z));
    auto plane=[&](int y) {
        const unsigned s=seed^(unsigned(y)*0x9e3779b9u);
        auto row=[&](int z){return std::lerp(randomAt(i,z,s),randomAt(i+1,z,s),u);};
        return std::lerp(row(k),row(k+1),w);
    };
    return 2*std::lerp(plane(j),plane(j+1),v)-1;
}

// Project both triangles of each grid quad. Depth testing uses the deformed
// height, even when the payload is an independently painted scalar attribute.
inline void project(const Surface &s,int field,bool remap) {
    const auto &o=s.o;
    const int mode=int(o.num("mode")),fill=int(o.num("fill"));
    const Grid *payload=remap?s.input("sample"):nullptr;
    const size_t count=o.out.size();
    const bool low=remap?mode==2:field==2||(field==0 && mode==1);
    const bool coverage=remap?field==1:field==3;
    const bool cliffs=!remap&&field==1,span=!remap&&field==4;
    const double cliff=std::cos(std::clamp(o.num("cliffAngle",60),0.,90.)*turn/360);
    const bool nearest=fill==1&&!coverage&&!cliffs&&!span;
    if(!o.room(count*(sizeof(float)*(1+int(cliffs||span))+sizeof(int)*int(nearest))))return;
    const float empty=std::numeric_limits<float>::infinity();
    Grid depth(count,low?empty:-empty),bottom(cliffs||span?count:0,empty);
    std::fill(o.out.begin(),o.out.end(),0.f);
    auto put=[&](int k,double y,double attribute,bool steep){
        if(!bottom.empty())bottom[k]=std::min(bottom[k],float(y));
        if(cliffs && steep)o.out[k]=1;
        if(low?y>=depth[k]:y<=depth[k])return;
        depth[k]=float(y);
        if(!cliffs&&!span)o.out[k]=coverage?1.f:float(attribute);
    };
    auto triangle=[&](int ka,int kb,int kc) {
        Point a=s.position(ka),b=s.position(kb),c=s.position(kc);
        const Point n=(b-a).cross(c-a);
        const bool steep=cliffs && std::abs(n.y)<=cliff*n.length();
        for(auto p:{&a,&b,&c}) {p->x/=s.sx;p->z/=s.sz;}
        const double det=(b.x-a.x)*(c.z-a.z)-(b.z-a.z)*(c.x-a.x);
        if(std::abs(det)<1.e-12)return;
        if(std::min({a.x,b.x,c.x})>o.w||std::min({a.z,b.z,c.z})>o.h||
           std::max({a.x,b.x,c.x})<-1||std::max({a.z,b.z,c.z})<-1)return;
        const int x0=int(std::ceil(std::max(0.,std::min({a.x,b.x,c.x})-1.e-8)));
        const int x1=int(std::floor(std::min(double(o.w-1),std::max({a.x,b.x,c.x})+1.e-8)));
        const int z0=int(std::ceil(std::max(0.,std::min({a.z,b.z,c.z})-1.e-8)));
        const int z1=int(std::floor(std::min(double(o.h-1),std::max({a.z,b.z,c.z})+1.e-8)));
        const double fa=readAt(payload,ka,a.y/s.rise),fb=readAt(payload,kb,b.y/s.rise),fc=readAt(payload,kc,c.y/s.rise);
        for(int z=z0;z<=z1&&!o.stop.load(std::memory_order_relaxed);++z)for(int x=x0;x<=x1;++x) {
            const double v=((x-a.x)*(c.z-a.z)-(z-a.z)*(c.x-a.x))/det;
            const double w=((b.x-a.x)*(z-a.z)-(b.z-a.z)*(x-a.x))/det;
            const double u=1-v-w;
            if(std::min({u,v,w})>=-1.e-8)put(z*o.w+x,u*a.y+v*b.y+w*c.y,u*fa+v*fb+w*fc,steep);
        }
    };
    if(o.w==1||o.h==1) {
        for(int k=0;k<int(count);++k) {
            if(o.stop.load())return;
            const auto p=s.position(k);
            const double x=std::round(p.x/s.sx),z=std::round(p.z/s.sz);
            if(x>=0&&x<o.w&&z>=0&&z<o.h)put(int(z)*o.w+int(x),p.y,readAt(payload,k,p.y/s.rise),false);
        }
    }
    for(int z=0;z+1<o.h;++z) {
        if(o.stop.load())return;
        for(int x=0;x+1<o.w;++x) {
            const int a=z*o.w+x,d=a+o.w+1;
            triangle(a,d,a+1);
            triangle(a,a+o.w,d);
        }
    }
    std::vector<int> queue;
    if(nearest)queue.reserve(count);
    for(int k=0;k<int(count);++k) {
        if(k%16384==0&&o.stop.load())return;
        if(std::isfinite(depth[k])) {
            if(nearest)queue.push_back(k);
            if(span)o.out[k]=std::max(0.f,depth[k]-bottom[k]);
            if(cliffs && depth[k]-bottom[k]>1.e-5*s.rise)o.out[k]=1;
        } else if(!fill&&!coverage&&!cliffs&&!span)o.out[k]=float(readAt(payload?payload:s.h,k));
    }
    // Multi-source breadth-first extension leaves the coverage mask unchanged.
    for(size_t i=0;i<queue.size();++i) {
        if(i%16384==0&&o.stop.load())return;
        const int k=queue[i];
        auto visit=[&](int q) {
            if(std::isfinite(depth[q]))return;
            depth[q]=depth[k];o.out[q]=o.out[k];queue.push_back(q);
        };
        if(k%o.w)visit(k-1);
        if(k%o.w+1<o.w)visit(k+1);
        if(k>=o.w)visit(k-o.w);
        if(k+o.w<int(count))visit(k+o.w);
    }
}

inline void relax(const Surface &s,int field,bool repair) {
    const auto &o=s.o;
    const int pin=int(o.num("pin",1)),passes=std::clamp(int(o.num("iterations",repair?12:5)),0,64);
    const double strength=unit(o.num("strength",repair?.8:.5)),band=std::max(0.,o.num("band",1));
    const Grid *structure=s.input("structure");
    const size_t size=o.out.size();
    if(!o.room(size*sizeof(float)*(repair?4:6)))return;
    Grid dx(size),dz(size),height(repair?0:size),newX(size),newZ(size),newY(repair?0:size);
    if(s.x)dx=*s.x;
    if(s.z)dz=*s.z;
    if(!repair&&s.h)height=*s.h;
    Surface cur=s;
    cur.x=&dx;cur.z=&dz;
    if(!repair)cur.h=&height;
    for(int pass=0;pass<passes;++pass) {
        if(o.stop.load())return;
        std::atomic_bool changed=false;
        bands(o.w,o.h,[&](int first,int end){
            bool local=false;
            for(int j=first;j<end&&!o.stop.load();++j)for(int i=0;i<o.w;++i) {
                const int k=j*o.w+i;
                Point p=cur.offset(k);
                const double factor=strength*unit(readAt(o.mask,k,1))*(1-unit(readAt(structure,k)));
                if(repair) {
                    double edgeX=0,edgeZ=0;
                    if(pin) {
                        edgeX=1-ease(std::min(i,o.w-1-i)*s.sx/std::max(1.e-8,band));
                        edgeZ=1-ease(std::min(j,o.h-1-j)*s.sz/std::max(1.e-8,band));
                        if(pin==2)edgeX=edgeZ=std::max(edgeX,edgeZ);
                    }
                    const double correction=cur.folded(k)?factor:0.;
                    p.x*=1-std::max(correction,edgeX*factor);
                    p.z*=1-std::max(correction,edgeZ*factor);
                } else if(!pin || (i&&i+1<o.w&&j&&j+1<o.h)) {
                    const auto center=cur.position(k),normal=cur.normal(k);
                    Point delta;
                    double weight=0;
                    auto edge=[&](int q,double pitch) {
                        const auto d=cur.position(q)-center;
                        double w=std::clamp(d.length()/pitch,.05,8.)/sq(pitch);
                        delta=delta+d*w;weight+=w;
                    };
                    if(i)edge(k-1,s.sx);
                    if(i+1<o.w)edge(k+1,s.sx);
                    if(j)edge(k-o.w,s.sz);
                    if(j+1<o.h)edge(k+o.w,s.sz);
                    if(weight>0)p=p+(delta-normal*delta.dot(normal))*(factor/weight);
                }
                newX[k]=float(p.x);newZ[k]=float(p.z);
                if(!repair)newY[k]=float(p.y/s.rise);
                local|=newX[k]!=dx[k]||newZ[k]!=dz[k]||(!repair&&newY[k]!=height[k]);
            }
            if(local)changed.store(true);
        });
        dx.swap(newX);dz.swap(newZ);height.swap(newY);
        if(!changed.load())break;
    }
    if(!o.stop.load())o.map([&](int k,int,int,double,double,double){return cur.offset(k).component(field,s.rise);},false);
}

inline void detail(const Surface &s,int field) {
    const auto &o=s.o;
    const int axis=int(o.num("axis")),mode=int(o.num("mode"));
    const Grid *structure=s.input("structure");
    const double radius=std::max(0.,o.num("radius",5)),strength=unit(o.num("strength",.65));
    const auto *source=field==1?s.x:field==2?s.z:s.h;
    if(!source||radius==0||(axis==1&&field)||(axis==2&&!field)) {
        if(source)o.out=*source;else std::fill(o.out.begin(),o.out.end(),0.f);
        return;
    }
    if(!o.room(o.out.size()*sizeof(float)))return;
    Grid tmp(o.out.size());
    auto smooth=[&](int n,int stride,int offset,double pitch,const Grid &src,Grid &dest){
        const int radiusPx=std::clamp(int(std::round(std::min(radius/pitch,double(n)))),1,n);
        double total=0;
        for(int i=0;i<=std::min(n-1,radiusPx);++i)total+=src[offset+i*stride];
        for(int i=0;i<n;++i) {
            const int lo=std::max(0,i-radiusPx),hi=std::min(n-1,i+radiusPx);
            dest[offset+i*stride]=float(total/(hi-lo+1));
            if(i>=radiusPx)total-=src[offset+lo*stride];
            if(hi+1<n)total+=src[offset+(hi+1)*stride];
        }
    };
    for(int row=0;row<o.h&&!o.stop.load();++row)smooth(o.w,1,row*o.w,s.sx,*source,tmp);
    for(int col=0;col<o.w&&!o.stop.load();++col)smooth(o.h,o.w,col,s.sz,tmp,o.out);
    o.map([&](int k,int,int,double,double,double) {
        const double h=(*source)[k],low=o.out[k],high=h-low;
        const double target=mode==2?high:mode==1?h+high:low;
        return std::lerp(h,target,strength*(1-unit(readAt(structure,k)))*unit(readAt(o.mask,k,1)));
    },false);
}

inline bool coordinates(const QString &type,const Op &o,int field) {
    const double cx=o.num("centerX",.5),cz=o.num("centerZ",.5);
    const auto input=[&](const char *port){return o.get?o.get(port):nullptr;};
    const bool world=o.num("units")!=0;
    const double a=(o.num("direction")+(world?o.yaw:0))*turn/360;
    const double c=std::cos(a),s=std::sin(a);
    if(type=="coordinate") {
        const double scale=std::max(.001,o.num("scale",128));
        const double xScale=o.num("zoomX",1)*(world?o.dx*std::max(1,o.w-1)/scale:1);
        const double zScale=o.num("zoomZ",1)*(world?o.dz*std::max(1,o.h-1)/scale:1);
        const double tx=o.num("translateX"),tz=o.num("translateZ");
        o.map([&](int,int,int,double u,double v,double){
            const double x=(u-cx)*xScale,z=(v-cz)*zScale;
            const double p=x*c-z*s+tx,q=z*c+x*s+tz;
            return field==1?q+cz:field==2?std::hypot(p,q):field==3?std::atan2(q,p)/turn+.5:p+cx;
        },false);
    } else if(type=="distortion") {
        const auto *uIn=input("u"),*vIn=input("v");
        const double strength=o.num("strength",.45),radius=std::max(1.e-6,o.num("radius",.5));
        const int mode=int(o.num("mode"));
        const double repeat=o.num("repeat",3);
        o.map([&](int k,int,int,double u,double v,double){
            const double x=readAt(uIn,k,u)-cx,z=readAt(vIn,k,v)-cz;
            const double r=std::hypot(x,z)/radius;
            const double amount=strength*ease(1-r)*unit(readAt(o.mask,k,1))*readAt(o.src,k,1);
            const double angle=mode==0?amount*turn:0;
            const double scale=mode==1?1-amount:mode==2?1+amount*std::sin(turn*r*repeat):1;
            return field==1?cz+scale*(z*std::cos(angle)+x*std::sin(angle)):cx+scale*(x*std::cos(angle)-z*std::sin(angle));
        },false);
    } else if(type=="uv_remap") {
        const auto *uIn=input("u"),*vIn=input("v");
        const bool relative=o.num("relative")!=0;
        const int mode=int(o.num("boundary"));
        o.map([&](int k,int,int,double u,double v,double){
            const double x=readAt(uIn,k,relative?0:u)+(relative?u:0.);
            const double z=readAt(vIn,k,relative?0:v)+(relative?v:0.);
            if(field==1)return double(x>=0&&x<=1&&z>=0&&z<=1);
            return o.src?o.sample(o.src,x,z,mode):Op::wrap(x,mode);
        },field==0);
    } else if(type=="curve_generator") {
        const auto *phase=input("phase");
        const int kind=int(o.num("profile"));
        const double offset=o.num("offset"),period=std::max(.0001,o.num("period",.5));
        const double skew=std::clamp(o.num("skew",.5),.001,.999),amplitude=o.num("amplitude",1);
        o.map([&](int k,int,int,double u,double v,double h){
            const double d=(o.src?h:(u-.5)*c+(v-.5)*s+.5)/period+offset+readAt(phase,k);
            const double t=d-std::floor(d);
            const double ramp=t<skew?t/skew:(1-t)/(1-skew);
            const double slope=t<skew?1/skew:-1/(1-skew);
            switch(kind) {
            case 1:return amplitude*(field?slope:ramp);
            case 2:return amplitude*(field?1.:t);
            case 3:return amplitude*(field?0.:double(t<skew));
            case 4:return amplitude*std::exp(-5*sq(ramp-1))*(field?10*(1-ramp)*slope:1);
            default:return amplitude*(field?turn*.25*slope*std::sin(turn*.5*ramp):.5-.5*std::cos(turn*.5*ramp));
            }
        },false);
    } else return false;
    return true;
}
} // namespace vdm

inline bool vectors(const QString &type,const Op &o) {
    using vdm::Point;
    const int field=int(o.num("field"));
    if(!type.startsWith("vdm_"))return vdm::coordinates(type,o,field);
    if(o.stop.load())return true;
    const vdm::Surface s(o);
    const int mode=int(o.num("mode"));
    const double strength=o.num("strength",type=="vdm_noise"?4:1);
    const double scale=std::max(.001,o.num("scale",type=="vdm_noise"?32:24));
    const double azimuth=o.num("direction",type=="vdm_displace"?35:0)*turn/360;
    const double c=std::cos(azimuth),sn=std::sin(azimuth);
    auto map=[&](auto deform) {
        o.map([&](int k,int,int,double u,double v,double){
            const auto p=s.offset(k);
            const auto q=deform(k,u,v,p);
            return (p+(q-p)*unit(readAt(o.mask,k,1))).component(field,s.rise);
        },false);
    };
    if(type=="vdm_from_hf"||type=="vdm_output") {
        const double amp=o.num("amplitude",1),dy=o.num("offset"),horizontal=o.num("horizontal",1);
        map([&](int,double,double,Point p){return Point{p.x*horizontal,p.y*amp+dy,p.z*horizontal};});
    } else if(type=="vdm_primitive") {
        const int kind=int(o.num("kind"));
        const double cx=o.num("centerX",.5),cz=o.num("centerZ",.5);
        const double width=std::max(1,o.w-1)*s.sx,depth=std::max(1,o.h-1)*s.sz;
        const double radius=std::min(width,depth)*std::max(.0001,o.num("radius",.36));
        const double amp=s.rise*o.num("amplitude",.38),pinch=o.num("pinch",.32);
        map([&](int,double u,double v,Point p) {
            const double x=(u-cx)*width/radius,z=(v-cz)*depth/radius;
            const double a=c*x+sn*z,b=c*z-sn*x;
            if(kind==3) {
                const double h=ease(.5-3*a);
                const double shift=pinch*radius*std::sin(turn*.5*h);
                return p+Point{shift*c,amp*h,shift*sn};
            }
            const double r=kind==2?std::max(std::abs(a),std::abs(b)):
                kind==1?std::sqrt(std::sqrt(sq(a*a)+sq(b*b))):std::hypot(a,b);
            const double h=kind==2?ease((1-r)*7):kind==1?std::pow(unit(1-sq(r*r)),.25):std::sqrt(unit(1-r*r));
            return p+Point{x*radius*pinch*h,amp*h,z*radius*pinch*h};
        });
    } else if(type=="vdm_displace") {
        const auto guide=s.input("guide");
        const double distance=o.num("distance",6),el=o.num("elevation",25)*turn/360;
        const bool bipolar=o.num("bipolar")!=0;
        const Point axis{c*std::cos(el),std::sin(el),sn*std::cos(el)};
        map([&](int k,double,double,Point p){
            const Point normal=s.normal(k);
            const double g=readAt(guide,k,1);
            const Point dir=mode==1?Point{normal.x,0,normal.z}:mode==2?axis:
                mode==3?(axis-normal*axis.dot(normal)).normal({0,0,0}):normal;
            return p+dir*(distance*(bipolar?2*g-1:g));
        });
    } else if(type=="vdm_noise") {
        const unsigned seed=unsigned(int(o.num("seed",42)));
        const int octaves=std::clamp(int(o.num("octaves",3)),1,8);
        map([&](int k,double,double,Point p) {
            auto at=[&](unsigned channel) {
                double total=0,weight=0,w=1;
                for(int i=0;i<octaves;++i,w*=.5) {
                    total+=vdm::noise((s.base(k)+p)*(1/(scale*w)),seed+channel+unsigned(i)*7919u)*w;
                    weight+=w;
                }
                return total*strength/weight;
            };
            if(mode==1)return p+s.normal(k)*at(0);
            return p+Point{at(27),mode==2?0:at(0),at(81)};
        });
    } else if(type=="vdm_detail")vdm::detail(s,field);
    else if(type=="vdm_repair"||type=="vdm_optimize")vdm::relax(s,field,type=="vdm_repair");
    else if(type=="vdm_analyze") {
        o.map([&](int k,int,int,double,double,double){
            const auto area=s.area(k),n=area.normal({0,1,0});
            switch(field) {
            case 1:return n.x;
            case 2:return n.y;
            case 3:return n.z;
            case 4:return double(s.folded(k));
            case 5:return unit(strength*std::abs(std::log2(std::max(1.e-8,area.length()))));
            case 6:return area.length();
            default:return unit(strength*std::acos(unit(n.y))*4/turn);
            }
        },false);
    } else if(type=="vdm_compare") {
        const vdm::Surface b(o,true);
        o.map([&](int k,int,int,double,double,double){
            const auto d=s.offset(k)-b.offset(k);
            switch(field) {
            case 1:return d.length();
            case 2:return d.y;
            case 3:return std::hypot(d.x,d.z);
            case 4:return std::acos(std::clamp(s.normal(k).dot(b.normal(k)),-1.,1.))*2/turn;
            case 5:return d.dot(b.normal(k));
            default:return unit(d.length()/scale);
            }
        },false);
    } else if(type=="vdm_remap"&&mode==1) {
        const auto *sample=s.input("sample");
        const int boundary=int(o.num("boundary"));
        o.map([&](int k,int,int,double u,double v,double){
            const auto d=s.offset(k);
            u+=d.x/(s.sx*std::max(1,o.w-1));v+=d.z/(s.sz*std::max(1,o.h-1));
            return field==1?double(u>=0&&u<=1&&v>=0&&v<=1):o.sample(sample?sample:s.h,u,v,boundary);
        },false);
    } else if(type=="vdm_to_hf"||type=="vdm_remap")vdm::project(s,field,type=="vdm_remap");
    else return false;
    return true;
}

// OBJ is Y-up with local X/Z and absolute vertical placement. PFM stores
// displacement in XYZ block units, bottom scanline first, little endian.
inline bool exportVectorSurface(const QString &path,const Op &o) {
    const bool obj=path.endsWith(".obj",Qt::CaseInsensitive);
    auto fail=[&](const QString &error){o.error=error;return false;};
    if(!obj&&!path.endsWith(".pfm",Qt::CaseInsensitive))return fail("矢量导出请选择 OBJ 网格或 PFM 浮点位移");
    const vdm::Surface s(o);
    if(o.w<1||o.h<1||!s.h)return fail("矢量导出缺少表面高度");
    for(auto src:{s.h,s.x,s.z})if(src&&src->size()!=size_t(o.w)*o.h)return fail("矢量网格尺寸不一致");
    if(o.stop.load())return fail("已取消矢量导出");
    QSaveFile file(path);
    if(!file.open(QIODevice::WriteOnly))return fail(file.errorString());
    QByteArray data;
    auto flush=[&](){
        if(o.stop.load())return fail("已取消矢量导出");
        if(file.write(data)!=data.size())return fail(file.errorString());
        data.clear();
        return true;
    };
    auto xyz=[&](vdm::Point p) {
        for(double v:{p.x,p.y,p.z}) {
            if(obj) {
                data+=' ';data+=QByteArray::number(v,'g',12);
            } else {
                const quint32 bits=qToLittleEndian(std::bit_cast<quint32>(float(v)));
                data.append(reinterpret_cast<const char *>(&bits),4);
            }
        }
        if(obj)data+='\n';
    };
    if(!obj)data="PF\n"+QByteArray::number(o.w)+" "+QByteArray::number(o.h)+"\n-1.0\n";
    for(int pass=0;pass<(obj?3:1);++pass)for(int row=0;row<o.h;++row) {
        const int j=obj?row:o.h-1-row;
        for(int i=0;i<o.w;++i) {
            const int k=j*o.w+i;
            if(!pass) {
                auto p=s.offset(k);
                if(!std::isfinite(p.x+p.y+p.z))return fail("矢量表面含无效数值");
                if(obj) {data+='v';p=p+s.base(k);p.y+=o.low;}
                xyz(p);
            } else if(pass==1) {
                data+="vn";xyz(s.normal(k));
            } else if(i+1<o.w&&j+1<o.h) {
                auto face=[&](int a,int b,int c) {
                    data+='f';
                    for(int idx:{a,b,c}) {
                        const auto id=QByteArray::number(idx+1);
                        data+=' ';data+=id;data+="//";data+=id;
                    }
                    data+='\n';
                };
                face(k,k+o.w+1,k+1);
                face(k,k+o.w,k+o.w+1);
            }
        }
        if(!flush())return false;
    }
    return file.commit()||fail(file.errorString());
}
} // namespace wb::terrain
