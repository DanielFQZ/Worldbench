#include "Viewport.h"
#include <QCursor>
#include <QMouseEvent>
#include <QPolygonF>
#include <QtConcurrent>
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
                    wb::StructurePart evaluated;
                    QString error;
                    if (!wb::evaluateModifiers(part, evaluated, error))
                        continue;
                    for (const auto &block : evaluated.blocks) {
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
    m_builderRightPending = false;
    m_builderRightTimer.stop();
    m_builder = builder;
    ++m_builderSelectionRequest;
    m_builderSelectionMesh.reset();
    m_builderSelectionPending = false;
    m_builderSelectionRevision = ~uint64_t(0);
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
            if (m_builderRightPending &&
                (m_builder->tool() != "block" || m_builder->assetId() != m_builderRightAsset)) {
                m_builderRightPending = false;
                m_builderRightTimer.stop();
            }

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
            requestBuildingPreview();
            emit cameraChanged();
            update();
        });
    requestBuildingPreview();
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
    if (e->modifiers().testFlag(Qt::AltModifier) || e->button() == Qt::MiddleButton ||
        m_buttons.testFlag(Qt::RightButton) || m_buttons.testFlag(Qt::MiddleButton))
        return false;
    if (m_builder->tool() == "block" && e->button() == Qt::RightButton) {
        m_builderRightPending = true;
        m_builderRightStart = e->position();
        m_builderRightGlobal = e->globalPosition();
        m_builderRightAsset = m_builder->assetId();
        m_builderRightTimer.start();
        return true;
    }
    if (e->button() != Qt::LeftButton)
        return false;
    if (m_builder->tool() == "block" || m_builder->drawing())
        return builderClick(e->position(), e->button(), e->modifiers());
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
    if (!std::isfinite(point.x())) {
        if (tool == "shape") {
            m_builderControlKey.clear();
            m_builder->selectParts({}, false);
        }
        return true;
    }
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
    else if (tool == "shape")
        return builderClick(e->position(), e->button(), e->modifiers());
    return true;
}
bool Viewport::builderClick(QPointF point, Qt::MouseButton button, Qt::KeyboardModifiers modifiers) {
    if (!m_builder || !m_builder->asset())
        return true;
    const bool block = m_builder->tool() == "block";
    if (block && m_builder->options()["blockShape"].toString() == "block") {
        updateBuilderHover(point);
        if (button == Qt::LeftButton && m_builderEraseValid)
            m_builder->editBlock(m_builderEraseCell + m_builder->worldOffset(), true);
        else if (button == Qt::RightButton) {
            if (m_builder->options()["replace"].toBool() && m_builderEraseValid) {
                auto p = m_builderEraseCell;
                m_builder->command("blockShape", {{"shape", "block"},
                                                  {"size", QVariantList{1, 1, 1}},
                                                  {"position", QVariantList{p.x(), p.y(), p.z()}},
                                                  {"subtract", false},
                                                  {"replace", true}});
            } else if (!m_builder->options()["replace"].toBool() && m_builderHoverValid)
                m_builder->editBlock(m_builderHoverCell + m_builder->worldOffset(), false);
        }
        updateBuilderHover(point);
        return true;
    }
    m_builder->constrainDraw(modifiers.testFlag(Qt::ShiftModifier));
    if (m_builder->drawing()) {
        // Switching intent refreshes the tint without unexpectedly committing geometry.
        if (block && button != m_builderDrawButton) {
            m_builderDrawButton = button;
            m_builder->setDrawOperation(button == Qt::LeftButton);
            return true;
        }
        if (!m_builderHeightStage) {
            auto p = builderPoint(point, true, true);
            if (std::isfinite(p.x()))
                m_builder->drawMove(p);
            m_builderHeightStage = true;
            m_builderHeightAnchor = point;
            m_builder->setDrawHeight(1);
        } else {
            updateBuilderHeight(point);
            m_builderHeightStage = false;
            m_builder->drawEnd();
            m_builderDrawButton = Qt::NoButton;
        }
        return true;
    }
    bool add = !block || (button == Qt::RightButton && !m_builder->options()["replace"].toBool());
    auto p = builderPoint(point, add);
    if (!std::isfinite(p.x())) {
        m_builderControlKey.clear();
        m_builder->selectParts({}, false);
        return true;
    }
    m_builderControlKey.clear();
    m_builderDrawButton = button;
    m_builderHeightStage = false;
    m_builder->drawBegin(p, block && button == Qt::LeftButton);
    return true;
}
void Viewport::beginBuilderNavigation() {
    m_builderRightTimer.stop();
    if (!m_builderRightPending)
        return;
    m_builderRightPending = false;
    if (!m_builder || m_builder->tool() != "block" || m_builder->assetId() != m_builderRightAsset)
        return;
    m_buttons = Qt::RightButton;
    m_altNav = false;
    m_anchorGlobal = m_builderRightGlobal;
    setCursor(QCursor(Qt::BlankCursor));
    beginRawInput();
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

    for (auto handle : builderHandles())
        result.append(handle);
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
        auto pivot = m_builder->editingPivot();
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
    return result;
}

QVariantList Viewport::builderHandles() const {
    QVariantList result;
    if (!m_builder || !m_builder->asset() || m_builder->drawing())
        return result;
    auto append = [&](QVector3D point, const QString &id, const QString &key, bool shape, int axis,
                      int corner, QVariantList indices = {}, QString action = {}, int axes = 7) {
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
                                  {"action", action},
                                  {"axes", axes},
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
                    auto pose = wb::partMatrix(part);
                    for (const auto &c : wb::shapeControls(part)) {
                        QVariantList indices;
                        for (int i : c.indices)
                            indices.append(i);
                        int worldAxes = 0;
                        for (int axis = 0; axis < 3; ++axis)
                            if (c.axes & (1 << axis)) {
                                QVector3D unit;
                                unit[axis] = 1;
                                auto direction = pose.mapVector(unit);
                                for (int k = 0; k < 3; ++k)
                                    if (std::abs(direction[k]) > .001f)
                                        worldAxes |= 1 << k;
                            }
                        append(pose.map(c.point), part.id, c.key, true, c.axis, 0, indices, c.action,
                               worldAxes);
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
            if (!(active.value("axes", 7).toInt() & (1 << k)))
                continue;
            QVector3D unit;
            unit[k] = 1;
            auto direction = projectPoint(world + unit, &visible) - start;
            auto length = std::hypot(direction.x(), direction.y());
            if (length < .1)
                continue;
            auto axis = direction * (90.0 / length);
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
        // Use the same projected plane pads as the common scene gizmo.
        for (const auto &entry : builderControlGizmo()["planes"].toList()) {
            const auto plane = entry.toMap();
            QPolygonF polygon;
            for (const auto &entryPoint : plane["points"].toList()) {
                const auto q = entryPoint.toMap();
                polygon << QPointF(q["x"].toDouble(), q["y"].toDouble());
            }
            if (polygon.containsPoint(point, Qt::OddEvenFill)) {
                selected = plane["axis"].toInt();
                break;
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
                            m_builderOriginalPart = part;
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
    const auto start = projectPoint(world);
    const auto delta = point - m_builderHandleStart;
    QVector3D move;
    if (m_builderMoveAxis >= 4) {
        const int pairs[3][2] = {{0, 1}, {0, 2}, {1, 2}};
        const int u = pairs[m_builderMoveAxis - 4][0], v = pairs[m_builderMoveAxis - 4][1];
        QVector3D unitU, unitV;
        unitU[u] = 1;
        unitV[v] = 1;
        auto du = projectPoint(world + unitU) - start, dv = projectPoint(world + unitV) - start;
        double det = du.x() * dv.y() - du.y() * dv.x();
        if (std::abs(det) < .001)
            return;
        move[u] = float(std::round((delta.x() * dv.y() - delta.y() * dv.x()) / det));
        move[v] = float(std::round((du.x() * delta.y() - du.y() * delta.x()) / det));
    } else {
        QVector3D unit;
        unit[m_builderMoveAxis] = 1;
        auto axis = projectPoint(world + unit) - start;
        double length2 = QPointF::dotProduct(axis, axis);
        if (length2 < .01)
            return;
        move[m_builderMoveAxis] = float(std::round(QPointF::dotProduct(delta, axis) / length2));
    }
    if (m_builderHandlePart) {
        auto local = wb::partMatrix(m_builderOriginalPart).inverted().mapVector(move);
        wb::ShapeControl control;
        control.action = m_builderControl["action"].toString();
        control.axis = m_builderControl["axis"].toInt();
        for (auto i : m_builderControl["indices"].toList())
            control.indices.push_back(i.toInt());
        m_builderHandlePart = wb::moveShapeControl(m_builderOriginalPart, control, local);
    } else {
        m_builderHandlePreviewLo = m_builderHandleLo;
        m_builderHandlePreviewHi = m_builderHandleHi;
        for (int k = 0; k < 3; ++k) {
            if (move[k] == 0)
                continue;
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
    }
    requestBuildingPreview();
    emit cameraChanged();
    update();
}
void Viewport::finishBuilderHandle(bool cancel) {
    if (!m_builderHandleDrag)
        return;
    m_builderHandleDrag = false;
    if (m_builderHandlePart) {
        bool unchanged = *m_builderHandlePart == m_builderOriginalPart;
        QVariantList vertices;
        for (auto v : m_builderHandlePart->shapeVertices)
            vertices.append(QVariant(QVariantList{v.x(), v.y(), v.z()}));
        bool ok =
            cancel || unchanged ||
            m_builder->command("shapeRecipe", {{"id", m_builderHandleId},
                                               {"vertices", vertices},
                                               {"position", QVariantList{m_builderHandlePart->position.x(),
                                                                         m_builderHandlePart->position.y(),
                                                                         m_builderHandlePart->position.z()}},
                                               {"size", QVariantList{m_builderHandlePart->shapeSize.x(),
                                                                     m_builderHandlePart->shapeSize.y(),
                                                                     m_builderHandlePart->shapeSize.z()}}});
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
    requestBuildingPreview();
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
    const int steps = qRound(std::clamp(amount, -383., 383.));
    m_builder->setDrawHeight(steps < 0 ? steps - 1 : steps + 1);
}

std::vector<wb::Vertex> Viewport::builderGroundVertices() const {
    std::vector<wb::Vertex> out;
    if (!m_builder || !m_builder->asset())
        return out;
    auto bounds = builderGround();
    auto lo = bounds.first + m_builder->worldOffset(), hi = bounds.second + m_builder->worldOffset();
    auto add = [&](QVector3D p) {
        out.push_back({p.x(), p.y() + .002f, p.z(), 0, 1, 0, .47f, .58f, .65f, .36f, -1, -1});
    };
    int step = std::max(1, int(std::ceil(std::max(hi.x() - lo.x(), hi.z() - lo.z()) / 24)));
    for (float x = std::ceil(lo.x() / step) * step; x < hi.x(); x += step) {
        add({x, lo.y(), lo.z()});
        add({x, lo.y(), hi.z()});
    }
    for (float z = std::ceil(lo.z() / step) * step; z < hi.z(); z += step) {
        add({lo.x(), lo.y(), z});
        add({hi.x(), lo.y(), z});
    }
    add(lo);
    add({hi.x(), lo.y(), lo.z()});
    add({hi.x(), lo.y(), lo.z()});
    add(hi);
    add(hi);
    add({lo.x(), lo.y(), hi.z()});
    add({lo.x(), lo.y(), hi.z()});
    add(lo);
    return out;
}
void Viewport::initializeBuildingPreview() {
    m_builderRightTimer.setSingleShot(true);
    m_builderRightTimer.setInterval(250);
    connect(&m_builderRightTimer, &QTimer::timeout, this, &Viewport::beginBuilderNavigation);
    m_buildingTimer.setSingleShot(true);
    connect(&m_builderSelectionWatcher, &QFutureWatcher<BuildingPreviewResult>::finished, this, [this] {
        auto result = m_builderSelectionWatcher.result();
        if (result.request == m_builderSelectionRequest) {
            m_builderSelectionMesh = result.mesh;
            m_builderSelectionMatrix = result.matrix;
        }
        if (m_builderSelectionPending)
            launchBuilderSelection();
        emit cameraChanged();
        update();
    });
    m_buildingTimer.setInterval(35);
    connect(&m_buildingTimer, &QTimer::timeout, this, &Viewport::launchBuildingPreview);
    connect(&m_buildingWatcher, &QFutureWatcher<BuildingPreviewResult>::finished, this, [this] {
        auto r = m_buildingWatcher.result();
        if (r.session == m_buildingSession && m_buildingRecipe) {
            m_buildingMesh = r.mesh;
            m_buildingMatrix = r.matrix;
        }
        if (m_buildingPending)
            m_buildingTimer.start();
        emit cameraChanged();
        update();
    });
}
void Viewport::requestBuildingPreview() {
    requestBuilderSelection();
    std::optional<wb::StructurePart> recipe;
    if (m_builder && m_builder->asset()) {
        if (m_builderHandleDrag && m_builderHandlePart)
            recipe = m_builderHandlePart;
        else if (m_builder->drawing())
            recipe = m_builder->drawingPart();
    }
    if (!recipe) {
        if (m_buildingRecipe || m_buildingMesh) {
            ++m_buildingRequest;
            ++m_buildingSession;
            m_buildingRecipe.reset();
            m_buildingMesh.reset();
            m_buildingPending = false;
            m_buildingTimer.stop();
        }
        return;
    }
    auto revision = m_builder->revision();
    if (m_buildingRecipe && *recipe == *m_buildingRecipe && m_buildingRevision == revision)
        return;
    if (!m_buildingRecipe || recipe->id != m_buildingRecipe->id || recipe->shape != m_buildingRecipe->shape)
        ++m_buildingSession;
    m_buildingRecipe = recipe;
    m_buildingRevision = revision;
    ++m_buildingRequest;
    m_buildingPending = true;
    if (!m_buildingWatcher.isRunning() && !m_buildingTimer.isActive())
        m_buildingTimer.start();
}
void Viewport::launchBuildingPreview() {
    if (!m_buildingPending || !m_buildingRecipe || !m_builder || !m_editor || m_buildingWatcher.isRunning())
        return;
    m_buildingPending = false;
    auto part = *m_buildingRecipe;
    auto asset = *m_builder->asset();
    auto world = m_editor->world();
    auto options = m_builder->options();
    auto offset = m_builder->worldOffset();
    auto request = m_buildingRequest;
    auto session = m_buildingSession;
    const bool edit = m_builderHandleDrag;
    const bool blockEdit = m_builder->tool() == "block";
    options["replace"] = m_builder->drawingReplace();
    if (!edit) {
        part.blocks.clear();
        part.blocks.push_back({0, 0, 0, options["state"].toString()});
        part.id = "live-shape";
        // drawingPart carries the operation chosen by the mouse button.
    }
    m_buildingWatcher.setFuture(QtConcurrent::run([part = std::move(part), asset = std::move(asset),
                                                   world = std::move(world), options, offset, request,
                                                   session, edit, blockEdit]() mutable {
        BuildingPreviewResult r;
        r.request = request;
        r.session = session;
        try {
            auto before = asset;
            if (!wb::regenerateShape(part, r.error))
                return r;
            if (edit) {
                for (auto &p : asset.parts)
                    if (p.id == part.id)
                        p = part;
            } else {
                if (options["replace"].toBool()) {
                    std::set<std::tuple<int, int, int>> occupied;
                    for (const auto &b : asset.blocks)
                        occupied.insert({b.x + qRound(asset.modelOrigin.x()),
                                         b.y + qRound(asset.modelOrigin.y()),
                                         b.z + qRound(asset.modelOrigin.z())});
                    wb::SharedValues<wb::StructureBlock> clipped;
                    for (auto b : part.blocks)
                        if (occupied.contains({b.x + qRound(part.position.x()),
                                               b.y + qRound(part.position.y()),
                                               b.z + qRound(part.position.z())}))
                            clipped.push_back(b);
                    part.blocks = clipped;
                }
                asset.parts.push_back(part);
            }
            if (!wb::composeParts(asset, r.error))
                return r;
            wb::PreviewTints tints;
            if (blockEdit) {
                using Key = std::tuple<int, int, int>;
                auto key = [](const auto &b, QVector3D origin) {
                    return Key{b.x + qRound(origin.x()), b.y + qRound(origin.y()), b.z + qRound(origin.z())};
                };
                std::map<Key, wb::StructureBlock> oldCells, newCells;
                for (const auto &b : before.blocks)
                    oldCells[key(b, before.modelOrigin)] = b;
                for (const auto &b : asset.blocks)
                    newCells[key(b, asset.modelOrigin)] = b;
                auto local = [&](Key k) {
                    auto [x, y, z] = k;
                    return Key{x - qRound(asset.modelOrigin.x()), y - qRound(asset.modelOrigin.y()),
                               z - qRound(asset.modelOrigin.z())};
                };
                for (const auto &[k, b] : newCells) {
                    auto old = oldCells.find(k);
                    if (old == oldCells.end() || old->second.state != b.state || old->second.nbt != b.nbt)
                        tints[local(k)] =
                            options["replace"].toBool() ? QVector3D(1, .75f, .08f) : QVector3D(.12f, .45f, 1);
                }
                // Removed cells remain as red preview geometry until confirmation.
                for (const auto &[k, b] : oldCells)
                    if (!newCells.contains(k)) {
                        auto [x, y, z] = local(k);
                        auto removed = b;
                        removed.x = x;
                        removed.y = y;
                        removed.z = z;
                        asset.blocks.push_back(removed);
                        tints[{x, y, z}] = {1, .12f, .12f};
                    }
            }
            r.mesh = wb::buildAssetGhost(std::move(world), asset, tints);
            r.matrix.translate(asset.modelOrigin + offset);
        } catch (const std::exception &e) {
            r.error = QString::fromUtf8(e.what());
        }
        return r;
    }));
}

QVariantMap Viewport::builderControlGizmo() const {
    if (m_builderControlKey.isEmpty())
        return {};
    QVariantMap result;
    QVariantList axes;
    for (auto item : builderHandles()) {
        auto h = item.toMap();
        if (!h["selected"].toBool())
            continue;
        auto p = h["point"].toList();
        auto world = QVector3D(p[0].toFloat(), p[1].toFloat(), p[2].toFloat()) + m_builder->worldOffset();
        auto start = projectPoint(world);
        for (int k = 0; k < 3; ++k) {
            if (!(h.value("axes", 7).toInt() & (1 << k)))
                continue;
            QVector3D unit;
            unit[k] = 1;
            auto direction = projectPoint(world + unit) - start;
            auto length = std::hypot(direction.x(), direction.y());
            if (length < .1)
                continue;
            auto end = start + direction * (90.0 / length);
            axes.append(QVariantMap{{"axis", k},
                                    {"color", QStringList{"#ef6666", "#76d789", "#70a9ff"}[k]},
                                    {"points", QVariantList{QVariantMap{{"x", start.x()}, {"y", start.y()}},
                                                            QVariantMap{{"x", end.x()}, {"y", end.y()}}}},
                                    {"selected", m_builderHandleDrag && m_builderMoveAxis == k}});
        }
        QVariantList planes;
        const int pairs[3][2] = {{0, 1}, {0, 2}, {1, 2}};
        for (int n = 0; n < 3; ++n) {
            int u = pairs[n][0], v = pairs[n][1], mask = h.value("axes", 7).toInt();
            if (!(mask & (1 << u)) || !(mask & (1 << v)))
                continue;
            QVector3D a, b;
            a[u] = 1;
            b[v] = 1;
            auto du = projectPoint(world + a) - start, dv = projectPoint(world + b) - start;
            double lu = std::hypot(du.x(), du.y()), lv = std::hypot(dv.x(), dv.y());
            if (lu < .1 || lv < .1)
                continue;
            du *= 90 / lu;
            dv *= 90 / lv;
            if (std::abs(du.x() * dv.y() - du.y() * dv.x()) < 300)
                continue;
            QVariantList points;
            for (auto q : {QPointF(.22, .22), QPointF(.43, .22), QPointF(.43, .43), QPointF(.22, .43)}) {
                auto p = start + du * q.x() + dv * q.y();
                points.append(QVariantMap{{"x", p.x()}, {"y", p.y()}});
            }
            planes.append(QVariantMap{
                {"axis", n + 4}, {"points", points}, {"label", QStringList{"XY", "XZ", "YZ"}[n]}});
        }
        result = {{"active", true},
                  {"mode", 0},
                  {"axes", axes},
                  {"planes", planes},
                  {"dragging", m_builderHandleDrag},
                  {"axis", m_builderMoveAxis},
                  {"cx", start.x()},
                  {"cy", start.y()}};
        break;
    }
    return result;
}

void Viewport::requestBuilderSelection() {
    const auto revision = m_builder ? m_builder->revision() : ~uint64_t(0);
    if (revision == m_builderSelectionRevision)
        return;
    m_builderSelectionRevision = revision;
    ++m_builderSelectionRequest;
    m_builderSelectionMesh.reset(); // Never display another selection while a worker finishes.
    m_builderSelectionPending = m_builder && m_builder->asset() && !m_builder->selected().empty();
    if (m_builderSelectionPending && !m_builderSelectionWatcher.isRunning())
        launchBuilderSelection();
}
void Viewport::launchBuilderSelection() {
    if (!m_builderSelectionPending || !m_builder || !m_builder->asset() || !m_editor)
        return;
    m_builderSelectionPending = false;
    auto asset = *m_builder->asset();
    auto selected = m_builder->selected();
    auto world = m_editor->world();
    auto offset = m_builder->worldOffset();
    const int clip = m_builder->options()["clipHeight"].toInt();
    const auto request = m_builderSelectionRequest;
    m_builderSelectionWatcher.setFuture(QtConcurrent::run(
        [asset = std::move(asset), selected, world = std::move(world), offset, clip, request]() mutable {
            BuildingPreviewResult result;
            result.request = request;
            try {
                if (!wb::composeParts(asset, result.error, &selected))
                    return result;
                wb::SharedValues<wb::StructureBlock> blocks;
                for (const auto &block : asset.blocks)
                    if (block.y + asset.modelOrigin.y() < clip)
                        blocks.push_back(block);
                asset.blocks = std::move(blocks);
                if (!asset.blocks.empty()) {
                    // Match the inspector's world-space vertex arithmetic exactly.
                    // Multiplying a separate translated MVP causes coplanar depth noise.
                    auto mesh =
                        std::make_shared<wb::ChunkMesh>(*wb::buildAssetGhost(std::move(world), asset));
                    auto translation = asset.modelOrigin + offset;
                    for (auto *vertices : {&mesh->opaque, &mesh->transparent, &mesh->water})
                        for (auto &vertex : *vertices) {
                            vertex.x += translation.x();
                            vertex.y += translation.y();
                            vertex.z += translation.z();
                        }
                    mesh->lower += translation;
                    mesh->upper += translation;
                    mesh->center += translation;
                    result.mesh = std::move(mesh);
                }
            } catch (const std::exception &e) {
                result.error = QString::fromUtf8(e.what());
            }
            return result;
        }));
}
