#include "Editor.h"
#include "core/SkyImage.h"

QVariantMap Editor::environmentDetails() const {
    return wb::saveEnvironment(m_world.environment).toVariantMap();
}
void Editor::beginEnvironmentEdit() {
    if (assetBusy() || m_environmentStart)
        return;
    endSeaLevelEdit();
    endTerrainEdit();
    endStroke();
    m_environmentStart = std::make_shared<const wb::Environment>(m_world.environment);
    emit changed();
}
void Editor::endEnvironmentEdit(bool cancel) {
    endSeaLevelEdit(cancel);
    if (!m_environmentStart)
        return;
    wb::Command c;
    c.label = "环境预览";
    c.environmentBefore = m_environmentStart;
    c.environmentAfter = std::make_shared<const wb::Environment>(m_world.environment);
    m_environmentStart.reset();
    if (*c.environmentBefore == *c.environmentAfter) {
        emit changed();
        return;
    }
    if (cancel) {
        m_world.apply(c, false);
        ++m_revision;
        emit changed();
    } else
        pushCommand(std::move(c));
}
bool Editor::setEnvironment(const QVariantMap &changes) {
    if (assetBusy())
        return false;
    wb::Environment next;
    QString error;
    auto normalized = changes;
    if (normalized.contains("skyTexturePath")) {
        const QUrl url(normalized.value("skyTexturePath").toString());
        if (url.isLocalFile())
            normalized["skyTexturePath"] = url.toLocalFile();
    }
    if (!wb::patchEnvironment(m_world.environment, QJsonObject::fromVariantMap(normalized), next, error)) {
        emit failure(error);
        return false;
    }
    if (changes.contains("skyTexturePath") && !next.skyTexturePath.isEmpty()) {
        QString skyError;
        if (wb::loadSkyImage(next.skyTexturePath, skyError).isNull()) {
            emit failure(skyError);
            return false;
        }
    }
    if (next == m_world.environment)
        return true;
    endSeaLevelEdit();
    endTerrainEdit();
    endStroke();
    wb::Command c;
    c.label = "环境预览";
    c.environmentBefore = std::make_shared<const wb::Environment>(m_world.environment);
    c.environmentAfter = std::make_shared<const wb::Environment>(next);
    m_world.apply(c, true);
    ++m_revision;
    if (!m_environmentStart)
        pushCommand(std::move(c));
    emit changed();
    return true;
}

void Editor::beginSeaLevelEdit() {
    if (m_seaStart || assetBusy() || exportBusy())
        return;
    endCreationParameterEdit();
    endCreationTransform();
    endTerrainEdit();
    endStroke();
    endEnvironmentEdit();
    m_seaStart = m_world.seaLevel;
    m_seaPending = m_world.seaLevel;
    emit changed();
}
bool Editor::setSeaLevel(int value) {
    if (value < wb::World::MinY || value >= wb::World::MaxY || assetBusy() || exportBusy()) {
        emit failure("海平面高度必须在 -64 到 319 之间，且当前没有资源或导出任务");
        return false;
    }
    const bool direct = !m_seaStart;
    if (direct)
        beginSeaLevelEdit();
    if (!m_seaStart)
        return false;
    m_seaPending = value;
    emit changed();
    return !direct || endSeaLevelEdit();
}
void Editor::cancelSeaLevelEdit() {
    emit seaLevelEditCancelled();
    endSeaLevelEdit(true);
}
bool Editor::endSeaLevelEdit(bool cancel) {
    if (!m_seaStart)
        return true;
    wb::Command c;
    c.label = "调整海平面";
    c.seaBefore = *m_seaStart;
    c.seaAfter = m_seaPending;
    m_seaStart.reset();
    if (cancel || c.seaBefore == c.seaAfter) {
        emit changed();
        return true;
    }
    m_world.apply(c, true);
    ++m_revision;
    if (!dirtyCommand(c)) {
        emit changed();
        return false;
    }
    pushCommand(std::move(c));
    return true;
}
