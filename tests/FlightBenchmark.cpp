#include "Editor.h"
#include "Viewport.h"
#include <QEventLoop>
#include <QFile>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <atomic>
#include <iostream>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#endif
#include <kddockwidgets/Config.h>
#include <kddockwidgets/qtquick/Platform.h>

namespace {
int countOption(const QStringList &args, const QString &key, int fallback, int maximum) {
    const int pos = args.indexOf(key);
    if (pos < 0) return fallback;
    const int count = args.value(pos + 1).toInt();
    return count > 0 && count <= maximum ? count : 0;
}

QJsonObject distribution(std::vector<double> values) {
    if (values.empty()) return {};
    std::sort(values.begin(), values.end());
    // Keep the same percentile convention as the original overview runs.
    const auto n = values.size();
    return {{"p50",values[n / 2]}, {"p95",values[n * 95 / 100]},
            {"p99",values[n * 99 / 100]}, {"max",values.back()}};
}

// The 2048-square intersection fixture has its fifth handle in view from this
// camera. Gesture timings exclude screenshots and the final undo/redo check.
int benchmarkPolygon(Editor &editor, QQuickWindow *window, Viewport *view, const QStringList &args) {
    const int count = countOption(args, "--drag-count", 20, 1000);
    const int steps = countOption(args, "--drag-steps", 1, 6);
    const auto id = args.value(args.indexOf("--polygon-drag") + 1);
    auto volume = [&] {
        for (const auto &item : editor.world().creation.volumes)
            if (item.id == id) return item;
        return wb::PcgVolume{};
    };
    if (!count || !steps || id.isEmpty() || volume().id != id) return 30;
    editor.setTool(-1);
    view->setRawInput(false);
    view->setGizmoMode(0);
    editor.selectSceneNode(id, false);
    view->applyCamera({{"position",QJsonArray{0,525,174}}, {"yaw",0}, {"pitch",-52}});
    view->forceActiveFocus();
    struct Display {
        std::atomic_uint64_t mesh{0},source{0};
        std::atomic_int swaps{0};
    };
    auto shown = std::make_shared<Display>();
    const auto metrics = view->renderMetrics();
    QObject connections;
    QObject::connect(window, &QQuickWindow::frameSwapped, &connections, [shown,metrics] {
        shown->mesh = metrics->renderedMeshRevision.load();
        shown->source = metrics->renderedSourceRevision.load();
        ++shown->swaps;
    }, Qt::DirectConnection);
    auto settle = [&](QElapsedTimer *timer = nullptr, double *cpu = nullptr) {
        const int start = shown->swaps;
        view->update();
        return QTest::qWaitFor([&] {
            if (editor.commandBusy() || editor.assetBusy() || editor.meshBusy() || !editor.scene() ||
                editor.scene()->provisional) return false;
            if (cpu && *cpu < 0) *cpu = timer->nsecsElapsed() / 1e6;
            view->update();
            return shown->swaps > start && shown->mesh == editor.scene()->revision &&
                   shown->source == editor.scene()->sourceRevision &&
                   !metrics->uploadPending && !metrics->uploadFailed;
        }, 30000);
    };
    if (!settle()) return 31;
    QTest::qWait(300);
    QJsonArray edits;
    std::vector<double> first, commits, meshes, cpuReady;
    wb::PcgVolume previous;
    for (int k = 0; k < count; ++k) {
        QPoint at;
        const auto handles = view->volumePolygonOverlay().value("handles").toList();
        for (const auto &entry : handles) {
            const auto handle = entry.toMap();
            if (handle["index"].toInt() == 4)
                at = view->mapToScene({handle["x"].toDouble(),handle["y"].toDouble()}).toPoint();
        }
        if (at.isNull()) return 32;
        previous = volume();
        const auto revision = editor.revision();
        const auto scene = editor.scene()->revision;
        QTest::mouseMove(window, at);
        QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, at);
        // Ignore queued swaps from before the first move. Read the timestamp
        // on the render thread so the GUI polling interval is not included.
        struct Preview {
            QElapsedTimer clock;
            std::atomic_int phase{0};
            std::atomic<qint64> nanos{0};
        };
        auto preview = std::make_shared<Preview>();
        QObject receiver;
        QObject::connect(window, &QQuickWindow::beforeSynchronizing, &receiver, [preview] {
            if (preview->phase == 1) preview->phase = 2;
        }, Qt::DirectConnection);
        QObject::connect(window, &QQuickWindow::frameSwapped, &receiver, [preview] {
            if (preview->phase == 2) {
                preview->nanos = preview->clock.nsecsElapsed();
                preview->phase = 3;
            }
        }, Qt::DirectConnection);
        QPoint to;
        preview->clock.start();
        for (int step = 1; step <= steps; ++step) {
            to = at + QPoint((k % 2 ? -12 : 12) * step / steps, 0);
            QTest::mouseMove(window, to, 0);
            if (step == 1) {
                if (view->volumeForDisplay(previous) == previous) return 33;
                preview->phase = 1;
                view->update();
            }
            if (step < steps) QTest::qWait(16);
        }
        if (!QTest::qWaitFor([&]{ return preview->phase == 3; }, 5000)) return 34;
        first.push_back(preview->nanos / 1e6);
        const auto moveMs = preview->clock.nsecsElapsed() / 1e6;
        if (editor.revision() != revision || volume() != previous) return 35;
        QElapsedTimer release;
        release.start();
        QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, to);
        const double dispatch = release.nsecsElapsed() / 1e6;
        if (!QTest::qWaitFor([&]{ return editor.revision() == revision + 1 && !editor.commandBusy(); }, 30000))
            return 36;
        commits.push_back(release.nsecsElapsed() / 1e6);
        double cpu = -1;
        if (!settle(&release, &cpu) || editor.scene()->revision == scene ||
            shown->source != editor.revision() || volume() == previous) return 37;
        cpuReady.push_back(cpu);
        meshes.push_back(release.nsecsElapsed() / 1e6);
        const auto generated = editor.world().generated;
        if (!generated) return 38;
        QJsonObject edit{{"first_swap_ms",first.back()}, {"move_wait_ms",moveMs},
                         {"release_dispatch_ms",dispatch}, {"commit_ms",commits.back()}, {"mesh_ms",meshes.back()},
                         {"revision",double(editor.revision())}, {"scene_revision",double(editor.scene()->revision)},
                         {"cpu_ready_ms",cpu},{"build_ms",double(editor.scene()->buildMilliseconds)},
                         {"generation_ms",editor.lastPlacementGenerationMs()},
                         {"present_ms",meshes.back()}, {"swapped_mesh",double(shown->mesh.load())},
                         {"swapped_source",double(shown->source.load())},
                         {"evaluated_columns",double(generated->evaluatedSurfaceColumns)},
                         {"reused_layers",double(generated->reusedSurfaceLayers)},
                         {"prefix_bytes",double(generated->paintPrefix ? generated->paintPrefix->bytes : 0)},
                         {"scatter_samples",double(generated->sampledScatterColumns)},
                         {"reused_objects",double(generated->reusedScatterObjects)},
                         {"scatter",int(generated->scatterPoints.size())}};
        edit["contour_before"]=previous.toJson();
        edit["contour_after"]=volume().toJson();
        edit["local_usage_mib"]=metrics->localUsageBytes.load()/1048576.;
        edit["upload_peak_kib"]=metrics->uploadPeakBytes.load()/1024.;
#ifdef _WIN32
        PROCESS_MEMORY_COUNTERS_EX mem{};
        if(GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem),sizeof(mem)))
            edit["private_mib"]=mem.PrivateUsage/1048576.;
#endif
        edits.append(edit);
        std::cout << QJsonDocument(edit).toJson(QJsonDocument::Compact).constData() << std::endl;
    }
    const auto last = volume();
    editor.undo();
    if (!settle() || volume() != previous) return 39;
    editor.redo();
    if (!settle() || volume() != last) return 40;
    QJsonObject report{{"volume",id}, {"width",editor.world().width}, {"depth",editor.world().depth},
                       {"steps",steps}, {"undo_redo",true}, {"first_swap_ms",distribution(first)},
                       {"commit_ms",distribution(commits)}, {"cpu_ready_ms",distribution(cpuReady)},
                       {"mesh_ms",distribution(meshes)}, {"present_ms",distribution(meshes)}, {"edits",edits}};
    QFile out(args[2]);
    const auto bytes = QJsonDocument(report).toJson();
    return out.open(QIODevice::WriteOnly) && out.write(bytes) == bytes.size() ? 0 : 41;
}
}

// Reproducible navigation workload; reports frame intervals, GUI stalls and
// exact-area catch-up separately. Run before/after with the same project copy.
int main(int argc, char **argv) {
    QGuiApplication app(argc, argv);
    app.setApplicationName("Worldbench flight benchmark");
    QTemporaryDir settings;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    QQuickStyle::setStyle("Basic");
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
    KDDockWidgets::initFrontend(KDDockWidgets::FrontendType::QtQuick);
    qmlRegisterType<Viewport>("Worldbench", 1, 0, "VoxelViewport");
    qmlRegisterUncreatableType<Editor>("Worldbench", 1, 0, "WorldEditor", "Application instance only");
    if (argc < 3)
        return 2;
    Editor editor;
    editor.setTool(-1);
    QQmlApplicationEngine engine;
    KDDockWidgets::QtQuick::Platform::instance()->setQmlEngine(&engine);
    engine.rootContext()->setContextProperty("editor", &editor);
    engine.load(QUrl("qrc:/main.qml"));
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
    if (!window || !QTest::qWaitForWindowExposed(window))
        return 3;
    if (app.arguments().contains("--maximized"))
        window->showMaximized();
    else
        window->resize(1440, 900);
    auto *v = window->findChild<Viewport *>("voxelViewport");
    if (app.arguments().contains("--scale75"))
        v->setRenderScale(75);
    auto settle = [&] {
        return QTest::qWaitFor([&] { return !editor.meshBusy() && !editor.assetBusy(); }, 180000);
    };
    if (!settle() || !editor.open(QUrl::fromLocalFile(app.arguments()[1])) || !settle())
        return 4;
    if(app.arguments().contains("--no-icons"))v->setShowInstanceIcons(false);
    v->setNavigationScale(!app.arguments().contains("--native"));
    v->setMotionBlur(app.arguments().contains("--blur"));
    int minPixels=std::numeric_limits<int>::max();
    v->setScreenGI(!app.arguments().contains("--no-gi"));
    const int beforeBlur=v->renderMetrics()->blurFrames.load();
    const int beforeGI=v->renderMetrics()->giFrames.load();
    QJsonArray shutterFraction;
    const auto &w = editor.world();
    if (app.arguments().contains("--polygon-drag"))
        return benchmarkPolygon(editor, window, v, app.arguments());
    if (app.arguments().contains("--overview")) {
        editor.setTool(-1);
        int motion=-1;
        auto overview=[&](int i){
            if(motion>=0) {
                const double phase=std::sin(i*.057);
                const double dist=motion==2?1.+.135*phase:1.;
                v->applyCamera({{"position",QJsonArray{motion==0?220*phase:0.,2560*dist,3410*dist}},
                                {"yaw",motion==1?phase*4:0.},{"pitch",-42}});
                return;
            }
            v->applyCamera({{"position",QJsonArray{int(220*std::sin(i*.035)),2560,3410}},
                           {"yaw",2*std::sin(i*.035)},{"pitch",-42}});
        };
        if (app.arguments().contains("--no-bounds")) v->setShowInstanceBounds(false);
        overview(0);
        if(!settle())return 12;
        QTest::qWait(1200);
        const QString prefix=app.arguments()[2];
        // Exercise the dense drawing path with an actual click, even when
        // most of the markers around it overlap in the overview.
        if (app.arguments().contains("--verify-badges")) {
            v->setShowInstanceIcons(true);
            // Keep actual pointer results identical to a full column raycast,
            // including the final edge columns excluded by far tile bounds.
            const auto &world=editor.world();
            int hitCount=0;
            for (int i=0;i<48;++i) {
                const float x=world.originX+.5f+(i%7 ? (i*367)%world.width : world.width-1);
                const float z=world.originZ+.5f+(i%5 ? (i*509)%world.depth : world.depth-1);
                const QVector3D origin{x+float(i%5-2)*22,460.f,z+float(i%3-1)*63};
                const QVector3D direction=QVector3D(x,0,z)-origin;
                const float pitch=qRadiansToDegrees(std::asin(direction.normalized().y()));
                if (pitch < -89)continue;
                v->applyCamera({{"position",QJsonArray{origin.x(),origin.y(),origin.z()}},
                                {"yaw",qRadiansToDegrees(std::atan2(direction.x(),-direction.z()))},
                                {"pitch",pitch}});
                const QPoint center=v->mapToScene(v->boundingRect().center()).toPoint();
                QTest::mouseMove(window, center+QPoint(1,0));
                QTest::mouseMove(window, center);
                const auto pos=v->mapFromScene(center);
                const auto farPoint=v->viewProjection().inverted()*QVector4D(float(pos.x()/v->width()*2-1),
                                                 float(1-pos.y()/v->height()*2),1,1);
                const QVector3D mid(world.originX+world.width/2,128,world.originZ+world.depth/2);
                const auto limit=(origin-mid).length()+std::hypot(float(world.width),float(world.depth))+1024.f;
                const auto exact=world.raycast(origin,farPoint.toVector3DAffine()-origin,limit);
                const auto shown=v->hit();
                if (shown.valid!=exact.valid || (exact.valid && (shown.x!=exact.x || shown.y!=exact.y ||
                    shown.z!=exact.z || shown.block!=exact.block || shown.normal!=exact.normal ||
                    shown.position!=exact.position))) return 42;
                hitCount+=exact.valid;
            }
            if (!hitCount) return 43;
            std::cout<<"Exact dense picking hits: "<<hitCount<<std::endl;
            overview(0);
            QTest::qWait(150);
            const auto initialOptions=v->instanceIconOptions();
            const auto initialSelection=editor.selectedNode();
            const auto initialBounds=v->showInstanceBounds();
            v->setShowInstanceBounds(false);
            {
                Viewport reopened;
                if (reopened.showInstanceBounds()) return 17;
            }
            v->setInstanceIconOptions(Viewport::TerrainIcons);
            QTest::qWait(200);
            const bool hadSkips=v->renderMetrics()->iconTerrainSkips.load()>0;
            const auto markers=v->markerSnapshot();
            if (markers.size()<50 || v->markerDelegates().size()>=markers.size()) return 18;
            const auto target=markers.at(markers.size()/2).toMap();
            const QPointF point(target.value("x").toDouble(),target.value("y").toDouble());
            QTest::mouseMove(window,v->mapToScene(point).toPoint());
            if (!QTest::qWaitFor([&]{return v->cursor().shape()==Qt::PointingHandCursor;},2000))
                return 23;
            QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,v->mapToScene(point).toPoint());
            if (!QTest::qWaitFor([&]{return editor.selectedNode()==target.value("id").toString();},2000))
                return 19;
            auto delegates=v->markerDelegates();
            if (std::none_of(delegates.cbegin(),delegates.cend(),[&](const QVariant &row){
                const auto m=row.toMap();
                return m.value("id")==target.value("id") && m.value("selected").toBool();
            })) return 20;
            v->setShowInstanceIcons(false);
            if (!v->markerSnapshot().isEmpty() || !v->markerDelegates().isEmpty() ||
                v->cursor().shape() == Qt::PointingHandCursor) return 21;
            v->setShowInstanceBounds(true);
            {
                Viewport reopened;
                if (!reopened.showInstanceBounds()) return 24;
            }
            editor.setSelectedNode(initialSelection);
            v->setInstanceIconOptions(initialOptions);
            v->setShowInstanceBounds(initialBounds);
            v->setShowInstanceIcons(true);
            overview(0);
            QTest::qWait(300);
            if (hadSkips && v->renderMetrics()->iconTerrainSkips.load()==0) return 22;
            std::cout<<"Dense terrain hover, click, selection label, hidden state and persisted bounds passed"<<std::endl;
        }
        const bool sweep=app.arguments().contains("--icon-sweep");
        const bool compareBounds=app.arguments().contains("--bounds-sweep");
        const int rounds=countOption(app.arguments(),"--icon-rounds",1,100);
        const int samples=countOption(app.arguments(),"--icon-frames",96,4096);
        if (!rounds || !samples) return 25;
        const auto options=v->instanceIconOptions();
        const int levels[]={Viewport::TerrainIcons,Viewport::VolumeIcons,options};
        const QStringList moves{"pan","turn","zoom"};
        // Reverse the pair order on alternate laps to balance warm-up effects.
        for(int round=0;round<rounds;++round)
        for(int run=0;run<(sweep?9:1);++run) {
        if(sweep) {
            motion=run%3;
            v->setInstanceIconOptions(levels[run/3]);
        }
        for (int pair=0;pair<(compareBounds?4:2);++pair) {
            const bool enabled=(pair+round)%2==0;
            if (compareBounds) v->setShowInstanceBounds((pair/2+round)%2==1);
            v->setShowInstanceIcons(enabled);
            overview(0);
            QTest::qWait(700);
            auto visible=v->markerSnapshot().size();
            if (!enabled && visible) return 26;
            QString path=prefix+(sweep?"-"+QString::number(run/3)+"-"+moves[motion]:QString{});
            if (compareBounds) path += v->showInstanceBounds() ? "-bounds" : "-plain";
            path += enabled ? "-on" : "-off";
            if (rounds>1) path += "-r"+QString::number(round+1);
            if (!round && !window->grabWindow().save(path+".png")) return 13;
            std::vector<double> frames,icons,calls;
            QEventLoop loop;
            QElapsedTimer elapsed;
            int n=0;
            constexpr int warm=12;
            const int total=warm+samples;
            qint64 last=0;
            // The original metric uses the GUI event loop. Also record swap
            // times directly to expose dispatch stalls and coalesced updates.
            struct RenderStats {
                qint64 sync = 0, render = 0, post = 0;
                int submit = 0, upload = 0, draws = 0, graphics = 0;
                uint64_t mesh = 0;
            };
            struct SwapTimes {
                std::vector<RenderStats> stats;
                RenderStats active;
                std::vector<std::pair<int,int>> work;
                QElapsedTimer timer;
                std::vector<qint64> ticks;
                std::atomic_int written{0};
            };
            auto swaps=std::make_shared<SwapTimes>();
            swaps->ticks.resize(total);
            swaps->stats.resize(total);
            swaps->work.reserve(samples);
            swaps->timer.start();
            QObject::connect(window,&QQuickWindow::beforeSynchronizing,&loop,[swaps] {
                swaps->active.sync=swaps->timer.nsecsElapsed();
            },Qt::DirectConnection);
            QObject::connect(window,&QQuickWindow::beforeRendering,&loop,[swaps] {
                swaps->active.render=swaps->timer.nsecsElapsed();
            },Qt::DirectConnection);
            QObject::connect(window,&QQuickWindow::afterRendering,&loop,[swaps,metrics=v->renderMetrics()] {
                auto &active=swaps->active;
                active.post=swaps->timer.nsecsElapsed();
                active.submit=metrics->submitMicros;
                active.upload=metrics->uploadKiB;
                active.draws=metrics->draws;
                active.graphics=metrics->gpuMicros;
                active.mesh=metrics->renderedMeshRevision;
            },Qt::DirectConnection);
            QObject::connect(window,&QQuickWindow::frameSwapped,&loop,[swaps] {
                const auto index=swaps->written.load();
                if (index<int(swaps->ticks.size())) {
                    swaps->ticks[index]=swaps->timer.nsecsElapsed();
                    swaps->stats[index]=swaps->active;
                    swaps->written=index+1;
                }
            },Qt::DirectConnection);
            QObject::connect(window,&QQuickWindow::frameSwapped,&loop,[&] {
                if (n>=total) return;
                auto now=elapsed.nsecsElapsed();
                if(n>=warm)frames.push_back((now-last)/1e6);
                last=now;
                auto start=elapsed.nsecsElapsed();
                overview(++n);
                if (n>warm) {
                    calls.push_back((elapsed.nsecsElapsed()-start)/1e6);
                    const auto metrics=v->renderMetrics();
                    icons.push_back(metrics->iconMicros.load()/1e3);
                    swaps->work.emplace_back(metrics->detailMicros.load(),metrics->pickMicros.load());
                }
                if(n>=total)loop.quit();
            },Qt::QueuedConnection);
            QTimer::singleShot(90000,&loop,&QEventLoop::quit);
            elapsed.start();
            overview(-1);
            loop.exec();
            if(int(frames.size())!=samples || swaps->written!=total)return 14;
            std::vector<double> intervals;
            QJsonArray raw;
            double duration=0;
            for (int i=0;i<samples;++i) {
                const auto delta=swaps->ticks[warm+i]-swaps->ticks[warm+i-1];
                intervals.push_back(delta/1e6);
                duration+=frames[i];
                const auto &stage=swaps->stats[warm+i];
                const auto &work=swaps->work[i];
                raw.append(QJsonArray{frames[i],intervals.back(),icons[i],calls[i],work.first/1e3,work.second/1e3,
                                      (stage.sync-swaps->ticks[warm+i-1])/1e6,(stage.render-stage.sync)/1e6,
                                      (stage.post-stage.render)/1e6,(swaps->ticks[warm+i]-stage.post)/1e6,
                                      stage.submit/1e3,stage.upload,stage.draws,stage.graphics/1e3,double(stage.mesh)});
            }
            QJsonObject report{{"fps",1000*frames.size()/duration},{"frames",distribution(frames)},
                {"swap",distribution(intervals)},{"projection",distribution(icons)},{"camera",distribution(calls)},
                {"motion",sweep?moves[motion]:"overview"},{"round",round+1},{"order",pair},
                {"skips",v->renderMetrics()->iconTerrainSkips.load()},{"visible",int(visible)},{"width",v->width()},{"height",v->height()},{"icons",enabled},
                {"bounds",v->showInstanceBounds()},{"samples",int(frames.size())}};
            QFile output(path+".json");
            if(!output.open(QIODevice::WriteOnly))return 15;
            std::cout<<QJsonDocument(report).toJson(QJsonDocument::Compact).constData()<<std::endl;
            report["columns"]=QJsonArray{"gui_ms","swap_ms","projection_ms","camera_ms",
                                       "detail_ms","pick_ms","swap_to_sync_ms","sync_to_render_ms",
                                       "render_ms","render_to_swap_ms","submit_ms","upload_kib",
                                       "draws","gpu_ms","mesh_revision"};
            report["raw"]=raw;
            auto data=QJsonDocument(report).toJson(QJsonDocument::Compact);
            if (output.write(data)!=data.size()) return 15;
        }
        }
        return 0;
    }
    const auto quadrant = app.arguments().indexOf("--quadrant");
    bool valid=false;
    const int tile = quadrant<0 ? -1 : app.arguments().value(quadrant+1).toInt(&valid);
    if(quadrant>=0 && (!valid || tile<0 || tile>3 || w.width<2048 || w.depth<2048))return 10;
    const int x0 = w.originX + (tile<0?w.width/2:w.width*(1+2*(tile%2))/4) - 400;
    const int z0 = w.originZ + (tile<0?w.depth/2:w.depth*(1+2*(tile/2))/4);
    const bool turn = app.arguments().contains("--turn");
    auto camera = [&](int x, int yaw = 90) {
        v->applyCamera({{"position", QJsonArray{x, w.height(x, z0) + 35, z0}}, {"yaw", yaw}, {"pitch", -20}});
    };
    camera(x0);
    if (!settle())
        return 5;
    const bool interopPreview = qEnvironmentVariableIntValue("WB_DX12_INTEROP") > 0 &&
                                qEnvironmentVariableIntValue("WB_DX12_PRESENT") == 1;
    if (interopPreview) {
        QElapsedTimer warmup;
        warmup.start();
        const auto metrics = v->renderMetrics();
        while ((!metrics->sharedActive.load() || metrics->sharedOutputToken.load() != metrics->sharedToken.load()) &&
               warmup.elapsed() < 45000) {
            v->update();
            QTest::qWait(16);
        }
        if (!metrics->sharedActive.load()) return 16;
    }
    const auto initialCopies = v->renderMetrics()->sharedCopies.load();
    const auto initialPresented = v->renderMetrics()->sharedPresented.load();
    const auto initialRays = v->renderMetrics()->rayFrames.load();
    const auto initialRendered = v->frameCounter()->load();
    QJsonArray frames, calls, builds, arrivals, gpu, submit;
    QElapsedTimer clock;
    clock.start();
    qint64 lastFrame = 0;
    bool measure = true;
    int step=0;
    QJsonArray slowFrames;
    QObject::connect(window, &QQuickWindow::frameSwapped, &app, [&] {
        const auto now = clock.nsecsElapsed();
        if (measure && lastFrame) {
            const double ms = double(now-lastFrame)/1e6;
            frames.append(ms);
            if(ms>25)slowFrames.append(QJsonObject{{"ms",ms},{"at_ms",double(now)/1e6},{"step",step},
                {"gpu_ms",v->renderMetrics()->gpuMicros.load()/1000.},
                {"wait_ms",v->renderMetrics()->rayWaitMicros.load()/1000.},
                {"renderer",v->renderMetrics()->rendererStatus.load()},
                {"upload_kib",double(v->renderMetrics()->sharedUploadBytes.load())/1024.},
                {"submit_ms",v->renderMetrics()->submitMicros.load()/1000.}});
        }
        lastFrame = now;
    });
    QObject::connect(&editor, &Editor::sceneChanged, &app, [&] {
        if (measure)
            builds.append(QJsonObject{{"at_ms",clock.elapsed()},{"step",step},{"ms", double(editor.scene()->buildMilliseconds)},
                                      {"far_ms", double(editor.scene()->farMilliseconds)},
                                      {"chunks", editor.scene()->updatedChunks},
                                      {"tiles", editor.scene()->updatedFarTiles}});
    });
    // Fixed path and update cadence, independent of machine navigation speed.
    QEventLoop navigation;
    QTimer cameraTimer;
    cameraTimer.setTimerType(Qt::PreciseTimer);
    QObject::connect(&cameraTimer, &QTimer::timeout, &navigation, [&] {
        QElapsedTimer call;
        call.start();
        if (turn) camera(x0,90+step*4);
        else camera(x0 + step * 2);
        shutterFraction.append(v->shutterFraction());
        minPixels=std::min(minPixels,v->renderMetrics()->pixelWidth.load());
        calls.append(double(call.nsecsElapsed()) / 1e6);
        gpu.append(v->renderMetrics()->gpuMicros.load() / 1000.);
        submit.append(v->renderMetrics()->submitMicros.load() / 1000.);
        if (++step == 240) {
            cameraTimer.stop();
            navigation.quit();
        }
    });
    cameraTimer.start(16);
    navigation.exec();
    const auto motionRendered = v->frameCounter()->load() - initialRendered;
    const auto motionCopies = v->renderMetrics()->sharedCopies.load() - initialCopies;
    const auto motionPresented = v->renderMetrics()->sharedPresented.load() - initialPresented;
    const auto motionRays = v->renderMetrics()->rayFrames.load() - initialRays;
    const int blurredFrames=v->renderMetrics()->blurFrames.load()-beforeBlur;
    const int giFrames=v->renderMetrics()->giFrames.load()-beforeGI;
    if(v->screenGI() && !giFrames)return 15;
    QElapsedTimer tail;
    tail.start();
    if (!settle())
        return 6;
    const auto catchup = tail.elapsed();
    measure = false;
    // Cold entry from high altitude at three distinct positions.
    for (int i = 0; i < 3; ++i) {
        int x = x0 + i * 160;
        v->applyCamera({{"position", QJsonArray{x, 800, z0}}, {"yaw", 90}, {"pitch", -30}});
        if (!settle())
            return 7;
        tail.restart();
        camera(x);
        if (!settle() || !editor.previewContains(x, z0))
            return 8;
        arrivals.append(double(tail.elapsed()));
    }
    QTest::qWait(500);
    if(v->shutterFraction()!=0)return 11;
    if(turn && v->motionBlur() && !blurredFrames)return 12;
    if (v->renderScale()==100 && v->fixedColorBufferWidth()!=0) {
        const auto sz=QSizeF(v->width(),v->height())*window->devicePixelRatio();
        if (!v->rendererMode() || (std::ceil(sz.width())<=4096 && std::ceil(sz.height())<=4096 &&
            std::ceil(sz.width())*std::ceil(sz.height())<=9*1024*1024)) return 13;
    }
    auto stats = [](const QJsonArray &array) {
        std::vector<double> values;
        for (auto a : array)
            values.push_back(a.toDouble());
        std::sort(values.begin(), values.end());
        if (values.empty())
            return QJsonObject{};
        return QJsonObject{{"count", int(values.size())},
                           {"p50", values[values.size() / 2]},
                           {"p95", values[size_t((values.size() - 1) * .95)]},
                           {"p99", values[size_t((values.size() - 1) * .99)]},
                           {"max", values.back()}};
    };
    if(v->motionBlur() && (!blurredFrames || stats(shutterFraction)["p95"].toDouble()<=0.)) return 14;
    QJsonObject report{
        {"shutter_fraction",stats(shutterFraction)},
        {"blurred_frames",blurredFrames}, {"gi_frames",giFrames}, {"navigation_min_width",minPixels},
        {"method", "240 camera updates at 16ms timer cadence; native event loop"},
        {"path", turn ? "turn 4 degrees/step" : "fly 2 blocks/step"},
        {"quadrant",tile},{"x0",x0},{"z0",z0},
        {"width", w.width},
        {"depth", w.depth},
        {"instances", int(w.heights.instances.size())},
        {"frame_ms", stats(frames)},
        {"camera_call_ms", stats(calls)},
        {"builds", builds},
        {"catchup_ms", double(catchup)},
        {"cold_near_ms", arrivals},
        {"frame_samples", frames},{"slow_frames",slowFrames},
        {"logical_window", QString::number(window->width()) + "x" + QString::number(window->height())},
        {"render_pixels", QString::number(v->renderMetrics()->pixelWidth.load()) + "x" +
                              QString::number(v->renderMetrics()->pixelHeight.load())},
        {"gpu_ms", stats(gpu)},
        {"cpu_submit_ms", stats(submit)},
        {"dpr", window->devicePixelRatio()},
        {"environment_enabled", w.environment.enabled},
        {"exact_radius", editor.exactRadiusChunks()}};
    if (qEnvironmentVariableIntValue("WB_DX12_INTEROP")>=1) {
        const auto stats=v->renderMetrics();
        QJsonObject bridge{{"copies",double(stats->sharedCopies.load())},
                           {"presented",double(stats->sharedPresented.load())},
                           {"navigation_rendered",motionRendered},
                           {"navigation_copies",double(motionCopies)},
                           {"navigation_presented",double(motionPresented)},
                           {"navigation_ray_frames",double(motionRays)},
                           {"ray_reuses",double(stats->rayReused.load())},
                           {"ray_builds",double(stats->rayBuilt.load())},
                           {"ray_mib",stats->rayBytes.load()/1048576.},
                           {"complete",double(stats->sharedComplete.load())},
                           {"wicked",stats->sharedWicked.load()},
                           {"geometry_mib",stats->sharedResidentBytes.load()/1048576.},
                           {"texture_mib",stats->sharedTextureBytes.load()/1048576.},
                           {"uploads",double(stats->sharedUploads.load())},
                           {"reuses",double(stats->sharedReuses.load())},
                           {"recycled",double(stats->sharedRecycled.load())},
                           {"spare_mib",stats->sharedSpareBytes.load()/1048576.},
                           {"busy",double(stats->sharedBusy.load())},
                           {"skipped",double(stats->sharedSkipped.load())}};
        report["interop"]=bridge;
        std::cout<<QJsonDocument(bridge).toJson().constData();
        if (!stats->sharedCopies.load() || !stats->sharedUploads.load() || !stats->sharedReuses.load())
            return 15;
    }
    QFile output(app.arguments()[2]);
    if (!output.open(QIODevice::WriteOnly))
        return 9;
    output.write(QJsonDocument(report).toJson());
    std::cout << QJsonDocument(QJsonObject{{"frame_ms", stats(frames)},
                                           {"camera_call_ms", stats(calls)},
                                           {"catchup_ms", double(catchup)},
                                           {"cold_near_ms", arrivals}})
                     .toJson()
                     .constData();
    return 0;
}
