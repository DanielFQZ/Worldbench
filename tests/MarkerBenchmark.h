#pragma once
#include "NavigationCheck.h"
#include <QEventLoop>
#include <QTimer>

// Use a copy of SeamAtlas. Don't save temporary markers to the project.
// Frame intervals include input dispatch, QML polish and presentation.
static void markerBenchmark(Editor &editor, QQuickWindow *win, const QString &file, const QString &out) {
    auto *view=win->findChild<Viewport *>("voxelViewport");
    check(view && !out.isEmpty() && QDir().mkpath(out), "benchmark viewport and evidence directory");
    auto ready=[&] {
        check(QTest::qWaitFor([&]{return !editor.commandBusy() && !editor.meshBusy() && !editor.assetBusy();},
                             240000),"benchmark scene settles");
        view->update();
        check(QTest::qWaitFor([&]{return view->renderMetrics()->renderedMeshRevision.load()==editor.scene()->revision &&
                                         view->frameCounter()->load()>1 && !view->uploadFailed();},60000),
              "benchmark GPU mesh ready");
    };
    ready();
    check(editor.open(QUrl::fromLocalFile(file)), "open benchmark project copy");
    ready();
    if (qEnvironmentVariableIsSet("WB_NAVIGATION_CHECK"))
        return navigationCheck(editor,win,out);
    auto layout=QJsonObject::fromVariantMap(editor.mapLayout());
    auto marks=layout["markers"].toArray();
    check(marks.size()==33 && editor.world().width==12288, "expected SeamAtlas fixture");
    editor.setTool(8);
    auto camera=[&](int i) {
        view->applyCamera({{"position",QJsonArray{-2048+int(550*std::sin(i*.028)),8700,5600}},
                           {"yaw",8*std::sin(i*.04)},{"pitch",-58}});
    };
    for(int count:{33,193}) {
        if(count>marks.size()) {
            for(int k=0;k<160;++k) {
                const int x=-7850+490*(k%16), z=-3740+773*(k/16);
                QJsonArray ring;
                for(int j=0;j<9;++j) {
                    const double t=j*6.283185307/9;
                    ring.append(QJsonArray{x+qRound(207*std::cos(t)),z+qRound(332*std::sin(t))});
                }
                const auto id=QString("bench_%1").arg(k);
                marks.append(QJsonObject{{"id",id},{"kind","region"},{"name",id},{"regionId",id},{"points",ring}});
            }
            layout["markers"]=marks;
            check(editor.updateMapLayout(layout.toVariantMap()),"insert stress regions");
            ready();
        }
        camera(0);
        QTest::qWait(800);
        auto *overlay=win->findChild<QQuickItem *>("mapMarkers");
        check(overlay && overlay->isVisible() && overlay->property("markers").toList().size()==count,
              "expected marker tool is displaying benchmark data");
        const QString base=out+"/markers-"+QString::number(count);
        check(win->grabWindow().save(base+".png"),"capture benchmark view");
        QEventLoop loop;
        QElapsedTimer clock;
        std::vector<double> times;
        int step=0;
        qint64 last=0;
        constexpr int warm=24, samples=144;
        QObject::connect(win,&QQuickWindow::frameSwapped,&loop,[&] {
            const qint64 now=clock.nsecsElapsed();
            if(step>=warm && step<warm+samples) times.push_back(double(now-last)*1e-6);
            last=now;
            if(++step>=warm+samples) { loop.quit();return; }
            camera(step);
        }, Qt::QueuedConnection);
        QTimer::singleShot(90000,&loop,&QEventLoop::quit);
        clock.start();
        camera(0);
        loop.exec();
        check(times.size()==samples,"marker flight sample count");
        QJsonArray raw;
        for(double t:times) raw.append(t);
        std::sort(times.begin(),times.end());
        auto quantile=[&](double p){return times[size_t(std::ceil(samples*p))-1];};
        const QJsonObject report{{"markers",count},{"width",view->width()},{"height",view->height()},
            {"p50",quantile(.5)},{"p95",quantile(.95)},{"p99",quantile(.99)},{"max",times.back()},{"ms",raw}};
        QFile result(base+".json");
        check(result.open(QIODevice::WriteOnly) && result.write(QJsonDocument(report).toJson())>0,
              "write marker flight times");
        std::cout<<"markers "<<count<<" p50 "<<quantile(.5)<<" p95 "<<quantile(.95)
                 <<" p99 "<<quantile(.99)<<" max "<<times.back()<<std::endl;
    }
    editor.undo();
    ready();
    check(editor.world().layout["markers"].toArray().size()==33,"remove benchmark markers with undo");
}
