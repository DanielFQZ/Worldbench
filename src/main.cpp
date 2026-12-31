#include "WindowsStartup.h"
#include "WindowsFrame.h"
#include "Editor.h"
#include "Viewport.h"
#include "UpdateService.h"
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QIcon>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#ifdef Q_OS_WIN
#include <shlobj.h>
#include <dwmapi.h>
#endif
#include <QPalette>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <optional>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QStandardPaths>
#include <QSettings>
#include <QTimer>
#include <kddockwidgets/Config.h>
#include <kddockwidgets/qtquick/Platform.h>

namespace {
QString logPath;
QMutex logMutex;
void logMessage(QtMsgType type, const QMessageLogContext &, const QString &message) {
    QMutexLocker lock(&logMutex);
    QFile f(logPath);
    if (f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        f.write((QDateTime::currentDateTime().toString(Qt::ISODate) + QString(" [%1] ").arg(type) + message +
                 "\n")
                    .toUtf8());
    }
    fprintf(stderr, "%s\n", message.toUtf8().constData());
    fflush(stderr);
}
} // namespace
int main(int argc, char **argv) {
#ifdef Q_OS_WIN
    std::wstring startupError;
    const auto startupResult = wb::startup::ensureDesktopUser(startupError);
    if (startupResult == wb::startup::Result::Relaunched) return 0;
    if (startupResult == wb::startup::Result::Failed) {
        MessageBoxW(nullptr, startupError.c_str(), L"Worldbench startup", MB_OK | MB_ICONERROR);
        return 1;
    }
#endif
    QGuiApplication app(argc, argv);
    app.setApplicationVersion(QStringLiteral(WORLDBENCH_APP_VERSION));
#ifdef Q_OS_WIN
    const bool wickedDxr = app.arguments().contains("--wicked-dxr");
    if (wickedDxr || app.arguments().contains("--wicked-preview")) {
        qputenv("WB_DX12_INTEROP", "2");
        qputenv("WB_DX12_PRESENT", "1");
        qputenv("WB_DX12_RAYTRACING", wickedDxr ? "1" : "0");
    }
    const auto startupContext = wb::startup::context(GetCurrentProcess());
    const int probe = app.arguments().indexOf("--startup-check");
    if (probe >= 0) {
        QFile report(app.arguments().value(probe + 1));
        if (!report.open(QIODevice::WriteOnly)) return 2;
        const QJsonObject result{{"elevated", startupContext.elevated},
                                 {"integrity", qint64(startupContext.integrity)},
                                 {"version", app.applicationVersion()}};
        const auto data = QJsonDocument(result).toJson(QJsonDocument::Compact);
        return report.write(data) == data.size() && report.flush() ? 0 : 2;
    }
#endif
    app.setOrganizationName("Worldbench");
    app.setApplicationName("Worldbench");
    // Keep user-editable settings and diagnostics together in Documents so a
    // normal uninstall can leave the creator's preferences and resource
    // choices intact. Migrate the old native settings store once.
    const int automationIndex = app.arguments().indexOf("--automation-test");
    const bool isolatedAutomation = automationIndex >= 0;
    const auto documents = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    const auto dataRoot = isolatedAutomation ? app.arguments().value(automationIndex + 1)
                                            : QDir(documents).filePath("Worldbench");
    if (isolatedAutomation && (dataRoot.isEmpty() || !QDir::isAbsolutePath(dataRoot) ||
        !QFileInfo(dataRoot).isDir() || !QDir(dataRoot).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot).isEmpty())) {
        fprintf(stderr, "--automation-test requires an existing empty absolute directory\n");
        return 2;
    }
    QDir().mkpath(dataRoot);
    QSettings oldSettings(QSettings::NativeFormat, QSettings::UserScope, "Worldbench", "Worldbench");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dataRoot);
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, dataRoot);
    QSettings migrated;
    const auto settingsFile = migrated.fileName();
    if (!isolatedAutomation && !QFileInfo::exists(settingsFile) && !oldSettings.allKeys().isEmpty()) {
        for (const auto &key : oldSettings.allKeys())
            migrated.setValue(key, oldSettings.value(key));
        migrated.sync();
    }
    // KDDockWidgets floating frames use the application palette rather than
    // inheriting the QML window palette. Keep both surfaces on the same theme.
    QPalette palette;
    palette.setColor(QPalette::Window, QColor("#282828"));
    palette.setColor(QPalette::WindowText, QColor("#e2e2e2"));
    palette.setColor(QPalette::Base, QColor("#1d1d1d"));
    palette.setColor(QPalette::AlternateBase, QColor("#303030"));
    palette.setColor(QPalette::Text, QColor("#e2e2e2"));
    palette.setColor(QPalette::Button, QColor("#303030"));
    palette.setColor(QPalette::ButtonText, QColor("#e2e2e2"));
    palette.setColor(QPalette::Highlight, QColor("#354c6c"));
    palette.setColor(QPalette::HighlightedText, QColor("#e2e2e2"));
    palette.setColor(QPalette::Light, QColor("#424242"));
    palette.setColor(QPalette::Midlight, QColor("#303030"));
    palette.setColor(QPalette::Mid, QColor("#424242"));
    palette.setColor(QPalette::Dark, QColor("#1d1d1d"));
    palette.setColor(QPalette::Shadow, QColor("#191919"));
    palette.setColor(QPalette::Disabled, QPalette::Text, QColor("#707070"));
    palette.setColor(QPalette::Disabled, QPalette::ButtonText, QColor("#707070"));
    app.setPalette(palette);
    app.setWindowIcon(QIcon(":/worldbench.ico"));
#ifdef Q_OS_WIN
    // In-place ZIP updates keep the executable and shortcut paths unchanged.
    // Ask Explorer to invalidate its cached icons once per artwork revision.
    if (!isolatedAutomation && migrated.value("shellIconRevision").toInt() < 2) {
        const auto exe = QDir::toNativeSeparators(app.applicationFilePath()).toStdWString();
        SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
        SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW, exe.c_str(), nullptr);
        for (const auto &desktop : QStandardPaths::standardLocations(QStandardPaths::DesktopLocation)) {
            const auto link = QDir(desktop).filePath("Worldbench.lnk");
            if (QFileInfo::exists(link))
                SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW,
                               QDir::toNativeSeparators(link).toStdWString().c_str(), nullptr);
        }
        migrated.setValue("shellIconRevision", 2);
    }
#endif
    logPath = dataRoot + "/Worldbench.log";
    QFile old(logPath);
    if (old.size() > 2 * 1024 * 1024) {
        QFile::remove(logPath + ".previous");
        old.rename(logPath + ".previous");
    }
    qInstallMessageHandler(logMessage);
    qInfo("Worldbench %s starting (D3D11 / Qt 6.8.3)", WORLDBENCH_APP_VERSION);
#ifdef Q_OS_WIN
    qInfo("Startup security: elevated=%d integrity=%lu pid=%lu", startupContext.elevated,
          static_cast<unsigned long>(startupContext.integrity), GetCurrentProcessId());
#endif
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
    QQuickStyle::setStyle("Basic");
    KDDockWidgets::initFrontend(KDDockWidgets::FrontendType::QtQuick);
    qmlRegisterType<Viewport>("Worldbench", 1, 0, "VoxelViewport");
    qmlRegisterUncreatableType<Editor>("Worldbench", 1, 0, "WorldEditor",
                                       "Use the application editor instance");
    Language startupLanguage;
    std::optional<Editor> editorStorage;
    UpdateService updater;
    QQmlApplicationEngine engine;
    KDDockWidgets::QtQuick::Platform::instance()->setQmlEngine(&engine);
    std::unique_ptr<QObject> splash;
    if (!isolatedAutomation && !app.arguments().contains("--smoke-test")) {
        QQmlComponent component(&engine, QUrl("qrc:/StartupSplash.qml"));
        splash.reset(component.create());
        if (!splash)
            qWarning() << component.errors();
    }
    const auto stage = [&](int index) {
        if (!splash) return;
        splash->setProperty("stage", index);
        splash->setProperty("visible", true);
        app.processEvents(QEventLoop::ExcludeUserInputEvents);
    };
    stage(0);
    QCoreApplication::removeTranslator(&startupLanguage);
    Editor &editor = editorStorage.emplace();
    editor.setTool(-1);
    stage(1);
    QObject::connect(&editor,&Editor::languageChanged,&engine,&QQmlEngine::retranslate);
    engine.rootContext()->setContextProperty("editor", &editor);
    engine.rootContext()->setContextProperty("updater", &updater);
    engine.setInitialProperties({{"checkUpdatesOnStartup", !isolatedAutomation &&
                                   !app.arguments().contains("--smoke-test") &&
                                   !app.arguments().contains("--frame-world")}});
    engine.load(QUrl("qrc:/main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;
#ifdef Q_OS_WIN
    if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first())) {
        new wb::WindowsFrame(window);
        // Let the compositor draw outside our opaque, frameless Qt client area.
        const auto shadow = [window] {
            const auto hwnd = reinterpret_cast<HWND>(window->winId());
            const bool normal = window->visibility() == QWindow::Windowed;
            const DWMNCRENDERINGPOLICY policy = normal ? DWMNCRP_ENABLED : DWMNCRP_DISABLED;
            DwmSetWindowAttribute(hwnd, DWMWA_NCRENDERING_POLICY, &policy, sizeof(policy));
            const MARGINS frame = normal ? MARGINS{1, 1, 1, 1} : MARGINS{};
            DwmExtendFrameIntoClientArea(hwnd, &frame);
        };
        QObject::connect(window, &QWindow::visibilityChanged, window, shadow);
        shadow();
    }
#endif
    // CI smoke path uses the same renderer and window; it does not replace manual tests.
    const auto args = app.arguments();
    const int openIndex = args.indexOf("--open");
    QString projectPath;
    if (openIndex >= 0 && openIndex + 1 < args.size())
        projectPath = args.value(openIndex + 1);
    else {
        // File associations invoke the executable with the project as a plain
        // positional argument. Keep command-line switches available for tests.
        for (int i = 1; i < args.size(); ++i) {
            const auto candidate = args.value(i);
            if (!candidate.startsWith('-') && candidate.endsWith(".wbench", Qt::CaseInsensitive)) {
                projectPath = candidate;
                break;
            }
        }
    }
    if (!projectPath.isEmpty() && QFileInfo::exists(projectPath)) {
        const auto file = QUrl::fromLocalFile(projectPath);
        if (isolatedAutomation || args.contains("--smoke-test") || args.contains("--frame-world"))
            editor.open(file);
        else {
            engine.rootObjects().first()->setProperty("projectHubOpen", true);
            QTimer::singleShot(0, &editor, [&editor, file] { editor.openInteractive(file); });
        }
    } else if (!isolatedAutomation)
        engine.rootObjects().first()->setProperty("projectHubOpen", true);
    stage(2);
    if (splash)
        QTimer::singleShot(0, &app, [&splash] { splash.reset(); });
    if (args.contains("--frame-world"))
        if (auto *viewport = engine.rootObjects().first()->findChild<Viewport *>("voxelViewport"))
            viewport->frameWorld();
    if (args.contains("--model-preview")) {
        if (auto *viewport = engine.rootObjects().first()->findChild<Viewport *>("voxelViewport"))
            viewport->applyCamera({{"position", QJsonArray{9, 11, 17}}, {"yaw", -27}, {"pitch", -18}});
    }
    // Normal launches advertise a current-user local session too. Unit-test
    // Editor objects remain opt-in, and isolated launches ignore user opt-out.
    if (!isolatedAutomation) app.setProperty("automaticMcp",true);
    editor.setMcpEnabled(isolatedAutomation || QSettings().value("automation/mcpEnabled",true).toBool());
    if (isolatedAutomation) {
        QSaveFile configuration(dataRoot + "/mcp.json");
        const auto contents=editor.mcpConfiguration().toUtf8();
        if (!configuration.open(QIODevice::WriteOnly) ||
            configuration.write(contents) != contents.size()) return 2;
        configuration.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
        if (!configuration.commit()) return 2;
    }
    const int smoke = args.indexOf("--smoke-test");
    if (smoke >= 0) {
        const QString capture = args.value(smoke + 1);
        auto *timer = new QTimer(&app);
        timer->setInterval(500);
        QObject::connect(timer, &QTimer::timeout, &app, [&app, &engine, &editor, capture, timer] {
            if (editor.assetBusy() || editor.meshBusy() ||
                (editor.scene()->chunks.empty() && editor.scene()->farTiles.empty()))
                return;
            const bool requireDxr = app.arguments().contains("--require-dxr-frame");
            if (requireDxr || app.arguments().contains("--require-wicked-frame")) {
                auto *v = engine.rootObjects().first()->findChild<Viewport *>("voxelViewport");
                if (!v) { app.exit(5); return; }
                v->update();
                const auto stats = v->renderMetrics();
                if (!stats->sharedWicked.load() || !stats->sharedActive.load() ||
                    stats->sharedToken.load() != stats->sharedOutputToken.load() ||
                    !stats->sharedPresented.load()) return;
                if (requireDxr && (stats->rendererStatus.load() != 3 || !stats->rayDraws.load() ||
                                   !stats->rayInstances.load() || !stats->rayFrames.load() ||
                                   stats->rayPending.load())) return;
                qInfo("%s", requireDxr ? "Wicked DXR main viewport presented"
                                       : "Wicked D3D12 main viewport presented");
            }
            timer->stop();
            QTimer::singleShot(800, &app, [&app, &engine, capture] {
                auto *w = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
                if (!w) {
                    app.exit(2);
                    return;
                }
                auto *viewport = w->findChild<Viewport *>("voxelViewport");
                if (!viewport || viewport->width() < 100 || viewport->height() < 100 ||
                    viewport->frameCounter()->load() == 0) {
                    qCritical("Voxel renderer was not visible or did not execute");
                    app.exit(5);
                    return;
                }
                const auto image = w->grabWindow();
                if (image.isNull() || (!capture.isEmpty() && !image.save(capture))) {
                    app.exit(3);
                    return;
                }
                qInfo("Renderer smoke capture succeeded");
                app.exit(0);
            });
        });
        timer->start();
        QTimer::singleShot(120000, &app, [&app] { app.exit(4); });
    }
    return app.exec();
}
