#include "Viewport.h"
#include <QMouseEvent>
#include <cmath>
#include <limits>

void Viewport::finishBuilderBox(bool cancel) {
    if (!m_builderBox)
        return;
    m_builderBox = false;
    if (cancel || !m_builder || !m_builder->asset() || m_builderBoxRevision != m_builder->revision()) {
        emit cameraChanged();
        return;
    }
    if (m_builderVolumeBox && QLineF(m_builderBoxStart, m_builderBoxEnd).length() < 6) {
        auto id = pickBuilderBox(m_builderBoxEnd);
        if (!id.isEmpty())
            m_builder->selectionBox("select", {{"id", id}});
        emit cameraChanged();
        return;
    }
    if (m_builderVolumeBox) {
        QVector3D lo, hi;
        for (int k = 0; k < 3; ++k) {
            lo[k] = std::min(m_builderBoxFrom[k], m_builderBoxTo[k]);
            hi[k] = std::max(m_builderBoxFrom[k], m_builderBoxTo[k]) + 1;
        }
        hi.setY(lo.y() + std::clamp(m_builder->options()["boxHeight"].toInt(), 1, 384));
        auto size = hi - lo;
        m_builder->selectionBox("add", {{"position", QVariantList{lo.x(), lo.y(), lo.z()}},
                                        {"size", QVariantList{size.x(), size.y(), size.z()}}});
    } else {
        auto rect = QRectF(m_builderBoxStart, m_builderBoxEnd).normalized();
        if (rect.width() + rect.height() < 6) {
            pick(m_builderBoxEnd);
            if (m_hit.valid && m_hit.y >= -63) {
                m_builder->setOption("selectionMode", "part");
                m_builder->selectAt(QVector3D(m_hit.x, m_hit.y, m_hit.z), m_builderBoxAppend);
            } else if (!m_builderBoxAppend)
                m_builder->selectParts({}, false);
        } else {
            QStringList ids;
            auto offset = m_builder->worldOffset();
            for (const auto &part : m_builder->asset()->parts)
                if (part.visible && !part.subtract) {
                    auto pose = wb::partMatrix(part);
                    for (const auto &block : part.blocks) {
                        auto center = pose.map(QVector3D(block.x + .5f, block.y + .5f, block.z + .5f));
                        if (center.y() >= m_builder->options()["clipHeight"].toInt())
                            continue;
                        bool visible;
                        auto p = projectPoint(center + offset, &visible);
                        if (visible && rect.contains(p)) {
                            ids.append(part.id);
                            break;
                        }
                    }
                }
            m_builder->selectParts(ids, m_builderBoxAppend);
        }
    }
    emit cameraChanged();
}
QVector3D Viewport::builderBoxPoint(QPointF p) const {
    auto inv = viewProjection().inverted();
    auto far = inv * QVector4D(float(p.x() / width() * 2 - 1), float(1 - p.y() / height() * 2), 1, 1);
    auto ray = (far.toVector3DAffine() - m_camera).normalized();
    auto offset = m_builder->worldOffset();
    if (std::abs(ray.y()) > .0001f) {
        auto t = (m_builderBoxFrom.y() + offset.y() - m_camera.y()) / ray.y();
        if (t > 0 && t < 10000) {
            auto v = m_camera + ray * t - offset;
            return {float(std::floor(v.x())), m_builderBoxFrom.y(), float(std::floor(v.z()))};
        }
    }
    return m_builderBoxFrom;
}
void Viewport::updateBuilderHover(QPointF p) {
    m_builderPointerInside = true;
    m_pointer = p;
    m_builderHoverValid = m_builderEraseValid = m_builderFaceValid = false;
    if (!m_builder || !m_builder->asset() || !m_editor)
        return;
    auto inv = viewProjection().inverted();
    auto far = inv * QVector4D(float(p.x() / width() * 2 - 1), float(1 - p.y() / height() * 2), 1, 1);
    auto ray = (far.toVector3DAffine() - m_camera).normalized();
    auto hit = m_editor->pickWorld().raycast(m_camera, ray, 10000, false, true);
    auto offset = m_builder->worldOffset();
    if (hit.valid) {
        auto local = QVector3D(hit.x, hit.y, hit.z) - offset;
        m_builderEraseCell = local;
        m_builderFaceNormal = hit.normal;
        m_builderFaceValid = true;
        // The inspector already indexes the composed asset separately from its ground plane.
        // Use that index so moving the cursor does not scan an entire large building.
        const auto &world = m_editor->pickWorld();
        m_builderEraseValid =
            world.generated && world.generated->cells.contains(world.key(hit.x, hit.y, hit.z));
        m_builderHoverCell = local + hit.normal;
        m_builderHoverValid = true;
    } else {
        auto point = builderPoint(p, true);
        if (std::isfinite(point.x())) {
            m_builderHoverCell = {float(std::floor(point.x() - offset.x())),
                                  float(std::floor(point.y() - offset.y())),
                                  float(std::floor(point.z() - offset.z()))};
            m_builderHoverValid = true;
            m_builderEraseCell = m_builderHoverCell - QVector3D(0, 1, 0);
            m_builderFaceNormal = {0, 1, 0};
            m_builderFaceValid = true;
        }
    }
    if (m_builderHoverValid &&
        (std::abs(m_builderHoverCell.x()) > 4096 || std::abs(m_builderHoverCell.z()) > 4096 ||
         std::abs(m_builderHoverCell.y()) > 4096))
        m_builderHoverValid = false;
    emit cameraChanged();
    update();
}

void Viewport::setBuilder(StructureEditor *builder) {
    if (m_builder == builder)
        return;
    if (m_builder)
        disconnect(m_builder, nullptr, this, nullptr);
    m_builder = builder;
    m_builderControlKey.clear();
    m_builderLastOffset = builder ? builder->worldOffset() : QVector3D();
    m_builderOffsetAssetId = builder ? builder->assetId() : QString();
    m_builderCacheRevision = ~uint64_t(0);
    m_builderBounds.clear();
    m_builderMasks.clear();
    m_builderSolidSource.clear();
    m_builderSolid.clear();
    if (builder)
        connect(builder, &StructureEditor::previewChanged, this, [this] {
            auto offset = m_builder->worldOffset();
            if (m_builderOffsetAssetId == m_builder->assetId()) {
                m_camera += offset - m_builderLastOffset;
                m_pivot += offset - m_builderLastOffset;
            } else {
                m_builderOffsetAssetId = m_builder->assetId();
                m_builderControlKey.clear();
            }
            m_builderLastOffset = offset;
            if (!m_builder->drawing())
                m_builderHeightStage = false;
            if (!m_builder->gestureActive())
                m_builderHandleDrag = false;
            if (m_builderPointerInside)
                updateBuilderHover(m_pointer);
            emit cameraChanged();
            update();
        });
    emit editorChanged();
    emit cameraChanged();
}
std::pair<QVector3D, QVector3D> Viewport::builderGround() const {
    auto a = m_builder->asset();
    auto pivot = a->pivot + a->modelOrigin;
    const float margin = std::clamp(float(std::max(a->width, a->depth)) * .15f, 4.f, 32.f);
    return {{std::min(a->modelOrigin.x(), pivot.x()) - margin, pivot.y(),
             std::min(a->modelOrigin.z(), pivot.z()) - margin},
            {std::max(a->modelOrigin.x() + a->width, pivot.x() + 1) + margin, pivot.y(),
             std::max(a->modelOrigin.z() + a->depth, pivot.z() + 1) + margin}};
}
QVector3D Viewport::builderPoint(QPointF p, bool add, bool plane) const {
    const auto invalid = QVector3D(std::numeric_limits<float>::quiet_NaN(), 0, 0);
    if (!m_builder || !m_builder->asset() || width() <= 0 || height() <= 0)
        return invalid;
    auto inv = viewProjection().inverted();
    auto far = inv * QVector4D(float(p.x() / width() * 2 - 1), float(1 - p.y() / height() * 2), 1, 1);
    auto direction = (far.toVector3DAffine() - m_camera).normalized();
    if (!plane && m_editor) {
        auto hit = m_editor->pickWorld().raycast(m_camera, direction, 10000, false, true);
        if (hit.valid)
            return QVector3D(hit.x, hit.y, hit.z) + (add ? hit.normal : QVector3D());
    }
    auto bounds = builderGround();
    auto offset = m_builder->worldOffset();
    float y = (plane && m_builder->drawing() ? m_builder->drawStart().y() : bounds.first.y()) + offset.y();
    if (std::abs(direction.y()) > .0001f) {
        float t = (y - m_camera.y()) / direction.y();
        auto hit = m_camera + direction * t;
        auto local = hit - offset;
        if (t > 0 && t < 10000 &&
            (plane || (local.x() >= bounds.first.x() && local.x() < bounds.second.x() &&
                       local.z() >= bounds.first.z() && local.z() < bounds.second.z())))
            return hit;
    }
    return invalid;
}
bool Viewport::builderPress(QMouseEvent *e) {
    if (e->modifiers().testFlag(Qt::AltModifier) || e->button() == Qt::MiddleButton)
        return false;
    if (m_builder->tool() == "block" && (e->button() == Qt::LeftButton || e->button() == Qt::RightButton)) {
        updateBuilderHover(e->position());
        if (e->button() == Qt::LeftButton && m_builderEraseValid)
            m_builder->editBlock(m_builderEraseCell + m_builder->worldOffset(), true);
        if (e->button() == Qt::RightButton && m_builderHoverValid)
            m_builder->editBlock(m_builderHoverCell + m_builder->worldOffset(), false);
        updateBuilderHover(e->position());
        return true;
    }
    if (e->button() != Qt::LeftButton)
        return false;
    if (m_builderHeightStage && m_builder->drawing()) {
        updateBuilderHeight(e->position());
        m_builderHeightStage = false;
        m_builder->drawEnd();
        return true;
    }
    if (pressBuilderHandle(e->position()))
        return true;
    if (pressGizmo(e->position()))
        return true;
    if (m_builder->tool() == "box" || m_builder->tool() == "select") {
        m_builderBoxRevision = m_builder->revision();
        m_builderBox = true;
        m_builderVolumeBox = m_builder->tool() == "box";
        m_builderBoxAppend = e->modifiers().testFlag(Qt::ShiftModifier);
        m_builderBoxStart = m_builderBoxEnd = e->position();
        auto point = builderPoint(e->position(), false) - m_builder->worldOffset();
        if (!std::isfinite(point.x())) {
            if (m_builderVolumeBox) {
                m_builderBox = false;
                auto id = pickBuilderBox(e->position());
                if (!id.isEmpty())
                    m_builder->selectionBox("select", {{"id", id}});
                return true;
            }
            point = {};
        }
        m_builderBoxFrom = m_builderBoxTo =
            QVector3D(std::floor(point.x()), float(std::floor(point.y())), std::floor(point.z()));
        emit cameraChanged();
        return true;
    }
    if (m_builder->tool() == "opening") {
        auto a = m_builder->asset();
        if (!a)
            return true;
        auto inv = viewProjection().inverted();
        auto far = inv * QVector4D(float(e->position().x() / width() * 2 - 1),
                                   float(1 - e->position().y() / height() * 2), 1, 1);
        auto direction = (far.toVector3DAffine() - m_camera).normalized();
        float nearest = 1e9;
        QString id;
        for (const auto &marker : m_builder->markers())
            if (marker.enabled) {
                auto pose = wb::openingMatrix(marker).inverted();
                auto origin = pose.map(m_camera - m_builder->worldOffset() - a->modelOrigin),
                     ray = pose.mapVector(direction);
                float enter = 0, leave = 1e9;
                bool hit = true;
                for (int k = 0; k < 3; ++k) {
                    float low = std::min(marker.position[k], marker.end[k]),
                          high = std::max(marker.position[k], marker.end[k]) + 1;
                    if (std::abs(ray[k]) < .00001f) {
                        if (origin[k] < low || origin[k] > high)
                            hit = false;
                        continue;
                    }
                    float first = (low - origin[k]) / ray[k], last = (high - origin[k]) / ray[k];
                    if (first > last)
                        std::swap(first, last);
                    enter = std::max(enter, first);
                    leave = std::min(leave, last);
                }
                if (hit && enter <= leave && enter < nearest) {
                    nearest = enter;
                    id = marker.id;
                }
            }
        m_builder->select(id, e->modifiers().testFlag(Qt::ShiftModifier));
        return true;
    }
    auto tool = m_builder->tool();
    auto point = builderPoint(e->position(), tool != "erase" && tool != "select" && tool != "face");
    if (!std::isfinite(point.x()))
        return true;
    if (tool == "select" || tool == "face") {
        pick(e->position());
        m_builder->setSelectionNormal(m_hit.valid ? m_hit.normal : QVector3D(0, 1, 0));
        if (tool == "face" && m_hit.valid) {
            auto a = m_builder->asset();
            auto normal = m_hit.normal;
            int axis = normal.x() != 0 ? 0 : normal.y() != 0 ? 1 : 2;
            auto local = QVector3D(m_hit.x, m_hit.y, m_hit.z) - m_builder->worldOffset();
            using Key = std::tuple<int, int, int>;
            std::map<Key, QVector3D> surface;
            std::set<Key> occupied;
            for (auto &b : a->blocks)
                occupied.insert({b.x, b.y, b.z});
            for (auto &b : a->blocks) {
                auto p = QVector3D(b.x, b.y, b.z);
                if (p[axis] + a->modelOrigin[axis] != local[axis])
                    continue;
                auto q = p + normal;
                if (!occupied.contains({int(q.x()), int(q.y()), int(q.z())}))
                    surface[{b.x, b.y, b.z}] = p + a->modelOrigin;
            }
            auto seed = local - a->modelOrigin;
            std::vector<QVector3D> todo{seed}, points;
            std::set<Key> visited;
            for (size_t n = 0; n < todo.size() && points.size() <= 65536; ++n) {
                auto p = todo[n];
                Key key{qRound(p.x()), qRound(p.y()), qRound(p.z())};
                if (visited.contains(key) || !surface.contains(key))
                    continue;
                visited.insert(key);
                points.push_back(surface[key]);
                for (int k = 0; k < 3; ++k)
                    if (k != axis)
                        for (int sign : {-1, 1}) {
                            auto q = p;
                            q[k] += sign;
                            todo.push_back(q);
                        }
            }
            m_builder->selectCells(points);
        } else
            m_builder->selectAt(point, e->modifiers().testFlag(Qt::ShiftModifier));
    } else if (tool == "inside")
        m_builder->command("inside", {{"position", QVariantList{point.x() - m_builder->worldOffset().x(),
                                                                point.y() - m_builder->worldOffset().y(),
                                                                point.z() - m_builder->worldOffset().z()}}});
    else if (tool == "shape") {
        m_builderControlKey.clear();
        m_builder->constrainDraw(e->modifiers().testFlag(Qt::ShiftModifier));
        m_builder->drawBegin(point);
    }
    return true;
}
void Viewport::builderView(const QString &view) {
    if (!m_builder || !m_builder->asset())
        return;
    auto a = m_builder->asset();
    auto center = a->modelOrigin + QVector3D(a->width * .5f, a->height * .5f, a->depth * .5f) +
                  m_builder->worldOffset();
    auto extent = std::max({a->width, a->height, a->depth, 8}) * 1.8f;
    if (view == "problem") {
        auto focus = m_builder->state()["analysis"].toMap()["focus"].toList();
        if (focus.size() == 3)
            center = QVector3D(focus[0].toFloat(), focus[1].toFloat(), focus[2].toFloat()) +
                     m_builder->worldOffset();
        else
            for (const auto &marker : m_builder->markers())
                if (m_builder->selected().contains(marker.id)) {
                    center = (marker.position + marker.end + QVector3D(1, 1, 1)) * .5f + a->modelOrigin +
                             m_builder->worldOffset();
                    break;
                }
        m_pivot = center;
        m_camera = center - forward() * std::clamp(extent, 12.f, 48.f);
        changedCamera();
        return;
    }
    m_pivot = center;
    if (view == "top") {
        m_camera = center + QVector3D(0, extent, .01);
        m_yaw = 0;
        m_pitch = -89;
    } else if (view == "front") {
        m_camera = center + QVector3D(0, 0, extent);
        m_yaw = 0;
        m_pitch = 0;
    } else if (view == "side") {
        m_camera = center + QVector3D(extent, 0, 0);
        m_yaw = -90;
        m_pitch = 0;
    } else {
        resetCamera();
        return;
    }
    changedCamera();
}
QVariantList Viewport::builderOverlay() const {
    QVariantList result;
    if (!m_builder || !m_builder->asset())
        return result;
    auto a = m_builder->asset();
    auto offset = m_builder->worldOffset();
    auto polygon = [&](const std::vector<QVector3D> &vertices, const QString &color, const QString &id,
                       bool line = false, double opacity = .12) {
        QVariantList points;
        for (auto v : vertices) {
            bool visible;
            auto p = projectPoint(v + offset, &visible);
            if (!visible)
                return;
            points.append(QVariantMap{{"x", p.x()}, {"y", p.y()}});
        }
        result.append(QVariantMap{{"points", points},
                                  {"surface", true},
                                  {"line", line},
                                  {"color", color},
                                  {"id", id},
                                  {"opacity", opacity}});
    };
    auto surface = [&](const wb::StructurePart &part, const QString &id, const QString &color) {
        auto mesh = wb::shapeSurface(part);
        auto pose = wb::partMatrix(part);
        if (!part.shapeFrame)
            for (auto &face : mesh.faces) {
                std::vector<QVector3D> points;
                for (int i : face)
                    points.push_back(pose.map(mesh.vertices[i]));
                polygon(points, color, id);
            }
        else
            for (auto [a, b] : wb::shapeEdges(mesh))
                polygon({pose.map(mesh.vertices[a]), pose.map(mesh.vertices[b])}, color, id, true, .8);
    };
    auto ground = builderGround();
    auto lo = ground.first, hi = ground.second;
    polygon({lo, {hi.x(), lo.y(), lo.z()}, hi, {lo.x(), lo.y(), hi.z()}}, "#7794a4", "editing-ground", false,
            .07);
    const int step = std::max(1, int(std::ceil(std::max(hi.x() - lo.x(), hi.z() - lo.z()) / 24)));
    for (float x = std::ceil(lo.x() / step) * step; x < hi.x(); x += step)
        polygon({{x, lo.y(), lo.z()}, {x, hi.y(), hi.z()}}, "#7794a4", "ground-grid", true, .18);
    for (float z = std::ceil(lo.z() / step) * step; z < hi.z(); z += step)
        polygon({{lo.x(), lo.y(), z}, {hi.x(), hi.y(), z}}, "#7794a4", "ground-grid", true, .18);
    if (m_builderCacheRevision != m_builder->revision()) {
        m_builderCacheRevision = m_builder->revision();
        m_builderBounds.clear();
        m_builderMasks.clear();
        for (const auto &part : a->parts)
            if (part.visible && m_builder->selected().contains(part.id))
                m_builderBounds[part.id] = wb::partBounds(part);
        if (m_builder->tool() == "opening" || m_builder->tool() == "inside") {
            if (m_builderSolidSource.identity() != a->blocks.identity()) {
                m_builderSolidSource = a->blocks;
                m_builderSolid.clear();
                for (const auto &block : a->blocks)
                    if (wb::structureSeals(block.state))
                        m_builderSolid.insert({block.x, block.y, block.z});
            }
            for (const auto &marker : m_builder->markers())
                if (marker.enabled && marker.kind != "interior" &&
                    m_builder->selected().contains(marker.id)) {
                    std::set<std::tuple<int, int, int>> mask;
                    for (auto p : wb::openingCells(*a, marker))
                        if (!m_builderSolid.contains({int(p.x()), int(p.y()), int(p.z())}))
                            mask.insert({int(p.x()), int(p.y()), int(p.z())});
                    const int faces[6][4] = {{0, 2, 6, 4}, {1, 5, 7, 3}, {0, 4, 5, 1},
                                             {2, 3, 7, 6}, {0, 1, 3, 2}, {4, 6, 7, 5}};
                    const int delta[6][3] = {{-1, 0, 0}, {1, 0, 0},  {0, -1, 0},
                                             {0, 1, 0},  {0, 0, -1}, {0, 0, 1}};
                    auto &surface = m_builderMasks[marker.id];
                    for (auto [x, y, z] : mask)
                        for (int f = 0; f < 6; ++f) {
                            if (mask.contains({x + delta[f][0], y + delta[f][1], z + delta[f][2]}))
                                continue;
                            std::array<QVector3D, 4> quad;
                            int i = 0;
                            for (int corner : faces[f])
                                quad[i++] = QVector3D(x + (corner & 1 ? 1 : 0), y + (corner & 2 ? 1 : 0),
                                                      z + (corner & 4 ? 1 : 0));
                            surface.push_back(quad);
                        }
                }
        }
    }
    if (m_builderBox && !m_builderVolumeBox) {
        auto r = QRectF(m_builderBoxStart, m_builderBoxEnd).normalized();
        result.append(QVariantMap{{"rectangle", QVariantList{r.x(), r.y(), r.width(), r.height()}}});
    }
    auto box = [&](QVector3D lo, QVector3D hi, QMatrix4x4 pose, QString color, bool fill, QString id) {
        QVariantList points;
        for (int i = 0; i < 8; ++i) {
            bool visible;
            auto p = projectPoint(pose.map(QVector3D(i & 1 ? hi.x() : lo.x(), i & 2 ? hi.y() : lo.y(),
                                                     i & 4 ? hi.z() : lo.z())) +
                                      offset,
                                  &visible);
            if (!visible)
                return;
            points.append(QVariantMap{{"x", p.x()}, {"y", p.y()}});
        }
        result.append(QVariantMap{{"points", points},
                                  {"color", color},
                                  {"fill", fill},
                                  {"id", id},
                                  {"opacity", id == "placement-hover" ? .45 : 1.},
                                  {"lineWidth", id == "placement-hover" ? 1. : 1.5}});
    };
    for (const auto &selection : m_builder->selectionBoxes())
        box(selection.position, selection.position + selection.size, {}, "#7bd9ec", false, selection.id);
    if (m_builderBox && m_builderVolumeBox && QLineF(m_builderBoxStart, m_builderBoxEnd).length() >= 6) {
        QVector3D lo, hi;
        for (int k = 0; k < 3; ++k) {
            lo[k] = std::min(m_builderBoxFrom[k], m_builderBoxTo[k]);
            hi[k] = std::max(m_builderBoxFrom[k], m_builderBoxTo[k]) + 1;
        }
        hi.setY(lo.y() + m_builder->options()["boxHeight"].toInt());
        box(lo, hi, {}, "#ffd76c", false, "selection-preview");
    }
    if (m_builder->tool() == "block") {
        if (m_builderHoverValid)
            box(m_builderHoverCell, m_builderHoverCell + QVector3D(1, 1, 1), {}, "#a7e8b8", false,
                "placement-hover");
    }
    if (m_builderFaceValid && !m_builderHandleDrag && !m_builder->drawing()) {
        int axis = m_builderFaceNormal.x() != 0 ? 0 : m_builderFaceNormal.y() != 0 ? 1 : 2;
        int u = (axis + 1) % 3, v = (axis + 2) % 3;
        QVariantList points;
        bool allVisible = true;
        for (auto uv : {QPoint(0, 0), QPoint(1, 0), QPoint(1, 1), QPoint(0, 1)}) {
            auto point = m_builderEraseCell;
            point[axis] += m_builderFaceNormal[axis] > 0 ? 1.002f : -.002f;
            point[u] += uv.x();
            point[v] += uv.y();
            bool visible;
            auto screen = projectPoint(point + offset, &visible);
            allVisible &= visible;
            points.append(QVariantMap{{"x", screen.x()}, {"y", screen.y()}});
        }
        if (allVisible)
            result.append(
                QVariantMap{{"points", points}, {"face", true}, {"color", "#eacb78"}, {"id", "hit-face"}});
    }
    if (m_builderHandleDrag && !m_builderHandlePart)
        box(m_builderHandlePreviewLo, m_builderHandlePreviewHi, {}, "#eacb78", false, "resize-preview");
    if (m_builderHandleDrag && m_builderHandlePart)
        surface(*m_builderHandlePart, "deformation-preview", "#a7e8b8");
    for (auto handle : builderHandles()) {
        result.append(handle);
        auto h = handle.toMap();
        if (h["selected"].toBool()) {
            auto p = h["point"].toList();
            QVector3D world(p[0].toFloat(), p[1].toFloat(), p[2].toFloat());
            world += offset;
            bool visible;
            auto start = projectPoint(world, &visible);
            for (int k = 0; k < 3; ++k) {
                QVector3D unit;
                unit[k] = 1;
                auto direction = projectPoint(world + unit, &visible) - start;
                auto length = std::hypot(direction.x(), direction.y());
                if (length < .1)
                    continue;
                auto end = start + direction * ((64 + k * 18) / length);
                result.append(QVariantMap{{"axisGizmo", true},
                                          {"axis", k},
                                          {"x", end.x()},
                                          {"y", end.y()},
                                          {"fromX", start.x()},
                                          {"fromY", start.y()},
                                          {"color", QStringList{"#eb7777", "#8bd584", "#7caaf1"}[k]}});
            }
        }
    }
    for (auto &p : a->parts)
        if (p.visible && m_builder->selected().contains(p.id)) {
            auto bounds = m_builderBounds.value(p.id);
            box(bounds.first, bounds.second, {}, "#7bd9ec", false, p.id);
        }
    if (!m_builder->selectedCells().empty() && m_builder->selectionBoxes().empty()) {
        QVector3D lo(1e9, 1e9, 1e9), hi(-1e9, -1e9, -1e9);
        for (auto &b : m_builder->selectedCells()) {
            QVector3D p(b.x, b.y, b.z);
            for (int k = 0; k < 3; ++k) {
                lo[k] = std::min(lo[k], p[k]);
                hi[k] = std::max(hi[k], p[k] + 1);
            }
        }
        box(lo, hi, {}, "#7bd9ec", false, "cells");
    }
    if (m_builder->tool() == "pivot") {
        auto pivot = a->pivot + a->modelOrigin;
        box(pivot, pivot + QVector3D(1, 1, 1), {}, "#ffd76c", true, "pivot");
    }
    if (m_builder->tool() == "opening" || m_builder->tool() == "inside")
        for (auto &m : m_builder->markers())
            if (m.enabled) {
                auto lo = m.position + a->modelOrigin, hi = m.end + a->modelOrigin + QVector3D(1, 1, 1),
                     center = (lo + hi) * .5f;
                QMatrix4x4 pose;
                pose.translate(center);
                pose.rotate(m.rotation.z(), 0, 0, 1);
                pose.rotate(m.rotation.y(), 0, 1, 0);
                pose.rotate(m.rotation.x(), 1, 0, 0);
                pose.translate(-center);
                box(lo, hi, pose, m_builder->selected().contains(m.id) ? "#ffd76c" : "#80dacb", true, m.id);
                if (m_builder->selected().contains(m.id) && m.kind != "interior") {
                    const auto cached = m_builderMasks.constFind(m.id);
                    if (cached == m_builderMasks.cend())
                        continue;
                    for (const auto &quad : cached.value()) {
                        QVariantList points;
                        bool allVisible = true;
                        for (auto vertex : quad) {
                            bool visible;
                            auto p = projectPoint(vertex + a->modelOrigin + offset, &visible);
                            allVisible &= visible;
                            points.append(QVariantMap{{"x", p.x()}, {"y", p.y()}});
                        }
                        if (allVisible)
                            result.append(
                                QVariantMap{{"points", points}, {"mask", true}, {"color", "#ffd76c"}});
                    }
                }
            }
    if (m_builder->drawing()) {
        auto options = m_builder->options();
        surface(m_builder->drawingPart(), "preview",
                options["subtract"].toBool()  ? "#ee8b83"
                : options["replace"].toBool() ? "#8dbbff"
                                              : "#a7e8b8");
    }
    return result;
}

QVariantList Viewport::builderHandles() const {
    QVariantList result;
    if (!m_builder || !m_builder->asset() || m_builder->drawing())
        return result;
    auto append = [&](QVector3D point, const QString &id, const QString &key, bool shape, int axis,
                      int corner, QVariantList indices = {}) {
        bool visible;
        auto screen = projectPoint(point + m_builder->worldOffset(), &visible);
        if (!visible)
            return;
        result.append(QVariantMap{{"handle", true},
                                  {"x", screen.x()},
                                  {"y", screen.y()},
                                  {"point", QVariantList{point.x(), point.y(), point.z()}},
                                  {"axis", axis},
                                  {"corner", corner},
                                  {"id", id},
                                  {"key", id + ":" + key},
                                  {"shape", shape},
                                  {"indices", indices},
                                  {"selected", m_builderControlKey == id + ":" + key}});
    };
    QVector3D lo, hi;
    QString id;
    bool shape = false;
    if (m_builder->tool() == "box") {
        auto active = m_builder->state()["activeBox"].toString();
        for (auto &b : m_builder->selectionBoxes())
            if (b.id == active) {
                lo = b.position;
                hi = lo + b.size;
                id = b.id;
                break;
            }
    } else if ((m_builder->tool() == "shape" || m_builder->tool() == "select") &&
               m_builder->selected().size() == 1) {
        for (auto &p : m_builder->asset()->parts)
            if (p.visible && m_builder->selected().contains(p.id) && !p.blocks.empty()) {
                auto part = m_builderHandleDrag && m_builderHandlePart && m_builderHandleId == p.id
                                ? *m_builderHandlePart
                                : p;
                if (!part.shape.isEmpty()) {
                    auto mesh = wb::shapeSurface(part);
                    auto pose = wb::partMatrix(part);
                    for (int i = 0; i < int(mesh.vertices.size()); ++i)
                        append(pose.map(mesh.vertices[i]), part.id, "v" + QString::number(i), true, -1, i,
                               {i});
                    auto edges = wb::shapeEdges(mesh);
                    for (int i = 0; i < int(edges.size()); ++i) {
                        auto [a, b] = edges[i];
                        append(pose.map((mesh.vertices[a] + mesh.vertices[b]) * .5f), part.id,
                               "e" + QString::number(i), true, -2, i, {a, b});
                    }
                    for (int i = 0; i < int(mesh.faces.size()); ++i) {
                        QVector3D center;
                        QVariantList indices;
                        for (int v : mesh.faces[i]) {
                            center += mesh.vertices[v];
                            indices.append(v);
                        }
                        center /= float(mesh.faces[i].size());
                        append(pose.map(center), part.id, "f" + QString::number(i), true, 3, i, indices);
                    }
                    return result;
                }
                auto bounds = wb::partBounds(part);
                lo = bounds.first;
                hi = bounds.second;
                id = part.id;
                shape = true;
                break;
            }
    }
    if (id.isEmpty())
        return result;
    if (m_builderHandleDrag && id == m_builderHandleId) {
        lo = m_builderHandlePreviewLo;
        hi = m_builderHandlePreviewHi;
    }
    for (int axis = 0; axis < 3; ++axis)
        for (int side = 0; side < 2; ++side) {
            auto point = (lo + hi) * .5f;
            point[axis] = side ? hi[axis] : lo[axis];
            append(point, id, QString("f%1%2").arg(axis).arg(side), shape, axis, side ? (1 << axis) : 0);
        }
    for (int c = 0; c < 8; ++c)
        append({c & 1 ? hi.x() : lo.x(), c & 2 ? hi.y() : lo.y(), c & 4 ? hi.z() : lo.z()}, id,
               "v" + QString::number(c), shape, -1, c);
    return result;
}
bool Viewport::pressBuilderHandle(QPointF point) {
    auto handles = builderHandles();
    QVariantMap active;
    for (auto item : handles) {
        auto h = item.toMap();
        if (h["key"].toString() == m_builderControlKey)
            active = h;
    }
    if (!active.empty()) {
        auto p = active["point"].toList();
        QVector3D anchor(p[0].toFloat(), p[1].toFloat(), p[2].toFloat());
        auto world = anchor + m_builder->worldOffset();
        bool visible;
        auto start = projectPoint(world, &visible);
        double best = 8;
        int selected = -1;
        bool endpoint = false;
        for (int k = 0; k < 3; ++k) {
            QVector3D unit;
            unit[k] = 1;
            auto direction = projectPoint(world + unit, &visible) - start;
            auto length = std::hypot(direction.x(), direction.y());
            if (length < .1)
                continue;
            auto axis = direction * ((64 + k * 18) / length);
            double t = QPointF::dotProduct(point - start, axis) / QPointF::dotProduct(axis, axis);
            if (t < .18 || t > 1.15)
                continue;
            double endDistance = QLineF(point, start + axis).length();
            if (endDistance < 9 && (!endpoint || endDistance < best)) {
                endpoint = true;
                best = endDistance;
                selected = k;
            }
            double d = QLineF(point, start + axis * std::clamp(t, 0., 1.)).length();
            if (!endpoint && d < best) {
                best = d;
                selected = k;
            }
        }
        if (selected >= 0) {
            m_builderControl = active;
            m_builderHandleId = active["id"].toString();
            m_builderHandleShape = active["shape"].toBool();
            m_builderHandleAxis = active["axis"].toInt();
            m_builderHandleCorner = active["corner"].toInt();
            m_builderMoveAxis = selected;
            m_builderHandleStart = point;
            m_builderHandleAnchor = anchor;
            m_builderHandlePart.reset();
            if (m_builderHandleShape) {
                for (auto &part : m_builder->asset()->parts)
                    if (part.id == m_builderHandleId) {
                        auto b = wb::partBounds(part);
                        m_builderHandleLo = b.first;
                        m_builderHandleHi = b.second;
                        if (!part.shape.isEmpty()) {
                            m_builderHandlePart = part;
                            m_builderOriginalVertices = wb::shapeSurface(part).vertices;
                        }
                    }
                m_builder->beginGesture();
            } else {
                for (auto &b : m_builder->selectionBoxes())
                    if (b.id == m_builderHandleId) {
                        m_builderHandleLo = b.position;
                        m_builderHandleHi = b.position + b.size;
                    }
                m_builder->beginBoxGesture();
            }
            m_builderHandlePreviewLo = m_builderHandleLo;
            m_builderHandlePreviewHi = m_builderHandleHi;
            m_builderHandleDrag = true;
            emit cameraChanged();
            return true;
        }
    }
    QVariantMap closest;
    double distance = 9;
    // Prefer actual corners over coincident face/edge projections.
    for (auto item : handles) {
        auto h = item.toMap();
        double d = QLineF(point, {h["x"].toDouble(), h["y"].toDouble()}).length();
        if (d < distance) {
            closest = h;
            distance = d;
        }
    }
    if (!closest.empty()) {
        m_builderControlKey = closest["key"].toString();
        emit cameraChanged();
        return true;
    }
    m_builderControlKey.clear();
    return false;
}
void Viewport::moveBuilderHandle(QPointF point) {
    if (!m_builderHandleDrag)
        return;
    auto world = m_builderHandleAnchor + m_builder->worldOffset();
    QVector3D unit;
    unit[m_builderMoveAxis] = 1;
    bool visible;
    auto axis = projectPoint(world + unit, &visible) - projectPoint(world, &visible);
    double length2 = QPointF::dotProduct(axis, axis);
    if (length2 < .01)
        return;
    QVector3D move;
    move[m_builderMoveAxis] =
        float(std::round(QPointF::dotProduct(point - m_builderHandleStart, axis) / length2));
    if (m_builderHandlePart) {
        auto local = wb::partMatrix(*m_builderHandlePart).inverted().mapVector(move);
        m_builderHandlePart->shapeVertices = m_builderOriginalVertices;
        for (auto index : m_builderControl["indices"].toList())
            m_builderHandlePart->shapeVertices[size_t(index.toInt())] += local;
    } else {
        m_builderHandlePreviewLo = m_builderHandleLo;
        m_builderHandlePreviewHi = m_builderHandleHi;
        int k = m_builderMoveAxis;
        if (m_builderHandleAxis < 0 || m_builderHandleAxis == k) {
            if (m_builderHandleCorner & (1 << k))
                m_builderHandlePreviewHi[k] = std::clamp(
                    m_builderHandleHi[k] + move[k], m_builderHandleLo[k] + 1, m_builderHandleLo[k] + 512);
            else
                m_builderHandlePreviewLo[k] = std::clamp(
                    m_builderHandleLo[k] + move[k], m_builderHandleHi[k] - 512, m_builderHandleHi[k] - 1);
        } else {
            m_builderHandlePreviewLo[k] += move[k];
            m_builderHandlePreviewHi[k] += move[k];
        }
    }
    emit cameraChanged();
    update();
}
void Viewport::finishBuilderHandle(bool cancel) {
    if (!m_builderHandleDrag)
        return;
    m_builderHandleDrag = false;
    if (m_builderHandlePart) {
        bool unchanged = m_builderHandlePart->shapeVertices.empty() ||
                         m_builderHandlePart->shapeVertices == m_builderOriginalVertices;
        QVariantList vertices;
        for (auto v : m_builderHandlePart->shapeVertices)
            vertices.append(QVariant(QVariantList{v.x(), v.y(), v.z()}));
        bool ok = cancel || unchanged ||
                  m_builder->command("shapeVertices", {{"id", m_builderHandleId}, {"vertices", vertices}});
        m_builder->endGesture(cancel || unchanged || !ok);
    } else {
        cancel = cancel || (m_builderHandlePreviewLo == m_builderHandleLo &&
                            m_builderHandlePreviewHi == m_builderHandleHi);
        auto size = m_builderHandlePreviewHi - m_builderHandlePreviewLo;
        auto lo = m_builderHandlePreviewLo;
        if (m_builderHandleShape) {
            bool ok = cancel || m_builder->resizePart(m_builderHandleId, lo, size);
            m_builder->endGesture(cancel || !ok);
        } else {
            bool ok = cancel || m_builder->selectionBox(
                                    "update", {{"id", m_builderHandleId},
                                               {"position", QVariantList{lo.x(), lo.y(), lo.z()}},
                                               {"size", QVariantList{size.x(), size.y(), size.z()}}});
            m_builder->endBoxGesture(cancel || !ok);
        }
    }
    m_builderHandlePart.reset();
    emit cameraChanged();
    update();
}
QString Viewport::pickBuilderBox(QPointF point) const {
    QString found;
    double best = 10;
    for (auto &box : m_builder->selectionBoxes()) {
        std::array<QPointF, 8> points;
        std::array<bool, 8> visible;
        for (int i = 0; i < 8; ++i) {
            auto p = box.position +
                     QVector3D(i & 1 ? box.size.x() : 0, i & 2 ? box.size.y() : 0, i & 4 ? box.size.z() : 0);
            points[i] = projectPoint(p + m_builder->worldOffset(), &visible[i]);
        }
        for (int i = 0; i < 8; ++i)
            for (int k = 0; k < 3; ++k)
                if (!(i & (1 << k)) && visible[i] && visible[i | (1 << k)]) {
                    auto a = points[i], v = points[i | (1 << k)] - a;
                    auto len = QPointF::dotProduct(v, v);
                    auto t = len > 0 ? std::clamp(QPointF::dotProduct(point - a, v) / len, 0., 1.) : 0.;
                    auto d = QLineF(point, a + v * t).length();
                    if (d < best) {
                        best = d;
                        found = box.id;
                    }
                }
    }
    return found;
}
void Viewport::updateBuilderHeight(QPointF point) {
    if (!m_builder || !m_builder->drawing() || !m_builderHeightStage)
        return;
    auto origin = m_builder->drawCurrent() + m_builder->worldOffset();
    bool visible;
    auto axis = projectPoint(origin + QVector3D(0, 1, 0), &visible) - projectPoint(origin, &visible);
    auto length = QPointF::dotProduct(axis, axis);
    double amount = length > 1 ? QPointF::dotProduct(point - m_builderHeightAnchor, axis) / length
                               : (m_builderHeightAnchor.y() - point.y()) / 8.;
    m_builder->setDrawHeight(1 + qRound(amount));
}
