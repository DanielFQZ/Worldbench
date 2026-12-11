#include "StructureEditor.h"
#include "Editor.h"
#include <QGuiApplication>
#include <QJsonArray>
#include <QUuid>
#include <QtConcurrent>
#include <cmath>

namespace {
QString fresh() {
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}
QVariantList vec(QVector3D v) {
    return {v.x(), v.y(), v.z()};
}
QVariantList controlVertices(const std::vector<QVector3D> &vertices) {
    QVariantList result;
    for (auto v : vertices)
        result.append(QVariant(vec(v)));
    return result;
}
QVector3D vector(const QVariant &v, QVector3D fallback = {}) {
    auto a = v.toList();
    return a.size() == 3 ? QVector3D(a[0].toFloat(), a[1].toFloat(), a[2].toFloat()) : fallback;
}
QVector3D integer(QVector3D p) {
    return {float(std::floor(p.x())), float(std::floor(p.y())), float(std::floor(p.z()))};
}
} // namespace
StructureEditor *Editor::structureEditor() {
    if (!m_structureEditor)
        m_structureEditor = std::make_unique<StructureEditor>(this);
    return m_structureEditor.get();
}
StructureEditor::StructureEditor(Editor *owner) : QObject(owner), m_owner(owner) {
    connect(&m_audio, &BuildingAudio::changed, this, &StructureEditor::changed);
    m_checkTimer.setSingleShot(true);
    m_checkTimer.setInterval(180);
    connect(&m_checkTimer, &QTimer::timeout, this, &StructureEditor::checkClosure);
    connect(&m_check, &QFutureWatcherBase::finished, this, [this] {
        if (m_checkId != m_id || m_checkRevision != m_revision) {
            m_checkTimer.start();
            return;
        }
        auto a = m_check.result();
        m_analysis = {{"status", a.valid ? "pass" : "fail"},
                      {"valid", a.valid},
                      {"interior", a.interior},
                      {"chambers", a.chambers},
                      {"diagnostics", a.diagnostics}};
        if (!a.valid && asset()) {
            for (size_t i = 0; i < a.labels.size(); ++i)
                if (a.labels[i] == 3 || a.labels[i] == 4) {
                    m_analysis["focus"] = vec(QVector3D(int(i % a.width), int(i / (a.width * a.depth)),
                                                        int(i / a.width % a.depth)) +
                                              asset()->modelOrigin + QVector3D(.5, .5, .5));
                    break;
                }
        }
        emit changed();
    });
    connect(owner, &Editor::worldReset, this, [this] { discardAll(); });
}
StructureEditor::~StructureEditor() {
    m_check.waitForFinished();
}
StructureEditor::Draft *StructureEditor::draft() {
    auto i = m_drafts.find(m_id);
    return i == m_drafts.end() ? nullptr : &i.value();
}
const StructureEditor::Draft *StructureEditor::draft() const {
    auto i = m_drafts.constFind(m_id);
    return i == m_drafts.cend() ? nullptr : &i.value();
}
const wb::StructureAsset *StructureEditor::asset() const {
    auto d = draft();
    return d ? &d->current.asset : nullptr;
}
bool StructureEditor::modified() const {
    return isModified(m_id);
}
bool StructureEditor::isModified(const QString &id) const {
    auto i = m_drafts.constFind(id);
    return i != m_drafts.cend() && i->current != i->saved;
}
bool StructureEditor::anyModified() const {
    for (auto i = m_drafts.cbegin(); i != m_drafts.cend(); ++i)
        if (i->current != i->saved)
            return true;
    return false;
}
bool StructureEditor::fail(const QString &error) {
    emit m_owner->failure(error);
    return false;
}
QVector3D StructureEditor::worldOffset() const {
    auto d = draft();
    return d ? QVector3D(-d->center.x(), -63 - std::min(0.f, d->current.asset.modelOrigin.y()),
                         -d->center.z())
             : QVector3D();
}
std::vector<wb::CaveMarker> StructureEditor::markers() const {
    return draft() ? draft()->current.markers : std::vector<wb::CaveMarker>();
}
QVariantMap StructureEditor::state() const {
    auto d = draft();
    if (!d)
        return {};
    QVariantList parts, openings, boxes;
    for (const auto &box : m_boxes)
        boxes.append(QVariantMap{{"id", box.id},
                                 {"position", vec(box.position)},
                                 {"size", vec(box.size)},
                                 {"active", box.id == m_activeBox}});
    for (auto &p : d->current.asset.parts) {
        QVariantList modifiers;
        for (const auto &m : p.modifiers)
            modifiers.append(m.toJson().toVariantMap());
        parts.append(QVariantMap{{"id", p.id},
                                 {"name", p.name},
                                 {"visible", p.visible},
                                 {"selected", m_selected.contains(p.id)},
                                 {"position", vec(p.position)},
                                 {"rotation", vec(p.rotation)},
                                 {"scale", vec(p.scale)},
                                 {"subtract", p.subtract},
                                 {"shape", p.shape},
                                 {"shapeSize", vec(p.shapeSize)},
                                 {"shapeSides", p.shapeSides},
                                 {"shapeStepDepth", p.shapeStepDepth},
                                 {"shapeVertices", controlVertices(p.shapeVertices)},
                                 {"shapeFrame", p.shapeFrame},
                                 {"shapeHollow", p.shapeHollow},
                                 {"blocks", qulonglong(p.blocks.size())},
                                 {"partPivot", vec(wb::partPivot(p))},
                                 {"pivotPosition", vec(wb::partMatrix(p).map(wb::partPivot(p)))},
                                 {"modifiers", modifiers}});
    }
    for (auto &m : d->current.markers) {
        auto row = m.toJson().toVariantMap();
        row["selected"] = m_selected.contains(m.id);
        openings.append(row);
    }
    return {{"soundStatus", m_audio.status()},
            {"soundSource", m_audio.lastSource()},
            {"selectionBoxes", boxes},
            {"activeBox", m_activeBox},
            {"draft_revision", qulonglong(m_revision)},
            {"name", d->current.asset.name},
            {"category", d->current.asset.category},
            {"placement", d->current.asset.placement},
            {"groundBlend", d->current.asset.groundBlend},
            {"parts", parts},
            {"openings", openings},
            {"pivot", vec(d->current.asset.pivot + d->current.asset.modelOrigin)},
            {"analysis", m_analysis},
            {"canUndo", !d->undo.empty()},
            {"canRedo", !d->redo.empty()},
            {"modified", modified()},
            {"blocks", qulonglong(d->current.asset.blocks.size())},
            {"selection", m_selected},
            {"selectedCells", int(m_cells.size())},
            {"width", d->current.asset.width},
            {"height", d->current.asset.height},
            {"depth", d->current.asset.depth}};
}
bool StructureEditor::open(const QString &id) {
    if (m_boxGesture)
        endBoxGesture(true);
    if (m_gesture)
        endGesture(true);
    if (!m_drafts.contains(id)) {
        if (!m_owner->prepareLibraryAsset(id))
            return false;
        auto &assets = m_owner->m_world.creation.assets;
        auto it = std::find_if(assets.begin(), assets.end(), [&](auto &a) { return a.id == id; });
        if (it == assets.end())
            return false;
        Draft d;
        d.current.asset = *it;
        d.saved.asset = *it;
        for (auto &m : m_owner->m_world.creation.caveMarkers)
            if (m.assetId == id)
                d.current.markers.push_back(m);
        d.saved.markers = d.current.markers;
        d.path = m_owner->libraryPath();
        d.center = it->modelOrigin + QVector3D(it->width / 2, 0, it->depth / 2);
        wb::initializeParts(d.current.asset);
        // Migration itself isn't an unsaved user edit; preserve the exact source for conflict detection
        // separately.
        d.saved = d.current;
        for (auto &p : d.current.asset.parts)
            if (p.shape.isEmpty() &&
                QStringList{"放置方块", "敲除方块", "选区移除", "选区部件", "面拉伸", "面压入"}.contains(
                    p.name))
                p.editOperation = true;
        QString migrationError;
        if (!wb::foldModelEdits(d.current.asset, {}, migrationError))
            d.current = d.saved;
        m_drafts.insert(id, std::move(d));
    }
    if (m_id == id) {
        preview();
        return true;
    }
    m_id = id;
    m_boxes.clear();
    m_activeBox.clear();
    m_selected.clear();
    m_cells.clear();
    m_tool = "select";
    invalidate();
    preview();
    emit assetOpened(id);
    emit changed();
    return true;
}
QString StructureEditor::create(const QString &name, const QString &category) {
    if (m_owner->commandBusy() || m_owner->exportBusy())
        return {};
    wb::StructureAsset a;
    a.id = fresh();
    a.name = name.trimmed().isEmpty() ? "新建结构" : name.trimmed();
    a.category = category == "closed" ? "closed" : "open";
    a.format = "Worldbench";
    a.width = a.height = a.depth = 1;
    wb::initializeParts(a);
    a.parts.front().name = "初始部件";
    auto next = m_owner->m_world.creation;
    next.assets.push_back(a);
    if (!m_owner->commitCreation(next, "新建建筑资产"))
        return {};
    open(a.id);
    return a.id;
}
void StructureEditor::setTool(const QString &tool) {
    if (!QStringList{"select", "shape", "block", "pivot", "opening", "inside", "paint", "push", "box", "face",
                     "settings"}
             .contains(tool))
        return;
    if (m_gesture)
        endGesture(true);
    if (m_boxGesture)
        endBoxGesture(true);
    m_tool = tool;
    ++m_revision;
    emit changed();
    emit previewChanged();
}
void StructureEditor::setOption(const QString &key, const QVariant &value) {
    if (!m_options.contains(key))
        return;
    if (m_drawing && (key == "shape" || key == "blockShape"))
        drawEnd(true);
    m_options[key] = value;
    if (value.toBool()) {
        if (key == "hollow")
            m_options["frame"] = false;
        if (key == "frame")
            m_options["hollow"] = false;
        if (key == "replace")
            m_options["subtract"] = false;
        if (key == "subtract")
            m_options["replace"] = false;
    }
    if ((key == "shape" || key == "blockShape") && value.toString() == "pyramid")
        m_options["sides"] = 4;
    ++m_revision;
    if (m_drawing && (key == "replace" || key == "subtract")) {
        m_drawSubtract = m_tool == "block" ? m_drawSubtract : m_options["subtract"].toBool();
        m_drawReplace = !m_drawSubtract && m_options["replace"].toBool();
    }
    if (key == "clipHeight")
        preview();
    emit changed();
    emit previewChanged();
}
void StructureEditor::invalidate() {
    ++m_revision;
    m_analysis = {{"status", "pending"}, {"valid", false}};
    m_checkTimer.start();
}
void StructureEditor::refresh(bool geometry) {
    if (geometry && !m_boxes.empty()) {
        m_boxes.clear();
        m_activeBox.clear();
        m_cells.clear();
    }
    invalidate();
    if (geometry)
        preview();
    emit changed();
    emit previewChanged();
}
bool StructureEditor::apply(Snapshot candidate, bool rebuild, const QString &preferredPart) {
    auto d = draft();
    if (!d)
        return false;
    QString error;
    auto oldOrigin = candidate.asset.modelOrigin;
    if (rebuild && !wb::foldModelEdits(candidate.asset,
                                       preferredPart.isEmpty() ? m_selected.value(0) : preferredPart, error))
        return fail(error);
    if (rebuild && !wb::composeParts(candidate.asset, error))
        return fail(error);
    if (candidate.asset.height > 384 || (candidate.asset.modelOrigin.y() >= 0 &&
                                         candidate.asset.modelOrigin.y() + candidate.asset.height > 384))
        return fail("建筑整体高度最多384格；接地层下方允许保留根部等结构");
    auto shift = oldOrigin - candidate.asset.modelOrigin;
    for (auto &m : candidate.markers) {
        m.position += shift;
        m.end += shift;
        auto size = m.end - m.position + QVector3D(1, 1, 1);
        if (double(std::abs(size.x())) * std::abs(size.y()) * std::abs(size.z()) > 65536)
            return fail("单个可编辑开口体积最多65536格，请拆成多个开口");
    }
    wb::CreationState validation;
    validation.assets.push_back(candidate.asset);
    validation.caveMarkers = candidate.markers;
    if (!wb::validateCreation(validation, error))
        return fail(error);
    if (candidate == d->current)
        return true;
    if (!m_gesture)
        pushHistory();
    d->current = std::move(candidate);
    if (m_gesture) {
        m_gestureEvaluated = rebuild;
        refresh(false);
    } else
        refresh(rebuild);
    return true;
}
void StructureEditor::preview() {
    auto d = draft();
    if (!d)
        return;
    auto *inspector = m_owner->assetInspector();
    auto a = d->current.asset;
    a.placement = "place";
    a.category = "open";
    a.groundBlend = 0;
    a.entities.clear();
    a.parts.clear();
    if (m_options["clipHeight"].toInt() < 384) {
        wb::SharedValues<wb::StructureBlock> clipped;
        for (auto &b : a.blocks)
            if (b.y + a.modelOrigin.y() < m_options["clipHeight"].toInt())
                clipped.push_back(b);
        a.blocks = clipped;
    }
    a.pivot = d->center - a.modelOrigin;
    a.pivot.setY(-a.modelOrigin.y());
    wb::WorldOptions o;
    o.width = std::max(32, ((a.width + 63) / 32) * 32);
    o.depth = std::max(32, ((a.depth + 63) / 32) * 32);
    o.flat = true;
    o.baseHeight = -63;
    o.seaLevel = -64;
    auto world = wb::World::create(o);
    world.originX = int(std::floor((a.modelOrigin.x() - d->center.x()) / 16)) * 16 - 16;
    world.originZ = int(std::floor((a.modelOrigin.z() - d->center.z()) / 16)) * 16 - 16;
    world.heights.configure(o, world.originX, world.originZ);
    world.setAssets(m_owner->m_world.assets);
    world.environment = inspector->m_world.environment;
    world.creation.assets.push_back(a);
    wb::AssetPreset p;
    p.id = "asset-preview";
    p.assetId = a.id;
    p.position = {0, worldOffset().y(), 0};
    world.creation.presets.push_back(p);
    QString error;
    if (!world.rebuildCreation(error)) {
        fail(error);
        return;
    }
    bool reframe = inspector->m_inspectionId != m_id;
    inspector->m_world = std::move(world);
    inspector->m_inspectionId = m_id;
    ++inspector->m_revision;
    ++inspector->m_epoch;
    inspector->dirtyAll();
    emit inspector->changed();
    if (reframe)
        emit inspector->worldReset();
    emit previewChanged();
}
void StructureEditor::selectFromUi(const QString &id) {
    select(id, QGuiApplication::keyboardModifiers().testFlag(Qt::ShiftModifier));
}
void StructureEditor::select(const QString &id, bool toggle) {
    if (m_gesture)
        endGesture(true);
    if (!toggle) {
        m_boxes.clear();
        m_activeBox.clear();
        m_selected.clear();
        m_cells.clear();
    }
    if (!id.isEmpty()) {
        if (toggle && m_selected.contains(id))
            m_selected.removeAll(id);
        else
            m_selected.append(id);
    }
    ++m_revision;
    emit changed();
    emit previewChanged();
}
void StructureEditor::selectAt(QVector3D point, bool toggle) {
    auto a = asset();
    if (!a)
        return;
    auto p = integer(point - worldOffset());
    if (m_options["selectionMode"] == "block") {
        selectCells({p}, toggle);
        return;
    }
    for (auto i = a->parts.crbegin(); i != a->parts.crend(); ++i) {
        if (!i->visible)
            continue;
        auto q = integer(wb::partMatrix(*i).inverted().map(p + QVector3D(.5, .5, .5)));
        wb::StructurePart evaluated;
        QString error;
        if (!wb::evaluateModifiers(*i, evaluated, error))
            continue;
        for (auto &b : evaluated.blocks)
            if (b.x == q.x() && b.y == q.y() && b.z == q.z()) {
                select(i->subtract ? QString() : i->id, toggle);
                return;
            }
    }
    if (!toggle)
        select({});
}
void StructureEditor::selectCells(const std::vector<QVector3D> &points, bool toggle) {
    auto a = asset();
    if (!a)
        return;
    if (points.size() > 65536) {
        fail("单次方块选区最多65536格，请分区编辑");
        return;
    }
    using Key = std::tuple<int, int, int>;
    std::set<Key> wanted;
    for (auto p : points)
        wanted.insert({qRound(p.x() - a->modelOrigin.x()), qRound(p.y() - a->modelOrigin.y()),
                       qRound(p.z() - a->modelOrigin.z())});
    for (auto &b : a->blocks)
        if (wanted.contains({b.x, b.y, b.z})) {
            wb::BlockState state;
            QString error;
            if (wb::parseCreationBlock(b.state, state, error))
                if (auto offset = wb::pairedOffset(state))
                    wanted.insert({b.x + int(offset->x()), b.y + int(offset->y()), b.z + int(offset->z())});
        }
    if (!toggle)
        m_cells.clear();
    m_selected.clear();
    std::map<Key, wb::StructureBlock> selected;
    for (auto &b : m_cells)
        selected[{b.x, b.y, b.z}] = b;
    for (auto b : a->blocks)
        if (wanted.contains({b.x, b.y, b.z})) {
            b.x += int(a->modelOrigin.x());
            b.y += int(a->modelOrigin.y());
            b.z += int(a->modelOrigin.z());
            Key key{b.x, b.y, b.z};
            if (toggle && selected.contains(key))
                selected.erase(key);
            else
                selected[key] = b;
        }
    m_cells.clear();
    for (auto &[key, b] : selected)
        m_cells.push_back(b);
    m_tool = "select";
    m_boxes.clear();
    m_activeBox.clear();
    ++m_revision;
    emit changed();
    emit previewChanged();
}
void StructureEditor::clearSelectionBoxes() {
    if (m_gesture || (m_boxes.empty() && m_cells.empty() && m_selected.empty()))
        return;
    pushHistory();
    m_boxes.clear();
    m_activeBox.clear();
    m_cells.clear();
    m_selected.clear();
    ++m_revision;
    emit changed();
    emit previewChanged();
}
void StructureEditor::selectParts(const QStringList &ids, bool append) {
    if (m_gesture)
        return;
    m_boxes.clear();
    m_activeBox.clear();
    m_cells.clear();
    if (!append)
        m_selected.clear();
    for (const auto &id : ids)
        if (!m_selected.contains(id))
            m_selected.append(id);
    ++m_revision;
    emit changed();
    emit previewChanged();
}
bool StructureEditor::selectionBox(const QString &action, const QVariantMap &data) {
    if (!asset() || m_gesture)
        return false;
    if (action == "clear") {
        clearSelectionBoxes();
        return true;
    }
    auto boxes = m_boxes;
    QString active = data.value("id", m_activeBox).toString();
    if (action == "select") {
        if (std::none_of(boxes.begin(), boxes.end(), [&](const auto &box) { return box.id == active; }))
            return fail("选框不存在");
        m_activeBox = active;
        ++m_revision;
        emit changed();
        emit previewChanged();
        return true;
    }
    if (action == "add") {
        if (boxes.size() >= 128)
            return fail("最多保留128个选择框");
        active = fresh();
        boxes.push_back({active, {}, {1, 1, 1}});
    } else if (action != "update" && action != "remove")
        return fail("未知选框操作");
    auto target = std::find_if(boxes.begin(), boxes.end(), [&](const auto &box) { return box.id == active; });
    if (target == boxes.end())
        return fail("选框不存在");
    if (action == "remove") {
        boxes.erase(target);
        active = boxes.empty() ? QString() : boxes.back().id;
    } else {
        for (const auto &key : {"position", "size"})
            if (data.contains(key)) {
                auto values = QJsonArray::fromVariantList(data[key].toList());
                if (values.size() != 3)
                    return fail("选框坐标需要三个整数");
                QVector3D value;
                for (int k = 0; k < 3; ++k) {
                    auto n = values[k].toDouble(1e20);
                    if (!std::isfinite(n) || n != std::floor(n) || std::abs(n) > 4096 ||
                        (QString(key) == "size" && (n < 1 || n > 512)))
                        return fail("选框位置须为整数，尺寸为1至512格");
                    value[k] = float(n);
                }
                if (QString(key) == "position")
                    target->position = value;
                else
                    target->size = value;
            }
        if (data.contains("axis")) {
            auto axisValue = QJsonValue::fromVariant(data["axis"]).toDouble(-1);
            int axis = std::isfinite(axisValue) && axisValue >= 0 && axisValue <= 2 ? int(axisValue) : -1;
            auto n = QJsonValue::fromVariant(data["value"]).toDouble(1e20);
            bool size = data["field"] == "size";
            if (!std::isfinite(axisValue) || axisValue != axis || (!size && data["field"] != "position") ||
                axis < 0 || axis > 2 || !std::isfinite(n) || n != std::floor(n) || std::abs(n) > 4096 ||
                (size && (n < 1 || n > 512)))
                return fail("选框参数超出范围");
            (size ? target->size : target->position)[axis] = float(n);
        }
    }
    std::vector<wb::StructureBlock> cells;
    const auto a = asset();
    for (auto block : a->blocks) {
        QVector3D point = QVector3D(block.x, block.y, block.z) + a->modelOrigin;
        bool inside = false;
        for (const auto &box : boxes)
            if (point.x() >= box.position.x() && point.y() >= box.position.y() &&
                point.z() >= box.position.z() && point.x() < box.position.x() + box.size.x() &&
                point.y() < box.position.y() + box.size.y() && point.z() < box.position.z() + box.size.z()) {
                inside = true;
                break;
            }
        if (!inside)
            continue;
        if (cells.size() >= 65536)
            return fail("选框并集超过65536个方块，请缩小范围");
        block.x = qRound(point.x());
        block.y = qRound(point.y());
        block.z = qRound(point.z());
        cells.push_back(block);
    }
    if (boxes == m_boxes)
        return true;
    if (!m_boxGesture)
        pushHistory();
    m_boxes = std::move(boxes);
    m_activeBox = active;
    m_cells = std::move(cells);
    m_selected.clear();
    ++m_revision;
    emit changed();
    emit previewChanged();
    return true;
}
bool StructureEditor::editBlock(QVector3D point, bool remove) {
    auto d = draft();
    if (!d || m_gesture || m_owner->commandBusy())
        return false;
    auto local = integer(point - worldOffset());
    if (remove) {
        const auto relative = local - d->current.asset.modelOrigin;
        if (std::none_of(d->current.asset.blocks.begin(), d->current.asset.blocks.end(), [&](const auto &b) {
                return b.x == relative.x() && b.y == relative.y() && b.z == relative.z();
            }))
            return false;
    }
    auto next = d->current;
    wb::StructurePart part;
    QString error;
    if (!wb::shapePart("block", {1, 1, 1},
                       remove ? QString("minecraft:stone") : m_options["state"].toString(), false, 1, part,
                       error))
        return fail(error);
    part.name = remove ? "敲除方块" : "放置方块";
    part.position = local;
    part.subtract = remove;
    part.editOperation = true;
    auto soundState = m_options["state"].toString();
    if (remove) {
        auto relative = local - d->current.asset.modelOrigin;
        for (auto &b : d->current.asset.blocks)
            if (b.x == relative.x() && b.y == relative.y() && b.z == relative.z()) {
                soundState = b.state;
                break;
            }
    }
    const auto owner = next.asset.parts.empty() ? QString() : next.asset.parts.front().id;
    if (!remove && !next.asset.parts.empty() && !next.asset.parts.front().visible)
        return fail("请先显示初始部件，再添加方块");
    next.asset.parts.push_back(part);
    if (!apply(std::move(next), true, owner))
        return false;
    if (m_options["sound"].toBool())
        m_audio.play(m_owner->resourceSources(), soundState, remove);
    return true;
}
QString StructureEditor::extractCells(Snapshot &snapshot, bool remove, bool copy) {
    if (m_cells.empty())
        return {};
    if (remove) {
        wb::StructurePart mask;
        mask.id = fresh();
        mask.name = "选区移除";
        mask.subtract = true;
        mask.editOperation = true;
        for (auto b : m_cells)
            mask.blocks.push_back(b);
        snapshot.asset.parts.push_back(mask);
    }
    if (copy) {
        wb::StructurePart p;
        p.id = m_selectionPart;
        p.name = "选区部件";
        p.editOperation = true;
        QVector3D lo(1e9, 1e9, 1e9);
        for (auto &b : m_cells) {
            lo.setX(std::min(lo.x(), float(b.x)));
            lo.setY(std::min(lo.y(), float(b.y)));
            lo.setZ(std::min(lo.z(), float(b.z)));
        }
        p.position = lo;
        for (auto b : m_cells) {
            b.x -= int(lo.x());
            b.y -= int(lo.y());
            b.z -= int(lo.z());
            p.blocks.push_back(b);
        }
        // A gesture needs one stable temporary identity; permanent extractions get unique IDs.
        if (!m_gesture)
            p.id = fresh();
        snapshot.asset.parts.push_back(p);
        return p.id;
    }
    return {};
}
void StructureEditor::beginGesture() {
    if (auto d = draft(); d && !m_gesture) {
        m_gestureHistory = history();
        m_gesture = d->current;
        m_gestureEvaluated = false;
        m_selectionPart = fresh();
        invalidate();
        emit changed();
        emit m_owner->placementChanged();
    }
}
void StructureEditor::endGesture(bool cancel) {
    auto d = draft();
    if (!d || !m_gesture)
        return;
    auto before = m_gestureHistory.value_or(history());
    before.snapshot = *m_gesture;
    auto candidate = d->current;
    auto selectedAfter = m_selected;
    const bool evaluated = m_gestureEvaluated;
    const bool pivotOnly = m_tool == "pivot";
    bool previewBuilt = false;
    m_gesture.reset();
    m_gestureHistory.reset();
    m_drawing = false;
    d->current = before.snapshot;
    m_boxes = before.boxes;
    m_activeBox = before.activeBox;
    m_cells = before.cells;
    m_selected = before.selected;
    emit m_owner->placementChanged();
    if (!cancel && candidate != before.snapshot) {
        if (apply(std::move(candidate), !evaluated && !pivotOnly)) {
            previewBuilt = !evaluated && !pivotOnly;
            m_cells.clear();
            m_selected = selectedAfter;
            m_selected.removeIf([&](const QString &id) {
                return std::none_of(d->current.asset.parts.begin(), d->current.asset.parts.end(),
                                    [&](const auto &p) { return p.id == id; }) &&
                       std::none_of(d->current.markers.begin(), d->current.markers.end(),
                                    [&](const auto &m) { return m.id == id; });
            });
        }
    }
    invalidate();
    if (!cancel && !previewBuilt && !pivotOnly)
        preview();
    emit changed();
    emit previewChanged();
}
QVector3D StructureEditor::editingPivot() const {
    auto a = asset();
    if (!a)
        return {};
    for (const auto &p : a->parts)
        if (m_selected.contains(p.id))
            return wb::partMatrix(p).map(wb::partPivot(p));
    return a->pivot + a->modelOrigin;
}
bool StructureEditor::transform(QVector3D &position, QVector3D &rotation, QVector3D &scale) const {
    auto d = draft();
    if (!d)
        return false;
    rotation = {};
    scale = {1, 1, 1};
    if (m_tool == "pivot") {
        position = editingPivot() + worldOffset();
        return true;
    }
    if (m_gesture && !m_cells.empty())
        for (auto &p : d->current.asset.parts)
            if (p.id == m_selectionPart) {
                position = p.position + worldOffset();
                rotation = p.rotation;
                scale = p.scale;
                return true;
            }
    if (!m_cells.empty()) {
        QVector3D lo(1e9, 1e9, 1e9), hi(-1e9, -1e9, -1e9);
        for (auto &b : m_cells) {
            QVector3D p(b.x, b.y, b.z);
            for (int k = 0; k < 3; ++k) {
                lo[k] = std::min(lo[k], p[k]);
                hi[k] = std::max(hi[k], p[k] + 1);
            }
        }
        position = lo + worldOffset();
        return true;
    }
    if (m_selected.empty())
        return false;
    if (m_tool == "opening")
        for (auto &m : d->current.markers)
            if (m.id == m_selected.front()) {
                position = (m.position + m.end) * .5f + QVector3D(.5, .5, .5) + d->current.asset.modelOrigin +
                           worldOffset();
                rotation = m.rotation;
                scale = m.end - m.position + QVector3D(1, 1, 1);
                return true;
            }
    for (auto &p : d->current.asset.parts)
        if (p.id == m_selected.front() && p.visible) {
            position = wb::partMatrix(p).map(wb::partPivot(p)) + worldOffset();
            rotation = p.rotation;
            scale = p.scale;
            return true;
        }
    return false;
}
void StructureEditor::previewTransform(const QVariantMap &delta) {
    auto d = draft();
    if (!d || !m_gesture)
        return;
    d->current = *m_gesture;
    m_gestureEvaluated = false;
    if (!m_cells.empty() && m_tool == "select")
        m_selected = {extractCells(d->current, true, true)};
    QVector3D move;
    for (int k = 0; k < 3; ++k)
        move[k] = float(std::round(delta.value(QStringList{"x", "y", "z"}[k], 0).toDouble()));
    if (m_tool == "pivot") {
        bool part = false;
        for (auto &p : d->current.asset.parts)
            if (m_selected.contains(p.id)) {
                p.pivot = wb::partPivot(p) + wb::partMatrix(p).inverted().mapVector(move);
                p.customPivot = true;
                part = true;
            }
        if (!part)
            d->current.asset.pivot += move;
    } else if (m_tool == "opening") {
        for (auto &m : d->current.markers)
            if (m_selected.contains(m.id)) {
                auto size = m.end - m.position + QVector3D(1, 1, 1);
                m.position += move;
                for (int k = 0; k < 3; ++k) {
                    size[k] = std::clamp(
                        float(std::round(
                            size[k] *
                            delta.value(QStringList{"scaleX", "scaleY", "scaleZ"}[k], 1).toDouble())),
                        1.f, 512.f);
                    int step = std::clamp(m_options["rotationStep"].toInt(), 1, 90);
                    m.rotation[k] += float(
                        std::round(
                            delta.value(QStringList{"rotationX", "rotationY", "rotationZ"}[k], 0).toDouble() /
                            step) *
                        step);
                }
                m.end = m.position + size - QVector3D(1, 1, 1);
            }
    } else
        for (auto &p : d->current.asset.parts)
            if (m_selected.contains(p.id)) {
                const auto localPivot = wb::partPivot(p);
                const auto pivot = wb::partMatrix(p).map(localPivot);
                for (int k = 0; k < 3; ++k) {
                    p.rotation[k] += float(
                        std::round(
                            delta.value(QStringList{"rotationX", "rotationY", "rotationZ"}[k], 0).toDouble() /
                            90) *
                        90);
                    p.rotation[k] = std::remainder(p.rotation[k], 360.f);
                    float sign = p.scale[k] < 0 ? -1 : 1;
                    p.scale[k] =
                        sign *
                        std::clamp(
                            float(std::round(
                                std::abs(p.scale[k]) *
                                delta.value(QStringList{"scaleX", "scaleY", "scaleZ"}[k], 1).toDouble())),
                            1.f, 16.f);
                }
                // Preserve the same part pivot under the new linear transform.
                p.position += pivot + move - wb::partMatrix(p).map(localPivot);
                for (int k = 0; k < 3; ++k)
                    p.position[k] = std::round(p.position[k]);
            }
    ++m_revision;
    emit changed();
    emit previewChanged();
}
StructureEditor::History StructureEditor::history() const {
    return {draft() ? draft()->current : Snapshot{}, m_boxes, m_activeBox, m_cells, m_selected};
}
void StructureEditor::pushHistory() {
    auto d = draft();
    if (!d)
        return;
    d->undo.push_back(history());
    d->redo.clear();
    size_t bytes = 0;
    auto size = [](const History &h) {
        size_t n = h.snapshot.asset.blocks.size() * sizeof(wb::StructureBlock) +
                   h.cells.size() * sizeof(wb::StructureBlock);
        for (auto &p : h.snapshot.asset.parts)
            n += p.blocks.size() * sizeof(wb::StructureBlock) +
                 p.entities.size() * sizeof(wb::StructureEntity) + p.shapeVertices.size() * sizeof(QVector3D);
        return n;
    };
    for (auto &h : d->undo)
        bytes += size(h);
    while (d->undo.size() > 1 && (d->undo.size() > 128 || bytes > 256 * 1024 * 1024)) {
        bytes -= size(d->undo.front());
        d->undo.erase(d->undo.begin());
    }
}
void StructureEditor::restoreHistory(const History &h) {
    auto d = draft();
    if (!d)
        return;
    bool geometry = d->current != h.snapshot;
    d->current = h.snapshot;
    m_boxes = h.boxes;
    m_activeBox = h.activeBox;
    m_cells = h.cells;
    m_selected = h.selected;
    m_selected.removeIf([&](const QString &id) {
        return std::none_of(d->current.asset.parts.begin(), d->current.asset.parts.end(),
                            [&](const auto &p) { return p.id == id; }) &&
               std::none_of(d->current.markers.begin(), d->current.markers.end(),
                            [&](const auto &m) { return m.id == id; });
    });
    if (geometry) {
        invalidate();
        preview();
    } else
        ++m_revision;
    emit changed();
    emit previewChanged();
}
void StructureEditor::beginBoxGesture() {
    if (!gestureActive()) {
        m_boxGesture = history();
        emit m_owner->placementChanged();
    }
}
void StructureEditor::endBoxGesture(bool cancel) {
    if (!m_boxGesture)
        return;
    auto before = *m_boxGesture;
    m_boxGesture.reset();
    if (cancel)
        restoreHistory(before);
    else if (before.boxes != m_boxes) {
        auto after = history();
        restoreHistory(before);
        pushHistory();
        restoreHistory(after);
    }
    emit m_owner->placementChanged();
}
bool StructureEditor::resizePart(const QString &id, QVector3D position, QVector3D size) {
    auto d = draft();
    if (!d)
        return false;
    auto next = m_gesture ? *m_gesture : d->current;
    auto p =
        std::find_if(next.asset.parts.begin(), next.asset.parts.end(), [&](auto &p) { return p.id == id; });
    if (p == next.asset.parts.end())
        return fail("部件不存在");
    QString error;
    if (!wb::resizeModelPart(*p, position, size, error))
        return fail(error);
    return apply(std::move(next));
}
void StructureEditor::undo() {
    auto d = draft();
    if (!d || d->undo.empty() || gestureActive())
        return;
    auto before = d->undo.back();
    d->undo.pop_back();
    d->redo.push_back(history());
    restoreHistory(before);
}
void StructureEditor::redo() {
    auto d = draft();
    if (!d || d->redo.empty() || gestureActive())
        return;
    auto after = d->redo.back();
    d->redo.pop_back();
    d->undo.push_back(history());
    restoreHistory(after);
}
bool StructureEditor::command(const QString &action, const QVariantMap &data) try {
    auto d = draft();
    if (!d)
        return false;
    if (action == "selectionBox")
        return selectionBox(data.value("action", "add").toString(), data);
    if (action == "clearSelection") {
        clearSelectionBoxes();
        return true;
    }
    auto next = d->current;
    auto &a = next.asset;
    for (const auto &key : {"position", "size", "rotation", "scale", "offset"})
        if (data.contains(key)) {
            auto values = QJsonArray::fromVariantList(data[key].toList());
            if (values.size() != 3)
                return fail("坐标、尺寸和变换必须包含三个数字");
            for (auto v : values)
                if (!v.isDouble() || !std::isfinite(v.toDouble()) || std::abs(v.toDouble()) > 1e6)
                    return fail("坐标、尺寸和变换必须是有限数字");
        }
    if (data.contains("vertices")) {
        auto vertices = QJsonValue::fromVariant(data["vertices"]);
        if (!vertices.isArray() || vertices.toArray().size() > 4096)
            return fail("形状控制点列表无效");
        for (auto value : vertices.toArray()) {
            if (!value.isArray() || value.toArray().size() != 3)
                return fail("形状控制点必须包含三个数字");
            for (auto n : value.toArray())
                if (!n.isDouble() || !std::isfinite(n.toDouble()) || std::abs(n.toDouble()) > 4096)
                    return fail("形状控制点必须是范围内的有限数字");
        }
    }
    if (action == "resize")
        return resizePart(data.value("id", m_selected.value(0)).toString(), vector(data["position"]),
                          vector(data["size"]));
    QString error;
    QString id = data.value("id", m_selected.value(0)).toString();
    auto editSelection = m_selected;
    auto chosen = [&](const QString &v) { return data.contains("id") ? v == id : editSelection.contains(v); };
    if (QStringList{"remove", "rename", "visible", "transform", "copy", "array", "mirror", "merge",
                    "material", "openingTransform"}
            .contains(action) &&
        m_cells.empty() &&
        std::none_of(a.parts.begin(), a.parts.end(), [&](auto &p) { return chosen(p.id); }) &&
        std::none_of(next.markers.begin(), next.markers.end(), [&](auto &m) { return chosen(m.id); }))
        return fail("请先选择有效的部件、方块或开口");
    if (action == "settings") {
        if (data.contains("category")) {
            a.category = data["category"].toString();
            if (a.category == "open" && a.placement == "cave")
                a.placement = "place";
        }
        if (data.contains("placement"))
            a.placement = data["placement"].toString();
        if (data.contains("groundBlend"))
            a.groundBlend = data["groundBlend"].toInt();
        return apply(std::move(next), false);
    } else if (action == "modifier") {
        auto it = std::find_if(a.parts.begin(), a.parts.end(), [&](const auto &p) { return p.id == id; });
        if (it == a.parts.end())
            return fail("请先选择部件");
        auto op = data.value("operation").toString();
        if (op == "add") {
            wb::StructureModifier m;
            m.id = fresh();
            it->modifiers.push_back(m);
        } else {
            auto &mods = it->modifiers;
            auto at = std::find_if(mods.begin(), mods.end(), [&](const auto &m) {
                return m.id == data.value("modifierId").toString();
            });
            if (at == mods.end())
                return fail("修改器不存在");
            auto index = size_t(at - mods.begin());
            if (op == "remove")
                mods.erase(at);
            else if (op == "move") {
                int destination = int(index) + data.value("direction").toInt();
                if (destination < 0 || destination >= int(mods.size()))
                    return fail("修改器顺序超限");
                std::swap(mods[index], mods[destination]);
            } else if (op == "apply") {
                auto source = *it;
                source.modifiers.resize(index + 1);
                source.modifiers.back().enabled = true;
                wb::StructurePart baked;
                if (!wb::evaluateModifiers(source, baked, error))
                    return fail(error);
                baked.modifiers.assign(mods.begin() + index + 1, mods.end());
                baked.shape.clear();
                baked.shapeVertices.clear();
                *it = std::move(baked);
            } else if (op == "update") {
                auto json = at->toJson();
                for (auto key :
                     {"enabled", "count", "relative", "constant", "relativeOffset", "constantOffset"})
                    if (data.contains(key))
                        json[key] = QJsonValue::fromVariant(data[key]);
                wb::StructureModifier m;
                if (!wb::StructureModifier::fromJson(json, m, error))
                    return fail(error);
                *at = m;
            } else
                return fail("修改器操作无效");
        }
        return apply(std::move(next));
    } else if (action == "shapeParameters" || action == "shapeVertices" || action == "shapeRecipe") {
        auto id = data.value("id", m_selected.value(0)).toString();
        auto it = std::find_if(a.parts.begin(), a.parts.end(), [&](const auto &p) { return p.id == id; });
        if (it == a.parts.end() || it->shape.isEmpty())
            return fail("该部件没有可编辑的形状配方");
        if (action == "shapeRecipe") {
            it->shapeSize = vector(data["size"], it->shapeSize);
            it->position = vector(data["position"], it->position);
            it->shapeVertices.clear();
            for (auto v : data["vertices"].toList())
                it->shapeVertices.push_back(vector(v));
        } else if (action == "shapeParameters") {
            if (data.contains("sides")) {
                it->shapeSides = data["sides"].toInt();
                it->shapeVertices.clear();
            }
            if (data.contains("stepDepth")) {
                it->shapeStepDepth = data["stepDepth"].toInt();
                it->shapeVertices.clear();
            }
        } else {
            auto vertices = data["vertices"].toList();
            if (vertices.size() != int(wb::shapeSurface(*it).vertices.size()))
                return fail("形状控制点数量不匹配");
            it->shapeVertices.clear();
            for (auto v : vertices) {
                if (v.toList().size() != 3)
                    return fail("形状控制点无效");
                it->shapeVertices.push_back(vector(v));
            }
        }
        if (!wb::regenerateShape(*it, error))
            return fail(error);
        return apply(std::move(next));
    } else if (action == "shape" || action == "blockShape") {
        const bool blockEdit = action == "blockShape";
        wb::StructurePart p;
        auto shape = data.value("shape", m_options[blockEdit ? "blockShape" : "shape"]).toString();
        if (!wb::shapePart(shape, vector(data.value("size"), {4, 4, 4}),
                           data.value("state", m_options["state"]).toString(),
                           data.value("hollow", m_options["hollow"]).toBool(),
                           data.value("thickness", m_options["thickness"]).toInt(), p, error,
                           data.value("sides", m_options["sides"]).toInt()))
            return fail(error);
        p.shapeFrame = data.value("frame", m_options["frame"]).toBool();
        p.shapeStepDepth = data.value("stepDepth", m_options["stepDepth"]).toInt();
        if (data.contains("vertices")) {
            p.shapeSize = vector(data["size"]);
            for (auto v : data["vertices"].toList()) {
                if (v.toList().size() != 3)
                    return fail("形状控制点无效");
                p.shapeVertices.push_back(vector(v));
            }
        }
        if ((p.shapeFrame || !p.shapeVertices.empty() || p.shape == "stairs") &&
            !wb::regenerateShape(p, error))
            return fail(error);
        p.position = integer(vector(data.value("position")));
        p.pivot = wb::partPivot(p);
        p.customPivot = true;
        p.subtract = data.value("subtract", m_options["subtract"]).toBool();
        const bool replace = data.value("replace", m_options["replace"]).toBool();
        if (replace && p.subtract)
            return fail("替换与减去不能同时开启");
        if (replace) {
            std::set<std::tuple<int, int, int>> occupied;
            for (auto &b : a.blocks)
                occupied.insert({b.x + qRound(a.modelOrigin.x()), b.y + qRound(a.modelOrigin.y()),
                                 b.z + qRound(a.modelOrigin.z())});
            wb::SharedValues<wb::StructureBlock> clipped;
            for (auto b : p.blocks)
                if (occupied.contains({b.x + qRound(p.position.x()), b.y + qRound(p.position.y()),
                                       b.z + qRound(p.position.z())}))
                    clipped.push_back(b);
            if (clipped.empty())
                return true;
            p.blocks = std::move(clipped);
        }
        p.editOperation = blockEdit || p.subtract || replace;
        p.name = data.value("name", QMap<QString, QString>{{"cuboid", "长方体"},
                                                           {"cylinder", "圆柱"},
                                                           {"ellipsoid", "球 / 椭球"},
                                                           {"slope", "斜坡"},
                                                           {"stairs", "楼梯"},
                                                           {"block", "方块"},
                                                           {"cone", "圆锥"},
                                                           {"pyramid", "棱锥"},
                                                           {"polygon", "多边形柱"},
                                                           {"verticalSlope", "竖直斜面"},
                                                           {"dome", "穹顶"},
                                                           {"wall", "墙"},
                                                           {"floor", "平面"}}
                                        .value(shape))
                     .toString();
        const QString initialPart = blockEdit && !a.parts.empty() ? a.parts.front().id : QString();
        if (blockEdit && !p.subtract && !replace && !a.parts.empty() && !a.parts.front().visible)
            return fail("请先显示初始部件，再添加方块");
        a.parts.push_back(p);
        if (!apply(std::move(next), true, initialPart))
            return false;
        if (!p.editOperation)
            m_selected = {p.id};
        ++m_revision;
        emit changed();
        emit previewChanged();
        return true;
    } else if (action == "extract") {
        if (m_cells.empty())
            return fail("请先选择方块");
        editSelection = {extractCells(next, true, true)};
    } else if (action == "push") {
        if (m_cells.empty())
            return fail("请先选择一个面或方块区域");
        int distance = data.value("distance", m_options["pushDistance"]).toInt();
        if (distance == 0 || std::abs(int64_t(distance)) > 128 ||
            m_cells.size() * size_t(std::abs(distance)) > wb::ModelBlockLimit)
            return fail("推拉距离或方块数量超出预算");
        wb::StructurePart p;
        p.id = fresh();
        p.name = distance > 0 ? "面拉伸" : "面压入";
        p.editOperation = true;
        p.subtract = distance < 0;
        for (auto &b : m_cells)
            for (int n = distance > 0 ? 1 : 0; n < (distance > 0 ? distance + 1 : -distance); ++n) {
                auto q = QVector3D(b.x, b.y, b.z) + m_normal * (distance > 0 ? n : -n);
                auto cell = b;
                cell.x = int(q.x());
                cell.y = int(q.y());
                cell.z = int(q.z());
                p.blocks.push_back(cell);
            }
        a.parts.push_back(p);
    } else if (action == "remove") {
        if (!m_cells.empty()) {
            extractCells(next, true, false);
            if (!apply(std::move(next)))
                return false;
            m_cells.clear();
            return true;
        }
        std::erase_if(a.parts, [&](auto &p) { return chosen(p.id); });
        std::erase_if(next.markers, [&](auto &m) { return chosen(m.id); });
    } else if (action == "rename") {
        QString name = data["name"].toString().trimmed();
        if (name.isEmpty() || name.size() > 128)
            return fail("名称须为1至128个字符");
        for (auto &p : a.parts)
            if (chosen(p.id))
                p.name = name;
        for (auto &m : next.markers)
            if (chosen(m.id))
                m.name = name;
    } else if (action == "visible") {
        for (auto &p : a.parts)
            if (chosen(p.id))
                p.visible = data["visible"].toBool();
        for (auto &m : next.markers)
            if (chosen(m.id))
                m.enabled = data["visible"].toBool();
    } else if (action == "transform") {
        if (!m_cells.empty())
            editSelection = {extractCells(next, true, true)};
        for (auto &p : a.parts)
            if (chosen(p.id)) {
                auto localPivot = wb::partPivot(p);
                auto pivot = wb::partMatrix(p).map(localPivot);
                auto oldPosition = p.position;
                if (data.contains("position"))
                    p.position = vector(data["position"]);
                if (data.contains("rotation"))
                    p.rotation = vector(data["rotation"]);
                if (data.contains("scale"))
                    p.scale = vector(data["scale"]);
                if (data.contains("rotation") || data.contains("scale")) {
                    auto requestedMove = p.position - oldPosition;
                    p.position += pivot + requestedMove - wb::partMatrix(p).map(localPivot);
                    for (int k = 0; k < 3; ++k)
                        p.position[k] = std::round(p.position[k]);
                }
            }
    } else if (action == "copy" || action == "array") {
        if (!m_cells.empty())
            editSelection = {extractCells(next, false, true)};
        int count = action == "copy" ? 2 : data.value("count", m_options["count"]).toInt();
        if (count < 2 || count > 128)
            return fail("阵列数量为2至128");
        auto source = a.parts;
        if (!m_cells.empty()) {
            source = {a.parts.back()};
            a.parts.pop_back();
        }
        auto markers = next.markers;
        auto offset = vector(data.value("offset"), {m_options["spacing"].toFloat(), 0, 0});
        for (int i = 1; i < count; ++i) {
            for (auto p : source)
                if (chosen(p.id)) {
                    p.id = fresh();
                    p.name += " 副本";
                    p.position += offset * i;
                    a.parts.push_back(p);
                }
            for (auto m : markers)
                if (chosen(m.id)) {
                    m.id = fresh();
                    m.name += " 副本";
                    m.position += offset * i;
                    m.end += offset * i;
                    next.markers.push_back(m);
                }
        }
    } else if (action == "mirror") {
        if (!m_cells.empty())
            editSelection = {extractCells(next, true, true)};
        int axis = data.value("axis", 0).toInt();
        if (axis != 0 && axis != 2)
            return fail("镜像轴为X或Z");
        for (auto &p : a.parts)
            if (chosen(p.id)) {
                auto localPivot = wb::partPivot(p);
                auto pivot = wb::partMatrix(p).map(localPivot);
                p.scale[axis] *= -1;
                p.position += pivot - wb::partMatrix(p).map(localPivot);
                for (int k = 0; k < 3; ++k)
                    p.position[k] = std::round(p.position[k]);
            }
    } else if (action == "merge") {
        wb::StructureAsset merged = a;
        merged.parts.clear();
        int count = 0;
        // Boolean part order must remain intact; reject a non-contiguous selection.
        bool ended = false, started = false;
        for (auto &p : a.parts) {
            if (chosen(p.id)) {
                if (ended)
                    return fail("请合并大纲中连续的部件，以保持加减运算顺序");
                started = true;
                merged.parts.push_back(p);
                ++count;
            } else if (started)
                ended = true;
        }
        if (count < 2)
            return fail("请至少选择两个相邻部件");
        if (!chosen(a.parts.front().id) &&
            std::any_of(merged.parts.begin(), merged.parts.end(), [](auto &p) { return p.subtract; }))
            return fail("包含减去操作时，请同时选中它之前的所有部件，避免合并改变挖空结果");
        if (merged.parts.front().subtract)
            return fail("减去部件需要与前面的实体部件一起合并");
        if (!wb::composeParts(merged, error))
            return fail(error);
        wb::StructurePart p;
        p.id = fresh();
        p.name = "合并部件";
        p.position = merged.modelOrigin;
        p.blocks = merged.blocks;
        p.entities = merged.entities;
        auto at = std::find_if(a.parts.begin(), a.parts.end(), [&](auto &v) { return chosen(v.id); });
        auto index = size_t(at - a.parts.begin());
        std::erase_if(a.parts, [&](auto &v) { return chosen(v.id); });
        a.parts.insert(a.parts.begin() + index, p);
        if (!apply(std::move(next)))
            return false;
        m_selected = {p.id};
        ++m_revision;
        emit changed();
        emit previewChanged();
        return true;
    } else if (action == "material") {
        if (!m_cells.empty())
            editSelection = {extractCells(next, false, true)};
        wb::BlockState material;
        QString state = data.value("state", m_options["state"]).toString();
        if (!wb::parseCreationBlock(state, material, error))
            return fail(error);
        if (wb::pairedOffset(material))
            return fail("不能将选区批量替换为需要配对的门或床");
        for (auto &p : a.parts)
            if (chosen(p.id)) {
                wb::SharedValues<wb::StructureBlock> blocks;
                for (auto b : p.blocks) {
                    b.state = state;
                    b.nbt.clear();
                    blocks.push_back(b);
                }
                p.blocks = blocks;
            }
    } else if (action == "pivot") {
        QVector3D point;
        if (data.contains("position"))
            point = vector(data["position"]);
        else {
            QVector3D lo = a.modelOrigin, hi = lo + QVector3D(a.width, a.height, a.depth);
            if (data["mode"].toString() == "selection") {
                bool first = true;
                for (auto &p : a.parts)
                    if (chosen(p.id)) {
                        auto b = wb::partBounds(p);
                        for (int k = 0; k < 3; ++k) {
                            lo[k] = first ? b.first[k] : std::min(lo[k], b.first[k]);
                            hi[k] = first ? b.second[k] : std::max(hi[k], b.second[k]);
                        }
                        first = false;
                    }
            }
            point = integer((lo + hi) * .5f);
            if (data["mode"].toString() == "bottom")
                point.setY(lo.y());
        }
        bool part = false;
        if (data.value("target").toString() != "asset")
            for (auto &p : a.parts)
                if (chosen(p.id)) {
                    p.pivot = wb::partMatrix(p).inverted().map(point);
                    p.customPivot = true;
                    part = true;
                }
        if (!part)
            a.pivot = point - a.modelOrigin;
    } else if (action == "opening" || action == "inside") {
        wb::CaveMarker m;
        m.id = fresh();
        m.assetId = a.id;
        m.kind = action == "inside" ? "interior" : "portal";
        m.name = action == "inside" ? "内部确认点" : "开口 " + QString::number(next.markers.size() + 1);
        m.position =
            integer(vector(data.value("position"), a.modelOrigin + QVector3D(a.width / 2, 1, a.depth / 2))) -
            a.modelOrigin;
        m.end = m.position + (action == "inside" ? QVector3D() : QVector3D(1, 2, 0));
        next.markers.push_back(m);
        if (!apply(std::move(next), false))
            return false;
        m_tool = action == "inside" ? "inside" : "opening";
        select(m.id);
        return true;
    } else if (action == "openingTransform") {
        for (auto &m : next.markers)
            if (chosen(m.id)) {
                auto size = vector(data.value("size"), m.end - m.position + QVector3D(1, 1, 1));
                if (data.contains("position"))
                    m.position = vector(data["position"]) - a.modelOrigin;
                m.end = m.position + size - QVector3D(1, 1, 1);
                if (data.contains("rotation"))
                    m.rotation = vector(data["rotation"]);
            }
    } else
        return fail("未知建筑编辑操作");
    bool ok = apply(std::move(next), action != "pivot" && action != "openingTransform");
    if (ok && !m_gesture) {
        m_cells.clear();
        ++m_revision;
        emit changed();
        emit previewChanged();
    }
    return ok;
} catch (const std::exception &e) {
    return fail(QString::fromUtf8(e.what()));
}
void StructureEditor::drawBegin(QVector3D point, bool subtract) {
    if (m_tool != "shape" && m_tool != "block")
        return;
    beginGesture();
    if (!m_gesture)
        return;
    m_drawing = true;
    m_drawHeight = 1;
    m_drawStart = m_drawCurrent = integer(point - worldOffset());
    setDrawOperation(subtract);
    drawMove(point);
}
void StructureEditor::setDrawOperation(bool subtract) {
    m_drawSubtract = m_tool == "block" ? subtract : m_options["subtract"].toBool();
    m_drawReplace = !m_drawSubtract && m_options["replace"].toBool();
    emit previewChanged();
}
void StructureEditor::drawMove(QVector3D point) {
    if (!m_drawing)
        return;
    m_drawCurrent = integer(point - worldOffset());
    if (m_drawConstrained) {
        auto delta = m_drawCurrent - m_drawStart;
        float side = std::max(std::abs(delta.x()), std::abs(delta.z()));
        m_drawCurrent.setX(m_drawStart.x() + (delta.x() < 0 ? -side : side));
        m_drawCurrent.setZ(m_drawStart.z() + (delta.z() < 0 ? -side : side));
    }
    emit previewChanged();
}
void StructureEditor::setDrawHeight(int height) {
    m_drawHeight = height == 0 ? 1 : std::clamp(height, -384, 384);
    emit changed();
    emit previewChanged();
}
void StructureEditor::drawEnd(bool cancel) {
    if (!m_drawing)
        return;
    if (!cancel && (m_tool == "shape" || m_tool == "block")) {
        auto part = drawingPart();
        QVariantMap data{{"position", vec(part.position)},
                         {"size", vec(part.shapeSize)},
                         {"shape", part.shape},
                         {"subtract", m_drawSubtract},
                         {"replace", m_drawReplace}};
        if (!part.shapeVertices.empty()) {
            QVariantList points;
            for (auto v : part.shapeVertices)
                points.append(QVariant(vec(v)));
            data["vertices"] = points;
        }
        if (!command(m_tool == "block" ? "blockShape" : "shape", data))
            cancel = true;
    }
    endGesture(cancel);
}
wb::StructurePart StructureEditor::drawingPart() const {
    wb::StructurePart p;
    p.shape = m_options[m_tool == "block" ? "blockShape" : "shape"].toString();
    p.subtract = m_drawSubtract;
    p.shapeSides = m_options["sides"].toInt();
    p.shapeStepDepth = m_options["stepDepth"].toInt();
    p.shapeFrame = m_options["frame"].toBool();
    p.shapeHollow = m_options["hollow"].toBool();
    p.shapeThickness = m_options["thickness"].toInt();
    for (int k = 0; k < 3; ++k) {
        p.position[k] = std::min(m_drawStart[k], m_drawCurrent[k]);
        p.shapeSize[k] = std::abs(m_drawCurrent[k] - m_drawStart[k]) + 1;
    }
    p.shapeSize.setY(p.shape == "floor" ? 1 : std::abs(m_drawHeight));
    if (p.shape == "wall") {
        auto mesh = wb::shapeSurface(p);
        auto delta = m_drawCurrent - m_drawStart;
        delta.setY(0);
        auto dir = delta.lengthSquared() > 0 ? delta.normalized() : QVector3D(1, 0, 0);
        QVector3D normal(-dir.z(), 0, dir.x());
        auto start = m_drawStart - p.position + QVector3D(.5, 0, .5) - dir * .5f;
        for (auto v : mesh.vertices) {
            float t = v.x() / p.shapeSize.x(), side = v.z() / p.shapeSize.z() - .5f;
            auto at = start + (delta + dir) * t + normal * side;
            at.setY(v.y());
            p.shapeVertices.push_back(at);
        }
    }
    wb::snapShapeDimensions(p);
    if (m_drawHeight < 0 && p.shape != "floor") {
        // Keep the starting voxel layer fixed and extend the same recipe below it.
        // Store existing control vertices so save/reopen and subsequent edits retain direction.
        auto surface = wb::shapeSurface(p);
        for (auto &v : surface.vertices)
            v.setY(p.shapeSize.y() - v.y());
        p.shapeVertices = std::move(surface.vertices);
        p.position.setY(p.position.y() - p.shapeSize.y() + 1);
    }
    return p;
}
void StructureEditor::checkClosure() {
    auto d = draft();
    if (!d || d->current.asset.isOpen() || m_gesture)
        return;
    if (m_check.isRunning())
        return;
    m_checkId = m_id;
    m_checkRevision = m_revision;
    m_analysis = {{"status", "checking"}, {"valid", false}};
    emit changed();
    auto snapshot = d->current;
    m_check.setFuture(QtConcurrent::run([snapshot] {
        try {
            return wb::analyzeAssetCave(snapshot.asset, snapshot.markers);
        } catch (const std::exception &e) {
            wb::CaveAnalysis result;
            result.diagnostics << QString::fromUtf8(e.what());
            return result;
        }
    }));
}
bool StructureEditor::save() {
    auto d = draft();
    if (!d || m_gesture || m_owner->commandBusy() || m_owner->exportBusy())
        return false;
    if (d->path != m_owner->libraryPath())
        return fail("请切回此资产所属的素材库后保存");
    auto next = m_owner->m_world.creation;
    auto it = std::find_if(next.assets.begin(), next.assets.end(), [&](auto &a) { return a.id == m_id; });
    if (it == next.assets.end())
        return fail("源资产已不存在，草稿仍保留，请另存为");
    auto source = *it;
    wb::initializeParts(source);
    std::vector<wb::CaveMarker> sourceMarkers;
    for (auto &m : next.caveMarkers)
        if (m.assetId == m_id)
            sourceMarkers.push_back(m);
    if (source != d->saved.asset || sourceMarkers != d->saved.markers)
        return fail("资产在其他位置发生变化，已保留草稿；请另存为避免覆盖");
    QString error;
    auto saved = d->current;
    if (!wb::composeParts(saved.asset, error))
        return fail(error);
    // Changing the local origin or placement pivot must not move existing scene geometry.
    auto shift = (saved.asset.pivot + saved.asset.modelOrigin) - (it->pivot + it->modelOrigin);
    for (auto &p : next.presets)
        if (p.assetId == m_id)
            p.position += wb::placementMatrix(p).mapVector(shift);
    *it = saved.asset;
    std::erase_if(next.caveMarkers, [&](auto &m) { return m.assetId == m_id; });
    next.caveMarkers.insert(next.caveMarkers.end(), saved.markers.begin(), saved.markers.end());
    if (!m_owner->commitCreation(std::move(next), "保存建筑资产"))
        return false;
    d->current = d->saved = saved;
    emit changed();
    return true;
}
bool StructureEditor::saveAs(const QString &name) {
    auto d = draft();
    if (!d || m_gesture || m_owner->commandBusy())
        return false;
    auto snapshot = d->current;
    snapshot.asset.id = fresh();
    snapshot.asset.name = name.trimmed();
    if (snapshot.asset.name.isEmpty())
        return fail("请输入新资产名称");
    for (auto &m : snapshot.markers) {
        m.id = fresh();
        m.assetId = snapshot.asset.id;
    }
    auto next = m_owner->m_world.creation;
    next.assets.push_back(snapshot.asset);
    next.caveMarkers.insert(next.caveMarkers.end(), snapshot.markers.begin(), snapshot.markers.end());
    if (!m_owner->commitCreation(next, "建筑另存为"))
        return false;
    return open(snapshot.asset.id);
}
bool StructureEditor::saveAll() {
    auto active = m_id;
    for (auto id : m_drafts.keys())
        if (isModified(id)) {
            m_id = id;
            if (!save()) {
                m_id = active;
                return false;
            }
        }
    m_id = active;
    emit changed();
    return true;
}
void StructureEditor::discard(const QString &id) {
    if (m_id == id) {
        m_boxes.clear();
        m_activeBox.clear();
        m_gesture.reset();
        m_boxGesture.reset();
        m_drawing = false;
        m_id.clear();
        m_selected.clear();
        m_cells.clear();
    }
    m_drafts.remove(id);
    invalidate();
    emit changed();
    emit previewChanged();
}
void StructureEditor::discardAll() {
    m_boxes.clear();
    m_activeBox.clear();
    m_boxGesture.reset();
    m_gesture.reset();
    m_drawing = false;
    m_drafts.clear();
    m_id.clear();
    m_selected.clear();
    m_cells.clear();
    invalidate();
    emit changed();
    emit previewChanged();
}
