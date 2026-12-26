#include "Viewport.h"
#include "SculptBrush.h"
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
    m_dropShape.reset();
    m_builderRightPending = false;
    m_builderRightTimer.stop();
    m_builder = builder;
    ++m_builderSelectionRequest;
    m_auxiliaryTool.clear();
    clearBuildingHold();
    m_sculptCache.reset();
    m_builderSelectionMesh.reset();
    m_builderSelectionPending = false;
    m_builderSelectionRevision = ~uint64_t(0);
    m_builderControlKeys.clear();
    m_builderLastOffset = builder ? builder->worldOffset() : QVector3D();
    m_builderOffsetAssetId = builder ? builder->assetId() : QString();
    m_builderCacheRevision = ~uint64_t(0);
    m_builderMasks.clear();
    m_builderSolidSource.clear();
    m_builderSolid.clear();
    if (builder) {
        connect(builder, &StructureEditor::previewCommitted, this, &Viewport::holdBuildingPreview);
        connect(builder, &StructureEditor::previewPaste, this, [this](QVector3D offset) {
            if (!m_builderSelectionMesh || m_buildingRecipe) return;
            m_additivePreview = true;
            m_buildingMesh = m_builderSelectionMesh;
            m_buildingOffset = m_builder->worldOffset();
            m_buildingMatrix = m_builderSelectionMatrix;
            m_buildingMatrix.translate(offset);
            update();
        });
        connect(builder, &StructureEditor::cancelPastePreview, this, [this] {
            if (!m_buildingRecipe && m_additivePreview) {
                m_buildingMesh.reset();
                m_additivePreview = false;
                update();
            }
        });
    }
    if (builder)
        connect(builder, &StructureEditor::previewChanged, this, [this] {
            if (!m_builderControlKeys.empty() && !m_builderHandleDrag && m_builder->tool() != "box" &&
                (m_builder->selected().size() != 1 ||
                 !m_builderControlKeys.back().startsWith(m_builder->selected().front() + ":") ||
                 (m_builder->tool() != "shape" && m_builder->tool() != "select")))
                m_builderControlKeys.clear();
            if (m_auxiliaryTool != m_builder->tool() || m_builderOffsetAssetId != m_builder->assetId())
                m_auxiliaryTool.clear();
            if (m_builderOffsetAssetId != m_builder->assetId()) {
                clearBuildingHold();
                m_sculptCache.reset();
            }
            if (!m_builder->gestureActive() || m_builder->tool() != "sculpt") {
                m_strokeMode.clear();
                m_sculptPath.clear();
            }
            if (m_builder->tool() != "shape" || m_dropAsset != m_builder->assetId())
                m_dropShape.reset();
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
                m_builderControlKeys.clear();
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
    const float margin = std::ceil(std::clamp(float(std::max(a->width, a->depth)) * .15f, 4.f, 32.f));
    return {{std::floor(std::min(a->modelOrigin.x(), pivot.x())) - margin, pivot.y(),
             std::floor(std::min(a->modelOrigin.z(), pivot.z())) - margin},
            {std::ceil(std::max(a->modelOrigin.x() + a->width, pivot.x() + 1)) + margin, pivot.y(),
             std::ceil(std::max(a->modelOrigin.z() + a->depth, pivot.z() + 1)) + margin}};
}
QVector3D Viewport::builderPoint(QPointF p, bool add, bool plane, QVector3D *normal) const {
    const auto invalid = QVector3D(std::numeric_limits<float>::quiet_NaN(), 0, 0);
    if (!m_builder || !m_builder->asset() || width() <= 0 || height() <= 0)
        return invalid;
    auto inv = viewProjection().inverted();
    auto far = inv * QVector4D(float(p.x() / width() * 2 - 1), float(1 - p.y() / height() * 2), 1, 1);
    auto direction = (far.toVector3DAffine() - m_camera).normalized();
    if (!plane && m_editor) {
        auto hit = m_editor->pickWorld().raycast(m_camera, direction, 10000, false, true);
        if (hit.valid) {
            if (normal)
                *normal = hit.normal;
            return QVector3D(hit.x, hit.y, hit.z) + (add ? hit.normal : QVector3D());
        }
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
bool Viewport::dropShape(QString type, QPointF point, bool commit) {
    auto clear = [&] {
        m_dropShape.reset();
        requestBuildingPreview();
        update();
        return false;
    };
    if (!m_builder || !m_builder->asset() || m_builder->tool() != "shape" || type.isEmpty() ||
        !contains(point) || !isVisible() || m_builder->gestureActive())
        return clear();
    QVector3D normal;
    auto hit = builderPoint(point, true, false, &normal) - m_builder->worldOffset();
    if (!std::isfinite(hit.x()) || !std::isfinite(hit.y()) || !std::isfinite(hit.z()))
        return clear();
    wb::StructurePart p;
    p.id = "drop-" + type;
    p.shape = type;
    p.shapeSize = QVector3D(6, type == "floor" ? 1 : 6, type == "wall" ? 1 : 6);
    p.shapeSides = type == "pyramid" ? 4 : 6;
    p.position = {std::floor(hit.x()) - 3, std::floor(hit.y() + .0001f),
                  std::floor(hit.z()) - (type == "wall" ? 0 : 3)};
    for (int axis = 0; axis < 3; ++axis) {
        if (normal[axis] > .5f)
            p.position[axis] = hit[axis];
        else if (normal[axis] < -.5f)
            p.position[axis] = hit[axis] + 1 - p.shapeSize[axis];
    }
    if (!commit) {
        m_dropAsset = m_builder->assetId();
        m_dropShape = p;
        requestBuildingPreview();
        return true;
    }
    if (!m_dropShape || m_dropAsset != m_builder->assetId() || m_dropShape->shape != type)
        return clear();
    m_dropShape.reset();
    m_builderControlKeys.clear();
    const bool ok = m_builder->command("shape", {{"shape", type}, {"sides", p.shapeSides},
        {"size", QVariantList{p.shapeSize.x(), p.shapeSize.y(), p.shapeSize.z()}},
        {"position", QVariantList{p.position.x(), p.position.y(), p.position.z()}},
        {"hollow", false}, {"frame", false}, {"subtract", false}, {"replace", false},
        {"stepDepth", 2}, {"thickness", 1}});
    if (ok)
        m_builder->setOption("shape", type);
    requestBuildingPreview();
    update();
    return ok;
}

void Viewport::clearBuildingHold() {
    m_buildingCommit = 0;
    m_buildingHold.reset();
    m_buildingHoldTiles.clear();
}
void Viewport::holdBuildingPreview(uint64_t revision) {
    // Called before previewChanged tears down the live job. The inspector's
    // CPU snapshot can be several GPU upload batches ahead of the display.
    if (!m_builder || !m_editor || revision != m_editor->revision() ||
        m_builderOffsetAssetId != m_builder->assetId() || !m_buildingMesh) {
        clearBuildingHold();
        return;
    }
    m_buildingCommit = revision;
    m_additiveHold = m_additivePreview;
    m_buildingHold = m_buildingMesh;
    m_buildingHoldTiles = std::move(m_buildingTiles);
    m_buildingHoldMatrix.setToIdentity();
    m_buildingHoldMatrix.translate(m_builder->worldOffset() - m_buildingOffset);
    m_buildingHoldMatrix *= m_buildingMatrix;
}
void Viewport::finishSculpt(bool cancel) {
    if (m_strokeMode.isEmpty())
        return;
    m_strokeMode.clear();
    m_sculptPath.clear();
    if (m_builder)
        m_builder->endGesture(cancel);
    requestBuildingPreview();
    update();
}
QVector3D Viewport::brushNormal() const {
    const auto face = m_builderFaceNormal.isNull() ? QVector3D(0, 1, 0) : m_builderFaceNormal;
    const auto options = m_builder->options();
    if (options["brushDirection"] == "view")
        return -forward();
    if (options["brushDirection"] != "surface" || !m_builderEraseValid)
        return face;
    // Estimate the local slope from nearby occupied voxels, without depending
    // on the low resolution screen mesh or scanning every part of the asset.
    const auto &world = m_editor->pickWorld();
    const auto center = m_builderEraseCell + m_builder->worldOffset();
    const int r = std::clamp(options["brushRadius"].toInt(), 2, 5);
    QVector3D sum;
    for (int x = -r; x <= r; ++x)
        for (int y = -r; y <= r; ++y)
            for (int z = -r; z <= r; ++z) {
                QVector3D d(x, y, z);
                if (d.lengthSquared() > r * r)
                    continue;
                const auto p = center + d;
                if (world.contains(p.x(), p.y(), p.z()) &&
                    world.generated->cells.contains(world.key(p.x(), p.y(), p.z())))
                    sum -= d * (1 - d.lengthSquared() / (r * r + 1));
            }
    const auto normal = sum.normalized();
    return QVector3D::dotProduct(normal, face) > .2f ? normal : face;
}

void Viewport::sampleSculpt(QPointF point) {
    if (!m_builder || m_strokeMode.isEmpty())
        return;
    m_sculptPointer = point;
    const auto pulse = m_sculptClock.elapsed() / SculptInterval;
    const bool advance = m_sculptPulse != pulse;
    m_sculptPulse = pulse;
    if (!contains(point)) {
        m_sculptPath.clear();
        return;
    }
    const auto list = [](QVector3D p) { return QVariantList{p.x(), p.y(), p.z()}; };
    if (m_strokeMode == "move" && !m_sculptNormal.isNull()) {
        // Intersect both cursor rays with the same camera-facing plane. Drag
        // remains active even when the pointer leaves the original silhouette.
        const auto inv = viewProjection().inverted();
        const auto origin = m_sculptAnchor + m_builder->worldOffset() + QVector3D(.5f, .5f, .5f);
        auto onPlane = [&](QPointF pos) {
            auto ray = (inv * QVector4D(pos.x() / width() * 2 - 1, 1 - pos.y() / height() * 2, 1, 1))
                           .toVector3DAffine() -
                       m_camera;
            return ray * (QVector3D::dotProduct(origin - m_camera, forward()) /
                          QVector3D::dotProduct(ray, forward()));
        };
        auto drag = onPlane(point) - onPlane(m_sculptStart);
        if (drag.length() > 32)
            drag = drag.normalized() * 32;
        if (advance)
            m_sculptMoveBase = m_sculptDrag;
        const auto rate = m_builder->options()["brushStrength"].toInt() / 100.f;
        drag = m_sculptMoveBase + (drag - m_sculptMoveBase) * rate;
        if ((drag - m_sculptDrag).lengthSquared() < 1e-8f)
            return;
        m_sculptDrag = drag;
        if (!m_builder->command("sculpt", {{"mode", "move"},
                                           {"points", QVariantList{QVariant(list(m_sculptAnchor))}},
                                           {"delta", list(drag)},
                                           {"pulse", pulse},
                                           {"normal", list(m_sculptNormal)}}))
            finishSculpt(true);
        return;
    }
    updateBuilderHover(point);
    const bool add = m_strokeMode == "add";
    if (!(add ? m_builderHoverValid : m_builderEraseValid)) {
        m_sculptPath.clear();
        return;
    }
    const auto center = add ? m_builderHoverCell : m_builderEraseCell;
    if (m_sculptNormal.isNull()) {
        m_sculptAnchor = center;
        m_sculptNormal = brushNormal();
        m_sculptStart = point;
        if (m_strokeMode == "move")
            return;
    } else if (!wb::sculpt::planar(m_strokeMode)) {
        m_sculptNormal = brushNormal();
    }
    const auto last = m_sculptPath.isEmpty() ? center : m_sculptPath.last().value<QVector3D>();
    if (!advance && !m_sculptPath.isEmpty() && center == last)
        return;
    const int length = std::max(1, int(std::ceil((center - last).length())));
    QVariantList points;
    for (int i = length > 32 ? length : 1; i <= length; ++i) {
        auto v = last + (center - last) * (float(i) / length);
        points.append(QVariant(QVariantList{qRound(v.x()), qRound(v.y()), qRound(v.z())}));
    }
    m_sculptPath = {QVariant::fromValue(center)};
    if (!m_builder->command("sculpt", {{"mode", m_strokeMode},
                                       {"pulse", pulse},
                                       {"points", points},
                                       {"anchor", list(m_sculptAnchor)},
                                       {"normal", list(m_sculptNormal)},
                                       {"invert", m_sculptInverse}}))
        finishSculpt(true);
}
bool Viewport::builderPress(QMouseEvent *e) {
    if (e->modifiers().testFlag(Qt::AltModifier) || m_gesture != Gesture::None)
        return false;
    if (m_builder->tool() == "block" && e->button() == Qt::RightButton) {
        m_builderRightPending = true;
        m_builderRightStart = e->position();
        m_builderRightGlobal = e->globalPosition();
        m_builderRightAsset = m_builder->assetId();
        m_builderRightElapsed.start();
        m_builderRightTimer.start();
        return true;
    }
    if (e->button() != Qt::LeftButton)
        return false;
    if (auxiliaryGizmo() && gizmoMode() >= 0 && !m_builder->drawing() &&
        e->modifiers() == Qt::NoModifier && pressGizmo(e->position()))
        return true;
    if (m_builder->tool() == "sculpt") {
        if (m_builder->gestureActive()) return true;
        m_builder->beginGesture();
        m_sculptCache = wb::makeSculptCache();
        m_sculptClock.start();
        m_sculptPulse = -1;
        m_sculptNormal = m_sculptDrag = m_sculptMoveBase = {};
        m_sculptInverse = e->modifiers().testFlag(Qt::ControlModifier);
        m_strokeMode = m_builder->options()["sculptMode"].toString();
        if (e->modifiers().testFlag(Qt::ShiftModifier))
            m_strokeMode = "smooth";
        else if (m_sculptInverse) {
            if (m_strokeMode == "carve")
                m_strokeMode = "add";
            else if (m_strokeMode == "add")
                m_strokeMode = "carve";
            else if (m_strokeMode == "trim")
                m_strokeMode = "fill";
            else if (m_strokeMode == "fill")
                m_strokeMode = "trim";
        }
        sampleSculpt(e->position());
        return true;
    }
    if (m_builder->tool() == "block" || m_builder->drawing())
        return builderClick(e->position(), e->button(), e->modifiers());
    if (pressBuilderHandle(e->position(), e->modifiers().testFlag(Qt::ShiftModifier)))
        return true;
    if (!auxiliaryGizmo() && !e->modifiers().testFlag(Qt::ShiftModifier) && pressGizmo(e->position()))
        return true;
    if (m_builder->tool() == "box" || m_builder->tool() == "select" ||
        m_builder->tool() == "shape") {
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
            m_builderControlKeys.clear();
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
        m_builderControlKeys.clear();
        m_builder->selectParts({}, false);
        return true;
    }
    m_builderControlKeys.clear();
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
    if (m_builderRightGesture == Gesture::None) return;
    m_buttons = Qt::RightButton;
    m_pointer = m_builderRightStart;
    pick(m_pointer);
    startNavigation(m_builderRightGesture, m_builderRightGlobal, m_navigationModifiers);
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
QVariantList Viewport::builderOverlayGeometry(std::vector<wb::Vertex> *lines,
                                              std::vector<wb::Vertex> *fills) const {
    QVariantList result;
    if (!m_builder || !m_builder->asset())
        return result;
    auto a = m_builder->asset();
    auto offset = m_builder->worldOffset();
    if (m_builderCacheRevision != m_builder->revision()) {
        m_builderCacheRevision = m_builder->revision();
        m_builderMasks.clear();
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
    auto vertex = [](std::vector<wb::Vertex> &out,QVector3D p,const QColor &color,float alpha) {
        out.push_back({p.x(),p.y(),p.z(),0,1,0,float(color.redF()),float(color.greenF()),float(color.blueF()),alpha,-1,-1});
    };
    auto fillQuad = [&](const std::array<QVector3D,4> &q,const QColor &color,float alpha) {
        for (int k : {0,1,2,0,2,3}) vertex(*fills,q[k],color,alpha);
    };
    auto box = [&](QVector3D lo, QVector3D hi, QMatrix4x4 pose, QString color, bool fill, QString id) {
        // The builder's main pass tests these against the actual opaque model,
        // including clipped floors and open doorways. Keep 2D mouse feedback.
        if (lines) {
            if (id=="placement-hover") return;
            std::array<QVector3D,8> corners;
            const QColor ink(color);
            for (int i=0;i<8;++i)
                corners[i]=pose.map(QVector3D{i&1?hi.x():lo.x(),i&2?hi.y():lo.y(),i&4?hi.z():lo.z()})+offset;
            for (int i=0;i<8;++i)
                for (int axis:{1,2,4}) if (!(i&axis)) {
                    vertex(*lines,corners[i],ink,1);
                    vertex(*lines,corners[i|axis],ink,1);
                }
            if (fill)
                for (int axis:{1,2,4}) {
                    const int u=axis==1?2:1, v=7-axis-u;
                    for(int start:{0,axis})
                        fillQuad({corners[start],corners[start|u],corners[start|u|v],corners[start|v]},ink,.085f);
                }
            return;
        }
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
    if (!lines && m_builder->tool() == "sculpt") {
        auto options = m_builder->options();
        auto mode = m_strokeMode.isEmpty() ? options["sculptMode"].toString() : m_strokeMode;
        bool add = mode == "add";
        if (add ? m_builderHoverValid : m_builderEraseValid) {
            auto center = (add ? m_builderHoverCell : m_builderEraseCell) + QVector3D(.5f,.5f,.5f);
            float r = options["brushRadius"].toInt() - .5f;
            const auto color = mode == "erode"                                         ? "#ffba69"
                               : mode == "carve" || mode == "trim" || mode == "crease" ? "#ff8877"
                               : mode == "smooth" || mode == "polish"                  ? "#72ccea"
                                                                                       : "#9de9b7";
            const auto n = m_strokeMode.isEmpty() || m_sculptNormal.isNull() ? brushNormal() : m_sculptNormal;
            if (!m_strokeMode.isEmpty() && !m_sculptNormal.isNull()) {
                if (wb::sculpt::planar(mode))
                    center -=
                        n * QVector3D::dotProduct(center - m_sculptAnchor - QVector3D(.5f, .5f, .5f), n);
                if (mode == "move") {
                    center += m_sculptDrag;
                } else if (!wb::sculpt::planar(mode)) {
                    const int k = wb::sculpt::major(n);
                    const auto h = m_builder->sculptHeight(add ? m_builderHoverCell : m_builderEraseCell);
                    center[k] += (n[k] < 0 ? -1 : 1) * h;
                }
            }
            const auto t =
                QVector3D::crossProduct(n, wb::sculpt::axis((wb::sculpt::major(n) + 1) % 3)).normalized();
            const auto b = QVector3D::crossProduct(n, t);
            const bool square = options["brush"] == "box";
            const float inner =
                options["brushFalloff"].toInt() == 1 ? 1.f : 1.f - options["brushDecay"].toInt() / 100.f;
            QVariantList outline, core;
            for (int i = 0; i < (square ? 4 : 48); ++i) {
                const float angle = float(i) * 6.2831853f / 48;
                const float u = square ? (i == 0 || i == 3 ? -1.f : 1.f) : std::cos(angle);
                const float v = square ? (i < 2 ? -1.f : 1.f) : std::sin(angle);
                const auto p = projectPoint(center + offset + n * .5f + r * (u * t + v * b));
                outline.append(QVariantMap{{"x", p.x()}, {"y", p.y()}});
                if (inner > 0 && inner < 1) {
                    const auto q = projectPoint(center + offset + n * .5f + r * inner * (u * t + v * b));
                    core.append(QVariantMap{{"x", q.x()}, {"y", q.y()}});
                }
            }
            auto c = projectPoint(center + offset + n * .5f);
            result.append(QVariantMap{{"brush", true},
                                      {"outline", outline},
                                      {"x", c.x()},
                                      {"y", c.y()},
                                      {"core", core},
                                      {"faded", inner < 1},
                                      {"color", color}});
        }
    }
    if (m_builder->tool() == "block") {
        if (m_builderHoverValid)
            box(m_builderHoverCell, m_builderHoverCell + QVector3D(1, 1, 1), {}, "#a7e8b8", false,
                "placement-hover");
    }
    const auto faceTool = m_builder->tool();
    if ((faceTool == "select" || faceTool == "block" || faceTool == "sculpt" || faceTool == "box") &&
        m_builderFaceValid && !m_builderHandleDrag && !m_builder->drawing()) {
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

    if (!lines) for (const auto &handle : builderHandles()) {
        auto row=handle.toMap();
        if (!row["projected"].toBool()) continue;
        if (m_builder->tool()=="box" && m_editor) {
            const auto p=row["point"].toList();
            const auto ray=QVector3D(p[0].toFloat(),p[1].toFloat(),p[2].toFloat())+offset-m_camera;
            if (ray.length()>.1f)
                row["behind"]=m_editor->pickWorld().raycast(m_camera,ray.normalized(),ray.length()-.08f,false,true).valid;
        }
        result.append(row);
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
                    if (fills) for (const auto &quad : cached.value()) {
                        std::array<QVector3D,4> world;
                        for(int i=0;i<4;++i)world[i]=quad[i]+a->modelOrigin+offset;
                        fillQuad(world,QColor("#ffd76c"),.22f);
                    }
                }
            }
    return result;
}

QVariantList Viewport::builderHandles() const {
    QVariantList result;
    if (!m_builder || !m_builder->asset() || m_builder->drawing())
        return result;
    QVector3D partCenter;
    auto append = [&](QVector3D point, const QString &id, const QString &key, bool shape, int axis,
                      int corner, QVariantList indices = {}, QString action = {}, int axes = 7) {
        bool visible;
        auto screen = projectPoint(point + m_builder->worldOffset(), &visible);
        // Keep selected points in the centroid when the camera clips their markers.
        if (!visible && !m_builderControlKeys.contains(id + ":" + key))
            return;
        result.append(QVariantMap{{"handle", true},
                                  {"projected", visible},
                                  {"x", screen.x()},
                                  {"y", screen.y()},
                                  {"point", QVariantList{point.x(), point.y(), point.z()}},
                                  {"center", QVariantList{partCenter.x(), partCenter.y(), partCenter.z()}},
                                  {"axis", axis},
                                  {"corner", corner},
                                  {"id", id},
                                  {"key", id + ":" + key},
                                  {"shape", shape},
                                  {"indices", indices},
                                  {"action", action},
                                  {"axes", axes},
                                  {"selected", m_builderControlKeys.contains(id + ":" + key)}});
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
                    partCenter = pose.map(part.shapeSize * .5f);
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
    partCenter = (lo + hi) * .5f;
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
bool Viewport::pressBuilderHandle(QPointF point, bool extend) {
    const auto handles = builderHandles();
    QVariantMap closest;
    double distance = 9;
    for (const auto &item : handles) {
        const auto h = item.toMap();
        if (!h["projected"].toBool()) continue;
        const double d = QLineF(point, {h["x"].toDouble(), h["y"].toDouble()}).length();
        if (d < distance) {
            closest = h;
            distance = d;
        }
    }
    if (extend && !closest.isEmpty() && !closest["action"].toString().isEmpty()) {
        const auto key = closest["key"].toString();
        if (!m_builderControlKeys.removeAll(key))
            m_builderControlKeys.append(key);
        emit cameraChanged();
        return true;
    }
    auto active = activeBuilderControl(handles);
    if (!active.empty()) {
        auto p = active["point"].toList();
        QVector3D anchor(p[0].toFloat(), p[1].toFloat(), p[2].toFloat());
        auto world = anchor + m_builder->worldOffset();
        const auto overlay = builderControlGizmo();
        const auto start = projectPoint(world);
        double best = 8;
        int selected = -1;
        bool endpoint = false;
        for (const auto &entry : overlay["axes"].toList()) {
            const auto h = entry.toMap();
            const int k = h["axis"].toInt();
            const auto end = h["points"].toList().last().toMap();
            const QPointF axis = QPointF(end["x"].toDouble(), end["y"].toDouble()) - start;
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
        for (const auto &entry : overlay["planes"].toList()) {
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
                    m_builderOriginalPart = part;
                    QString error;
                    if (!wb::normalizeShapeScale(m_builderOriginalPart, error)) return true;
                    m_builderHandlePart = m_builderOriginalPart;
                    m_builderOriginalVertices = wb::shapeSurface(m_builderOriginalPart).vertices;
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
    if (!closest.empty()) {
        m_builderControlKeys = {closest["key"].toString()};
        emit cameraChanged();
        return true;
    }
    m_builderControlKeys.clear();
    return false;
}
// Project the tangent at the handle. A full block may cross the camera plane at close range.
static QPointF projectedStep(const QMatrix4x4 &vp, QVector3D world, int axis, double width, double height) {
    const auto point = vp * QVector4D(world, 1);
    if (point.w() <= .001f) return {};
    const auto dir = vp.column(axis);
    const auto tangent = (dir - point * (dir.w() / point.w())) / point.w();
    return {tangent.x() * width / 2, -tangent.y() * height / 2};
}

void Viewport::moveBuilderHandle(QPointF point, bool proportional) {
    if (!m_builderHandleDrag)
        return;
    auto world = m_builderHandleAnchor + m_builder->worldOffset();
    const auto vp = viewProjection();
    const auto step = [&](int axis) { return projectedStep(vp, world, axis, width(), height()); };
    const auto delta = point - m_builderHandleStart;
    QVector3D move;
    if (m_builderMoveAxis >= 4) {
        const int pairs[3][2] = {{0, 1}, {0, 2}, {1, 2}};
        const int u = pairs[m_builderMoveAxis - 4][0], v = pairs[m_builderMoveAxis - 4][1];
        auto du = step(u), dv = step(v);
        double det = du.x() * dv.y() - du.y() * dv.x();
        if (std::abs(det) < .001)
            return;
        move[u] = float(std::round((delta.x() * dv.y() - delta.y() * dv.x()) / det));
        move[v] = float(std::round((du.x() * delta.y() - du.y() * delta.x()) / det));
    } else {
        auto axis = step(m_builderMoveAxis);
        double length2 = QPointF::dotProduct(axis, axis);
        if (length2 < .01)
            return;
        move[m_builderMoveAxis] = float(std::round(QPointF::dotProduct(delta, axis) / length2));
    }
    if (m_builderHandlePart) {
        auto local = wb::partMatrix(m_builderOriginalPart).inverted().mapVector(move);
        std::vector<wb::ShapeControl> selected;
        for (const auto &control : wb::shapeControls(m_builderOriginalPart))
            if (m_builderControlKeys.contains(m_builderHandleId + ":" + control.key))
                selected.push_back(control);
        m_builderHandlePart = wb::moveShapeControls(m_builderOriginalPart, selected, local, proportional);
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
    m_builderHandleDrag = false;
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
    for (float x = lo.x(); x <= hi.x(); ++x) {
        add({x, lo.y(), lo.z()});
        add({x, lo.y(), hi.z()});
    }
    for (float z = lo.z(); z <= hi.z(); ++z) {
        add({lo.x(), lo.y(), z});
        add({hi.x(), lo.y(), z});
    }
    return out;
}
void Viewport::initializeBuildingPreview() {
    m_builderRightTimer.setSingleShot(true);
    m_builderRightTimer.setInterval(250);
    connect(&m_builderRightTimer, &QTimer::timeout, this, &Viewport::beginBuilderNavigation);
    m_buildingTimer.setSingleShot(true);
    connect(&m_builderSelectionWatcher, &QFutureWatcher<BuildingPreviewResult>::finished, this, [this] {
        auto result = m_builderSelectionWatcher.future().takeResult();
        if (result.request == m_builderSelectionRequest) {
            m_builderSelectionMesh = result.mesh;
            m_builderSelectionMatrix = result.matrix;
            if (m_duplicateDrag && m_duplicatePrepared && result.mesh) {
                m_buildingRevision = ~uint64_t(0);
                requestBuildingPreview();
            }
        }
        if (m_builderSelectionPending)
            launchBuilderSelection();
        emit cameraChanged();
        update();
    });
    m_buildingTimer.setInterval(8);
    connect(&m_buildingTimer, &QTimer::timeout, this, &Viewport::launchBuildingPreview);
    connect(&m_buildingWatcher, &QFutureWatcher<BuildingPreviewResult>::finished, this, [this] {
        auto r = m_buildingWatcher.future().takeResult();
        if (r.session == m_buildingSession && m_buildingRecipe && r.error.isEmpty()) {
            m_buildingMesh = r.mesh;
            m_buildingTiles = std::move(r.tiles);
            m_buildingMatrix = r.matrix;
        }
        if (m_buildingPending)
            m_buildingTimer.start(0);
        emit cameraChanged();
        update();
    });
}
void Viewport::requestBuildingPreview() {
    const bool transform = m_builder && m_builder->transformingParts() &&
                           !m_builderHandleDrag && !m_builder->drawing() && m_strokeMode.isEmpty();
    if (m_strokeMode.isEmpty() && !transform && !m_builderHandleDrag && !m_dropShape &&
        (!m_builder || !m_builder->drawing()))
        requestBuilderSelection();
    std::optional<wb::StructurePart> recipe;
    if (m_builder && m_builder->asset()) {
        if (!m_strokeMode.isEmpty()) {
            recipe.emplace();
            recipe->id = "sculpt-preview";
        } else if (m_dropShape)
            recipe = m_dropShape;
        else if (m_builderHandleDrag && m_builderHandlePart)
            recipe = m_builderHandlePart;
        else if (m_builderHandleDrag && m_builderHandleShape) {
            // A baked/imported part has no parametric recipe. Queue its target bounds,
            // then resample the original blocks on the same worker as shape previews.
            recipe.emplace();
            recipe->id = m_builderHandleId;
            recipe->position = m_builderHandlePreviewLo;
            recipe->shapeSize = m_builderHandlePreviewHi - m_builderHandlePreviewLo;
        }
        else if (m_builder->drawing())
            recipe = m_builder->drawingPart();
        else if (transform) {
            recipe.emplace();
            recipe->id = "transform-preview";
        }
    }
    m_transformPreview = transform;
    m_additivePreview = false;
    if (!recipe) {
        if (m_buildingRecipe || m_buildingMesh) {
            ++m_buildingRequest;
            ++m_buildingSession;
            m_buildingRecipe.reset();
            m_buildingMesh.reset();
            m_buildingPending = false;
            m_buildingTiles.clear();
            m_sculptCache.reset();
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
    if (transform && m_builderSelectionMesh) {
        const bool duplicate = m_duplicateDrag && m_duplicatePrepared;
        if (auto shift = duplicate ? std::optional<QVector3D>(m_duplicateDelta) : m_builder->wholeTranslation()) {
            m_additivePreview = duplicate;
            // This outline already contains the whole visible asset in world coordinates.
            // Invalidate any slower rotation/scale job from the same gesture.
            ++m_buildingSession;
            m_buildingTimer.stop();
            m_buildingPending = false;
            m_buildingMesh = m_builderSelectionMesh;
            m_buildingTiles.clear();
            m_buildingOffset = m_builder->worldOffset();
            m_buildingMatrix = m_builderSelectionMatrix;
            m_buildingMatrix.translate(*shift);
            return;
        }
    }
    m_buildingPending = true;
    if (!m_buildingWatcher.isRunning() && !m_buildingTimer.isActive())
        m_buildingTimer.start(8);
}
void Viewport::launchBuildingPreview() {
    if (!m_buildingPending || !m_buildingRecipe || !m_builder || !m_editor || m_buildingWatcher.isRunning())
        return;
    m_buildingPending = false;
    auto part = *m_buildingRecipe;
    auto asset = *m_builder->asset();
    auto world = wb::assetPreviewWorld(m_editor->world());
    auto options = m_builder->options();
    auto offset = m_builder->worldOffset();
    auto request = m_buildingRequest;
    auto session = m_buildingSession;
    m_buildingOffset = offset;
    const bool edit = m_builderHandleDrag;
    const bool sculpt = !m_strokeMode.isEmpty();
    const bool transform = m_transformPreview;
    const bool evaluated = m_builder->gestureEvaluated();
    auto selected = m_builder->selected();
    auto cache = m_sculptCache;
    auto changes = m_builder->sculptChanges();
    const bool blockEdit = !transform && m_builder->tool() == "block";
    options["replace"] = blockEdit && m_builder->drawingReplace();
    if (!edit && !transform && !sculpt) {
        part.blocks.clear();
        part.blocks.push_back({0, 0, 0, options["state"].toString()});
        part.id = "live-shape";
        // drawingPart carries the operation chosen by the mouse button.
    }
    m_buildingWatcher.setFuture(QtConcurrent::run([part = std::move(part), asset = std::move(asset),
                                                   world = std::move(world), options, offset, request,
                                                   session, edit, blockEdit, sculpt, cache, transform, evaluated, selected,
                                                   changes = std::move(changes)]() mutable {
        BuildingPreviewResult r;
        r.request = request;
        r.session = session;
        try {
            if (sculpt && cache) {
                r.tiles = wb::sculptMeshes(*cache, world, asset, changes, options["clipHeight"].toInt());
                r.mesh = r.tiles.front();
                r.matrix.translate(offset);
                return r;
            }
            const auto before = asset.blocks;
            const auto oldOrigin = asset.modelOrigin;
            if (transform) {
                if (!evaluated)
                    for (auto &p : asset.parts)
                        if (selected.contains(p.id) && !wb::normalizeShapeScale(p, r.error))
                            return r;
            } else if (edit && part.shape.isEmpty()) {
                auto it = std::find_if(asset.parts.begin(), asset.parts.end(),
                                       [&](const auto &p) { return p.id == part.id; });
                if (it == asset.parts.end() || !wb::resizeModelPart(*it, part.position, part.shapeSize, r.error))
                    return r;
            } else if (!wb::regenerateShape(part, r.error)) {
                return r;
            } else if (edit) {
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
                    for (const auto &b : part.blocks)
                        if (occupied.contains({b.x + qRound(part.position.x()),
                                               b.y + qRound(part.position.y()),
                                               b.z + qRound(part.position.z())}))
                            clipped.push_back(b);
                    part.blocks = clipped;
                }
                asset.parts.push_back(part);
            }
            if (!(transform && evaluated) && !wb::composeParts(asset, r.error))
                return r;
            wb::PreviewTints tints;
            if (blockEdit) {
                using Key = std::tuple<int, int, int>;
                auto key = [](const auto &b, QVector3D origin) {
                    return Key{b.x + qRound(origin.x()), b.y + qRound(origin.y()), b.z + qRound(origin.z())};
                };
                // Both compositions use XYZ order. Compare them in model coordinates
                // with a linear merge, even if adding a block shifted the local origin.
                const auto added = options["replace"].toBool() ? QVector3D(1, .75f, .08f)
                                                               : QVector3D(.12f, .45f, 1);
                auto old = before.begin();
                wb::SharedValues<wb::StructureBlock> removed;
                auto remove = [&](auto b) {
                    b.x += qRound(oldOrigin.x() - asset.modelOrigin.x());
                    b.y += qRound(oldOrigin.y() - asset.modelOrigin.y());
                    b.z += qRound(oldOrigin.z() - asset.modelOrigin.z());
                    tints[{b.x, b.y, b.z}] = {1, .12f, .12f};
                    removed.push_back(std::move(b));
                };
                for (const auto &b : asset.blocks) {
                    const auto k = key(b, asset.modelOrigin);
                    while (old != before.end() && key(*old, oldOrigin) < k)
                        remove(*old++);
                    const bool same = old != before.end() && key(*old, oldOrigin) == k;
                    if (!same || old->state != b.state || old->nbt != b.nbt)
                        tints[{b.x, b.y, b.z}] = added;
                    if (same)
                        ++old;
                }
                while (old != before.end())
                    remove(*old++);
                for (const auto &b : removed)
                    asset.blocks.push_back(b);
            }
            const int clip = options["clipHeight"].toInt();
            if (clip < 384) {
                wb::SharedValues<wb::StructureBlock> visible;
                for (const auto &b : asset.blocks)
                    if (b.y + asset.modelOrigin.y() < clip)
                        visible.push_back(b);
                asset.blocks = std::move(visible);
            }
            r.mesh = wb::buildAssetGhost(std::move(world), asset, tints);
            r.matrix.translate(asset.modelOrigin + offset);
        } catch (const std::exception &e) {
            r.error = QString::fromUtf8(e.what());
        }
        return r;
    }));
}

QVariantMap Viewport::activeBuilderControl(const QVariantList &handles) const {
    QVariantMap active;
    int axes = 0, count = 0;
    QVector3D center;
    for (const auto &item : handles) {
        const auto h = item.toMap();
        if (!h["selected"].toBool())
            continue;
        if (!count)
            active = h;
        const auto point = h["point"].toList();
        center += QVector3D(point[0].toFloat(), point[1].toFloat(), point[2].toFloat());
        axes |= h["axes"].toInt();
        ++count;
    }
    if (count) {
        center /= float(count);
        bool visible;
        projectPoint(center + m_builder->worldOffset(), &visible);
        if (!visible)
            return {};
        active["axes"] = axes;
        active["point"] = QVariantList{center.x(), center.y(), center.z()};
    }
    return active;
}

QVariantMap Viewport::builderControlGizmo() const {
    if (m_builderControlKeys.isEmpty())
        return {};
    QVariantMap result;
    QVariantList axes;
    auto h = activeBuilderControl(builderHandles());
    if (!h.empty()) {
        auto p = h["point"].toList();
        auto world = QVector3D(p[0].toFloat(), p[1].toFloat(), p[2].toFloat()) + m_builder->worldOffset();
        const auto start = projectPoint(world);
        const auto center = h["center"].toList();
        const auto vp = viewProjection();
        const double pixelsPerBlock = vp.row(1).toVector3D().length() * height() / (2. * (vp * QVector4D(world, 1)).w());
        QPointF directions[3];
        for (int k = 0; k < 3; ++k) {
            if (!(h.value("axes", 7).toInt() & (1 << k))) continue;
            const double sign = p[k].toDouble() < center[k].toDouble() - .001 ? -1. : 1.;
            auto axis = projectedStep(vp, world, k, width(), height()) * (sign * 82. / pixelsPerBlock);
            // Foreshorten receding axes and cap off-axis perspective magnification.
            const double length = std::hypot(axis.x(), axis.y());
            if (length < 16.) continue;
            if (length > 82.) axis *= 82. / length;
            directions[k] = axis;
            const auto end = start + axis;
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
            const auto du = directions[u], dv = directions[v];
            if (std::abs(du.x() * dv.y() - du.y() * dv.x()) < 1250)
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
    auto world = wb::assetPreviewWorld(m_editor->world());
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
                if (clip < 384) {
                    wb::SharedValues<wb::StructureBlock> blocks;
                    for (const auto &block : asset.blocks)
                        if (block.y + asset.modelOrigin.y() < clip)
                            blocks.push_back(block);
                    asset.blocks = std::move(blocks);
                }
                if (!asset.blocks.empty()) {
                    // Match the inspector's world-space vertex arithmetic exactly.
                    // Multiplying a separate translated MVP causes coplanar depth noise.
                    result.mesh = wb::buildAssetGhost(std::move(world), asset, {}, asset.modelOrigin + offset);
                }
            } catch (const std::exception &e) {
                result.error = QString::fromUtf8(e.what());
            }
            return result;
        }));
}
