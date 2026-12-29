#pragma once
#include <cmath>
#include <QDir>
#include <QElapsedTimer>
#include <QJsonDocument>

// Opt-in playback on a private copy of the 12K archipelago. Captures actual
// frames with the pointer down, separately from the timing measurements.
static void islandDrag(Editor &ed,QQuickWindow *window,const QString &project,const QString &out) {
    check(!out.isEmpty() && QDir().mkpath(out),"island evidence path");
    window->resize(1610,990);
    auto *v=window->findChild<Viewport *>("voxelViewport");
    check(v,"island viewport");
    const auto metrics=v->renderMetrics();
    // A provisional surface can already have the committed source revision.
    // Wait for the exact mesh and a subsequent swap, including after undo.
    struct Presentation {
        std::atomic_uint64_t mesh{0},source{0};
        std::atomic_int swaps{0};
    };
    const auto shown=std::make_shared<Presentation>();
    QObject receiver;
    QObject::connect(window,&QQuickWindow::frameSwapped,&receiver,[metrics,shown] {
        shown->source=metrics->renderedSourceRevision.load();
        shown->mesh=metrics->renderedMeshRevision.load();
        ++shown->swaps;
    },Qt::DirectConnection);
    auto idle=[&] {
        const int start=shown->swaps;
        QElapsedTimer elapsed;
        elapsed.start();
        qint64 cpu=-1;
        const bool ok=QTest::qWaitFor([&] {
            if(ed.meshBusy() || ed.commandBusy() || ed.assetBusy() || ed.terrainEditing() || !ed.scene())
                return false;
            if(cpu<0)cpu=elapsed.elapsed();
            v->update();
            const auto scene=ed.scene();
            return !scene->provisional && shown->swaps>start &&
                shown->mesh==scene->revision && shown->source==scene->sourceRevision &&
                !metrics->uploadPending && !metrics->uploadFailed;
        },180000);
        std::cout<<"settled "<<ok<<" source "<<shown->source<<"/"<<ed.revision()
                 <<" mesh "<<shown->mesh<<"/"<<(ed.scene()?ed.scene()->revision:0)
                 <<" cpu "<<cpu<<" swap "<<elapsed.elapsed()<<std::endl;
        check(ok,"island authoritative mesh presented");
        return cpu;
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
    const bool stress=qEnvironmentVariableIsSet("WB_ISLAND_STRESS");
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
    auto gesture=[&](bool vertical,bool cancel,int run,bool group=false) {
        const bool longPath=run>=2;
        const QString other="seam-4096-1";
        if(group)check(ed.selectSceneNodes({other,id}) && ed.hasMultipleSelection(),"select overlapping islands");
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
        idle();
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
        // The main peak starts 256 blocks east of the seam. Cross it
        // into the neighbouring 8192 region during the long XZ drags.
        const auto delta=vertical?axis(1)*90./len:(axis(0)*(longPath?-620.:-68.)+axis(2)*-61.)/len;
        check(delta.manhattanLength()>2,"island projected drag");
        std::cout<<"begin "<<key.toStdString()<<" pixel "<<a.x()<<","<<a.y()<<" movement "<<delta.x()<<","<<delta.y()<<std::endl;
        QTest::mouseMove(window,a,1);
        QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,a);
        check(v->gizmoDragging() && v->gizmoOverlay()["axis"].toInt()==(vertical?1:5),"island handle captures");
        auto pos=a;
        QJsonArray delays,frames;
        const auto startScene=shown->mesh.load();
        auto lastScene=startScene;
        int liveFrames=0;
        const int startShadows=metrics->shadowUpdates.load();
        const int startReflections=metrics->reflectionUpdates.load();
        const int steps=longPath?120:12;
        const auto wave=vertical?QPointF(0,-24):QPointF(0,22);
        for(int step=1;step<=steps;++step) {
            const double t=double(step)/steps;
            const auto b=a+(delta*t+(longPath?std::sin(8*3.141592653589793*t):0.)*wave).toPoint();
            if(b==pos)continue;
            pos=b;
            QElapsedTimer timer;timer.start();
            QTest::mouseMove(window,b,1);
            const auto mouseMs=timer.nsecsElapsed()/1.e6;
            const auto prev=shown->swaps.load();
            v->update();
            while(shown->swaps<=prev && timer.elapsed()<5000)QTest::qWait(1);
            check(shown->swaps>prev,"moving island presents");
            delays.append(timer.nsecsElapsed()/1.e6);
            const auto frame=shown->mesh.load();
            if(frame!=lastScene && ed.scene()->provisional)++liveFrames;
            lastScene=frame;
            frames.append(QJsonObject{{"eventMs",mouseMs},{"mesh",double(frame)},
                {"submitUs",metrics->submitMicros.load()},{"gpuUs",metrics->gpuMicros.load()},
                {"uploadKiB",metrics->uploadKiB.load()},{"residentKiB",metrics->residentKiB.load()},
                {"shadowUpdates",metrics->shadowUpdates.load()-startShadows},
                {"reflections",metrics->reflectionUpdates.load()-startReflections}});
        }
        if(longPath)check(liveFrames>=2,"long drag presents live provisional meshes");
        auto changed=current();
        const auto shift=v->groupMoveOffset();
        if(group) {
            check(changed==initial && !shift.isNull(),"group preview keeps original transforms");
            changed.x+=qRound(shift.x());
            changed.y+=qRound(shift.y());
            changed.z+=qRound(shift.z());
        }
        if(longPath && !vertical) {
            const auto partitions=ed.world().heights.partitions;
            check(partitions && partitions->owner(changed.x,changed.z)>=0 &&
                  partitions->owner(changed.x,changed.z)!=partitions->owner(initial.x,initial.z),
                  "island crossed into an adjacent partition");
        }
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
        const auto cpuWait=idle();
        check(shown->source==ed.revision(),"renderer presents released island");
        double mesh=timer.nsecsElapsed()/1.e6;
        const auto buildMs=ed.scene()->buildMilliseconds;
        check(std::none_of(ed.scene()->farTiles.begin(),ed.scene()->farTiles.end(),
                            [](const auto &tile){return tile.mesh->provisional;}),
              "final island surface has no provisional patches");
        QTest::qWait(150);
        shot(key+"-after");
        check(!v->gizmoDragging() && current()==(cancel?initial:changed),"island commit or cancel");
        auto expected=base;
        if(!cancel) for(auto &t:expected) {
            if(t.id==id)t=changed;
            if(group && t.id==other) {
                t.x+=qRound(shift.x());
                t.y+=qRound(shift.y());
                t.z+=qRound(shift.z());
            }
        }
        check(ed.world().heights.instances==expected,"adjacent landforms unaffected");
        if(!cancel) {
            ed.undo();idle();
            check(ed.world().heights.instances==base,"one undo restores all islands");
            ed.redo();idle();
            check(ed.world().heights.instances==expected,"redo restores moved island");
            ed.undo();idle();
            check(shown->source==ed.revision(),"last undo displayed");
            shot(key+"-undo");
            if(longPath) {
                // Issue the next edit while replacement meshes are in flight.
                ed.redo();
                check(ed.world().heights.instances==expected,"quick redo pose");
                ed.undo();
                idle();
                check(shown->source==ed.revision(),"quick undo supersedes redo");
                shot(key+"-quick");
            }
        }
        check(ed.world().heights.instances==base,"island fixture restored");
        results.append(QJsonObject{{"case",key},{"readout",readout},{"cancel",cancel},{"framesMs",delays},
                                   {"commitMs",commit},{"cpuReadyMs",commit+cpuWait},
                                   {"presentMs",mesh},{"buildMs",double(buildMs)},
                                   {"presentedPreviews",liveFrames},{"frames",frames}});
        QFile f(out+"/timing.json");
        check(f.open(QIODevice::WriteOnly) && f.write(QJsonDocument(results).toJson())>0,"island timing output");
        ed.setSelectedNode(id);
        QTest::qWait(140);
    };
    if(qEnvironmentVariableIsSet("WB_ISLAND_BURST")) {
        auto settings=window->findChild<QObject *>("editorSettingsDialog");
        if(settings && settings->property("visible").toBool()) {
            QMetaObject::invokeMethod(settings,"close");
            QTest::qWait(250);
        }
        idle();
        shot("initial");
        auto push=[&](int offset,bool cancel){
            auto overlay=v->gizmoOverlay();
            check(overlay["active"].toBool(),"visible gizmo");
            QPointF p{};
            for(auto point:overlay["planes"].toList()[1].toMap()["points"].toList())p+=pt(point)/4;
            auto a=v->mapToScene(p).toPoint(),b=a+QPoint(offset,offset/2);
            std::cout<<"press "<<a.x()<<","<<a.y()<<" pending "<<ed.meshBusy()<<" source "<<ed.revision()<<std::endl;
            QTest::mouseMove(window,a,1);
            QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,a);
            check(v->gizmoDragging() && v->gizmoOverlay()["axis"].toInt()==5,"immediate press");
            QTest::mouseMove(window,b,1);
            check(current()!=initial,"fast drag moved");
            if(cancel)QTest::keyClick(window,Qt::Key_Escape);
            QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,b);
        };
        for(int run=0;run<3;++run) {
            push(-22,false);
            auto first=current();
            check(ed.meshBusy() && first!=initial,"first drag remains in flight");
            push(12,true);
            check(current()==first,"escape second drag");
            push(15,false);
            auto second=current();
            check(second!=first,"third drag applies");
            idle();
            check(current()==second && shown->source==ed.revision(),"latest drag rendered");
            shot("fast"+QString::number(run));
            ed.undo();check(current()==first,"undo second commit");
            ed.undo();check(current()==initial,"undo first commit");
            ed.redo();check(current()==first,"redo first commit");
            ed.redo();check(current()==second,"redo second commit");
            ed.undo();ed.undo();idle();
            check(shown->source==ed.revision() && ed.world().heights.instances==base,"no stale write to terrain");
            shot("restored"+QString::number(run));
        }
        std::cout<<"PASS island playback"<<std::endl;
        return;
    }
    if(qEnvironmentVariableIsSet("WB_ISLAND_GROUP")) {
        gesture(false,false,3,true);
        std::cout<<"PASS island playback"<<std::endl;
        return;
    }
    gesture(false,true,0);
    gesture(false,false,1);
    gesture(true,true,0);
    gesture(true,false,1);
    if(stress) {
        gesture(false,true,2);
        gesture(true,true,2);
        gesture(false,false,3,true);
        gesture(true,false,3);
    }
    std::cout<<"PASS island playback"<<std::endl;
}
