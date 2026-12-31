#include "Editor.h"
#include "UpdateService.h"
#include "Viewport.h"
#include "WindowsFrame.h"
#include "core/Project.h"
#include <QBuffer>
#include <QClipboard>
#include <QDir>
#include <QDirIterator>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QJSEngine>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMimeData>
#include <QNetworkReply>
#include <QProcess>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQuickItemGrabResult>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <iostream>
#include <kddockwidgets/Config.h>
#include <kddockwidgets/qtquick/Platform.h>
#include <private/qzipwriter_p.h>
#include <stdexcept>

static int checks = 0;
static void check(bool b, const char *what) {
    ++checks;
    if (!b || qEnvironmentVariableIsSet("WORLDBENCH_TRACE_CHECKS"))
        std::cerr << (b ? "PASS " : "FAIL ") << checks << " " << what << std::endl;
    if (!b)
        throw std::runtime_error(what);
}
static void checkNavigation(Viewport *scene, Viewport *view) {
    check(scene && view && (scene == view || view->navigationSource() == scene),
          "viewport shares main input preferences");
    const auto sceneCamera = scene->cameraState();
    const auto rate = scene->sensitivity();
    const bool raw = scene->rawInput(), inertia = scene->flightInertia();
    scene->setRawInput(true);
    scene->setFlightInertia(!inertia);
    scene->setSensitivity(.24);
    check(view->rawInput() && view->flightInertia()!=inertia && view->sensitivity()==.24,
          "open viewport follows input changes immediately");
    scene->setRawInput(false);
    auto *window = view->window();
    check(QTest::qWaitFor([&]{return view->width()>60 && view->height()>60 && view->isVisible();},1500),
          "viewport has received its layout before mouse navigation");
    auto *input=scene->editor();
    const auto pan=input->shortcut("pan"), orbit=input->shortcut("orbitCursor");
    auto mapping=[&](const QString &p,const QString &o) {
        input->setShortcut("pan","");
        input->setShortcut("orbitCursor",o);
        input->setShortcut("pan",p);
    };
    for (bool shiftOrbit : {true, false}) {
        mapping(shiftOrbit?"MiddleButton":"Shift+MiddleButton",shiftOrbit?"Shift+MiddleButton":"MiddleButton");
        for (bool shift : {true, false}) {
            view->resetCamera();
            const auto start = view->mapToScene({view->width()*.54,view->height()*.56}).toPoint();
            const auto end = start + QPoint(20,8);
            const auto mods = shift ? Qt::ShiftModifier : Qt::NoModifier;
            const auto camera = view->camera();
            const auto before = view->viewProjection();
            const auto yaw = view->cameraState()["yaw"].toDouble();
            // Send the complete gesture through the same window synchronously.
            // QTest::mousePress drains unrelated queued native cursor moves
            // before we can inspect the press pivot or send the measured delta.
            QMouseEvent press(QEvent::MouseButtonPress,start,window->mapToGlobal(start),
                              Qt::MiddleButton,Qt::MiddleButton,mods);
            QCoreApplication::sendEvent(window,&press);
            const auto pivot = view->orbitPivot();
            check(view->camera()==camera && (!view->hit().valid || pivot==view->hit().position),
                  "middle press keeps camera still and anchors the hit");
            QMouseEvent move(QEvent::MouseMove,end,window->mapToGlobal(end),Qt::NoButton,Qt::MiddleButton,mods);
            QCoreApplication::sendEvent(window,&move);
            QMouseEvent release(QEvent::MouseButtonRelease,end,window->mapToGlobal(end),
                                Qt::MiddleButton,Qt::NoButton,mods);
            QCoreApplication::sendEvent(window,&release);
            const auto delta = view->camera()-camera;
            const auto rotation = view->cameraState()["yaw"].toDouble()-yaw;
            if (shift == shiftOrbit) {
                const QVector4D p(pivot,1);
                if (std::abs(rotation-4.8)>=.001 || view->orbitPivot()!=pivot ||
                    ((before*p).toVector3DAffine()-(view->viewProjection()*p).toVector3DAffine()).length()>=.001)
                    qWarning() << "Orbit input:" << start << end << rotation << view->hasActiveFocus()
                               << view->size() << pivot << view->orbitPivot() << window->activeFocusItem();
                check(std::abs(rotation-4.8)<.001 && view->orbitPivot()==pivot &&
                      ((before*p).toVector3DAffine()-(view->viewProjection()*p).toVector3DAffine()).length()<.001,
                      "middle orbit uses main sensitivity and holds the pivot under the cursor");
            } else {
                check(rotation==0 && delta.length()>.001 && (view->orbitPivot()-pivot-delta).length()<.001,
                      "middle pan moves camera and pivot without rotating");
            }
        }
    }
    mapping(pan,orbit);
    scene->setRawInput(raw);
    scene->setSensitivity(rate);
    scene->setFlightInertia(inertia);
    view->resetCamera();
    check(view==scene || scene->cameraState()==sceneCamera, "preview navigation leaves scene camera alone");
}
// These inline integration suites use StabilityBridge declared by StabilityUiTests.
// clang-format off
#include "StabilityUiTests.h"
#include "StructureEditorTests.h"
#include "InstanceGestureTests.h"
#include "PlacementFeedbackTests.h"
#include "ProjectLibraryTests.h"
#include "SeaLevelTests.h"
#include "MapWorkflowTests.h"
#include "TerrainLibraryTests.h"
#include "TerrainEditingUiTests.h"
#include "TerrainPerformance.h"
#include "EditLatency.h"
#include "RoadLatency.h"
#include "OutlineTests.h"
// clang-format on
class UpdateServiceTests {
  public:
    static void run(QQuickWindow *win, UpdateService &updater) {
        QFile script(":/WorldbenchUpdate.ps1");
        check(script.open(QIODevice::ReadOnly) && script.readAll().contains("ZipFile]::ExtractToDirectory"),
              "packaged updater resource loads");
        check(UpdateService::compareVersions("v0.26.2-pre.3-updatetest", "0.26.2-pre.2-updatetest") > 0,
              "pre2 upgrades to pre3");
        check(UpdateService::compareVersions("1.0.0-pre.10", "1.0.0-pre.9") > 0,
              "numeric prerelease ordering");
        check(UpdateService::compareVersions("1.0.0", "1.0.0-pre.3") > 0, "stable follows prerelease");
        auto *dialog = win->findChild<QObject *>("updateDialog");
        updater.m_checkEndpoints = {QUrl("http://127.0.0.1:1/manifest"), QUrl("http://127.0.0.1:1/api")};
        check(dialog && QMetaObject::invokeMethod(win, "checkUpdates"),
              "manual update action invokes dialog");
        check(dialog->property("visible").toBool(), "checking dialog opens immediately");
        // Cancel the actual network request deterministically, as a failed request.
        if (updater.m_reply)
            updater.m_reply->abort();
        check(QTest::qWaitFor([&] { return !updater.checking(); }, 5000), "failed check completes");
        check(dialog->property("visible").toBool() &&
                  updater.status().contains(QString::fromUtf8("无法检查")),
              "network failure remains visible");
        auto *releasePage = win->findChild<QObject *>("updateReleasePage");
        auto *retry = win->findChild<QObject *>("updateRetry");
        check(releasePage && releasePage->property("enabled").toBool() && retry &&
                  retry->property("enabled").toBool(),
              "failed check retains release page and retry actions");
        const auto payload = QByteArrayLiteral(
            R"([{"tag_name":"v0.26.2-pre.2-updatetest","assets":[]},{"tag_name":"v0.26.2-pre.3-updatetest","assets":[{"name":"Worldbench-0.26.2-pre.3-updatetest-win-x64.zip","size":123,"digest":"sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa","browser_download_url":"https://github.com/DanielFQZ/Worldbench/releases/download/v0.26.2-pre.3-updatetest/Worldbench-0.26.2-pre.3-updatetest-win-x64.zip"}]}])");
        updater.m_currentVersion = "0.26.2-pre.3-updatetest";
        updater.parseRelease(payload);
        check(!updater.updateAvailable() &&
                  updater.status().contains(QString::fromUtf8("当前已是最新版本")) &&
                  updater.status().contains("pre.3"),
              "latest status shows full version");
        check(dialog->property("visible").toBool(), "latest version result stays visible");
        auto *badge = win->findChild<QQuickItem *>("windowUpdate");
        check(badge && !badge->isVisible(), "current version has no update badge");
        check(QMetaObject::invokeMethod(dialog, "close") &&
                  QTest::qWaitFor([&] { return !dialog->property("visible").toBool(); }),
              "manual check can be dismissed");
        updater.m_currentVersion = "0.26.2-pre.2-updatetest";
        QTemporaryDir feeds;
        QFile feed(feeds.filePath("manifest.json"));
        const auto manifest = QByteArrayLiteral(R"({"schema":1,"releases":)") + payload + "}";
        check(feeds.isValid() && feed.open(QIODevice::WriteOnly) &&
                  feed.write(manifest) == manifest.size(), "write isolated startup feed");
        feed.close();
        updater.m_checkEndpoints = {QUrl::fromLocalFile(feed.fileName())};
        QSignalSpy checked(&updater, &UpdateService::checkFinished);
        check(win->setProperty("checkUpdatesOnStartup", true) && checked.wait(7000) &&
                  checked.size() == 1 && !updater.m_interactiveCheck,
              "startup timer performs background check against local manifest");
        check(updater.updateAvailable() && updater.latestVersion().contains("pre.3") &&
                  updater.m_archiveAsset.archive,
              "unsorted releases select newer pre3 ZIP");
        auto *drag = win->findChild<QQuickItem *>("windowTitleDrag");
        check(drag && QTest::qWaitFor([&] {
                  return badge->isVisible() && badge->width() > 0 &&
                         drag->mapToScene({drag->width(), 0}).x() <= badge->mapToScene({0, 0}).x();
              }) && !dialog->property("visible").toBool(),
              "background check shows badge outside title drag area without interrupting editing");
        auto clickBadge = [&] {
            QTest::mouseClick(win, Qt::LeftButton, Qt::NoModifier,
                              badge->mapToScene({badge->width()/2, badge->height()/2}).toPoint());
            return QTest::qWaitFor([&] { return dialog->property("visible").toBool(); }) &&
                   !updater.checking() && updater.updateAvailable();
        };
        if (qEnvironmentVariableIsSet("WB_CHROME_EVIDENCE"))
            win->grabWindow().save(qEnvironmentVariable("WB_CHROME_EVIDENCE") + "/update.png");
        check(clickBadge(), "badge opens cached release without restarting check");
        check(QMetaObject::invokeMethod(dialog, "close") &&
                  QTest::qWaitFor([&] { return !dialog->property("visible").toBool(); }) &&
                  badge->isVisible() && clickBadge(),
              "later keeps update available in title bar");
        check(QMetaObject::invokeMethod(dialog, "close") &&
                  QTest::qWaitFor([&] { return !dialog->property("visible").toBool(); }),
              "dismiss update before switching to project hub");
        win->setProperty("projectHubOpen", true);
        QTest::qWait(60);
        check(badge->isVisible() && clickBadge(), "badge opens the same update dialog on the project hub");
        win->setProperty("projectHubOpen", false);
        check(!updater.parseRelease("invalid json") &&
                  updater.m_parseError.contains(QString::fromUtf8("格式无效")),
              "invalid response reports failure");
        check(QMetaObject::invokeMethod(dialog, "close"), "update dialog closes");
        check(!win->property("allowClose").toBool(), "normal close retains save guard");
        emit updater.exitingForUpdate();
        check(win->property("allowClose").toBool(),
              "successful updater launch releases application quit guard");
        win->setProperty("allowClose", false);
    }
};
#include "MarkerBenchmark.h"
#include "PolygonWorkflowTests.h"
#include "IslandDragTests.h"
#include "UiKitTests.h"
#include "MapTintTests.h"
#include "MappingWorkflowTests.h"
int main(int argc, char **argv) {
    QGuiApplication app(argc, argv);
    app.setOrganizationName("WorldbenchTest");
    app.setApplicationName("Worldbench integration tests");
    QTemporaryDir settingsRoot;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsRoot.path());
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
    QQuickStyle::setStyle("Basic");
    KDDockWidgets::initFrontend(KDDockWidgets::FrontendType::QtQuick);
    qmlRegisterType<Viewport>("Worldbench", 1, 0, "VoxelViewport");
    qmlRegisterUncreatableType<Editor>("Worldbench", 1, 0, "WorldEditor", "Application instance only");
    if (app.arguments().contains("--structure-road-ui"))
        QSettings().setValue("rendering/instanceIconOptions", int(Viewport::DefaultIcons & ~Viewport::RoadIcons));
    if (app.arguments().contains("--terrain-library-only")) {
        const auto blocked = settingsRoot.filePath("blocked-library");
        QFile file(blocked);
        file.open(QIODevice::WriteOnly);
        file.write("protected");
        file.close();
        QSettings().setValue("library/path", blocked);
    }
    Editor editor;
    QObject::connect(&editor, &Editor::failure, [](const QString &error) {
        std::cerr << "Editor failure: " << error.toStdString() << std::endl;
    });
    UpdateService updater;
    QQmlApplicationEngine engine;
    KDDockWidgets::QtQuick::Platform::instance()->setQmlEngine(&engine);
    QObject::connect(&editor,&Editor::languageChanged,&engine,&QQmlEngine::retranslate);
    engine.rootContext()->setContextProperty("editor", &editor);
    engine.rootContext()->setContextProperty("updater", &updater);
    QObject::connect(&engine, &QQmlEngine::warnings, [](const QList<QQmlError> &errors) {
        for (const auto &error : errors)
            std::cerr << error.toString().toStdString() << std::endl;
    });
        if (qEnvironmentVariableIsSet("WORLDBENCH_TEST_EVIDENCE") &&
            QCoreApplication::arguments().contains("--project-library-only")) {
            QQmlComponent component(&engine, QUrl("qrc:/StartupSplash.qml"));
            std::unique_ptr<QObject> splash(component.create());
            auto *startup = qobject_cast<QQuickWindow *>(splash.get());
            check(startup, "startup screen created");
            startup->setProperty("stage", 2);
            startup->show();
            check(QTest::qWaitForWindowExposed(startup) &&
                  startup->grabWindow().save(qEnvironmentVariable("WORLDBENCH_TEST_EVIDENCE") + "/startup.png"),
                  "startup evidence");
        }
    engine.load(QUrl("qrc:/main.qml"));
    try {
        QJSEngine expressionEngine;
        QFile expressionSource(":/Arithmetic.js");
        check(expressionSource.open(QIODevice::ReadOnly), "arithmetic module loads");
        auto script = QString::fromUtf8(expressionSource.readAll()).replace(".pragma library", "");
        check(!expressionEngine.evaluate(script).isError(), "arithmetic module parses");
        auto calculate = expressionEngine.globalObject().property("calculate");
        check(calculate.call({QString("(256+128)/2")}).toNumber() == 192 &&
                  calculate.call({QString("-2*(3+4)")}).toNumber() == -14,
              "arithmetic precedence and signed parentheses");
        for (const auto &bad :
             {QString("1/0"), QString("foo()"), QString("1+"), QString("2**3"), QString(129, '1')})
            check(std::isnan(calculate.call({bad}).toNumber()), "invalid or oversized expression rejected");
        check(!engine.rootObjects().isEmpty(), "QML window loads");
        auto *win = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        check(win, "native Qt window");
        win->requestActivate();
        check(QTest::qWaitForWindowExposed(win), "window exposed");
#ifdef Q_OS_WIN
        if (app.arguments().contains("--window-frame")) {
            new wb::WindowsFrame(win);
            const auto hwnd = reinterpret_cast<HWND>(win->winId());
            auto nativeCenter = [&](const char *name) {
                auto *item = win->findChild<QQuickItem *>(name);
                check(item && item->isVisible(), name);
                auto pos = item->mapToScene(item->boundingRect().center()) * win->devicePixelRatio();
                POINT pt{qRound(pos.x()), qRound(pos.y())};
                ClientToScreen(hwnd, &pt);
                return pt;
            };
            auto nativeHit = [&](const char *name) {
                const auto pt = nativeCenter(name);
                return SendMessageW(hwnd, WM_NCHITTEST, 0, MAKELPARAM(pt.x, pt.y));
            };
            check((GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_OVERLAPPEDWINDOW) == WS_OVERLAPPEDWINDOW,
                  "native resizable window styles");
            check(nativeHit("windowTitleDrag") == HTCAPTION && nativeHit("windowMaximize") == HTMAXBUTTON,
                  "system drag and Snap layout targets");
            check(nativeHit("windowMinimize") == HTCLIENT && nativeHit("windowClose") == HTCLIENT,
                  "QML buttons remain clickable");
            auto pressMaximize = [&] {
                auto pt = nativeCenter("windowMaximize");
                SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTMAXBUTTON, MAKELPARAM(pt.x, pt.y));
                check(GetCapture() == hwnd, "native maximize button captures the press");
                ScreenToClient(hwnd, &pt);
                return MAKELPARAM(pt.x, pt.y);
            };
            pressMaximize();
            SendMessageW(hwnd, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(50, 60));
            SendMessageW(hwnd, WM_LBUTTONUP, 0, MAKELPARAM(50, 60));
            check(GetCapture() != hwnd && !IsZoomed(hwnd), "releasing outside cancels native maximize");
            const auto cancelled = pressMaximize();
            SendMessageW(hwnd, WM_CANCELMODE, 0, 0);
            SendMessageW(hwnd, WM_LBUTTONUP, 0, cancelled);
            check(GetCapture() != hwnd && !IsZoomed(hwnd), "lost capture cancels native maximize");
            SendMessageW(hwnd, WM_LBUTTONUP, 0, pressMaximize());
            check(QTest::qWaitFor([&] { return IsZoomed(hwnd) && win->visibility() == QWindow::Maximized; }),
                  "clicking the custom maximize button maximizes");
            check(nativeHit("windowMaximize") == HTMAXBUTTON, "restore button remains a Snap target");
            SendMessageW(hwnd, WM_LBUTTONUP, 0, pressMaximize());
            check(QTest::qWaitFor([&] { return !IsZoomed(hwnd) && win->visibility() == QWindow::Windowed; }),
                  "clicking the same button restores");
            SendMessageW(hwnd, WM_NCLBUTTONDBLCLK, HTCAPTION, 0);
            check(QTest::qWaitFor([&] { return win->visibility() == QWindow::Maximized; }),
                  "native caption double click maximizes");
            check(nativeHit("windowTitleDrag") == HTCAPTION, "maximized title still draggable");
            SendMessageW(hwnd, WM_SYSCOMMAND, SC_RESTORE, 0);
            check(QTest::qWaitFor([&] { return win->visibility() == QWindow::Windowed; }),
                  "native restore");
            editor.setTool(-1);
            win->resize(640, 520);
            auto *scene = win->findChild<Viewport *>("voxelViewport");
            check(QTest::qWaitFor([&] {
                return win->width() == 640 && scene && scene->width() > 500 &&
                       scene->width() < win->width() && nativeHit("windowMaximize") == HTMAXBUTTON;
            }), "compact navigation and snap target follow the new layout");
            editor.setTool(0);
            check(QTest::qWaitFor([&] {
                return scene->width() > 300 && scene->width() < 450;
            }), "brush panel and viewport both fit the compact window");
            editor.setTool(-1);
            check((GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_OVERLAPPEDWINDOW) == WS_OVERLAPPEDWINDOW,
                  "native maximize and resize styles survive restore");
            win->resize(1440, 900);
            check(QTest::qWaitFor([&] { return scene->width() < 1300 && scene->width() > 800; }),
                  "scene panel returns after expanding");
            std::cout << "PASS " << checks << " window checks\n";
            return 0;
        }
#endif
        if (app.arguments().contains("--ui-kit")) {
            checkUiKit(win,editor);
            std::cout<<"PASS "<<checks<<" UI kit checks"<<std::endl;
            return 0;
        }
        if (app.arguments().contains("--island-drag")) {
            const auto at=app.arguments().indexOf("--island-drag");
            islandDrag(editor,win,app.arguments().value(at+1),app.arguments().value(at+2));
            return 0;
        }
        if (app.arguments().contains("--mapping-workflow")) {
            mappingWorkflow(editor,win);
            std::cout<<"PASS "<<checks<<" mapping checks"<<std::endl;
            return 0;
        }
        if (app.arguments().contains("--polygon-workflow")) {
            checkMapTint();
            polygonWorkflow(editor,win);
            std::cout<<"PASS "<<checks<<" polygon checks"<<std::endl;
            return 0;
        }
        if (app.arguments().contains("--marker-benchmark")) {
            const int at = app.arguments().indexOf("--marker-benchmark");
            markerBenchmark(editor,win,app.arguments().value(at+1),app.arguments().value(at+2));
            return 0;
        }
        if (app.arguments().contains("--asset-shelf-performance")) {
            const int at = app.arguments().indexOf("--asset-shelf-performance");
            assetShelfPerformance(editor, win, app.arguments().value(at + 1), settingsRoot);
            return 0;
        }
        if (app.arguments().contains("--road-latency")) {
            const int at = app.arguments().indexOf("--road-latency");
            roadLatency(editor, win, app.arguments().value(at + 1), app.arguments().value(at + 2));
            return 0;
        }
        if (app.arguments().contains("--edit-latency")) {
            const int at=app.arguments().indexOf("--edit-latency");
            editLatency(editor,win,app.arguments().value(at+1),app.arguments().value(at+2));
            return 0;
        }
        if (app.arguments().contains("--terrain-performance")) {
            const int at = app.arguments().indexOf("--terrain-performance");
            terrainPerformance(editor, win, app.arguments().value(at + 1), app.arguments().value(at + 2));
            return 0;
        }
        if (app.arguments().contains("--terrain-editing-only")) {
            runTerrainEditingChecks(editor, win);
            std::cout << "PASS " << checks << " terrain editing GUI/MCP checks\n";
            return 0;
        }
        if (app.arguments().contains("--import-seam-atlas") || app.arguments().contains("--view-seam-atlas")) {
            const bool inspect=app.arguments().contains("--view-seam-atlas");
            const int at=app.arguments().indexOf(inspect?"--view-seam-atlas":"--import-seam-atlas");
            const auto source=app.arguments().value(at+1);
            const auto parent=app.arguments().value(at+2);
            const QString name="SeamAtlas-12K";
            const auto file=QDir(parent).filePath(name+"/"+name+".wbench");
            check(inspect || (!parent.isEmpty() && !QFileInfo::exists(QDir(parent).filePath(name))),"new atlas directory");
            auto settle=[&] {
                check(QTest::qWaitFor([&]{return !editor.commandBusy() && !editor.meshBusy() &&
                    !editor.assetBusy();},240000),"atlas build finished");
                QTest::qWait(200);
            };
            settle();
            check(editor.open(QUrl::fromLocalFile(source)),"open generated atlas");
            settle();
            const auto &w=editor.world();
            check(w.width==12288 && w.depth==8192 && w.heights.instances.size()==22 &&
                  w.layout["markers"].toArray().size()==33 && w.generated && !w.generated->scatterPoints.empty(),
                  "complete seam atlas before library import");
            const auto count=w.generated->scatterPoints.size();
            if (!inspect) check(editor.copyProject(QUrl::fromLocalFile(parent),name),"import into directory project");
            settle();
            check(QFileInfo(editor.projectEntry())==QFileInfo(inspect?source:file) && !editor.projectContentPath().isEmpty() &&
                  editor.world().generated && editor.world().generated->scatterPoints.size()==count &&
                  editor.world().layout["regions"].toArray().size()==7,"reopen atlas with project library");
            const auto evidence=qEnvironmentVariable("WB_MAP_EVIDENCE");
            if (!evidence.isEmpty()) {
                auto *view=win->findChild<Viewport *>("voxelViewport");
                check(view,"atlas viewport");
                auto capture=[&](QString tag) {
                    settle();
                    auto stats=view->renderMetrics();
                    const auto frames=view->frameCounter()->load();
                    view->update();
                    const auto ready=QTest::qWaitFor([&]{
                        return view->frameCounter()->load()>frames && stats->renderedMeshRevision.load()==editor.scene()->revision &&
                               editor.scene()->vertices>0 && !editor.meshBusy() && !view->uploadFailed();
                    },30000);
                    std::cout<<tag.toStdString()<<" CPU "<<editor.scene()->revision<<" vertices "<<editor.scene()->vertices
                             <<" bytes "<<editor.scene()->bufferBytes<<" GPU "<<stats->renderedMeshRevision.load()
                             <<" draws "<<stats->draws.load()<<" "<<view->renderText().toStdString()<<std::endl;
                    check(ready && stats->draws.load()>3,"atlas terrain frame reaches viewport");
                    QTest::qWait(350);
                    check(win->grabWindow().save(evidence+"/atlas-"+tag+".png"),"save atlas viewport");
                };
                editor.setTool(8);
                capture("pass");
                editor.setTool(-1);
                for (const auto &v:editor.world().creation.volumes) {
                    if(!v.id.startsWith("seam-paint-"))continue;
                    const auto p=(v.min+v.max)*.5f;
                    const int size=v.id.mid(11).toInt();
                    const int radius=std::clamp(size/2,94,360);
                    view->applyCamera({{"position",QJsonArray{p.x(),radius+150,p.z()+radius*.73}},
                                       {"yaw",0},{"pitch",-58}});
                    capture(v.id);
                }
                editor.setSelectedNode("terrain-foundation");
                view->applyCamera({{"position",QJsonArray{-2048,8800,5400}},{"yaw",0},{"pitch",-58}});
                capture("perimeter");
            }
            std::cout<<"PASS imported "<<editor.projectEntry().toStdString()<<" scatter "<<count<<std::endl;
            return 0;
        }
        if (app.arguments().contains("--map-workflow")) {
            const int at=app.arguments().indexOf("--map-workflow");
            runMapWorkflow(editor,win,app.arguments().value(at+1));
            std::cout<<"PASS "<<checks<<" scene and partition checks"<<std::endl;
            return 0;
        }
        if (app.arguments().contains("--sea-level-only")) {
            runSeaLevelChecks(editor, engine, win);
            std::cout << "PASS " << checks << " sea level GUI/MCP checks\n";
            return 0;
        }
        if (app.arguments().contains("--project-library-only")) {
            runProjectLibraryChecks(editor, win);
            std::cout << "PASS " << checks << " project library checks\n";
            return 0;
        }
        if (app.arguments().contains("--terrain-library-only")) {
            auto *setup = win->findChild<QObject *>("librarySetupDialog");
            auto *folder = win->findChild<QObject *>("librarySetupFolder");
            check(setup && folder && QTest::qWaitFor([&] { return setup->property("visible").toBool(); }),
                  "unwritable startup library immediately opens location setup");
            check(!editor.setLibraryPath(QUrl::fromLocalFile(editor.libraryPath())) &&
                      setup->property("visible").toBool(),
                  "unwritable selection keeps setup available");
            check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 30000),
                  "startup setup fixture settles");
            const auto capture = settingsRoot.filePath("library-setup.png");
            win->grabWindow().save(capture);
            if (qEnvironmentVariableIsSet("WORLDBENCH_TEST_EVIDENCE"))
                QFile::copy(capture, qEnvironmentVariable("WORLDBENCH_TEST_EVIDENCE") + "/library-setup.png");
            check(QDir().mkpath(settingsRoot.filePath("chosen-library")), "directory picker fixture exists");
            check(QMetaObject::invokeMethod(
                      win, "useLibraryFolder",
                      Q_ARG(QVariant, QUrl::fromLocalFile(settingsRoot.filePath("chosen-library")))) &&
                      !editor.libraryNeedsSetup() &&
                      QTest::qWaitFor([&] { return !setup->property("visible").toBool(); }),
                  "directory picker acceptance handler saves location and closes startup setup");
            runTerrainLibraryChecks(editor, win);
            std::cout << "PASS " << checks << " terrain library checks\n";
            return 0;
        }
        if (app.arguments().contains("--terrain-reuse-copy")) {
            runTerrainReuseCopy(editor,win,app.arguments().last());
            std::cout<<"PASS "<<checks<<" isolated terrain drag checks\n";
            return 0;
        }
        if (app.arguments().contains("--placement-feedback-only")) {
            runPlacementFeedbackChecks(editor, win);
            std::cout << "PASS " << checks << " placement feedback checks\n";
            return 0;
        }
        if (app.arguments().contains("--instance-gestures-only")) {
            runInstanceGestureChecks(editor, engine, win);
            std::cout << "PASS " << checks << " instance gesture checks\n";
            return 0;
        }
        if (app.arguments().contains("--builder-only")) {
            runStructureEditorChecks(editor, engine, win);
            std::cout << "PASS " << checks << " builder GUI/stdio checks\n";
            return 0;
        }
        if (app.arguments().contains("--stability-only")) {
            runStabilityChecks(editor, engine, win);
            std::cout << "PASS " << checks << " stability GUI/stdio checks\n";
            return 0;
        }
        if (app.arguments().contains("--updates-only")) {
            UpdateServiceTests::run(win, updater);
            std::cout << checks << " update checks passed\n";
            return 0;
        }
        auto *chrome = win->findChild<QQuickItem *>("windowChrome");
        auto *menus = win->findChild<QQuickItem *>("mainMenuBar");
        check(chrome && menus && win->flags().testFlag(Qt::FramelessWindowHint) &&
                  chrome->mapToScene({0, 0}).y() == 0 && menus->mapToScene({0, 0}).y() >= chrome->height(),
              "custom dark title bar precedes menu and removes native frame");
        auto *minimize = win->findChild<QQuickItem *>("windowMinimize");
        auto *maximize = win->findChild<QQuickItem *>("windowMaximize");
        auto *closeButton = win->findChild<QQuickItem *>("windowClose");
        check(minimize && maximize && closeButton && minimize->width() == maximize->width() &&
                  maximize->width() == closeButton->width(),
              "window controls have equal widths");
        std::function<QQuickItem *(QQuickItem *, const QString &)> visualItem =
            [&](QQuickItem *root, const QString &name) -> QQuickItem * {
            if (root->objectName() == name)
                return root;
            for (auto *child : root->childItems())
                if (auto *found = visualItem(child, name))
                    return found;
            return nullptr;
        };
        auto *v = win->findChild<Viewport *>("voxelViewport");
        check(v && v->width() > 100 && v->height() > 100, "viewport layout");
        // QTest mouse events are synthetic Qt events, not WM_INPUT hardware packets.
        v->setRawInput(false);
        check(QTest::qWaitFor([&] { return !editor.meshBusy() && v->frameCounter()->load() > 0; }, 15000),
              "initial GPU render");
        if (app.arguments().contains("--outline-only")) {
            win->setProperty("projectHubOpen", false);
            check(QDir().mkpath("test-output"), "outline evidence directory");
            checkSceneOutliner(editor, win, visualItem);
            std::cout << "PASS " << checks << " outline checks" << std::endl;
            return 0;
        }
        auto verifyWarnings = [&](const QString &folder) {
            auto *button=visualItem(win->contentItem(),"sceneWarningsButton");
            auto *loader=visualItem(win->contentItem(),"assetWorkspaceLoader");
            auto *panel=visualItem(win->contentItem(),"creationPanel");
            check(button && button->isVisible() && button->property("count").toInt()==editor.sceneWarnings().size(),
                  "footer reports every warning");
            check(loader && panel && loader->height()>=panel->height()-1 && panel->height()>300,
                  "scene warnings never consume editor height");
            const auto geometry=loader->size();
            QTest::mouseClick(win,Qt::LeftButton,Qt::NoModifier,
                              button->mapToScene({button->width()/2,button->height()/2}).toPoint());
            QTest::qWait(150);
            auto *list=visualItem(win->contentItem(),"sceneWarningList");
            check(list && list->isVisible() && list->property("count").toInt()==editor.sceneWarnings().size() &&
                  list->height()>100 && list->height()<win->height()*.55 &&
                  list->property("contentHeight").toReal()>list->height(),
                  "warning details stay in a bounded scrollable list");
            QMetaObject::invokeMethod(list,"positionViewAtEnd");
            QTest::qWait(150);
            check(list->property("contentY").toReal()>0 && loader->size()==geometry,
                  "scrolling to last warning does not resize editor");
            win->grabWindow().scaledToWidth(1120,Qt::SmoothTransformation).save(folder+"/scene-warnings.png");
            auto *popup=win->findChild<QObject *>("sceneWarningPopup");
            check(popup && QTest::qWaitFor([&]{return popup->property("opened").toBool();},2000),
                  "warning popup opened");
            win->requestActivate();
            check(QTest::qWaitForWindowActive(win),"warning window active");
            check(QTest::qWaitFor([&]{return popup->property("activeFocus").toBool();},2000),
                  "warning popup keeps focus after activation");
            QTest::keyClick(win,Qt::Key_Escape);
            check(QTest::qWaitFor([&]{return !popup->property("visible").toBool();},2000),
                  "Escape dismisses the warning popup");
            check(loader->size()==geometry,"closing warnings preserves editor size");
        };
        if (app.arguments().contains("--warning-workspaces")) {
            const auto at=app.arguments().indexOf("--warning-workspaces");
            const auto folder=app.arguments().value(at+2);
            check(!folder.isEmpty() && QDir().mkpath(folder),"workspace evidence path");
            check(editor.open(QUrl::fromLocalFile(app.arguments().value(at+1))),"open project copy");
            win->setProperty("projectHubOpen",false);
            win->resize(1434,890);
            check(QTest::qWaitFor([&]{return !editor.meshBusy() && !editor.assetBusy();},180000),
                  "8K project settles");
            const int count=editor.world().generated ? int(editor.world().generated->diagnostics.size()) : 0;
            std::cout<<"Scene warnings: "<<count<<std::endl;
            check(count>20,"large warning set");
            QMap<QString,QString> assets;
            for (const auto &entry:editor.libraryAssets()) {
                const auto asset=entry.toMap();
                const auto kind=asset.value("kind").toString();
                if (!kind.isEmpty() && !assets.contains(kind)) assets[kind]=asset.value("id").toString();
            }
            check(assets.contains("closed") && assets.contains("open"),"both structure types present");
            bool fit=true;
            for(auto it=assets.cbegin();it!=assets.cend();++it) {
                check(QMetaObject::invokeMethod(win,"openAsset",Q_ARG(QVariant,QVariant(it.value()))),"switch asset");
                QTest::qWait(650);
                auto *panel=visualItem(win->contentItem(),"creationPanel");
                auto *loader=visualItem(win->contentItem(),"assetWorkspaceLoader");
                check(panel && loader && panel->property("kind").toString()==it.key(),"correct editor active");
                std::cout<<it.key().toStdString()<<" panel="<<panel->height()<<" editor="<<loader->height()
                         <<" offset="<<loader->mapToItem(panel,{0,0}).y()<<std::endl;
                win->grabWindow().scaledToWidth(1120,Qt::SmoothTransformation).save(folder+"/"+it.key()+".png");
                fit &= loader->isVisible() && loader->height()>400 &&
                       loader->height()>=panel->height()-1 && loader->mapToItem(panel,{0,0}).y()<=1;
            }
            check(fit,"all editor types retain the full panel height");
            verifyWarnings(folder);
            std::cout<<"PASS "<<assets.size()<<" asset types"<<std::endl;
            return 0;
        }
        if (app.arguments().contains("--structure-road-ui")) {
#include "RoadUi66.h"
        }
        if (app.arguments().contains("--water-macros")) {
            const auto folder=app.arguments().value(app.arguments().indexOf("--water-macros")+1);
            check(QDir().mkpath(folder),"evidence folder");
            auto named=[&](const QString &name){return visualItem(win->contentItem(),name);};
            auto wait=[&]{
                check(QTest::qWaitFor([&]{return !editor.assetBusy() && !editor.meshBusy();},45000),"water scene ready");
                QTest::qWait(250);
            };
            auto click=[&](QString name) {
                auto *item=named(name);
                if(!item || !item->isVisible())std::cout<<"missing "<<name.toStdString()<<std::endl;
                check(item && item->isVisible(),"control visible");
                QTest::mouseClick(win,Qt::LeftButton,Qt::NoModifier,item->mapToScene({item->width()/2,item->height()/2}).toPoint());
                QTest::qWait(180);
            };
            const auto pack=qEnvironmentVariable("WB_REAL_PACK");
            if(!pack.isEmpty())QSettings().setValue("resources/defaultSources",QStringList{pack});
            check(editor.createProject(QUrl::fromLocalFile(settingsRoot.path()),"Hydro",128,128,42,10,4,-60,false),
                  "water test project");
            check(editor.libraryScope()=="project","profiles in project library");
            win->resize(1660,950);win->setProperty("projectHubOpen",false);
            v->setShowInstanceIcons(true);
            v->applyCamera({{"position",QJsonArray{0,78,68}},{"yaw",0.},{"pitch",-47.}});
            wait();
            QTest::mouseMove(win,v->mapToScene({200,200}).toPoint());
            for(int t:{0,1,4,5,6}) {
                editor.setTool(t);
                QTest::qWait(150);
                win->grabWindow().save(folder+QString("/panel-%1.png").arg(t));
            }
            click("tool_water");
            check(editor.placementAsset()=="@water","water panel open");
            auto dropNode=[&](QString type,QPoint destination){
                auto *card=named("waterPlacement_"+type);
                check(card && card->isVisible(),"water card visible");
                const auto start=card->mapToScene({card->width()/2,card->height()/2}).toPoint();
                QTest::mousePress(win,Qt::LeftButton,Qt::NoModifier,start);
                QTest::mouseMove(win,start+QPoint(15,0),35);
                QTest::mouseMove(win,destination,55);
                QTest::mouseRelease(win,Qt::LeftButton,Qt::NoModifier,destination);
                wait();
            };
            const auto sourcePoint=v->mapToScene({v->width()*.32,v->height()*.45}).toPoint();
            QTest::mouseClick(win,Qt::LeftButton,Qt::NoModifier,sourcePoint);
            dropNode("lake",QPoint(30,350));
            check(editor.world().creation.waterNodes.empty(),"click and off-view drop do not place water");
            dropNode("excludeSea",sourcePoint);
            check(editor.world().creation.waterNodes.size()==1 && editor.world().creation.waterNodes.front().excludeSea &&
                  !named("waterSocket_"+editor.selectedNode()),"exclude sea card creates a standalone marker without ports");
            editor.undo(); wait();
            check(editor.world().creation.waterNodes.empty(),"undo removes exclusion");
            editor.redo(); wait();
            check(editor.world().creation.waterNodes.size()==1 && editor.world().creation.waterNodes.front().excludeSea,
                  "redo restores exclusion");
            editor.undo(); wait();
            {
                // Exercise a real mask upload and removal, including an unaffected pool.
                auto &basin=const_cast<wb::World &>(editor.world());
                const auto originalHeights=basin.heights;
                for(int z=-17;z<=17;++z) for(int x=-17;x<=32;++x)
                    basin.heights.set(basin.column(x,z),std::abs(z)<17 &&
                                      (std::abs(x)<17 || (x>20 && x<32)) ? -4 : 10);
                check(editor.setSeaLevel(0),"flood two enclosed basins");
                wait();
                check(basin.block(0,0,0)==wb::Water && basin.block(25,0,0)==wb::Water,"both basins initially submerged");
                check(editor.placeWater(0,0,0,false,{},true),"place exclusion inside first basin");
                wait();
                auto rendered=[&] {
                    return editor.scene() && editor.scene()->generated &&
                           v->renderMetrics()->renderedMeshRevision.load()==editor.scene()->revision;
                };
                check(QTest::qWaitFor(rendered,15000) && editor.scene()->generated->excludedSea &&
                      editor.scene()->generated->excludedSea->contains(0,0) &&
                      basin.block(0,0,0)==wb::Air && basin.block(25,0,0)==wb::Water,
                      "render dry basin alongside untouched sea");
                check(win->grabWindow().save(folder+"/water-exclusion.png"),"capture rendered exclusion");
                editor.undo(); wait();
                check(QTest::qWaitFor(rendered,15000) && !editor.scene()->generated->excludedSea &&
                      basin.block(0,0,0)==wb::Water,"undo removes rendered exclusion and restores sea");
                basin.heights=originalHeights;
                check(editor.setSeaLevel(-60),"restore water fixture");
                wait();
            }
            dropNode("water",sourcePoint);
            check(editor.world().creation.waterNodes.size()==1,"river card creates source");
            const auto first=editor.selectedNode();
            check(editor.creationEdit("patch",{{"kind","waterNodes"},{"id",first},
                {"changes",QVariantMap{{"position",QVariantList{-31,18,0}},{"bed","minecraft:stone"},{"followGround",false},{"width",13},{"depth",4}}}}),"raise source");
            const auto targetPoint=v->mapToScene({v->width()*.67,v->height()*.51}).toPoint();
            dropNode("lake",targetPoint);
            check(editor.world().creation.waterNodes.size()==2,"second source created");
            const auto second=editor.selectedNode();
            check(editor.world().creation.waterNodes.back().basin,"lake placement uses the existing basin");
            auto &terrain=const_cast<wb::World &>(editor.world());
            for(int z=-20;z<=20;++z) for(int x=-48;x<22;++x)
                terrain.heights.set(terrain.column(x,z),18);
            for(int z=-8;z<=8;++z) for(int x=23;x<=39;++x)
                terrain.heights.set(terrain.column(x,z),2);
            check(editor.creationEdit("patch",{{"kind","waterNodes"},{"id",second},
                {"changes",QVariantMap{{"position",QVariantList{31,7,0}},{"bed","minecraft:sand"}}}}),"lower sink");
            wait();
            QSet<QString> badges;
            for(const auto &m:v->gizmoOverlay()["markers"].toList())badges.insert(m.toMap()["kind"].toString());
            check(badges.contains("water") && badges.contains("lake"),"river and lake have distinct viewport symbols");
            win->grabWindow().save(folder+"/water-cards.png");
            QTest::keyClick(win,Qt::Key_Escape);
            check(named("water_x") && named("water_x")->property("value").toInt()==31,
                  "water inspector exposes actual scene position");
            QTest::qWait(220);
            for(const auto &m:v->gizmoOverlay()["markers"].toList())
                check(m.toMap()["kind"]!="water" && m.toMap()["kind"]!="lake","no water icons outside water tool");
            check(!named("waterSocket_"+first) && !named("waterTargetButton"),"no ports or redundant picker");
            click("tool_water");
            wait();
            auto *a=named("waterSocket_"+first),*b=named("waterSocket_"+second);
            check(a && b,"both source sockets");
            auto p=a->mapToScene({10,10}).toPoint(),q=b->mapToScene({10,10}).toPoint();
            QTest::mousePress(win,Qt::LeftButton,Qt::NoModifier,p);
            QTest::mouseMove(win,q,60);
            QTest::mouseRelease(win,Qt::LeftButton,Qt::NoModifier,q);
            wait();
            win->grabWindow().save(folder+"/stream.png");
            check(editor.world().creation.waterEdges.size()==1,"real drag opens river");
            check(wb::waterSystems(editor.world().creation).size()==1,"linked waters grouped");
            editor.setNodeVisible("water-system:"+first,false);wait();
            check(!editor.world().creation.waterNodes.front().enabled &&
                  !editor.world().creation.waterNodes.back().enabled,"hide whole water system");
            editor.undo();wait();
            check(editor.world().creation.waterNodes.front().enabled &&
                  editor.world().creation.waterNodes.back().enabled,"undo group visibility");
            editor.setSelectedNode(first);
            QTest::qWait(180);
            const auto reach=editor.world().creation.waterEdges.front().id;
            editor.setSelectedNode({});
            QTest::qWait(200);
            check(named("waterLinks") && named("waterLinks")->property("linkCount").toInt()==1,
                  "persistent water link with neither endpoint selected");
            auto openReach=[&] {
                auto *left=named("waterSocket_"+first), *right=named("waterSocket_"+second);
                check(left && right,"water sockets available");
                const auto line=v->riverLines().value(reach).toList();
                check(!line.isEmpty(),"automatic reach has a projected centerline");
                const auto mid=v->mapToScene(line[line.size()/2].toPointF());
                QTest::mouseClick(win,Qt::LeftButton,Qt::NoModifier,mid.toPoint());
                QTest::qWait(220);
            };
            openReach();
            win->grabWindow().save(folder+"/water-link-menu.png");
            click("disconnectWater");wait();
            check(editor.world().creation.waterEdges.empty(),"disconnect from viewport");
            editor.undo();wait();
            openReach();
            click("splitWater");
            wait();
            check(editor.world().creation.waterNodes.size()==3 && editor.world().creation.waterEdges.size()==2 &&
                  editor.selectedNode()==editor.world().creation.waterNodes.back().id,"new bend selected");
            editor.undo();wait();
            editor.setSelectedNode(first);
            check(editor.world().creation.waterNodes.size()==2 && editor.world().creation.waterEdges.size()==1,"undo split");
            check(editor.connectWater(first,second)==false,"no duplicate water edge");
            if(auto *dialog=win->findChild<QObject *>("errorDialog"))QMetaObject::invokeMethod(dialog,"close");
            wait();
            check(editor.creationEdit("patch",{{"kind","waterEdges"},{"id",editor.world().creation.waterEdges.front().id},
                {"changes",QVariantMap{{"mode","falls"},{"fallAt",48}}}}),"make waterfall");
            wait();
            click("outline_water-system:"+first);
            wait();
            check(editor.creationDetails()["kind"]=="waterSystems" && named("waterProfile") && named("waterProfile")->isVisible() &&
                  named("water_bedLayers") && named("water_sideWidth") && named("waterSide") &&
                  (!named("water_level") || !named("water_level")->isVisible()),"river profile and materials replace fixed elevation");
            win->grabWindow().save(folder+"/system.png");
            editor.setSelectedNode(first);
            wait();
            win->grabWindow().save(folder+"/waterfall.png");
            const auto waterScene=editor.scene();
            const auto waterRevision=editor.revision();
            const auto originalWater=v->transparentWater();
            click("transparentWaterToggle");
            check(v->transparentWater()!=originalWater && editor.scene()==waterScene &&
                  editor.revision()==waterRevision,"transparent preview leaves world and meshes intact");
            win->grabWindow().save(folder+"/waterfall-toggle.png");
            click("transparentWaterToggle");
            check(v->transparentWater()==originalWater,"restore normal water");
            check(editor.scene()->waterVertices>0,"visible inland water in published scene above sea level");
            const auto shape=editor.world().generated->heights;
            auto *lip=named("waterfallHandle_"+editor.world().creation.waterEdges.front().id);
            check(lip && lip->isVisible(),"manual waterfall can be dragged on the water surface");
            const auto begin=lip->mapToScene({13,13}).toPoint();
            QTest::mousePress(win,Qt::LeftButton,Qt::NoModifier,begin);
            QTest::mouseMove(win,begin+QPoint(74,0),50);
            QTest::mouseRelease(win,Qt::LeftButton,Qt::NoModifier,begin+QPoint(74,0));
            wait();
            check(editor.world().creation.waterEdges.front().fallAt>52 && editor.world().generated->heights!=shape,
                  "move lip downstream in scene");
            editor.undo();wait();
            check(editor.world().generated->heights==shape,"undo moving waterfall");
            editor.undo();wait();
            check(editor.world().creation.waterEdges.front().mode=="auto","undo waterfall");
            editor.redo();wait();
            check(editor.world().generated->heights==shape,"redo waterfall");
            const auto unshaded=editor.world();
            auto waterGraph=[&](QString name,QString top,QString under) {
                check(editor.createPcgGraph(name,true),"create water surface asset");
                auto graph=editor.world().creation.graphs.back();
                graph.nodes.back().parameters["block"]=top;
                graph.nodes.back().parameters["under"]=under;
                check(editor.creationEdit("graph",graph.toJson().toVariantMap()),"set surface layers");
                wait();
                return graph.id;
            };
            const auto sand=waterGraph("浅滩 · 沙子","minecraft:sand","minecraft:stone");
            const auto silt=waterGraph("湖底 · 泥土","minecraft:dirt","minecraft:sand");
            const auto rock=waterGraph("河床 · 石头","minecraft:stone","minecraft:dirt");
            editor.setSelectedNode("water-system:"+first);
            wait();
            click("waterLakeTab");
            wait();
            auto chooseGraph=[&](QString field,QString id) {
                click("waterGraph_"+field+"Button");
                click("waterGraph_"+field+"Choice_"+id);
                wait();
            };
            chooseGraph("bed",silt);
            check(editor.world().creation.waterNodes.back().bedGraph==silt &&
                  editor.world().creation.waterNodes.front().bedGraph.isEmpty() &&
                  editor.world().block(31,2,0)==wb::Dirt && editor.world().block(31,1,0)==wb::Sand,
                  "lake picker applies layered PCG to lake only");
            chooseGraph("shore",sand);
            check(editor.world().creation.waterNodes.back().shoreGraph==sand &&
                  editor.world().block(40,editor.world().height(40,0),0)==wb::Sand,"lake shore picker");
            win->grabWindow().save(folder+"/lake-pcg.png");
            editor.setSelectedNode(second);wait();
            click("waterParent");wait();
            check(named("waterLakeTab")->property("checked").toBool(),"lake opens its own system tab");
            chooseGraph("bed",rock);
            check(editor.world().block(31,2,0)==wb::Stone && editor.world().block(31,1,0)==wb::Dirt,
                  "change lake bed PCG in the same inspector");
            editor.undo();wait();
            check(editor.world().block(31,2,0)==wb::Dirt,"undo only lake bed PCG replacement");
            editor.redo();wait();
            check(editor.world().block(31,2,0)==wb::Stone,"redo lake bed PCG replacement");
            // Painting previously bare shores creates new entries in the sparse
            // height map. Compare actual column heights across the entire map.
            for(int z=unshaded.originZ;z<unshaded.originZ+unshaded.depth;++z)
                for(int x=unshaded.originX;x<unshaded.originX+unshaded.width;++x)
                    if (editor.world().height(x,z)!=unshaded.height(x,z))
                        throw std::runtime_error("lake PCG changed terrain height");
            const auto shadedShape=editor.world().generated->heights;
            editor.setSelectedNode(first);
            wait();
            click("waterIndividual");wait();
            auto waterPatch=[&](const QString &id,QVariantMap changes) {
                check(editor.creationEdit("waterStyle",{{"id",id},{"changes",changes}}),"apply river settings");wait();
            };
            waterPatch(first,{{"width",17}});
            click("waterIndividual");wait();
            check(editor.world().creation.waterNodes.front().width==13,"disable individual restores system");
            waterPatch("water-system:"+first,{{"width",15}});
            click("waterIndividual");wait();
            check(editor.world().creation.waterNodes.front().width==17,"resume retained override");
            click("waterIndividual");wait();
            check(editor.world().creation.waterNodes.front().width==15,"return to updated system");
            waterPatch("water-system:"+first,{{"width",13}});
            auto checkWaterMaterial=[&](QString field,QString id,QString title) {
                auto *picker=named(field);
                check(picker && picker->isVisible() && picker->property("caption").toString()==title,
                      "water material shows its Chinese name");
                const auto ref=picker->property("active").toMap();
                check(ref["name"].toString()==id && ref==editor.materialReference(id),
                      "water material shows current swatch");
                if (!pack.isEmpty()) {
                    const auto thumb=ref["thumbnail"].toString();
                    check(!thumb.isEmpty() && QTest::qWaitFor([&]{
                        auto *image=visualItem(picker,"referenceImage-"+id);
                        return image && image->property("status").toInt()==1 &&
                               image->property("source").toUrl().toString()==thumb;
                    }),"correct water texture loaded");
                }
            };
            const QString bankMaterial=pack.isEmpty()?"minecraft:sand":"minecraft:gravel";
            check(editor.materialReference("minecraft:gravel")["title"]=="沙砾","bundled gravel translation");
            waterPatch("water-system:"+first,{{"side","minecraft:dirt"},{"shore",bankMaterial}});
            editor.setSelectedNode("water-system:"+first);wait();
            checkWaterMaterial("waterBed","minecraft:stone","石头");
            checkWaterMaterial("waterSide","minecraft:dirt","泥土");
            checkWaterMaterial("waterShore",bankMaterial,pack.isEmpty()?"沙子":"沙砾");
            click("waterLakeTab");wait();
            checkWaterMaterial("waterBed","minecraft:sand","沙子");
            click("waterRiverTab");wait();
            waterPatch("water-system:"+first,{{"side",""},{"shore",""}});
            waterPatch("water-system:"+first,{{"side","minecraft:sand"},{"shore","minecraft:dirt"}});
            checkWaterMaterial("waterSide","minecraft:sand","沙子");
            checkWaterMaterial("waterShore","minecraft:dirt","泥土");
            editor.setSelectedNode(first);wait();
            click("waterIndividual");wait();
            waterPatch(first,{{"side","minecraft:dirt"},{"shore",bankMaterial}});
            checkWaterMaterial("waterSide","minecraft:dirt","泥土");
            checkWaterMaterial("waterShore",bankMaterial,pack.isEmpty()?"沙子":"沙砾");
            auto *scroll=named("sceneDetailsScroll")->property("contentItem").value<QObject *>();
            check(scroll,"water details scroll");
            QTest::mouseMove(win,v->mapToScene({200,200}).toPoint());
            scroll->setProperty("contentY",std::max(0.,scroll->property("contentHeight").toDouble()-
                                                       scroll->property("height").toDouble()));
            QTest::qWait(180);
            win->grabWindow().save(folder+"/water-materials.png");
            scroll->setProperty("contentY",0.);
            QTest::qWait(100);
            click("waterIndividual");wait();
            editor.setSelectedNode("water-system:"+first);wait();
            click("waterLakeTab");wait();
            check(editor.creationEdit("waterStyle",{{"id","water-system:"+first},{"basin",true},
                {"changes",QVariantMap{{"shore","minecraft:stone"}}}}),"set lake shore base block");
            wait();
            checkWaterMaterial("waterShore","minecraft:stone","石头");
            editor.undo();wait();
            click("waterRiverTab");wait();
            waterPatch("water-system:"+first,{{"side",""},{"shore",""}});
            const auto profileId=editor.createRiverProfile("",{{"width",13},{"side","minecraft:stone"}});
            wait();
            check(!profileId.isEmpty() && editor.prepareLibraryAsset(profileId),"create native river profile");
            check(QMetaObject::invokeMethod(win,"openAsset",Q_ARG(QVariant,QVariant(profileId))),"open profile tab");
            wait();
            check(named("riverEditor") && named("riverEditor")->isVisible(),"section asset editor visible");
            win->grabWindow().save(folder+"/profile.png");
            auto *grid=named("sectionGrid");
            check(grid && grid->isVisible(),"interactive grid");
            QTest::mouseClick(win,Qt::LeftButton,Qt::NoModifier,grid->mapToScene({grid->width()*.5,grid->height()*.48}).toPoint());
            wait();
            check(!editor.riverProfile(profileId)["depths"].toList().empty(),"paint depth in editor");
            click("riverTool1");
            QTest::mouseClick(win,Qt::LeftButton,Qt::NoModifier,grid->mapToScene({grid->width()*.5,grid->height()*.5+grid->width()/19.}).toPoint());
            wait();
            check(!editor.riverProfile(profileId)["paint"].toMap().empty(),"paint a material in the mirrored bed");
            check(QMetaObject::invokeMethod(win,"activate",Q_ARG(QVariant,QVariant(""))),"return to scene");
            wait();
            waterPatch("water-system:"+first,{{"profileId",profileId},{"useProfile",true}});
            check(!editor.libraryDeleteReason(profileId,{}).isEmpty(),"protect referenced profile");
            check(editor.placeAssetInstance(profileId,-16,19,15),"place a river section asset on terrain");
            wait();
            const auto tributary=editor.selectedNode();
            check(editor.connectWater(tributary,first),"extend established system in reverse");
            wait();
            waterPatch("water-system:"+first,{{"useProfile",false},{"width",11}});
            check(editor.world().creation.waterNodes.back().width==11 &&
                  editor.world().creation.waterNodes.front().width==11 &&
                  editor.world().creation.waterNodes[1].basin,"system changes all river nodes and preserves lake");
            editor.undo();wait();
            editor.undo();wait();
            editor.undo();wait();
            check(editor.world().creation.waterNodes.size()==2,"undo tributary placement");
            waterPatch("water-system:"+first,{{"useProfile",false}});
            auto project=QUrl::fromLocalFile(settingsRoot.filePath("hydro.wbench"));
            QSignalSpy reopenErrors(&editor,&Editor::failure);
            check(editor.save(project) && editor.open(project),"water save and reopen");
            check(reopenErrors.isEmpty(),"standalone copy migrates the profile without stale project-library versions");
            wait();
            check(editor.world().generated->heights==shadedShape,"same river after reopen");
            check(editor.world().creation.waterNodes.back().bedGraph==rock &&
                  editor.world().creation.waterNodes.back().shoreGraph==sand &&
                  editor.world().block(31,2,0)==wb::Stone && editor.world().block(31,1,0)==wb::Dirt,
                  "lake bed and shore PCG survive reopening");
            check(editor.world().creation.waterNodes.front().alternate["width"].toInt()==17 &&
                  !editor.riverProfile(profileId).isEmpty(),"suspended overrides and profile survive reopen");
            editor.setTool(0);
            editor.setRadius(2);
            editor.setStrength(1);
            v->applyCamera({{"position",QJsonArray{-30.5,44.,1.}},{"yaw",0.},{"pitch",-89.}});
            wait();
            const auto center=v->mapToScene({v->width()*.5,v->height()*.5}).toPoint();
            QTest::mouseMove(win,center+QPoint(95,0),50);
            QTest::qWait(90);
            const auto side=v->hit();
            QTest::mouseMove(win,center,50);
            QTest::qWait(90);
            const auto bed=v->hit();
            check(side.valid && bed.valid && side.x!=bed.x && bed.y==14 && bed.block!=wb::Water,
                  "unpressed mouse updates the submerged brush in a water scene");
            win->grabWindow().save(folder+"/bed-hover.png");
            QTest::mouseClick(win,Qt::LeftButton,Qt::ShiftModifier,center);
            wait();
            const int dug=editor.world().height(bed.x,bed.z);
            check(editor.tool()==0 && dug<bed.y && editor.world().block(bed.x,18,bed.z)==wb::Water,
                  "Shift click at the water node deepens bed without stealing the brush");
            editor.undo();wait();
            check(editor.world().height(bed.x,bed.z)==bed.y,"undo submerged brush");
            editor.redo();wait();
            check(editor.save(project) && editor.open(project),"save and reopen brushed river");
            wait();
            check(editor.world().height(bed.x,bed.z)==dug,"edited bed survives reopening");
            {
                // No event processing between strokes: the two submerged samples
                // must accumulate before the first terrain job can publish.
                editor.setTool(0);
                editor.setRadius(2);
                editor.setStrength(1);
                const auto &world = editor.world();
                const int land = world.brushHeight(-40, -36);
                auto lower = [&](int x, int z) {
                    const int y = world.brushHeight(x, z);
                    editor.beginStroke();
                    editor.stamp({true, x, y, z, {float(x), float(y), float(z)}, {0, 1, 0}, wb::Stone}, true);
                    editor.endStroke(true);
                };
                lower(-40, -36);
                check(editor.assetBusy() && world.brushHeight(-40, -36) == land - 1,
                      "land stroke waits for dependent lake generation");
                lower(bed.x, bed.z);
                lower(bed.x, bed.z);
                wait();
                check(world.bedPreview.isEmpty() && world.height(bed.x, bed.z) == dug - 2,
                      "two queued strokes deepen the same river bed twice");
                for (int expected : {dug - 1, dug}) {
                    editor.undo();
                    wait();
                    check(world.height(bed.x, bed.z) == expected && world.brushHeight(-40, -36) == land - 1,
                          "undo removes one queued bed edit and preserves the earlier land stroke");
                }
                editor.undo();
                wait();
                check(world.brushHeight(-40, -36) == land, "undo restores the queued land stroke");
            }
            editor.setTool(-1);
            // Orbit from near terrain to overhead with the same pivot. An
            // active drag must not repeatedly publish new terrain cutouts.
            v->setRawInput(false);
            v->forceActiveFocus();
            editor.setExactRadiusChunks(1);
            v->applyCamera({{"position",QJsonArray{0.,40.,62.}},{"yaw",0.},{"pitch",-6.}});
            wait();
            const QPointF orbitStart(v->width()*.43,v->height()*.30);
            editor.beginPlacement("@water");
            editor.setSelectedNode(first);
            wait();
            check(named("sceneTransformOverlay") && named("sceneTransformOverlay")->width()<=288,
                  "water transform canvas bounded independently of window size");
            const auto wasExact=editor.exactPreviewEnabled();
            check(wasExact,"near camera starts in precise view");
            // Send a single burst to the viewport. Desktop focus changes
            // between queued test events would cancel an active gesture.
            auto orbitEvent=[&](QEvent::Type type,int dy) {
                const auto local=orbitStart+QPointF(0,dy);
                QMouseEvent e(type,local,v->mapToScene(local),v->mapToGlobal(local),
                              type==QEvent::MouseMove?Qt::NoButton:Qt::LeftButton,
                              type==QEvent::MouseButtonRelease?Qt::NoButton:Qt::LeftButton,Qt::AltModifier);
                QCoreApplication::sendEvent(v,&e);
            };
            QSignalSpy cameraUpdates(v,&Viewport::cameraChanged);
            orbitEvent(QEvent::MouseButtonPress,0);
            for(int dy=12;dy<=360;dy+=12) {
                orbitEvent(QEvent::MouseMove,dy);
                check(editor.exactPreviewEnabled()==wasExact,"orbit holds exact view while crossing LOD threshold");
            }
            check(cameraUpdates.size()<5,"coalesce orbit burst before frame");
            std::cout<<"Orbit updates per 30 events: "<<cameraUpdates.size()<<std::endl;
            std::cout<<"Orbit height "<<v->camera().y()<<std::endl;
            check(v->camera().y()>60,"orbit reaches high camera");
            orbitEvent(QEvent::MouseButtonRelease,360);
            wait();
            check(!editor.exactPreviewEnabled(),"orbit releases high precision on settle");
            editor.beginPlacement("");
            editor.setExactRadiusChunks(4);
            check(editor.createPcgGraph("Macro UI",true),"new material graph");
            auto id=editor.pcgGraphs().last().toMap()["id"].toString();
            check(QMetaObject::invokeMethod(win,"openAsset",Q_ARG(QVariant,QVariant(id))),"open material editor");
            wait();
            auto *canvas=named("pcgCanvas"),*card=named("pcgNode_constant");
            check(canvas && card,"macro canvas");
            QTest::mouseClick(win,Qt::RightButton,Qt::NoModifier,card->mapToScene({45,12}).toPoint());
            QTest::qWait(200);click("packMacro");
            win->grabWindow().save(folder+"/macro-create.png");
            click("confirmMacro");
            wait();
            win->grabWindow().save(folder+"/macro-packed.png");
            check(editor.graphMacros(false).size()==1,"stored macro");
            auto def=editor.graphMacros(false).front().toMap();
            const auto exchange=QUrl::fromLocalFile(settingsRoot.filePath("field.wbmacro"));
            check(editor.exportGraphMacro(def,exchange),"export current macro");
            check(editor.importGraphMacro(exchange,true).contains("error") && editor.graphMacros(true).isEmpty(),"type-safe import");
            check(editor.removeGraphMacro(def["id"].toString()),"delete local copy");
            const auto copy=editor.importGraphMacro(exchange,false).value("definition").toMap();
            check(copy.value("id")!=def.value("id") && copy.value("nodes")==def.value("nodes") &&
                  editor.graphMacros(false).size()==1,"file import round trip with new identity");
            check(editor.removeGraphMacro(copy["id"].toString()),"remove imported macro");
            check(editor.graphMacros(false).empty(),"library empty");
            check(editor.save(project) && editor.open(project),"embedded macro round trip");
            wait();
            check(QMetaObject::invokeMethod(win,"openAsset",Q_ARG(QVariant,QVariant(id))),"reopen material graph");
            wait();
            card=named("pcgNode_constant");
            check(card,"macro preserved result id");
            QTest::mouseClick(win,Qt::LeftButton,Qt::NoModifier,card->mapToScene({40,14}).toPoint());
            QTest::qWait(250);click("unpackMacro");wait();
            check(editor.world().creation.graphs.back().nodes.size()==2,"unpacked original nodes");
            auto combined=editor.world().creation.graphs.back();
            combined.nodes={{"a","constant",{{"value",.22},{"uiX",0},{"uiY",0}}},
                {"b","constant",{{"value",.37},{"uiX",0},{"uiY",155}}},
                {"sum","add",{{"uiX",265},{"uiY",64}}},
                {"cap","clamp",{{"min",0},{"max",.72},{"uiX",528},{"uiY",64}}},
                {"out","output_surface",{{"uiX",790},{"uiY",64}}}};
            combined.connections={{"a","value","sum","a"},{"b","value","sum","b"},
                                  {"sum","value","cap","value"},{"cap","value","out","value"}};
            check(editor.creationEdit("graph",combined.toJson().toVariantMap()),"multiple input macro source");
            wait();
            canvas=named("pcgCanvas");
            check(QMetaObject::invokeMethod(canvas,"frame",Q_ARG(QVariant,QVariant(false))),"frame multi input graph");
            QTest::qWait(250);
            const auto nodePoint=[&](const QString &name) {
                auto *item=named("pcgNode_"+name);
                check(item && item->isVisible(),"macro source visible");
                return item->mapToScene({48,13}).toPoint();
            };
            QTest::mouseClick(win,Qt::LeftButton,Qt::NoModifier,nodePoint("sum"));
            QTest::mouseClick(win,Qt::LeftButton,Qt::ShiftModifier,nodePoint("cap"));
            QTest::mouseClick(win,Qt::RightButton,Qt::NoModifier,nodePoint("cap"));
            QTest::qWait(230);click("packMacro");
            auto *alias=named("macroAlias_m0");
            check(alias && alias->isVisible(),"exposed parameter can be named");
            alias->forceActiveFocus();
            for (auto key : QByteArray("blend")) QTest::keyClick(win,key);
            win->grabWindow().save(folder+"/macro-ports.png");
            click("confirmMacro");wait();
            const auto packed=editor.world().creation.graphs.back();
            const auto result=std::find_if(packed.nodes.begin(),packed.nodes.end(),[](const auto &n){return n.id=="cap";});
            check(result!=packed.nodes.end() && result->type=="macro" &&
                  result->parameters["definition"]["fields"].toArray().at(0)["label"]=="blend" &&
                  result->parameters["definition"]["inputs"].toArray().size()==2 &&
                  packed.connections.size()==3 && std::abs(packed.evaluate(0,0,0,0,0)-.59)<.00001,
                  "named field and two external inputs survive real gesture");
            win->grabWindow().save(folder+"/macro-wired.png");
            const auto field=editor.fieldGraph(packed.id);
            wb::PcgGraph child;
            QString err;
            check(wb::PcgGraph::fromJson(QJsonObject::fromVariantMap(field["graph"].toMap()),child,err)
                  && child.nodes.size()==3 && std::abs(child.evaluate(0,0,0,0,0)-.59)<.00001,
                  "subgraph captures only the driving scalar field");
            click("unpackMacro");wait();
            check(editor.world().creation.graphs.back().nodes.size()==5 &&
                  std::abs(editor.world().creation.graphs.back().evaluate(0,0,0,0,0)-.59)<.00001,
                  "unpack retains two external inputs");
            auto addMacro=[&](const QString &key) {
                click("nodeCategory_宏");
                auto *choice=named("pcgAdd_macro_"+key);
                auto *board=named("pcgCanvas");
                check(choice && choice->isVisible() && board,"macro menu entry");
                auto from=choice->mapToScene({45,15}).toPoint();
                auto to=board->mapToScene({board->width()*.54,board->height()*.75}).toPoint();
                QTest::mousePress(win,Qt::LeftButton,Qt::NoModifier,from);
                QTest::mouseMove(win,to,40);
                QTest::mouseRelease(win,Qt::LeftButton,Qt::NoModifier,to);
                wait();
            };
            addMacro(result->parameters["definition"]["id"].toString());
            const auto placedGraph=editor.world().creation.graphs.back();
            check(placedGraph.nodes.size()==6 && placedGraph.nodes.back().type=="macro",
                "drag saved macro into canvas");
            canvas->forceActiveFocus();
            QTest::keyClick(win,Qt::Key_G,Qt::ControlModifier);
            QTest::qWait(260);
            click("confirmMacro");wait();
            check(editor.world().creation.graphs.back().nodes.back().parameters["definition"]["nodes"].toArray().at(0)["type"]=="macro",
                  "keyboard groups a macro");
            canvas->forceActiveFocus();
            QTest::keyClick(win,Qt::Key_G,Qt::ControlModifier|Qt::ShiftModifier);
            wait();
            check(editor.world().creation.graphs.back().nodes.back().parameters["definition"]["nodes"].toArray().size()==2,
                  "keyboard opens one level");
            editor.generateTerrain("",{},4,512);
            check(QTest::qWaitFor([&]{return !editor.generatingTerrain();},30000) &&
                  !editor.world().heights.instances.empty(),"create terrain for macro drop");
            auto dismissBuild=[&]{
                for(auto *window:QGuiApplication::topLevelWindows())
                    if(window!=win && window->title().contains("构建"))window->close();
                win->requestActivate();
                QTest::qWait(380);
            };
            dismissBuild();
            const auto landId=editor.world().heights.instances.back().id;
            check(QMetaObject::invokeMethod(win,"openAsset",Q_ARG(QVariant,QVariant(landId))),"open terrain in graph view");
            win->resize(1920,1000);
            wait();
            const auto before=editor.terrainGraph(landId);
            addMacro("builtin-mask");
            const auto after=editor.terrainGraph(landId);
            check(after["nodes"].toList().size()==before["nodes"].toList().size()+1 &&
                  after["connections"].toList().size()==before["connections"].toList().size()+1 &&
                  editor.terrainPending(landId),"terrain macro inserted before the existing coverage output");
            auto *maskPad=named("isolatePad");
            auto *inspector=named("pcgInspector");
            check(maskPad && maskPad->isVisible() && inspector && inspector->isAncestorOf(maskPad),
                  "terrain macro supports direct positioning in the inspector preview");
            QTest::mouseClick(win,Qt::LeftButton,Qt::NoModifier,
                              maskPad->mapToScene({maskPad->width()*.26,maskPad->height()*.65}).toPoint());
            QTest::qWait(350);
            check(editor.terrainGraph(landId)!=after,"dragging the mask patches the macro instance");
            editor.undo();
            check(editor.terrainGraph(landId)==after,"one undo for both macro center coordinates");
            QTest::qWait(350);
            win->grabWindow().save(folder+"/terrain-macro.png");
            {
                auto *board=named("pcgCanvas");
                check(board && board->isVisible(),"terrain canvas for node picker");
                const auto point=board->mapToScene({35,35}).toPoint();
                auto openMenu=[&]() -> QObject * {
                    QTest::mouseClick(win,Qt::RightButton,Qt::NoModifier,point);
                    QObject *visible=nullptr;
                    check(QTest::qWaitFor([&] {
                        for(auto *item:win->findChildren<QObject *>("pcgAddMenu"))
                            if(item->property("opened").toBool()) {visible=item;return true;}
                        return false;
                    },3000),"open active node menu");
                    return visible;
                };
                auto *picker=openMenu();
                picker->setProperty("dragSpec",QVariantMap{{"type","fractal"},{"name","sample"},{"inputs",QVariantList{}}});
                picker->setProperty("inside",true);
                check(picker->property("opacity").toDouble()==1.,"drag cannot dim node menu");
                QTest::keyClick(win,Qt::Key_Escape);
                check(QTest::qWaitFor([&]{return !picker->property("visible").toBool();}),"dismiss drag");
                editor.setLanguage("en");
                QTest::qWait(200);
                picker=openMenu();
                QTest::qWait(250);
                check(picker->property("opacity").toDouble()==1. && !picker->property("inside").toBool() &&
                      picker->property("dragSpec").isNull(),"reopen picker after interrupted drag");
                win->grabWindow().scaledToWidth(1650,Qt::SmoothTransformation).save(folder+"/picker-en.png");
                QMetaObject::invokeMethod(picker,"close");
                editor.setLanguage("zh-CN");
                QTest::qWait(200);
                check(editor.terrainGraph(landId)==after,"language and picker leave draft intact");
            }
            editor.undo();
            check(editor.terrainGraph(landId)==before,"undo restores previous terrain mask");
            editor.redo();
            check(editor.terrainGraph(landId)==after,"redo restores mask macro");
            editor.generateTerrain(landId,after,0,512);
            check(QTest::qWaitFor([&]{return !editor.generatingTerrain();},30000),"macro terrain build finished");
            dismissBuild();
            const auto &land=editor.world().heights.instances.back();
            check(!editor.terrainPending(landId) && land.coverage && land.coverage->sample(.5,.5)>.98 &&
                  land.coverage->sample(.1,.5)<.01,"soft isolation mask in final build");
            std::cout<<"PASS water and macro UI "<<checks<<std::endl;
            return 0;
        }
        if (app.arguments().contains("--marker-workflow")) {
            const auto folder=app.arguments().value(app.arguments().indexOf("--marker-workflow")+1);
            check(!folder.isEmpty() && QDir().mkpath(folder), "marker evidence folder");
            auto named=[&](QString name){return visualItem(win->contentItem(),name);};
            auto wait=[&]{
                check(QTest::qWaitFor([&]{return !editor.assetBusy() && !editor.meshBusy();},30000),"marker scene ready");
                check(QTest::qWaitFor([&]{return !win->property("autoCloseResources").toBool();},10000),
                    "resource progress closed before marker gesture");
                QTest::qWait(120);
            };
            const auto resource=qEnvironmentVariable("WB_REAL_PACK");
            if (!resource.isEmpty()) QSettings().setValue("resources/defaultSources",QStringList{resource});
            check(editor.createWorld(128,42,12,0,-60,true),"flat marker test ground");
            editor.setTool(-1);
            win->resize(1550,900);
            win->setProperty("projectHubOpen",false);
            wait();
            const auto style=editor.createRiverProfile();
            check(!style.isEmpty(),"create river profile");
            check(QMetaObject::invokeMethod(win,"openAsset",Q_ARG(QVariant,QVariant(style))),"profile tab");
            wait();

            auto clickItem=[&](const QString &key) {
                auto *item=named(key);
                if (!item || !item->isVisible()) {
                    win->grabWindow().save(folder+"/missing-control.png");
                    std::cout<<"missing "<<key.toStdString()<<std::endl;
                }
                check(item && item->isVisible(),"browser control available");
                QTest::mouseClick(win,Qt::LeftButton,Qt::NoModifier,item->mapToScene({item->width()/2,item->height()/2}).toPoint());
                QTest::qWait(150);
            };
            if(!named("assetShelfSearch")->isVisible())clickItem("assetShelfToggle");
            named("assetShelfSearch")->setProperty("text","no-matches-36");
            QTest::qWait(300);
            auto *grid=named("assetShelfGrid");
            QTest::mouseClick(win,Qt::RightButton,Qt::NoModifier,grid->mapToScene({45,50}).toPoint());
            QTest::qWait(250);
            win->grabWindow().save(folder+"/blank-menu.png");
            check(named("createRiverProfileAction") && named("createRiverProfileAction")->isVisible(),"empty space opens create menu");
            QTest::keyClick(win,Qt::Key_Escape);
            named("assetShelfSearch")->setProperty("text","");
            clickItem("assetFilter");
            clickItem("assetFilter_riverProfile");
            clickItem("assetFilter_terrain");
            check(named("assetShelf")->property("filters").value<QJSValue>().toVariant().toList().size()==2,
                  "two filters active without reopening");
            win->grabWindow().save(folder+"/filters.png");
            QTest::keyClick(win,Qt::Key_Escape);
            clickItem("assetShelfToggle");
            check(QMetaObject::invokeMethod(win,"activate",Q_ARG(QVariant,QVariant(QString()))),"scene tab");
            v->setShowInstanceIcons(true);
            v->applyCamera({{"position",QJsonArray{0,85,58}},{"yaw",0.},{"pitch",-53.}});
            wait();
            auto drop=[&](double u,double t){
                check(v->dropAsset(style,v->width()*u,v->height()*t),"drop river profile on ground");
                return editor.selectedNode();
            };
            QTest::qWait(240);
            // Keep the water toolbox open on both sides of the drawer measurement.
            editor.beginPlacement("@water");
            wait();
            const auto viewportSize=v->size();
            auto *shelf=named("assetShelf");
            shelf->setProperty("expanded",true);
            QTest::qWait(260);
            const auto expandedDrawerHeight=shelf->height();
            auto *sourceCard=named("libraryPointer-"+style);
            check(sourceCard && sourceCard->isVisible() && v->size()==viewportSize,
                  "asset drawer opens over the unchanged viewport");
            const auto sourcePos=sourceCard->mapToScene({sourceCard->width()*.5,sourceCard->height()*.5}).toPoint();
            const auto targetPos=v->mapToScene({v->width()*.37,v->height()*.45}).toPoint();
            QTest::mousePress(win,Qt::LeftButton,Qt::NoModifier,sourcePos);
            QTest::mouseMove(win,targetPos);
            check(QTest::qWaitFor([&]{return shelf->property("temporarilyHidden").toBool();},1500),
                  "dragging over the viewport folds the drawer");
            check(QTest::qWaitFor([&]{return shelf->height()<=31;},1500),"drawer settles at toolbar");
            QTest::mouseMove(win,shelf->mapToScene({50,14}).toPoint());
            check(QTest::qWaitFor([&]{return !shelf->property("temporarilyHidden").toBool() &&
                       shelf->height()>=expandedDrawerHeight-1;},1500),
                  "return to drawer restores it");
            QTest::mouseMove(win,targetPos,15);
            check(QTest::qWaitFor([&]{return shelf->property("temporarilyHidden").toBool() &&
                      shelf->height()<=31;},1500),"second hover folds the drawer again");
            QTest::mouseRelease(win,Qt::LeftButton,Qt::NoModifier,targetPos);
            QTest::qWait(260);
            check(!shelf->property("temporarilyHidden").toBool() && shelf->property("expanded").toBool()
                  && v->size()==viewportSize && editor.world().creation.waterNodes.size()==1,
                  "dropping commits once and restores the drawer");
            const auto first=editor.selectedNode();
            shelf->setProperty("expanded",false);
            QTest::qWait(230);
            const auto second=drop(.63,.56);
            check(first!=second && editor.world().creation.waterNodes.size()==2,"two independent nodes");
            wait();
            editor.setSelectedNode(second);
            clickItem("instanceIconsFilter");
            auto boundsChecked=[&] {
                auto *option=named("instanceBoundsToggle");
                check(option && option->isEnabled() && option->isVisible(),"wireframe option stays available");
                return option->property("checked").toBool();
            };
            check(v->showInstanceBounds() && boundsChecked(),"instance bounds default to visible");
            clickItem("instanceIconOption"+QString::number(Viewport::WaterIcons));
            check(!(v->instanceIconOptions() & Viewport::WaterIcons) && !named("waterSocket_"+first),
                  "marker category hides its badges and sockets");
            check(QSettings().value("rendering/instanceIconOptions").toInt()==v->instanceIconOptions(),
                  "view preference persists independently of the project");
            check(v->gizmoOverlay().value("active").toBool(),"hidden icons leave the selected transform usable");
            clickItem("instanceIconOption"+QString::number(Viewport::WaterIcons));
            clickItem("instanceIconOption"+QString::number(Viewport::PortIcons));
            check(!named("waterSocket_"+first) && v->creationOverlay().size()>=2,"hide sockets but keep badges");
            clickItem("instanceIconOption"+QString::number(Viewport::SelectedIconsOnly));
            const auto filtered=v->creationOverlay();
            if(filtered.size()!=1 || filtered.front().toMap().value("id")!=second) {
                qWarning() << v->instanceIconOptions() << first << second << editor.selectedNodes() << filtered;
                win->grabWindow().save(folder+"/filter-failure.png");
            }
            check(filtered.size()==1 && filtered.front().toMap().value("id")==second,"selection-only toggle");
            win->grabWindow().save(folder+"/icon-filter.png");
            clickItem("restoreInstanceIcons");
            check(v->instanceIconOptions()==Viewport::DefaultIcons,"restore category defaults");
            QTest::keyClick(win,Qt::Key_Escape);
            wait();
            clickItem("instanceIconsToggle");
            check(v->creationOverlay().isEmpty() && !named("waterSocket_"+first),"master toggle also hides ports");
            check(v->showInstanceBounds(),"hiding icons preserves instance wireframes");
            clickItem("instanceIconsFilter");
            for(bool expected:{false,true,false}) {
                clickItem("instanceBoundsToggle");
                check(v->showInstanceBounds()==expected && boundsChecked()==expected &&
                      !v->showInstanceIcons() && v->instanceIconOptions()==Viewport::DefaultIcons &&
                      v->creationOverlay().isEmpty(),"wireframes toggle independently with all icons hidden");
            }
            QTest::keyClick(win,Qt::Key_Escape);
            wait();
            clickItem("instanceIconsToggle");
            check(v->showInstanceIcons() && !v->showInstanceBounds(),"restoring icons keeps wireframes hidden");
            clickItem("instanceIconsFilter");
            check(!boundsChecked(),"reopening the menu preserves the wireframe choice");
            clickItem("restoreInstanceIcons");
            check(v->showInstanceIcons() && v->showInstanceBounds() && boundsChecked() &&
                  v->instanceIconOptions()==Viewport::DefaultIcons,"defaults restore both wireframes and icon options");
            QTest::keyClick(win,Qt::Key_Escape);
            wait();
            const int rev=v->iconRevision();
            QTest::mouseMove(win,v->mapToScene({v->width()*.51,v->height()*.51}).toPoint(),10);
            QTest::qWait(50);
            check(v->iconRevision()==rev,"hover does not invalidate projected icons");
            wait();
            {
                // Stress projected markers without rebuilding thousands of channels.
                editor.beginPlacement("@water");
                auto &nodes=const_cast<wb::World &>(editor.world()).creation.waterNodes;
                const auto saved=nodes;
                editor.setSelectedNode(saved.front().id);
                const auto selected=editor.selectedNode();
                v->applyCamera({{"position",QJsonArray{0,85,58}},{"yaw",0.},{"pitch",-53.}});
                for (int i=int(nodes.size());i<4096;++i)
                    nodes.push_back({QString("dense-%1").arg(i),"dense",{float(i%40-20),12,float(i/40%40-20)}});
                v->setInstanceIconOptions(Viewport::WaterIcons|Viewport::CompactIcons|Viewport::PortIcons);
                const auto compact=v->creationOverlay();
                check(!compact.isEmpty() && compact.size()<=96 && compact.first().toMap().value("id")==selected,
                      "dense view is bounded and keeps the selected marker");
                QTest::qWait(150);
                win->grabWindow().save(folder+"/marker-dense.png");
                check(v->denseTargetCount()>1000 && compact.first().toMap().value("scale").toFloat()==1.f &&
                      compact.back().toMap().value("scale").toFloat()<1.f, "compact points survive and dense badges scale");
                check(v->networkSnapshot().value("nodes").toList().size()==compact.size(),
                      "badges and plus controls share one reduced set");
                v->setInstanceIconOptions(Viewport::WaterIcons);
                check(v->creationOverlay().size()==512 && v->networkSnapshot().value("nodes").toList().empty(),
                      "manual mode also has a hard cap");
                nodes=saved;
                nodes.push_back({"probe","probe",{0,12,0}});
                v->setInstanceIconOptions(Viewport::WaterIcons|Viewport::CompactIcons);
                auto probe=[&](int distance,int yaw=0) {
                    v->applyCamera({{"position",QJsonArray{.5,13,distance+.5}},{"yaw",yaw},{"pitch",0}});
                    for(const auto &r:v->creationOverlay())
                        if(r.toMap().value("id")=="probe")return r.toMap().value("scale").toDouble();
                    return 0.;
                };
                const double nearSize=probe(40),midSize=probe(80),farSize=probe(120);
                check(nearSize>midSize && midSize>farSize && farSize>0 &&
                      std::abs(nearSize+farSize-2*midSize)<1e-5 && probe(80,5)==midSize,
                      "marker badge shrinks linearly and keeps size while turning");
                check(probe(248)>.30 && probe(300)<.16 && probe(343)>.01 && probe(343)<.015 &&
                      probe(345)==0, "compact nodes pass the old floor and disappear below one percent");
                auto &ground=const_cast<wb::World &>(editor.world());
                const int h=ground.height(0,8);
                // Direct fixture mutations bypass the editor revision. Invalidate like a project reload.
                ground.heights.set(ground.column(0,8),50);
                emit editor.worldReset();
                check(probe(40)==0,"ridge masks marker badge");
                ground.heights.set(ground.column(0,8),h);
                emit editor.worldReset();
                check(probe(41)>0,"badge returns with clear sight");
                const auto wall=ground.block(0,13,31);
                ground.setBlock(0,13,31,wb::Stone);
                emit editor.worldReset();
                check(probe(85)==0,"single voxel wall masks the badge beyond the old sampling stride");
                ground.setBlock(0,13,31,wall);
                emit editor.worldReset();
                check(probe(86)>0,"visible again after removing a wall");
                nodes=saved;
                auto &scene=ground.creation;
                const auto before=scene;
                for (int i=0;i<2;++i) {
                    wb::PcgGraph graph;
                    graph.id=QString("graph-%1").arg(i);
                    graph.surfaceMaterial=i==1;
                    scene.graphs.push_back(graph);
                    wb::PcgVolume volume;
                    volume.id="volume-"+graph.id;
                    volume.graphId=graph.id;
                    volume.min={float(i*4),15,0};
                    volume.max=volume.min+QVector3D(2,2,2);
                    scene.volumes.push_back(volume);
                    wb::StructureAsset asset;
                    asset.id=QString("icon-%1").arg(i);
                    asset.category=i ? "closed" : "open";
                    scene.assets.push_back(asset);
                    wb::AssetPreset preset;
                    preset.id="preset-"+asset.id;
                    preset.assetId=asset.id;
                    preset.position={float(-4-i*4),16,0};
                    scene.presets.push_back(preset);
                }
                v->setInstanceIconOptions(Viewport::VolumeIcons|Viewport::StructureIcons|Viewport::CompactIcons);
                QHash<QString,QString> glyphs;
                for (const auto &m:v->creationOverlay())
                    glyphs.insert(m.toMap()["id"].toString(),m.toMap()["glyph"].toString());
                check(glyphs["volume-graph-0"]=="graph" && glyphs["volume-graph-1"]=="material" &&
                      glyphs["preset-icon-0"]=="open" && glyphs["preset-icon-1"]=="closed",
                      "scene identifies PCG and structure assets by their shelf glyphs");
                scene=before;
                v->setInstanceIconOptions(Viewport::DefaultIcons);
            }
            {
                // Reproduce a large project's warning count in a small, isolated world.
                auto &generation=const_cast<wb::World &>(editor.world()).generated;
                auto savedGeneration=generation;
                check(bool(savedGeneration),"marker fixture has a generation");
                auto synthetic=std::make_shared<wb::GeneratedCreation>(*savedGeneration);
                synthetic->diagnostics.clear();
                for(int i=0;i<64;++i)
                    synthetic->diagnostics << QString("水系 %1 超出地形范围").arg(i);
                generation=synthetic;
                emit editor.placementChanged();
                check(QMetaObject::invokeMethod(win,"openAsset",Q_ARG(QVariant,QVariant(style))),"reopen profile");
                QTest::qWait(250);
                verifyWarnings(folder);
                generation=savedGeneration;
                emit editor.placementChanged();
                check(!named("sceneWarningsButton")->isVisible(),"footer clears when scene warnings resolve");
            }
            std::cout<<"PASS marker UI "<<checks<<std::endl;
            return 0;
        }
        if (app.arguments().contains("--pcg-performance")) {
            const int at = app.arguments().indexOf("--pcg-performance");
            const auto path = app.arguments().value(at + 1);
            const auto folder = app.arguments().value(at + 2);
            check(!folder.isEmpty() && QDir().mkpath(folder), "evidence directory");
            auto settle = [&] {
                check(QTest::qWaitFor([&] { return !editor.meshBusy() && !editor.assetBusy(); }, 180000),
                      "final scene published");
                const auto frame = v->frameCounter()->load();
                v->update();
                check(QTest::qWaitFor([&] {
                    return v->frameCounter()->load() > frame &&
                           v->renderMetrics()->renderedMeshRevision.load() == editor.scene()->revision &&
                           !v->renderMetrics()->uploadFailed.load();
                }, 60000), "final revision presented");
            };
            auto measure = [&](const char *name, auto action) {
                const auto old = editor.world().generated;
                const auto previous = editor.scene();
                QElapsedTimer timer; timer.start();
                action();
                const auto commit = timer.elapsed();
                settle();
                const auto &generated = editor.world().generated;
                const bool fromHistory = QString::fromLatin1(name).contains("undo") ||
                    QString::fromLatin1(name).contains("redo") || QString::fromLatin1(name).contains("return");
                std::cout << name << " commit " << commit << " visible " << timer.elapsed()
                          << " ms columns " << (fromHistory ? -1ll : old == generated ? 0ll : qint64(generated->evaluatedSurfaceColumns))
                          << " scatter " << (fromHistory ? -1ll : old == generated ? 0ll : qint64(generated->sampledScatterColumns))
                          << " far " << (previous == editor.scene() ? 0 : editor.scene()->updatedFarTiles)
                          << " mesh " << (previous == editor.scene() ? 0 : editor.scene()->buildMilliseconds)
                          << " ms" << std::endl;
            };
            const auto resource = app.arguments().value(at + 3);
            if (!resource.isEmpty()) {
                check(QFileInfo::exists(resource), "project resource pack exists");
                QSettings().setValue("resources/defaultSources", QStringList{resource});
            }
            editor.setTool(-1);
            measure("open", [&] { check(editor.open(QUrl::fromLocalFile(path)), "load project copy"); });
            if (app.arguments().contains("--terrain-graph")) {
                const auto id = editor.world().heights.instances.front().librarySourceId;
                check(!id.isEmpty() && editor.prepareLibraryAsset(id), "open terrain source");
                auto graph = editor.terrainGraph(id);
                auto nodes = graph["nodes"].toList();
                const auto initial = graph;
                const auto ground = editor.world().generated;
                for (int k = 0; k < 3; ++k) {
                    nodes.append(QVariantMap{{"id", "new-" + QString::number(k)}, {"type", "fractal"},
                        {"parameters", QVariantMap{{"seed",42+k},{"uiX",50+k*240},{"uiY",520}}}});
                    graph["nodes"] = nodes;
                    QElapsedTimer timer;
                    timer.start();
                    check(editor.stageTerrain(id,graph), "create draft node");
                    std::cout<<"stage terrain node "<<k<<" "<<timer.nsecsElapsed()/1e6<<" ms"<<std::endl;
                    check(editor.world().generated == ground, "draft leaves scene intact");
                }
                for (int k=0;k<3;++k) editor.undo();
                check(editor.terrainGraph(id)==initial, "terrain draft undo");
                std::cout<<"terrain draft undo restored input"<<std::endl;
                win->resize(2176,920);
                check(QMetaObject::invokeMethod(win, "openAsset", Q_ARG(QVariant, QVariant(id))), "open graph workspace");
                auto named = [&](QString name) {return visualItem(win->contentItem(),name);};
                check(QTest::qWaitFor([&]{return named("terrainInstanceSidebar") && named("terrainAssetViewport") &&
                    named("pcgGraphEditor") && named("pcgCanvas");},10000), "terrain workspace ready");
                auto *side=named("terrainInstanceSidebar"), *preview=named("terrainAssetViewport");
                auto *view=named("pcgGraphEditor"), *canvas=named("pcgCanvas");
                QTest::qWait(600);
                check(side->mapToScene({side->width(),0}).x()<=preview->mapToScene({0,0}).x()+1,
                    "instance controls stay left of preview");
                check(QMetaObject::invokeMethod(canvas,"frame",Q_ARG(QVariant,QVariant(false))), "frame graph");
                QTest::qWait(600);
                win->grabWindow().save(folder+"/terrain-base.png");
                view->setProperty("selected","slope");
                QTest::qWait(1300);
                check(win->grabWindow().save(folder+"/terrain-workspace.png"), "capture terrain workspace");
                auto *card=named("pcgNode_slope");
                check(card && card->isVisible(), "fresh slope selector loads");
                QTest::mouseMove(win,card->mapToScene({70,12}).toPoint());
                QTest::qWait(800);
                check(win->grabWindow().save(folder+"/terrain-tooltip.png"), "capture terrain tooltip");
                QTest::mouseClick(win,Qt::RightButton,Qt::NoModifier,canvas->mapToScene({35,35}).toPoint());
                QTest::qWait(400);
                check(win->grabWindow().save(folder+"/terrain-menu.png"), "capture terrain menu");
                QTest::qWait(150);
                auto *choice=named("pcgAdd_fractal");
                check(choice && choice->isVisible(), "fractal menu entry");
                QElapsedTimer click;
                auto itemPos=choice->mapToScene({45,choice->height()/2}).toPoint();
                QTest::mouseMove(win,itemPos);
                QTest::qWait(60);
                click.start();
                QTest::mousePress(win, Qt::LeftButton, Qt::NoModifier,itemPos);
                std::cout<<"menu press "<<click.elapsed()<<" ms"<<std::endl;
                QTest::mouseRelease(win, Qt::LeftButton, Qt::NoModifier,itemPos);
                std::cout<<"menu handler "<<click.elapsed()<<" ms, parameter ready "<<bool(named("pcgParameter_scale"))<<std::endl;
                check(QTest::qWaitFor([&]{return editor.terrainPending(id) && named("pcgParameter_scale");},5000),
                    "menu click creates node");
                std::cout<<"menu to new node inspector "<<click.elapsed()<<" ms"<<std::endl;
                QTest::qWait(550);
                check(win->grabWindow().save(folder+"/terrain-added.png"), "capture terrain selection");
                auto scrub=[&](Qt::KeyboardModifiers modifiers, bool cancel) {
                    auto *field=named("pcgParameter_scale");
                    check(field && field->isVisible(),"scale field visible");
                    auto point=field->mapToScene({field->width()/2,field->height()/2}).toPoint();
                    const auto value=field->property("value").toInt();
                    QTest::mousePress(win,Qt::LeftButton,modifiers,point,20);
                    auto move=[&](int amount,Qt::KeyboardModifiers keys) {
                        QPointF to=point+QPoint(amount,0);
                        QMouseEvent mouse(QEvent::MouseMove,to,to,win->mapToGlobal(to.toPoint()),Qt::NoButton,Qt::LeftButton,keys);
                        QCoreApplication::sendEvent(win,&mouse);
                    };
                    move(30,modifiers);
                    const int change=field->property("value").toInt()-value;
                    if(cancel) {
                        QTest::keyClick(win,Qt::Key_Escape);
                        move(36,Qt::NoModifier);
                    }
                    QTest::mouseRelease(win,Qt::LeftButton,modifiers,point+QPoint(cancel?36:30,0));
                    QTest::qWait(100);
                    if(cancel) check(named("pcgParameter_scale")->property("value").toInt()==value,
                        "Escape remains cancelled through additional motion");
                    return change;
                };
                const int fine=scrub(Qt::ShiftModifier,true);
                const int normal=scrub(Qt::NoModifier,true);
                const int coarse=scrub(Qt::ControlModifier,false);
                std::cout<<"drag input change "<<fine<<" "<<normal<<" "<<coarse<<std::endl;
                check(fine>0 && normal==10*fine && coarse==10*normal,"three numeric drag rates");
                editor.undo();
                check(editor.terrainPending(id),"undo numeric gesture alone");
                editor.undo();
                check(editor.terrainGraph(id)==initial, "real menu undo");
                editor.redo();
                check(editor.terrainPending(id) && editor.modified(),"redo edit is unsaved");
                const auto prior=editor.terrainGraph(id);
                QTest::mouseClick(win,Qt::RightButton,Qt::NoModifier,named("pcgNode_slope")->mapToScene({70,12}).toPoint());
                QTest::qWait(250);
                win->grabWindow().save(folder+"/node-menu.png");
                QTest::keyClick(win,Qt::Key_Escape);
                auto *category=named("nodeCategory_选区");
                check(category && category->isVisible(),"terrain categories");
                QTest::mouseClick(win,Qt::LeftButton,Qt::NoModifier,category->mapToScene({12,12}).toPoint());
                QTest::qWait(250);
                auto *isolate=named("pcgAdd_isolate");
                check(isolate && isolate->isVisible(),"isolate option");
                const auto from=isolate->mapToScene({50,15}).toPoint();
                const auto to=canvas->mapToScene({canvas->width()*.62,canvas->height()*.8}).toPoint();
                QTest::mousePress(win,Qt::LeftButton,Qt::NoModifier,from);
                QTest::mouseMove(win,to,40);
                QTest::mouseRelease(win,Qt::LeftButton,Qt::NoModifier,to);
                QTest::qWait(700);
                win->grabWindow().save(folder+"/isolate.png");
                auto *pad=named("isolatePad");
                check(pad && pad->isVisible(),"drop selects isolation pad");
                const auto after=editor.terrainGraph(id);
                QString isolateId,outId;
                for(auto item:after["nodes"].toList()) {
                    auto n=item.toMap();
                    if(n["type"]=="isolate")isolateId=n["id"].toString();
                    if(n["type"]=="output_coverage")outId=n["id"].toString();
                }
                bool connected=false;
                for(auto item:after["connections"].toList()) {
                    auto c=item.toMap();
                    if(c["fromNode"]==isolateId && c["toNode"]==outId)connected=true;
                }
                check(connected,"drop feeds instance coverage");
                auto *placed=named("pcgNode_"+isolateId);
                check(placed && (placed->mapToScene({101,16}).toPoint()-to).manhattanLength()<20,"zoomed drop position");
                editor.undo();
                check(editor.terrainGraph(id)==prior,"undo isolation and automatic wiring in one step");
                const auto expected=editor.terrainGraph(id);
                check(editor.save(QUrl()),"save pending library draft");
                check(editor.open(QUrl::fromLocalFile(path)),"reopen project after draft save");
                check(QTest::qWaitFor([&]{return !editor.assetBusy() && !editor.meshBusy();},90000),"reopened editor ready");
                check(editor.prepareLibraryAsset(id),"load saved terrain");
                check(editor.terrainGraph(id)==expected,"library draft survives explicit save and reopen");
                std::cout<<"PASS terrain UI "<<checks<<std::endl;
                return 0;
            }
            auto capture = [&](QString id, QString ref, QString name) {
                editor.selectSceneNode(id, false);
                check(QTest::qWaitFor([&] {
                    auto *item = visualItem(win->contentItem(), "referenceImage-" + ref);
                    return item && item->isVisible() && item->property("status").toInt() == 1;
                }, 15000), "selected reference thumbnail loaded");
                check(win->grabWindow().save(folder + "/" + name + ".png"), "scene reference capture");
            };
            const auto initial = editor.world().creation;
            std::optional<wb::PcgVolume> surface, forest;
            for (const auto &volume : initial.volumes) {
                const auto *g = wb::libraryGraph(initial, volume.graphId);
                if (!g || !volume.enabled || !volume.visible) continue;
                if (g->surfaceMaterial && !surface) surface = volume;
                if (!g->surfaceMaterial && !forest) forest = volume;
            }
            check(surface && forest && !initial.presets.empty(), "fixture contains material, scatter, placement");
            const auto house = initial.presets.front();
            if (!resource.isEmpty()) check(editor.world().assets != nullptr, "real block models restored");
            editor.setTool(-1);
            const auto savedCamera = v->cameraState();
            v->applyCamera({{"position",QJsonArray{house.position.x()-95, house.position.y()+260,
                           house.position.z()+280}}, {"yaw", 18.}, {"pitch", -41.}});
            settle();
            capture(surface->id, surface->graphId, "material");
            capture(forest->id, forest->graphId, "scatter");
            capture(house.id, house.assetId, "placement");
            v->applyCamera(savedCamera);
            settle();
            auto patch = [&](QString id, QString key, QVariant value) {
                check(editor.creationEdit("patch", {{"id",id},{"kind",id==house.id?"presets":"volumes"},
                    {"changes",QVariantMap{{key,value}}}}), "commit project copy changes");
            };
            measure("move", [&] { patch(house.id,"position",QVariantList{house.position.x()+1,
                house.position.y(),house.position.z()}); });
            measure("move-undo", [&] { editor.undo(); });
            editor.selectSceneNode(surface->id, false);
            measure("rename", [&] { patch(surface->id,"name",surface->name + "_test"); });
            measure("rename-undo", [&] { editor.undo(); });
            measure("material", [&] { patch(surface->id,"seed",(surface->seed+1)%1000000); });
            measure("material-undo", [&] { editor.undo(); });
            check(initial == editor.world().creation, "material undo restored project");
            measure("material-redo", [&] { editor.redo(); });
            check(initial != editor.world().creation, "material redo applied");
            measure("material-return", [&] { editor.undo(); });
            auto patchVolume = *surface;
            patchVolume.id = "local-material-benchmark";
            patchVolume.name = "局部材质测试";
            patchVolume.min = {-32,-63,-32}; patchVolume.max = {32,319,32};
            patchVolume.seed += 2;
            measure("local-material", [&] {
                check(editor.creationEdit("add",{{"kind","volumes"},
                    {"changes",patchVolume.toJson().toVariantMap()}}), "add local surface layer");
            });
            check(editor.world().generated->evaluatedSurfaceColumns < 50000,
                  "overlapping layer only refreshes its own footprint plus tile border");
            measure("local-material-undo", [&] {editor.undo();});
            editor.selectSceneNode(forest->id, false);
            measure("scatter", [&] { patch(forest->id,"seed",(forest->seed+1)%1000000); });
            measure("scatter-undo", [&] { editor.undo(); });
            check(initial == editor.world().creation, "round-trip all changes");
            editor.addSculptLayer();
            settle();
            editor.setTool(0);
            editor.setStrength(4);
            const int h = editor.world().height(0,0);
            measure("brush", [&] {
                editor.beginStroke();
                editor.stamp({true,0,h,0,{},{0,1,0},wb::Grass},false);
                editor.endStroke();
            });
            check(editor.world().height(0,0) != h, "local brush applied");
            measure("brush-undo", [&] { editor.undo(); });
            check(editor.world().height(0,0) == h, "local brush reverted");
            const auto &points = editor.world().generated->scatterPoints;
            check(!points.empty(), "tree editing fixture");
            const auto tree = points[points.size()/2];
            const int tx = int(tree.x()), tz = int(tree.z()), ground = editor.world().height(tx,tz);
            const auto original = editor.world().generated;
            measure("forest-brush", [&] {
                editor.beginStroke();
                editor.stamp({true,tx,ground,tz,{},{0,1,0},wb::Grass},false);
                editor.endStroke();
            });
            check(editor.world().height(tx,tz) != ground, "tree brush applied");
            auto full = editor.world();
            QString error;
            check(full.rebuildCreation(error) &&
                  full.generated->scatterPoints == editor.world().generated->scatterPoints &&
                  full.generated->cells == editor.world().generated->cells &&
                  full.generated->objectCells == editor.world().generated->objectCells,
                  "tree contact matches independent rebuild");
            measure("forest-undo", [&] { editor.undo(); });
            check(editor.world().height(tx,tz) == ground && editor.world().generated->cells == original->cells,
                  "tree brush undo restores cells");
            return 0;
        }
        if (app.arguments().contains("--drops-only")) {
            QTemporaryDir files;
            const auto project = QUrl::fromLocalFile(files.filePath("中文 project.wbench"));
            check(editor.save(project), "save drop fixture");
            auto drop = [&](const QList<QUrl> &urls, QPoint point) {
                QMimeData mime;
                mime.setUrls(urls);
                QDragEnterEvent enter(point, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
                QCoreApplication::sendEvent(win, &enter);
                check(enter.isAccepted(), "native drag accepted");
                QDropEvent event(point, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
                QCoreApplication::sendEvent(win, &event);
                check(event.isAccepted(), "native drop accepted");
            };
            drop({project}, v->mapToScene({v->width() * .5, v->height() * .5}).toPoint());
            check(QTest::qWaitFor([&] { return editor.projectPath() == project.toLocalFile() &&
                      !win->findChild<QObject *>("projectLoading")->property("visible").toBool(); }, 15000),
                  "project drop opens native project");
            check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 15000), "project settles");
            auto *shelf = win->findChild<QQuickItem *>("assetShelf");
            check(shelf, "asset library exists");
            shelf->setProperty("expanded", true);
            QTest::qWait(250);
            const auto folder = files.filePath("地貌 folder");
            check(QDir().mkpath(folder), "create dropped directory");
            QImage gray(8, 8, QImage::Format_Grayscale8);
            gray.fill(Qt::black);
            check(gray.save(folder + "/A.png") && gray.save(files.filePath("B.png")),
                  "create file and folder assets");
            drop({QUrl::fromLocalFile(folder), QUrl::fromLocalFile(files.filePath("B.png"))},
                 shelf->mapToScene({shelf->width() * .5, shelf->height() * .5}).toPoint());
            check(editor.world().heights.instances.size() == 2,
                  "mixed file and folder drop imports both assets");
            std::cout << checks << " drop checks passed\n";
            return 0;
        }
        if (app.arguments().contains("--preferences-only")) {
            win->requestActivate();
            check(QTest::qWaitForWindowActive(win), "active scene for mouse navigation");
            v->forceActiveFocus();
            check(QTest::qWaitFor([&] {
                return v->hasActiveFocus() && !editor.commandBusy() && !editor.meshBusy() &&
                       v->renderMetrics()->renderedMeshRevision.load()==editor.scene()->revision;
            },15000), "navigation viewport has presented the initial terrain");
            checkNavigation(v,v);
            editor.setShortcut("focus", "Ctrl+Space");
            check(editor.shortcut("assetLibrary") == "Shift+Space",
                  "upgrade preserves custom Ctrl Space owner");
            editor.setShortcut("assetLibrary", "Alt+B");
            check(editor.shortcut("assetLibrary") == "Alt+B", "upgrade preserves custom asset shortcut");
            editor.setShortcut("assetLibrary", "");
            check(editor.shortcut("assetLibrary").isEmpty(), "upgrade preserves explicit unbinding");
            editor.resetShortcuts();
            check(editor.shortcut("assetLibrary") == "Ctrl+Space", "reset adopts UE default");
            {
                QTemporaryDir temp;
                const auto file=QUrl::fromLocalFile(temp.filePath("我的布局.json"));
                editor.setShortcut("focus","Alt+J");
                editor.setShortcut("toolCycle","");
                editor.setShortcut("orbit","Ctrl+Alt+LeftButton");
                editor.setShortcut("orbitCursor","");
                editor.setShortcut("flyForward","I");
                editor.setShortcut("flyFast","Ctrl");
                check(editor.exportShortcuts(file),"export portable keymap");
                editor.resetShortcuts();
                check(editor.importShortcuts(file) && editor.shortcut("toolCycle").isEmpty() &&
                      editor.shortcut("focus")=="Alt+J" && editor.shortcut("orbit")=="Ctrl+Alt+LeftButton" &&
                      editor.shortcut("orbitCursor").isEmpty() && editor.shortcut("flyForward")=="I" &&
                      editor.shortcut("flyFast")=="Ctrl","keymap round trip retains gestures and explicit unbindings");
                QFile bad(file.toLocalFile());
                check(bad.open(QIODevice::WriteOnly),"bad preset fixture");
                bad.write(R"({"schema":1,"name":"collision","bindings":{"focus":"Ctrl+S"}})");
                bad.close();
                {
                    const QSignalBlocker blockModalError(&editor);
                    check(!editor.importShortcuts(file) && editor.shortcut("focus")=="Alt+J","invalid preset rollback");
                    for (const auto &entry : {R"("orbit":"MiddleButton")", R"("orbit":"LeftButton")",
                                              R"("pan":"Ctrl+P")", R"("flyForward":"A")", R"("flyUp":"Shift+W")"}) {
                        check(bad.open(QIODevice::WriteOnly), "write invalid navigation fixture");
                        bad.write(QByteArray(R"({"schema":1,"name":"invalid","bindings":{)") + entry + "}}");
                        bad.close();
                        check(!editor.importShortcuts(file) && editor.shortcut("orbit")=="Ctrl+Alt+LeftButton",
                              "gesture type and contextual conflicts reject the entire preset");
                    }
                }
                check(bad.open(QIODevice::WriteOnly),"old keymap fixture");
                bad.write(R"({"schema":1,"name":"legacy","bindings":{"save":"Alt+J","focus":""}})");
                bad.close();
                check(editor.importShortcuts(file) && editor.shortcut("save")=="Alt+J" &&
                      editor.shortcut("focus").isEmpty() && editor.shortcut("pan")=="MiddleButton",
                      "legacy keymaps retain custom keys and receive Worldbench navigation");
                editor.resetShortcuts();
                const auto presets=editor.shortcutPresets();
                const auto blender = QUrl::fromLocalFile(QCoreApplication::applicationDirPath()+"/keymaps/blender.json");
                check(presets.size()>=3 && editor.importShortcuts(blender),"discover and load Blender");
                auto toolKey = [&](Qt::Key key, int tool) {
                    // An intervening tool panel can take focus. Send each shortcut
                    // once, to the same active viewport used for manual editing.
                    if (!win->isActive()) win->requestActivate();
                    check(QTest::qWaitForWindowActive(win), "active scene before Blender shortcut");
                    v->forceActiveFocus();
                    check(QTest::qWaitFor([&] {
                        return win->isActive() && v->hasActiveFocus() && !editor.commandBusy();
                    }), "viewport ready for tool shortcut");
                    const auto previous = editor.tool();
                    const auto active = win->isActive();
                    const auto focused = v->hasActiveFocus();
                    QTest::keyClick(win, key);
                    if (editor.tool() != tool)
                        std::cerr << "Blender key " << int(key) << " expected " << tool
                                  << " from " << previous << " got " << editor.tool()
                                  << " active=" << active << " focused=" << focused
                                  << " busy=" << editor.commandBusy() << " gizmo=" << v->gizmoMode()
                                  << " sceneInput=" << win->property("sceneInput").toBool() << std::endl;
                    check(editor.tool() == tool, "Blender tool shortcut");
                };
                toolKey(Qt::Key_E, 0);
                toolKey(Qt::Key_F, 1);
                toolKey(Qt::Key_B, 4);
                toolKey(Qt::Key_S, 5);
                toolKey(Qt::Key_M, 6);
                toolKey(Qt::Key_W, -1);
                check(editor.exportShortcuts(file) && editor.importShortcuts(file) &&
                      editor.shortcut("scaleGizmo")=="S" && editor.shortcut("toolSmooth")=="S",
                      "shared Blender key survives export and import");
                for(const auto &row:presets) check(editor.importShortcuts(row.toMap()["url"].toUrl()),"load shipped keymap");
                editor.resetShortcuts();
            }
            auto *shelf = win->findChild<QQuickItem *>("assetShelf");
            check(shelf, "asset shelf exists");
            win->requestActivate();
            check(QTest::qWaitForWindowActive(win) && editor.shortcut("assetLibrary")=="Ctrl+Space" &&
                  !shelf->property("expanded").toBool(),"default shortcut and collapsed shelf after presets");
            v->forceActiveFocus();
            QTest::keyClick(win, Qt::Key_Space, Qt::ControlModifier);
            check(QTest::qWaitFor([&]{return shelf->property("expanded").toBool() && shelf->height()>150;}),
                  "Ctrl Space opens shelf");
            QTest::keyClick(win, Qt::Key_Space, Qt::ControlModifier);
            check(QTest::qWaitFor([&]{return !shelf->property("expanded").toBool() && shelf->height()<=31;}),
                  "Ctrl Space closes shelf");
            auto *settings = win->findChild<QObject *>("settingsContent");
            auto *dialog = win->findChild<QObject *>("editorSettingsDialog");
            check(settings && dialog, "preferences window exists");
            QFile icons(":/NodePaths.js");
            check(icons.open(QIODevice::ReadOnly),"icon catalog");
            QJSEngine iconScript;
            auto library=QString::fromUtf8(icons.readAll()).replace(".pragma library","");
            auto paths=iconScript.evaluate(library+"\nicons").toVariant().toMap();
            QSet<QString> keys{"macro"},unique;
            for(const auto &entry:editor.terrainTypes())keys.insert(entry.toMap()["type"].toString());
            for(const auto &entry:editor.pcgNodeTypes())keys.insert(entry.toMap()["type"].toString());
            for(const auto &key:keys) {
                const auto path=paths.value(key).toString();
                check(!path.isEmpty() && !unique.contains(path),"node needs its own icon");
                unique.insert(path);
            }
            auto *languages=win->findChild<QObject *>("languageBox");
            auto *heading=win->findChild<QObject *>("preferencesHeading");
            check(languages && languages->property("count").toInt()>=2 && heading,"translation menu");
            const auto modified=editor.modified();
            editor.setLanguage("en");
            check(heading->property("text")=="Preferences" && QSettings().value("interface/language")=="en" &&
                  QCoreApplication::translate("Node","晶格化")=="Crystallize","switch live and persist");
#ifdef Q_OS_WIN
            auto *renderer = win->findChild<QObject *>("rendererMode");
            auto *rendererBadge = win->findChild<QQuickItem *>("rendererStatusButton");
            const bool wickedLaunch = qEnvironmentVariableIntValue("WB_DX12_INTEROP") == 2 &&
                                      qEnvironmentVariableIntValue("WB_DX12_PRESENT") == 1;
            const int initialMode = wickedLaunch ? (qEnvironmentVariableIntValue("WB_DX12_RAYTRACING") == 1 ? 2 : 1) : 0;
            check(renderer && rendererBadge && rendererBadge->isVisible() &&
                      renderer->property("count").toInt() == 3 &&
                      renderer->property("currentIndex").toInt() == initialMode && v->rendererMode() == initialMode &&
                      !QSettings().contains("rendering/rendererMode"),
                  "startup mode is available without writing a renderer preference");
            check(initialMode || renderer->property("currentText") == "Qt (default)",
                  "the default renderer label follows the language");
#endif
            editor.setLanguage("invalid");
            check(editor.language()=="en"&&QCoreApplication::translate("Node","自定义内容")=="自定义内容",
                  "missing key and unknown pack fall back safely");
            editor.setLanguage("zh-CN");
            check(heading->property("text")=="偏好设置" && editor.modified()==modified,"restore without editing project");
            {
                QTemporaryDir contributed;
                check(contributed.isValid(),"temporary language folder");
                auto writePack=[&](QString name,QJsonObject object) {
                    QFile file(contributed.filePath(name));
                    check(file.open(QIODevice::WriteOnly)&&file.write(QJsonDocument(object).toJson())>0,
                          "save example translation");
                };
                const QJsonObject pack{{"code","es"},{"name","Español"},
                    {"translations",QJsonObject{{"晶格化","Cristalizar"},{"高度输出",""}}}};
                writePack("es.json",pack);
                writePack("wrong.json",pack);
                writePack("bad.json",QJsonObject{{"code","bad"},{"name","empty"}});
                Language external{QDir(contributed.path())};
                check(external.codes().count("es")==1 && !external.codes().contains("bad") &&
                      external.select("es",false) && QCoreApplication::translate("Node","晶格化")=="Cristalizar" &&
                      QCoreApplication::translate("Node","高度输出")=="高度输出","community file and missing keys");
                check(!external.select("unknown",false)&&external.current()=="es","bad pack keeps active language");
            }
            check(editor.physicalMemoryGiB() > 0 && editor.terrainMemoryPercent() == 50 &&
                      std::abs(editor.terrainMemoryGiB() * 2 - editor.physicalMemoryGiB()) < .00001,
                  "default budget uses half the detected physical memory");
            const auto blenderMap = QUrl::fromLocalFile(QCoreApplication::applicationDirPath()+"/keymaps/blender.json");
            check(editor.shortcut("pan")=="MiddleButton" && editor.shortcut("orbit")=="Alt+LeftButton",
                  "Worldbench defaults to middle pan and Alt-left center orbit");
            for (bool blender : {false, true}) {
                if (blender) check(editor.importShortcuts(blenderMap), "switch to Blender for real drags");
                for (bool shift : {false, true}) {
                    v->resetCamera();
                    const auto start = v->mapToScene({v->width()*.56, v->height()*.58}).toPoint();
                    const auto end = start + QPoint(23, 12);
                    const auto mods = shift ? Qt::ShiftModifier : Qt::NoModifier;
                    const auto before = v->viewProjection();
                    const auto camera = v->camera();
                    QTest::mousePress(win, Qt::MiddleButton, mods, start);
                    const auto pivot = v->orbitPivot();
                    check(v->hit().valid && pivot == v->hit().position && camera == v->camera(),
                          "middle press anchors the off-center hit without a snap");
                    QMouseEvent move(QEvent::MouseMove, end,
                                     win->mapToGlobal(end), Qt::NoButton, Qt::MiddleButton, mods);
                    QCoreApplication::sendEvent(win, &move);
                    QTest::mouseRelease(win, Qt::MiddleButton, mods, end);
                    const auto delta = v->camera() - camera;
                    check(delta.length() > .01, "middle drag moves camera");
                    if (shift == blender) {
                        check((v->orbitPivot() - pivot - delta).length() < .001, "pan translates pivot with camera");
                        check((before.column(0) - v->viewProjection().column(0)).length() < .001,
                              "pan never rotates the view");
                    } else {
                        const auto clip = QVector4D(pivot, 1);
                        check(v->orbitPivot() == pivot &&
                              ((before * clip).toVector3DAffine() -
                               (v->viewProjection() * clip).toVector3DAffine()).length() < .001,
                              "orbit keeps the picked point at the same screen position");
                    }
                }
            }
            editor.resetShortcuts();
            {
                const auto origin = v->mapToScene({v->width()*.56, v->height()*.58}).toPoint();
                const auto end = origin + QPoint(34, 10);
                auto drag = [&](Qt::MouseButton button, Qt::KeyboardModifiers mods) {
                    QTest::mousePress(win, button, mods, origin);
                    QMouseEvent move(QEvent::MouseMove, end, win->mapToGlobal(end), Qt::NoButton, button, mods);
                    QCoreApplication::sendEvent(win, &move);
                    QTest::mouseRelease(win, button, mods, end);
                };
                v->resetCamera();
                const auto before = v->cameraState();
                drag(Qt::LeftButton, Qt::AltModifier);
                check(v->cameraState()["position"] != before["position"] && v->cameraState()["yaw"] != before["yaw"],
                      "Alt-left rotates and moves the camera");
                const auto after = v->cameraState();
                editor.setShortcut("orbit", "Ctrl+MiddleButton");
                drag(Qt::LeftButton, Qt::AltModifier);
                check(v->cameraState() == after, "rebinding disables Alt-left");
                drag(Qt::MiddleButton, Qt::ControlModifier);
                check(v->cameraState()["position"] != after["position"] && v->cameraState()["yaw"] != after["yaw"],
                      "remapped orbit responds to the exact modifier");
                const auto dollyStart = v->cameraState();
                drag(Qt::RightButton, Qt::AltModifier);
                check(v->cameraState()["position"] != dollyStart["position"] && v->cameraState()["yaw"] == dollyStart["yaw"],
                      "dolly moves without rotation");
                editor.setShortcut("look", "Shift+RightButton");
                editor.setShortcut("flyUp", "F");
                const auto lookStart = v->cameraState();
                drag(Qt::RightButton, Qt::NoModifier);
                check(v->cameraState() == lookStart, "the old look binding is inactive");
                drag(Qt::RightButton, Qt::ShiftModifier);
                check(v->cameraState()["position"] == lookStart["position"] && v->cameraState()["yaw"] != lookStart["yaw"],
                      "custom look rotates in place");
                QTest::mousePress(win, Qt::RightButton, Qt::ShiftModifier, origin);
                const auto flightStart = v->camera();
                QTest::keyPress(win, Qt::Key_F);
                check(QTest::qWaitFor([&]{return v->camera().y() > flightStart.y()+.01f;},2000) &&
                      v->camera().x() == flightStart.x() && v->camera().z() == flightStart.z(),
                      "a remapped flight key takes priority over focus only during navigation");
                QTest::mouseRelease(win, Qt::RightButton, Qt::ShiftModifier, origin);
                QTest::keyRelease(win, Qt::Key_F);
                const auto stopped = v->camera();
                QTest::qWait(80);
                check(v->camera()==stopped, "releasing remapped look cancels flight");
                editor.resetShortcuts();
            }
            v->resetCamera();
#ifdef Q_OS_WIN
            check(QMetaObject::invokeMethod(rendererBadge, "clicked") && settings->property("page") == "performance" &&
                      dialog->property("visible").toBool(), "renderer badge opens performance preferences");
            {
                const auto camera = v->cameraState();
                const auto modifiedBefore = editor.modified();
                Viewport other;
                auto chooseRenderer = [&](int mode) {
                    check(QMetaObject::invokeMethod(renderer, "activated", Q_ARG(int, mode)) &&
                              v->rendererMode() == mode && other.rendererMode() == mode &&
                              renderer->property("currentIndex").toInt() == mode &&
                              QSettings().value("rendering/rendererMode", -1).toInt() == mode,
                          "explicit renderer choice persists and reaches existing viewports");
                };
                chooseRenderer(1);
                chooseRenderer(2);
                check(rendererBadge->property("text") == "Wicked 加载中" &&
                          renderer->property("currentText") == "Wicked Engine + 硬件光追",
                      "requesting DXR does not claim a ray-traced frame");
                Viewport openedLater;
                check(openedLater.rendererMode() == 2, "new viewports inherit an explicit renderer choice");
                openedLater.setRendererMode(17);
                check(v->rendererMode() == 2 && QSettings().value("rendering/rendererMode").toInt() == 2,
                      "invalid renderer does not change the preference");
                chooseRenderer(0);
                check(openedLater.rendererMode() == 0 && rendererBadge->property("text") == "Qt" &&
                          editor.modified() == modifiedBefore && camera == v->cameraState(),
                      "returning to Qt preserves project and camera state");
            }
#else
            settings->setProperty("page", "performance");
            QMetaObject::invokeMethod(dialog, "open");
#endif
            QTest::qWait(100);
            auto *budgetInput = win->findChild<QObject *>("terrainMemoryPercent");
            check(budgetInput && budgetInput->setProperty("value", 35) &&
                      QMetaObject::invokeMethod(budgetInput, "valueModified") &&
                      editor.terrainMemoryPercent() == 35,
                  "performance control changes work budget");
            {
                Editor other;
                check(other.terrainMemoryPercent() == 35 &&
                          other.terrainMemoryBytes() == editor.terrainMemoryBytes(),
                      "budget preference persists across editor restart");
            }
            editor.setTerrainMemoryPercent(5);
            editor.setTerrainMemoryPercent(50);
            check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 30000),
                  "changing budget during build settles with current allowance");
            auto *resetBudget = win->findChild<QObject *>("resetTerrainMemory");
            editor.setTerrainMemoryPercent(35);
            check(resetBudget && QMetaObject::invokeMethod(resetBudget, "clicked") &&
                      editor.terrainMemoryPercent() == 50,
                  "budget reset restores half-memory default");
            settings->setProperty("page", "shortcuts");
            QMetaObject::invokeMethod(dialog, "open");
            QTest::qWait(120);
            auto capture = [&](const QString &action, const QString &label) {
                check(QMetaObject::invokeMethod(settings, "recordShortcut", Q_ARG(QVariant, action),
                                                Q_ARG(QVariant, label)),
                      "open key recorder");
                QTest::qWait(150);
                check(editor.shortcutRecording(), "recording intercepts keys before shortcuts");
            };
            auto click = [&](const QString &name) {
                auto *button = visualItem(win->contentItem(), name);
                check(button, "shortcut dialog button exists");
                QTest::mouseClick(win, Qt::LeftButton, Qt::NoModifier,
                                  button->mapToScene({button->width() / 2, button->height() / 2}).toPoint());
                QTest::qWait(150);
            };
            auto *combo = visualItem(win->contentItem(), "shortcutPresets");
            check(combo && combo->property("currentText").toString()=="Worldbench", "detect default keymap");
            const auto maps = editor.shortcutPresets();
            int blenderIndex = -1;
            for (int i=0; i<maps.size(); ++i)
                if (maps[i].toMap()["name"]=="Blender") blenderIndex=i;
            auto selectMap = [&](int index) {
                check(index>=0 && QMetaObject::invokeMethod(combo,"activated",Q_ARG(int,index)), "select keymap");
                QTest::qWait(80);
            };
            selectMap(blenderIndex);
            check(editor.shortcut("toolNavigate")=="W" && combo->property("currentText").toString()=="Blender",
                  "selection applies Blender immediately");
            editor.setShortcut("save","Alt+J");
            check(combo->property("currentIndex").toInt()==maps.size(), "editing selects custom");
            click("restoreShortcutPreset");
            check(editor.shortcut("save")=="Ctrl+S" && combo->property("currentText").toString()=="Blender",
                  "restore returns to Blender");
            selectMap(0);
            selectMap(int(maps.size()));
            check(editor.shortcut("save")=="Alt+J" && editor.shortcut("toolNavigate")=="W",
                  "custom bindings survive preset switches");
            selectMap(0);
            auto *saveBinding = visualItem(win->contentItem(), "shortcutBind-save");
            check(saveBinding && saveBinding->property("text").toString() == "Ctrl+S",
                  "Save All row displays the default shortcut");
            click("shortcutBind-save");
            auto *candidate = visualItem(win->contentItem(), "shortcutCandidate");
            check(editor.shortcutRecording() && candidate && candidate->property("text").toString() == "Ctrl+S",
                  "Save All row opens the recorder with its own binding");
            click("shortcutCancel");
            auto recordMouse = [&](Qt::MouseButton button, Qt::KeyboardModifiers mods) {
                auto *pad = visualItem(win->contentItem(), "shortcutMousePad");
                check(pad && pad->isVisible(), "mouse recorder is visible");
                QTest::mouseClick(win, button, mods, pad->mapToScene({pad->width()/2,pad->height()/2}).toPoint());
            };
            capture("orbit", "环绕");
            recordMouse(Qt::MiddleButton, Qt::ControlModifier | Qt::ShiftModifier);
            click("shortcutSave");
            check(editor.shortcut("orbit") == "Ctrl+Shift+MiddleButton", "record modifiers and a mouse button");
            capture("pan", "平移");
            recordMouse(Qt::MiddleButton, Qt::ControlModifier | Qt::ShiftModifier);
            click("shortcutSave");
            check(editor.shortcut("pan") == "MiddleButton" && !editor.shortcut("orbit").isEmpty(),
                  "mouse conflict waits for confirmation");
            click("shortcutSave");
            check(editor.shortcut("pan") == "Ctrl+Shift+MiddleButton" && editor.shortcut("orbit").isEmpty(),
                  "confirmed mouse conflict only unbinds the previous action");
            capture("flyForward", "漫游前进");
            QTest::keyClick(win, Qt::Key_F);
            click("shortcutSave");
            check(editor.shortcut("flyForward")=="F" && editor.shortcut("focus")=="F",
                  "flight context can share regular command keys");
            capture("flyFast", "漫游加速");
            QTest::keyClick(win, Qt::Key_Control);
            click("shortcutSave");
            check(editor.shortcut("flyFast")=="Ctrl", "record a standalone boost modifier");
            editor.resetShortcuts();
            capture("assetLibrary", "资产库");
            QTest::keyClick(win, Qt::Key_S, Qt::ControlModifier);
            check(editor.projectPath().isEmpty(), "recording Ctrl S does not save");
            click("shortcutSave");
            check(editor.shortcut("assetLibrary") == "Ctrl+Space" && editor.shortcut("save") == "Ctrl+S",
                  "conflict changes nothing before confirm");
            click("shortcutCancel");
            check(!editor.shortcutRecording() && editor.shortcut("save") == "Ctrl+S",
                  "cancel conflict preserves original binding");
            capture("assetLibrary", "资产库");
            QTest::keyClick(win, Qt::Key_S, Qt::ControlModifier);
            click("shortcutSave");
            click("shortcutSave");
            check(editor.shortcut("assetLibrary") == "Ctrl+S" && editor.shortcut("save").isEmpty(),
                  "confirm conflict unbinds old owner");
            auto *assetBinding = visualItem(win->contentItem(), "shortcutBind-assetLibrary");
            check(assetBinding && assetBinding->property("text").toString() == "Ctrl+S" &&
                      saveBinding->property("text").toString() != "Ctrl+S",
                  "shortcut rows refresh after conflict reassignment");
            {
                Editor other;
                check(other.shortcut("save").isEmpty(), "empty binding persists across editor lifetime");
            }
            capture("assetLibrary", "资产库");
            QTest::keyClick(win, Qt::Key_Escape);
            QTest::qWait(50);
            check(editor.shortcutRecording(), "Escape is recordable, not implicit cancellation");
            click("shortcutClear");
            click("shortcutSave");
            check(editor.shortcut("assetLibrary").isEmpty(), "clear leaves shortcut unbound");
            QMetaObject::invokeMethod(dialog, "close");
            QTest::qWait(150);
            v->forceActiveFocus();
            QTest::keyClick(win, Qt::Key_S, Qt::ControlModifier);
            check(!shelf->property("expanded").toBool() && editor.projectPath().isEmpty(),
                  "cleared shortcut executes neither former action");
            editor.resetShortcuts();
            QTest::keyClick(win, Qt::Key_Space, Qt::ControlModifier);
            QTest::qWait(80);
            check(shelf->property("expanded").toBool(), "reset restores shelf shortcut");
            check(!v->blockGrid(), "block grid defaults off");
            v->setBlockGrid(true);
            {
                Viewport other;
                check(other.blockGrid(), "grid preference persists");
            }
            v->setBlockGrid(false);
            QTemporaryDir cameraDir;
            v->applyCamera({{"position", QJsonArray{12.25, 78.5, -25.75}}, {"yaw", 37.5}, {"pitch", -22.25}});
            const auto saved = v->cameraState();
            const auto url = QUrl::fromLocalFile(cameraDir.filePath("camera.wbench"));
            check(editor.save(url), "save camera with project");
            v->resetCamera();
            check(v->cameraState() != saved, "reset changes camera");
            check(editor.open(url) && v->cameraState() == saved,
                  "open restores exact camera position and orientation");
            check(QTest::qWaitFor([&] { return !editor.meshBusy() && !editor.assetBusy(); }, 15000) &&
                      v->cameraState() == saved,
                  "background rebuild preserves restored camera");
            wb::World old = wb::World::create();
            QString cameraError;
            check(wb::saveProject(cameraDir.filePath("old.wbench"), old, cameraError),
                  "legacy camera-less fixture");
            check(editor.open(QUrl::fromLocalFile(cameraDir.filePath("old.wbench"))) &&
                      v->cameraState() != saved,
                  "camera-less project uses default framing");
            std::cout << checks << " preference checks passed\n";
            return 0;
        }
        check(win->findChild<QQuickItem *>("sceneOutliner"), "actual outliner QML loaded");
        auto *brushPanel = win->findChild<QQuickItem *>("leftBrushSettings");
        check(brushPanel && brushPanel->isVisible() &&
                  brushPanel->mapToScene({0, 0}).x() < v->mapToScene({0, 0}).x(),
              "brush settings expand to left of viewport");
        check(editor.sceneNodes().size() == 8 && editor.sceneNodes()[0].toMap()["name"] == "兼容全局雕刻层" &&
                  editor.sceneNodes()[1].toMap()["id"] == "terrain-foundation" &&
                  editor.sceneNodes()[2].toMap()["id"] == "scene-sea",
              "outliner contains terrain and environment scene components");
        editor.setTool(-1);
        QTest::qWait(40);
        check(!brushPanel->isVisible(), "navigation collapses brush settings");
        // Tab changes must reuse the scene viewport and its camera. A modal
        // creation dialog or a Loader here used to obscure/reset the workspace.
        const auto tabCamera = v->camera();
        auto *diagnostics = win->findChild<QQuickItem *>("viewportDiagnostics");
        check(diagnostics && !diagnostics->isVisible(), "technical viewport statistics start collapsed");
        check(win->property("openAssetCount").toInt() == 0, "scene is the only initial tab");
        const auto profileTab = editor.createRiverProfile();
        check(!profileTab.isEmpty(), "browser fixture has a profile");
        QMetaObject::invokeMethod(win, "openAsset", Q_ARG(QVariant, QVariant(profileTab)));
        QTest::qWait(80);
        check(!v->isVisible() && win->property("activeId") == profileTab, "profile editor opens on demand");
        auto *browser = win->findChild<QQuickItem *>("assetShelf");
        auto *browserToggle = win->findChild<QQuickItem *>("assetShelfToggle");
        auto *refresh = win->findChild<QQuickItem *>("assetShelfRefresh");
        auto *search = win->findChild<QQuickItem *>("assetShelfSearch");
        check(browser && browserToggle && browserToggle->isVisible() && refresh && search &&
                  browserToggle->property("text").toString().contains("资产浏览器") &&
                  !browserToggle->property("checkable").toBool(),
              "profile tab has a neutral browser toggle");
        QTest::keyClick(win, Qt::Key_Space, Qt::ControlModifier);
        check(QTest::qWaitFor([&] { return refresh->isVisible() && search->isVisible(); }) &&
                  refresh->property("glyph") == "refresh" &&
                  !browser->property("viewport").value<QObject *>(),
              "Ctrl+Space opens the browser with icon refresh and no hidden scene drop target");
        search->setProperty("text", "跨标签");
        // The shortcut changes visibility synchronously, but the layout moves
        // the header on the next frame. Click the rendered button, not its old position.
        {
            QSignalSpy shelfFrame(win, &QQuickWindow::frameSwapped);
            win->update();
            check(QTest::qWaitFor([&] {
                      return !shelfFrame.empty() && browser->height() > 150 &&
                             browserToggle->mapToItem(browser, QPointF(20, 12)).y() < 30;
                  }),
                  "expanded browser header is laid out before click");
        }
        QTest::qWait(220);
        const auto togglePoint =
            browserToggle->mapToScene({browserToggle->width() / 2, browserToggle->height() / 2}).toPoint();
        QTest::mouseMove(win, togglePoint);
        check(QTest::qWaitFor([&] { return browserToggle->property("hovered").toBool(); }),
              "rendered browser toggle receives hover");
        QTest::mouseClick(win, Qt::LeftButton, Qt::NoModifier, togglePoint);
        check(!browser->property("expanded").toBool(), "toggle closes browser in profile tab");
        auto *closeProfile = visualItem(win->contentItem(), "closeTab-"+profileTab);
        check(closeProfile, "profile editor tab has a close button");
        QTest::mouseClick(win, Qt::LeftButton, Qt::NoModifier, closeProfile->mapToScene({10, 12}).toPoint());
        QTest::qWait(80);
        check(win->property("openAssetCount").toInt() == 0 && v->isVisible() &&
                  win->findChild<Viewport *>("voxelViewport") == v && v->camera() == tabCamera,
              "closing the editor returns to the original scene camera");
        check(win->findChild<QQuickItem *>("sceneOutliner")->isVisible(),
              "returning to scene restores the docked outliner");
        auto *library = win->findChild<QQuickItem *>("assetShelf");
        check(library && !library->property("expanded").toBool(), "asset library starts collapsed");
        check(library == browser && search->property("text") == "跨标签", "scene shares the same search");
        search->setProperty("text", "");
        // Creating the profile added a real undo entry. Restore the clean
        // initial project before testing the first sculpt stroke.
        editor.undo();
        check(!editor.modified() && editor.riverProfile(profileTab).isEmpty(),
              "discard the temporary browser profile");
        const auto sceneSize = v->size();
        library->setProperty("expanded", true);
        QTest::qWait(260);
        check(library->height() > 150 && v->size() == sceneSize && v->camera() == tabCamera,
              "asset drawer opens over the scene without resizing or moving the camera");
        library->setProperty("expanded", false);
        QTest::qWait(260);
        check(library->height() <= 31 && v->size() == sceneSize && v->camera() == tabCamera,
              "closing the drawer keeps the same projection");
        v->forceActiveFocus();
        QTest::keyClick(win, Qt::Key_1);
        check(editor.tool() == 0, "first 1 selects raise");
        for (int expected : {1, 4, 5, 6, -1, 0}) {
            QTest::keyClick(win, Qt::Key_1);
            check(editor.tool() == expected, "repeated 1 cycles every tool including navigation");
        }
        QTest::keyClick(win, Qt::Key_5);
        check(editor.tool() == 4, "5 selects material painting");
        QTest::keyClick(win, Qt::Key_1);
        check(editor.tool() == 0, "1 after another shortcut starts with raise");
        QKeyEvent repeated(QEvent::KeyPress, Qt::Key_1, Qt::NoModifier, QString(), true);
        QCoreApplication::sendEvent(v, &repeated);
        check(editor.tool() == 0, "held key repeat is throttled");
        QTest::qWait(240);
        QCoreApplication::sendEvent(v, &repeated);
        check(editor.tool() == 1, "held key cycles after repeat interval");
        editor.setShortcut("toolPaint", "9");
        QTest::keyClick(win, Qt::Key_9);
        check(editor.tool() == 4, "tool shortcuts use saved preferences");
        editor.resetShortcuts();
        QTest::keyClick(win, Qt::Key_0);
        check(editor.tool() == -1, "0 returns to navigation");
        editor.setTool(0);
        QTest::qWait(40);
        check(editor.selectedNode() == "terrain-foundation", "tool selection preserves scene selection");
        auto *layerHelp = visualItem(win->contentItem(), "layerDetailsHelp");
        auto *brushHelp = visualItem(win->contentItem(), "sceneToolHelp");
        check(layerHelp && layerHelp->isVisible() && layerHelp->property("hint").toString().contains("基础实例") &&
                  brushHelp && brushHelp->isVisible() && brushHelp->property("hint").toString().contains("抬升"),
              "foundation and brush descriptions live in compact help icons");
        win->requestActivate();
        check(QTest::qWaitForWindowActive(win), "scene active before testing hover");
        QTest::mouseMove(win, v->mapToScene(v->boundingRect().center()).toPoint());
        QSignalSpy helpFrame(win, &QQuickWindow::frameSwapped);
        win->update();
        check(QTest::qWaitFor([&]{return !helpFrame.empty();}), "brush help laid out");
        QTest::mouseMove(win, layerHelp->mapToScene(layerHelp->boundingRect().center()).toPoint(), 20);
        check(QTest::qWaitFor([&] { return layerHelp->property("showing").toBool(); }, 2500),
              "scene help opens on hover");
        if (qEnvironmentVariableIsSet("WB_CHROME_EVIDENCE"))
            win->grabWindow().save(qEnvironmentVariable("WB_CHROME_EVIDENCE") + "/scene.png");
        const auto baseline = editor.world().heights;
        QPoint point = v->mapToScene(QPointF(v->width() * .58, v->height() * .61)).toPoint();
        QTest::mouseMove(win, point);
        QTest::mouseClick(win, Qt::LeftButton, Qt::NoModifier, point);
        QTest::qWait(20);
        check(editor.canUndo() && editor.modified() && editor.world().heights != baseline,
              "viewport click edits authoritative terrain");
        const auto edited = editor.world().heights;
        QTest::keyClick(win, Qt::Key_Z, Qt::ControlModifier);
        QTest::qWait(20);
        check(editor.world().heights == baseline && !editor.modified() && editor.canRedo(),
              "Ctrl Z routes to stroke undo");
        QTest::keyClick(win, Qt::Key_Y, Qt::ControlModifier);
        QTest::qWait(20);
        check(editor.world().heights == edited, "Ctrl Y redo");
        QTemporaryDir tmp;
        check(editor.save(QUrl::fromLocalFile(tmp.filePath("ui.wbench"))) && !editor.modified(),
              "save state");
        editor.newWorld();
        check(editor.open(QUrl::fromLocalFile(tmp.filePath("ui.wbench"))) && editor.world().heights == edited,
              "reopen edited project");
        check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 15000),
              "world reset discards obsolete mesh jobs");
        point = v->mapToScene(QPointF(v->width() * .5, v->height() * .6)).toPoint();
        v->forceActiveFocus();
        const auto beforeCamera = v->camera();
        QTest::mousePress(win, Qt::RightButton, Qt::NoModifier, point);
        QTest::keyPress(win, Qt::Key_W);
        QTest::qWait(150);
        QTest::keyRelease(win, Qt::Key_W);
        QTest::mouseRelease(win, Qt::RightButton, Qt::NoModifier, point);
        check((v->camera() - beforeCamera).length() > 1, "RMB W fly camera");
        check(editor.world().heights == edited, "camera flight does not sculpt");
        v->setFlightInertia(true);
        QTest::mousePress(win, Qt::RightButton, Qt::NoModifier, point);
        const auto accelerationStart = v->camera();
        QTest::keyPress(win, Qt::Key_W);
        QTest::qWait(80);
        const auto accelerationMiddle = v->camera();
        QTest::qWait(80);
        const auto accelerationEnd = v->camera();
        check((accelerationEnd - accelerationMiddle).length() >
                  (accelerationMiddle - accelerationStart).length(),
              "fly velocity accelerates gradually");
        QTest::keyRelease(win, Qt::Key_W);
        const auto brakingStart = v->camera();
        QTest::qWait(80);
        check((v->camera() - brakingStart).length() > .1,
              "direction release decelerates instead of stopping abruptly");
        QTest::mouseRelease(win, Qt::RightButton, Qt::NoModifier, point);
        const auto inertiaStopped = v->camera();
        QTest::qWait(100);
        check(v->camera() == inertiaStopped, "RMB release immediately cancels flight inertia");
        auto viewBefore = v->viewProjection();
        QTest::mousePress(win, Qt::RightButton, Qt::NoModifier, point);
        QTest::mouseMove(win, point + QPoint(20, 0), 20);
        QTest::qWait(40);
        QTest::mouseRelease(win, Qt::RightButton, Qt::NoModifier, point + QPoint(20, 0));
        check(v->viewProjection() != viewBefore, "RMB mouse look");
        auto orbitBefore = v->camera();
        QTest::mousePress(win, Qt::LeftButton, Qt::AltModifier, point);
        QTest::mouseMove(win, point + QPoint(20, 0), 20);
        QTest::qWait(40);
        QTest::mouseRelease(win, Qt::LeftButton, Qt::AltModifier, point + QPoint(20, 0));
        check((v->camera() - orbitBefore).length() > .1 && editor.world().heights == edited,
              "Alt orbit without sculpting");
        // Identical orbit deltas must be independent of the cursor's initial location.
        auto orbitAt = [&](QPointF local) {
            v->resetCamera();
            const auto start = v->mapToScene(local).toPoint();
            const auto initial = v->camera();
            const auto matrix = v->viewProjection();
            QTest::mousePress(win, Qt::LeftButton, Qt::AltModifier, start);
            check(v->camera() == initial && v->viewProjection() == matrix, "orbit press has zero snap");
            const auto pivot = v->orbitPivot();
            const auto centered = (matrix * QVector4D(pivot, 1)).toVector3DAffine();
            check(std::abs(centered.x()) < .001 && std::abs(centered.y()) < .001, "orbit pivot on view axis");
            QTest::mouseMove(win, start + QPoint(1, 0), 10);
            check((v->camera() - initial).length() < 1, "first orbit pixel stays continuous");
            QTest::mouseMove(win, start + QPoint(20, 10), 20);
            QTest::mouseRelease(win, Qt::LeftButton, Qt::AltModifier, start + QPoint(20, 10));
            check(std::abs((v->camera() - pivot).length() - (initial - pivot).length()) < .001,
                  "orbit radius preserved");
            const auto after = (v->viewProjection() * QVector4D(pivot, 1)).toVector3DAffine();
            check(std::abs(after.x()) < .001 && std::abs(after.y()) < .001, "pivot remains at view center");
            return v->camera();
        };
        auto orbitLeft = orbitAt({v->width() * .2, v->height() * .3});
        auto orbitRight = orbitAt({v->width() * .75, v->height() * .75});
        check((orbitLeft - orbitRight).length() < .001, "cursor position cannot change orbit");
        v->applyCamera({{"position", QJsonArray{10, 100, 10}}, {"yaw", 0}, {"pitch", 45}});
        auto skyStart = v->camera();
        QTest::mousePress(win, Qt::LeftButton, Qt::AltModifier, point);
        QTest::mouseMove(win, point + QPoint(1, 0), 10);
        QTest::mouseRelease(win, Qt::LeftButton, Qt::AltModifier, point + QPoint(1, 0));
        check((v->camera() - skyStart).length() < 1, "sky orbit uses continuous view-axis fallback");
        // A surface closer than five blocks must not be pushed away on first movement.
        int surface = editor.world().height(0, 0);
        v->applyCamera({{"position", QJsonArray{.5, surface + 2., .5}}, {"yaw", 0}, {"pitch", -89}});
        auto nearStart = v->camera();
        QTest::mousePress(win, Qt::LeftButton, Qt::AltModifier, point);
        QTest::mouseMove(win, point + QPoint(1, 0), 10);
        QTest::mouseRelease(win, Qt::LeftButton, Qt::AltModifier, point + QPoint(1, 0));
        check((v->camera() - nearStart).length() < .1, "near-surface orbit has no minimum-radius snap");
        v->resetCamera();
        auto panBefore = v->camera();
        QTest::mousePress(win, Qt::MiddleButton, Qt::NoModifier, point);
        QTest::mouseMove(win, point + QPoint(15, 10), 20);
        QTest::qWait(40);
        QTest::mouseRelease(win, Qt::MiddleButton, Qt::NoModifier, point + QPoint(15, 10));
        check((v->camera() - panBefore).length() > .1, "MMB pan");
        auto stopped = v->camera();
        QTest::qWait(100);
        check((v->camera() - stopped).length() < .001, "flight stops after release");
        QTest::mousePress(win, Qt::RightButton, Qt::NoModifier, point);
        QTest::keyPress(win, Qt::Key_E);
        QTest::qWait(80);
        QTest::keyRelease(win, Qt::Key_E);
        QTest::mouseRelease(win, Qt::RightButton, Qt::NoModifier, point);
        check(v->camera().y() > stopped.y(), "RMB E ascends");
        QTest::keyClick(win, Qt::Key_BracketRight);
        check(editor.radius() == 5, "bracket changes brush radius");
        QTest::mousePress(win, Qt::RightButton, Qt::NoModifier, point);
        QTest::keyPress(win, Qt::Key_W);
        QTest::qWait(50);
        QFocusEvent focusLost(QEvent::FocusOut);
        QCoreApplication::sendEvent(v, &focusLost);
        stopped = v->camera();
        QTest::qWait(100);
        check((v->camera() - stopped).length() < .001, "focus loss stops stuck movement");
        QTest::keyRelease(win, Qt::Key_W);
        QTest::mouseRelease(win, Qt::RightButton, Qt::NoModifier, point);
        v->resetCamera();
        editor.setTool(4);
        editor.setMaterial(wb::Stone);
        point = v->mapToScene(QPointF(v->width() * .58, v->height() * .61)).toPoint();
        const auto previous = editor.world().layerCells;
        QTest::mouseClick(win, Qt::LeftButton, Qt::NoModifier, point);
        check(editor.world().layerCells != previous, "material paint through viewport");
        editor.undo();
        check(editor.world().layerCells == previous, "material paint undo");
        QElapsedTimer elapsed;
        elapsed.start();
        check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 15000), "dirty mesh drains");
        check(!win->grabWindow().isNull(), "render after editing");
        v->setRawInput(true);
        v->forceActiveFocus();
        win->requestActivate();
        QTest::qWait(80);
        QTest::mousePress(win, Qt::RightButton, Qt::NoModifier, point);
        check(v->rawActive(), "Windows raw input registration and capture");
        QFocusEvent rawFocusLost(QEvent::FocusOut);
        QCoreApplication::sendEvent(v, &rawFocusLost);
        check(!v->rawActive(), "raw input released on focus loss");
        QTest::mouseRelease(win, Qt::RightButton, Qt::NoModifier, point);
        v->setRawInput(false);

        // Exercise the real stdio process, local transport, protocol handshake and shared history.
        editor.setMcpEnabled(true);
        editor.copyMcpConfiguration();
        const auto automaticConfig=QJsonDocument::fromJson(QGuiApplication::clipboard()->text().toUtf8()).object()
                                       ["mcpServers"].toObject()["worldbench"].toObject();
        check(automaticConfig["command"].toString().endsWith("WorldbenchMcp.exe") &&
              automaticConfig["args"].toArray().isEmpty(),"copied MCP config survives editor restarts without session secrets");
        const auto config = QJsonDocument::fromJson(editor.mcpConfiguration().toUtf8())
                                .object()["mcpServers"]
                                .toObject()["worldbench"]
                                .toObject();
        QProcess bridge;
        QStringList bridgeArgs;
        for (const auto &a : config["args"].toArray())
            bridgeArgs << a.toString();
        bridge.start(config["command"].toString(), bridgeArgs);
        check(bridge.waitForStarted(5000), "MCP stdio bridge starts");
        int requestId = 0;
        QByteArray incoming;
        auto request = [&](QString method, QJsonObject params) -> QJsonObject {
            auto id = ++requestId;
            QJsonObject request{{"jsonrpc", "2.0"}, {"id", id}, {"method", method}, {"params", params}};
            bridge.write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
            check(QTest::qWaitFor(
                      [&] {
                          incoming += bridge.readAllStandardOutput();
                          return incoming.contains('\n') || bridge.state() == QProcess::NotRunning;
                      },
                      10000),
                  "MCP response arrives");
            int end = incoming.indexOf('\n');
            check(end >= 0, "MCP emits JSON line");
            auto data = incoming.left(end);
            incoming.remove(0, end + 1);
            auto response = QJsonDocument::fromJson(data).object();
            if (response["id"].toInt() != id)
                std::cerr << "Expected " << id << ", received " << data.left(400).constData() << "\n";
            check(response["id"].toInt() == id, "MCP response ID");
            return response;
        };
        auto init = request("initialize",
                            {{"protocolVersion", "2025-06-18"},
                             {"capabilities", QJsonObject{}},
                             {"clientInfo", QJsonObject{{"name", "Worldbench tests"}, {"version", "1"}}}});
        check(init["result"].toObject()["protocolVersion"] == "2025-06-18", "MCP negotiation");
        bridge.write("{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}\n");
        auto tools = request("tools/list", {});
        check(tools["result"].toObject()["tools"].toArray().size() == 19, "MCP discoverable tools");
        auto call = [&](QString name, QJsonObject args) {
            return request("tools/call", {{"name", name}, {"arguments", args}})["result"].toObject();
        };
        auto sceneResult = call("world_info", {});
        auto sceneInfo = QJsonDocument::fromJson(
                             sceneResult["content"].toArray()[0].toObject()["text"].toString().toUtf8())
                             .object();
        check(sceneInfo["scene_nodes"].toArray()==QJsonArray::fromVariantList(editor.sceneNodes()) &&
                  sceneInfo["scene_nodes"].toArray()[0].toObject()["id"] == "terrain-base-1",
              "MCP uses same actual scene nodes as outliner");
        check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 15000), "environment test mesh ready");
        const auto envScene = editor.scene();
        const auto envBlocks = editor.world().overrides;
        const auto envHeights = editor.world().heights;
        const auto envBefore = editor.world().environment;
        auto envResult = call("environment", {{"changes", QJsonObject{{"enabled", true},
                                                                      {"azimuth", 75},
                                                                      {"elevation", 20},
                                                                      {"haze", 40},
                                                                      {"clouds", true},
                                                                      {"cloudDensity", 70},
                                                                      {"cloudSpeed", 35},
                                                                      {"waterWaves", false},
                                                                      {"waterReflections", false},
                                                                      {"shadows", false},
                                                                      {"waveStrength", 62},
                                                                      {"waveDensity", 73},
                                                                      {"waveSpeed", 22},
                                                                      {"waterDepthFade", 80},
                                                                      {"waterFoamStrength", 75},
                                                                      {"waterFoamWidth", 8}}},
                                              {"expected_revision", double(editor.revision())}});
        check(!envResult["isError"].toBool() && editor.world().environment.enabled &&
                  editor.world().environment.azimuth == 75,
              "stdio MCP environment change");
        check(!editor.world().environment.waterWaves && !editor.world().environment.waterReflections &&
                  !editor.world().environment.shadows && editor.world().environment.waveStrength == 62 &&
                  editor.world().environment.waveDensity == 73 &&
                  editor.world().environment.waveSpeed == 22 &&
                  editor.world().environment.cloudDensity == 70 &&
                  editor.world().environment.waterFoamWidth == 8,
              "real stdio MCP accepts water and shadow controls");
        check(editor.scene() == envScene && !editor.meshBusy() && editor.world().overrides == envBlocks &&
                  editor.world().heights == envHeights,
              "lighting does not rebuild or mutate world");
        auto envRevision = editor.revision();
        envResult = call("environment", {{"changes", QJsonObject{{"elevation", 91}, {"haze", 0}}},
                                         {"expected_revision", double(envRevision)}});
        check(envResult["isError"].toBool() && editor.revision() == envRevision &&
                  editor.world().environment.haze == 40,
              "invalid lighting batch rejected atomically");
        envResult = call("environment", {{"changes", QJsonObject{{"sun", false}}},
                                         {"expected_revision", double(envRevision - 1)}});
        check(envResult["isError"].toBool() && editor.world().environment.sun,
              "stale environment revision rejected");
        editor.setSelectedNode("environment-sun");
        QTest::qWait(100);
        auto *envPanel = visualItem(win->contentItem(), "environmentControls");
        auto *envAngle = visualItem(win->contentItem(), "environment_azimuth");
        check(envPanel && envPanel->isVisible() && envAngle && envAngle->isVisible(),
              "selected sun shows contextual controls");
        check(win->grabWindow().save("test-output/environment-0.13.0.png"),
              "capture lighting controls and actual shader");
        auto *envInput = qobject_cast<QQuickItem *>(envAngle->property("contentItem").value<QObject *>());
        check(envInput, "environment numeric input exists");
        const auto envDragPoint =
            envInput->mapToScene({envInput->width() / 2, envInput->height() / 2}).toPoint();
        QTest::mousePress(envInput->window(), Qt::LeftButton, Qt::NoModifier, envDragPoint);
        QTest::mouseMove(envInput->window(), envDragPoint + QPoint(30, 0), 30);
        QTest::mouseRelease(envInput->window(), Qt::LeftButton, Qt::NoModifier, envDragPoint + QPoint(30, 0));
        check(editor.world().environment.azimuth != 75 && v->hasActiveFocus(),
              "environment scrub commits and returns focus");
        QTest::keyClick(win, Qt::Key_Z, Qt::ControlModifier);
        check(editor.world().environment.azimuth == 75, "immediate keyboard undo after environment scrub");
        editor.undo();
        check(editor.world().environment == envBefore && editor.scene() == envScene,
              "environment undo uses no mesh rebuild");
        editor.redo();
        check(editor.world().environment.enabled, "environment redo");
        editor.undo();
        editor.beginEnvironmentEdit();
        editor.setEnvironment({{"azimuth", 15}});
        editor.setEnvironment({{"azimuth", 20}});
        check(editor.commandBusy(), "lighting scrub protects MCP transaction");
        editor.endEnvironmentEdit();
        editor.undo();
        check(editor.world().environment == envBefore, "lighting scrub is one undo command");
        editor.beginEnvironmentEdit();
        editor.setEnvironment({{"exposure", 5}});
        editor.endEnvironmentEdit(true);
        check(editor.world().environment == envBefore, "cancel lighting scrub");
        QSignalSpy environmentSignals(&editor, &Editor::changed);
        editor.beginEnvironmentEdit();
        editor.endEnvironmentEdit();
        check(environmentSignals.size() >= 2 && !editor.commandBusy(),
              "unchanged lighting scrub clears UI busy state");
        editor.setSelectedNode("terrain-base-1");
        check(layerHelp->isVisible() && layerHelp->property("hint").toString().contains("兼容层") &&
                  !layerHelp->property("showing").toBool(), "legacy layer displays its own help on demand");
        auto beforeBlocks = editor.world().overrides;
        auto revision = editor.revision();
        auto result = call("fill_box", {{"min", QJsonArray{0, 90, 0}},
                                        {"max", QJsonArray{2, 92, 2}},
                                        {"block", "minecraft:oak_planks"},
                                        {"expected_revision", double(revision)}});
        check(!result["isError"].toBool() && editor.world().block(1, 91, 1) == wb::Planks,
              "MCP fill edits world");
        check(editor.revision() > revision && editor.canUndo(), "MCP revision and undo");
        result = call("fill_box", {{"min", QJsonArray{0, 90, 0}},
                                   {"max", QJsonArray{2, 92, 2}},
                                   {"block", "minecraft:stone"},
                                   {"expected_revision", double(revision)}});
        check(result["isError"].toBool() && editor.world().block(1, 91, 1) == wb::Planks,
              "stale revision cannot overwrite user work");
        auto unchanged = editor.world().overrides;
        revision = editor.revision();
        result = call(
            "set_blocks",
            {{"blocks",
              QJsonArray{QJsonObject{{"position", QJsonArray{0, 100, 0}}, {"block", "minecraft:stone"}},
                         QJsonObject{{"position", QJsonArray{99999, 100, 0}}, {"block", "minecraft:stone"}}}},
             {"expected_revision", double(revision)}});
        check(result["isError"].toBool() && editor.world().overrides == unchanged &&
                  editor.revision() == revision,
              "invalid batch has zero partial changes");
        result = call("undo", {{"expected_revision", double(editor.revision())}});
        check(!result["isError"].toBool() && editor.world().overrides == beforeBlocks,
              "one MCP fill undoes as one command");
        result = call("read_region", {{"min", QJsonArray{0, 90, 0}}, {"max", QJsonArray{2, 92, 2}}});
        check(!result["isError"].toBool(), "MCP region read");
        QJsonArray house;
        for (int y = 80; y <= 84; ++y)
            for (int z = 10; z <= 16; ++z)
                for (int x = 10; x <= 16; ++x) {
                    if (y != 80 && y != 84 && x != 10 && x != 16 && z != 10 && z != 16)
                        continue;
                    if (z == 16 && x == 13 && (y == 81 || y == 82))
                        continue; // Doorway.
                    house << QJsonObject{{"position", QJsonArray{x, y, z}},
                                         {"block", y == 82 && x == 10 && z == 13 ? "minecraft:glass"
                                                                                 : "minecraft:oak_planks"}};
                }
        result = call("set_blocks", {{"blocks", house}, {"expected_revision", double(editor.revision())}});
        check(!result["isError"].toBool() && editor.world().block(10, 82, 13) == wb::Glass &&
                  editor.world().block(13, 81, 16) == wb::Air && editor.world().block(13, 82, 13) == wb::Air,
              "MCP constructs hollow house with doorway and window");
        result = call("undo", {{"expected_revision", double(editor.revision())}});
        check(!result["isError"].toBool() && editor.world().overrides == beforeBlocks,
              "MCP building undone atomically");
        result = call("redo", {{"expected_revision", double(editor.revision())}});
        check(!result["isError"].toBool() && editor.world().block(10, 82, 13) == wb::Glass,
              "MCP building redo");
        result = call("catalog", {{"query", "stone"}});
        check(!result["isError"].toBool(), "MCP block catalog");
        result = call("camera", {{"position", QJsonArray{24, 92, 32}}, {"yaw", -30}, {"pitch", -24}});
        check(!result["isError"].toBool() && v->camera() == QVector3D(24, 92, 32), "MCP camera control");
        check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 10000), "MCP mesh drains");
        result = call("screenshot", {});
        check(!result["isError"].toBool() && result["content"].toArray()[0].toObject()["type"] == "image",
              "MCP image result");
        const auto screenshot = result["content"].toArray()[0].toObject();
        QImage houseImage;
        check(
            houseImage.loadFromData(QByteArray::fromBase64(screenshot["data"].toString().toLatin1()), "PNG"),
            "decode real MCP screenshot");
        QDir().mkpath("test-output");
        check(houseImage.save("test-output/mcp-house-0.13.0.png"), "capture MCP house");
        const int caveY = editor.world().height(-20, -20);
        result = call("fill_box", {{"min", QJsonArray{-20, caveY - 4, -20}},
                                   {"max", QJsonArray{-20, caveY, -20}},
                                   {"block", "minecraft:air"},
                                   {"expected_revision", double(editor.revision())}});
        check(!result["isError"].toBool(), "MCP creates flatten cavity fixture");
        QJsonObject flatten{{"position", QJsonArray{-20, caveY, -20}},
                            {"tool", 1},
                            {"radius", 1},
                            {"strength", 4},
                            {"fill_holes", false},
                            {"expected_revision", double(editor.revision())}};
        result = call("sculpt", flatten);
        check(!result["isError"].toBool() && !editor.world().isAir(editor.world().block(-20, caveY, -20)) &&
                  editor.world().isAir(editor.world().block(-20, caveY - 1, -20)),
              "MCP flatten caps surface and preserves cavity");
        flatten["fill_holes"] = true;
        flatten["fill_depth"] = 2;
        flatten["expected_revision"] = double(editor.revision());
        result = call("sculpt", flatten);
        check(!result["isError"].toBool() && editor.world().block(-20, caveY - 2, -20) == wb::Stone &&
                  editor.world().isAir(editor.world().block(-20, caveY - 3, -20)),
              "MCP fill depth preserves deeper cavity");
        check(editor.createWorld(16384, 42, 24, 0, -60, true, 12289), "MCP large rectangular fixture");
        result =
            call("set_blocks", {{"blocks", QJsonArray{QJsonObject{{"position", QJsonArray{8000, 200, 6000}},
                                                                  {"block", "minecraft:glass"}}}},
                                {"expected_revision", double(editor.revision())}});
        check(!result["isError"].toBool() && editor.world().block(8000, 200, 6000) == wb::Glass,
              "real MCP bridge edits distant 64-bit voxel coordinates");
        result = call("undo", {{"expected_revision", double(editor.revision())}});
        check(!result["isError"].toBool() && editor.world().block(8000, 200, 6000) == wb::Air,
              "MCP distant edit undo uses full key");
        check(editor.createWorld(128, 42, 24, 0, -60, true), "terrain UI fixture");
        QImage heightImage(64, 64, QImage::Format_Grayscale16);
        for (int z = 0; z < 64; ++z)
            for (int x = 0; x < 64; ++x) {
                double dx = (x - 31.5) / 20, dz = (z - 31.5) / 20;
                reinterpret_cast<quint16 *>(heightImage.scanLine(z))[x] =
                    quint16(65535 * std::exp(-(dx * dx + dz * dz)));
            }
        check(heightImage.save(tmp.filePath("hill.png")), "heightmap UI source");
        const auto beforeImport = editor.world().height(0, 0);
        const auto cameraBeforeImport = v->viewProjection();
        editor.importHeightmap(QUrl::fromLocalFile(tmp.filePath("hill.png")));
        check(QTest::qWaitFor([&] { return !editor.assetBusy() && !editor.meshBusy(); }, 15000) &&
                  editor.sceneNodes().size() == 9 && editor.world().height(0, 0) > beforeImport,
              "heightmap imported as a composed scene component");
        auto instanceId = editor.selectedNode();
        auto *instancePanel = win->findChild<QQuickItem *>("terrainInstanceControls");
        check(instancePanel && instancePanel->isVisible(), "selected instance exposes detail controls");
        auto *terrainX = win->findChild<QQuickItem *>("terrainX");
        if (!terrainX)
            terrainX = visualItem(win->contentItem(), "terrainX");
        check(QTest::qWaitFor(
                  [&] {
                      return terrainX && terrainX->isVisible() && terrainX->width() > 40 &&
                             terrainX->height() > 20 && instancePanel->height() > 400;
                  },
                  3000),
              "terrain details lay out actual numeric controls");
        auto *terrainInput = qobject_cast<QQuickItem *>(terrainX->property("contentItem").value<QObject *>());
        check(terrainInput && terrainInput->property("text").toString() == "-1",
              "terrain coordinate control reflects imported origin");
        auto *terrainWindow = terrainInput->window();
        terrainWindow->requestActivate();
        QTest::qWait(80);
        QTest::mouseClick(
            terrainWindow, Qt::LeftButton, Qt::NoModifier,
            terrainInput->mapToScene({terrainInput->width() / 2, terrainInput->height() / 2}).toPoint());
        QTest::qWait(50);
        check(terrainInput->property("selectedText").toString() == "-1",
              "terrain number click selects value");
        QTest::keyClick(terrainWindow, Qt::Key_Delete);
        check(editor.world().heights.instances.size() == 1,
              "Delete in numeric text does not delete instance");
        editor.setSelection(-4, -4, 3, 3);
        QTest::keyClick(terrainWindow, Qt::Key_D, Qt::ControlModifier);
        check(editor.selectionRect().isValid(), "Ctrl+D does not clear selection while typing");
        editor.clearSelection();
        QTest::keyClick(terrainWindow, Qt::Key_1);
        QTest::keyClick(terrainWindow, Qt::Key_6);
        QTest::keyClick(terrainWindow, Qt::Key_Return);
        check(editor.world().heights.instances[0].x == -15, "terrain panel commits typed center");
        editor.undo();
        check(editor.world().heights.instances[0].x == -32, "terrain panel input shares undo history");
        QTest::qWait(60);
        auto terrainScrub = terrainInput->mapToScene({7, terrainInput->height() / 2}).toPoint();
        QTest::mousePress(terrainWindow, Qt::LeftButton, Qt::NoModifier, terrainScrub);
        QTest::mouseMove(terrainWindow, terrainScrub + QPoint(60, 0), 30);
        QTest::mouseMove(terrainWindow, terrainScrub + QPoint(90, 0), 30);
        QTest::mouseRelease(terrainWindow, Qt::LeftButton, Qt::NoModifier, terrainScrub + QPoint(90, 0));
        check(editor.world().heights.instances[0].x != -32 && !editor.terrainEditing(),
              "numeric terrain scrub commits preview transaction");
        const auto scrubbedX = editor.world().heights.instances[0].x;
        check(!terrainInput->hasActiveFocus() && v->hasActiveFocus(),
              "scrub release returns keyboard focus to viewport");
        QTest::keyClick(win, Qt::Key_Z, Qt::ControlModifier);
        QTest::qWait(50);
        check(editor.world().heights.instances[0].x == -32 &&
                  terrainInput->property("text").toString() == "-1",
              "numeric scrub is single undo and preserves UI binding");
        QTest::keyClick(win, Qt::Key_Y, Qt::ControlModifier);
        check(editor.world().heights.instances[0].x == scrubbedX, "immediate keyboard redo after scrub");
        QTest::keyClick(win, Qt::Key_Z, Qt::ControlModifier);
        QTest::mousePress(terrainWindow, Qt::LeftButton, Qt::NoModifier, terrainScrub);
        QTest::mouseMove(terrainWindow, terrainScrub + QPoint(45, 0), 30);
        QTest::keyClick(terrainWindow, Qt::Key_Escape);
        QTest::mouseRelease(terrainWindow, Qt::LeftButton, Qt::NoModifier, terrainScrub + QPoint(45, 0));
        check(editor.world().heights.instances[0].x == -32 && v->hasActiveFocus() &&
                  !terrainInput->hasActiveFocus() && !editor.terrainEditing(),
              "Escape and subsequent release preserve viewport focus and cancel numeric transaction");
        auto instanceScene = call("world_info", {});
        auto instanceInfo = QJsonDocument::fromJson(
                                instanceScene["content"].toArray()[0].toObject()["text"].toString().toUtf8())
                                .object();
        check(instanceInfo["terrain_instances"].toArray().size() == 1 &&
                  instanceInfo["scene_nodes"].toArray()==QJsonArray::fromVariantList(editor.sceneNodes()),
              "MCP reports actual terrain instances");
        const int composed = editor.world().height(0, 0);
        result = call("terrain_instance", {{"id", instanceId},
                                           {"changes", QJsonObject{{"inverted", true}}},
                                           {"expected_revision", double(editor.revision())}});
        check(!result["isError"].toBool() && editor.terrainDetails()["inverted"].toBool() &&
                  editor.worldInfo()["terrain_instances"].toArray()[0].toObject()["inverted"].toBool(),
              "terrain inversion reaches GUI and stdio");
        result = call("undo", {{"expected_revision", double(editor.revision())}});
        check(!result["isError"].toBool() && !editor.world().heights.instances[0].inverted &&
                  editor.world().height(0, 0) == composed, "undo restores terrain relief");
        result = call("terrain_instance", {{"id", instanceId},
                                           {"changes", QJsonObject{{"enabled", false}}},
                                           {"expected_revision", double(editor.revision())}});
        check(!result["isError"].toBool() && editor.world().height(0, 0) == beforeImport,
              "MCP disables instance");
        result = call("undo", {{"expected_revision", double(editor.revision())}});
        check(!result["isError"].toBool() && editor.world().height(0, 0) == composed,
              "MCP instance edit shared undo");
        const auto validRevision = editor.revision();
        result = call("terrain_instance", {{"id", instanceId},
                                           {"changes", QJsonObject{{"x", 50}, {"width", 0}}},
                                           {"expected_revision", double(validRevision)}});
        check(result["isError"].toBool() && editor.revision() == validRevision &&
                  editor.world().heights.instances[0].x == -32,
              "invalid MCP instance batch is atomic");
        const auto preSmart = editor.world().heights.instances;
        result = call("terrain_instance",
                      {{"id", instanceId},
                       {"changes", QJsonObject{{"blend", 4}, {"blendSmoothness", 24}, {"blendEdge", 8}}},
                       {"expected_revision", double(editor.revision())}});
        check(!result["isError"].toBool() && editor.world().heights.instances[0].blend == 4 &&
                  editor.terrainDetails()["blendSmoothness"].toInt() == 24 &&
                  editor.worldInfo()["terrain_instances"].toArray()[0].toObject()["blendEdge"].toInt() == 8,
              "real stdio MCP edits and reports smart parameters through shared state");
        const auto smartRevision = editor.revision();
        result = call("terrain_instance", {{"id", instanceId},
                                           {"changes", QJsonObject{{"x", 999}, {"blendSmoothness", 129}}},
                                           {"expected_revision", double(smartRevision)}});
        check(result["isError"].toBool() && editor.revision() == smartRevision &&
                  editor.world().heights.instances[0].x == -32,
              "invalid smart MCP batch changes nothing");
        result = call("terrain_instance", {{"id", instanceId},
                                           {"changes", QJsonObject{{"blendEdge", 0}}},
                                           {"expected_revision", double(validRevision)}});
        check(result["isError"].toBool() && editor.revision() == smartRevision,
              "stale smart request rejected");
        check(editor.save(QUrl::fromLocalFile(tmp.filePath("smart.wbench"))), "GUI saves smart parameters");
        wb::World smartSaved;
        QString smartError;
        check(wb::loadProject(tmp.filePath("smart.wbench"), smartSaved, smartError) &&
                  smartSaved.heights.instances == editor.world().heights.instances,
              "GUI saved smart project preserves parameters");
        result = call("undo", {{"expected_revision", double(editor.revision())}});
        check(!result["isError"].toBool() && editor.world().heights.instances == preSmart,
              "smart MCP transaction undoes as one command");
        editor.redo();
        check(editor.world().heights.instances[0].blend == 4, "smart transaction redo");
        editor.undo();
        editor.setTerrainOption("x", -16);
        editor.undo();
        check(editor.world().heights.instances[0].x == -32, "GUI transform undo");
        editor.redo();
        check(editor.world().heights.instances[0].x == -16, "GUI transform redo");
        QImage maskImage(2, 2, QImage::Format_Grayscale8);
        maskImage.fill(0);
        maskImage.save(tmp.filePath("mask.png"));
        editor.importHeightmap(QUrl::fromLocalFile(tmp.filePath("mask.png")), true);
        check(QTest::qWaitFor([&] { return !editor.assetBusy() && !editor.meshBusy(); }, 15000) &&
                  editor.world().height(0, 0) == beforeImport,
              "black mask disables terrain contribution");
        editor.clearTerrainMask();
        check(editor.world().height(0, 0) > beforeImport, "remove mask restores contribution");
        editor.importHeightmap(QUrl::fromLocalFile(tmp.filePath("hill.png")));
        check(QTest::qWaitFor([&] { return !editor.assetBusy() && !editor.meshBusy(); }, 15000) &&
                  editor.sceneNodes().size() == 10,
              "multiple instances in outliner");
        check(v->viewProjection() == cameraBeforeImport, "heightmap imports preserve the current camera");
        const auto topId = editor.selectedNode();
        editor.moveTerrain(-1);
        check(editor.world().heights.instances[0].id == topId, "instance ordering updates");
        editor.undo();
        check(editor.world().heights.instances[1].id == topId, "instance ordering undo");
        editor.removeTerrain();
        check(editor.sceneNodes().size() == 9, "remove instance");
        editor.undo();
        check(editor.sceneNodes().size() == 10, "undo removal restores instance");
        check(editor.save(QUrl::fromLocalFile(tmp.filePath("terrain.wbench"))), "save instance project");
        QFile::remove(tmp.filePath("hill.png"));
        QFile::remove(tmp.filePath("mask.png"));
        check(editor.open(QUrl::fromLocalFile(tmp.filePath("terrain.wbench"))) &&
                  editor.sceneNodes().size() == 10,
              "embedded terrain reopens without PNGs");
        editor.setSelectedNode(topId);
        editor.setTool(-1);
        editor.focusTerrain();
        check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 15000), "instance preview rendered");
        QTest::qWait(150);
        check(win->grabWindow().save("test-output/terrain-0.13.0.png"), "capture terrain instance controls");
        auto *detailScroll = win->findChild<QQuickItem *>("sceneDetailsScroll");
        auto *detailFlickable = detailScroll->property("contentItem").value<QObject *>();
        auto *removeInstance = win->findChild<QQuickItem *>("removeTerrainButton");
        check(detailFlickable && removeInstance, "terrain panel exposes scrollable lower actions");
        detailFlickable->setProperty("contentY", detailFlickable->property("contentHeight").toDouble() -
                                                     detailFlickable->property("height").toDouble());
        QTest::qWait(100);
        const auto removePoint = removeInstance->mapToItem(detailScroll, {0, removeInstance->height() / 2});
        check(removePoint.y() >= 0 && removePoint.y() < detailScroll->height(),
              "scrolling reveals terrain mask and removal controls");
        check(win->grabWindow().save("test-output/terrain-actions-0.13.0.png"),
              "capture lower terrain controls");
        auto *blendControl = win->findChild<QQuickItem *>("terrainBlend");
        auto *smoothControl = win->findChild<QQuickItem *>("terrainBlendSmoothness");
        auto *edgeControl = win->findChild<QQuickItem *>("terrainBlendEdge");
        check(blendControl && smoothControl && edgeControl && !smoothControl->isVisible(),
              "smart settings hidden in existing blend modes");
        detailFlickable->setProperty("contentY", 0);
        QTest::qWait(50);
        auto scrollTo = [&](QQuickItem *item) {
            const double current = detailFlickable->property("contentY").toDouble();
            const double target = current + item->mapToItem(detailScroll, {0, 0}).y() - 60;
            detailFlickable->setProperty("contentY", std::max(0., target));
            QTest::qWait(80);
        };
        scrollTo(blendControl);
        blendControl->forceActiveFocus();
        QTest::keyClick(win, Qt::Key_End);
        check(QTest::qWaitFor([&] { return editor.terrainDetails()["blend"].toInt() == 4; }, 3000),
              "blend selector keyboard chooses smart mode");
        check(smoothControl->isVisible() && edgeControl->isVisible(), "smart controls appear in details");
        scrollTo(smoothControl);
        auto *smoothInput =
            qobject_cast<QQuickItem *>(smoothControl->property("contentItem").value<QObject *>());
        check(smoothInput, "smart smoothing input");
        smoothInput->forceActiveFocus();
        QTest::keyClick(win, Qt::Key_A, Qt::ControlModifier);
        for (auto key : {Qt::Key_6, Qt::Key_4, Qt::Key_Slash, Qt::Key_2})
            QTest::keyClick(win, key);
        QTest::keyClick(win, Qt::Key_Return);
        check(editor.terrainDetails()["blendSmoothness"].toInt() == 32,
              "smart smoothing supports typed arithmetic");
        check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 15000), "smart UI preview settles");
        win->grabWindow().save("test-output/smart-controls-0.13.0.png");
        editor.undo();
        editor.undo();
        check(editor.terrainDetails()["blend"].toInt() == 1 && !smoothControl->isVisible(),
              "smart GUI changes undo to previous mode without changing other parameters");
        detailFlickable->setProperty("contentY", 0);
        v->resetCamera();
        editor.setTool(-1);
        v->forceActiveFocus();
        QTest::qWait(80);
        QElapsedTimer instanceLatency;
        instanceLatency.start();
        editor.setNodeVisible(topId, false);
        check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 15000),
              "visibility optimized rebuild settles");
        const auto visibilityMs = instanceLatency.elapsed();
        check(editor.scene()->updatedChunks < 64, "instance toggle rebuilds only its footprint");
        editor.undo();
        check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 15000), "visibility undo settles");
        auto originalInstance = editor.world().heights.instances.back();
        instanceLatency.restart();
        editor.beginTerrainEdit();
        const auto beforePreviewSerial = editor.scene()->revision;
        int liveSnapshots = 0;
        uint64_t lastSerial = beforePreviewSerial;
        for (int n = 0; n < 180; ++n) {
            editor.setTerrainOption("x", originalInstance.x + (n % 24) + 1);
            QTest::qWait(16);
            if (editor.scene()->provisional && editor.scene()->revision > lastSerial) {
                ++liveSnapshots;
                lastSerial = editor.scene()->revision;
            }
        }
        check(liveSnapshots >= 2, "continuous moving input publishes previews without waiting for a pause");
        check(QTest::qWaitFor(
                  [&] {
                      return editor.scene()->provisional && editor.scene()->revision > beforePreviewSerial &&
                             editor.scene()->sourceRevision == editor.revision();
                  },
                  30000),
              "active transform publishes complete provisional snapshots without mixed preview tiles");
        editor.endTerrainEdit();
        check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 15000),
              "coalesced exact transform rebuild settles");
        check(!editor.scene()->provisional, "released transform replaces provisional mesh with exact mesh");
        check(std::none_of(editor.scene()->farTiles.begin(), editor.scene()->farTiles.end(),
                           [](const auto &tile) { return tile.mesh->provisional; }),
              "release rebuilds every temporary tile at final precision");
        std::cout << "Transform interaction 180 updates, " << liveSnapshots << " live snapshots in "
                  << instanceLatency.elapsed() << " ms, final build " << editor.scene()->buildMilliseconds
                  << " ms; visibility " << visibilityMs << " ms\n";
        editor.undo();
        check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 15000), "interaction undo settles");
        auto overlay = v->gizmoOverlay();
        check(overlay["active"].toBool() && overlay["markers"].toList().size() == 2,
              "projected instance markers and gizmo visible");
        const auto originalCamera = v->cameraState();
        const QPoint turn = v->mapToScene(v->boundingRect().center()).toPoint();
        QTest::mousePress(win, Qt::RightButton, Qt::NoModifier, turn);
        int projectedFrames = 0;
        bool aligned = true;
        auto sync = QObject::connect(win, &QQuickWindow::afterAnimating, win, [&] {
            const auto markers = v->gizmoOverlay().value("markers").toList();
            if (markers.isEmpty()) return;
            ++projectedFrames;
            auto *badge = visualItem(v->parentItem(), "instanceBadge0");
            const auto current = markers.front().toMap();
            const QPointF center(current["x"].toDouble(), current["y"].toDouble());
            aligned &= badge && badge->isVisible() &&
                       QLineF(center, badge->mapToItem(v, badge->boundingRect().center())).length() < .1;
        });
        for (int i=0; i<12; ++i)
            QTest::mouseMove(win, turn + QPoint(i%2 ? -9 : 9, 0), 10);
        QTest::qWait(70);
        QObject::disconnect(sync);
        QTest::mouseRelease(win, Qt::RightButton, Qt::NoModifier, turn);
        check(projectedFrames >= 2 && aligned, "badges follow the current camera before render sync");
        v->applyCamera(originalCamera);
        auto marker = overlay["markers"].toList().last().toMap();
        editor.setSelectedNode("terrain-base-1");
        auto iconPoint = v->mapToScene({marker["x"].toDouble(), marker["y"].toDouble()}).toPoint();
        QTest::mousePress(win, Qt::RightButton, Qt::NoModifier, iconPoint);
        QTest::mousePress(win, Qt::LeftButton, Qt::NoModifier, iconPoint);
        check(editor.selectedNode() == "terrain-base-1" && !v->gizmoDragging(),
              "combined navigation buttons bypass instance markers");
        QTest::mouseRelease(win, Qt::LeftButton, Qt::NoModifier, iconPoint);
        QTest::mouseRelease(win, Qt::RightButton, Qt::NoModifier, iconPoint);
        QTest::mouseClick(win, Qt::LeftButton, Qt::NoModifier, iconPoint);
        check(editor.selectedNode() == topId, "click viewport icon selects the instance");
        auto anchorScreen = [&] {
            const auto data = v->gizmoOverlay();
            return QPointF(data["cx"].toDouble(), data["cy"].toDouble());
        };
        const auto fixedAnchor = anchorScreen();
        const auto selectedMarker = v->gizmoOverlay()["markers"].toList().last().toMap();
        check(QLineF(fixedAnchor, {selectedMarker["x"].toDouble(), selectedMarker["y"].toDouble()}).length() <
                  .01,
              "instance badge and transform center coincide");
        editor.setTerrainOption("scaleY", 180);
        check(QLineF(fixedAnchor, anchorScreen()).length() < .01,
              "anchor ignores raised surface from scaling");
        editor.setTerrainOption("enabled", false);
        check(QLineF(fixedAnchor, anchorScreen()).length() < .01,
              "anchor ignores visibility and combined terrain");
        editor.undo();
        editor.undo();
        const auto centerStart = v->mapToScene(fixedAnchor).toPoint();
        QTest::mousePress(win, Qt::LeftButton, Qt::NoModifier, centerStart);
        check(v->gizmoDragging() && v->gizmoOverlay()["axis"].toInt() == 3,
              "selected icon does not intercept shared white center");
        QTest::mouseMove(win, centerStart + QPoint(25, 0), 40);
        QTest::mouseRelease(win, Qt::LeftButton, Qt::NoModifier, centerStart + QPoint(25, 0));
        check(editor.world().heights.instances.back().x != originalInstance.x ||
                  editor.world().heights.instances.back().z != originalInstance.z,
              "shared white center translates instance");
        editor.undo();
        auto dragAxis = [&](int mode, int axis, bool cancel) {
            v->setGizmoMode(mode);
            auto data = v->gizmoOverlay();
            auto pts = data["axes"].toList()[axis].toMap()["points"].toList();
            QPointF localStart, localEnd;
            if (mode == 1) {
                auto a = pts[8].toMap(), b = pts[13].toMap();
                localStart = {a["x"].toDouble(), a["y"].toDouble()};
                localEnd = {b["x"].toDouble(), b["y"].toDouble()};
            } else {
                auto a = pts[0].toMap(), b = pts[1].toMap();
                QPointF start(a["x"].toDouble(), a["y"].toDouble()),
                    end(b["x"].toDouble(), b["y"].toDouble());
                localStart = start + (end - start) * .75;
                localEnd = localStart + (end - start) * .35;
            }
            auto start = v->mapToScene(localStart).toPoint(), end = v->mapToScene(localEnd).toPoint();
            QTest::mousePress(win, Qt::LeftButton, Qt::NoModifier, start);
            check(v->gizmoDragging(), "gizmo handle captures drag");
            QTest::mouseMove(win, end, 40);
            check(!v->gizmoOverlay()["readout"].toString().isEmpty(),
                  "gizmo reports actual transform amount");
            if (mode == 0 && !cancel) {
                auto moved = v->gizmoOverlay();
                check(QLineF(QPointF(data["cx"].toDouble(), data["cy"].toDouble()),
                             QPointF(moved["cx"].toDouble(), moved["cy"].toDouble()))
                              .length() > 1,
                      "gizmo display follows translation during drag");
                check(!moved["readout"].toString().contains("Y") &&
                          !moved["readout"].toString().contains("Z") &&
                          !moved["readout"].toString().contains("Ctrl"),
                      "single-axis readout stays compact");
                win->grabWindow().save("test-output/gizmo-active-0.13.0.png");
            }
            if (mode == 1) {
                check(v->gizmoOverlay()["sector"].toList().size() > 3 &&
                          !v->gizmoOverlay()["ticks"].toList().isEmpty(),
                      "rotation gesture exposes sector protractor");
                win->grabWindow().save("test-output/rotation-sector-0.13.0.png");
            }
            if (cancel)
                QTest::keyClick(win, Qt::Key_Escape);
            QTest::mouseRelease(win, Qt::LeftButton, Qt::NoModifier, end);
        };
        QTest::keyClick(win, Qt::Key_E);
        check(v->gizmoMode() == 1, "E selects rotate without flying");
        QTest::keyClick(win, Qt::Key_R);
        check(v->gizmoMode() == 2, "R selects scale");
        QTest::keyClick(win, Qt::Key_W);
        check(v->gizmoMode() == 0, "W selects translate without RMB");
        check(editor.importShortcuts(QUrl::fromLocalFile(QCoreApplication::applicationDirPath()+"/keymaps/blender.json")),
              "use Blender for selected terrain");
        QTest::keyClick(win, Qt::Key_R);
        check(v->gizmoMode() == 1, "Blender R rotates");
        QTest::keyClick(win, Qt::Key_S);
        check(v->gizmoMode() == 2 && editor.tool() == -1, "Blender S scales selected terrain");
        QTest::keyClick(win, Qt::Key_G);
        check(v->gizmoMode() == 0, "Blender G translates");
        editor.resetShortcuts();
        dragAxis(0, 0, false);
        check(editor.world().heights.instances.back().x != originalInstance.x,
              "axis drag translates terrain");
        editor.undo();
        check(editor.world().heights.instances.back() == originalInstance,
              "entire translate drag is one undo");
        dragAxis(2, 0, false);
        check(editor.world().heights.instances.back().scaleX != 100, "axis drag scales terrain");
        editor.undo();
        check(editor.world().heights.instances.back() == originalInstance, "scale drag undo");
        dragAxis(1, 1, false);
        check(editor.world().heights.instances.back() != originalInstance, "ring drag rotates terrain");
        check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 20000), "rotated terrain preview settles");
        win->grabWindow().save("test-output/rotate-0.13.0.png");
        editor.undo();
        check(editor.world().heights.instances.back() == originalInstance, "rotation drag undo");
        dragAxis(0, 0, true);
        check(editor.world().heights.instances.back() == originalInstance && !editor.terrainEditing(),
              "Esc cancels transform transaction");
        v->setGizmoMode(0);
        auto plane = v->gizmoOverlay()["planes"].toList()[1].toMap()["points"].toList();
        QPointF planeCenter;
        for (auto point : plane) {
            auto p = point.toMap();
            planeCenter += QPointF(p["x"].toDouble(), p["y"].toDouble()) / 4.;
        }
        auto planeStart = v->mapToScene(planeCenter).toPoint();
        QTest::mousePress(win, Qt::LeftButton, Qt::NoModifier, planeStart);
        check(v->gizmoDragging() && v->gizmoOverlay()["axis"].toInt() == 5, "XZ plane handle is selectable");
        QTest::mouseMove(win, planeStart + QPoint(18, 12), 30);
        QTest::mouseRelease(win, Qt::LeftButton, Qt::NoModifier, planeStart + QPoint(18, 12));
        auto planeMoved = editor.world().heights.instances.back();
        check(planeMoved.y == originalInstance.y &&
                  (planeMoved.x != originalInstance.x || planeMoved.z != originalInstance.z),
              "plane handle constrains translation to XZ");
        editor.undo();
        editor.setTerrainOption("rotationY", 90);
        v->setGizmoMode(2);
        auto directionOf = [](QVariantMap data, int axis) {
            const auto points = data["axes"].toList()[axis].toMap()["points"].toList();
            auto first = points.front().toMap(), last = points.back().toMap();
            return QPointF(last["x"].toDouble() - first["x"].toDouble(),
                           last["y"].toDouble() - first["y"].toDouble());
        };
        const auto localZ = directionOf(v->gizmoOverlay(), 2);
        v->setGizmoMode(0);
        const auto worldX = directionOf(v->gizmoOverlay(), 0);
        check(QPointF::dotProduct(localZ, worldX) /
                      (QLineF({}, localZ).length() * QLineF({}, worldX).length()) >
                  .999,
              "rotated scale Z handle follows actual local axis");
        dragAxis(2, 2, false);
        check(editor.world().heights.instances.back().scaleZ != 100 &&
                  editor.world().heights.instances.back().scaleX == 100,
              "rotated Z scale handle modifies only local Z");
        editor.undo();
        editor.undo();
        editor.setTerrainOptions({{"scaleX", 80}, {"scaleZ", 160}});
        v->setGizmoMode(2);
        auto scalePlane = v->gizmoOverlay()["planes"].toList()[1].toMap()["points"].toList();
        QPointF scaleCenter;
        for (auto point : scalePlane) {
            auto q = point.toMap();
            scaleCenter += QPointF(q["x"].toDouble(), q["y"].toDouble()) / 4.;
        }
        auto scaleStart = v->mapToScene(scaleCenter).toPoint();
        const auto scaleDrag =
            directionOf(v->gizmoOverlay(), 0) * .25 + directionOf(v->gizmoOverlay(), 2) * .3;
        QTest::mousePress(win, Qt::LeftButton, Qt::NoModifier, scaleStart);
        check(v->gizmoDragging() && v->gizmoOverlay()["axis"].toInt() == 5,
              "scale XZ plane captures gesture");
        QTest::mouseMove(win, scaleStart + scaleDrag.toPoint(), 40);
        const auto pairScaled = editor.world().heights.instances.back();
        check(pairScaled.scaleX != 80 && pairScaled.scaleZ != 160 && pairScaled.scaleY == 100 &&
                  std::abs(pairScaled.scaleZ - pairScaled.scaleX * 2) <= 1,
              "plane preserves unequal starting ratio and leaves third axis unchanged");
        win->grabWindow().save("test-output/scale-plane-0.13.0.png");
        QTest::mouseRelease(win, Qt::LeftButton, Qt::NoModifier, scaleStart + scaleDrag.toPoint());
        editor.undo();
        v->setSnapEnabled(true);
        QTest::mousePress(win, Qt::LeftButton, Qt::NoModifier, scaleStart);
        QTest::mouseMove(win, scaleStart + scaleDrag.toPoint(), 40);
        QTest::mouseRelease(win, Qt::LeftButton, Qt::NoModifier, scaleStart + scaleDrag.toPoint());
        const auto snappedPair = editor.world().heights.instances.back();
        check(snappedPair.scaleX != 80 && snappedPair.scaleZ == snappedPair.scaleX * 2 &&
                  snappedPair.scaleY == 100,
              "group snapping quantizes shared multiplier without distorting ratio");
        editor.undo();
        v->setSnapEnabled(false);
        editor.undo();
        auto *magnet = visualItem(win->contentItem(), "snapToggle");
        check(magnet, "magnet toolbar button present");
        QTest::mouseClick(win, Qt::LeftButton, Qt::NoModifier,
                          magnet->mapToScene({magnet->width() / 2, magnet->height() / 2}).toPoint());
        check(v->snapEnabled(), "magnet enables persistent snapping");
        dragAxis(0, 0, false);
        check((editor.world().heights.instances.back().x - originalInstance.x) % 4 == 0,
              "toolbar snapping works without Ctrl");
        editor.undo();
        v->setSnapEnabled(false);
        v->forceActiveFocus();
        QTest::keyClick(win, Qt::Key_Delete);
        std::cout << "Delete instance count " << editor.world().heights.instances.size()
                  << " selected=" << editor.selectedNode().toStdString() << " top=" << topId.toStdString()
                  << std::endl;
        check(editor.world().heights.instances.size() == 1, "Delete removes selected instance");
        editor.undo();
        check(editor.world().heights.instances.size() == 2, "Delete participates in undo");
        editor.setSelectedNode(topId);
        check(QTest::qWaitFor([&] { return visualItem(win->contentItem(), "eye_" + topId); }, 2000),
              "restored outliner delegate becomes available");
        auto *eye = visualItem(win->contentItem(), "eye_" + topId);
        check(eye, "outliner has visibility eye");
        QTest::mouseClick(eye->window(), Qt::LeftButton, Qt::NoModifier,
                          eye->mapToScene({eye->width() / 2, eye->height() / 2}).toPoint());
        check(!editor.world().heights.instances.back().enabled, "eye hides instance generation");
        editor.undo();
        result = call("sculpt_layer", {{"action", "add"}, {"expected_revision", double(editor.revision())}});
        check(!result["isError"].toBool() && editor.world().heights.layers.size() == 2,
              "MCP creates real sculpt layer");
        auto sculptId = editor.world().heights.activeLayer;
        const auto layerSelectionRevision = editor.revision();
        editor.setActiveSculptLayer("terrain-base-1");
        result = call("sculpt", {{"position", QJsonArray{0, editor.world().height(0, 0), 0}},
                                 {"tool", 0},
                                 {"radius", 1},
                                 {"strength", 4},
                                 {"expected_revision", double(layerSelectionRevision)}});
        check(result["isError"].toBool() && editor.revision() != layerSelectionRevision,
              "changing active layer invalidates pending MCP sculpt");
        editor.setActiveSculptLayer(sculptId);
        const int baseComposed = editor.world().height(0, 0);
        result = call("sculpt", {{"position", QJsonArray{0, baseComposed, 0}},
                                 {"tool", 0},
                                 {"radius", 1},
                                 {"strength", 4},
                                 {"expected_revision", double(editor.revision())}});
        check(!result["isError"].toBool() && editor.world().height(0, 0) == baseComposed + 4,
              "MCP sculpts relative height into active layer");
        editor.setNodeVisible(instanceId, false);
        editor.setNodeVisible(topId, false);
        check(editor.world().height(0, 0) == 28,
              "two hidden instances remove contributions while plus four remains");
        result = call("sculpt_layer", {{"action", "visible"},
                                       {"id", sculptId},
                                       {"enabled", false},
                                       {"expected_revision", double(editor.revision())}});
        check(!result["isError"].toBool() && editor.world().height(0, 0) == 24,
              "hiding sculpt layer removes only its delta");
        auto hiddenRevision = editor.revision();
        result = call("sculpt", {{"position", QJsonArray{0, 24, 0}},
                                 {"tool", 0},
                                 {"radius", 1},
                                 {"strength", 4},
                                 {"expected_revision", double(hiddenRevision)}});
        check(result["isError"].toBool() && editor.revision() == hiddenRevision,
              "MCP refuses sculpt on hidden layer");
        editor.setNodeVisible(sculptId, true);
        check(editor.save(QUrl::fromLocalFile(tmp.filePath("layers.wbench"))) &&
                  editor.open(QUrl::fromLocalFile(tmp.filePath("layers.wbench"))) &&
                  editor.world().height(0, 0) == 28 && editor.world().heights.activeLayer == sculptId,
              "GUI layer project reopens with relative state");
        check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 15000), "layer preview ready");
        win->grabWindow().save("test-output/layers-0.13.0.png");
        // Reproduce the reported second-image failure through the actual asynchronous importer.
        check(editor.createWorld(16384, 42, 24, 0, -60, true), "create large import/MCP world");
        const auto importCamera = v->cameraText();
        QImage largePng(2048, 2048, QImage::Format_Grayscale16);
        for (int imageId = 0; imageId < 2; ++imageId) {
            for (int z = 0; z < 2048; ++z) {
                auto row = reinterpret_cast<quint16 *>(largePng.scanLine(z));
                for (int x = 0; x < 2048; ++x)
                    row[x] = quint16((x + z + imageId * 7000) % 65536);
            }
            const auto file = tmp.filePath(QString("large-%1.png").arg(imageId));
            check(largePng.save(file), "save distinct 2K PNG fixture");
            editor.importHeightmap(QUrl::fromLocalFile(file));
            check(QTest::qWaitFor([&] { return !editor.assetBusy(); }, 15000) &&
                      editor.world().heights.instances.size() == size_t(imageId + 1),
                  "sequential distinct 2K imports both accepted");
        }
        check(v->cameraText() == importCamera, "large image imports preserve camera");
        editor.importHeightmap(QUrl::fromLocalFile(tmp.filePath("large-0.png")));
        check(QTest::qWaitFor([&] { return !editor.assetBusy(); }, 15000) &&
                  editor.world().heights.instances.size() == 3 &&
                  editor.world().heights.instances[0].image == editor.world().heights.instances[2].image,
              "identical imported content shares immutable asset");
        editor.importHeightmap(QUrl::fromLocalFile(tmp.filePath("large-0.png")), true);
        check(QTest::qWaitFor([&] { return !editor.assetBusy(); }, 15000) &&
                  editor.world().heights.instances[2].mask == editor.world().heights.instances[0].image,
              "imported mask shares identical existing image");
        check(editor.save(QUrl::fromLocalFile(tmp.filePath("large-images.wbench"))) &&
                  editor.open(QUrl::fromLocalFile(tmp.filePath("large-images.wbench"))) &&
                  editor.world().heights.instances.size() == 3 &&
                  editor.world().heights.instances[0].image == editor.world().heights.instances[2].image,
              "GUI multiple large image project saves and reopens");
        auto toolData = [&](const QJsonObject &response) {
            check(!response["isError"].toBool(), "MCP region response succeeds");
            return QJsonDocument::fromJson(
                       response["content"].toArray()[0].toObject()["text"].toString().toUtf8())
                .object();
        };
        const auto mcpBeforeRegion = editor.world().heights;
        const auto regionRevision = editor.revision();
        const auto selectionBeforeRegion = editor.selection();
        const bool undoBeforeRegion = editor.canUndo(), redoBeforeRegion = editor.canRedo();
        auto startArgs = QJsonObject{{"min", QJsonArray{-512, -512}},
                                     {"max", QJsonArray{511, 511}},
                                     {"offset", 4},
                                     {"expected_revision", double(regionRevision)}};
        auto badRegion = startArgs;
        badRegion["expected_revision"] = double(regionRevision - 1);
        check(call("height_region", badRegion)["isError"].toBool(), "stale region start rejected");
        badRegion = startArgs;
        badRegion["min"] = QJsonArray{-999999, -512};
        check(call("height_region", badRegion)["isError"].toBool(), "invalid region bounds rejected");
        const auto running = toolData(call("height_region", startArgs));
        const auto cancelledId = running["job_id"].toString();
        check(!cancelledId.isEmpty() && running["state"] == "running", "stdio returns asynchronous job ID");
        const auto cancellation =
            toolData(call("region_job", {{"job_id", cancelledId}, {"action", "cancel"}}));
        check(cancellation["state"] == "cancelling" || cancellation["state"] == "cancelled",
              "real stdio rapid cancel reaches pending job");
        check(QTest::qWaitFor([&] { return !editor.regionBusy(); }, 15000), "MCP cancelled worker settles");
        auto ended = toolData(call("region_job", {{"job_id", cancelledId}, {"action", "status"}}));
        check(ended["state"] == "cancelled" && ended["changed_columns"] == 0 &&
                  editor.revision() == regionRevision && editor.world().heights == mcpBeforeRegion &&
                  editor.canUndo() == undoBeforeRegion && editor.canRedo() == redoBeforeRegion,
              "MCP cancellation leaves values revision and history intact");
        std::cout << "Real stdio region: cancelled; unchanged revision " << regionRevision
                  << "; no committed columns\n";
        const auto runningAgain = toolData(call("height_region", startArgs));
        const auto completedId = runningAgain["job_id"].toString();
        check(call("region_job", {{"job_id", cancelledId}, {"action", "cancel"}})["isError"].toBool(),
              "stale job ID cannot cancel newer job");
        check(call("undo", {{"expected_revision", double(regionRevision)}})["isError"].toBool(),
              "busy region rejects competing writes");
        check(QTest::qWaitFor([&] { return !editor.regionBusy(); }, 15000), "MCP region completes");
        ended = toolData(call("region_job", {{"job_id", completedId}, {"action", "cancel"}}));
        check(ended["state"] == "completed" && ended["changed_columns"] == 1048576 &&
                  editor.revision() == regionRevision + 1 && editor.selection() == selectionBeforeRegion,
              "completed job cannot be retroactively cancelled or change GUI selection");
        check(!call("undo", {{"expected_revision", double(editor.revision())}})["isError"].toBool() &&
                  editor.world().heights == mcpBeforeRegion,
              "MCP region undo restores entire snapshot");
        check(!call("redo", {{"expected_revision", double(editor.revision())}})["isError"].toBool() &&
                  editor.world().height(0, 0) == mcpBeforeRegion[editor.world().column(0, 0)] + 4,
              "MCP region redo uses shared snapshot");
        check(editor.createWorld(128, 42, 24, 0, -60, true), "replace completed job world");
        check(call("region_job", {{"job_id", completedId}, {"action", "status"}})["isError"].toBool(),
              "new project expires old task ID");
        editor.setMcpEnabled(false);
        check(!editor.mcpEnabled(), "MCP disabled");
        bridge.closeWriteChannel();
        check(QTest::qWaitFor([&] { return bridge.state() == QProcess::NotRunning; }, 5000),
              "MCP bridge exits on stdin EOF");
        // Creation and local history invalidation, with the real renderer.
        check(editor.createWorld(128, 42, 24, 0, -60, true), "create configured flat world");
        check(editor.world().seed == 42 && editor.world().seaLevel == -60 &&
                  editor.world().height(0, 0) == 24 && editor.world().overrides.empty(),
              "creation parameters applied");
        check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 15000), "flat world rendered");
        const auto fullBuild = editor.scene()->buildMilliseconds;
        editor.setTool(0);
        editor.setRadius(1);
        editor.beginStroke();
        editor.stamp({true, -24, 24, -24, {-23.5f, 25, -23.5f}, {0, 1, 0}, wb::Grass}, false);
        editor.endStroke();
        check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 15000), "small stroke rendered");
        auto localScene = editor.scene();
        editor.undo();
        check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 15000), "local undo rendered");
        int sameChunks = 0;
        for (size_t i = 0; i < localScene->chunks.size(); ++i)
            if (localScene->chunks[i] == editor.scene()->chunks[i])
                ++sameChunks;
        check(editor.scene()->updatedChunks == 1 && sameChunks == 63,
              "undo keeps 63 of 64 meshes instead of rebuilding world");
        std::cout << "Mesh full " << fullBuild << " ms / undo " << editor.scene()->buildMilliseconds
                  << " ms (1 of 64 chunks)\n";
        editor.redo();
        check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 15000) &&
                  editor.scene()->updatedChunks == 1,
              "redo updates one chunk");
        editor.setTool(1);
        editor.setBrushOption("fillHoles", false);
        editor.setRadius(9);
        editor.setBrushOption("decay", .75);
        editor.setTool(0);
        editor.setRadius(3);
        editor.setBrushOption("decay", .25);
        editor.setBrushOption("shape", 1);
        editor.setTool(1);
        check(editor.radius() == 9 && editor.brushOptions()["decay"].toDouble() == .75 &&
                  editor.brushShape() == 0,
              "brush settings remain independent between tools");
        {
            Editor another;
            another.setTool(1);
            check(another.radius() == 9 && another.brushOptions()["decay"].toDouble() == .75,
                  "per-tool settings persist");
        }
        editor.setTool(0);
        editor.setRadius(3);
        editor.setBrushOption("shape", 0);
        v->resetCamera();
        check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 15000), "stationary brush fixture ready");
        // Programmatic editor operations above can leave the desktop window
        // inactive. A held brush intentionally stops when it loses activation.
        win->requestActivate();
        check(QTest::qWaitForWindowActive(win), "held brush test window active");
        v->forceActiveFocus();
        point = v->mapToScene(QPointF(v->width() * .5, v->height() * .6)).toPoint();
        QTest::mouseMove(win, point);
        const auto preHeldHit = v->hit();
        const int preHeldHeight = preHeldHit.valid ? editor.world().height(preHeldHit.x, preHeldHit.z) : 0;
        QTest::mousePress(win, Qt::LeftButton, Qt::NoModifier, point);
        const auto anchored = v->hit();
        QTest::qWait(550);
        const auto held = v->hit();
        QTest::mouseRelease(win, Qt::LeftButton, Qt::NoModifier, point);
        if (!anchored.valid || held.x != anchored.x || held.z != anchored.z || held.y <= anchored.y)
            std::cerr << "Held brush active=" << win->isActive() << " focus=" << v->hasActiveFocus()
                      << " height=" << anchored.y << " -> " << held.y << std::endl;
        check(anchored.valid && held.x == anchored.x && held.z == anchored.z && held.y > anchored.y,
              "stationary held brush raises fixed XZ instead of repicking slope");
        editor.undo();
        check(preHeldHit.valid && editor.world().height(preHeldHit.x, preHeldHit.z) == preHeldHeight,
              "stationary held brush is one undoable stroke");
        editor.setRadius(12);
        editor.setBrushOption("decay", .5);
        check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 15000), "brush preview ready");
        QTest::mouseMove(win, point + QPoint(1, 0));
        QTest::qWait(120);
        check(win->grabWindow().save("test-output/brush-decay-0.13.0.png"), "capture both decay rings");
        editor.setSelection(-8, -8, 7, 7);
        v->forceActiveFocus();
        QTest::keyClick(win, Qt::Key_D, Qt::ControlModifier);
        check(!editor.selectionRect().isValid(), "Ctrl+D clears selection");
        editor.setSelection(-8, -8, 7, 7);
        const auto beforeRegion = editor.world();
        check(editor.adjustSelectedHeight(6) && editor.assetBusy(), "region operation starts asynchronously");
        check(!editor.adjustSelectedHeight(2), "concurrent region request rejected");
        check(QTest::qWaitFor([&] { return !editor.assetBusy() && !editor.meshBusy(); }, 15000),
              "region operation settles");
        check(editor.world().height(0, 0) == beforeRegion.height(0, 0) + 6 &&
                  editor.world().height(10, 10) == beforeRegion.height(10, 10) &&
                  editor.world().overrides == beforeRegion.overrides,
              "batch changes only selected columns and preserves independent voxels");
        editor.undo();
        check(editor.world().heights == beforeRegion.heights, "batch is one undo");
        editor.redo();
        check(editor.world().height(0, 0) == beforeRegion.height(0, 0) + 6, "batch redo");
        const std::weak_ptr<const wb::TerrainEdits> publishedRegion = editor.world().heights.foundation;
        editor.undo();
        check(editor.save(QUrl::fromLocalFile(tmp.filePath("drop-source.wbench"))),
              "save native drop fixture");
        const QUrl dropUrl = QUrl::fromLocalFile(tmp.filePath("drop-source.wbench"));
        check(editor.acceptsProjectDrop({dropUrl}) && !editor.acceptsProjectDrop({dropUrl, dropUrl}) &&
                  !editor.acceptsProjectDrop({QUrl("https://example.com/x.wbench")}),
              "project drop accepts one existing local project only");
        check(editor.createWorld(64, 11, 10, 0, -60, true), "prepare different drop destination");
        check(QTest::qWaitFor([&] { return !editor.meshBusy() && publishedRegion.expired(); }, 15000),
              "opening a new world releases discarded region snapshot and completed future result");
        auto sendDrop = [&] {
            QMimeData mime;
            mime.setUrls({dropUrl});
            QPoint pos = win->contentItem()->mapToScene({win->width() * .45, win->height() * .45}).toPoint();
            QDragEnterEvent enter(pos, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
            QCoreApplication::sendEvent(win, &enter);
            check(enter.isAccepted(), "native drag enter accepts wbench");
            QDropEvent drop(pos, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
            QCoreApplication::sendEvent(win, &drop);
            check(drop.isAccepted(), "native drop accepted");
        };
        sendDrop();
        check(QTest::qWaitFor([&] { return editor.projectPath() == dropUrl.toLocalFile() &&
                  !win->findChild<QObject *>("projectLoading")->property("visible").toBool(); }, 15000) &&
                  editor.world().width == 128,
              "dropping opens the project through UI");
        editor.beginStroke();
        editor.stamp({true, 0, editor.world().height(0, 0), 0, {.5f, 25, .5f}, {0, 1, 0}, wb::Grass}, false);
        editor.endStroke();
        const auto dirtyDropWorld = editor.world().heights;
        sendDrop();
        check(win->property("pendingAction").toString() == "drop" && editor.world().heights == dirtyDropWorld,
              "dirty project drop waits for save decision");
        auto *unsaved = win->findChild<QObject *>("unsavedDialog");
        check(unsaved && QMetaObject::invokeMethod(unsaved, "reject"), "cancel native save dialog");
        check(win->property("pendingAction").toString().isEmpty() && editor.world().heights == dirtyDropWorld,
              "cancel clears pending drop and preserves unsaved edits");
        win->requestActivate();
        check(QTest::qWaitForWindowActive(win), "main window active after native prompt closes");
        editor.undo();
        check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 15000), "drop and undo settled");
        const auto beforeSelection = editor.world().heights;
        const auto selectionRevision = editor.revision();
        editor.setTool(6);
        QTest::qWait(60);
        auto *selectionPanel = win->findChild<QQuickItem *>("selectionSettings");
        check(selectionPanel && selectionPanel->isVisible() &&
                  !win->findChild<QQuickItem *>("brushToolControls")->isVisible(),
              "selection tool opens dedicated left controls");
        point = v->mapToScene(QPointF(v->width() * .40, v->height() * .55)).toPoint();
        QTest::mousePress(win, Qt::LeftButton, Qt::NoModifier, point);
        QTest::mouseMove(win, point + QPoint(100, 60), 30);
        QTest::mouseRelease(win, Qt::LeftButton, Qt::NoModifier, point + QPoint(100, 60));
        if (editor.selectionRect().width() <= 1 || editor.selectionRect().height() <= 1 ||
            editor.revision() != selectionRevision) {
            std::cerr << "Selection diagnostic: tool=" << editor.tool()
                      << " rect=" << editor.selectionRect().x() << "," << editor.selectionRect().y() << ","
                      << editor.selectionRect().width() << "," << editor.selectionRect().height()
                      << " hit=" << v->hit().valid << " revision=" << editor.revision()
                      << " expected=" << selectionRevision << " windowActive=" << win->isActive()
                      << " dims=" << v->width() << "," << v->height() << "\n";
            win->grabWindow().save("test-output/selection-failure-0.13.0.png");
        }
        check(editor.selectionRect().width() > 1 && editor.selectionRect().height() > 1 &&
                  editor.world().heights == beforeSelection && editor.revision() == selectionRevision,
              "actual mouse drag selects rectangle without changing terrain");
        QTest::qWait(120);
        check(win->grabWindow().save("test-output/selection-0.13.0.png"), "capture selection boundary");
        editor.clearSelection();
        editor.setTool(1);
        QTest::qWait(30);
        auto *depthControls = win->findChild<QQuickItem *>("fillDepthControls");
        check(depthControls && !depthControls->isVisible(), "fill depth hidden unless enabled");
        editor.setBrushOption("fillHoles", true);
        QTest::qWait(30);
        check(depthControls->isVisible(), "fill depth shown when enabled");
        editor.setBrushOption("fillHoles", false);
        QDir().mkpath(tmp.filePath("jar-folder"));
        QDir().mkpath(tmp.filePath("pack-folder"));
        editor.rememberDialogFolder("baseResource", QUrl::fromLocalFile(tmp.filePath("jar-folder/game.jar")));
        editor.rememberDialogFolder("overlayResource",
                                    QUrl::fromLocalFile(tmp.filePath("pack-folder/pack.zip")));
        check(editor.dialogFolder("baseResource") != editor.dialogFolder("overlayResource"),
              "separate picker histories");
        check(editor.save(QUrl::fromLocalFile(tmp.filePath("without-resources.wbench"))),
              "save project before default resources");
        const QString resource = tmp.filePath("texture-pack.zip");
        {
            QImage tile(16, 16, QImage::Format_RGBA8888);
            tile.fill(Qt::cyan);
            QByteArray png;
            QBuffer buffer(&png);
            buffer.open(QIODevice::WriteOnly);
            tile.save(&buffer, "PNG");
            QZipWriter zip(resource);
            zip.addFile("assets/minecraft/textures/block/stone.png", png);
            zip.close();
        }
        QSignalSpy progressSpy(&editor, &Editor::assetProgressChanged);
        int progressLast = 0;
        bool progressMonotonic = true;
        auto progressConnection = QObject::connect(&editor, &Editor::assetProgressChanged, [&] {
            progressMonotonic &= editor.assetProgress() >= progressLast;
            progressLast = editor.assetProgress();
        });
        editor.importResource(QUrl::fromLocalFile(resource), false);
        check(QTest::qWaitFor([&] { return !editor.assetBusy() && !editor.meshBusy(); }, 10000),
              "async resource import settles");
        QObject::disconnect(progressConnection);
        check(progressSpy.size() > 3 && progressMonotonic && editor.assetProgress() == 100 &&
                  !editor.assetLog().isEmpty(),
              "resource progress and live logs");
        check(editor.defaultResourceSources() == QStringList{resource},
              "successful manual import becomes default");
        check(QTest::qWaitFor(
                  [&] {
                      return !win->findChild<QObject *>("editorSettingsDialog")->property("visible").toBool();
                  },
                  3000),
              "automatic resource progress window closes after success and mesh completion");
        const auto cached = editor.world().assets;
        editor.newWorld();
        check(QTest::qWaitFor([&] { return !editor.assetBusy() && !editor.meshBusy(); }, 15000) &&
                  editor.world().assets == cached && editor.assetLog().contains("复用"),
              "new world reuses parsed default resource");
        check(editor.open(QUrl::fromLocalFile(tmp.filePath("without-resources.wbench"))),
              "open project without own resources");
        check(QTest::qWaitFor([&] { return !editor.assetBusy() && !editor.meshBusy(); }, 15000) &&
                  editor.world().assets == cached && !editor.modified(),
              "resource-free project inherits default without false dirty state");
        {
            Editor restarted;
            restarted.initializeResources();
            check(QTest::qWaitFor([&] { return !restarted.assetBusy() && !restarted.meshBusy(); }, 15000) &&
                      restarted.world().resourcePaths == QStringList{resource},
                  "fresh editor automatically reloads persistent default");
            const auto previousAssets = restarted.world().assets;
            QSignalSpy failures(&restarted, &Editor::failure);
            restarted.importResource(QUrl::fromLocalFile(tmp.filePath("missing.jar")), false);
            check(QTest::qWaitFor([&] { return !restarted.assetBusy(); }, 15000) && failures.size() == 1 &&
                      restarted.world().assets == previousAssets &&
                      restarted.defaultResourceSources() == QStringList{resource},
                  "failed manual import preserves current and default resources");
            QFile changedResource(resource);
            check(changedResource.open(QIODevice::Append) && changedResource.write("\n") == 1,
                  "modify resource cache fixture");
            changedResource.close();
            restarted.newWorld();
            check(QTest::qWaitFor([&] { return !restarted.assetBusy() && !restarted.meshBusy(); }, 15000) &&
                      restarted.world().assets && restarted.world().assets != previousAssets &&
                      !restarted.assetLog().contains("复用"),
                  "changed resource invalidates in-process cache");
        }
        check(editor.world().assets && editor.world().assets->thumbnails.contains("minecraft:block/stone"),
              "texture-only pack applied");
        check(!editor.blockCatalog("stone").isEmpty() &&
                  editor.blockCatalog("stone")[0].toMap()["name"] == "minecraft:stone",
              "exact catalog result ranks first");
        check(!editor.blockCatalog("shitou").isEmpty() && !editor.blockCatalog("st").isEmpty(),
              "pinyin and initials UI search");
        check(!editor.blockCatalog("石").isEmpty(), "Chinese material search");
        check(editor.save(QUrl::fromLocalFile(tmp.filePath("resources.wbench"))), "save resource paths");
        auto *loading = win->findChild<QObject *>("projectLoading");
        auto *settingsWindow = win->findChild<QObject *>("editorSettingsDialog");
        check(loading && settingsWindow && editor.openInteractive(QUrl::fromLocalFile(tmp.filePath("resources.wbench"))) &&
              loading->property("visible").toBool() && editor.assetBusy(), "opening feedback precedes project read");
        bool diagnosticsShown = false;
        check(QTest::qWaitFor([&] {
            diagnosticsShown |= settingsWindow->property("visible").toBool();
            return !loading->property("visible").toBool();
        }, 15000) && !diagnosticsShown && loading->property("progress").toInt() == 100 &&
              editor.projectFrameReady(), "one opening window covers resource restore through first frame");
        check(QTest::qWaitFor([&] { return !editor.assetBusy() && !editor.meshBusy(); }, 10000),
              "asynchronous resource restoration");
        check(editor.world().assets && !editor.modified(), "resource restoration retains saved state");
        const auto defaultBefore = editor.defaultResourceSources();
        const auto alternate = tmp.filePath("alternate.zip");
        QFile::copy(resource, alternate);
        auto explicitWorld = editor.world();
        explicitWorld.resourcePaths = {alternate};
        QString projectError;
        check(wb::saveProject(tmp.filePath("explicit.wbench"), explicitWorld, projectError),
              "project-specific resource fixture");
        check(editor.open(QUrl::fromLocalFile(tmp.filePath("explicit.wbench"))),
              "open project-specific resources");
        check(QTest::qWaitFor([&] { return !editor.assetBusy() && !editor.meshBusy(); }, 15000) &&
                  editor.world().resourcePaths == QStringList{alternate} &&
                  editor.defaultResourceSources() == defaultBefore,
              "project sources take precedence without changing defaults");
        editor.removeResource(0);
        check(!editor.world().assets && editor.modified(), "removing resource marks project modified");
        check(editor.defaultResourceSources().isEmpty(), "removing base clears remembered defaults");
        check(QTest::qWaitFor([&] { return !win->property("autoCloseResources").toBool(); }, 3000),
              "resource auto-close drains after rapid repeated loads");
        auto *manualSettings = win->findChild<QObject *>("editorSettingsDialog");
        win->setProperty("autoCloseResources", false);
        QMetaObject::invokeMethod(manualSettings, "open");
        QTest::qWait(500);
        check(manualSettings->property("visible").toBool(), "manually opened diagnostics stay open");
        QMetaObject::invokeMethod(manualSettings, "close");
        QElapsedTimer largeTimer;
        largeTimer.start();
        check(editor.createWorld(16384, 42, 24, 0, -60, true, 12289), "large rectangular creation");
        const auto creationMs = largeTimer.elapsed();
        check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 20000) &&
                  editor.scene()->chunks.size() <= 81 && !editor.scene()->farTiles.empty(),
              "large preview keeps bounded exact chunks and full far coverage");
        const auto firstLargePreview = largeTimer.elapsed();
        v->frameWorld();
        check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 20000), "full map frame settles");
        QTest::qWait(150);
        win->grabWindow().save("test-output/full-16k-0.13.0.png");
        auto projectFar = [&](int x, int z) {
            auto p =
                v->viewProjection() * QVector4D(x + .5f, float(editor.world().height(x, z) + 1), z + .5f, 1);
            return v
                ->mapToScene(
                    QPointF((p.x() / p.w() * .5 + .5) * v->width(), (.5 - p.y() / p.w() * .5) * v->height()))
                .toPoint();
        };
        const auto distantScreen = projectFar(6000, 4000);
        const auto beforeJumpHeight = editor.world().height(6000, 4000);
        editor.setTool(-1);
        QTest::mouseDClick(win, Qt::LeftButton, Qt::NoModifier, distantScreen);
        check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 20000) && v->camera().y() < 500 &&
                  editor.previewContains(6000, 4000) && editor.world().height(6000, 4000) == beforeJumpHeight,
              "double clicking far terrain enters exact editing without sculpting proxy");
        editor.setTool(6);
        auto *selectAll = win->findChild<QObject *>("selectWholeMap");
        check(selectAll && QMetaObject::invokeMethod(selectAll, "clicked"), "select whole map action");
        check(editor.selectionRect() == QRect(editor.world().originX, editor.world().originZ, 16384, 12289),
              "whole-map selection covers rectangular world including edge columns");
        QTest::qWait(30);
        auto *applyHeight = win->findChild<QObject *>("applySelectionHeight");
        check(applyHeight && !applyHeight->property("enabled").toBool(),
              "oversized region action is visibly disabled instead of silently truncating");
        for (const auto &entry : {std::pair{"selectionMinX", 6000},
                                  {"selectionMinZ", 4000},
                                  {"selectionMaxX", 5969},
                                  {"selectionMaxZ", 3969}}) {
            auto *field = win->findChild<QObject *>(entry.first);
            check(field && field->setProperty("value", entry.second), "coordinate selection input");
        }
        auto *applyBounds = win->findChild<QObject *>("applySelectionBounds");
        check(applyBounds && QMetaObject::invokeMethod(applyBounds, "clicked"), "apply coordinate selection");
        check(editor.selectionRect() == QRect(5969, 3969, 32, 32),
              "coordinate selection normalizes reversed endpoints inclusively");
        auto *focusSelection = win->findChild<QObject *>("focusSelection");
        check(focusSelection && QMetaObject::invokeMethod(focusSelection, "clicked") &&
                  editor.previewContains(5984, 3984),
              "selection focus loads exact editing area at authoritative coordinates");
        editor.clearSelection();
        editor.setTool(-1);
        v->frameWorld();
        check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 20000), "return to full map");
        QTest::qWait(550);
        const auto fullScene = editor.scene();
        check(!fullScene->farTiles.empty() &&
                  fullScene->bufferBytes + fullScene->colorBytes <= 512ull * 1024 * 1024,
              "bounded precision 16k flat overview geometry");
        editor.setTool(0);
        editor.setRadius(16);
        editor.setStrength(4);
        QTest::qWait(100); // Let the dock/tool panel layout settle before projecting.
        const auto remotePoint = projectFar(6000, 4000);
        const auto localPoint = v->mapFromScene(remotePoint);
        auto remoteDirection =
            v->viewProjection().inverted() * QVector4D(float(localPoint.x() / v->width() * 2 - 1),
                                                       float(1 - localPoint.y() / v->height() * 2), 1, 1);
        const auto remoteHit =
            editor.world().raycast(v->camera(), remoteDirection.toVector3DAffine() - v->camera(), 100000);
        check(remoteHit.valid && !editor.previewContains(remoteHit.x, remoteHit.z),
              "remote brush fixture starts outside exact residency");
        const auto remoteCamera = v->camera();
        const auto remoteMatrix = v->viewProjection();
        const auto remoteBefore = editor.world().heights;
        const int remoteHeight = editor.world().height(remoteHit.x, remoteHit.z);
        // This can be the same native pointer position as the earlier double-click.
        QTest::mouseMove(win, remotePoint + QPoint(5, 0), 20);
        QTest::mouseMove(win, remotePoint, 20);
        check(QTest::qWaitFor([&] { return v->hitText().contains("远处精确落点"); }, 2000),
              "surface brush reports exact remote target");
        QTest::mousePress(win, Qt::LeftButton, Qt::NoModifier, remotePoint);
        QTest::qWait(230);
        QTest::mouseRelease(win, Qt::LeftButton, Qt::NoModifier, remotePoint);
        if (editor.world().height(remoteHit.x, remoteHit.z) <= remoteHeight || v->camera() != remoteCamera ||
            v->viewProjection() != remoteMatrix) {
            std::cerr << "Remote brush expected " << remoteHit.x << "," << remoteHit.z << " actual "
                      << v->hit().x << "," << v->hit().z << " before/after " << remoteHeight << "/"
                      << editor.world().height(remoteHit.x, remoteHit.z) << " cameraChanged "
                      << (v->camera() != remoteCamera) << " projectionChanged "
                      << (v->viewProjection() != remoteMatrix) << "\n";
        }
        check(editor.world().height(remoteHit.x, remoteHit.z) > remoteHeight && v->camera() == remoteCamera &&
                  v->viewProjection() == remoteMatrix,
              "stationary remote brush edits authoritative column without moving camera");
        check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 20000) &&
                  !editor.previewContains(remoteHit.x, remoteHit.z) &&
                  editor.scene()->exactArea == fullScene->exactArea,
              "remote brush keeps continuous terrain and does not move exact residency");
        win->grabWindow().save("test-output/remote-brush-0.13.0.png");
        // Mesh completion is independent of the viewport's budgeted stroke
        // queue. The undo shortcut is disabled until that transaction commits.
        check(QTest::qWaitFor([&] { return !editor.commandBusy(); }, 20000),
              "remote stroke transaction committed before keyboard undo");
        win->requestActivate();
        check(QTest::qWaitForWindowActive(win), "remote undo window active after resource dialogs");
        v->forceActiveFocus();
        QTest::keyClick(win, Qt::Key_Z, Qt::ControlModifier);
        if (editor.world().heights != remoteBefore)
            std::cerr << "Remote undo diagnostic active=" << win->isActive()
                      << " focus=" << v->hasActiveFocus() << " busy=" << editor.commandBusy()
                      << " canUndo=" << editor.canUndo() << " canRedo=" << editor.canRedo() << std::endl;
        check(editor.world().heights == remoteBefore, "remote held stroke is one keyboard undo");
        QTest::keyClick(win, Qt::Key_Y, Qt::ControlModifier);
        check(editor.world().height(remoteHit.x, remoteHit.z) > remoteHeight, "remote stroke redo");
        editor.undo();
        // Distant volume/material edits now use authoritative geometry and a
        // replacement patch; they must remain reversible without moving residency.
        v->frameWorld();
        check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 20000), "reset exact residency");
        for (int tool : {4}) {
            editor.setTool(tool);
            const auto rev = editor.revision();
            const auto payload = editor.world().heights.foundation;
            const auto exact = editor.scene()->exactArea;
            QTest::mouseClick(win, Qt::LeftButton, Qt::NoModifier, projectFar(6000, 4000));
            check(editor.revision() > rev && !editor.commandBusy(),
                  "remote material clicks write one completed stroke");
            check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 20000) &&
                      editor.scene()->exactArea == exact,
                  "remote material results preserve precision residency");
            editor.undo();
            check(editor.world().heights.foundation == payload,
                  "remote material single undo restores payload");
        }
        editor.setTool(6);
        editor.setSelection(5000, 3000, 6023, 4023);
        const auto cancelRevision = editor.revision();
        const auto cancelLayer = editor.selectedNode();
        const auto cancelHeights = editor.world().heights;
        check(editor.adjustSelectedHeight(6) && editor.regionBusy(), "large asynchronous region starts");
        editor.setSelectedNode("environment-light");
        check(editor.selectedNode() == cancelLayer && !editor.adjustSelectedHeight(2),
              "region transaction prevents competing layer selection and operation");
        QTest::qWait(20);
        auto *cancelButton = win->findChild<QObject *>("cancelRegionButton");
        auto *progressBar = win->findChild<QObject *>("regionProgressBar");
        check(cancelButton && cancelButton->property("visible").toBool() && progressBar &&
                  progressBar->property("visible").toBool() && editor.regionProgress() >= 0 &&
                  editor.regionProgress() <= 99,
              "progress and cancel controls appear while region is running");
        win->grabWindow().save("test-output/region-progress-0.13.0.png");
        check(QMetaObject::invokeMethod(cancelButton, "clicked"), "cancel from actual UI control");
        check(QTest::qWaitFor([&] { return !editor.regionBusy(); }, 10000) &&
                  editor.revision() == cancelRevision && editor.world().heights == cancelHeights &&
                  editor.status().contains("已取消"),
              "cancel discards staged edits without revision or history changes");
        editor.setSelection(5000, 3000, 5512, 3512);
        check(editor.adjustSelectedHeight(6), "region over old 512-square limit accepted");
        check(QTest::qWaitFor([&] { return !editor.regionBusy() && !editor.meshBusy(); }, 30000) &&
                  editor.world().height(5000, 3000) == cancelHeights[editor.world().column(5000, 3000)] + 6 &&
                  editor.regionProgress() == 100 && editor.revision() == cancelRevision + 1,
              "large region publishes once and refreshes visible far tiles");
        editor.undo();
        check(editor.world().heights == cancelHeights, "large region undo restores exact layer snapshot");
        editor.redo();
        check(editor.world().height(5512, 3512) == cancelHeights[editor.world().column(5512, 3512)] + 6,
              "large region redo restores far corner");
        editor.undo();
        editor.clearSelection();
        editor.setTool(-1);
        check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 20000), "large history settles");
        // Edit away from the resident exact area, then verify the far summary is refreshed.
        editor.executeTool("set_blocks",
                           {{"blocks", QJsonArray{QJsonObject{{"position", QJsonArray{7000, 300, 5000}},
                                                              {"block", "minecraft:oak_planks"}}}},
                            {"expected_revision", double(editor.revision())}});
        check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 20000),
              "distant MCP edit refreshes far tiles");
        auto distantTop = [&] {
            float top = -1000;
            for (const auto &t : editor.scene()->farTiles)
                if (t.area.contains(7000, 5000))
                    top = t.mesh->upper.y();
            return top;
        };
        check(distantTop() < 301 && editor.world().block(7000, 300, 5000) == wb::Planks,
              "distant heightfield does not distort terrain into an artificial structure envelope");
        v->jumpTo(7000, 5000);
        check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 20000) &&
                  editor.previewContains(7000, 5000),
              "structure is available in automatic exact inspection");
        bool structureVisible = false;
        for (const auto &mesh : editor.scene()->chunks)
            for (const auto &vertex : mesh->opaque)
                structureVisible |= vertex.x >= 7000 && vertex.x <= 7001 && vertex.z >= 5000 &&
                                    vertex.z <= 5001 && vertex.y == 301;
        check(structureVisible,
              "local exact mesh includes the real structure without spreading its footprint");
        editor.undo();
        check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 20000) && distantTop() < 301,
              "undo invalidates distant summary");
        v->jumpTo(8000, 6000);
        check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 20000) &&
                  editor.previewContains(8000, 6000),
              "large map jump loads distant edit region");
        editor.setSelection(7998, 5998, 8002, 6002);
        editor.setSelectionOnly(true);
        editor.setTool(0);
        editor.setRadius(4);
        const int beforeInside = editor.world().height(8000, 6000),
                  beforeOutside = editor.world().height(8003, 6000);
        editor.beginStroke();
        editor.stamp({true,
                      8000,
                      beforeInside,
                      6000,
                      {8000.5f, float(beforeInside + 1), 6000.5f},
                      {0, 1, 0},
                      wb::Grass},
                     false);
        editor.endStroke();
        check(editor.world().height(8000, 6000) > beforeInside &&
                  editor.world().height(8003, 6000) == beforeOutside,
              "GUI brush respects active selection at distant coordinates");
        QSignalSpy selectedExport(&editor, &Editor::exported);
        editor.exportWorld(QUrl::fromLocalFile(tmp.path()), "local-test", true);
        check(QTest::qWaitFor([&] { return !editor.exportBusy(); }, 30000) && selectedExport.size() == 1 &&
                  QFile::exists(tmp.filePath("local-test/level.dat")),
              "editor local export completes without baking full 16K world");
        auto *exportWindow = win->findChild<QQuickWindow *>("exportProgressWindow");
        auto *log = exportWindow ? exportWindow->findChild<QObject *>("exportLog") : nullptr;
        check(exportWindow && exportWindow->isVisible() && log &&
              log->property("text").toString().contains("local-test") &&
              log->property("text").toString().contains("导出完成"), "export result and location in log window");
        if (qEnvironmentVariableIsSet("WORLDBENCH_TEST_EVIDENCE"))
            exportWindow->grabWindow().save(qEnvironmentVariable("WORLDBENCH_TEST_EVIDENCE") + "/export-result.png");
        exportWindow->hide();
        win->requestActivate();
        check(editor.save(QUrl::fromLocalFile(tmp.filePath("large.wbench"))) &&
                  editor.open(QUrl::fromLocalFile(tmp.filePath("large.wbench"))) &&
                  editor.world().width == 16384 && editor.world().depth == 12289 &&
                  editor.world().height(8000, 6000) > beforeInside,
              "large edited project save and reopen");
        check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 20000), "reopened large preview settles");
        v->frameWorld();
        check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 20000), "reopened whole map frames");
        check(!editor.selectionRect().isValid() && !editor.selectionOnly(), "open clears session selection");
        std::cout << "Large 16384x12289 creation " << creationMs << " ms / first local preview "
                  << firstLargePreview << " ms / " << editor.scene()->chunks.size() << " chunks\n";
        QTest::qWait(100);
        check(win->grabWindow().save("test-output/large-0.13.0.png"), "capture large local preview");
        editor.createWorld(128, 42, 24, 0, -60, true);
        check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 15000), "theme fixture ready");
        auto *themeDialog = win->findChild<QObject *>("surfaceThemeDialog");
        check(themeDialog && QMetaObject::invokeMethod(themeDialog, "open"), "theme editor opens");
        QTest::qWait(80);
        auto *themeEnabled = visualItem(win->contentItem(), "themeEnabled");
        auto *themeApply = visualItem(win->contentItem(), "applySurfaceTheme");
        check(themeEnabled && themeApply, "theme controls available");
        auto *defaultBand = visualItem(win->contentItem(), "themeDefaultBand");
        auto *noiseInput = visualItem(win->contentItem(), "themeNoise");
        check(defaultBand && defaultBand->isVisible() && noiseInput && !noiseInput->isEnabled(),
              "default band is a label and disabled theme cannot edit ineffective noise");
        QTest::mouseClick(
            win, Qt::LeftButton, Qt::NoModifier,
            themeEnabled->mapToScene({themeEnabled->width() / 2, themeEnabled->height() / 2}).toPoint());
        check(QMetaObject::invokeMethod(themeDialog, "chooseMaterial", Q_ARG(QVariant, 0),
                                        Q_ARG(QVariant, QString("surface"))),
              "theme material picker opens");
        QTest::qWait(80);
        auto *planksChoice = visualItem(win->contentItem(), "themeMaterialRow_minecraft:oak_planks");
        check(planksChoice, "theme material catalog includes native planks");
        QTest::mouseClick(
            win, Qt::LeftButton, Qt::NoModifier,
            planksChoice->mapToScene({planksChoice->width() / 2, planksChoice->height() / 2}).toPoint());
        QTest::mouseClick(
            win, Qt::LeftButton, Qt::NoModifier,
            themeApply->mapToScene({themeApply->width() / 2, themeApply->height() / 2}).toPoint());
        check(editor.world().theme.enabled && editor.world().block(0, 24, 0) == wb::Planks,
              "UI theme applies chosen surface block");
        check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 15000), "theme preview settles");
        win->grabWindow().save("test-output/theme-controls-0.13.0.png");
        check(QMetaObject::invokeMethod(themeDialog, "close"), "close theme editor");
        check(editor.save(QUrl::fromLocalFile(tmp.filePath("theme-ui.wbench"))), "save GUI theme");
        editor.undo();
        check(!editor.world().theme.enabled && editor.world().block(0, 24, 0) == wb::Grass,
              "theme is one undo");
        editor.redo();
        check(editor.world().theme.enabled && editor.world().block(0, 24, 0) == wb::Planks,
              "theme redo restores live result");
        check(editor.open(QUrl::fromLocalFile(tmp.filePath("theme-ui.wbench"))) &&
                  editor.world().theme.enabled,
              "GUI theme project reopens");
        check(QTest::qWaitFor([&] { return !editor.assetBusy() && !editor.meshBusy(); }, 15000),
              "theme reopen settles");
        check(QMetaObject::invokeMethod(themeDialog, "open"), "reopen theme for noise regression");
        QTest::qWait(80);
        auto *boundaryInput = visualItem(win->contentItem(), "themeHeight1");
        check(boundaryInput && boundaryInput->isEnabled(), "nondefault boundary remains editable");
        boundaryInput->setProperty("value", 24);
        check(QMetaObject::invokeMethod(boundaryInput, "valueModified"), "edit actual height boundary");
        check(QMetaObject::invokeMethod(themeDialog, "apply"), "apply boundary without noise");
        check(editor.world().block(0, 24, 0) == wb::Stone, "zero noise gives high band at threshold");
        noiseInput->setProperty("value", 8);
        check(QMetaObject::invokeMethod(themeDialog, "apply"), "apply noise through theme UI");
        int noisyPlanks = 0, noisyStone = 0;
        for (int z = -64; z < 64; ++z)
            for (int x = -64; x < 64; ++x) {
                noisyPlanks += editor.world().block(x, 24, z) == wb::Planks;
                noisyStone += editor.world().block(x, 24, z) == wb::Stone;
            }
        check(noisyPlanks > 100 && noisyStone > 100 && editor.world().height(0, 0) == 24,
              "UI noise visibly changes material distribution without changing geometry");
        check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 15000), "noise preview settles");
        win->grabWindow().save("test-output/theme-noise-0.13.0.png");
        check(QMetaObject::invokeMethod(themeDialog, "close"), "close noise regression dialog");
        QTest::qWait(100);
        win->grabWindow().save("test-output/theme-noise-surface-0.13.0.png");
        editor.createWorld(128, 42, 24, 0, -60, true);
        if (app.arguments().size() > 1) {
            check(editor.open(QUrl::fromLocalFile(app.arguments()[1])), "open real resource preview fixture");
            check(QTest::qWaitFor([&] { return !editor.assetBusy() && !editor.meshBusy(); }, 120000),
                  "real resource preview finishes");
            check(editor.world().assets && editor.world().assets->skippedEntries == 25,
                  "real pack import diagnostics reach editor");
            check(!editor.blockCatalog("铁砧").isEmpty(), "real JAR Chinese search reaches UI catalog");
            const auto gold = editor.resolveThemeMaterial("minecraft:gold_block");
            check(gold >= wb::BlockCount, "theme picker resolves real resource material");
            auto theme = editor.surfaceTheme();
            auto bands = theme["bands"].toList();
            auto band = bands.front().toMap();
            band["surface"] = gold;
            bands[0] = band;
            theme["bands"] = bands;
            theme["enabled"] = true;
            theme["beaches"] = false;
            check(editor.applySurfaceTheme(theme), "real resource theme applies");
            check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 15000) &&
                      editor.world().block(0, editor.world().height(0, 0), 0) == wb::Block(gold),
                  "real theme material appears on generated surface");
            editor.undo();
        }
        QMetaObject::invokeMethod(win->findChild<QObject *>("editorSettingsDialog"), "close");
        editor.setTool(4);
        v->resetCamera();
        check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 15000), "final layout mesh settles");
        QTest::qWait(120);
        QDir().mkpath("test-output");
        check(win->grabWindow().save("test-output/ui-0.13.0.png"), "capture brush and scene layout");
        auto *settings = win->findChild<QObject *>("editorSettingsDialog");
        auto *settingsContent = win->findChild<QObject *>("settingsContent");
        check(settings && settingsContent, "settings pages loaded outside scene outliner");
        settingsContent->setProperty("page", "resources");
        check(QMetaObject::invokeMethod(settings, "open"), "resource settings opens");
        QTest::qWait(80);
        check(win->grabWindow().save("test-output/resources-0.13.0.png"), "capture resource management");
        QMetaObject::invokeMethod(settings, "close");
        auto *fileMenu = win->findChild<QObject *>("fileMenu");
        check(fileMenu && QMetaObject::invokeMethod(fileMenu, "open"), "custom file menu opens");
        fileMenu->setProperty("currentIndex", 1);
        QTest::qWait(100);
        check(win->grabWindow().save("test-output/menu-hover-0.13.0.png"), "capture menu highlight contrast");
        QMetaObject::invokeMethod(fileMenu, "close");
        auto *newWorldDialog = win->findChild<QObject *>("newWorldDialog");
        check(newWorldDialog && QMetaObject::invokeMethod(newWorldDialog, "open"), "creation dialog opens");
        QTest::qWait(100);
        auto *terrainMode=win->findChild<QObject *>("newTerrainType");
        auto *thickness=win->findChild<QObject *>("crustThickness");
        check(!terrainMode && thickness &&
              thickness->property("value")==88,"flat project starts with surface Y 24");
        auto *widthControl = win->findChild<QObject *>("newMapWidth");
        auto *mapLength = win->findChild<QObject *>("newMapDepth");
        auto *partitionColumns = win->findChild<QObject *>("partitionColumns");
        auto *partitionRows = win->findChild<QObject *>("partitionRows");
        auto *partitionSizeLock = win->findChild<QQuickItem *>("partitionSizeLock");
        auto *partitionCountLock = win->findChild<QQuickItem *>("partitionCountLock");
        check(widthControl && mapLength && partitionColumns && partitionRows && partitionSizeLock && partitionCountLock,
              "partition input pairs and independent ratio locks");
        partitionColumns->setProperty("value", 1);
        QMetaObject::invokeMethod(partitionColumns, "valueModified");
        widthControl->setProperty("value", 16384);
        auto *numberInput =
            qobject_cast<QQuickItem *>(widthControl->property("contentItem").value<QObject *>());
        check(numberInput && numberInput->property("text").toString() == "16384",
              "numeric editor omits grouping separators");
        const auto numericPoint =
            numberInput->mapToScene({numberInput->width() / 2, numberInput->height() / 2}).toPoint();
        auto *numberWindow = numberInput->window();
        check(numberWindow, "numeric field has a window");
        numberWindow->requestActivate();
        QTest::qWait(80);
        QTest::mouseClick(numberWindow, Qt::LeftButton, Qt::NoModifier, numericPoint);
        QTest::qWait(50);
        check(numberInput->property("selectedText").toString() == "16384",
              "numeric click selects the complete value");
        for (const auto key : {Qt::Key_4, Qt::Key_0, Qt::Key_9, Qt::Key_6})
            QTest::keyClick(numberWindow, key);
        QTest::keyClick(numberWindow, Qt::Key_Return);
        check(widthControl->property("value").toInt() == 4096,
              "selected number replaces and commits correctly");
        QTest::mouseClick(numberWindow, Qt::LeftButton, Qt::NoModifier, numericPoint);
        QTest::qWait(50);
        check(numberInput->property("selectedText").toString().isEmpty(),
              "subsequent single click places caret");
        QTest::mouseDClick(numberWindow, Qt::LeftButton, Qt::NoModifier, numericPoint);
        QTest::qWait(30);
        check(numberInput->property("selectedText").toString() == "4096",
              "double click selects entire numeric value");
        for (auto key : {Qt::Key_2, Qt::Key_5, Qt::Key_6, Qt::Key_Slash, Qt::Key_2})
            QTest::keyClick(numberWindow, key);
        QTest::keyClick(numberWindow, Qt::Key_Return);
        check(widthControl->property("value").toInt() == 128,
              "typed arithmetic expression calculates on commit");
        // Regression: the old implementation only allowed a 14px left grip
        // after text focus. Test the middle of the field, exactly after typing.
        QTest::mousePress(numberWindow, Qt::LeftButton, Qt::NoModifier, numericPoint);
        QTest::mouseMove(numberWindow, numericPoint + QPoint(30, 0), 40);
        QTest::mouseRelease(numberWindow, Qt::LeftButton, Qt::NoModifier, numericPoint + QPoint(30, 0));
        check(widthControl->property("value").toInt() == 288,
              "center drag after arithmetic moves in 16-block increments");
        QTest::mousePress(numberWindow, Qt::LeftButton, Qt::NoModifier, numericPoint);
        QTest::mouseMove(numberWindow, numericPoint - QPoint(15, 0), 40);
        check(widthControl->property("value").toInt() == 208, "repeat drag moves number left in whole chunks");
        QTest::keyClick(numberWindow, Qt::Key_Escape);
        QTest::mouseRelease(numberWindow, Qt::LeftButton, Qt::NoModifier, numericPoint - QPoint(15, 0));
        check(widthControl->property("value").toInt() == 288, "Escape cancels focused center drag");
        QTest::mouseClick(numberWindow, Qt::LeftButton, Qt::NoModifier, numericPoint);
        QTest::keyClick(numberWindow, Qt::Key_A, Qt::ControlModifier);
        for (auto key : {Qt::Key_1, Qt::Key_2, Qt::Key_8})
            QTest::keyClick(numberWindow, key);
        QTest::keyClick(numberWindow, Qt::Key_Return);
        QTest::keyClick(numberWindow, Qt::Key_A, Qt::ControlModifier);
        for (auto key : {Qt::Key_2, Qt::Key_Slash, Qt::Key_0})
            QTest::keyClick(numberWindow, key);
        QTest::keyClick(numberWindow, Qt::Key_Return);
        check(widthControl->property("value").toInt() == 128, "division by zero leaves value unchanged");
        auto scrubStart = numberInput->mapToScene({7, numberInput->height() / 2}).toPoint();
        QTest::mousePress(numberWindow, Qt::LeftButton, Qt::NoModifier, scrubStart);
        QTest::mouseMove(numberWindow, scrubStart + QPoint(60, 0), 40);
        QTest::mouseRelease(numberWindow, Qt::LeftButton, Qt::NoModifier, scrubStart + QPoint(60, 0));
        check(widthControl->property("value").toInt() == 448,
              "focused numeric scrub stays on the 16-block grid");
        auto enterPartitionValue = [&](QObject *control, QString digits) {
            auto *input = qobject_cast<QQuickItem *>(control->property("contentItem").value<QObject *>());
            const auto point = input->mapToScene({input->width()/2, input->height()/2}).toPoint();
            QTest::mouseClick(numberWindow, Qt::LeftButton, Qt::NoModifier, point);
            QTest::qWait(40);
            QTest::keyClick(numberWindow, Qt::Key_A, Qt::ControlModifier);
            for (auto digit:digits) QTest::keyClick(numberWindow, Qt::Key(Qt::Key_0+digit.digitValue()));
            QTest::keyClick(numberWindow, Qt::Key_Return);
        };
        auto clickPartitionLock = [&](QQuickItem *item) {
            QTest::mouseClick(numberWindow, Qt::LeftButton, Qt::NoModifier,
                              item->mapToScene({item->width()/2,item->height()/2}).toPoint());
        };
        enterPartitionValue(widthControl,"1023");
        check(widthControl->property("value").toInt()==1024, "typed width snaps to nearest 16");
        clickPartitionLock(partitionSizeLock);
        enterPartitionValue(mapLength,"640");
        check(widthControl->property("value").toInt()==1280 && mapLength->property("value").toInt()==640,
              "changing length preserves a locked 2:1 partition aspect");
        enterPartitionValue(widthControl,"1056");
        check(mapLength->property("value").toInt()==528, "changing width preserves 2:1 in reverse");
        clickPartitionLock(partitionCountLock);
        enterPartitionValue(partitionColumns,"4");
        check(partitionRows->property("value").toInt()==8, "locked 1:2 counts are independent from dimensions");
        enterPartitionValue(partitionRows,"128");
        check(partitionColumns->property("value").toInt()==15 && partitionRows->property("value").toInt()==30 &&
              newWorldDialog->property("valid").toBool(), "linked counts respect both world span limits");
        clickPartitionLock(partitionCountLock);
        clickPartitionLock(partitionSizeLock);
        enterPartitionValue(partitionColumns,"2");
        enterPartitionValue(partitionRows,"2");
        enterPartitionValue(widthControl,"512");
        enterPartitionValue(mapLength,"512");
        check(win->grabWindow().save("test-output/new-world-0.13.0.png"), "capture creation settings");
        QMetaObject::invokeMethod(newWorldDialog, "close");
        editor.setTool(1);
        editor.setBrushOption("fillHoles", true);
        editor.setBrushOption("filterEnabled", true);
        QTest::qWait(120);
        auto *raiseOnly=visualItem(win->contentItem(),"brush_flattenMode_1");
        check(raiseOnly && raiseOnly->isVisible(),"flatten direction icons visible");
        QTest::mouseClick(win,Qt::LeftButton,Qt::NoModifier,raiseOnly->mapToScene({12,12}).toPoint());
        check(editor.brushOptions()["flattenMode"].toInt()==1,"raise-only icon applies flatten direction");
        editor.setBrushOption("flattenMode",0);
        check(win->grabWindow().save("test-output/flatten-controls.png"), "capture flatten controls");
        checkSceneOutliner(editor, win, visualItem);
        std::cout << "PASS " << checks << " UI integration checks; mesh settle " << elapsed.elapsed()
                  << " ms\n";
        win->hide();
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "FAIL UI after " << checks << " checks: " << e.what() << "\n";
        return 1;
    }
}
