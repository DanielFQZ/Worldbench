#pragma once
#include "SceneMotion.h"
#include <cmath>

namespace wb {
// Draw a depth-tested approximation while the worker is fusing terrain or
// solving the network. Fixed budgets are per frame, not per instance.
class SurfaceMotion {
    using Vertices = std::vector<Vertex>;
    Vertices &fills;
    int reliefBudget = 4096, ribbonBudget = 2048, paintBudget = 512;
    void point(QVector3D p, QVector3D ink, float opacity) {
        fills.push_back({p.x(),p.y(),p.z(),0,1,0,ink.x(),ink.y(),ink.z(),opacity,-1,-1});
    }
    void quad(QVector3D a, QVector3D b, QVector3D c, QVector3D d, QVector3D ink, float opacity) {
        for (auto p : {a,b,c,c,b,d}) point(p,ink,opacity);
    }
    void hill(const TerrainInstance &t, QMatrix4x4 pose, int edge) {
        const int nx=std::min(std::max(1,t.width-1),edge);
        const int nz=std::min(std::max(1,t.depth-1),edge);
        reliefBudget -= nx*nz;
        std::array<QVector3D,65> row;
        for (int z=0;z<=nz;++z) {
            QVector3D left, diagonal;
            for (int x=0;x<=nx;++x) {
                const double u=double(x)/nx, v=double(z)/nz;
                const double y=t.low+(t.high-t.low)*t.image->sample(u,v)+(t.edits?t.edits->sample(u,v):0.);
                auto p=pose.map(QVector3D(float(u*(t.width-1)),float(y),float(v*(t.depth-1))));
                p+=QVector3D(.5f,1.08f,.5f);
                if (z && x && (!t.mask || t.mask->sample((x-.5)/nx,(z-.5)/nz)>.01)) {
                    const auto n=QVector3D::crossProduct(left-p,row[x]-p).normalized();
                    const float f=.48f+.42f*std::abs(n.y())+.2f*n.x();
                    quad(diagonal,left,row[x],p,QVector3D(.42f,.76f,.56f)*f,.66f);
                }
                diagonal=row[x];
                row[x]=p;
                left=p;
            }
        }
    }
    void route(const std::vector<QVector3D> &line,QVector3D a,QVector3D b,
               float width,QVector3D ink,bool water) {
        if (line.size()<2 || (a.isNull() && b.isNull()) || !ribbonBudget) return;
        const auto last=line.size()-1;
        const size_t stride=1+(last-1)/std::min(96,ribbonBudget);
        auto sample=[&](size_t i) {
            return line[i]+a+(b-a)*(float(i)/last)+(water?QVector3D(0,.18f,0):QVector3D(.5f,1.12f,.5f));
        };
        auto p=sample(0);
        for (size_t i=0;i<last && ribbonBudget;i+=stride) {
            auto q=sample(std::min(last,i+stride));
            const auto side=QVector3D(q.z()-p.z(),0,p.x()-q.x()).normalized()*(.5f*width);
            quad(p-side,p+side,q-side,q+side,ink,.7f);
            --ribbonBudget;
            p=q;
        }
    }
public:
    explicit SurfaceMotion(Vertices &out) : fills(out) {}
    template<class Stamps>
    uint64_t brush(const World &world,const Stamps &stamps,uint64_t displayed) {
        // Overlapping stamps share a single patch. Only sample columns near
        // the most recent stroke, never the bounding box of distant strokes.
        const auto &last=*std::max_element(stamps.begin(),stamps.end(),
            [](auto &a,auto &b){return a.revision<b.revision;});
        if (last.revision<=displayed) return 0;
        QRect area;
        for (const auto &s : stamps) if (s.revision>displayed &&
            std::abs(s.x-last.x)<=32 && std::abs(s.z-last.z)<=32)
            area|=QRect(s.x-s.radius,s.z-s.radius,2*s.radius+1,2*s.radius+1);
        const int stride=(std::max(area.width(),area.height())+23)/24;
        const auto before=fills.size();
        for (int z=area.top();z<=area.bottom();z+=stride) for (int x=area.left();x<=area.right();x+=stride) {
            if (!world.visiblePartition(x,z)) continue;
            if (std::none_of(stamps.begin(),stamps.end(),[&](const auto &s){
                return s.revision>displayed && qint64(x-s.x)*(x-s.x)+qint64(z-s.z)*(z-s.z)<=s.radius*s.radius;
            })) continue;
            const float y=float(world.brushHeight(x,z))+1.08f;
            const float d=stride*.48f;
            const QVector3D p(x+.5f,y,z+.5f),u(d,0,0),w(0,0,d);
            quad(p-u-w,p-u+w,p+u-w,p+u+w,{.54f,.86f,.61f},.52f);
        }
        return before!=fills.size() ? last.revision : 0;
    }
    bool append(const World &world,const CreationState &creation,const MeshScene &scene,const SceneMotion &motion) {
        const auto &terrains=world.heights.instances;
        const auto before=fills.size();
        const auto count=std::count_if(terrains.begin(),terrains.end(),[&](const auto &t){
            return !t.libraryOnly && t.enabled && motion.members.contains(t.id);
        });
        const int edge=std::clamp(int(std::sqrt(4096./std::max<qsizetype>(1,count))),2,64);
        for (const auto &t : terrains) {
            if (reliefBudget<edge*edge) break;
            if (!t.image || !t.enabled || t.libraryOnly || !t.opacity) continue;
            const auto old=scene.terrainPoses.constFind(t.id);
            if (old==scene.terrainPoses.cend()) continue;
            QMatrix4x4 pose;
            pose.translate(motion.shift(t.id));
            pose*=t.localToWorld();
            if (*old!=pose) hill(t,pose,edge);
        }
        const bool relief=fills.size()!=before;
        if (!scene.generated) return relief;
        const auto &source=*scene.generated;
        for (const auto &v : creation.volumes) {
            if (!paintBudget) break;
            const auto old=source.volumePoses.constFind(v.id);
            const auto shift=motion.shift(v.id);
            if (!v.visible || !v.enabled || old==source.volumePoses.cend() ||
                (shift.isNull() && *old==GeneratedCreation::VolumePose::from(v))) continue;
            const auto *graph=libraryGraph(creation,v.graphId);
            if (!graph || !graph->surfaceMaterial) continue;
            const auto bounds=v.footprint().translated(shift.x(),shift.z());
            const auto inverse=v.orientation().inverted();
            PcgVolumeMask mask(v);
            const int count=std::min(16,int(std::sqrt(paintBudget)));
            if (!count) break;
            const float dx=float(bounds.width()/count),dz=float(bounds.height()/count);
            for (int z=0;z<count;++z) for (int x=0;x<count;++x) {
                --paintBudget;
                const float px=float(bounds.left())+dx*(x+.5f),pz=float(bounds.top())+dz*(z+.5f);
                if (!world.visiblePartition(qFloor(px),qFloor(pz))) continue;
                const QVector3D p(px,float(world.height(qFloor(px),qFloor(pz)))+1.10f,pz);
                if (mask.sample(inverse.map(p-shift))<=0) continue;
                const QVector3D u(dx*.5f,0,0),w(0,0,dz*.5f);
                quad(p-u-w,p-u+w,p+u-w,p+u+w,{1.f,.71f,.28f},.34f);
            }
        }
        if (source.nodePositions.isEmpty()) return relief;
        QHash<QString,QVector3D> changed;
        auto node=[&](const auto &n) {
            const auto was=source.nodePositions.constFind(n.id);
            if (!n.enabled || was==source.nodePositions.cend()) return false;
            const auto d=n.position+motion.shift(n.id)-*was;
            if (d.isNull()) return false;
            changed.insert(n.id,d);
            return true;
        };
        QHash<QString,const WaterNode *> water;
        for (const auto &n : creation.waterNodes) {
            if (!node(n)) continue;
            water.insert(n.id,&n);
            if (!ribbonBudget) continue;
            const auto p=n.position+motion.shift(n.id)+QVector3D(.5f,1.1f,.5f);
            const float r=std::clamp(float(n.width)*.5f,1.f,32.f);
            const auto ink=n.excludeSea?QVector3D(.98f,.85f,.51f):n.lava?QVector3D(1,.38f,.08f):QVector3D(.2f,.68f,.98f);
            const QVector3D u(r,0,0),w(0,0,r);
            quad(p-u,p+w,p-w,p+u,ink,.62f);
            --ribbonBudget;
        }
        if (source.channels && !water.isEmpty()) for (const auto &e : creation.waterEdges) {
            if (!ribbonBudget) break;
            auto n=water.value(e.from,water.value(e.to));
            if (!n || !e.enabled) continue;
            const auto path=source.channels->lines.constFind(e.id);
            if (path!=source.channels->lines.cend())
                route(*path,changed.value(e.from),changed.value(e.to),float(n->width),
                    n->lava?QVector3D(1,.38f,.08f):QVector3D(.2f,.68f,.98f),true);
        }
        for (const auto &n : creation.roadNodes) node(n);
        if (!changed.isEmpty()) for (const auto &e : creation.roadEdges) {
            if (!ribbonBudget) break;
            if (!e.enabled || !(changed.contains(e.from) || changed.contains(e.to))) continue;
            const auto path=source.roadLines.constFind(e.id);
            if (path!=source.roadLines.cend())
                route(*path,changed.value(e.from),changed.value(e.to),1.5f,{.94f,.71f,.42f},false);
        }
        return relief;
    }
};
} // namespace wb
