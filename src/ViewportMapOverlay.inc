#include "MapOverlayMesh.h"
#include "OverlayPolygon.h"
#include "core/MapMarkerData.h"

void Viewport::invalidateMapOverlay() {
    m_savedOverlay.reset();
    m_draftOverlay.reset();
    m_overlayDraft={};
    m_mapControls.clear();
    m_overlayClosed=false;
}

void Viewport::checkMapSurface() const {
    if (!m_editor) return;
    const auto &w=m_editor->world();
    if (m_mapMarkerRevision==m_editor->revision() && m_mapMarkerGeneration.lock()==w.generated) return;
    m_mapMarkerHeights.clear();
    m_mapOcclusion.clear();
    m_mapSight.clear();
    m_mapControls.clear();
    m_savedOverlay.reset();
    m_draftOverlay.reset();
    m_mapMarkerRevision=m_editor->revision();
    m_mapMarkerGeneration=w.generated;
}

void Viewport::setMapOverlayDraft(const QVariantMap &draft, bool closed) {
    if (!m_editor || m_builder || m_editor->tool()!=8) return;
    const auto next=QJsonObject::fromVariantMap(draft);
    if (m_overlayDraft==next && m_overlayClosed==closed) return;
    if (m_overlayDraft.value("id")!=next.value("id")) m_savedOverlay.reset();
    m_overlayDraft=next;
    m_mapControls.clear();
    m_overlayClosed=closed;
    m_draftOverlay.reset();
    update();
}

QVariantMap Viewport::mapMarkerDrag(QPointF start, QPointF current, int x, int z, int iconHeight) const {
    if (!m_editor || m_builder || m_editor->tool()!=8 || height()<1 ||
        !boundingRect().contains(start) || !boundingRect().contains(current) ||
        std::abs(qint64(x))>29999984 || std::abs(qint64(z))>29999984 ||
        iconHeight<1 || iconHeight>1024) return {};
    // Intersect both pointer rays with the plane through the original icon.
    // Looking through a raised pin toward a ridge must not snap the pin to it.
    const double dy=mapMarkerHeight(x,z,false)+iconHeight-m_camera.y();
    const auto f=forward(), r=right(), u=QVector3D::crossProduct(r,f);
    const double focal=height()*.5/std::tan(qDegreesToRadians(30.));
    const auto ray=[&](QPointF p) {
        return f+r*float((p.x()-width()*.5)/focal)-u*float((p.y()-height()*.5)/focal);
    };
    const auto a=ray(start), b=ray(current);
    if (std::abs(a.y())<.0001f || std::abs(b.y())<.0001f) return {};
    const double ta=dy/a.y(), tb=dy/b.y();
    if (!(ta>0 && tb>0 && ta<150000 && tb<150000)) return {};
    const double tx=x+(b.x()*tb-a.x()*ta), tz=z+(b.z()*tb-a.z()*ta);
    if (!(std::abs(tx)<=29999984 && std::abs(tz)<=29999984)) return {};
    return {{"x",qRound(tx)},{"z",qRound(tz)}};
}

namespace {
int noteLift(const QJsonObject &mark) {
    return mark["kind"]=="note" ? std::clamp(mark["iconHeight"].toInt(),0,1024) : 0;
}

void addNoteStem(wb::MapOverlayMesh &mesh, QVector3D foot, QVector3D pin) {
    // Share the region depth test and keep a constant stroke width at distance.
    const auto line=[&](QVector3D a, QVector3D b) {
        const auto d=b-a;
        for (float offset : {-.5f,.5f}) for (const auto &p : {a,b})
            mesh.lines.push_back({p.x(),p.y(),p.z(),d.x(),d.y(),d.z(),
                                  1.f,155.f/255.f,133.f/255.f,1.f,-2.f,offset});
    };
    foot.setY(foot.y()+.045f);
    line(foot,pin);
    for (const auto &axis : {QVector3D(.32f,0,0),QVector3D(0,0,.32f)})
        line(foot-axis,foot+axis);
}

QColor overlayInk(const QString &kind) {
    if (kind=="place") return QColor(134,200,250);
    if (kind=="biome") return QColor(135,216,151);
    if (kind=="fill") return QColor(117,221,206);
    return QColor(204,156,244);
}

// Outlines follow terrain heights. Only an exterior fill (potentially in
// empty space) needs a mesh. Other regions shade the actual visible surface.
void addMapArea(wb::MapOverlayMesh &mesh, const Viewport &view, const std::vector<QPointF> &points,
                const QString &kind, bool closed, bool selected, int edgeBudget, int faceBudget) {
    const auto ink=overlayInk(kind);
    const auto surface=[&](QPointF p) {
        return QVector3D(float(p.x()+.5),float(view.mapMarkerHeight(qRound(p.x()),qRound(p.y()),false))+.085f,
                         float(p.y()+.5));
    };
    const auto vertex=[&](QVector3D p,float opacity,QVector3D tangent={},float offset=0.f) {
        return wb::Vertex{p.x(),p.y(),p.z(),tangent.x(),tangent.y(),tangent.z(),
                          ink.redF(),ink.greenF(),ink.blueF(),opacity,-2.f,offset};
    };
    const size_t edgeCount=points.size()-(closed?0:1);
    double perimeter=0;
    for (size_t i=0;i<edgeCount;++i)
        perimeter+=QLineF(points[i],points[(i+1)%points.size()]).length();
    const double step=std::max(1.,perimeter/std::max(1,edgeBudget));
    for (size_t i=0;i<edgeCount;++i) {
        const QLineF edge(points[i],points[(i+1)%points.size()]);
        const int count=std::max(1,int(std::ceil(edge.length()/step)));
        QVector3D start=surface(edge.p1()), last=start;
        const auto line=[&](QVector3D p,QVector3D q) {
            const QVector3D direction=q-p;
            if (direction.isNull()) return;
            // The same screen-space normal at both ends keeps the width
            // independent of viewing distance in Qt and in the DX12 bridge.
            for (float offset : {-0.5f,0.5f}) {
                const float width=selected?offset*1.8f:offset;
                mesh.lines.push_back(vertex(p,1.f,direction,width));
                mesh.lines.push_back(vertex(q,1.f,direction,width));
            }
            if (selected) {
                mesh.lines.push_back(vertex(p,1.f));
                mesh.lines.push_back(vertex(q,1.f));
            }
        };
        for (int j=1;j<=count;++j) {
            const auto p=surface(edge.pointAt(double(j)/count));
            if (p.y()!=last.y()) {
                if (last!=start) line(start,last);
                line(last,p);
                start=p;
            }
            last=p;
        }
        if (last!=start) line(start,last);
    }
    if (!closed || points.size()<3) return;
    if (kind!="fill") {
        mesh.tint.add(points,kind=="place"?1:kind=="biome"?4:2);
        return;
    }
    const auto triangles=wb::triangulateOverlay(points);
    if (triangles.empty()) return;
    const int divisions=std::clamp(int(std::sqrt(double(faceBudget)/triangles.size())),1,96);
    const float alpha=selected?.22f:.105f;
    auto triangle=[&](QVector3D p,QVector3D q,QVector3D r) {
        mesh.fills.push_back(vertex(p,alpha));
        mesh.fills.push_back(vertex(q,alpha));
        mesh.fills.push_back(vertex(r,alpha));
    };
    std::array<std::array<QVector3D,97>,2> rows{};
    for (const auto &face:triangles) {
        const QPointF a=points[face[0]], b=points[face[1]], c=points[face[2]];
        const auto begin=mesh.fills.size();
        const int n=std::min(divisions,std::max(1,int(std::ceil(std::max({QLineF(a,b).length(),
            QLineF(b,c).length(),QLineF(a,c).length()})))));
        const auto first=surface(a);
        bool flat=true;
        for (int j=0;j<=n;++j) {
            auto &current=rows[j&1];
            const auto &previous=rows[(j+1)&1];
            for (int i=0;i<=n-j;++i) {
                current[i]=surface((a*(n-j-i)+b*i+c*j)/n);
                if (current[i].y()!=first.y()) flat=false;
                if (!j) continue;
                triangle(previous[i],previous[i+1],current[i]);
                if (i>0) triangle(previous[i],current[i],current[i-1]);
            }
        }
        if (flat && n>1) {
            mesh.fills.resize(begin);
            triangle(first,surface(b),surface(c));
        }
    }
}
} // namespace

std::shared_ptr<const wb::MapOverlayMesh> Viewport::mapOverlayMesh(bool draft) const {
    if (!m_editor || m_builder || m_editor->tool()!=8) return {};
    checkMapSurface();
    auto &cache=draft?m_draftOverlay:m_savedOverlay;
    if (cache) return cache;
    if (draft && m_overlayDraft.isEmpty()) return {};
    const auto rows=draft?QJsonArray{m_overlayDraft}:m_editor->world().layout.value("markers").toArray();
    if (rows.isEmpty()) return {};
    auto result=std::make_shared<wb::MapOverlayMesh>();
    const auto selected=m_overlayDraft.value("id").toString();
    int areas=0;
    for (const auto item:rows)
        if (item.toObject()["points"].toArray().size()>1) ++areas;
    const int edges=draft?4096:std::min(8192,24576/std::max(1,areas));
    const int faces=draft?4096:std::min(8192,16384/std::max(1,areas));
    for (const auto item:rows) {
        const auto mark=item.toObject();
        const auto id=mark["id"].toString(), kind=mark["kind"].toString();
        if (!draft && selected==id) continue;
        const auto coords=mark["points"].toArray();
        if (coords.isEmpty() || coords.size()>257) continue;
        std::vector<QPointF> points;
        points.reserve(coords.size());
        for (const auto v:coords) {
            const auto pair=v.toArray();
            if (pair.size()!=2 || std::abs(pair[0].toDouble())>29999984 || std::abs(pair[1].toDouble())>29999984)
                break;
            points.emplace_back(pair[0].toDouble(),pair[1].toDouble());
        }
        if (points.size()!=size_t(coords.size())) continue;
        const auto first=points.front();
        const double y=kind=="spawn" && mark.contains("y")?mark["y"].toDouble():
            mapMarkerHeight(qRound(first.x()),qRound(first.y()),kind=="spawn");
        const QVector3D foot(float(first.x()+.5),float(y),float(first.y()+.5));
        const auto lift=noteLift(mark);
        const auto pin=foot+QVector3D(0,lift,0);
        if (lift>0) addNoteStem(*result,foot,pin);
        result->anchors.push_back({id,kind,mark["name"].toString(),pin,float(mark["yaw"].toDouble())});
        if (points.size()<2) continue;
        const bool closed=!draft || m_overlayClosed;
        if (closed && points.size()==2) {
            const auto other=points.back();
            points={first,{other.x(),first.y()},other,{first.x(),other.y()}};
        }
        addMapArea(*result,*this,points,kind,closed,draft,edges,faces);
    }
    const auto &world=m_editor->world();
    result->tint.build(world.originX,world.originZ,world.width,world.depth);
    cache=std::move(result);
    return cache;
}

// The geometry is depth tested by the GPU. Only the small set of 2D labels
// and active editing controls need a CPU visibility check. Use a fixed-size
// direct-mapped cache, visiting nearby columns first on long sight lines.
bool Viewport::mapOverlayVisible(QVector3D target) const {
    if (!m_editor || m_builder || !qIsFinite(target.x()) || !qIsFinite(target.y()) || !qIsFinite(target.z()) ||
        std::abs(target.x())>30000000 || std::abs(target.z())>30000000) return false;
    checkMapSurface();
    if (target.y()>=wb::World::MaxY && m_camera.y()>=wb::World::MaxY) return true;
    // Rotation only changes the projection. Reuse line-of-sight results
    // for that exact eye/anchor pair until either one or the surface changes.
    if (m_mapSight.empty()) m_mapSight.resize(2048);
    auto &entry=m_mapSight[qHashMulti(size_t(0),target.x(),target.y(),target.z()) & (m_mapSight.size()-1)];
    if (!entry.valid || entry.eye!=m_camera || entry.target!=target)
        entry={target,m_camera,true,traceMapOverlay(target)};
    return entry.visible;
}

bool Viewport::traceMapOverlay(QVector3D target) const {
    const auto &w=m_editor->world();
    if (m_mapOcclusion.empty()) m_mapOcclusion.resize(32768);
    const auto blocked=[&](QVector3D at) {
        const int x=qFloor(at.x()), z=qFloor(at.z());
        if (!w.visiblePartition(x,z)) return false;
        const int column=w.column(x,z);
        auto &slot=m_mapOcclusion[(uint32_t(column)*2654435761u)>>17];
        if (slot.column!=column) {
            slot.column=column;
            slot.top=int16_t(w.columnTop(x,z,w.height(x,z))+1);
        }
        return at.y()+.14f<slot.top;
    };
    // A very short, near-vertical projection can still be below the surface.
    if (blocked(target)) return false;
    const QVector3D ray=m_camera-target;
    const float length=std::max(std::abs(ray.x()),std::abs(ray.z()));
    const float end=ray.y()>0 ? std::clamp((wb::World::MaxY-target.y())/ray.y(),0.f,1.f) : 1.f;
    const float span=length*end;
    for (int i=0;i<128;++i) {
        const float t=i<16 ? float(i)+.56f : 16.f+(i-15.5f)*std::max(1.f,(span-16.f)/112.f);
        if (t>=span) break;
        if (blocked(target+ray*(t/length))) return false;
    }
    return true;
}

// Only the active draft owns controls. Prepare its world anchors once per
// edit/surface change. Camera updates need one matrix and a bounded pass,
// with no JS roundtrip per point or O(n^2) duplicate checks.
QVariantMap Viewport::mapOverlayControls() const {
    if (!m_editor || m_builder || m_editor->tool()!=8 || m_overlayDraft.isEmpty()) return {};
    checkMapSurface();
    if (m_mapControls.empty()) {
        const auto raw=m_overlayDraft.value("points").toArray();
        const int drawingCount=m_overlayDraft.value("activePointCount").toInt(-1);
        const auto count=drawingCount<0 ? raw.size() : std::min(raw.size(),qsizetype(drawingCount));
        if (!count || count>256) return {};
        const auto kind=m_overlayDraft.value("kind").toString();
        const bool spawn=kind=="spawn";
        const auto anchor=[&](QPoint point) {
            const auto h=spawn && m_overlayDraft.contains("y") ? m_overlayDraft.value("y").toDouble() :
                         mapMarkerHeight(point.x(),point.y(),spawn);
            return QVector3D(float(point.x())+.5f,float(h+noteLift(m_overlayDraft)),float(point.y())+.5f);
        };
        const bool rectangle=drawingCount<0 && count==2;
        const bool insertable=drawingCount<0 && count>=2 && count<256 &&
                              (kind=="region" || kind=="place" || kind=="biome");
        std::vector<QPoint> points;
        points.reserve(rectangle?4:count);
        for(int i=0;i<count;++i) {
            const auto row=raw.at(i).toArray();
            if (row.size()!=2) return {};
            const QPoint point(row.at(0).toInt(),row.at(1).toInt());
            if (std::abs(qint64(point.x()))>29999984 || std::abs(qint64(point.y()))>29999984) return {};
            points.push_back(point);
        }
        if (rectangle) {
            const auto a=points.front(), b=points.back();
            points={a,{b.x(),a.y()},b,{a.x(),b.y()}};
        }
        m_mapControls.reserve(points.size()*(insertable?2:1));
        QSet<QPoint> occupied;
        for(int i=0;i<int(points.size());++i) {
            m_mapControls.push_back({anchor(points[i]),rectangle ? ((i&1)?-1:i/2) : i,false,points[i]});
            if (insertable) occupied.insert(points[i]);
        }
        if (insertable) for(int i=0;i<int(points.size());++i) {
            const QPoint sum=points[i]+points[(i+1)%points.size()];
            // Same rounding as Math.round(), including negative half cells.
            const QPoint mid(qFloor(sum.x()*.5+.5),qFloor(sum.y()*.5+.5));
            if (!occupied.contains(mid)) m_mapControls.push_back({anchor(mid),i,true,mid});
        }
    }
    const auto transform=viewProjection();
    const auto bounds=boundingRect().adjusted(-12,-12,12,12);
    QVariantList handles,inserts;
    std::array<QPointF,256> ends;
    std::array<bool,256> shown{};
    int corners=0;
    for (const auto &control:m_mapControls) {
        const int index=control.index;
        int corner=-1;
        if (!control.insert) corner=corners++;
        else {
            const auto next=(index+1)%corners;
            if (shown[index] && shown[next] && QLineF(ends[index],ends[next]).length()<36.) continue;
        }
        const auto clip=transform*QVector4D(control.anchor,1);
        if (clip.w()<.15f || clip.z() < -clip.w() || clip.z()>clip.w()) continue;
        const QPointF pixel(width()*.5*(1+clip.x()/clip.w()),height()*.5*(1-clip.y()/clip.w()));
        if (!bounds.contains(pixel) || !mapOverlayVisible(control.anchor)) continue;
        if (corner>=0) {
            ends[corner]=pixel;
            shown[corner]=true;
        }
        if (index<0) continue;
        QVariantMap row{{"x",pixel.x()},{"y",pixel.y()},{"index",index}};
        if (control.insert) {
            row["point"]=QVariantList{control.point.x(),control.point.y()};
            inserts.push_back(row);
        } else handles.push_back(row);
    }
    return {{"handles",handles},{"inserts",inserts}};
}

QVariantList Viewport::mapOverlayLabels() const {
    const auto saved=mapOverlayMesh(false), draft=mapOverlayMesh(true);
    struct Candidate {
        const wb::MapOverlayMesh::Anchor *mark;
        QPointF screen;
        int priority;
        float depth;
    };
    std::vector<Candidate> candidates;
    const auto matrix=viewProjection();
    const auto north=qRadiansToDegrees(std::atan2(forward().x(),-forward().z()))+180.;
    for (const auto &mesh:{draft,saved}) {
        if (!mesh) continue;
        for (const auto &anchor:mesh->anchors) {
            const auto p=matrix*QVector4D(anchor.point,1);
            if (p.w()<.15f || std::abs(p.x())>p.w() || std::abs(p.y())>p.w() || p.z()>p.w()) continue;
            const int rank=mesh==draft?0:anchor.kind=="spawn"?1:anchor.kind=="note"?2:3;
            candidates.push_back({&anchor,{width()*.5*(1+p.x()/p.w()),height()*.5*(1-p.y()/p.w())},rank,p.w()});
        }
    }
    std::stable_sort(candidates.begin(),candidates.end(),[](const auto &a,const auto &b){
        return a.priority!=b.priority?a.priority<b.priority:a.depth<b.depth;
    });
    QVariantList out;
    std::vector<QRectF> occupied;
    int attempts=0;
    for (const auto &c:candidates) {
        if (out.size()>=96 || attempts>=160) break;
        const auto &m=*c.mark;
        const bool pin=m.kind=="note" || m.kind=="spawn";
        const double x=c.screen.x(),y=c.screen.y()-(m.kind=="spawn"?18:0);
        const int tagWidth=std::clamp(int(m.name.size())*13+16,42,164);
        const bool left=x+tagWidth+14>width() && x>width()*.5;
        const QRectF tag(left?x-14-tagWidth:x+14,std::clamp(y-11.,0.,std::max(0.,height()-22.)),tagWidth,24);
        const bool label=c.priority<2 || (occupied.size()<32 &&
            std::none_of(occupied.begin(),occupied.end(),[&](const QRectF &r){return r.intersects(tag);}));
        if (!label && !pin) continue;
        ++attempts;
        if (!mapOverlayVisible(m.point)) continue;
        if (label) occupied.push_back(tag);
        out.push_back(QVariantMap{{"id",m.id},{"kind",m.kind},{"name",label?m.name:QString()},
                                  {"yaw",m.yaw},{"heading",m.yaw+north},{"x",x},{"y",y},{"left",left},{"tagY",tag.top()-y}});
    }
    return out;
}

QString Viewport::mapOverlayAt(QPointF screen) const {
    // Containment at the first actual hit prevents the projected outline
    // selecting a distant valley through a ridge. Also works in scene gaps.
    const auto hit=mapMarkerPoint(screen,true);
    if (!hit.contains("x")) return {};
    const int x=hit["x"].toInt(),z=hit["z"].toInt();
    const auto rows=m_editor->world().layout["markers"].toArray();
    for (int i=int(rows.size())-1;i>=0;--i) {
        const auto m=rows[i].toObject();
        const auto points=m["points"].toArray();
        if (points.size()<2) continue;
        wb::mapdata::Shape shape;
        for (const auto vertex:points) {
            const auto coords=vertex.toArray();
            const QPoint p(coords[0].toInt(),coords[1].toInt());
            shape.bounds|=QRect(p,QSize(1,1));
            shape.points.push_back(p);
        }
        if (shape.contains(x,z)) return m["id"].toString();
    }
    return {};
}
