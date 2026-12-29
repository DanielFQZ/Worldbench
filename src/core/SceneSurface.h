#pragma once
#include "World.h"
#include <QColor>
#include <cmath>
namespace wb {
inline QRectF layerBounds(const World &w,const PcgVolume &v) {
    if(v.scope=="scene")return {double(w.originX),double(w.originZ),double(w.width),double(w.depth)};
    if(v.scope=="terrain") {
        for(const auto &i:w.heights.instances)if(i.id==v.sourceId && i.enabled && !i.libraryOnly)return i.bounds();
        return {};
    }
    return v.footprint();
}
inline double layerMask(const World &w,const PcgVolume &v,const PcgVolumeMask &shape,
                        const QVector3D &local,int x,int z) {
    if(v.scope=="scene")return v.strength;
    if(v.scope=="terrain") {
        for(const auto &i:w.heights.instances)if(i.id==v.sourceId && !i.libraryOnly && i.enabled && w.heights.allowsTerrain(i,x,z)) {
            double y,u,t,a;
            if(!i.surface(x,z,y,u,t,a))return 0;
            if(v.transition>0)a*=std::clamp(std::min({u*i.width,(1-u)*i.width,t*i.depth,(1-t)*i.depth})/v.transition,0.,1.);
            return v.opacityAt(a);
        }
        return 0;
    }
    return v.opacityAt(shape.sample(local));
}
// Compose RGB in the same order as height. A missing plane cannot darken a lower contributor.
inline void sampleAlbedo(const World &w,PcgSample &s,const QString &source) {
    const int x=int(s.x),z=int(s.z),k=w.column(x,z);
    double elevation=w.heights.rawBase(k)+(w.heights.foundation?w.heights.foundation->heights.get(k):0);
    double color[3]{},coverage=0;
    for(const auto &i:w.heights.instances) {
        if(!i.enabled || i.libraryOnly || !w.heights.allowsTerrain(i,x,z))continue;
        double y,u,v,alpha;
        if(!i.surface(x,z,y,u,v,alpha) || alpha<=0)continue;
        int mode=i.effectiveBlend();
        const double delta=y-elevation;
        elevation=i.apply(elevation,x,z);
        if(!source.isEmpty() && source!=i.id)continue;
        if(source.isEmpty()) {
            if((mode==2 && delta<0) || (mode==3 && delta>0))continue;
            if(mode==4)alpha*=std::clamp(.5+.5*(i.inverted?-delta:delta)/std::max(1,i.blendSmoothness),0.,1.);
        }
        s.contribution=std::lerp(s.contribution,1.,alpha);
        if(!i.hasAlbedo())continue;
        for(int j=0;j<3;++j)color[j]=std::lerp(color[j],i.material[6+j]->sample(u,v),alpha);
        coverage=std::lerp(coverage,1.,alpha);
    }
    if(coverage>0)s.albedo=qRgb(qRound(255*color[0]/coverage),qRound(255*color[1]/coverage),qRound(255*color[2]/coverage));
}
inline void sceneRelief(PcgSample &s,int left,int right,int back,int front) {
    const double h=s.height;
    s.gradientX=(right-left)*.5;
    s.gradientZ=(front-back)*.5;
    s.slope=std::atan(std::hypot(s.gradientX,s.gradientZ))*57.295779513;
    double x=h-(left+right)*.5,z=h-(front+back)*.5;
    s.curvature=std::tanh((x+z)*.5);
    s.roughness=std::tanh(std::hypot(x,z)*.5);
    s.drainage=(std::max(0.,-x)+std::max(0.,-z))/(2+std::abs(x)+std::abs(z));
}
// Euclidean distance in OKLab. Cache candidate conversions before processing a strip.
struct BlockTone {
    double l,a,b;
    static BlockTone from(QRgb rgb) {
        static const auto decode=[]{
            std::array<double,256> table{};
            for(int k=0;k<256;++k) {
                double c=k/255.;
                table[k]=c<=.04045?c/12.92:std::pow((c+.055)/1.055,2.4);
            }
            return table;
        }();
        double r=decode[qRed(rgb)],g=decode[qGreen(rgb)],b=decode[qBlue(rgb)];
        double x=std::cbrt(.41222147*r+.53633254*g+.05144599*b);
        double y=std::cbrt(.2119035*r+.68069955*g+.10739696*b);
        double z=std::cbrt(.08830246*r+.28171884*g+.6299787*b);
        return {.21045426*x+.79361779*y-.00407205*z,1.9779985*x-2.4285922*y+.4505937*z,
                .025904*x+.78277177*y-.80867577*z};
    }
    static BlockTone match(QRgb color,bool rgb) {
        return rgb?BlockTone{qRed(color)/255.,qGreen(color)/255.,qBlue(color)/255.}:from(color);
    }
    double distance(const BlockTone &o) const {
        return (l-o.l)*(l-o.l)+(a-o.a)*(a-o.a)+(b-o.b)*(b-o.b);
    }
};
inline QRgb surfaceTone(const World &w,const QString &name) {
    static const QHash<QString,QRgb> defaults{{"stone",0x818181},{"grass_block",0x749747},{"sand",0xdecf97},
        {"dirt",0x856044},{"gravel",0x887f7b},{"terracotta",0x9e6347},{"sandstone",0xd9ca9b},
        {"red_sand",0xc46e30},{"red_terracotta",0x913b2e},{"orange_terracotta",0xb05429},
        {"obsidian",0x191126},{"snow_block",0xf5fbfe},{"stone_bricks",0x79797b},{"oak_planks",0xa68654},
        {"andesite",0x898989},{"granite",0x956858},{"diorite",0xbcbcbc},{"basalt",0x535159},
        {"clay",0x9da5af},{"moss_block",0x566e31},{"mud",0x403b40},{"podzol",0x6f4926},
        {"coarse_dirt",0x79583f},{"tuff",0x6c6d65},{"deepslate",0x48484e},{"calcite",0xdedfdc},
        {"packed_mud",0x8e674d},{"rooted_dirt",0x90684b},{"blackstone",0x2d262d},
        {"gray_terracotta",0x3d302c},{"brown_terracotta",0x502f20},{"light_gray_terracotta",0x8a6b5e},
        {"red_sandstone",0xb75d24},{"smooth_basalt",0x49494f}};
    QString path=name.section('[',0,0).section(':',-1);
    auto fallback=defaults.value(path,0x808080)|0xff000000;
    if(!w.assets || w.assets->atlas.isNull())return fallback;
    auto found=w.assets->catalog.constFind("minecraft:"+path);
    if(found==w.assets->catalog.cend())return fallback;
    auto model=w.assets->model(found->defaults);
    if(!model || model->fallback)return fallback;
    const auto &atlas=w.assets->atlas;
    for(const auto &f:model->faces)if(f.normal.y()>.95f) {
        QVector3D sum;int count=0;
        for(int i=0;i<8;++i)for(int j=0;j<8;++j){
            auto uv=f.uv[0]+(f.uv[1]-f.uv[0])*((i+.5f)/8)+(f.uv[3]-f.uv[0])*((j+.5f)/8);
            auto c=atlas.pixelColor(std::clamp(int(uv.x()*atlas.width()),0,atlas.width()-1),
                                    std::clamp(int(uv.y()*atlas.height()),0,atlas.height()-1));
            if(c.alpha()<128)continue;
            sum+=QVector3D(c.red(),c.green(),c.blue())*f.color.toVector3D();++count;
        }
        if(count)return qRgb(qBound(0,qRound(sum.x()/count),255),qBound(0,qRound(sum.y()/count),255),qBound(0,qRound(sum.z()/count),255));
    }
    return fallback;
}
inline QRgb columnTone(const World &w, int x, int z, int h, bool continuous, QHash<int, QRgb> &swatches) {
    const int u=x-w.originX, v=z-w.originZ;
    int b=-1;
    if (w.generated) {
        const auto &tiles=w.generated->paint;
        auto it=tiles.find(GeneratedCreation::tileKey(u,v));
        if(it!=tiles.end()) {
            const auto &tile=*it->second;
            int offset=GeneratedCreation::tileIndex(u,v);
            if(continuous && !tile.baseColors.empty() && tile.baseColors[offset])
                return tile.baseColors[offset];
        }
        if(const auto *top=w.generated->paintAt(u,h,v))b=int(*top);
    }
    if(continuous) {
        PcgSample s;
        s.x=x; s.z=z;
        sampleAlbedo(w,s,{});
        if(s.albedo>=0)return QRgb(s.albedo);
    }
    if(b<0)b=int(w.block(x,h,z));
    if(b<0 || b>=int(w.palette.size()))return qRgb(96,96,96);
    if(!swatches.contains(b))swatches[b]=surfaceTone(w,w.palette[b].name);
    QRgb c=swatches[b];
    if(b==Grass) {
        auto rgb=w.grassColor({float(qRed(c)),float(qGreen(c)),float(qBlue(c)),1},x,z);
        return qRgb(qBound(0,qRound(rgb.x()),255),qBound(0,qRound(rgb.y()),255),qBound(0,qRound(rgb.z()),255));
    }
    return c;
}
} // namespace wb
