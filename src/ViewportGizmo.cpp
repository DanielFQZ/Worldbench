#include "Viewport.h"
#include <QGuiApplication>
#include <QLineF>
#include <QPolygonF>
#include <QSettings>
#include <algorithm>
#include <cmath>
#include <limits>
namespace {
double distanceToLine(QPointF p, QPointF a, QPointF b) {
    auto d = b - a;
    double l = QPointF::dotProduct(d, d);
    return QLineF(p, a + d * std::clamp(l > 0 ? QPointF::dotProduct(p - a, d) / l : 0., 0., 1.)).length();
}
std::array<QVector3D, 3> gizmoBasis(const wb::TerrainInstance &i, int mode, QVector3D signs, bool builder = false) {
    std::array<QVector3D, 3> basis{{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
    if (mode == 2) {
        QMatrix4x4 rotation;
        if (builder) {
            rotation.rotate(i.rotationZ, 0, 0, 1);
            rotation.rotate(i.rotationY, 0, 1, 0);
            rotation.rotate(i.rotationX, 1, 0, 0);
        } else {
            rotation.rotate(i.rotationY, 0, 1, 0);
            rotation.rotate(i.rotationX, 1, 0, 0);
            rotation.rotate(i.rotationZ, 0, 0, 1);
        }
        for (int k = 0; k < 3; ++k)
            basis[k] = rotation.mapVector(basis[k]) * signs[k];
    }
    return basis;
}
// Cache both successful and failed lookups. Store indices, never pointers,
// across scene edits. A placement/selection notification clears all indices.
template<class Rows>
const auto *gizmoTarget(const Rows &rows, const QString &id, int &index) {
    if (index == -2 || (index >= 0 && (index >= int(rows.size()) || rows[index].id != id))) {
        index = -1;
        if (!id.isEmpty()) {
            for (int i = 0; i < int(rows.size()); ++i) {
                if (rows[i].id == id) { index = i; break; }
            }
        }
    }
    return index >= 0 ? &rows[index] : nullptr;
}
const int planeAxes[3][2] = {{0, 1}, {0, 2}, {1, 2}};
} // namespace
// Cache the silhouette in world coordinates. Each run joins touching
// partitions, even across a T junction. Unloaded cells fall outside the rim.
void Viewport::PlaneBoundary::rebuild(const wb::World &w) {
    const auto &parts = w.heights.partitions;
    const QRect area(w.originX, w.originZ, w.width, w.depth);
    if (bounds == area && !layout.owner_before(parts) && !parts.owner_before(layout))
        return;
    bounds = area;
    layout = parts;
    edges.clear();
    corners.clear();
    const int x0 = area.x(), x1 = x0 + area.width();
    const int z0 = area.y(), z1 = z0 + area.height();
    if (!parts || !parts->sparse) {
        corners = {{x0,z0}, {x1,z0}, {x1,z1}, {x0,z1}};
        for (int i=0; i<4; ++i)
            edges.emplace_back(corners[i], corners[(i+1)%4]);
        return;
    }

    // Scan aligned chunk boundaries once per layout, never during flight.
    for (bool alongX : {true, false}) {
        const int first = alongX ? x0 : z0, last = alongX ? x1 : z1;
        const int across = alongX ? z1 : x1;
        for (int v=alongX ? z0 : x0; v<=across; v+=16) {
            auto point = [&](int u) { return alongX ? QPoint(u,v) : QPoint(v,u); };
            int start=first, side=0;
            for (int u=first; u<=last; u+=16) {
                const int next = alongX ? int(parts->visible(u,v))-int(parts->visible(u,v-1))
                                        : int(parts->visible(v,u))-int(parts->visible(v-1,u));
                if (next == side) continue;
                if (side) edges.emplace_back(point(start),point(u));
                if (alongX) {
                    // Exclude concave corners and shared seams, retaining
                    // both islands' corners when they touch at a single point.
                    const int count = int(parts->visible(u,v))+int(parts->visible(u-1,v))
                                    + int(parts->visible(u,v-1))+int(parts->visible(u-1,v-1));
                    if (count<=2) corners.emplace_back(u,v);
                }
                start=u;
                side=next;
            }
        }
    }
}

namespace {
// Clip in homogeneous coordinates before dividing by w. An edge can cross
// the viewport even if its two endpoints are both outside or behind the eye.
bool clipPlaneEdge(const QVector4D &a, const QVector4D &b, const QRectF &ndc, float &lo, float &hi) {
    lo=0; hi=1;
    auto clip=[&](double from, double to) {
        if (from<0 && to<0) return false;
        if (from<0) lo=std::max(lo,float(from/(from-to)));
        if (to<0) hi=std::min(hi,float(from/(from-to)));
        return lo<hi;
    };
    return clip(a.w()+a.z(),b.w()+b.z()) && clip(a.w()-a.z(),b.w()-b.z()) &&
           clip(a.x()-ndc.left()*a.w(),b.x()-ndc.left()*b.w()) &&
           clip(ndc.right()*a.w()-a.x(),ndc.right()*b.w()-b.x()) &&
           clip(a.y()-ndc.top()*a.w(),b.y()-ndc.top()*b.w()) &&
           clip(ndc.bottom()*a.w()-a.y(),ndc.bottom()*b.w()-b.y());
}
QPointF planeAxis(QPointF start, QPointF tip) {
    // A steep top view can collapse the projection of the vertical axis.
    // Use the same screen direction for drawing, picking and dragging.
    const auto delta = tip-start;
    if (delta.y()>-26 || QLineF(start,tip).length()>115)
        return {0,-72};
    return delta;
}
} // namespace
QVector3D Viewport::gizmoAnchor(const wb::TerrainInstance &i) {
    // A stable editing anchor, independent of evaluated terrain, visibility, rotation and scale.
    const auto pivot = i.pivot();
    return {pivot.x(), float(i.y + i.high + 7), pivot.z()};
}
void Viewport::setSnapEnabled(bool enabled) {
    m_snapEnabled = enabled;
    QSettings().setValue("input/transformSnap", enabled);
    emit cameraChanged();
}
QPointF Viewport::projectPoint(QVector3D p, bool *visible) const {
    auto q = viewProjection() * QVector4D(p, 1);
    if (visible)
        *visible = q.w() > .15f && q.z() > -q.w() && q.z() < q.w();
    if (std::abs(q.w()) < .0001f)
        return {-10000, -10000};
    return {(q.x() / q.w() + 1) * width() * .5, (1 - q.y() / q.w()) * height() * .5};
}
bool Viewport::auxiliaryGizmo() const {
    if (!m_builder)
        return false;
    const auto tool = m_builder->tool();
    return tool == "block" || tool == "sculpt" || tool == "settings" || tool == "box";
}
int Viewport::gizmoMode() const {
    return auxiliaryGizmo() && m_auxiliaryTool != m_builder->tool() ? -1 : m_gizmoMode;
}
void Viewport::setGizmoMode(int mode) {
    if (!m_builder && m_editor && mode>0 && (m_editor->hasMultipleSelection() || m_editor->canMoveInstanceGroup())) mode=0;
    if (m_builder && (m_gizmoDragging || m_builder->gestureActive() || m_builder->drawing() ||
                      m_builderBox || m_builderHandleDrag))
        return;
    if (m_gizmoDragging)
        finishGizmo(m_duplicateDrag || m_groupMove);
    if (auxiliaryGizmo()) {
        m_auxiliaryTool = mode < 0 ? QString() : m_builder->tool();
        m_builderControlKeys.clear();
    }
    if (mode >= 0)
        m_gizmoMode = m_builder && m_builder->tool() == "pivot" ? 0 : std::clamp(mode, 0, 2);
    m_gizmoHover = -1;
    emit cameraChanged();
}
QVector3D Viewport::gizmoScaleSigns(const QString &id) const {
    if (m_builder) {
        QVector3D position, rotation, scale;
        if (m_builder->transform(position, rotation, scale))
            return {scale.x() < 0 ? -1.f : 1.f, scale.y() < 0 ? -1.f : 1.f, scale.z() < 0 ? -1.f : 1.f};
    }
    if (m_editor)
        if (const auto *p = gizmoTarget(m_editor->renderCreation().presets, id, m_gizmoIndices.preset))
            return {p->scale.x() < 0 ? -1.f : 1.f, 1.f, p->scale.z() < 0 ? -1.f : 1.f};
    return {1, 1, 1};
}
// Adapt object semantics to the one gizmo geometry/input path. The adapter is
// transient; project data, integer structure scale and AABB volumes are unchanged.
bool Viewport::creationGizmo(wb::TerrainInstance &t, QVector3D &anchor, QString &kind) const {
    if (!m_editor)
        return false;
    if (m_builder) {
        QVector3D rotation, scale;
        if (!m_builder->transform(anchor, rotation, scale)) return false;
        if (auxiliaryGizmo() ? gizmoMode() < 0
                             : m_builder->tool() != "select" && m_builder->tool() != "shape" &&
                                   m_builder->tool() != "pivot" && m_builder->tool() != "opening")
            return false;
        if (m_builder->tool() == "pivot" && m_gizmoMode != 0) return false;
        t = wb::TerrainInstance{}; t.id=m_builder->selected().value(0);t.name="建筑部件";
        t.x=qRound(anchor.x());t.y=qRound(anchor.y());t.z=qRound(anchor.z());
        t.rotationX=qRound(rotation.x());t.rotationY=qRound(rotation.y());t.rotationZ=qRound(rotation.z());
        t.scaleX=qRound(std::abs(scale.x())*100);t.scaleY=qRound(std::abs(scale.y())*100);t.scaleZ=qRound(std::abs(scale.z())*100);
        kind="builder";return true;
    }
    const auto &state = m_editor->renderCreation();
    const auto id = m_editor->selectedNode();
    t = wb::TerrainInstance{};
    t.id = id;
    if((id=="terrain-foundation" || id=="scene-sea") && !m_builder && !m_editor->inspectionOnly()
       && m_editor->placementAsset().isEmpty()) {
        const auto &w=m_editor->world();
        kind=id=="scene-sea"?"sea":"crust";
        m_planeBoundary.rebuild(w);
        if (m_planeBoundary.corners.empty()) return false;
        const float surface = kind=="sea" ? float(m_editor->seaLevel())+.875f
                                         : float(w.heights.baseHeight)+1.f;
        anchor.setY(surface); // Preserve elevation even when only a sliver is visible.
        if (m_gizmoDragging && m_gizmoKind==kind) {
            anchor = m_gizmoCenter + QVector3D(0,float(m_planeDelta),0);
        } else {
            const auto matrix=viewProjection();
            const double marginX=std::min(.4,78./std::max(width(),1.));
            const double above=std::min(1.,300./std::max(height(),1.));
            const double below=std::min(.4,100./std::max(height(),1.));
            const QRectF safe(-1+marginX,-1+below,2-2*marginX,2-above-below);
            auto plane=[&](QPoint p) { return QVector3D(p.x(),surface,p.y()); };
            double best=std::numeric_limits<double>::infinity();
            auto prefer=[&](QVector3D p) {
                const auto distance=(p-m_camera).lengthSquared();
                if (distance<best) {best=distance;anchor=p;}
            };
            for (const auto p : m_planeBoundary.corners) {
                const auto a=plane(p);
                const auto q=matrix*QVector4D(a,1);
                if (q.w()>.15f && std::abs(q.z())<q.w() && safe.contains(q.x()/q.w(),q.y()/q.w()))
                    prefer(a);
            }
            // Zoomed in, use the closest accessible point on a visible edge.
            if (!std::isfinite(best)) for (const auto &edge : m_planeBoundary.edges) {
                const auto a=plane(edge.p1()), b=plane(edge.p2());
                float lo,hi;
                if (!clipPlaneEdge(matrix*QVector4D(a,1),matrix*QVector4D(b,1),safe,lo,hi)) continue;
                const auto d=b-a;
                const float t=QVector3D::dotProduct(m_camera-a,d)/d.lengthSquared();
                prefer(a+std::clamp(t,lo,hi)*d);
            }
            if (!std::isfinite(best)) {
                // When the entire screen is inside the map, project a handle
                // onto the plane instead of attaching it to the click position.
                const auto f=forward();
                const auto up=QVector3D::crossProduct(right(),f);
                for (float y : {-.4f,0.f,.35f}) {
                    const auto ray=f+up*(y*.57735027f);
                    if (std::abs(ray.y())<.001f) continue;
                    const float t=(surface-m_camera.y())/ray.y();
                    const auto a=m_camera+t*ray;
                    if (t>.15f && w.visiblePartition(int(std::floor(a.x())),int(std::floor(a.z())))) {
                        prefer(a);
                        break;
                    }
                }
                if (!std::isfinite(best)) return false;
            }
        }
    }
    if (const auto *v = gizmoTarget(state.volumes, id, m_gizmoIndices.volume); v && v->visible) {
        kind = "volume";
        t.rotationX = qRound(v->rotation.x());
        t.rotationY = qRound(v->rotation.y());
        t.rotationZ = qRound(v->rotation.z());
        t.name = v->name;
        anchor = (v->min + v->max) * .5f;
    }
    if (const auto *p = gizmoTarget(state.presets, id, m_gizmoIndices.preset); p && p->enabled) {
        kind = "asset";
        t.name = p->name;
        anchor = p->position;
        // Structure yaw uses clockwise integer quarter turns.
        t.rotationY = -int(p->rotation.y());
        t.scaleX = int(std::abs(p->scale.x()) * 100);
        t.scaleY = int(std::abs(p->scale.y()) * 100);
        t.scaleZ = int(std::abs(p->scale.z()) * 100);
    }
    if (m_editor->placementAsset() == "@water" || m_editor->canMoveInstanceGroup()) {
        if (const auto *n = gizmoTarget(state.waterNodes, id, m_gizmoIndices.water); n && n->enabled) {
            kind = n->basin ? "water" : "river";
            t.name = n->name;
            anchor = {n->position.x()+.5f, float(wb::waterLevel(m_editor->world(),*n)+1), n->position.z()+.5f};
        }
    }
    if (const auto *n = gizmoTarget(state.roadNodes, id, m_gizmoIndices.road); n && n->enabled) {
        kind = "road";
        t.name = n->name;
        anchor = roadAnchor(*n);
    }
    if (m_editor->canMoveInstanceGroup()) {
        // Keep the active leaf as the pivot whenever possible. A network
        // parent has no physical position, and a distant primary may be
        // outside the view. Resolve the same visible member on press and draw.
        const auto visible = [&](QVector3D p) {
            bool inFront;
            const auto q = projectPoint(p, &inFront);
            return inFront && q.x() > 16 && q.x() < width()-16 && q.y() > 55 && q.y() < height()-65;
        };
        if (m_groupMove) {
            t = m_gizmoInitial;
            anchor = m_gizmoCenter;
            kind = m_gizmoKind;
            return true;
        }
        if (kind.isEmpty()) {
            if (const auto *i = gizmoTarget(m_editor->world().heights.instances,id,m_gizmoIndices.terrain);
                i && !i->libraryOnly && visible(gizmoAnchor(*i)))
                return false; // use the terrain's normal pivot
        }
        if (kind.isEmpty() || !visible(anchor)) {
            const auto members = m_editor->instanceMoveIds();
            auto accept = [&](const auto &node, QVector3D p) {
                if (!visible(p)) return false;
                anchor = p;
                t.id = node.id;
                t.name = node.name;
                kind = "group";
                return true;
            };
            auto findPivot = [&] {
                for (const auto &n : state.roadNodes)
                    if (n.enabled && members.contains(n.id) && accept(n,roadAnchor(n))) return true;
                for (const auto &n : state.waterNodes)
                    if (n.enabled && members.contains(n.id) && accept(n,{n.position.x()+.5f,
                        float(wb::waterLevel(m_editor->world(),n)+1),n.position.z()+.5f})) return true;
                for (const auto &p : state.presets)
                    if (p.enabled && members.contains(p.id) && accept(p,p.position)) return true;
                for (const auto &v : state.volumes)
                    if (v.visible && members.contains(v.id) && accept(v,(v.min+v.max)*.5f)) return true;
                for (const auto &i : m_editor->world().heights.instances)
                    if (!i.libraryOnly && members.contains(i.id) && accept(i,gizmoAnchor(i))) return true;
                return false;
            };
            if (!findPivot()) return false;
        }
    }
    if (kind.isEmpty())
        return false;
    t.x = int(std::lround(anchor.x()));
    t.y = int(std::lround(anchor.y()));
    t.z = int(std::lround(anchor.z()));
    return true;
}
QVariantMap Viewport::gizmoOverlay() const {
    // Preserve the complete public overlay for readers of the original
    // property. The editor requests handles and badge delegates separately.
    auto result = gizmoHandles();
    if (!result.isEmpty() && !m_builder)
        result.insert(QStringLiteral("markers"), creationOverlay());
    return result;
}
QVariantMap Viewport::gizmoHandles() const {
    QVariantList axes;
    if (!m_editor || width() < 1 || height() < 1)
        return {};
    if (!m_builder && m_editor->tool() >= 0 && m_editor->tool() <= 5)
        return {};
    const auto &world = m_editor->world();
    const wb::TerrainInstance *selected = nullptr;
    QVector3D center;
    if (const auto *i = gizmoTarget(world.heights.instances, m_editor->selectedNode(), m_gizmoIndices.terrain);
        i && !i->libraryOnly) {
        const auto pivot = i->pivot();
        if (world.contains(int(pivot.x()), 0, int(pivot.z())) ||
            (m_gizmoDragging && i->id == m_gizmoInitial.id)) {
            const auto position = gizmoAnchor(*i);
            bool visible;
            const auto screen = projectPoint(position, &visible);
            if ((visible && screen.x() > 16 && screen.x() < width() - 16 &&
                 screen.y() > 55 && screen.y() < height() - 65) || m_gizmoDragging) {
                selected = i;
                center = position;
            }
        }
    }
    wb::TerrainInstance creation;
    QString kind;
    QVector3D anchor;
    if (creationGizmo(creation, anchor, kind)) {
        bool visible;
        projectPoint(anchor, &visible);
        if (visible || m_gizmoDragging) {
            selected = &creation;
            center = anchor;
        }
    }
    // Badge picking shares the projected positions with drawing.
    QVariantMap result{{"axes", axes}, {"mode", m_gizmoMode}};
    // A batch only exposes transformations that can apply to the whole selection.
    if (!m_builder && (m_editor->hasMultipleSelection() || m_editor->canMoveInstanceGroup()) &&
        (m_gizmoMode!=0 || !m_editor->canMoveInstanceGroup())) return result;
    const bool vertical=kind=="crust" || kind=="sea";
    result["vertical"]=vertical;
    if (vertical && m_editor->tool()==-1) {
        const auto matrix=viewProjection();
        auto screen=[&](QVector4D q) {
            return QPointF((1+q.x()/q.w())*width()*.5,(1-q.y()/q.w())*height()*.5);
        };
        QList<QList<QPointF>> lines;
        for (const auto &edge : m_planeBoundary.edges) {
            const auto a=matrix*QVector4D(edge.x1(),anchor.y(),edge.y1(),1);
            const auto b=matrix*QVector4D(edge.x2(),anchor.y(),edge.y2(),1);
            float lo,hi;
            if (!clipPlaneEdge(a,b,QRectF(-1,-1,2,2),lo,hi)) continue;
            lines.append(QList<QPointF>{screen(a+(b-a)*lo),screen(a+(b-a)*hi)});
        }
        result["outline"]=QVariant::fromValue(lines);
        result["sea"]=kind=="sea";
    }
    if ((vertical || kind=="water" || kind=="river" || kind=="road") && m_gizmoMode != 0)
        return result;
    if (!selected || m_editor->tool() != -1)
        return result;
    if (m_gizmoDragging) {
        center = m_gizmoCenter;
        if (m_duplicateDrag || m_groupMove)
            center += m_duplicateDelta;
        else if (m_gizmoMode == 0)
            center += QVector3D(selected->x - m_gizmoInitial.x, selected->y - m_gizmoInitial.y,
                                selected->z - m_gizmoInitial.z);
    }
    // Perspective scale is determined by view depth, not radial distance. No
    // world-size cap: the same handle must remain usable from a 16K overview.
    // Freeze the scale during a gesture so displacement mapping stays stable.
    const double depth = QVector3D::dotProduct(center - m_camera, forward());
    const double length = m_gizmoDragging
                              ? m_gizmoWorldLength
                              : std::max(.001, depth) * 90.0 / std::max(1., height()) * 1.154700538;
    const auto origin = projectPoint(center);
    result["cx"] = origin.x();
    result["cy"] = origin.y();
    result["length"] = length;
    result["active"] = true;
    result["dragging"] = m_gizmoDragging;
    result["readout"] = m_gizmoReadout;
    result["dragX"] = m_gizmoLast.x();
    result["dragY"] = m_gizmoLast.y();
    result["hover"] = m_gizmoHover;
    result["axis"] = m_gizmoAxis;
    result["angle"] = m_gizmoAngle;
    const auto basis = gizmoBasis(*selected, m_gizmoMode, gizmoScaleSigns(selected->id), bool(m_builder));
    QVariantList planes;
    if (m_gizmoMode != 1) {
        for (int n = 0; n < 3; ++n) {
            if (vertical || (kind=="river" && n!=1)) continue;
            QVariantList points;
            for (auto pair : {QPointF(.22, .22), QPointF(.43, .22), QPointF(.43, .43), QPointF(.22, .43)}) {
                const auto p = projectPoint(
                    center +
                    (basis[planeAxes[n][0]] * pair.x() + basis[planeAxes[n][1]] * pair.y()) * length);
                points.append(QVariantMap{{"x", p.x()}, {"y", p.y()}});
            }
            planes.append(QVariantMap{
                {"axis", n + 4}, {"points", points}, {"label", QStringList{"XY", "XZ", "YZ"}[n]}});
        }
    }
    result["planes"] = planes;
    const QString colors[3] = {"#ef6666", "#76d789", "#70a9ff"};
    for (int k = 0; k < 3; ++k) {
        if ((vertical && k!=1) || (kind=="river" && k==1)) continue;
        if (kind == "asset" && m_gizmoMode == 1 && k != 1)
            continue;
        QVariantList points;
        if (m_gizmoMode == 1) {
            const auto view = m_camera - center;
            const auto u =
                basis[(k + 1) % 3] * (QVector3D::dotProduct(view, basis[(k + 1) % 3]) >= 0 ? 1 : -1);
            const auto v =
                basis[(k + 2) % 3] * (QVector3D::dotProduct(view, basis[(k + 2) % 3]) >= 0 ? 1 : -1);
            for (int n = 0; n <= 24; ++n) {
                double a = n * 1.5707963267948966 / 24;
                auto p = projectPoint(center + (u * std::cos(a) + v * std::sin(a)) * length);
                points.append(QVariantMap{{"x", p.x()}, {"y", p.y()}});
            }
        } else {
            auto p = projectPoint(center + basis[k] * length);
            if (vertical) p=origin+planeAxis(origin,p);
            points = {QVariantMap{{"x", origin.x()}, {"y", origin.y()}},
                      QVariantMap{{"x", p.x()}, {"y", p.y()}}};
        }
        axes.append(QVariantMap{{"axis", k},
                                {"color", colors[k]},
                                {"points", points},
                                {"selected", m_gizmoDragging ? m_gizmoAxis == k : m_gizmoHover == k}});
    }
    result["axes"] = axes;
    if (m_gizmoDragging && m_gizmoMode == 1) {
        const bool snap = m_snapEnabled || QGuiApplication::keyboardModifiers().testFlag(Qt::ControlModifier);
        const double step = kind == "asset" ? 90 : snap ? 15 : 1;
        const double delta = std::round(m_gizmoAngle / step) * step;
        const auto u = m_rotationStart, v = QVector3D::crossProduct(basis[m_gizmoAxis], u);
        QVariantList sector, ticks;
        sector.append(QVariantMap{{"x", origin.x()}, {"y", origin.y()}});
        const double angle = std::clamp(delta, -360., 360.) * 3.141592653589793 / 180.;
        for (int n = 0; n <= 64; ++n) {
            double a = angle * n / 64.;
            auto p = projectPoint(center + (u * std::cos(a) + v * std::sin(a)) * length);
            sector.append(QVariantMap{{"x", p.x()}, {"y", p.y()}});
        }
        for (int n = 0; n < 24; ++n) {
            double a = n * 6.283185307179586 / 24;
            auto direction = u * std::cos(a) + v * std::sin(a);
            auto p = projectPoint(center + direction * length);
            auto q = projectPoint(center + direction * length * (n % 6 == 0 ? 1.12 : 1.06));
            ticks.append(QVariantMap{{"x", p.x()}, {"y", p.y()}, {"x2", q.x()}, {"y2", q.y()}});
        }
        result["sector"] = sector;
        result["ticks"] = ticks;
    }
    return result;
}
int Viewport::hitGizmo(QPointF p, const QVariantMap &overlay) const {
    if (!overlay["active"].toBool())
        return -1;
    QPointF center(overlay["cx"].toDouble(), overlay["cy"].toDouble());
    if (m_gizmoMode != 1 && QLineF(p, center).length() < 9)
        return overlay["vertical"].toBool()?1:3;
    for (auto item : overlay["planes"].toList()) {
        auto plane = item.toMap();
        QPolygonF polygon;
        for (auto v : plane["points"].toList()) {
            auto a = v.toMap();
            polygon << QPointF(a["x"].toDouble(), a["y"].toDouble());
        }
        if (polygon.containsPoint(p, Qt::OddEvenFill))
            return plane["axis"].toInt();
    }
    int axis = -1;
    double best = 9;
    for (auto item : overlay["axes"].toList()) {
        auto a = item.toMap();
        auto pts = a["points"].toList();
        for (int n = 1; n < pts.size(); ++n) {
            auto x = pts[n - 1].toMap(), y = pts[n].toMap();
            double distance = distanceToLine(p, {x["x"].toDouble(), x["y"].toDouble()},
                                             {y["x"].toDouble(), y["y"].toDouble()});
            if (distance < best) {
                best = distance;
                axis = a["axis"].toInt();
            }
        }
    }
    return axis;
}
QString Viewport::instanceBadgeAt(QPointF p) const {
    if (!projectMarkers()) return {};
    QString closest;
    double best = 15;
    auto consider = [&](QPointF c, const QString &id, double radius) {
        const double dx=p.x()-c.x(),dy=p.y()-c.y();
        if(std::abs(dx)>=best || std::abs(dy)>=best)return;
        const auto distance = std::sqrt(dx*dx+dy*dy);
        if (distance < radius && distance < best) {
            closest = id;
            best = distance;
        }
    };
    for (const auto &item : m_projectedMarkers)
        consider(item.pos,item.anchor->id,2+12*item.scale);
    for (const auto &[pos,id,radius] : m_denseTargets) consider(pos,id,radius);
    return closest == "placement-preview" ? QString{} : closest;
}
bool Viewport::pressGizmo(QPointF p, bool duplicate) {
    if (!m_editor || (m_editor->assetBusy() &&
        (m_builder || (!m_editor->canDragTerrain() && !m_editor->canResumeNetworkDrag()))) || m_editor->terrainEditing())
        return false;
    if (duplicate && (gizmoMode() != 0 || m_editor->commandBusy() || m_editor->exportBusy() ||
                      (m_builder && (m_builder->gestureActive() || m_builder->tool() == "pivot" ||
                                     builderControlGizmo()["active"].toBool()))))
        return false;
    auto overlay = gizmoHandles();
    if(duplicate && overlay["vertical"].toBool())return false;
    const int axis = hitGizmo(p, overlay);
    if (duplicate && axis < 0) return false;
    if (axis < 0) {
        const auto closest = instanceBadgeAt(p);
        if (!closest.isEmpty()) {
            m_editor->setSelectedNode(closest);
            m_editor->setTool(-1);
            return true;
        }
    }
    if (axis < 0)
        return false;
    m_gizmoKind.clear();
    if (!creationGizmo(m_gizmoInitial, m_gizmoCenter, m_gizmoKind)) {
        for (const auto &i : m_editor->world().heights.instances)
            if (i.id == m_editor->selectedNode())
                m_gizmoInitial = i;
        m_gizmoCenter = gizmoAnchor(m_gizmoInitial);
    }
    if (m_gizmoKind == "volume")
        for (const auto &v : m_editor->renderCreation().volumes)
            if (v.id == m_gizmoInitial.id)
                m_gizmoVolumeSize = v.max - v.min;
    m_gizmoAxis = axis;
    m_gizmoStart = m_gizmoLast = p;
    m_gizmoScreenCenter = {overlay["cx"].toDouble(), overlay["cy"].toDouble()};
    m_gizmoWorldLength = overlay["length"].toDouble();
    m_gizmoAngle = 0;
    m_gizmoReadout.clear();
    const auto basis = gizmoBasis(m_gizmoInitial, m_gizmoMode, gizmoScaleSigns(m_gizmoInitial.id), bool(m_builder));
    if (axis < 3 && m_gizmoMode != 1)
        m_gizmoScreenAxis =
            projectPoint(m_gizmoCenter + basis[axis] * m_gizmoWorldLength) - m_gizmoScreenCenter;
    if (overlay["vertical"].toBool())
        m_gizmoScreenAxis=planeAxis(m_gizmoScreenCenter,m_gizmoScreenCenter+m_gizmoScreenAxis);
    if (axis >= 4) {
        const int pairs[3][2] = {{0, 1}, {0, 2}, {1, 2}};
        m_gizmoPlaneU = projectPoint(m_gizmoCenter + basis[pairs[axis - 4][0]] * m_gizmoWorldLength) -
                        m_gizmoScreenCenter;
        m_gizmoPlaneV = projectPoint(m_gizmoCenter + basis[pairs[axis - 4][1]] * m_gizmoWorldLength) -
                        m_gizmoScreenCenter;
    }
    if (m_gizmoMode == 1) {
        m_rotationRay = rotationVector(p, m_rotationStart);
        if (!m_rotationRay)
            m_rotationStart = basis[(axis + 1) % 3];
        m_rotationLast = m_rotationStart;
    }
    m_planeDelta=0;
    if(m_gizmoKind=="sea" || m_gizmoKind=="crust") {
        if(m_editor->commandBusy() || m_editor->exportBusy())return false;
        if(m_gizmoKind=="sea")m_editor->beginSeaLevelEdit();
    } else if (m_builder)
        m_builder->beginGesture();
    else if (duplicate) {
        if (!m_editor->beginInstanceDuplicate()) return false;
    } else if (m_editor->hasMultipleSelection() || m_editor->canMoveInstanceGroup()) {
        if (m_gizmoMode != 0 || !m_editor->beginInstanceGroupMove()) return false;
        m_groupMove = true;
    } else if (m_gizmoKind.isEmpty())
        m_editor->beginTerrainEdit();
    else
        m_editor->beginCreationTransform();
    m_duplicateDrag = duplicate;
    m_duplicatePrepared = false;
    m_duplicateDelta = {};
    m_gizmoDragging = true;
    moveGizmo(p);
    emit cameraChanged();
    return true;
}
bool Viewport::rotationVector(QPointF p, QVector3D &vector) const {
    bool invertible;
    const auto inverse = viewProjection().inverted(&invertible);
    if (!invertible)
        return false;
    const float x = float(p.x() * 2 / width() - 1), y = float(1 - p.y() * 2 / height());
    auto near = inverse * QVector4D(x, y, -1, 1), far = inverse * QVector4D(x, y, 1, 1);
    if (std::abs(near.w()) < 1e-8 || std::abs(far.w()) < 1e-8)
        return false;
    const auto origin = near.toVector3DAffine(), direction = (far.toVector3DAffine() - origin).normalized();
    const auto axis = gizmoBasis(m_gizmoInitial, 1, gizmoScaleSigns(m_gizmoInitial.id), bool(m_builder))[m_gizmoAxis];
    const double denominator = QVector3D::dotProduct(direction, axis);
    if (std::abs(denominator) < .025)
        return false;
    const double t = QVector3D::dotProduct(m_gizmoCenter - origin, axis) / denominator;
    vector = origin + direction * t - m_gizmoCenter;
    if (t < 0 || vector.lengthSquared() < .001)
        return false;
    vector.normalize();
    return true;
}
void Viewport::moveGizmo(QPointF p) {
    if (!m_gizmoDragging)
        return;
    const auto d = p - m_gizmoStart;
    const auto &i = m_gizmoInitial;
    QVariantMap changes;
    double projected = QPointF::dotProduct(m_gizmoScreenAxis, m_gizmoScreenAxis);
    double t = projected > 25 ? QPointF::dotProduct(d, m_gizmoScreenAxis) / projected : d.x() / 90.;
    const bool snap = m_snapEnabled || QGuiApplication::keyboardModifiers().testFlag(Qt::ControlModifier);
    auto quantize = [snap](double value, int step) {
        return int(std::lround(value / (snap ? step : 1))) * (snap ? step : 1);
    };
    if(m_gizmoKind=="sea" || m_gizmoKind=="crust") {
        const bool sea=m_gizmoKind=="sea";
        const int initial=i.y-1;
        const int change=quantize((projected>25?t:-d.y()/90.)*m_gizmoWorldLength,4);
        const int level=std::clamp(initial+change,sea?-64:-63,sea?319:318);
        m_planeDelta=level-initial;
        m_gizmoLast=p;
        if(sea)m_editor->setSeaLevel(level);
        m_gizmoReadout=sea?QString("海面 Y  %1").arg(level):tr("基础地面  %1 格").arg(level+64);
        emit cameraChanged();
        update();
        return;
    }
    if (m_gizmoMode == 0) {
        if (m_gizmoAxis >= 4) {
            double det = m_gizmoPlaneU.x() * m_gizmoPlaneV.y() - m_gizmoPlaneU.y() * m_gizmoPlaneV.x();
            if (std::abs(det) < 1)
                return;
            double u = (d.x() * m_gizmoPlaneV.y() - d.y() * m_gizmoPlaneV.x()) / det * m_gizmoWorldLength;
            double v = (m_gizmoPlaneU.x() * d.y() - m_gizmoPlaneU.y() * d.x()) / det * m_gizmoWorldLength;
            const int pairs[3][2] = {{0, 1}, {0, 2}, {1, 2}};
            const QString keys[3] = {"x", "y", "z"};
            const int start[3] = {i.x, i.y, i.z};
            for (int n = 0; n < 2; ++n) {
                int axis = pairs[m_gizmoAxis - 4][n], limit = axis == 1 ? 10000 : 2000000;
                changes[keys[axis]] = std::clamp(start[axis] + quantize(n ? v : u, 4), -limit, limit);
            }
        } else if (m_gizmoAxis == 3) {
            const auto r = right();
            const double units = m_gizmoWorldLength / 90.;
            auto forwardFlat = QVector3D(forward().x(), 0, forward().z()).normalized();
            auto move = (r * float(d.x()) - forwardFlat * float(d.y())) * units;
            changes = {{"x", std::clamp(i.x + quantize(move.x(), 4), -2000000, 2000000)},
                       {"z", std::clamp(i.z + quantize(move.z(), 4), -2000000, 2000000)}};
        } else {
            const QString keys[3] = {"x", "y", "z"};
            int starts[3] = {i.x, i.y, i.z};
            int limit = m_gizmoAxis == 1 ? 10000 : 2000000;
            changes[keys[m_gizmoAxis]] =
                std::clamp(starts[m_gizmoAxis] + quantize(t * m_gizmoWorldLength, 4), -limit, limit);
        }
    } else if (m_gizmoMode == 1) {
        const int start[3] = {i.rotationX, i.rotationY, i.rotationZ};
        const QString keys[3] = {"rotationX", "rotationY", "rotationZ"};
        const auto axis = gizmoBasis(i, 1, gizmoScaleSigns(i.id), bool(m_builder))[m_gizmoAxis];
        if (m_rotationRay) {
            QVector3D current;
            if (!rotationVector(p, current))
                return;
            m_gizmoAngle +=
                std::atan2(QVector3D::dotProduct(axis, QVector3D::crossProduct(m_rotationLast, current)),
                           QVector3D::dotProduct(m_rotationLast, current)) *
                180 / 3.141592653589793;
            m_rotationLast = current;
        } else {
            auto a = m_gizmoLast - m_gizmoScreenCenter, b = p - m_gizmoScreenCenter;
            const double angle = std::atan2(a.x() * b.y() - a.y() * b.x(), QPointF::dotProduct(a, b)) * 180 /
                                 3.141592653589793;
            m_gizmoAngle += angle * (QVector3D::dotProduct(m_camera - m_gizmoCenter, axis) >= 0 ? -1 : 1);
        }
        int value = start[m_gizmoAxis] + quantize(m_gizmoAngle, 15);
        while (value > 180)
            value -= 360;
        while (value < -180)
            value += 360;
        changes[keys[m_gizmoAxis]] = value;
    } else {
        const int start[3] = {i.scaleX, i.scaleY, i.scaleZ};
        const int scaleLimit = m_builder && m_builder->tool() == "opening" ? 51200 : 1600;
        const QString keys[3] = {"scaleX", "scaleY", "scaleZ"};
        auto proportional = [&](std::initializer_list<int> axes, double factor) {
            // Snap the shared multiplier, not each component: preserve an existing unequal ratio.
            if (snap)
                factor = std::round(factor * 10) / 10;
            double minimum = 0, maximum = scaleLimit;
            for (int k : axes) {
                minimum = std::max(minimum, 1. / start[k]);
                maximum = std::min(maximum, double(scaleLimit) / start[k]);
            }
            factor = std::clamp(factor, minimum, maximum);
            for (int k : axes)
                changes[keys[k]] = int(std::lround(start[k] * factor));
        };
        if (m_gizmoAxis == 3)
            proportional({0, 1, 2}, 1 + d.x() / 120);
        else if (m_gizmoAxis >= 4) {
            const auto diagonal = m_gizmoPlaneU + m_gizmoPlaneV;
            const auto length2 = QPointF::dotProduct(diagonal, diagonal);
            const double amount = length2 > 25 ? QPointF::dotProduct(d, diagonal) / length2 : d.x() / 120;
            proportional({planeAxes[m_gizmoAxis - 4][0], planeAxes[m_gizmoAxis - 4][1]}, 1 + amount);
        } else
            changes[keys[m_gizmoAxis]] = std::clamp(quantize(start[m_gizmoAxis] * (1 + t), 10), 1, scaleLimit);
    }
    QVariantMap now;
    if (m_duplicateDrag || m_groupMove) {
        QVector3D shift(changes.value("x", i.x).toInt() - i.x,
                        changes.value("y", i.y).toInt() - i.y,
                        changes.value("z", i.z).toInt() - i.z);
        if (d.manhattanLength() < 4) shift = {};
        if (shift == m_duplicateDelta) return;
        if (m_builder) {
            if (!m_duplicatePrepared && !m_builder->prepareDragCopy()) return;
            m_duplicatePrepared = true;
            m_duplicateDelta = shift;
            m_builder->previewTransform({{"x", shift.x()}, {"y", shift.y()}, {"z", shift.z()}});
        }
        const bool changed = shift != m_duplicateDelta;
        m_duplicateDelta = shift;
        if (m_groupMove && changed) {
            m_editor->previewInstanceGroupMove(shift);
            refreshIcons();
        }
        now = {{"x", i.x + shift.x()}, {"y", i.y + shift.y()}, {"z", i.z + shift.z()}};
        update();
    } else if (m_gizmoKind.isEmpty()) {
        m_editor->setTerrainOptions(changes);
        now = m_editor->terrainDetails();
    } else {
        QVariantMap delta;
        const QStringList positionKeys{"x", "y", "z"}, scaleKeys{"scaleX", "scaleY", "scaleZ"};
        const int positions[3] = {i.x, i.y, i.z}, scales[3] = {i.scaleX, i.scaleY, i.scaleZ};
        for (int k = 0; k < 3; ++k) {
            if (changes.contains(positionKeys[k]))
                delta[positionKeys[k]] = changes[positionKeys[k]].toInt() - positions[k];
            if (changes.contains(scaleKeys[k]))
                delta[scaleKeys[k]] = changes[scaleKeys[k]].toDouble() / scales[k];
        }
        for (const auto &[key, start] :
             {std::pair{"rotationX", i.rotationX}, {"rotationY", i.rotationY}, {"rotationZ", i.rotationZ}})
            if (changes.contains(key))
                delta[key] = (changes[key].toInt() - start) * (m_gizmoKind == "asset" ? -1 : 1);
        if(m_builder)m_builder->previewTransform(delta);
        else m_editor->previewCreationTransform(delta);
        wb::TerrainInstance current;
        QVector3D anchor;
        QString kind;
        creationGizmo(current, anchor, kind);
        now = {{"x", current.x},           {"y", current.y},           {"z", current.z},
               {"scaleX", current.scaleX}, {"scaleY", current.scaleY}, {"scaleZ", current.scaleZ}};
        // Report the accepted dimensions, including clamping or rejected generation.
        if (m_gizmoKind == "volume" && m_gizmoMode == 2)
            for (const auto &v : m_editor->renderCreation().volumes)
                if (v.id == i.id)
                    for (int k = 0; k < 3; ++k)
                        now[scaleKeys[k]] =
                            int(std::lround((v.max[k] - v.min[k]) / m_gizmoVolumeSize[k] * 100));
    }
    m_gizmoLast = p;
    QStringList readout;
    const QStringList labels{"X", "Y", "Z"};
    if (m_gizmoMode == 1) {
        int delta =
            m_gizmoKind == "asset" ? -int(std::round(m_gizmoAngle / 90) * 90) : quantize(m_gizmoAngle, 15);
        if (delta)
            readout << QString("%1  %2%3°").arg(labels[m_gizmoAxis], delta > 0 ? "+" : "").arg(delta);
    } else {
        const QStringList keys =
            m_gizmoMode == 0 ? QStringList{"x", "y", "z"} : QStringList{"scaleX", "scaleY", "scaleZ"};
        const int start[3] = {m_gizmoMode == 0 ? i.x : i.scaleX, m_gizmoMode == 0 ? i.y : i.scaleY,
                              m_gizmoMode == 0 ? i.z : i.scaleZ};
        for (int k = 0; k < 3; ++k) {
            const int value = now[keys[k]].toInt(), delta = value - start[k];
            if (delta)
                readout << (m_gizmoMode == 0
                                ? QString("%1  %2%3 格").arg(labels[k], delta > 0 ? "+" : "").arg(delta)
                                : QString("%1  %2%").arg(labels[k]).arg(value));
        }
    }
    m_gizmoReadout = (m_duplicateDrag ? QStringLiteral("复制   ") : QString()) + readout.join("   ");
    emit cameraChanged();
}
void Viewport::finishGizmo(bool cancel) {
    if (!m_gizmoDragging)
        return;
    m_gizmoDragging = false;
    m_gizmoReadout.clear();
    m_gizmoHover = -1;
    const bool duplicate = m_duplicateDrag;
    m_duplicateDrag = false;
    if(m_gizmoKind=="sea")m_editor->endSeaLevelEdit(cancel);
    else if(m_gizmoKind=="crust") {
        if(!cancel && m_planeDelta)m_editor->setCrustThickness(m_gizmoInitial.y+63+m_planeDelta);
    } else if (m_builder)
        m_builder->endGesture(cancel || (duplicate && m_duplicateDelta.isNull()));
    else if (m_groupMove) {
        m_groupMove = false;
        m_editor->endInstanceGroupMove(cancel);
        refreshIcons(true);
    } else if (duplicate)
        m_editor->finishInstanceDuplicate(cancel ? QVector3D{} : m_duplicateDelta);
    else if (m_gizmoKind.isEmpty())
        m_editor->endTerrainEdit(cancel);
    else
        m_editor->endCreationTransform(cancel);
    m_duplicateDelta = {};
    update();
    m_gizmoKind.clear();
    emit cameraChanged();
}
