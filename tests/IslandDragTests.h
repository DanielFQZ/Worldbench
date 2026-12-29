#pragma once
#include <QDir>
#include <QElapsedTimer>
#include <QJsonDocument>

// Opt-in playback on a private copy of the 12K archipelago. Captures actual
// frames with the pointer down, separately from the timing measurements.
static void islandDrag(Editor &ed,QQuickWindow *window,const QString &project,const QString &out) {
    check(!out.isEmpty() && QDir().mkpath(out),"island evidence path");
    window->resize(1610,990);
    auto *v=window->findChild<Viewport *>("voxelViewport");
    // A camera-only LOD refresh has its own counter. Wait for the visible
    // frame and outstanding edit jobs, not equality with a future LOD.
    auto idle=[&] {
        const auto start=v->frameCounter()->load();
        v->update();
        const bool ok=QTest::qWaitFor([&] {
            return !ed.meshBusy() && !ed.commandBusy() && !ed.assetBusy() && !ed.terrainEditing()
                && ed.scene() && v->frameCounter()->load()>start;
        },180000);
        std::cout<<"settled "<<ok<<" meshBusy "<<ed.meshBusy()<<" commandBusy "<<ed.commandBusy()
                 <<" assetBusy "<<ed.assetBusy()<<" editing "<<ed.terrainEditing()
                 <<" source "<<(ed.scene()?ed.scene()->sourceRevision:0)<<"/"<<ed.revision()
                 <<" mesh "<<v->renderMetrics()->renderedMeshRevision.load()<<"/"<<(ed.scene()?ed.scene()->revision:0)
                 <<std::endl;
        check(ok,"island scene and renderer settle");
    };
    check(v && QTest::qWaitFor([&]{return !ed.meshBusy()&&!ed.assetBusy();},30000),"island startup");
    check(ed.open(QUrl::fromLocalFile(project)),"island project opens");
    idle();
    QTest::qWait(200);
    const QString id="seam-4096-0";
    ed.setTool(-1);
    ed.setSelectedNode(id);
    v->setGizmoMode(0);
    v->setSnapEnabled(false);
    v->setShowInstanceIcons(true);
    v->setShowInstanceBounds(true);
    auto current=[&] {
        const auto &all=ed.world().heights.instances;
        auto it=std::find_if(all.begin(),all.end(),[&](const auto &t){return t.id==id;});
        check(it!=all.end(),"4096 main peak exists");
        return *it;
    };
    const auto initial=current();
    const auto base=ed.world().heights.instances;
    const auto pivot=initial.pivot();
    std::cout<<"target "<<initial.name.toStdString()<<" "<<initial.x<<" "<<initial.z<<" "<<initial.width<<"x"<<initial.depth<<" sea "<<ed.seaLevel()<<std::endl;
    v->applyCamera({{"position",QJsonArray{pivot.x()+1520.,2440.,pivot.z()+1520.}},{"yaw",-45},{"pitch",-48}});
    QTest::qWait(1000);
    check(QTest::qWaitFor([&]{return v->gizmoOverlay()["active"].toBool() && !ed.assetBusy();},35000),
          "island camera has a visible selection");
    auto shot=[&](QString name) {
        const auto snap=window->grabWindow();
        check(!snap.isNull() && snap.save(out+"/"+name+".png"),"capture island frame");
    };
    auto pt=[](QVariant value){
        auto p=value.toMap();
        return QPointF(p["x"].toDouble(),p["y"].toDouble());
    };
    QJsonArray results;
    auto gesture=[&](bool vertical,bool cancel,int run) {
        const QString key=(vertical?"y":"xz")+QString::number(run);
        // Capture only after the initial camera and viewport layout settle.
        QTest::qWait(200);
        // A fresh profile can show resource diagnostics after the JAR loads.
        auto *settings=window->findChild<QObject *>("editorSettingsDialog");
        if(settings && settings->property("visible").toBool()) {
            check(QMetaObject::invokeMethod(settings,"close"),"close resource diagnostics");
            check(QTest::qWaitFor([&]{return !settings->property("visible").toBool();}),
                  "resource diagnostics dismissed");
            QTest::qWait(200);
        }
        shot(key+"-before");
        auto o=v->gizmoOverlay();
        check(o["active"].toBool() && o["axes"].toList().size()==3,"selected island handles");
        const auto axes=o["axes"].toList();
        auto axis=[&](int k){
            const auto list=axes[k].toMap()["points"].toList();
            return pt(list[1])-pt(list[0]);
        };
        QPointF start{};
        if(vertical)start=pt(axes[1].toMap()["points"].toList()[0])+axis(1)*.76;
        else for(auto p:o["planes"].toList()[1].toMap()["points"].toList())start+=pt(p)/4;
        const auto a=v->mapToScene(start).toPoint();
        const auto len=o["length"].toDouble();
        check(len>0,"island gizmo scale");
        const auto delta=vertical?axis(1)*90./len:(axis(0)*-68.+axis(2)*-61.)/len;
        check(delta.manhattanLength()>2,"island projected drag");
        std::cout<<"begin "<<key.toStdString()<<" pixel "<<a.x()<<","<<a.y()<<" movement "<<delta.x()<<","<<delta.y()<<std::endl;
        QTest::mouseMove(window,a,1);
        QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,a);
        check(v->gizmoDragging() && v->gizmoOverlay()["axis"].toInt()==(vertical?1:5),"island handle captures");
        auto pos=a;
        QJsonArray delays;
        for(int step=1;step<=12;++step) {
            const auto b=a+(delta*(step/12.)).toPoint();
            if(b==pos)continue;
            pos=b;
            QElapsedTimer timer;timer.start();
            auto frame=v->frameCounter()->load();
            QTest::mouseMove(window,b,1);
            while(v->frameCounter()->load()<=frame && timer.elapsed()<5000)QTest::qWait(1);
            check(v->frameCounter()->load()>frame,"moving island presents");
            delays.append(timer.nsecsElapsed()/1.e6);
        }
        const auto changed=current();
        const auto readout=v->gizmoOverlay()["readout"].toString();
        std::cout<<key.toStdString()<<" "<<readout.toStdString()<<std::endl;
        check(!readout.isEmpty() && ed.selectedNode()==id && v->gizmoDragging(),"island live readout");
        check(vertical ? changed.y!=initial.y && changed.x==initial.x && changed.z==initial.z :
              changed.y==initial.y && changed.x!=initial.x && changed.z!=initial.z,"island moves on requested axes");
        shot(key+"-drag");
        QTest::qWait(90);
        shot(key+"-held");
        QElapsedTimer timer;timer.start();
        if(cancel) QTest::keyClick(window,Qt::Key_Escape);
        QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,pos);
        double commit=timer.nsecsElapsed()/1.e6;
        idle();
        check(QTest::qWaitFor([&]{
            v->update();
            return v->renderMetrics()->renderedSourceRevision.load()>=ed.revision();
        },90000),"renderer presents released island");
        double mesh=timer.nsecsElapsed()/1.e6;
        QTest::qWait(150);
        shot(key+"-after");
        check(!v->gizmoDragging() && current()==(cancel?initial:changed),"island commit or cancel");
        auto expected=base;
        if(!cancel) for(auto &t:expected)if(t.id==id)t=changed;
        check(ed.world().heights.instances==expected,"adjacent landforms unaffected");
        if(!cancel) {
            ed.undo();idle();
            check(ed.world().heights.instances==base,"one undo restores all islands");
            ed.redo();idle();
            check(ed.world().heights.instances==expected,"redo restores moved island");
            ed.undo();idle();
        }
        check(ed.world().heights.instances==base,"island fixture restored");
        results.append(QJsonObject{{"case",key},{"readout",readout},{"cancel",cancel},{"framesMs",delays},
                                   {"commitMs",commit},{"presentMs",mesh}});
        QFile f(out+"/timing.json");
        check(f.open(QIODevice::WriteOnly) && f.write(QJsonDocument(results).toJson())>0,"island timing output");
        ed.setSelectedNode(id);
        QTest::qWait(140);
    };
    gesture(false,true,0);
    gesture(false,false,1);
    gesture(true,true,0);
    gesture(true,false,1);
    std::cout<<"PASS island playback"<<std::endl;
}
