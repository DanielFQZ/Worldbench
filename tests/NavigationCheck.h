#pragma once
#include <QTimer>
#include <QEventLoop>
#include <QElapsedTimer>
#include <algorithm>
#include <cmath>
#include "IconNavigationTests.h"

// Deterministic camera path over the editable 4096 patch of the SeamAtlas copy.
// Sample actual presents, and keep camera dispatch separate from rendering.
static void navigationCheck(Editor &ed,QQuickWindow *window,const QString &out) {
    auto *v=window->findChild<Viewport *>("voxelViewport");
    check(v && ed.world().width==12288,"Atlas navigation fixture");
    const auto metrics=v->renderMetrics();
    const int cx=1154, cz=2048;
    const auto initial=ed.revision();
    for(const QString name:QStringList{"turn","flight","volume","markers","selected"}) {
        const bool lowFlight=name=="flight" || name=="turn";
        const bool markers=name=="markers" || name=="selected";
        ed.setTool(markers?8:-1);
        if(name=="volume") ed.setSelectedNode("seam-wood-4096");
        else ed.setSelectedNode("");
        v->setGizmoMode(0);
        auto move=[&](int i) {
            const double angle=std::sin(i*.071);
            const int x=name=="flight"?cx+i*2-140:cx;
            const int z=cz+(name=="flight"?int(28*angle):0);
            if(lowFlight)
                v->applyCamera({{"position",QJsonArray{x,ed.world().height(x,z)+20,z}},
                                {"yaw",name=="turn"?i*4.:80.+angle*6},{"pitch",-18}});
            else if(!markers)
                v->applyCamera({{"position",QJsonArray{cx+int(76*angle),720,cz+715}},
                                {"yaw",angle*15},{"pitch",-38}});
            else
                v->applyCamera({{"position",QJsonArray{-4020+int(520*angle),4300,3100}},
                                {"yaw",angle*18},{"pitch",-54}});
        };
        move(0);
        QTest::qWait(400);
        if(name=="selected"){
            auto *overlay=window->findChild<QQuickItem *>("mapMarkers");
            check(overlay,"benchmark marker panel");
            QVariantMap largest;
            for(const auto &row:ed.mapLayout()["markers"].toList()) {
                const auto m=row.toMap();
                if(m["kind"]=="region" && m["name"].toString().contains("星环")) largest=m;
            }
            check(!largest.isEmpty() && QMetaObject::invokeMethod(overlay,"choose",Q_ARG(QVariant,QVariant(largest))) &&
                  overlay->property("editing").toBool(),"select largest polygon");
        }
        check(QTest::qWaitFor([&]{v->update();return !ed.meshBusy() && !metrics->uploadPending &&
              metrics->renderedMeshRevision.load()==ed.scene()->revision;},90000),"navigation mesh settled");
        QTest::qWait(600);
        if(name=="volume")check(!v->volumePolygonOverlay()["handles"].toList().empty(),"PCG range handles");
        check(window->grabWindow().save(out+"/"+name+".png"),"navigation capture");
        QEventLoop loop;
        QElapsedTimer clock;
        QJsonArray data;
        int step=0;
        qint64 last=0;
        constexpr int warm=22,samples=144;
        QObject::connect(window,&QQuickWindow::frameSwapped,&loop,[&] {
            const auto now=clock.nsecsElapsed();
            if(step>=warm+samples){loop.quit();return;}
            move(step);
            const double dispatch=(clock.nsecsElapsed()-now)/1e6;
            if(step>=warm)
                data.append(QJsonArray{(now-last)/1e6,dispatch,metrics->submitMicros.load()*.001,
                   metrics->gpuMicros.load()*.001,metrics->rayWaitMicros.load()*.001,metrics->uploadKiB.load(),
                   metrics->draws.load(),metrics->shadowUpdates.load(),metrics->reflectionUpdates.load(),metrics->objectLods.load(),
                   metrics->detailMicros.load()*.001,metrics->pickMicros.load()*.001,metrics->iconMicros.load()*.001,
                   metrics->farShadowUpdates.load()});
            ++step;
            last=now;
        },Qt::QueuedConnection);
        QTimer::singleShot(120000,&loop,&QEventLoop::quit);
        clock.start();
        v->update();loop.exec();
        check(data.size()==samples,"navigation sample count");
        auto quantile=[&](int index,int rank) {
            std::vector<double> column;
            for (auto row:data)column.push_back(row.toArray()[index].toDouble());
            std::sort(column.begin(),column.end());
            return column[(samples*rank+99)/100-1];
        };
        QJsonObject report{{"samples",data},{"fields","ms dispatch submit gpu wait uploadKiB draws shadows mirrors lod detail pick icons farShadows"},
            {"renderer",metrics->rendererStatus.load()},{"width",v->width()},{"height",v->height()}};
        QFile file(out+"/"+name+".json");
        check(file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(report).toJson())>0,"save navigation report");
        std::cout<<name.toStdString()<<" P50 "<<quantile(0,50)<<" P95 "<<quantile(0,95)
            <<" P99 "<<quantile(0,99)<<" camera "<<quantile(1,95)<<" submit "<<quantile(2,95)
            <<" gpu "<<quantile(3,95)<<" draws "<<quantile(6,95)<<std::endl;
    }
    IconNavigationTests::compare(ed,*v);
    check(initial==ed.revision(),"navigation leaves project unchanged");
}
