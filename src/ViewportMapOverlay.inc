#include "MapOverlayMesh.h"
#include "OverlayPolygon.h"
#include "core/MapMarkerData.h"

void Viewport::invalidateMapOverlay() {
    m_savedOverlay.reset();
    m_draftOverlay.reset();
    m_overlayDraft={};
    m_overlayClosed=false;
}

void Viewport::checkMapSurface() const {
    if (!m_editor) return;
    const auto &w=m_editor->world();
    if (m_mapMarkerRevision==m_editor->revision() && m_mapMarkerGeneration.lock()==w.generated) return;
    m_mapMarkerHeights.clear();
    m_mapOcclusion.clear();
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
    m_overlayClosed=closed;
    m_draftOverlay.reset();
    update();
}

namespace {
QColor overlayInk(const QString &kind) {
    if (kind=="place") return QColor(134,200,250);
    if (kind=="biome") return QColor(135,216,151);
    if (kind=="fill") return QColor(117,221,206);
    return QColor(204,156,244);
}

// The body and outline are real world-space triangles and lines. A bounded
// barycentric grid follows the terrain inside concave regions. Flat triangles
// are collapsed to one face. No polygons are allocated per column or per frame.
void addMapArea(wb::MapOverlayMesh &mesh, const Viewport &view, const std::vector<QPointF> &points,
                const QColor &ink, bool closed, bool selected, int edgeBudget, int faceBudget) {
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
        result->anchors.push_back({id,kind,mark["name"].toString(),
            {float(first.x()+.5),float(y),float(first.y()+.5)},float(mark["yaw"].toDouble())});
        if (points.size()<2) continue;
        const bool closed=!draft || m_overlayClosed;
        if (closed && points.size()==2) {
            const auto other=points.back();
            points={first,{other.x(),first.y()},other,{first.x(),other.y()}};
        }
        addMapArea(*result,*this,points,overlayInk(kind),closed,draft,edges,faces);
    }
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
    const auto &w=m_editor->world();
    if (target.y()>=wb::World::MaxY && m_camera.y()>=wb::World::MaxY) return true;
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
                                  {"yaw",m.yaw},{"x",x},{"y",y},{"left",left},{"tagY",tag.top()-y}});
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
