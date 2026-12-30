#pragma once
#include "World.h"
#include <QColor>
#include <QJsonArray>
#include <QJsonObject>
#include <cmath>
namespace wb {
inline QRectF layerBounds(const World &w,const PcgVolume &v) {
    if(v.scope=="scene")return {double(w.originX),double(w.originZ),double(w.width),double(w.depth)};
    if(v.scope=="terrain") {
        QRectF bounds;
        for(const auto &i:w.heights.instances)
            if(i.matchesSource(v.sourceId) && i.enabled && !i.libraryOnly)bounds|=i.bounds();
        return bounds;
    }
    return v.footprint();
}
inline double layerMask(const World &w,const PcgVolume &v,const PcgVolumeMask &shape,
                        const QVector3D &local,int x,int z) {
    if(v.scope=="scene")return v.strength;
    if(v.scope=="terrain") {
        for(const auto &i:w.heights.instances)if(i.matchesSource(v.sourceId) && !i.libraryOnly && i.enabled && w.heights.allowsTerrain(i,x,z)) {
            double y,u,t,a;
            if(!i.surface(x,z,y,u,t,a))continue;
            if(v.transition>0)a*=std::clamp(std::min({u*i.domainWidth(),(1-u)*i.domainWidth(),t*i.domainDepth(),(1-t)*i.domainDepth()})/v.transition,0.,1.);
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
        if(!source.isEmpty() && !i.matchesSource(source))continue;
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
inline void sceneRelief(PcgSample &s,double h,double left,double right,double back,double front,bool features) {
    s.gradientX=(right-left)*.5;
    s.gradientZ=(front-back)*.5;
    s.slope=std::atan(std::hypot(s.gradientX,s.gradientZ))*57.295779513;
    if(!features)return;
    double x=h-(left+right)*.5,z=h-(front+back)*.5;
    s.curvature=std::tanh((x+z)*.5);
    s.roughness=std::tanh(std::hypot(x,z)*.5);
    s.drainage=(std::max(0.,-x)+std::max(0.,-z))/(2+std::abs(x)+std::abs(z));
}
template<class Column>
inline void sampleRelief(const World &w,PcgSample &sample,int x,int z,double level,
                         Column &&column,bool continuous,bool sceneFields) {
    // Evaluate slope and colour on the same surface. Extrapolate
    // a missing neighbour from the local tangent at map edges.
    auto axis=[&](int dx,int dz) {
        auto at=[&](int d) {
            return column(std::clamp(x+d*dx,w.originX,w.originX+w.width-1),
                          std::clamp(z+d*dz,w.originZ,w.originZ+w.depth-1)).level;
        };
        const bool a=!continuous || w.hasPartition(x-dx,z-dz);
        const bool b=!continuous || w.hasPartition(x+dx,z+dz);
        const double lo=a?at(-1):level, hi=b?at(1):level;
        return std::pair{a?lo:2*level-hi,b?hi:2*level-lo};
    };
    const auto [left,right]=axis(1,0);
    const auto [back,front]=axis(0,1);
    sceneRelief(sample,level,left,right,back,front,sceneFields);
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
    double distance(const BlockTone &o,bool terrain=false) const {
        // A shaded or sunlit material can have the same hue at very
        // different lightnesses. Keep plain nearest-colour matching exact.
        const double dl=l-o.l,da=a-o.a,db=b-o.b;
        if(!terrain)return dl*dl+da*da+db*db;
        // A muted swatch loses hue information. Discount the luminance
        // component and penalize lost chroma and rotation independently.
        const double saturation=a*a+b*b;
        const double loss=std::max(0.,std::sqrt(saturation)-std::sqrt(o.a*o.a+o.b*o.b));
        const double cross=a*o.b-b*o.a;
        return .72*dl*dl+da*da+db*db+1.75*loss*loss+cross*cross/(.001+saturation);
    }
};
inline QRgb surfaceTone(const World &w,const QString &name,bool side=false,bool *usedFallback=nullptr) {
    if(usedFallback)*usedFallback=true;
    static const QHash<QString,QRgb> defaults{{"stone",0x818181},{"grass_block",0x749747},{"sand",0xdecf97},
        {"dirt",0x856044},{"gravel",0x887f7b},{"terracotta",0x9e6347},{"sandstone",0xd9ca9b},
        {"red_sand",0xc46e30},{"red_terracotta",0x913b2e},{"orange_terracotta",0xb05429},
        {"obsidian",0x191126},{"snow_block",0xf5fbfe},{"stone_bricks",0x79797b},{"oak_planks",0xa68654},
        {"andesite",0x898989},{"granite",0x956858},{"diorite",0xbcbcbc},{"basalt",0x535159},
        {"clay",0x9da5af},{"moss_block",0x566e31},{"mud",0x403b40},{"podzol",0x6f4926},
        {"coarse_dirt",0x79583f},{"mossy_cobblestone",0x6b745b},{"tuff",0x6c6d65},{"deepslate",0x48484e},{"calcite",0xdedfdc},
        {"packed_mud",0x8e674d},{"rooted_dirt",0x90684b},{"blackstone",0x2d262d},
        {"gray_terracotta",0x3d302c},{"brown_terracotta",0x502f20},{"light_gray_terracotta",0x8a6b5e},
        {"red_sandstone",0xb75d24},{"smooth_basalt",0x49494f}};
    QString path=name.section('[',0,0).section(':',-1);
    auto fallback=defaults.value(path,0x808080)|0xff000000;
    if(!w.assets || w.assets->atlas.isNull())return fallback;
    const auto id=name.section('[',0,0);
    auto found=w.assets->catalog.constFind(id.contains(':')?id:"minecraft:"+path);
    if(found==w.assets->catalog.cend())return fallback;
    auto state=found->defaults;
    if(name.contains('[')) {
        BlockState selected;
        QString error;
        if(!parseCreationBlock(name,selected,error))return fallback;
        for(auto it=selected.properties.cbegin();it!=selected.properties.cend();++it)
            state.properties.insert(it.key(),it.value());
    }
    auto model=w.assets->model(state);
    if(!model || model->fallback)return fallback;
    const auto &atlas=w.assets->atlas;
    for(const auto &f:model->faces)if(side?std::abs(f.normal.y())<.05f:f.normal.y()>.95f) {
        QVector3D sum;int count=0;
        for(int i=0;i<8;++i)for(int j=0;j<8;++j){
            auto uv=f.uv[0]+(f.uv[1]-f.uv[0])*((i+.5f)/8)+(f.uv[3]-f.uv[0])*((j+.5f)/8);
            auto c=atlas.pixelColor(std::clamp(int(uv.x()*atlas.width()),0,atlas.width()-1),
                                    std::clamp(int(uv.y()*atlas.height()),0,atlas.height()-1));
            if(c.alpha()<128)continue;
            sum+=QVector3D(c.red(),c.green(),c.blue())*f.color.toVector3D();++count;
        }
        if(count && usedFallback)*usedFallback=false;
        if(count)return qRgb(qBound(0,qRound(sum.x()/count),255),qBound(0,qRound(sum.y()/count),255),qBound(0,qRound(sum.z()/count),255));
    }
    return fallback;
}
// Match the colour of the material that is actually placed. A mixture
// replaces its parent block. Marker tints and viewport lighting are display only.
struct MaterialTone {
    QRgb color;
    double spread;
    bool fallback;
    static double cost(const BlockTone &a,const BlockTone &b) {
        const double l=a.l-b.l,u=a.a-b.a,v=a.b-b.b;
        // Preserve warm/cool transitions even when the palette also
        // contains a brighter neutral stone. Compare reflectance before light.
        return .4*l*l+2.*(u*u+v*v);
    }
};
inline MaterialTone materialTone(const World &w,const QJsonObject &row,bool side=false) {
    const auto parts=row["mixture"].toArray();
    MaterialTone out{0,0,false};
    if(parts.isEmpty()) {
        out.color=surfaceTone(w,row["block"].toString(),side,&out.fallback);
        return out;
    }
    double r=0,g=0,b=0,total=0;
    std::vector<std::pair<BlockTone,double>> samples;
    samples.reserve(parts.size());
    for(const auto &part:parts) {
        const auto item=part.toObject();
        const double weight=item["weight"].toDouble();
        if(!(weight>0))continue;
        bool fallback=false;
        const auto c=surfaceTone(w,item["block"].toString(),side,&fallback);
        out.fallback|=fallback;
        samples.emplace_back(BlockTone::from(c),weight);
        r+=weight*qRed(c);
        g+=weight*qGreen(c);
        b+=weight*qBlue(c);
        total+=weight;
    }
    // Incomplete editor rows can be inspected before the transaction is validated.
    if(total<=0)return {surfaceTone(w,row["block"].toString(),side),0,true};
    out.color=qRgb(qRound(r/total),qRound(g/total),qRound(b/total));
    const auto center=BlockTone::from(out.color);
    for(const auto &[sample,weight]:samples)
        out.spread+=weight/total*MaterialTone::cost(center,sample);
    return out;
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
    if(!swatches.contains(b))swatches[b]=surfaceTone(w,w.palette[b].label());
    QRgb c=swatches[b];
    if(b==Grass || w.biomeMarkers) {
        auto rgb=w.tintSurface({qRed(c)/255.f,qGreen(c)/255.f,qBlue(c)/255.f,1},Block(b),x,z);
        return qRgb(qBound(0,qRound(rgb.x()*255),255),qBound(0,qRound(rgb.y()*255),255),qBound(0,qRound(rgb.z()*255),255));
    }
    return c;
}
} // namespace wb
