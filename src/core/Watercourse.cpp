#include "TerrainWater.h"
#include "World.h"
#include "Perlin.h"
#include "Drainage.h"
#include <QHash>
#include <QSet>
#include <QTransform>
#include <algorithm>
#include <cmath>
#include <future>
#include <stdexcept>
#include <unordered_set>
#include <queue>

namespace wb {
std::vector<WaterNode> resolvedWaterNodes(const CreationState &s) {
    auto nodes=s.waterNodes;
    if (s.riverProfiles.empty()) return nodes;
    QHash<QString,const RiverProfile *> profiles;
    for (const auto &p:s.riverProfiles) profiles.insert(p.id,&p);
    for (auto &n:nodes) if (!n.basin && n.useProfile) {
        const auto *p=profiles.value(n.profileId);
        if (!p) continue;
        n.width=p->width;n.depth=p->depth;n.bank=p->bank;n.bedLayers=p->bedLayers;
        n.bed=p->bed;n.side=p->side;n.sideWidth=p->sideWidth;n.shore=p->shore;
        n.bedGraph.clear();n.shoreGraph.clear();
    }
    return nodes;
}

int waterLevel(const World &w,const WaterNode &n) {
    const int x=qRound(n.position.x()),z=qRound(n.position.z());
    if (n.excludeSea && w.contains(x,0,z))
        return w.seaExcluded(x,z) ? w.height(x,z) : std::max(w.seaLevel,w.height(x,z));
    const int y=!n.basin && w.contains(x,0,z) ? int(w.heights[w.column(x,z)]) : qRound(n.position.y());
    return std::clamp(y,World::MinY+2,World::MaxY-2);
}

bool validateWater(const CreationState &state,QString &error) {
    const auto fail=[&](const QString &msg){error=msg;return false;};
    if (state.waterNodes.size()>4096 || state.waterEdges.size()>4096)
        return fail("水源或水道超过 4096 个，请分区编辑");
    if (state.bedEdits.size()>1000000) return fail("河床编辑超过 100 万列");
    QSet<QString> profiles;
    auto solid=[&](const QString &s) {
        BlockState b;
        return parseCreationBlock(s,b,error) && b.name!="minecraft:water" && b.name!="minecraft:lava" &&
               b.name!="minecraft:air" && !b.name.endsWith("_air");
    };
    for (const auto &p:state.riverProfiles) {
        RiverProfile check;
        if (!RiverProfile::fromJson(p.toJson(),check,error) || p.name.trimmed().isEmpty() ||
            !solid(p.bed) || (!p.shore.isEmpty() && !solid(p.shore)) ||
            (!p.side.isEmpty() && !solid(p.side))) return fail("请检查河道截面尺寸和材质");
        for (const auto &cell:p.paint) if (!solid(cell)) return fail("截面涂绘需要实体方块");
        profiles.insert(p.id);
    }
    QHash<QString,QVector3D> points;
    QHash<QString,const WaterNode *> fluid;
    for(const auto &n:state.waterNodes) {
        BlockState block;
        if (n.name.trimmed().isEmpty() || !std::isfinite(n.position.lengthSquared()) ||
            std::abs(n.position.x())>10000000 || std::abs(n.position.z())>10000000 ||
            n.position.y()<World::MinY+2 || n.position.y()>World::MaxY-2 ||
            n.width<2 || n.width>256 || n.depth<1 || n.depth>64 || n.bank<0 || n.bank>24 ||
            !parseCreationBlock(n.bed,block,error) || block.name=="minecraft:water" ||
            block.name=="minecraft:lava" || block.name=="minecraft:air" || block.name=="minecraft:cave_air" || block.name=="minecraft:void_air")
            return fail("请检查水源位置、宽度、水深和河床方块");
        if (n.sideWidth<0 || n.sideWidth>32 || n.bedLayers<1 || n.bedLayers>16 ||
            (!n.side.isEmpty() && (!parseCreationBlock(n.side,block,error) ||
             block.name=="minecraft:water" || block.name=="minecraft:lava" ||
             block.name=="minecraft:air" || block.name.endsWith("_air"))))
            return fail("请检查河床厚度、侧坡宽度和侧坡方块");
        if (!n.shore.isEmpty() && (!parseCreationBlock(n.shore,block,error) ||
            block.name=="minecraft:water" || block.name=="minecraft:lava" ||
            block.name=="minecraft:air" || block.name.endsWith("_air")))
            return fail("岸边需要实体方块");
        for (const auto &id:{n.bedGraph,n.shoreGraph}) if (!id.isEmpty()) {
            const auto *g=libraryGraph(state,id);
            if (!g || !g->surfaceMaterial) return fail("水体引用的地表着色资产不存在或类型不符");
        }
        if (!n.profileId.isEmpty() && !profiles.contains(n.profileId)) return fail("找不到河道截面资产");
        if (!n.alternate.isEmpty()) {
            auto saved=n;
            saved.alternate={};
            if (!saved.applyStyle(n.alternate,error) || saved.style()!=n.alternate ||
                !solid(saved.bed) || (!saved.side.isEmpty() && !solid(saved.side)) ||
                (!saved.shore.isEmpty() && !solid(saved.shore)) ||
                (!saved.profileId.isEmpty() && !profiles.contains(saved.profileId)))
                return fail("未启用的水系设置无效");
            for (const auto &id:{saved.bedGraph,saved.shoreGraph}) if (!id.isEmpty()) {
                const auto *g=libraryGraph(state,id);
                if (!g || !g->surfaceMaterial) return fail("未启用的水系设置引用了无效的地表着色资产");
            }
        }
        if (n.excludeSea) {
            if (n.basin || n.individual || n.useProfile || !n.profileId.isEmpty() ||
                !n.bedGraph.isEmpty() || !n.shoreGraph.isEmpty() || !n.alternate.isEmpty())
                return fail("排除海水实例不接受河湖样式或水道连接");
            continue;
        }
        auto checked=n;
        if(!checked.setFluid({},error))return false;
        fluid.insert(n.id,&n);
        points.insert(n.id,n.position);
    }
    QSet<QPair<QString,QString>> links;
    for(const auto &e:state.waterEdges) {
        if(!points.contains(e.from) || !points.contains(e.to) ||
           (e.mode!="auto" && e.mode!="river" && e.mode!="falls" && e.mode!="natural") ||
           e.maxCut<0 || e.maxCut>384 ||
           e.meander<0 || e.meander>100 || e.fallAt<5 || e.fallAt>95)
            return fail("请检查水道两端、类型和落差位置");
        if(fluid.value(e.from)->fluid()!=fluid.value(e.to)->fluid())
            return fail("同一条水系须使用统一的流体和冷却设置");
        const auto d=points.value(e.from)-points.value(e.to);
        const auto len=std::hypot(d.x(),d.z());
        if(len<2 || len>32768)return fail("两个水源的水平间距须为 2–32768 格");
        const QPair<QString,QString> key{std::min(e.from,e.to),std::max(e.from,e.to)};
        if(links.contains(key))return fail("这两个水源已经相连");
        links.insert(key);
    }
    return true;
}
namespace {
// A bounded local watershed per reach. The grid includes both authored
// endpoints exactly and can turn back along a side valley. Long reaches
// use a coarse pass followed by overlapping-scale, block-level searches.
int valleyRadius(double length,int meander) {
    if(!meander)return 0;
    return std::clamp(qRound((.9*length+8.)*meander/100.),1,512);
}
using Course=std::vector<QPointF>;
double span(QPointF v) {return std::hypot(v.x(),v.y());}
QRect valleyBounds(QPointF start,QPointF finish,int meander) {
    const int radius=valleyRadius(span(finish-start),meander);
    return QRect(start.toPoint(),finish.toPoint()).normalized().adjusted(-radius,-radius,radius,radius);
}

Course riverRoute(const World &w,const WaterNode &a,const WaterNode &b,int meander,
                  const std::function<void()> &checkpoint) {
    using namespace terrain;
    const QPointF start(a.position.x(),a.position.z()),finish(b.position.x(),b.position.z());
    const double length=span(finish-start);
    if(!meander||length<6)return {start,finish};
    const QRect limits=valleyBounds(start,finish,meander).intersected(QRect(w.originX,w.originZ,w.width,w.depth));
    if(limits.isEmpty())return {start,finish};
    // Adjacent bank probes revisit most columns of a short reach. Cache
    // only this immutable height patch, never an entire map or a past edit.
    const auto area=qint64(limits.width())*limits.height();
    constexpr int16_t unknown=INT16_MIN;
    std::vector<int16_t> samples(area<=262144 ? size_t(area) : 0,unknown);
    auto elevation=[&](int x,int z) {
        x=std::clamp(x,limits.left(),limits.right());
        z=std::clamp(z,limits.top(),limits.bottom());
        if(samples.empty())return int(w.heights[w.column(x,z)]);
        auto &sample=samples[(z-limits.top())*limits.width()+x-limits.left()];
        if(sample==unknown)sample=w.heights[w.column(x,z)];
        return int(sample);
    };
    const int y0=waterLevel(w,a),y1=waterLevel(w,b);
    const int shoulder=std::clamp((a.width+b.width+2)/4,1,12);
    const double grade=std::clamp((y0-y1)/length+.12,.22,.95);
    auto search=[&](QPointF from,QPointF to,QRect bounds,int step) -> Course {
        checkpoint();
        auto axis=[&](int low,int high,int p,int q) {
            std::vector<int> v;
            for(int k=low;k<=high;k+=step)
                if(std::abs(k-p)>step/2 && std::abs(k-q)>step/2)v.push_back(k);
            v.push_back(p);
            if(q!=p)v.push_back(q);
            std::sort(v.begin(),v.end());
            return v;
        };
        const auto xs=axis(bounds.left(),bounds.right(),qRound(from.x()),qRound(to.x()));
        const auto zs=axis(bounds.top(),bounds.bottom(),qRound(from.y()),qRound(to.y()));
        const int cols=int(xs.size()),rows=int(zs.size()),n=cols*rows;
        auto index=[&](QPointF p) {
            return int(std::lower_bound(xs.begin(),xs.end(),qRound(p.x()))-xs.begin())+
                   int(std::lower_bound(zs.begin(),zs.end(),qRound(p.y()))-zs.begin())*cols;
        };
        const int src=index(from),dst=index(to);
        if(src==dst || n<3)return {from,to};
        Grid ground(n),bank(n);
        bool flat=true;
        for(int z=0;z<rows;++z) {
            if(!(z%32))checkpoint();
            for(int x=0;x<cols;++x) {
                const int i=z*cols+x,px=xs[x],pz=zs[z];
                int h=elevation(px,pz);
                // Route through lake interiors at their water level. Do not
                // charge the lake outlet for climbing out of its submerged bed.
                if(a.basin && h<y0 && std::hypot(px-start.x(),pz-start.y())<=a.width)h=y0;
                if(b.basin && h<y1 && std::hypot(px-finish.x(),pz-finish.y())<=b.width)h=y1;
                ground[i]=float(h);
                flat=flat && ground[i]==ground[0];
                const int left=elevation(px-shoulder,pz),right=elevation(px+shoulder,pz);
                const int above=elevation(px,pz-shoulder),below=elevation(px,pz+shoulder);
                const int top=std::max({left,right,above,below});
                const int low=std::min({left,right,above,below});
                bank[i]=float(std::min(80.,.08*sq(std::max(0,top-h-shoulder))+
                                              .45*sq(std::max(0,h-low-shoulder))));
            }
        }
        if(flat)return {from,to};
        if(from==start)ground[src]=float(y0);
        if(to==finish)ground[dst]=float(y1);
        Drainage basin;
        const std::atomic_bool stop{false};
        if(!route(ground,cols,rows,nullptr,nullptr,nullptr,0,stop,basin,checkpoint))
            throw std::runtime_error("局部汇流分析失败");
        for(int i=0;i<n;++i) {
            const double rise=std::max(0.f,ground[i]-y0),dip=std::max(0.f,y1-ground[i]);
            // Drainage supplies a preference, not a requirement to flow to
            // the edge of the analysis patch instead of the specified node.
            const double runoff=std::min(1.,std::log1p(basin.flow[i])*.15);
            bank[i]+=float(1.-.4*runoff+.32*rise*rise+.18*dip*dip+
                           .4*std::min(20.f,basin.filled[i]-ground[i]));
        }
        using Entry=std::pair<double,int>;
        std::priority_queue<Entry,std::vector<Entry>,std::greater<Entry>> pending;
        std::vector<double> cost(n,1.e30);
        std::vector<int> parent(n,-1);
        auto remaining=[&](int i) {
            return .5*std::hypot(xs[i%cols]-xs[dst%cols],zs[i/cols]-zs[dst/cols]);
        };
        cost[src]=0;
        pending.emplace(remaining(src),src);
        size_t popped=0;
        while(!pending.empty()) {
            if(!(popped++%2048))checkpoint();
            const auto [score,i]=pending.top();pending.pop();
            if(i==dst)break;
            if(score>cost[i]+remaining(i))continue;
            int x=i%cols,z=i/cols;
            for(int dz=-1;dz<=1;++dz)for(int dx=-1;dx<=1;++dx) {
                if(!(dx||dz)||x+dx<0||x+dx>=cols||z+dz<0||z+dz>=rows)continue;
                int j=i+dx+dz*cols;
                const double d=std::hypot(xs[x+dx]-xs[x],zs[z+dz]-zs[z]);
                const double drop=ground[i]-ground[j];
                const double up=std::max(0.,-drop);
                // A large drop is expensive even downhill. A staircase of
                // single-block steps and a side valley beat one vertical wall.
                const double abrupt=std::max(0.,drop-std::max(1.,d*grade));
                const double turn=parent[i]!=-1 && i-parent[i]!=j-i?.28:0.;
                const double distance=d*(.5*(bank[i]+bank[j])+turn-(basin.down[i]==j?.09:0.));
                const double candidate=cost[i]+distance+up*6.+(up*up*20.+abrupt*abrupt*12.)/d;
                if(candidate>=cost[j])continue;
                cost[j]=candidate;
                parent[j]=i;
                pending.emplace(candidate+remaining(j),j);
            }
        }
        Course result;
        for(int i=dst;i>=0;i=parent[i])result.emplace_back(xs[i%cols],zs[i/cols]);
        std::reverse(result.begin(),result.end());
        result.front()=from;result.back()=to;
        return result;
    };
    // Bound analysis and refinement independently of world area.
    int step=1;
    while((limits.width()/step+3LL)*(limits.height()/step+3LL)>70000)++step;
    Course coarse=search(start,finish,limits,step);
    if(step==1)return coarse;
    int remainingCells=150000;
    if(coarse.size()==2) {
        // A flat coarse pass can miss an entire one-block ridge between
        // sample rows. Check the actual stamp centres before taking the
        // straight shortcut. Spend only the existing refinement allowance.
        if(a.basin || b.basin || y0!=y1)return coarse;
        const QRect direct=QRect(start.toPoint(),QSize(1,1))|QRect(finish.toPoint(),QSize(1,1));
        for(int pad=64;pad>=8;pad/=2) {
            const auto rect=direct.adjusted(-pad,-pad,pad,pad).intersected(limits);
            if((rect.width()+3LL)*(rect.height()+3LL)>remainingCells)continue;
            const int count=int(std::ceil(length*1.5));
            for(int i=1;i<count;++i) {
                if(!(i%1024))checkpoint();
                const auto point=start+(finish-start)*(double(i)/count);
                if(std::abs(elevation(qRound(point.x()),qRound(point.y()))-y0)>1)
                    return search(start,finish,rect,1);
            }
            break;
        }
        return coarse;
    }
    Course fine{start};
    for(size_t i=0;i+1<coarse.size();) {
        const size_t j=std::min(i+10,coarse.size()-1);
        QRect rect;
        for(size_t k=i;k<=j;++k)rect|=QRect(coarse[k].toPoint(),QSize(1,1));
        const int pad=step*2;
        rect=rect.adjusted(-pad,-pad,pad,pad).intersected(limits);
        const int budget=std::max(32,remainingCells/int(1+(coarse.size()-2-i)/10));
        int stride=1;
        while((rect.width()/stride+3LL)*(rect.height()/stride+3LL)>budget)++stride;
        if(stride>=step) {
            fine.insert(fine.end(),coarse.begin()+i+1,coarse.begin()+j+1);
        } else {
            auto part=search(coarse[i],coarse[j],rect,stride);
            fine.insert(fine.end(),part.begin()+1,part.end());
            remainingCells-=(rect.width()/stride+3)*(rect.height()/stride+3);
        }
        i=j;
    }
    return fine;
}

// Compare immutable height snapshots, including edits skipped by a cancelled
// build. A caller's most recent brush rectangle alone cannot prove reuse.
struct ValleyChanges {
    const std::function<void()> &checkpoint;
    QRect area;
    int groups=0,pages=0;

    // Copy-on-write keeps untouched groups and pages identical. Inspect only
    // changed pages, including removed ones (undo), and cap the comparison.
    bool changedColumns(const HeightDeltas &a,const HeightDeltas &b,int width,QRect &local) {
        if(&a==&b)return true;
        auto compare=[&](const auto &before,const auto &after,bool additions) {
            for(const auto &[id,group]:before) {
                if(++groups>65536)return false;
                if(!(groups%1024))checkpoint();
                const auto it=after.find(id);
                const auto *other=it==after.end()?nullptr:it->second.get();
                if(group.get()==other)continue;
                for(const auto &[p,page]:group->pages) {
                    const HeightDeltas::Page *old=nullptr;
                    if(other) {
                        const auto prev=other->pages.find(p);
                        if(prev!=other->pages.end())old=prev->second.get();
                    }
                    if(old && (additions || old==page.get()))continue;
                    if(++pages>4096)return false;
                    if(!(pages%64))checkpoint();
                    const int first=(id*HeightDeltas::GroupPages+p)*HeightDeltas::PageColumns;
                    for(int k=0;k<HeightDeltas::PageColumns;++k) {
                        if(page->values[k]==(old?old->values[k]:0))continue;
                        const int col=first+k;
                        local|=QRect(col%width,col/width,1,1);
                    }
                }
            }
            return true;
        };
        return compare(a.groups(),b.groups(),false) && compare(b.groups(),a.groups(),true);
    }
    bool instance(const TerrainInstance &a,const TerrainInstance &b) {
        if(a.libraryOnly && b.libraryOnly)return true;
        // Compare the transforms and shared rasters without scanning either
        // the texture data or voxel paint pages.
        auto current=b;
        current.edits=a.edits;
        const bool same=a.rasters()==b.rasters() && a.previewField==b.previewField && a==current;
        if(same && a.edits==b.edits)return true;
        // A tilted surface uses a vertical ray intersection. Its support is
        // height-dependent, so fall back to a cold search for these edits.
        if(a.rotationX || a.rotationZ || b.rotationX || b.rotationZ)return false;
        const auto *grid=a.edits?a.edits.get():b.edits.get();
        if(!same || (a.edits && b.edits &&
            (a.edits->width!=b.edits->width || a.edits->depth!=b.edits->depth))) {
            area|=a.bounds().toAlignedRect().adjusted(-1,-1,1,1);
            area|=b.bounds().toAlignedRect().adjusted(-1,-1,1,1);
            return true;
        }
        const HeightDeltas empty;
        QRect local;
        if(!changedColumns(a.edits?a.edits->heights:empty,b.edits?b.edits->heights:empty,grid->width,local))return false;
        if(local.isEmpty())return true;
        // A changed sample influences both neighbouring interpolation cells.
        // Project that support through the same yaw and scale as surface().
        const double dx=std::max(1,grid->width-1),dz=std::max(1,grid->depth-1);
        const QRectF uv(QPointF((local.left()-1)/dx-.5,(local.top()-1)/dz-.5),
                        QPointF((local.right()+1)/dx-.5,(local.bottom()+1)/dz-.5));
        QTransform toWorld;
        toWorld.translate(a.x+(a.width-1)*.5,a.z+(a.depth-1)*.5);
        toWorld.rotate(-a.rotationY);
        toWorld.scale(std::max(1,a.width-1)*a.scaleX/100.,std::max(1,a.depth-1)*a.scaleZ/100.);
        area|=toWorld.mapRect(uv).toAlignedRect().adjusted(-1,-1,1,1);
        return true;
    }
};
}
// Keep only raw valley paths, never stamped water columns. Width profiles,
// mouths, bed edits, cooling, and cut limits are applied on every rebuild.
struct RiverRouteCache {
    struct Parameters {
        QVector3D start,end;
        int startWidth,endWidth,meander;
        bool startLake,endLake;
        bool operator==(const Parameters &) const = default;
    };
    struct Entry {
        Parameters parameters;
        std::shared_ptr<const Course> course;
    };
    HeightField terrain;
    QRect bounds;
    int seaLevel;
    QHash<QString,Entry> paths;
    size_t bytes=0;
    explicit RiverRouteCache(const World &w):terrain(w.heights),bounds(w.originX,w.originZ,w.width,w.depth),seaLevel(w.seaLevel) {}
    bool changes(const World &w,ValleyChanges &diff) const {
        // Terrain snapshots share immutable rasters and copy-on-write edits.
        // HeightField::operator== can fall back to scanning the whole world.
        const auto &a=terrain,&b=w.heights;
        if(seaLevel!=w.seaLevel || bounds!=QRect(w.originX,w.originZ,w.width,w.depth) ||
           a.width!=b.width || a.depth!=b.depth || a.originX!=b.originX || a.originZ!=b.originZ ||
           a.seed!=b.seed || a.generator!=b.generator || a.baseHeight!=b.baseHeight ||
           a.variation!=b.variation || a.flat!=b.flat || a.dense!=b.dense ||
           a.soloTarget!=b.soloTarget || a.layers.size()!=b.layers.size() || a.instances.size()!=b.instances.size())return false;
        QRect local;
        if(a.foundation!=b.foundation) {
            const HeightDeltas empty;
            if(!diff.changedColumns(a.foundation?a.foundation->heights:empty,b.foundation?b.foundation->heights:empty,
                                    w.width,local))return false;
        }
        for(size_t i=0;i<a.layers.size();++i) {
            const auto &x=a.layers[i],&y=b.layers[i];
            if(x.id!=y.id || x.enabled!=y.enabled || !diff.changedColumns(*x.deltas,*y.deltas,w.width,local))return false;
        }
        diff.area=local.translated(w.originX,w.originZ);
        for(size_t i=0;i<a.instances.size();++i)
            if(!diff.instance(a.instances[i],b.instances[i]))return false;
        return true;
    }
};
QRect waterFootprint(const CreationState &s, const QRect &area, const CreationState *other) {
    QRect result;
    if (s.waterNodes.empty()) return result;
    QHash<QString, const WaterNode *> previous, nodes;
    QHash<QString, const WaterEdge *> oldEdges;
    const auto previousNodes=other?resolvedWaterNodes(*other):std::vector<WaterNode>{};
    const auto currentNodes=resolvedWaterNodes(s);
    if (other) {
        for (const auto &n : previousNodes) previous.insert(n.id, &n);
        for (const auto &e : other->waterEdges) oldEdges.insert(e.id, &e);
    }
    QSet<QString> changed;
    auto include = [&](QRect bounds) {
        if (area.isEmpty() || area.intersects(bounds)) result |= bounds;
    };
    auto center = [](const WaterNode &n) { return QPoint(qRound(n.position.x()), qRound(n.position.z())); };
    for (const auto &n : currentNodes) {
        if (!n.enabled) continue;
        nodes.insert(n.id, &n);
        const auto *old = previous.value(n.id);
        if (old && *old == n) continue;
        changed.insert(n.id);
        const int r = int(std::ceil(n.width * .57)) + std::max(n.bank, 1) + 2;
        include(QRect(center(n), QSize(1, 1)).adjusted(-r, -r, r, r));
    }
    for (const auto &e : s.waterEdges) {
        const auto *a = nodes.value(e.from), *b = nodes.value(e.to);
        if (!e.enabled || !a || !b) continue;
        const auto *old = oldEdges.value(e.id);
        if (old && *old == e && !changed.contains(e.from) && !changed.contains(e.to)) continue;
        // A brush inside the search area can change the selected valley.
        // For a water edit, generateCreation expands the repaint hint to the
        // actual changed columns, including both the old and new meanders.
        const int search = other ? 0 : (e.mode=="natural"||e.mode=="auto") ?
            valleyRadius(std::hypot(a->position.x()-b->position.x(),a->position.z()-b->position.z()),e.meander) :
            qRound(32. * e.meander / 100.);
        const int r = std::max(a->width, b->width) / 2 + std::max({a->bank, b->bank, 1}) + search + 3;
        include(QRect(center(*a), center(*b)).normalized().adjusted(-r, -r, r, r));
    }
    return result;
}

namespace {
struct Sample {
    double x,z,t,radius;
    int ground,level,depth,bank;
    bool mouth=false;
    // A rising approach must not stamp lake level across the upstream cap.
    double rise=0, shoreX=0, shoreZ=0, axisX=0, axisZ=0;
    int lakeLevel=0;
};
struct ChannelHit {
    double distance=2;
    int bed=0,level=0,bank=0;
    QString material, owner, style;
    int reference=-9999;
    bool side=false,painted=false,mouth=false,fallChannel=false;
    int band=-1;
    float along=0;
    int ground=0;
};
// Only lower a ridge between two submerged beds. Walk parallel grid lines
// through the actual stamped footprint, including the rounded node cap.
struct Outlet {
    QString lake,edge;
    double x,z,dx,dz,radius;
    bool rising=false;
};
void gradeOutlet(const World &w,std::unordered_map<int,ChannelHit> &hits,const Outlet &o,
                 const std::function<void()> &checkpoint) {
    // Rising approaches have a graded surface and full river depth.
    // Do not propagate a low lake bed uphill through the sill-only pass.
    if (o.rising) return;
    const bool alongX=std::abs(o.dx)>=std::abs(o.dz);
    const double major=alongX?o.dx:o.dz, minor=alongX?o.dz:o.dx;
    if (std::abs(major)<.001) return;
    const int sign=major<0?-1:1;
    const int origin=qRound(alongX?o.x:o.z);
    const double slope=minor/std::abs(major);
    const int half=int(std::ceil(o.radius*1.7))+2;
    const int length=int(std::ceil(std::abs(major)+o.radius))+2;
    std::vector<ChannelHit *> row;
    std::vector<int> lower;
    for (int lane=-half;lane<=half;++lane) {
        if (!(lane%32)) checkpoint();
        row.clear();
        const ChannelHit *lake=nullptr,*river=nullptr;
        for (int i=-half;i<=length;++i) {
            const int u=origin+sign*i;
            const int v=qRound((alongX?o.z:o.x)+i*slope)+lane;
            const int x=alongX?u:v,z=alongX?v:u;
            const auto it=w.contains(x,0,z)?hits.find(w.column(x,z)):hits.end();
            if (it==hits.end()) {
                if (!row.empty()) break;
                lake=nullptr;
                continue;
            }
            auto &h=it->second;
            if (h.distance<0 && h.owner==o.lake) {
                if (!row.empty()) break;
                lake=&h;
            } else if (h.mouth && h.owner==o.edge) {
                if (lake) row.push_back(&h);
            } else if (!row.empty()) {
                if (h.distance>=0 && !h.mouth) river=&h;
                break;
            } else lake=nullptr;
        }
        if (row.empty()) continue;
        // Track the lowest approach on either side. Their higher value is
        // the shallowest continuous passage. Never fill a deeper pool.
        lower.clear();
        int left=lake->bed;
        for (const auto *h:row) {
            left=std::min(left,h->bed);
            lower.push_back(left);
        }
        int right=river?river->bed:row.back()->bed;
        for (int i=int(row.size())-1;i>=0;--i) {
            auto &h=*row[i];
            right=std::min(right,h.bed);
            h.reference=h.bed=std::max(lower[i],right);
        }
    }
}
// Resample by travelled distance for width, depth, splits and cooling.
std::vector<Sample> path(const World &w,const WaterNode &a,const WaterNode &b,
                         const WaterEdge &edge,const std::function<void()> &checkpoint,const Course *cached=nullptr) {
    const double dx=b.position.x()-a.position.x(),dz=b.position.z()-a.position.z();
    const double length=std::hypot(dx,dz),nx=-dz/length,nz=dx/length;
    const int y0=waterLevel(w,a),y1=waterLevel(w,b);
    const auto &first=a.basin?b:a;
    const auto &last=b.basin?a:b;
    const int steps=std::max(2,int(std::ceil(length/3.)));
    const int reach=std::min(32,int(std::round(std::min(32.,length*.23)*edge.meander/100)));
    const int n=reach*2+1;
    const auto ground=[&](double x,double z){
        const int i=qRound(x),j=qRound(z);
        return w.contains(i,0,j)?int(w.heights[w.column(i,j)]):World::MaxY+1000;
    };
    std::vector<double> offset(steps+1);
    const bool natural=edge.mode=="natural"||edge.mode=="auto";
    const auto computed=natural && !cached ? riverRoute(w,a,b,edge.meander,checkpoint) : Course{};
    const auto &course=cached?*cached:computed;
    if(!natural && reach) {
        std::vector<double> prev(n,1e30),cost(n);
        std::vector<unsigned char> parent((steps+1)*n);
        prev[reach]=0;
        for(int i=1;i<=steps;++i) {
            if(!(i%128))checkpoint();
            const double t=double(i)/steps;
            const double x=a.position.x()+t*dx,z=a.position.z()+t*dz;
            const double wish=reach*(perlin2D(x/34,z/34,739)*2-1)*1.25;
            for(int j=0;j<n;++j) {
                const int shift=j-reach;
                const double h=ground(x+shift*nx,z+shift*nz);
                const double rel=h-std::lerp(y0,y1,t);
                const double valley=std::max(-3.,rel)*.8+std::abs(rel)*.45;
                const double pathBias=(shift-wish)/std::max(1,reach);
                double best=1e30;
                for(int p=std::max(0,j-3);p<=std::min(n-1,j+3);++p) {
                    const auto v=prev[p]+.42*(j-p)*(j-p);
                    if(v<best) {best=v;parent[i*n+j]=static_cast<unsigned char>(p);}
                }
                cost[j]=best+valley+pathBias*pathBias*3.;
            }
            cost.swap(prev);
        }
        int j=reach;
        for(int i=steps;i>0;--i) {offset[i]=j-reach;j=parent[i*n+j];}
        for(int pass=0;pass<3;++pass) {
            auto smooth=offset;
            for(int i=1;i<steps;++i)smooth[i]=(offset[i-1]+2*offset[i]+offset[i+1])*.25;
            offset.swap(smooth);
        }
    }
    std::vector<Sample> result;
    int count=int(std::ceil(length*1.5));
    std::vector<double> arc;
    if(natural) {
        arc.resize(course.size());
        for(size_t i=1;i<course.size();++i)arc[i]=arc[i-1]+span(course[i]-course[i-1]);
        if(arc.back()>120000.)throw std::runtime_error("自然河道绕行过长，请插入控制点");
        count=int(std::ceil(arc.back()*1.5));
    }
    size_t segment=0;
    result.reserve(count+1);
    for(int i=0;i<=count;++i) {
        const double t=double(i)/count;
        double x,z;
        if(natural) {
            const double d=t*arc.back();
            while(segment+2<arc.size() && arc[segment+1]<d)++segment;
            const auto delta=course[segment+1]-course[segment];
            const auto p=course[segment]+delta*((d-arc[segment])/(arc[segment+1]-arc[segment]));
            x=p.x();z=p.y();
        } else {
            const int k=std::min(steps-1,int(t*steps));
            const double d=std::lerp(offset[k],offset[k+1],t*steps-k);
            x=a.position.x()+dx*t+nx*d;
            z=a.position.z()+dz*t+nz*d;
        }
        // An even number of blocks is centred between columns. Interpolate
        // that half-cell offset too so a two-wide reach never becomes one.
        const double shift=std::lerp(first.width%2?0.:.5,last.width%2?0.:.5,t);
        result.push_back({x+shift,z+shift,t,std::lerp(double(first.width),double(last.width),t)*.5,ground(x,z),
            qRound(std::lerp(double(y0),double(y1),t)),qRound(std::lerp(double(first.depth),double(last.depth),t)),
            qRound(std::lerp(double(first.bank),double(last.bank),t))});
    }
    const int lip=std::clamp(qRound(count*edge.fallAt/100.),1,count);
    int previous=y0;
    for(int i=0;i<=count;++i) {
        auto &p=result[i];
        // Follow actual terrain, carve short counter-slopes. Authoring
        // a drop remains an explicit action, regardless of total fall.
        if(natural)p.level=std::clamp(p.ground,y1,previous);
        else if(edge.mode=="falls") p.level=i<lip?y0:y1;
        else if(i>0 && i<count) {
            const int local=std::clamp(p.ground,p.level-2,p.level+2);
            p.level=std::clamp(qRound(std::lerp(double(p.level),double(local),.55)),y1,previous);
        }
        previous=p.level;
    }
    if(natural && edge.meander) {
        // Approach isolated ledges from upstream. Limit excavation so a
        // genuine unbroken cliff still drains at the lip, not in mid-air.
        for(int i=count-1;i>0;--i) {
            auto &p=result[i];
            const int allowance=std::min(edge.maxCut,std::max(2,p.depth*2));
            const int floor=std::max(y1,p.ground-allowance);
            p.level=std::min(p.level,std::max(floor,result[i+1].level+1));
        }
    }
    return result;
}
} // namespace

QMap<QString,QStringList> waterSystems(const CreationState &state) {
    QHash<QString,QStringList> links;
    for (const auto &e:state.waterEdges) {
        links[e.from].append(e.to);
        links[e.to].append(e.from);
    }
    QSet<QString> seen;
    QMap<QString,QStringList> groups;
    for (const auto &n:state.waterNodes) {
        if (n.excludeSea || seen.contains(n.id)) continue;
        auto &members=groups[n.id];
        members.append(n.id);
        seen.insert(n.id);
        for (int i=0;i<members.size();++i) {
            const auto adjacent=links.value(members[i]);
            for (const auto &id:adjacent) if (!seen.contains(id)) {
                members.append(id);
                seen.insert(id);
            }
        }
    }
    return groups;
}

std::shared_ptr<const SeaExclusion> closedSeaBasins(const World &w,const std::function<void()> &checkpoint) {
    std::shared_ptr<SeaExclusion> result;
    QByteArray seen;
    std::vector<int> queue;
    size_t visited=0;
    auto ensureMask=[&] {
        if (result) return;
        result=std::make_shared<SeaExclusion>();
        result->originX=w.originX; result->originZ=w.originZ;
        result->width=w.width; result->depth=w.depth;
        result->stride=((w.width+31)/32)*4;
        result->bits=QByteArray(result->stride*w.depth,0);
    };
    for (const auto &n:w.creation.waterNodes) {
        if (!n.enabled || !n.excludeSea) continue;
        const int x=qRound(n.position.x()),z=qRound(n.position.z());
        if (!w.contains(x,0,z)) throw std::runtime_error("排除海水实例须在工程范围内");
        const int seed=w.column(x,z);
        if (w.heights[seed]>=w.seaLevel) continue;
        ensureMask();
        if (seen.isEmpty()) seen=QByteArray((w.width*w.depth+3)/4,0);
        auto state=[&](int i) {return (uint8_t(seen.at(i>>2))>>((i&3)*2))&3;};
        auto mark=[&](int i,int value) {seen[i>>2]|=char(value<<((i&3)*2));};
        if (state(seed)) continue;
        // Search the terrain before river cuts. An authored reach through
        // the rim must not drain a lake or reconnect the basin to the sea.
        queue.clear();
        queue.push_back(seed);
        mark(seed,1);
        bool open=false;
        for (size_t j=0;j<queue.size() && !open;++j) {
            if (!(++visited%4096)) checkpoint();
            const int i=queue[j];
            if (i%w.width==0 || i%w.width==w.width-1 || i<w.width || i>=(w.depth-1)*w.width) {
                open=true;
                break;
            }
            for (int k:{i-1,i+1,i-w.width,i+w.width}) {
                if (!w.hasPartition(w.originX+k%w.width,w.originZ+k/w.width) || state(k)==3) { open=true; break; }
                if (state(k)) continue;
                mark(k,1);
                if (w.heights[k]<w.seaLevel) queue.push_back(k);
            }
            if (visited>16000000 || queue.size()>4194304)
                throw std::runtime_error("排除海水搜索范围过大，请检查盆地边界或缩小范围");
        }
        for (int i:queue) {
            if (open) {
                mark(i,2); // 1 | 2 = 3. A later seed joining this component is open too.
                continue;
            }
            const int dx=i%w.width,dz=i/w.width;
            result->bits[dz*result->stride+(dx>>3)]|=char(1<<(dx&7));
            result->bounds|=QRect(w.originX+dx,w.originZ+dz,1,1);
        }
    }
    // A graph may lower dry ground below the scene datum. Keep the existing
    // foundation ocean but never infer a new water source from a terrain field.
    // Use the same exclusion bits for blocks, distant meshes and sea previews.
    // Manual channels are stamped afterwards, independently of this mask.
    if (!w.imported && w.seaLevel>World::MinY) {
        const QRect worldRect(w.originX,w.originZ,w.width,w.depth);
        for (const auto &t:w.heights.instances) {
            if (!canCutBelowSea(t,w.seaLevel) ||
                (!w.heights.soloTarget.isEmpty() && !t.matchesSource(w.heights.soloTarget))) continue;
            const auto rect=t.bounds().toAlignedRect().adjusted(0,0,1,1).intersected(worldRect);
            QRect marked;
            for (int z=rect.top();z<=rect.bottom();++z) {
                if ((z-rect.top())%8==0) checkpoint();
                int first=rect.right()+1,last=rect.left()-1;
                for (int x=rect.left();x<=rect.right();++x) {
                    const int index=w.column(x,z);
                    if (w.heights.rawBase(index)<w.seaLevel || w.heights[index]>=w.seaLevel ||
                        !w.heights.allowsTerrain(t,x,z)) continue;
                    double y,u,v,alpha;
                    if (!t.surface(x,z,y,u,v,alpha) || alpha<=0) continue;
                    ensureMask();
                    const int dx=x-w.originX;
                    result->bits[(z-w.originZ)*result->stride+(dx>>3)]|=char(1<<(dx&7));
                    first=std::min(first,x);
                    last=x;
                }
                if (last>=first) marked|=QRect(first,z,last-first+1,1);
            }
            if (result) result->bounds|=marked;
        }
    }
    if (!result || result->bounds.isEmpty()) return {};
    if (w.generated && w.generated->excludedSea) {
        const auto &old=w.generated->excludedSea;
        if (old->originX==w.originX && old->originZ==w.originZ && old->width==w.width &&
            old->depth==w.depth && old->bits==result->bits) return old;
    }
    return result;
}

// A minimax path to the map edge finds the lowest spill saddle. Count
// only columns strictly below it when the actual lake is filled.
int basinLevel(const World &w,int x,int z) {
    using Entry=std::pair<int,int>;
    std::priority_queue<Entry,std::vector<Entry>,std::greater<Entry>> pending;
    const int seed=w.column(x,z), bottom=w.heights[seed];
    std::unordered_set<int> seen{seed};
    pending.emplace(bottom,seed);
    while (!pending.empty() && seen.size()<=500000) {
        const auto [level,i]=pending.top();
        pending.pop();
        if (i%w.width==0 || i%w.width==w.width-1 || i<w.width || i>=(w.depth-1)*w.width)
            return std::clamp(level,World::MinY+2,World::MaxY-2);
        for (int j:{i-1,i+1,i-w.width,i+w.width}) {
            if (!w.hasPartition(w.originX+j%w.width,w.originZ+j/w.width))
                return std::clamp(level,World::MinY+2,World::MaxY-2);
            if (seen.insert(j).second) pending.emplace(std::max(level,int(w.heights[j])),j);
        }
    }
    return std::clamp(bottom+1,World::MinY+2,World::MaxY-2);
}

bool splitWater(const World &w,CreationState &s,const QString &id,const QString &nodeId,
                const QString &secondId,QString &error) {
    auto edge=std::find_if(s.waterEdges.begin(),s.waterEdges.end(),[&](const auto &e){return e.id==id;});
    if (edge==s.waterEdges.end()) {error="找不到水道";return false;}
    const WaterNode *a=nullptr,*b=nullptr;
    for (const auto &n:s.waterNodes) {
        if (n.id==edge->from) a=&n;
        if (n.id==edge->to) b=&n;
    }
    if (!a || !b) {error="找不到水道两端";return false;}
    if (waterLevel(w,*a)<waterLevel(w,*b) ||
        (waterLevel(w,*a)==waterLevel(w,*b) && a->id>b->id)) std::swap(a,b);
    const auto resolved=resolvedWaterNodes(s);
    std::vector<Sample> line;
    try {line=path(w,resolved[a-s.waterNodes.data()],resolved[b-s.waterNodes.data()],*edge,[]{});}
    catch(const std::exception &e){error=QString::fromUtf8(e.what());return false;}
    const auto &mid=line[line.size()/2];
    WaterNode n=a->basin ? *b : *a;
    if (n.individual) {
        if (!n.applyStyle(n.alternate,error)) return false;
        n.individual=false;
    }
    n.alternate={};
    n.automatic=false;n.locked=false;
    n.id=nodeId;
    n.name=QString("河道控制点 · %1").arg(s.waterNodes.size()+1);
    n.basin=false;
    n.enabled=true;
    n.width=qRound(mid.radius*2);
    n.depth=mid.depth;
    n.bank=mid.bank;
    const double offset=n.width%2?0.:.5;
    n.position={float(qRound(mid.x-offset)),float(mid.level),float(qRound(mid.z-offset))};
    if (!w.contains(int(n.position.x()),0,int(n.position.z())) ||
        std::min(std::hypot(n.position.x()-a->position.x(),n.position.z()-a->position.z()),
                 std::hypot(n.position.x()-b->position.x(),n.position.z()-b->position.z()))<2) {
        error="水道太短或中点越界，请先拉开两端";return false;
    }
    if(edge->automatic) edge->locked=true;
    auto second=*edge;
    second.id=secondId;
    edge->from=a->id; edge->to=nodeId;
    second.from=nodeId; second.to=b->id;
    if (edge->mode=="falls") {
        if (edge->fallAt<=100*mid.t) {
            edge->fallAt=std::clamp(qRound(edge->fallAt/mid.t),5,95);
            second.mode="river";
        } else {
            second.fallAt=std::clamp(qRound((edge->fallAt-100*mid.t)/(1-mid.t)),5,95);
            edge->mode="river";
        }
    }
    for (auto it=s.bedEdits.begin();it!=s.bedEdits.end();++it) if (it->owner==id) {
        const QVector3D p(float(it.key().first),mid.level,float(it.key().second));
        auto d=b->position-a->position;
        d.setY(0);
        if (QVector3D::dotProduct(p-n.position,d)>0) it->owner=secondId;
    }
    s.waterNodes.push_back(n);
    s.waterEdges.push_back(second);
    return true;
}

WaterColumns carveWater(const World &w,const std::function<void()> &checkpoint,WaterfallGuides *guides,QHash<QString,int> *cuts,RiverLines *lines,RiverRoutes *routes) {
    const auto &s=w.creation;
    const auto resolved=resolvedWaterNodes(s);
    QHash<QString,const RiverProfile *> profiles;
    for (const auto &profile:s.riverProfiles) profiles.insert(profile.id,&profile);
    std::unordered_map<int,ChannelHit> hits;
    std::vector<Outlet> outlets;
    QHash<QString,const WaterNode *> nodes;
    size_t visits=0;
    struct Reach { QString source, destination; double length; };
    QHash<QString,Reach> molten;
    auto stamp=[&](const Sample &p,const WaterNode &style,const QString &owner,double along=0.) {
        const auto *profile=style.useProfile?profiles.value(style.profileId):nullptr;
        const double extent=p.radius+1;
        for(int z=std::max(w.originZ,int(std::ceil(p.z-extent)));z<=std::min(w.originZ+w.depth-1,int(std::floor(p.z+extent)));++z)
            for(int x=std::max(w.originX,int(std::ceil(p.x-extent)));x<=std::min(w.originX+w.width-1,int(std::floor(p.x+extent)));++x) {
                if(!(++visits%32768))checkpoint();
                if(visits>80000000)throw std::runtime_error("水道采样量过大，请缩小河宽或分段");
                const double dx=x-p.x,dz=z-p.z;
                double d=std::sqrt(dx*dx+dz*dz)/p.radius;
                if(d>=1. || !w.hasPartition(x,z))continue;
                const int col=w.column(x,z);
                auto &current=hits[col];
                // A wet basin owns its bed. Give its outlet precedence over
                // overlapping node caps so a short reach cannot recreate a lip.
                if (current.distance<0 || (p.mouth!=current.mouth ? !p.mouth : d>=current.distance)) continue;
                // The round cap clips the footprint. On a ramp, measure
                // depth across the river, not along its rounded upstream end.
                const double cross=p.rise>0 ? std::min(1.,std::abs((x-p.shoreX)*p.axisZ-(z-p.shoreZ)*p.axisX)/p.radius) : d;
                const int band=std::clamp(int(cross*style.width*.5+(style.width%2?.5:0.)),0,(style.width-1)/2);
                const int depth=profile && !profile->depths.empty() ?
                    std::max(1,qRound(double(profile->depthAt(band))*p.depth/profile->depth)) :
                    std::max(1,qRound(p.depth*(1.-cross*cross*cross)));
                // Adjacent stamps often compete for the same column. Its
                // uncut elevation is constant over this build.
                const int ground=current.distance<1. ? current.ground : int(w.heights[col]);
                int surface=p.mouth?p.level:std::min(ground,p.level);
                if (p.rise>0) {
                    // Project the actual column, including the rounded end cap.
                    // Only cut down to the ramp where terrain stands above it.
                    const double along=(x-p.shoreX)*p.axisX+(z-p.shoreZ)*p.axisZ;
                    const int ramp=p.lakeLevel+qRound(std::max(0.,along-.75)*p.rise);
                    surface=std::max(p.lakeLevel,std::min(ground,ramp));
                }
                const int level=std::clamp(surface,World::MinY+2,World::MaxY-2);
                // Extending the lake raises water only, not the river bed.
                const int bed=std::max(World::MinY+1,std::min(ground,level)-depth);
                const bool side=!style.side.isEmpty() && cross*p.radius>=std::max(.75,p.radius-style.sideWidth);
                current={d,bed,level,p.bank,side?style.side:style.bed,owner,style.id,bed,side};
                current.ground=ground;
                current.mouth=p.mouth;
                current.band=band;
                current.along=float(along);
                if (profile) {
                    auto painted=profile->paint.constFind(band*16);
                    if (painted!=profile->paint.cend()) current.material=painted.value();
                }
                if(hits.size()>500000)throw std::runtime_error("河湖覆盖超过 50 万列，请缩小范围");
            }
    };
    for(const auto &node:resolved)if(node.enabled) {
        const auto &p=node.position;
        if(!w.contains(qRound(p.x()),0,qRound(p.z())))throw std::runtime_error("水源中心须在工程范围内");
        if (node.excludeSea) continue;
        nodes.insert(node.id,&node);
        const int y=waterLevel(w,node);
        if (node.basin) {
            const int seed=w.column(qRound(p.x()),qRound(p.z()));
            std::vector<int> queue;
            std::unordered_set<int> seen;
            auto ground=[&](int i) {
                const auto it=s.bedEdits.constFind({w.originX+i%w.width,w.originZ+i/w.width});
                return it!=s.bedEdits.cend() && it->owner==node.id ? it->height : int(w.heights[i]);
            };
            if (ground(seed)>=y) continue;
            queue.push_back(seed);
            seen.insert(seed);
            bool open=false;
            for (size_t j=0;j<queue.size();++j) {
                const int i=queue[j];
                if (!(++visits%4096)) checkpoint();
                if (queue.size()>500000 || visits>80000000)
                    throw std::runtime_error("湖泊覆盖过大，请降低水位或缩小范围");
                if (i%w.width==0 || i%w.width==w.width-1 || i<w.width || i>=(w.depth-1)*w.width) {
                    open=true;
                    break;
                }
                for (int k:{i-1,i+1,i-w.width,i+w.width}) {
                    if (!w.hasPartition(w.originX+k%w.width,w.originZ+k/w.width)) { open=true; break; }
                    if (seen.insert(k).second && ground(k)<y) queue.push_back(k);
                }
                if (open) break;
            }
            if (open) continue;
            size_t filled=0;
            for (int i:queue) {
                if(!(++filled%4096))checkpoint();
                auto &h=hits[i];
                if (h.distance<0 && h.level>=y) continue;
                h={-1.,ground(i),y,node.bank,node.bed,node.id,node.id};
                if(hits.size()>500000)throw std::runtime_error("河湖覆盖超过 50 万列，请缩小范围");
            }
            continue;
        }
        const double shift=node.width%2?0.:.5;
        stamp({p.x()+shift,p.z()+shift,0,node.width*.5,y,y,node.depth,node.bank},node,node.id);
    }
    auto previous=routes && w.generated && w.generated->channels ? w.generated->channels->routes.cache : nullptr;
    ValleyChanges changed{checkpoint};
    if(previous && !previous->changes(w,changed))previous.reset();
    std::shared_ptr<RiverRouteCache> nextRoutes;
    size_t reused=0;
    struct Job {
        const WaterEdge *edge;
        const WaterNode *a,*b;
        int fromLevel,toLevel;
        RiverRouteCache::Parameters params;
        std::shared_ptr<const Course> course;
        bool needsRoute() const {return !course && params.meander && (edge->mode=="natural" || edge->mode=="auto");}
    };
    std::vector<Job> jobs;
    jobs.reserve(s.waterEdges.size());
    for(const auto &edge:s.waterEdges)if(edge.enabled) {
        auto a=nodes.value(edge.from),b=nodes.value(edge.to);
        if(!a || !b)continue;
        const int fromLevel=waterLevel(w,*a),toLevel=waterLevel(w,*b);
        if(fromLevel<toLevel || (fromLevel==toLevel && a->id>b->id))std::swap(a,b);
        Job job{&edge,a,b,fromLevel,toLevel,{a->position,b->position,a->width,b->width,edge.meander,a->basin,b->basin},{}};
        if(previous && job.needsRoute()) {
            const auto it=previous->paths.constFind(edge.id);
            // All elevation and bank probes, including refinement, are
            // clamped to the search window. A change off the path but inside
            // the window may open a better valley and must still reroute.
            if(it!=previous->paths.cend() && it->parameters==job.params &&
               (changed.area.isEmpty() || !changed.area.intersects(valleyBounds(
                   {a->position.x(),a->position.z()},{b->position.x(),b->position.z()},edge.meander)))) {
                job.course=it->course;
                ++reused;
            }
        }
        jobs.push_back(std::move(job));
    }
    // Search independent valleys concurrently in small batches. Join before
    // stamping in authored order so ties, limits and edits remain deterministic.
    const size_t batch=std::clamp(std::thread::hardware_concurrency(),1u,6u);
    auto prepare=[&](size_t first) {
        const size_t end=std::min(first+batch,jobs.size());
        auto compute=[&](Job &j,const std::function<void()> &poll) {
            j.course=std::make_shared<const Course>(riverRoute(w,*j.a,*j.b,j.params.meander,poll));
        };
        std::atomic_bool stop{false};
        std::vector<std::future<void>> tasks;
        try {
            Job *local=nullptr;
            for(size_t i=first;i<end;++i)if(jobs[i].needsRoute()) {
                if(!local) {local=&jobs[i];continue;}
                tasks.push_back(std::async(std::launch::async,[&,i]{
                    compute(jobs[i],[&]{if(stop.load())throw std::runtime_error("已取消水道计算");});
                }));
            }
            if(local)compute(*local,checkpoint);
            for(auto &task:tasks) {
                while(task.wait_for(std::chrono::milliseconds(10))!=std::future_status::ready)checkpoint();
                task.get();
            }
        } catch(...) {
            // Async futures join before stop and compute leave scope. Only
            // the caller invokes progress callbacks, including while waiting.
            stop=true;
            throw;
        }
    };
    for(size_t index=0;index<jobs.size();++index) {
        if(index%batch==0)prepare(index);
        auto &job=jobs[index];
        const auto &edge=*job.edge;
        const auto a=job.a,b=job.b;
        const int fromLevel=job.fromLevel,toLevel=job.toLevel;
        auto course=std::move(job.course);
        if(routes && course) {
            if(!nextRoutes)nextRoutes=std::make_shared<RiverRouteCache>(w);
            const size_t bytes=course->capacity()*sizeof(QPointF);
            if(nextRoutes->bytes+bytes<=8*1024*1024) {
                nextRoutes->paths.insert(edge.id,{job.params,course});
                nextRoutes->bytes+=bytes;
            }
        }
        // Inside a lake the lake owns both the water plane and the bed.
        // Blend the approach up to the actual shore rather than the node.
        auto line=path(w,*a,*b,edge,checkpoint,course.get());
        if(edge.mode=="natural"||edge.mode=="auto") {
            int cut=0;
            for(const auto &p:line)cut=std::max(cut,p.ground-p.level);
            if(cuts)cuts->insert(edge.id,cut);
            if(edge.mode=="natural" && cut>edge.maxCut)
                throw std::runtime_error(QString("自然河道预计下切 %1 格，超过上限 %2 格。请绕过山脊、插入控制点或调整下切上限。").arg(cut).arg(edge.maxCut).toUtf8().constData());
        }
        bool hasFall=edge.mode=="falls";
        if (edge.mode=="auto" || edge.mode=="natural") for (size_t j=1;j<line.size();++j)
            if (line[j-1].level-line[j].level>=4) hasFall=true;
        int begin=0, finish=int(line.size())-1;
        auto align=[&](const WaterNode &node,bool start) {
            if (!node.basin) return;
            const int level=waterLevel(w,node);
            int end=0;
            auto sample=[&](int i)->Sample& {return line[start?i:line.size()-1-i];};
            for (int i=0;i<int(line.size());++i) {
                const auto &p=sample(i);
                const int x=qRound(p.x),z=qRound(p.z);
                if (!w.contains(x,0,z))break;
                auto it=hits.find(w.column(x,z));
                if (it==hits.end() || it->second.owner!=node.id) break;
                end=i;
            }
            // End the cut at the first wet column. Never cut through a lake
            // to reach its handle or excavate a pool at an invalid seed.
            if (start) begin=end;
            else finish=int(line.size())-1-end;
            // Measure from the shoreline, not the centre of a potentially
            // huge basin. Flare the throat and blend back to the usual width.
            const double reach=std::max(2.,sample(end).radius*2.);
            int last=end;
            double distance=0;
            for (int i=0;i<int(line.size());++i) {
                auto &p=sample(i);
                if (i>end) distance+=std::hypot(p.x-sample(i-1).x,p.z-sample(i-1).z);
                if (i<=end || distance<=reach) {
                    p.level=level;
                    p.mouth=i>=end;
                    if (p.mouth) {
                        last=i;
                        p.radius*=1.+.20*(1.-distance/reach);
                    }
                } else if (!hasFall && i+1<int(line.size())) {
                    const int prev=sample(i-1).level;
                    p.level=std::clamp(p.level,prev-1,prev+1);
                }
            }
            if (last>end) {
                const auto &shore=sample(end),&tip=sample(last);
                // Blend toward the river elevation at the outer end of the
                // approach. A lower reach still gets the level lake extension.
                const double dx=tip.x-shore.x,dz=tip.z-shore.z;
                const double span=std::hypot(dx,dz);
                const int rise=tip.ground-level;
                if (edge.mode!="falls" && rise>0 && span>1. && rise<=std::ceil(span)+2) {
                    for (int i=end;i<=last;++i) {
                        auto &p=sample(i);
                        p.rise=std::min(1.,rise/std::max(1.,span-.75));
                        p.shoreX=shore.x;p.shoreZ=shore.z;
                        p.axisX=dx/span;p.axisZ=dz/span;
                        p.lakeLevel=level;
                        p.level=level+qRound(std::max(0.,(p.x-shore.x)*p.axisX+(p.z-shore.z)*p.axisZ-.75)*p.rise);
                    }
                    if (!hasFall) for (int i=last+1;i+1<int(line.size());++i) {
                        const int prev=sample(i-1).level;
                        auto &p=sample(i);
                        const int target=edge.mode=="auto"?p.ground:p.level;
                        p.level=std::clamp(target,prev-1,prev+1);
                    }
                }
                outlets.push_back({node.id,edge.id,shore.x,shore.z,tip.x-shore.x,tip.z-shore.z,shore.radius,tip.rise>0});
            }
        };
        auto dryLake=[&](const WaterNode &n) {
            if (!n.basin) return false;
            const auto it=hits.find(w.column(qRound(n.position.x()),qRound(n.position.z())));
            return it==hits.end() || it->second.distance>=0;
        };
        if (dryLake(*a) || dryLake(*b)) continue;
        align(*a,true);
        align(*b,false);
        if(lines && (edge.mode=="auto" || edge.mode=="natural")) {
            // Store a small, camera-independent polyline, never the full set of stamps.
            auto &points=(*lines)[edge.id];
            const int segments=std::clamp(int(line.size()/6),2,56);
            for(int i=0;i<=segments;++i) {
                const auto &p=line[(line.size()-1)*i/segments];
                points.emplace_back(float(p.x+.5),float(p.level+1),float(p.z+.5));
            }
            if(edge.from!=a->id)std::reverse(points.begin(),points.end());
        }
        if (guides && edge.mode=="falls" && line.front().level>line.back().level) {
            const int percent=edge.fallAt;
            if(percent) {
                auto &guide=(*guides)[edge.id];
                guide.percent=percent;
                guide.lip.reserve(91);
                for(int i=5;i<=95;++i) {
                    const auto &sample=line[qRound((line.size()-1)*i/100.)];
                    guide.lip.emplace_back(float(sample.x+.5),float(line.front().level+1),float(sample.z+.5));
                }
            }
        }
        // Retain actual curve length only for cooling lava. Equal-height
        // reaches use the authored direction even when geometry is reversed.
        std::vector<double> arc;
        bool backward=false;
        if(a->lava && a->cooling) {
            arc.resize(line.size());
            for(size_t j=1;j<line.size();++j)
                arc[j]=arc[j-1]+std::hypot(line[j].x-line[j-1].x,line[j].z-line[j-1].z);
            backward=fromLevel==toLevel && a->id!=edge.from;
            molten.insert(edge.id,{backward?b->id:a->id,backward?a->id:b->id,arc.back()});
        }
        for(int i=begin;i<=finish;++i) {
            const auto &p=line[i];
            // Avoid re-stamping enormous disks for sub-block advances.
            // Keep every change of level and both ends of a cliff.
            stamp(p,a->basin?*b:b->basin?*a:p.t<.5?*a:*b,edge.id,
                  arc.empty()?0.:backward?arc.back()-arc[i]:arc[i]);
            const auto stride=std::min(10,int(p.radius*.15));
            for(int j=1;j<stride && i+1<finish && line[i+1].level==p.level;++j)++i;
        }
    }
    // A confluence receives the hottest (shortest travel) supply. The
    // fallback seed makes closed loops on a flat deterministic and bounded.
    QHash<QString,double> travel;
    if(!molten.isEmpty()) {
        QHash<QString,std::vector<Reach>> downstream;
        QSet<QString> incoming;
        for(const auto &r:std::as_const(molten)) {
            downstream[r.source].push_back(r);
            incoming.insert(r.destination);
        }
        using Pending=std::pair<double,QString>;
        std::priority_queue<Pending,std::vector<Pending>,std::greater<Pending>> q;
        for(const auto &n:resolved)if(downstream.contains(n.id)&&!incoming.contains(n.id))q.emplace(0.,n.id);
        for(const auto &n:resolved) {
            if(q.empty() && downstream.contains(n.id) && !travel.contains(n.id))q.emplace(0.,n.id);
            while(!q.empty()) {
                auto [length,id]=q.top();q.pop();
                if(travel.contains(id))continue;
                travel.insert(id,length);
                auto it=downstream.constFind(id);
                if(it!=downstream.cend())for(const auto &r:*it)q.emplace(length+r.length,r.destination);
            }
        }
        for(auto it=molten.cbegin();it!=molten.cend();++it)
            travel.insert(it.key(),travel.value(it->source));
    }
    for (const auto &outlet:outlets) gradeOutlet(w,hits,outlet,checkpoint);
    WaterColumns out;
    out.reserve(hits.size());
    // Rings outside the cut change the surface material only.
    struct Shore { int level, width; QString owner, style; };
    using Ring=std::unordered_map<int,Shore>;
    Ring ring;
    auto neighbours=[&](int col,auto fn) {
        const int x=col%w.width;
        auto visit = [&](int k) {
            if (!w.heights.partitions || w.hasPartition(w.originX+k%w.width,w.originZ+k/w.width)) fn(k);
        };
        if(x+1<w.width)visit(col+1);
        if(x)visit(col-1);
        if(col<(w.depth-1)*w.width)visit(col+w.width);
        if(col>=w.width)visit(col-w.width);
    };
    // Only enter edited columns connected to a live reach. A waterfall's
    // vertical curtain must never act as the level for lateral expansion.
    const auto editAt=[&](int col,const QString &owner)->const BedEdit * {
        if(s.bedEdits.isEmpty())return nullptr;
        auto it=s.bedEdits.constFind({w.originX+col%w.width,w.originZ+col/w.width});
        return it!=s.bedEdits.cend() && it->owner==owner ? &it.value() : nullptr;
    };
    // Derive the protected strip from the unedited footprint. Old bed edits
    // can otherwise erase the very drop needed to identify the waterfall.
    std::vector<int> strip;
    size_t processed=0;
    for (auto &[col,h]:hits) {
        if(!(++processed%4096))checkpoint();
        if (h.distance<0) continue;
        neighbours(col,[&](int c) {
            const auto it=hits.find(c);
            if(it==hits.end())return;
            const auto &other=it->second;
            if(!h.fallChannel && std::abs(other.level-h.level)>1) {
                h.fallChannel=true;
                strip.push_back(col);
            }
            // Wet voxels occupy (bed,level]. A one-deep step can otherwise
            // touch only at an edge. Extend the upper reach down one voxel
            // without lifting the downstream surface or reshaping lake beds.
            if(h.bed==h.level-1 && h.bed==other.level && other.bed<other.level &&
               !editAt(col,h.owner) && !editAt(c,other.owner) &&
               nodes.value(h.style)->lava==nodes.value(other.style)->lava)
                h.reference=--h.bed;
        });
    }
    // Cover the largest brush radius on either side, excluding dry banks.
    for (size_t first=0,pass=0;pass<16 && first<strip.size();++pass) {
        const auto end=strip.size();
        for (;first<end;++first) {
            if(!(++processed%4096))checkpoint();
            const int col=strip[first];
            neighbours(col,[&](int c) {
                auto it=hits.find(c);
                if (it!=hits.end() && it->second.distance>=0 && !it->second.fallChannel) {
                    it->second.fallChannel=true;
                    strip.push_back(c);
                }
            });
        }
    }
    if(!s.bedEdits.isEmpty()) {
        std::vector<int> frontier;
        for(auto &[col,h]:hits) {
            if(!(++processed%4096))checkpoint();
            if(const auto *edit=editAt(col,h.owner)) {
                const int height=edit->resolve(h.bed);
                h.bed=h.fallChannel ? std::min(height,h.level-1) : height;
                if(!edit->material.isEmpty()) {h.material=edit->material;h.painted=true;}
            }
            if(h.bed<h.level)frontier.push_back(col);
        }
        // Stable ordering resolves competing levels along sloping water.
        std::sort(frontier.begin(),frontier.end());
        for(size_t i=0;i<frontier.size();++i) {
            if(!(i%4096))checkpoint();
            const auto &src=hits.at(frontier[i]);
            neighbours(frontier[i],[&](int c){
                if(hits.contains(c))return;
                const auto *edit=editAt(c,src.owner);
                if(!edit)return;
                const int ground=w.heights[c], height=edit->resolve(ground);
                if (height>=src.level) return;
                // An edited bank touching the lower reach must not inherit
                // the upper pool via a lateral shortcut around the lip.
                bool downstream=false;
                neighbours(c,[&](int k) {
                    auto adjacent=hits.find(k);
                    if (adjacent!=hits.end() && adjacent->second.level+1<src.level &&
                        adjacent->second.bed<adjacent->second.level) downstream=true;
                });
                if (downstream) return;
                auto next=src;
                next.fallChannel=false; // New bank cells were outside the protected strip.
                next.bed=height;
                next.reference=ground;
                next.painted=!edit->material.isEmpty();
                next.material=next.painted?edit->material:nodes.value(src.style)->bed;
                next.side=false;next.band=-1;
                hits.emplace(c,std::move(next));
                if(hits.size()>500000)throw std::runtime_error("河湖覆盖超过 50 万列，请缩小范围");
                frontier.push_back(c);
            });
        }
    }
    auto offer=[](Ring &r,int index,const Shore &candidate){
        auto [it,created]=r.try_emplace(index,candidate);
        const auto &old=it->second;
        if(!created && (candidate.level>old.level || (candidate.level==old.level && (candidate.width>old.width || (candidate.width==old.width && candidate.owner<old.owner)))))
            it->second=candidate;
    };
    size_t inspected=0;
    for(const auto &[col,h]:hits) {
        if(!(++inspected%4096))checkpoint();
        if(h.bed>=h.level) {
            out[col]={h.bed,h.level,h.level,h.material,h.owner,0,h.style,false,h.reference,h.side,h.painted,h.band};
            continue;
        }
        int curtain=h.level;
        neighbours(col,[&](int c){
            auto it=hits.find(c);
            if(it==hits.end()) offer(ring,c,{h.level,h.bank,h.owner,h.style});
            else {
                const auto &upper=it->second;
                // Lake beds and edited channels may still need a one-block
                // curtain. Never bridge dry edits or different fluids.
                if(upper.level>h.level && upper.bed<upper.level &&
                   (upper.level>h.level+1 || upper.bed==h.level) &&
                   nodes.value(upper.style)->lava==nodes.value(h.style)->lava)
                    curtain=std::max(curtain,upper.level);
            }
        });
        auto &column=out[col];
        column={h.bed,h.level,curtain,h.material,h.owner,0,h.style,h.fallChannel,h.reference,h.side,h.painted,h.band};
        if(!travel.isEmpty())column.flowDistance=float(travel.value(h.owner)+h.along);
    }
    // Every stamped column and every earlier ring is already in out.
    for(int distance=1;!ring.empty();++distance) {
        Ring next;
        for(const auto &[col,shore]:ring) {
            if(!(++inspected%4096))checkpoint();
            if(inspected>1000000)throw std::runtime_error("河岸覆盖超过 100 万列，请调小岸坡宽度");
            const int ground=w.heights[col];
            const auto *style=nodes.value(shore.style);
            const auto *edit=editAt(col,shore.owner);
            const int h=edit?edit->resolve(ground):ground;
            const bool painted=edit && !edit->material.isEmpty();
            const QString material=painted?edit->material:(shore.width?style->shore:QString{});
            out[col]={h,shore.level,h,material,shore.owner,0,shore.style,false,
                      style->basin?-9999:ground,false,painted};
            if(distance<shore.width)
                neighbours(col,[&](int c){
                    if(!out.contains(c) && !ring.contains(c))offer(next,c,shore);
                });
        }
        ring.swap(next);
    }
    if(routes)*routes={std::move(nextRoutes),reused};
    return out;
}
} // namespace wb
