#include "Viewport.h"
#include <QMouseEvent>
#include <cmath>

void Viewport::finishBuilderBox(bool cancel) {
    if (!m_builderBox)
        return;
    m_builderBox = false;
    if (cancel || !m_builder || !m_builder->asset()) {
        emit cameraChanged();
        return;
    }
    auto a = m_builder->asset();
    auto rect = QRectF(m_builderBoxStart, m_builderBoxEnd).normalized();
    std::vector<QVector3D> points;
    auto offset = m_builder->worldOffset();
    bool through = m_builder->options()["through"].toBool();
    for (auto &b : a->blocks) {
        auto local = QVector3D(b.x, b.y, b.z) + a->modelOrigin;
        if (local.y() >= m_builder->options()["clipHeight"].toInt())
            continue;
        auto center = local + offset + QVector3D(.5, .5, .5);
        bool visible;
        auto p = projectPoint(center, &visible);
        if (!visible || !rect.contains(p))
            continue;
        if (!through) {
            auto hit =
                m_editor->pickWorld().raycast(m_camera, center - m_camera, (center - m_camera).length() + 1);
            if (!hit.valid || QVector3D(hit.x, hit.y, hit.z) != local + offset)
                continue;
        }
        points.push_back(local);
        if (points.size() > 65536)
            break;
    }
    m_builder->selectCells(points);
    emit cameraChanged();
}

void Viewport::setBuilder(StructureEditor *builder) {
    if (m_builder == builder)
        return;
    if (m_builder)
        disconnect(m_builder, nullptr, this, nullptr);
    m_builder = builder;
    m_builderCacheRevision = ~uint64_t(0);
    m_builderBounds.clear();
    m_builderMasks.clear();
    m_builderSolidSource.clear();
    m_builderSolid.clear();
    if (builder)
        connect(builder, &StructureEditor::previewChanged, this, [this] {
            emit cameraChanged();
            update();
        });
    emit editorChanged();
    emit cameraChanged();
}
QVector3D Viewport::builderPoint(QPointF p, bool add, bool plane) const {
    auto inv = viewProjection().inverted();
    auto far = inv * QVector4D(float(p.x() / width() * 2 - 1), float(1 - p.y() / height() * 2), 1, 1);
    auto direction = (far.toVector3DAffine() - m_camera).normalized();
    float y =
        m_builder && m_builder->drawing() ? m_builder->drawStart().y() + m_builder->worldOffset().y() : -63;
    if (!plane && m_editor) {
        auto hit = m_editor->pickWorld().raycast(m_camera, direction, 10000);
        if (hit.valid && hit.y >= -63) {
            auto q = QVector3D(hit.x, hit.y, hit.z);
            if (add)
                q += hit.normal;
            return q;
        }
    }
    if (std::abs(direction.y()) > .0001f) {
        auto t = (y - m_camera.y()) / direction.y();
        if (t > 0 && t < 10000)
            return m_camera + direction * t;
    }
    return m_builder ? m_builder->drawCurrent() + m_builder->worldOffset() : QVector3D(0, -63, 0);
}
bool Viewport::builderPress(QMouseEvent *e) {
    if (e->button() != Qt::LeftButton || e->modifiers().testFlag(Qt::AltModifier))
        return false;
    if (m_builder->tool() == "box") {
        m_builderBox = true;
        m_builderBoxStart = m_builderBoxEnd = e->position();
        emit cameraChanged();
        return true;
    }
    if (pressGizmo(e->position()))
        return true;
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
        m_builder->command(
            "inside", {{"position", QVariantList{point.x() - m_builder->worldOffset().x(), point.y() + 63,
                                                 point.z() - m_builder->worldOffset().z()}}});
    else if (tool == "shape" || tool == "block" || tool == "erase")
        m_builder->drawBegin(point);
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
    if (m_builderBox) {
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
        result.append(QVariantMap{{"points", points}, {"color", color}, {"fill", fill}, {"id", id}});
    };
    for (auto &p : a->parts)
        if (p.visible && m_builder->selected().contains(p.id)) {
            auto bounds = m_builderBounds.value(p.id);
            box(bounds.first, bounds.second, {}, "#7bd9ec", false, p.id);
        }
    if (!m_builder->selectedCells().empty()) {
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
        QVector3D lo, hi;
        auto start = m_builder->drawStart(), end = m_builder->drawCurrent();
        for (int k = 0; k < 3; ++k) {
            lo[k] = std::min(start[k], end[k]);
            hi[k] = std::max(start[k], end[k]) + 1;
        }
        if (m_builder->tool() == "shape")
            hi.setY(lo.y() + m_builder->drawHeight());
        box(lo, hi, {}, m_builder->tool() == "erase" ? "#f18585" : "#a7e8b8", true, "preview");
    }
    return result;
}
