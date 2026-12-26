#pragma once
#include "core/Mesh.h"
#include <QSet>

namespace wb {
// Compact input to the render thread. Compare against the generation that
// actually owns the displayed vertices, even during a terrain-only update.
class SceneMotion {
    using Pose = GeneratedCreation::VolumePose;
    QHash<QString, Pose> volumes;
    QHash<QString, QVector3D> nodes;
    QHash<QString, QMatrix4x4> transforms;
    struct RoadMotion {
        QVector3D start, end;
        int last;
    };
    QHash<QString,RoadMotion> roads;
    static QMatrix4x4 frame(const Pose &v) {
        QMatrix4x4 m;
        m.translate(v.center);
        m.rotate(v.rotation.y(),0,1,0);
        m.rotate(v.rotation.x(),1,0,0);
        m.rotate(v.rotation.z(),0,0,1);
        m.scale(v.extent);
        return m;
    }
public:
    QVector3D group;
    QSet<QString> members;
    QVector3D shift(const QString &id) const {
        return !group.isNull() && members.contains(id) ? group : QVector3D{};
    }
    void synchronize(const CreationState &state, const QSet<QString> &ids, QVector3D offset, bool compare) {
        group = offset;
        members = ids;
        volumes.clear();
        nodes.clear();
        if (!compare) return;
        volumes.reserve(qsizetype(state.volumes.size()));
        nodes.reserve(qsizetype(state.roadNodes.size()+state.waterNodes.size()));
        for (const auto &v : state.volumes) {
            auto pose = Pose::from(v);
            pose.center += shift(v.id);
            volumes.insert(v.id,pose);
        }
        for (const auto &n : state.roadNodes) nodes.insert(n.id,n.position+shift(n.id));
        for (const auto &n : state.waterNodes) nodes.insert(n.id,n.position+shift(n.id));
    }
    bool resolve(const MeshScene *scene) {
        const auto *source=scene ? scene->generated.get() : nullptr;
        roads.clear();
        QHash<QString,QMatrix4x4> next;
        if (source) {
            for (auto i=volumes.cbegin(); i!=volumes.cend(); ++i) {
                const auto was=source->volumePoses.constFind(i.key());
                if (was==source->volumePoses.cend() || *was==*i) continue;
                QMatrix4x4 pose;
                if (was->extent==i->extent && was->rotation==i->rotation)
                    pose.translate(i->center-was->center);
                else
                    pose = frame(*i)*frame(*was).inverted();
                next.insert(i.key(),pose);
            }
            for (auto i=nodes.cbegin(); i!=nodes.cend(); ++i) {
                const auto was=source->nodePositions.constFind(i.key());
                if (was!=source->nodePositions.cend() && *was!=*i) next[i.key()].translate(*i-*was);
            }
            // A road can be stretched at either end. Interpolate along the
            // existing route until the new terrain-aware path is solved.
            if (!next.isEmpty()) for (const auto &e : scene->creation.roadEdges) {
                const auto a=next.constFind(e.from), b=next.constFind(e.to);
                if (a==next.cend() && b==next.cend()) continue;
                const auto line=source->roadLines.constFind(e.id);
                if (line==source->roadLines.cend() || line->size()<2) continue;
                roads.insert(e.id,RoadMotion{
                    a==next.cend()?QVector3D{}:a->column(3).toVector3D(),
                    b==next.cend()?QVector3D{}:b->column(3).toVector3D(),int(line->size()-1)});
            }
        }
        if (next==transforms) return false;
        transforms.swap(next);
        return true;
    }
    bool active() const { return !transforms.isEmpty() || !group.isNull(); }
    // Move sample anchors, preserving the orientation and scale of each
    // placed structure. Shared geometry must never store a per-copy pose.
    QVector3D offset(const MeshScene::Object &object) const {
        if (transforms.isEmpty()) return {};
        constexpr QStringView prefix(u"structure-road/");
        if (!roads.isEmpty() && object.id.startsWith(prefix)) {
            const QStringView id(object.id);
            const auto split=id.lastIndexOf(u'/');
            if (split>prefix.size()) {
                const auto road=roads.constFind(id.sliced(prefix.size(),split-prefix.size()).toString());
                if (road!=roads.cend()) {
                    const float ratio=std::clamp(float(id.sliced(split+1).toInt())/road->last,0.f,1.f);
                    return road->start+(road->end-road->start)*ratio;
                }
            }
        }
        const auto p=transforms.constFind(object.ownerId);
        if (p==transforms.cend()) return {};
        return p->map(object.placement.position)-object.placement.position;
    }
};
} // namespace wb
