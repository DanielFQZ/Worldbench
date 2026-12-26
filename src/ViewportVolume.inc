// Included by Viewport.cpp. The renderer reads a single tentative range during
// synchronization. Mouse motion never copies the graph library or rebuilds PCG.
namespace {
// Test the same prism edges as updateBounds. Clip at the near plane before
// measuring screen distance and recover the world hit with perspective weights.
template <class Accept>
void volumeEdgeHits(const wb::PcgVolume &v, const QMatrix4x4 &view, QSizeF screen, QPointF mouse,
                    bool capsOnly, Accept accept) {
    const auto pose = v.orientation();
    auto edge = [&](QVector3D a, QVector3D b, int cap) {
        auto qa = view * QVector4D(a, 1), qb = view * QVector4D(b, 1);
        const auto za = qa.w() + qa.z(), zb = qb.w() + qb.z();
        if (za <= 0 && zb <= 0) return;
        if (za <= 0) {
            a += (b - a) * (za / (za - zb));
            qa = view * QVector4D(a, 1);
        } else if (zb <= 0) {
            b += (a - b) * (zb / (zb - za));
            qb = view * QVector4D(b, 1);
        }
        if (qa.w() < .01f || qb.w() < .01f) return;
        auto project = [&](QVector4D p) {
            return QPointF((p.x()/p.w()+1) * screen.width()*.5, (1-p.y()/p.w()) * screen.height()*.5);
        };
        const auto p = project(qa), line = project(qb)-p;
        const double length2 = QPointF::dotProduct(line, line);
        if (length2 < 1e-6) return;
        const double t = std::clamp(QPointF::dotProduct(mouse-p,line)/length2, 0., 1.);
        const double d = QLineF(mouse, p+line*t).length();
        if (d <= 5.)
            accept(a+(b-a)*float(t*qa.w()/((1-t)*qb.w()+t*qa.w())),cap,d);
    };
    auto ring = [&](const auto &points) {
        auto at = [&](QPointF p, float y) { return pose.map(QVector3D(float(p.x()), y, float(p.y()))); };
        auto lo = at(points.back(),v.min.y()), hi = at(points.back(),v.max.y());
        for (auto p : points) {
            const auto down = at(p,v.min.y()), up = at(p,v.max.y());
            edge(hi,up,1);
            edge(lo,down,0);
            if (!capsOnly) edge(down,up,-1);
            lo = down;
            hi = up;
        }
    };
    if (!v.polygon.empty()) {
        ring(v.polygonPoints());
        return;
    }
    auto box = [&](float margin) {
        const float x0 = v.min.x()+margin, z0 = v.min.z()+margin;
        const float x1 = v.max.x()-margin, z1 = v.max.z()-margin;
        ring(std::array<QPointF,4>{QPointF(x0,z0),QPointF(x1,z0),QPointF(x1,z1),QPointF(x0,z1)});
    };
    box(0);
    if (!capsOnly && v.transition>0)
        box(std::min({v.transition, (v.max.x()-v.min.x())*.475f, (v.max.z()-v.min.z())*.475f}));
}
}

const wb::PcgVolume &Viewport::volumeForDisplay(const wb::PcgVolume &stored) const {
    return m_volumeEdit && m_volumeEdit->original.id == stored.id ? m_volumeEdit->preview : stored;
}

const wb::PcgVolume *Viewport::editableVolume() const {
    if (!m_editor || m_builder || m_editor->inspectionOnly() || m_editor->tool()!=-1 ||
        !m_editor->placementAsset().isEmpty() || m_gizmoMode!=0 || m_gizmoDragging ||
        m_editor->selectedNodes().size()!=1 || width()<2 || height()<2)
        return nullptr;
    for (const auto &v : m_editor->renderCreation().volumes)
        if (v.visible && v.id == m_editor->selectedNode()) return &v;
    return nullptr;
}

QVariantMap Viewport::volumePolygonOverlay() const {
    const auto *selected = editableVolume();
    if (!selected) return {};
    const auto &v = volumeForDisplay(*selected);
    const auto ring = v.polygonPoints();
    const auto pose = v.orientation();
    const auto view = viewProjection();
    const auto *graph = wb::libraryGraph(m_editor->renderCreation(), v.graphId);
    QVariantList handles, inserts, heights;
    const QRectF bounds = boundingRect().adjusted(5,5,-5,-5);
    auto visible = [&](QVector3D p, QPointF &screen) {
        const auto q = view * QVector4D(p, 1);
        if (q.w() <= .15f || q.z() < -q.w() || q.z() > q.w()) return false;
        screen = {(1+q.x()/q.w())*width()*.5, (1-q.y()/q.w())*height()*.5};
        return bounds.contains(screen) && mapOverlayVisible(p);
    };
    // A very tall range may meet the terrain with its entire top rim offscreen.
    // Offer the corresponding upright at the surface if the upper corner is out
    // of view. Never expose a handle through a ridge.
    auto locate = [&](QPointF local, QVector3D &world, QPointF &screen) {
        world = pose.map(QVector3D(float(local.x()),v.max.y(),float(local.y())));
        if (visible(world,screen)) return true;
        if (v.rotation.x()!=0 || v.rotation.z()!=0) return false;
        const float surface = float(mapMarkerHeight(qFloor(world.x()),qFloor(world.z()),false)) + .125f;
        if (surface >= v.max.y()) return false;
        world.setY(std::max(surface,v.min.y()));
        return visible(world,screen);
    };
    auto handle = [](QPointF p, int i, QVector3D w) {
        return QVariantMap{{"x",p.x()},{"y",p.y()},{"index",i},{"world",QVariant::fromValue(w)}};
    };
    QPointF anchor;
    QVector3D anchorWorld;
    double score = -1e9;
    auto consider = [&](QPointF p, QVector3D w) {
        const double s = p.x() - std::abs(p.y()-height()*.5)*.2 - (p.x()>width()-90?100:0);
        if (s>score) { score=s; anchor=p; anchorWorld=w; }
    };
    const int n = int(ring.size());
    for (int i=0; i<n; ++i) {
        QVector3D world;
        QPointF p;
        if (locate(ring[i],world,p)) {
            handles.append(handle(p,i,world));
            consider(p,world);
        }
    }
    if (ring.size() < wb::PcgVolume::MaxPolygonPoints)
        for (int i=0; i<n; ++i) {
            QVector3D world;
            QPointF p;
            if (!locate((ring[i]+ring[(i+1)%n])*.5,world,p)) continue;
            // Keep small contours legible. Only test the two adjacent vertices
            // here so the per-camera projection stays linear in the ring size.
            const auto end = [&](QPointF xz) {
                const auto q = view * QVector4D(pose.map(QVector3D(float(xz.x()),v.max.y(),float(xz.y()))),1);
                return q.w()>.15f && QLineF(p,QPointF((1+q.x()/q.w())*width()*.5,
                                                       (1-q.y()/q.w())*height()*.5)).length()<19;
            };
            if (end(ring[i]) || end(ring[(i+1)%n])) continue;
            inserts.append(handle(p,i,world));
            consider(p,world);
        }
    // A fully buried range has no visible vertices. Keep just the height
    // controls at a visible surface point so the user can raise it again.
    if (score <= -1e9 && v.rotation.x()==0 && v.rotation.z()==0) {
        for (const auto corner : ring) {
            auto w=pose.map(QVector3D(float(corner.x()),v.max.y(),float(corner.y())));
            const int x=qFloor(w.x()), z=qFloor(w.z());
            if (!m_editor->world().visiblePartition(x,z)) continue;
            const auto y=float(mapMarkerHeight(x,z,false))+.125f;
            if (y<v.max.y()) continue;
            w.setY(y);
            QPointF p;
            if (visible(w,p)) consider(p,w);
        }
    }
    if (m_volumeEdit && (m_volumeEdit->kind==VolumeEdit::Lower || m_volumeEdit->kind==VolumeEdit::Upper)
        && m_volumeEdit->index>=0) {
        // Keep the readout pinned to the grabbed badge, even below ground.
        anchorWorld = m_volumeEdit->anchor;
        anchor = projectPoint(anchorWorld);
        score = 0;
    }
    if (score > -1e9 && width()>85 && height()>60) {
        // Keep both height controls usable when the bottom is underground.
        const double x = std::clamp(anchor.x() + (anchor.x()<width()-90 ? 51. : -51.), 38., width()-38.);
        const double y = std::clamp(anchor.y(), 29., height()-29.);
        for (int i=0;i<2;++i) {
            auto item = handle({x,y+(i?-13.:13.)},i,anchorWorld);
            item["value"] = i ? v.max.y() : v.min.y();
            heights.append(item);
        }
    }
    return {{"handles",handles},{"inserts",inserts},{"heights",heights},
            {"material",graph && graph->surfaceMaterial},{"count",n},
            {"dragging",bool(m_volumeEdit)},{"invalid",m_volumeEdit && !m_volumeEdit->valid}};
}

bool Viewport::beginVolumeEdit(QPointF p, bool remove) {
    const auto *v = editableVolume();
    if (!v || m_editor->commandBusy() || m_editor->exportBusy() || m_gesture!=Gesture::None) return false;
    const auto overlay = volumePolygonOverlay();
    VolumeEdit edit;
    edit.start = p;
    edit.revision = m_editor->revision();
    edit.original = edit.preview = *v;
    auto match = [&](const QString &key, VolumeEdit::Kind kind, double threshold) {
        for (const auto &item : overlay.value(key).toList()) {
            const auto row = item.toMap();
            const auto delta = p-QPointF(row["x"].toDouble(),row["y"].toDouble());
            const double d = key=="heights" ? std::max(std::abs(delta.x())/34.,std::abs(delta.y())/11.)
                                            : std::hypot(delta.x(),delta.y());
            if (d > threshold) continue;
            edit.anchor = row["world"].value<QVector3D>();
            edit.index = row["index"].toInt();
            edit.kind = key=="heights" && edit.index==0 ? VolumeEdit::Lower : kind;
            threshold = d;
        }
        return edit.index>=0;
    };
    if (remove) {
        if (!match("handles",VolumeEdit::Remove,10.)) return false;
        if (overlay["count"].toInt() <= 3) return true;
    } else if (!match("heights",VolumeEdit::Upper,1.) && !match("handles",VolumeEdit::Vertex,10.) &&
               !match("inserts",VolumeEdit::Insert,10.)) {
        // A line can pass behind the move gizmo. Never take its axis drag.
        if (overGizmo(p)) return false;
        float closest = std::numeric_limits<float>::max();
        volumeEdgeHits(*v,viewProjection(),size(),p,true,[&](QVector3D w,int cap,double) {
            const auto dist = (w-m_camera).lengthSquared();
            if (dist>=closest || !mapOverlayVisible(w)) return;
            // An edge drag follows the projected axis. Paired arrow controls
            // instead use screen up, even from a near top-down viewpoint.
            edit.kind = cap ? VolumeEdit::Upper : VolumeEdit::Lower;
            edit.anchor = w;
            closest = dist;
        });
        if (closest==std::numeric_limits<float>::max()) return false;
    }
    m_volumeEdit = std::move(edit);
    moveVolumeEdit(p);
    return true;
}

void Viewport::moveVolumeEdit(QPointF p) {
    if (!m_volumeEdit) return;
    auto &edit = *m_volumeEdit;
    const auto &base = edit.original;
    const auto pose = base.orientation();
    const auto front = forward(), side = right(), up = QVector3D::crossProduct(side,front);
    const auto axis = pose.mapVector(QVector3D(0,1,0));
    const float focal = float(height()*.5/std::tan(qDegreesToRadians(30.)));
    const float depth = QVector3D::dotProduct(edit.anchor-m_camera,front);
    const auto delta = p-edit.start;
    auto next = base;
    edit.valid = true;
    if (edit.kind==VolumeEdit::Upper || edit.kind==VolumeEdit::Lower) {
        // Use the derivative of the actual projected axis, with a screen-up
        // fallback when the camera looks straight down the height axis.
        const auto origin = projectPoint(edit.anchor);
        const float dz = QVector3D::dotProduct(axis,front);
        const QPointF direction(focal*QVector3D::dotProduct(side,axis)-(origin.x()-width()*.5)*dz,
                               -focal*QVector3D::dotProduct(up,axis)-(origin.y()-height()*.5)*dz);
        const auto len2 = QPointF::dotProduct(direction,direction);
        double change = -delta.y()*depth/focal;
        if (edit.index<0 && len2 > .04*focal*focal) {
            const auto t = QPointF::dotProduct(delta,direction)/len2;
            change = t*depth/std::max(.2,1.-t*dz);
        }
        const float step = float(std::round(std::clamp(change,-1e6,1e6)));
        if (step!=0 && edit.kind==VolumeEdit::Upper)
            next.max.setY(std::max(base.min.y()+1,base.max.y()+step));
        else if (step!=0)
            next.min.setY(std::min(base.max.y()-1,base.min.y()+step));
    } else {
        auto points = base.polygonPoints();
        int index = edit.index;
        if (edit.kind==VolumeEdit::Remove) {
            points.erase(points.begin()+index);
        } else {
            if (edit.kind==VolumeEdit::Insert) {
                const auto middle = (points[index]+points[(index+1)%points.size()])*.5;
                points.insert(points.begin()+index+1,middle);
                ++index;
            }
            auto ray = [&](QPointF q) {
                return front+side*float(q.x()-width()*.5)/focal-up*float(q.y()-height()*.5)/focal;
            };
            const auto a = ray(edit.start), b = ray(p);
            const float d0 = QVector3D::dotProduct(axis,a), d1 = QVector3D::dotProduct(axis,b);
            QVector3D movement;
            if (std::abs(d0)>.025f && std::abs(d1)>.025f && d0*d1>0) {
                const auto plane = QVector3D::dotProduct(axis,edit.anchor-m_camera);
                movement = b*(plane/d1)-a*(plane/d0);
            } else {
                // Edge-on planes have no unique mouse intersection.
                movement = (side*float(delta.x())-up*float(delta.y()))*(depth/focal);
            }
            const auto local = pose.inverted().mapVector(movement);
            points[index] += QPointF(std::round(local.x()),std::round(local.z()));
        }
        QString error;
        if (points != base.polygonPoints()) edit.valid = next.setPolygon(points,error);
    }
    if (edit.valid && next!=base && !base.rotation.isNull()) {
        // A changed bounding box moves the rotation pivot. Compensate exactly
        // so all untouched vertices, including the opposite cap, stay fixed.
        const auto center = (next.min+next.max)*.5f;
        const auto shift = pose.map(center)-center;
        next.min += shift;
        next.max += shift;
    }
    if (edit.valid) edit.preview = std::move(next);
    update();
    emit volumePreviewChanged();
}

void Viewport::finishVolumeEdit(bool cancel) {
    if (!m_volumeEdit) return;
    auto edit = std::move(*m_volumeEdit);
    m_volumeEdit.reset();
    const auto *current = editableVolume();
    if (!cancel && edit.valid && edit.preview!=edit.original && current && *current==edit.original &&
        m_editor->revision()==edit.revision && !m_editor->commandBusy() && !m_editor->exportBusy()) {
        const auto json = edit.preview.toJson();
        m_editor->creationEdit("patch",{{"kind","volumes"},{"id",edit.original.id},
            {"changes",QVariantMap{{"min",json["min"].toVariant()},{"max",json["max"].toVariant()},
                                    {"polygon",json["polygon"].toArray().toVariantList()}}}});
    }
    update();
    emit volumePreviewChanged();
}
