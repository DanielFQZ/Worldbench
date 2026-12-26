#pragma once
#include "core/Mesh.h"
#include "core/World.h"
#include <QLineF>
#include <algorithm>
#include <cmath>
#include <memory>

namespace wb {
// A single selected upright prism gets a terrain contact line in addition to
// its editable cap. Do not imply a vertical footprint for a tilted prism.
class VolumeContact {
    std::weak_ptr<const GeneratedCreation> generation;
    std::weak_ptr<const WorldPartitions> partitions;
    uint64_t epoch=~uint64_t(0), revision=~uint64_t(0);
    PcgVolume previous;
    QVector3D color;
    std::vector<Vertex> lines;
public:
    void append(std::vector<Vertex> &target, const PcgVolume &v, const QVector3D &ink,
                const World &world, const std::shared_ptr<const MeshScene> &mesh, uint64_t edit) {
        if (v.rotation.x()!=0 || v.rotation.z()!=0 || !mesh) return;
        // Camera cutout changes publish new meshes of the same surface.
        // Re-sample only when the actual footprint or its terrain changes.
        if (previous!=v || color!=ink || epoch!=mesh->epoch || revision!=edit ||
            generation.lock()!=world.generated || partitions.lock()!=world.heights.partitions) {
            previous=v;
            color=ink;
            epoch=mesh->epoch;
            revision=edit;
            generation=world.generated;
            partitions=world.heights.partitions;
            rebuild(v,world);
        }
        target.insert(target.end(),lines.begin(),lines.end());
    }
private:
    void line(QVector3D a, QVector3D b) {
        if (a==b) return;
        const auto d=b-a;
        for (const float offset:{-.5f,.5f})
            for (const auto &p:{a,b})
                lines.push_back({p.x(),p.y(),p.z(),d.x(),d.y(),d.z(),color.x(),color.y(),color.z(),.9f,-2.f,offset});
    }
    void rebuild(const PcgVolume &v, const World &world) {
        lines.clear();
        const auto pose=v.orientation();
        auto ring=v.polygonPoints();
        for (auto &p:ring) {
            const auto q=pose.map(QVector3D(float(p.x()),0,float(p.y())));
            p=QPointF(q.x(),q.z());
        }
        qreal length=0;
        for (size_t i=0;i<ring.size();++i)
            length+=QLineF(ring[i],ring[(i+1)%ring.size()]).length();
        // Never walk an entire large footprint during pointer movement.
        const auto step=std::max(1.,length/2048.);
        for (size_t i=0;i<ring.size();++i) {
            const QLineF edge(ring[i],ring[(i+1)%ring.size()]);
            const int n=std::max(1,int(std::ceil(edge.length()/step)));
            bool live=false;
            QVector3D first,last;
            for (int j=0;j<=n;++j) {
                const auto p=edge.pointAt(double(j)/n);
                const int x=qFloor(p.x()),z=qFloor(p.y());
                const bool valid=world.visiblePartition(x,z);
                const int h=valid?world.height(x,z):0;
                if (!valid || h<v.min.y() || h>=v.max.y()) {
                    if (live) line(first,last);
                    live=false;
                    continue;
                }
                const auto next=QVector3D(float(p.x()),h+1.075f,float(p.y()));
                if (!live) first=next;
                else if (next.y()!=last.y()) {
                    line(first,last);
                    line(last,next);
                    first=next;
                }
                last=next;
                live=true;
            }
            if (live) line(first,last);
        }
    }
};
} // namespace wb
