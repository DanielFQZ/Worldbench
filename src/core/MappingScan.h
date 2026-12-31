#pragma once
#include "MemoryBudget.h"
#include "SceneSurface.h"
#include <QUuid>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <vector>

namespace wb {
struct MappingScanResult {
    QJsonArray colors; // Additional sRGB targets only. Never replace the caller's rows.
    qint64 samples=0;
    int distinct=0;
    bool cancelled=false;
    QString error;
};

namespace mapping_scan {
inline bool validPlane(const TerrainInstance::Image &p) {
    return p && p->width>0 && p->depth>0 && p->width<=MaxHeightmapEdge && p->depth<=MaxHeightmapEdge &&
           p->values.size()==size_t(p->width)*p->depth;
}
inline bool hasColor(const TerrainInstance &t) {
    if(!validPlane(t.image) || (t.coverage && !validPlane(t.coverage)) || (t.mask && !validPlane(t.mask)))
        return false;
    for(int i=6;i<=8;++i) {
        const auto &p=t.material[i];
        if(!validPlane(p) || p->width!=t.image->width || p->depth!=t.image->depth)return false;
    }
    return true;
}
inline const TerrainInstance *terrain(const World &w,const QString &id) {
    if(!id.isEmpty())for(const auto &t:w.heights.instances)
        if(t.matchesSource(id))return hasColor(t)?&t:nullptr;
    return nullptr;
}
inline bool contributes(const TerrainInstance &t) {
    return t.enabled && !t.libraryOnly && t.opacity>0 && hasColor(t);
}
inline int colorOutputs(const World &w,const QString &id,QString &error) {
    const auto *graph=libraryGraph(w.creation,id);
    PcgPlan plan;
    if(!graph || !graph->enabled || !compileGraph(*graph,plan,error))return 0;
    int count=0;
    for(const auto &out:plan.instructions)
        if(out.type=="output_surface" && out.t>=0 && plan.instructions[out.t].op==PcgInstruction::Op::ColorBlocks)
            ++count;
    return count;
}

// Count all 24-bit colours exactly in 2 MiB. Only the consolidation pass
// uses bins. Keep an observed colour in each bin, favouring its majority.
class Histogram {
    struct Bin { uint32_t count=0, balance=0, rgb=0; };
    std::vector<uint64_t> seen;
    std::vector<Bin> bins;
  public:
    qint64 samples=0;
    int distinct=0;
    Histogram():seen(1<<18),bins(1<<18){}
    void add(uint32_t color) {
        const uint32_t rgb=color&0xffffff;
        ++samples;
        auto &word=seen[rgb>>6];
        const uint64_t bit=uint64_t(1)<<(rgb&63);
        if(!(word&bit)) { word|=bit; ++distinct; }
        auto &entry=bins[((rgb>>6)&0x3f000)|((rgb>>4)&0xfc0)|((rgb>>2)&63)];
        ++entry.count;
        if(!entry.balance)entry.rgb=rgb;
        if(rgb==entry.rgb)++entry.balance;
        else --entry.balance;
    }
    QJsonArray consolidate(const QJsonArray &existing,int limit,const std::atomic_bool &stop) const {
        struct Point {
            BlockTone tone;
            double weight, distance;
            int rgb;
        };
        std::vector<Point> points;
        points.reserve(std::min(int(bins.size()),distinct));
        for(size_t i=0;i<bins.size();++i) {
            if(!(i&4095) && stop.load())return {};
            const auto &b=bins[i];
            if(b.count)points.push_back({BlockTone::from(b.rgb),std::sqrt(double(b.count)),2.,int(b.rgb)});
        }
        auto include=[&](int rgb) {
            const auto target=BlockTone::from(rgb);
            for(auto &p:points)p.distance=std::min(p.distance,p.tone.distance(target));
        };
        for(const auto &v:existing) {
            if(stop.load())return {};
            const int rgb=v.isObject()?v.toObject()["color"].toInt(-1):v.toInt(-1);
            if(rgb>=0 && rgb<=0xffffff)include(rgb);
        }
        // Start with the dominant bin if the table is empty. Then spread
        // representatives over OKLab, tempering the influence of rare noise.
        // Treat nearby swatches on opposite bin boundaries as one colour.
        constexpr double separation=.02;
        QJsonArray result;
        while(result.size()<limit && !stop.load()) {
            int rgb=-1;
            double best=0;
            for(const auto &p:points) {
                if(p.distance<separation*separation)continue;
                const double score=p.weight*p.distance;
                if(score>best) { best=score; rgb=p.rgb; }
            }
            if(rgb<0)break;
            result.append(rgb);
            include(rgb);
        }
        return result;
    }
};

inline void scanTerrain(const TerrainInstance &t,Histogram &hist,const std::atomic_bool &stop) {
    const int width=t.image->width,depth=t.image->depth;
    // An imported opacity mask can have a different resolution from the bake.
    auto covered=[&](const TerrainInstance::Image &mask,size_t k) {
        if(!mask)return true;
        if(mask->width==width && mask->depth==depth)return mask->values[k]!=0;
        return mask->sample(double(k%width)/std::max(1,width-1),double(k/width)/std::max(1,depth-1))>0;
    };
    for(size_t k=0;k<t.image->values.size();++k) {
        if(!(k&4095) && stop.load())return;
        if(!covered(t.coverage,k) || !covered(t.mask,k))continue;
        auto channel=[&](int j) { return (uint32_t(t.material[j]->values[k])*255+32767)/65535; };
        hist.add(qRgb(channel(6),channel(7),channel(8)));
    }
}

// A missing mapped colour can reveal terrain RGB in a scene scan. Never
// substitute a block, its resource swatch, biome tint or viewport lighting.
inline void scanScene(const World &w,bool withTerrain,Histogram &hist,const std::atomic_bool &stop) {
    QRect fallback;
    if(withTerrain)for(const auto &t:w.heights.instances)if(contributes(t))
        fallback|=t.bounds().toAlignedRect().adjusted(-1,-1,1,1);
    const auto scan=[&](const QRect &rect) {
        for(int z=rect.top();z<=rect.bottom();++z) {
            if(stop.load())return;
            for(int x=rect.left();x<=rect.right();) {
                if(stop.load())return;
                const int u=x-w.originX,v=z-w.originZ;
                const int end=std::min(rect.right()+1,x+64-(u&63));
                const GeneratedCreation::PaintTile *tile=nullptr;
                if(w.generated) {
                    auto it=w.generated->paint.find(GeneratedCreation::tileKey(u,v));
                    if(it!=w.generated->paint.end() && it->second && it->second->baseColors.size()==4096)
                        tile=it->second.get();
                }
                if(!tile && !fallback.intersects(QRect(x,z,end-x,1))) { x=end; continue; }
                for(;x<end;++x) {
                    const auto color=tile?tile->baseColors[GeneratedCreation::tileIndex(x-w.originX,v)]:0;
                    if(color)hist.add(color);
                    else if(fallback.contains(x,z)) {
                        PcgSample sample;
                        sample.x=x; sample.z=z;
                        sampleAlbedo(w,sample,{});
                        if(sample.albedo>=0)hist.add(QRgb(sample.albedo));
                    }
                }
            }
        }
    };
    // Regions have disjoint chunk ownership. Include unloaded regions as
    // export does, while skipping holes in the scene's bounding rectangle.
    if(w.heights.partitions) {
        for(const auto &r:w.heights.partitions->regions) {
            if(stop.load())return;
            scan(r.area);
        }
    } else scan({w.originX,w.originZ,w.width,w.depth});
}

std::shared_ptr<const GeneratedCreation> generateColors(World &copy,QString &error,const CreationProgress &progress);
inline void scanGraph(const World &w,const QString &id,Histogram &hist,const std::atomic_bool &stop,QString &error) {
    const int outputs=colorOutputs(w,id,error);
    if(!outputs) {
        if(error.isEmpty())error="地表图没有已连接到地表输出的颜色转方块节点";
        return;
    }
    // Evaluate real output gates, edit fields, masks and instance overrides.
    // An unplaced graph gets the current scene as its evaluation domain.
    World copy=w;
    copy.generated.reset();
    copy.creation.presets.clear();
    auto &volumes=copy.creation.volumes;
    const auto *graph=libraryGraph(w.creation,id);
    // A saved range points at a graph, but has its own footprint and overrides.
    // Do not merge other placements of that graph into the selected range.
    std::erase_if(volumes,[&](const auto &v){return id!=graph->id || v.graphId!=graph->id;});
    if(volumes.empty()) {
        PcgVolume v;
        v.graphId=graph->id;
        v.scope="scene";
        v.min={float(w.originX),World::MinY,float(w.originZ)};
        v.max={float(w.originX+w.width),World::MaxY,float(w.originZ+w.depth)};
        for(const auto &a:copy.creation.pcgAssets)if(a.id==id)v=a.volume;
        v.id=QUuid::createUuid().toString(QUuid::WithoutBraces);
        if(v.seedDomain.isEmpty())v.seedDomain=id;
        volumes.push_back(v);
    }
    uint64_t columns=0;
    for(const auto &v:volumes)if(v.enabled && v.visible) {
        const auto area=layerBounds(copy,v).toAlignedRect().intersected({w.originX,w.originZ,w.width,w.depth});
        if(!area.isEmpty())columns+=uint64_t(area.width())*area.height();
    }
    if(!columns)return;
    const uint64_t bytes=columns*(8+outputs*sizeof(GeneratedCreation::PaintTile::Layer));
    if(bytes>terrainMemoryBudget(physicalMemoryBytes(),15)) {
        error="地表图扫描预计超出内存预算，请缩小图的作用范围";
        return;
    }
    if(stop.load())return;
    copy.generated=generateColors(copy,error,[&](int,const QString &){return !stop.load();});
    if(!copy.generated || stop.load())return;
    scanScene(copy,false,hist,stop);
}
} // namespace mapping_scan

inline bool canScanMappingColors(const World &w,const QString &kind,const QString &id) {
    if(kind=="terrain")return mapping_scan::terrain(w,id)!=nullptr;
    if(kind=="graph") {
        QString error;
        return mapping_scan::colorOutputs(w,id,error)>0;
    }
    if(kind!="scene")return false;
    if(std::any_of(w.heights.instances.begin(),w.heights.instances.end(),mapping_scan::contributes))return true;
    if(w.generated)for(const auto &[key,tile]:w.generated->paint)
        if(tile && !tile->baseColors.empty())return true;
    return false;
}

inline MappingScanResult scanMappingColors(const World &w,const QString &kind,const QString &id,
                                           const QJsonArray &existing,int limit,const std::atomic_bool &stop) {
    MappingScanResult result;
    if(stop.load()) { result.cancelled=true; return result; }
    limit=std::min(limit,MaxMappingCandidates-int(existing.size()));
    if(limit<=0) { result.error="请预留至少一个目标色位置（最多 256 项）"; return result; }
    mapping_scan::Histogram hist;
    if(kind=="terrain") {
        if(auto *t=mapping_scan::terrain(w,id))mapping_scan::scanTerrain(*t,hist,stop);
        else result.error="地形缺少完整的已构建颜色输出";
    } else if(kind=="scene")mapping_scan::scanScene(w,true,hist,stop);
    else if(kind=="graph")mapping_scan::scanGraph(w,id,hist,stop,result.error);
    else result.error="未知的颜色扫描来源";
    if(!stop.load() && result.error.isEmpty()) {
        result.samples=hist.samples;
        result.distinct=hist.distinct;
        if(!hist.samples)result.error="范围内没有连续颜色，请检查颜色输出、遮罩和作用范围";
        else result.colors=hist.consolidate(existing,limit,stop);
    }
    if(stop.load()) { result={}; result.cancelled=true; }
    return result;
}
} // namespace wb
