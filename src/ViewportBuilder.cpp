#include "Viewport.h"
#include <QMouseEvent>
#include <cmath>

void Viewport::finishBuilderBox(bool cancel) {
    if (!m_builderBox)
        return;
    m_builderBox = false;
    if (cancel || !m_builder || !m_builder->asset() || m_builderBoxRevision != m_builder->revision()) {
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
    m_builderHoverValid = m_builderEraseValid = false;
    if (!m_builder || !m_builder->asset() || m_builder->tool() != "block" || !m_editor)
        return;
    auto inv = viewProjection().inverted();
    auto far = inv * QVector4D(float(p.x() / width() * 2 - 1), float(1 - p.y() / height() * 2), 1, 1);
    auto ray = (far.toVector3DAffine() - m_camera).normalized();
    auto hit = m_editor->pickWorld().raycast(m_camera, ray, 10000);
    auto offset = m_builder->worldOffset();
    if (hit.valid) {
        auto local = QVector3D(hit.x, hit.y, hit.z) - offset;
        m_builderEraseCell = local;
        // The inspector already indexes the composed asset separately from its ground plane.
        // Use that index so moving the cursor does not scan an entire large building.
        const auto &world = m_editor->pickWorld();
        m_builderEraseValid =
            world.generated && world.generated->cells.contains(world.key(hit.x, hit.y, hit.z));
        m_builderHoverCell = local + hit.normal;
        m_builderHoverValid = true;
    } else if (std::abs(ray.y()) > .0001f) {
        auto t = (-63 - m_camera.y()) / ray.y();
        if (t > 0 && t < 10000) {
            auto v = m_camera + ray * t - offset;
            m_builderHoverCell = {float(std::floor(v.x())), 0, float(std::floor(v.z()))};
            m_builderHoverValid = true;
        }
    }
    if (m_builderHoverValid &&
        (m_builderHoverCell.y() < 0 || m_builderHoverCell.y() > 383 ||
         std::abs(m_builderHoverCell.x()) > 4096 || std::abs(m_builderHoverCell.z()) > 4096))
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
    m_builderCacheRevision = ~uint64_t(0);
    m_builderBounds.clear();
    m_builderMasks.clear();
    m_builderSolidSource.clear();
    m_builderSolid.clear();
    if (builder)
        connect(builder, &StructureEditor::previewChanged, this, [this] {
            if (m_builderPointerInside)
                updateBuilderHover(m_pointer);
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
    if (pressGizmo(e->position()))
        return true;
    if (m_builder->tool() == "box" || m_builder->tool() == "select") {
        m_builderBoxRevision = m_builder->revision();
        m_builderBox = true;
        m_builderVolumeBox = m_builder->tool() == "box";
        m_builderBoxAppend = e->modifiers().testFlag(Qt::ShiftModifier);
        m_builderBoxStart = m_builderBoxEnd = e->position();
        auto point = builderPoint(e->position(), false) - m_builder->worldOffset();
        m_builderBoxFrom = m_builderBoxTo = QVector3D(
            std::floor(point.x()), std::max(0.f, float(std::floor(point.y()))), std::floor(point.z()));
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
    else if (tool == "shape")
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
        result.append(QVariantMap{{"points", points}, {"color", color}, {"fill", fill}, {"id", id}});
    };
    for (const auto &selection : m_builder->selectionBoxes())
        box(selection.position, selection.position + selection.size, {}, "#7bd9ec", false, selection.id);
    if (m_builderBox && m_builderVolumeBox) {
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
        if (m_builderEraseValid)
            box(m_builderEraseCell, m_builderEraseCell + QVector3D(1, 1, 1), {}, "#ffd76c", false,
                "erase-hover");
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
        QVector3D lo, hi;
        auto start = m_builder->drawStart(), end = m_builder->drawCurrent();
        for (int k = 0; k < 3; ++k) {
            lo[k] = std::min(start[k], end[k]);
            hi[k] = std::max(start[k], end[k]) + 1;
        }
        if (m_builder->tool() == "shape")
            hi.setY(lo.y() + m_builder->drawHeight());
        box(lo, hi, {}, "#a7e8b8", true, "preview");
    }
    return result;
}
