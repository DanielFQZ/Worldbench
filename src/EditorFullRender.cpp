#include "Editor.h"
#include "Viewport.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QUuid>
#include <QtConcurrent>

QVariantMap Editor::fullRender() const {
    auto info = m_fullRenderInfo;
    if (m_fullRenderControl)
        info["progress"] = m_fullRenderControl->progress.load();
    return info;
}
void Editor::cancelFullRender() {
    if (m_fullRenderControl)
        m_fullRenderControl->cancel = true;
}
void Editor::initializeFullRender() {
    m_fullRenderTimer.setInterval(100);
    connect(&m_fullRenderTimer, &QTimer::timeout, this, &Editor::fullRenderChanged);
    connect(&m_fullRenderWatcher, &QFutureWatcherBase::finished, this, [this] {
        m_fullRenderTimer.stop();
        auto result = m_fullRenderWatcher.future().takeResult();
        m_fullRenderInfo["busy"] = false;
        m_fullRenderInfo["milliseconds"] = result.milliseconds;
        m_fullRenderInfo["chunks_built"] = qulonglong(result.chunksBuilt);
        m_fullRenderInfo["rays"] = qulonglong(result.rays);
        m_fullRenderInfo["geometry_peak_bytes"] = qulonglong(result.peakCacheBytes);
        if (result.cancelled || m_fullRenderControl->cancel.load()) {
            m_fullRenderInfo["state"] = "cancelled";
        } else {
            const auto path = m_fullRenderInfo["path"].toString();
            // Same-volume rename publishes a complete PNG and refuses to replace
            // a file another process created while rendering was in progress.
            if (result.error.isEmpty() &&
                !QFile::rename(m_fullRenderControl->temporary->filePath("image.png"), path))
                result.error = "无法保存 PNG：目标已存在、目录不可写或磁盘空间不足；原文件未覆盖";
            m_fullRenderInfo["state"] = result.error.isEmpty() ? "completed" : "failed";
            m_fullRenderInfo["error"] = result.error;
            if (result.error.isEmpty())
                m_fullRenderControl->progress = 100;
            else
                emit failure(result.error);
        }
        m_fullRenderControl->temporary.reset();
        emit fullRenderChanged();
    });
}
bool Editor::renderFullMap(const QUrl &path, int width, int height, int samples) {
    QString error;
    try {
        if (startFullRender(path, width, height, samples, error))
            return true;
    } catch (const std::exception &e) {
        error = QString::fromUtf8(e.what());
    }
    emit failure(error);
    return false;
}
bool Editor::startFullRender(const QUrl &url, int width, int height, int samples, QString &error) {
    auto fail = [&](QString message) {
        error = std::move(message);
        return false;
    };
    if (m_fullRenderInfo["busy"].toBool() || commandBusy() || exportBusy())
        return fail("请先结束当前操作或取消上一次全图渲染");
    auto *view = qobject_cast<Viewport *>(m_cameraController.data());
    if (!view || inspectionOnly())
        return fail("请在场景视口中执行全图渲染");
    if (view->width() < 1 || view->height() < 1)
        return fail("视口尺寸无效，请等待场景视口完成布局");
    if (width < 64 || height < 64 || width > 4096 || height > 4096 || (samples != 1 && samples != 4))
        return fail("渲染尺寸应为64…4096像素，采样应为1或4");
    if (!url.isLocalFile())
        return fail("请选择本地 PNG 文件位置");
    QFileInfo file(url.toLocalFile());
    if (!file.isAbsolute() || file.suffix().compare("png", Qt::CaseInsensitive) || !file.dir().exists())
        return fail("请选择已有目录中的 PNG 文件名");
    if (file.exists() || file.isSymLink())
        return fail("目标文件已存在，请使用新文件名");
    auto control = std::make_shared<FullRenderControl>();
    control->temporary = std::make_unique<QTemporaryDir>(file.dir().filePath(".worldbench-render-XXXXXX"));
    if (!control->temporary->isValid())
        return fail("无法在目标目录创建渲染临时文件");
    wb::FullMapRenderOptions options;
    options.width = width;
    options.height = height;
    options.samples = samples;
    options.workers = std::clamp(QThread::idealThreadCount() - 2, 1, 4);
    options.camera = view->camera();
    options.viewProjection = view->viewProjection();
    // Keep vertical FOV and camera pose; use the requested image aspect ratio.
    options.viewProjection.setRow(
        0, options.viewProjection.row(0) *
               float(double(view->width()) / double(view->height()) * double(height) / double(width)));
    auto snapshot = m_world;
    snapshot.heights.soloTarget.clear();
    m_fullRenderControl = control;
    m_fullRenderInfo = {{"state", "running"},
                        {"busy", true},
                        {"progress", 0},
                        {"job_id", QUuid::createUuid().toString(QUuid::WithoutBraces)},
                        {"path", file.absoluteFilePath()},
                        {"source_revision", qulonglong(m_revision)},
                        {"width", width},
                        {"height", height},
                        {"samples", samples}};
    m_fullRenderWatcher.setFuture(QtConcurrent::run([snapshot = std::move(snapshot), options, control] {
        auto result = wb::renderFullMap(snapshot, options, control->cancel, [control](int percent) {
            control->progress = std::min(percent, 99);
        });
        try {
            if (!result.image.isNull() && !control->cancel && result.error.isEmpty()) {
                result.image.setText("Description",
                                     "Worldbench full-map native block geometry; frozen scene camera");
                if (!result.image.save(control->temporary->filePath("image.png"), "PNG"))
                    result.error = "PNG编码失败或目标磁盘空间不足";
            }
        } catch (const std::exception &e) {
            result.error = QString::fromUtf8(e.what());
        }
        result.image = {};
        return result;
    }));
    m_fullRenderTimer.start();
    emit fullRenderChanged();
    return true;
}
