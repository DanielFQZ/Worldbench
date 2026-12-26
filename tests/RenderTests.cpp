#include "Editor.h"
#include "Viewport.h"
#include "core/Project.h"
#include "core/LiquidSurface.h"
#include <QBuffer>
#include <QDir>
#include <QGuiApplication>
#include <QJsonArray>
#include <QLineF>
#include <QMouseEvent>
#include <QQuickWindow>
#include <QRegion>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <cmath>
#include <iostream>
#include <private/qzipwriter_p.h>
#include <stdexcept>
#include "RendererBenchmark.h"

class SelectionInputTrace : public QObject {
public:
    QStringList events;
    bool eventFilter(QObject *target, QEvent *event) override {
        switch (event->type()) {
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonRelease:
        case QEvent::MouseMove: {
            const auto *mouse = static_cast<QMouseEvent *>(event);
            events << QString("%1 type=%2 pos=%3,%4 buttons=%5")
                          .arg(target->metaObject()->className()).arg(int(event->type()))
                          .arg(mouse->position().x()).arg(mouse->position().y()).arg(int(mouse->buttons()));
            break;
        }
        case QEvent::FocusOut:
        case QEvent::UngrabMouse:
        case QEvent::WindowDeactivate:
            events << QString("%1 type=%2").arg(target->metaObject()->className()).arg(int(event->type()));
            break;
        default: break;
        }
        return false;
    }
};

int main(int argc, char **argv) {
    QGuiApplication app(argc, argv);
    app.setApplicationName("Worldbench renderer tests");
    QTemporaryDir temp;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, temp.path());
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
    int checks = 0;
    auto check = [&](bool ok, const char *message) {
        ++checks;
        if (!ok)
            throw std::runtime_error(message);
    };
    try {
        Editor editor;
        editor.setTool(-1);
        QQuickWindow window;
        window.resize(1280, 800);
        auto *v = new Viewport(window.contentItem());
        v->setSize(QSizeF(1280, 800));
        v->setEditor(&editor);
        v->setRawInput(false);
        window.show();
        check(QTest::qWaitForWindowExposed(&window), "renderer window exposed");
        QDir().mkpath("test-output");
        auto settle = [&] {
            check(QTest::qWaitFor([&] { return !editor.meshBusy() && !editor.assetBusy(); }, 60000),
                  "scene settles");
            const int frames = v->frameCounter()->load();
            v->update();
            check(QTest::qWaitFor([&] { return v->frameCounter()->load() > frames && v->renderMetrics()->renderedMeshRevision.load() == editor.scene()->revision; }, 10000),
                  "updated frame renders");
            QTest::qWait(60);
        };
        if (app.arguments().contains("--brush-burst")) {
            // Exercise the same editor, mesh scheduler and render presentation
            // as a far-view sculpt gesture. Keep the timing diagnostic opt-in.
            settle();
            const int extent=app.arguments().contains("--8k")?8192:4096;
            check(editor.createPartitionProject(QUrl::fromLocalFile(temp.path()),"Burst",extent,extent,76,24,16,
                  {{"nx",2},{"nz",2},{"outside","void"}}),"create burst map");
            editor.setTool(0);
            editor.setRadius(16);
            editor.setStrength(4);
            editor.setExactPreviewEnabled(false);
            settle();
            const auto original=editor.world().heights;
            const auto startRevision=editor.revision();
            auto stats=v->renderMetrics();
            QElapsedTimer timer;
            timer.start();
            auto ms=[&]{return timer.nsecsElapsed()/1.e6;};
            std::vector<double> input,latency,frames;
            std::vector<std::pair<uint64_t,double>> sent;
            size_t seen=0;
            int builds=0,tiles=0;
            uint64_t samples=0;
            double lastFrame=0;
            auto scene=editor.scene();
            uint64_t lastSeen=stats->renderedSourceRevision.load();
            auto sample=[&] {
                QCoreApplication::processEvents(QEventLoop::AllEvents,1);
                if (scene->revision!=editor.scene()->revision) {
                    scene=editor.scene();
                    ++builds;
                    tiles+=scene->updatedFarTiles;
                    samples+=scene->updatedSamples;
                }
                const auto now=ms();
                const auto presented=stats->renderedSourceRevision.load();
                if (presented>lastSeen) {
                    frames.push_back(now-lastFrame);
                    lastSeen=presented;
                    lastFrame=now;
                    while(seen<sent.size() && sent[seen].first<=presented)
                        latency.push_back(now-sent[seen++].second);
                }
                QThread::msleep(1);
            };
            for (int line=0;line<10;++line) {
                editor.beginStroke();
                for (int batch=0;batch<24;++batch) {
                    const auto start=ms();
                    for (int step=0;step<12;++step) {
                        const int i=batch*12+step;
                        const int x=-1152+8*(line%2?287-i:i);
                        const int z=-288+64*line+int(32*std::sin(.04*x));
                        const int y=editor.world().brushHeight(x,z);
                        editor.stamp({true,x,y,z,{x+.5f,y+.5f,z+.5f},{0,1,0}},true);
                    }
                    sent.emplace_back(editor.revision(),start);
                    input.push_back(ms()-start);
                    do sample();while(ms()<start+8);
                }
                editor.endStroke(true);
            }
            const auto release=ms();
            while ((editor.meshBusy() || editor.assetBusy() || seen<sent.size() || stats->renderedMeshRevision.load()!=editor.scene()->revision) && ms()<release+30000) sample();
            check(seen==sent.size() && !editor.meshBusy() && !editor.assetBusy() && stats->renderedMeshRevision.load()==editor.scene()->revision,"brush presentation catches up");
            check(editor.scene()->sourceRevision==editor.revision() && !editor.scene()->provisional &&
                  editor.scene()->surfaceError<=1,"final revision reaches full quality");
            for (const auto &t:editor.scene()->farTiles)check(!t.mesh->provisional,"no pending brush patch");
            const auto brushDelta=editor.revision()-startRevision;
            const auto drain=ms()-release;
            auto p=[](std::vector<double> t,double percent){std::sort(t.begin(),t.end());return t.at(size_t((t.size()-1)*percent));};
            std::cout<<"brush stamps="<<brushDelta<<" builds="<<builds<<" tiles="<<tiles<<" samples="<<samples
                     <<" inputP95="<<p(input,.95)<<" inputP99="<<p(input,.99)
                     <<" renderedP50="<<p(latency,.50)<<" renderedP95="<<p(latency,.95)<<" renderedP99="<<p(latency,.99)
                     <<" visibleIntervalP95="<<p(frames,.95)<<" release="<<release<<" settle="<<drain<<std::endl;
            const auto final=editor.world().heights;
            check(editor.world().height(-1152,-288+int(32*std::sin(-.04*1152)))<24,"first stroke persisted");
            for(int i=0;i<10;++i)editor.undo();
            settle();
            check(editor.world().heights==original && !editor.canUndo(),"one undo per brush stroke");
            for(int i=0;i<10;++i)editor.redo();
            settle();
            check(editor.world().heights==final,"all brush edits survive redo");
            check(editor.save() && editor.open(QUrl::fromLocalFile(editor.projectEntry())),"reopen brush map");
            settle();
            check(editor.world().heights==final,"all brush edits survive reopen");
            std::cout<<"PASS "<<checks<<" brush checks"<<std::endl;
            return 0;
        }
        if (app.arguments().contains("--lamp-flight")) {
            auto w=wb::World::create({256,42,-30,12,0,true});
            w.environment.enabled=w.environment.night=true;
            w.environment.atmosphere=w.environment.clouds=w.environment.shadows=false;
            wb::StructureAsset a;
            a.id=a.name="bunker";
            a.category="open";
            a.width=a.depth=9; a.height=3; a.pivot={4,0,4};
            for(int x=0;x<9;++x) for(int z=0;z<9;++z)
                for(int y=0;y<3;++y)
                    a.blocks.push_back({x,y,z,x==4 && z==4 && y==2 ? "minecraft:sea_lantern":"minecraft:stone"});
            w.creation.assets={a};
            for(int z=-80;z<=80;z+=20) for(int x=-80;x<=80;x+=20) {
                wb::AssetPreset p; p.id=QString("lamp-%1-%2").arg(x).arg(z); p.assetId=a.id;
                p.position={float(x),13,float(z)};
                w.creation.presets.push_back(p);
            }
            QString why;
            const auto file=temp.filePath("bunkers.wbench");
            check(w.rebuildCreation(why) && wb::saveProject(file,w,why) &&
                editor.open(QUrl::fromLocalFile(file)),"bunker fixtures");
            v->setShowInstanceIcons(false);
            v->setNavigationScale(false); v->setMotionBlur(false);
            v->setScreenGI(false); v->setBlockGrid(false); v->setAntialiasing(false);
            const auto stats=v->renderMetrics();
            const auto shared=qEnvironmentVariableIntValue("WB_DX12_PRESENT")==1;
            int missing=0, total=0, lowest=255, highest=0;
            for(int i=0;i<16;++i) {
                const double alt=1250.+i*3;
                v->applyCamera({{"position",QJsonArray{i*.26,16.+alt,alt*.017455+i*.12}},
                                {"yaw",0},{"pitch",-89}});
                settle();
                if (shared) check(QTest::qWaitFor([&] {
                    v->update();
                    return stats->sharedActive && !stats->sharedPending &&
                        stats->sharedOutputToken.load()==stats->sharedToken.load();
                },30000),"bunker scene presented");
                auto frame=window.grabWindow();
                check(stats->objectLods>0,"distant bunker LOD active");
                if (i==0) frame.save("test-output/bunkers.png");
                for(int z=-80;z<=80;z+=20) for(int x=-80;x<=80;x+=20) {
                    auto p=v->viewProjection().map(QVector3D(x+.5f,16,z+.5f));
                    int sx=qRound((p.x()+1)*frame.width()*.5f),sy=qRound((1-p.y())*frame.height()*.5f);
                    int peak=0;
                    for(int j=-3;j<=3;++j) for(int k=-3;k<=3;++k)
                        peak=std::max(peak,frame.pixelColor(sx+j,sy+k).blue());
                    lowest=std::min(lowest,peak); highest=std::max(highest,peak);
                    missing+=peak<55;
                    ++total;
                }
            }
            std::cout<<"Bunker lamps missing "<<missing<<"/"<<total<<", peak range "<<lowest<<"-"<<highest<<std::endl;
            check(!missing && highest-lowest<55,"subpixel lamps disappeared or pulsed");
            return 0;
        }
        if (app.arguments().contains("--pool-optics") || app.arguments().contains("--light-lab") ||
            app.arguments().contains("--local-shadow")) {
            const auto stats=v->renderMetrics();
            const int expected=qEnvironmentVariableIntValue("WB_DX12_RAYTRACING") ? 3 :
                qEnvironmentVariableIntValue("WB_DX12_INTEROP");
            const QString base=QString("test-output/optics-%1-").arg(expected);
            v->setShowInstanceIcons(false);
            v->setMotionBlur(false);
            v->setScreenGI(false);
            v->setBlockGrid(false);
            v->setNavigationScale(false);
            v->setAntialiasing(false);
            auto capture=[&](const wb::World &w,QString name,QJsonArray pos,int pitch) {
                QString why;
                const auto path=temp.filePath(name+".wbench");
                check(wb::saveProject(path,w,why) && editor.open(QUrl::fromLocalFile(path)),"load optics scene");
                v->applyCamera({{"position",pos},{"yaw",0},{"pitch",pitch}});
                settle();
                const auto start=v->frameCounter()->load();
                check(QTest::qWaitFor([&] {
                    v->update();
                    return !v->navigatingRays() && !stats->uploadPending && !editor.meshBusy() &&
                        v->frameCounter()->load()>start+2 && stats->rendererStatus==expected &&
                        stats->sharedActive==(expected!=0) && !stats->rayPending &&
                        stats->sharedToken.load()==stats->sharedOutputToken.load() &&
                        stats->renderedMeshRevision.load()==editor.scene()->revision &&
                        (expected!=3 || (stats->rayFrames>0 && stats->rayInstances>0));
                },30000),"optics renderer failed to converge");
                const auto result=window.grabWindow().convertToFormat(QImage::Format_RGB32);
                check(result.save(base+name+".png"),"save optics evidence");
                return result;
            };
            const int shadowLab=app.arguments().indexOf("--local-shadow");
            const int lab=shadowLab>0 ? shadowLab : app.arguments().indexOf("--light-lab");
            if (lab>0) {
                wb::World w;
                QString error;
                check(wb::loadProject(app.arguments().value(lab+1),w,error) && w.width==256 &&
                      w.depth==256 && w.creation.presets.size()==39 && w.environment.night,
                      "LightLab project required");
                if (lab+2<app.arguments().size()) w.resourcePaths={app.arguments().at(lab+2)};
                w.environment.atmosphere=true;
                w.environment.cloudSpeed=0;
                w.environment.waterWaves=false;
                if (shadowLab>0) {
                    w.environment.haze=15;
                    w.environment.shadows=true;
                    auto measure=[&](QString name,QJsonArray pos,int pitch) {
                        capture(w,name,pos,pitch);
                        // Measure redraws including presentation. Use the same pose
                        // sequence in each build and report navigation separately.
                        for (bool moving : {false,true}) {
                            std::vector<double> times;
                            auto initial=stats->rayFrames.load();
                            for (int i=0;i<72;++i) {
                                const auto before=v->frameCounter()->load();
                                QElapsedTimer timer;
                                timer.start();
                                if (moving) {
                                    auto at=pos;
                                    at[0]=pos[0].toDouble()+3.*std::sin(i*.11);
                                    v->applyCamera({{"position",at},{"yaw",4.*std::sin(i*.12)},{"pitch",pitch}});
                                }
                                v->update();
                                while (v->frameCounter()->load()==before && timer.elapsed()<2000)
                                    QCoreApplication::processEvents(QEventLoop::AllEvents,2);
                                check(v->frameCounter()->load()>before,"local shadow frame timeout");
                                if (i>=12) times.push_back(timer.nsecsElapsed()/1.e6);
                            }
                            std::sort(times.begin(),times.end());
                            std::cout<<name.toStdString()<<" mode "<<expected<<(moving ? " orbit" : " still")
                                     <<" P50/P95 ms "<<times[30]<<" / "<<times[56]
                                     <<" rays "<<stats->rayFrames.load()-initial<<std::endl;
                        }
                    };
                    measure("local-09-10",{-68,38,-33},-39);
                    measure("local-dense",{46,23,-45},-24);
                    measure("local-pool",{.5,19,20},-15);
                    w.environment.sun=false;
                    w.environment.haze=0;
                    v->setScreenGI(true);
                    measure("local-10-no-sun",{-48,23,-46},-32);
                    return 0;
                }
                const QJsonArray start{.5,19,20};
                for (int h : {0,50,100}) {
                    w.environment.haze=h;
                    capture(w,QString("lab-%1").arg(h),start,-15);
                    // Sample end-to-end redraw intervals, not GPU-only timings.
                    std::vector<double> times;
                    for (int i=0;i<45;++i) {
                        const int before=v->frameCounter()->load();
                        QElapsedTimer timer;
                        timer.start();
                        v->update();
                        while (v->frameCounter()->load()==before && timer.elapsed()<2000)
                            QCoreApplication::processEvents(QEventLoop::AllEvents,2);
                        check(v->frameCounter()->load()>before,"LightLab redraw timeout");
                        if (i>=5) times.push_back(timer.nsecsElapsed()/1.e6);
                    }
                    std::sort(times.begin(),times.end());
                    std::cout<<"LightLab mode "<<expected<<" haze "<<h<<" redraw median/P95 ms "
                             <<times[20]<<" / "<<times[37]<<" rays "<<stats->rayFrames.load()<<std::endl;
                }
                capture(w,"lab-glass",{6,17,10},-12);
                capture(w,"lab-wall",{-96,17,13},-10);
                capture(w,"lab-dense",{46,23,-45},-24);
                return 0;
            }
            auto pool=wb::World::create({128,42,-20,12,0,true});
            auto ice=pool.intern({"minecraft:ice",{}});
            pool.environment.enabled=true;
            pool.environment.clouds=pool.environment.shadows=pool.environment.waterWaves=false;
            pool.environment.water=pool.environment.waterReflections=true;
            for(int x=-15;x<15;++x) {
                for(int z=-2;z<12;++z) pool.setBlock(x,13,z,wb::Water);
                for(int y=13;y<=23;++y) pool.setBlock(x,y,-6,wb::Stone);
            }
            const QJsonArray eye{0,18,13};
            const auto empty=capture(pool,"baseline",eye,-17);
            for(int x=-8;x<8;++x) for(int y=14;y<20;++y)
                if (x< -1 || x>=1) pool.setBlock(x,y,-3,x<0 ? ice : wb::Glass);
            const auto panels=capture(pool,"panels",eye,-17);
            const auto gain=[&](QVector3D p) {
                const auto q=v->viewProjection()*QVector4D(p,1);
                const auto center=QPoint(qRound(panels.width()*.5*(1+q.x()/q.w())),
                                         qRound(panels.height()*.5*(1-q.y()/q.w())));
                const auto box=QRect(center-QPoint(65,50),QSize(131,101));
                check(panels.rect().contains(box),"pool sample inside viewport");
                double delta=0;
                for(int y=box.top();y<=box.bottom();++y) for(int x=box.left();x<=box.right();++x) {
                    const auto a=panels.pixelColor(x,y),b=empty.pixelColor(x,y);
                    delta+=std::abs(a.red()-b.red())+std::abs(a.green()-b.green())+std::abs(a.blue()-b.blue());
                }
                return delta/(3*box.width()*box.height());
            };
            const float mirrorY=2*wb::liquidSurface(13)-17;
            const auto left=gain({-4.5f,mirrorY,-2}),right=gain({4.5f,mirrorY,-2});
            std::cout<<"Pool mode "<<expected<<" ice/ glass reflected MAD "<<left<<" / "<<right
                     <<" ray frames "<<stats->rayFrames.load()<<std::endl;
            check(left>1 && right>.5,"both ice and glass visible in the raised pool reflection");

            // A dry project never refreshes the previous planar reflection.
            // Its old CPU scene must expire without a subsequent water draw.
            std::weak_ptr<const wb::MeshScene> retiredPool = editor.scene();
            auto hall=wb::World::create({128,42,-20,12,0,true});
            const auto lamp=hall.intern({"minecraft:sea_lantern",{}});
            const auto warm=hall.intern({"minecraft:glowstone",{}});
            hall.environment.enabled=hall.environment.night=true;
            hall.environment.clouds=hall.environment.atmosphere=false;
            for(int x=-18;x<=18;++x) {
                for(int z=-10;z<=15;++z) hall.setBlock(x,12,z,wb::Stone);
                for(int z=-10;z<=-5;++z)
                    for(int y=13;y<9-z;++y) hall.setBlock(x,y,z,wb::Stone);
                for(int y=13;y<25;++y)
                    hall.setBlock(x,y,-10,y==20 && std::abs(x)%7<2 ? lamp : wb::Stone);
            }
            for(int x:{-5,5}) {
                for(int y=13;y<17;++y) hall.setBlock(x,y,1,wb::Stone);
                hall.setBlock(x,17,1,x<0 ? warm : lamp);
                for(auto d:{QPoint(-1,0),QPoint(1,0),QPoint(0,-1),QPoint(0,1)})
                    hall.setBlock(x+d.x(),13,1+d.y(),wb::Stone);
            }
            v->setScreenGI(true);
            capture(hall,"night",{.5,19,14},-15);
            check(QTest::qWaitFor([&] { return retiredPool.expired(); }, 3000),
                  "dry scene releases the previous reflected scene");
            return 0;
        }
        if (app.arguments().contains("--renderer-switch")) {
            auto world = wb::World::create({128,42,-60,12,0,true});
            auto ice=world.intern({"minecraft:ice",{}});
            auto lamp=world.intern({"minecraft:sea_lantern",{}});
            for (int x=-8;x<=8;++x) for (int y=13;y<19;++y) {
                world.setBlock(x,y,-4,(x%5==0 && y==16) ? lamp : wb::Stone);
                if (std::abs(x)>1 && y<18) world.setBlock(x,y,0,x<0 ? ice : wb::Glass);
            }
            world.environment.enabled=true;
            world.environment.clouds=false;
            world.environment.waterWaves=false;
            const auto path=temp.filePath("switch.wbench");
            QString why;
            check(wb::saveProject(path,world,why) && editor.open(QUrl::fromLocalFile(path)), "switch scene");
            v->setShowInstanceIcons(false);
            v->setMotionBlur(false);
            v->setScreenGI(true);
            v->setBlockGrid(false);
            v->setNavigationScale(false);
            v->setAntialiasing(false);
            const auto camera = [&](float x) {
                v->applyCamera({{"position",QJsonArray{x,17,11}},{"yaw",0},{"pitch",-12}});
            };
            camera(0);
            settle();
            const auto stats=v->renderMetrics();
            auto frame = [&](int mode) {
                const auto before=editor.revision();
                const auto dirty=editor.modified();
                const int start=v->frameCounter()->load();
                v->setRendererMode(mode);
                const int expected=mode==0 ? 0 : mode+1;
                check(QTest::qWaitFor([&] {
                    v->update();
                    return !v->navigatingRays() && !stats->uploadPending && !editor.meshBusy() &&
                        v->frameCounter()->load()>start+2 && stats->rendererStatus==expected &&
                        stats->sharedActive==(mode!=0) && !stats->rayPending &&
                        stats->sharedToken.load()==stats->sharedOutputToken.load() &&
                        stats->renderedMeshRevision.load()==editor.scene()->revision;
                },30000),"live renderer switch failed");
                check(editor.revision()==before && editor.modified()==dirty &&
                      QSettings().value("rendering/rendererMode",-1).toInt()==mode,
                      "renderer preference changed the project");
                check(mode==2 ? stats->rayFrames>0 && stats->rayInstances>0 && stats->rayBytes>0 :
                      !stats->rayFrames && !stats->rayInstances && !stats->rayBytes,
                      "stale ray metrics after switch");
                auto image=window.grabWindow().convertToFormat(QImage::Format_RGB32);
                check(!image.isNull() && image.width()>=window.width(),"live render capture");
                std::cout<<"switch "<<mode<<" revision "<<before<<" ray triangles "<<stats->rayTriangles.load()
                         <<" image "<<image.width()<<"x"<<image.height()<<std::endl;
                return image;
            };
            auto difference = [&](const QImage &a,const QImage &b) {
                check(a.size()==b.size(),"camera dimensions stable");
                double sum=0;
                for (int y=0;y<a.height();y+=2) for(int x=0;x<a.width();x+=2) {
                    auto p=a.pixel(x,y),q=b.pixel(x,y);
                    sum+=std::abs(qRed(p)-qRed(q))+std::abs(qGreen(p)-qGreen(q))+std::abs(qBlue(p)-qBlue(q));
                }
                return sum*4./(3.*a.width()*a.height());
            };
            auto qt=frame(0);
            // Force the complete Qt fallback without depending on physical VRAM.
            qputenv("WB_TEST_DX12_GEOMETRY_MIB", "1");
            v->setRendererMode(1);
            check(QTest::qWaitFor([&] {
                v->update();
                return stats->rendererStatus == 9 && stats->sharedLimit == 1 &&
                       stats->sharedFrameDropped > 0 && !stats->sharedActive && !stats->uploadFailed;
            }, 30000), "low-budget frame not identified as a geometry fallback");
            check(stats->sharedGeometryBudgetBytes == 1048576 &&
                  stats->sharedResidentBytes.load() <= stats->sharedGeometryBudgetBytes.load() &&
                  difference(qt,window.grabWindow().convertToFormat(QImage::Format_RGB32)) < 1.,
                  "budget fallback lost the full Qt image");
            qunsetenv("WB_TEST_DX12_GEOMETRY_MIB");
            // Release the cap without recreating the device or changing the camera.
            const auto cappedUploads=stats->sharedUploads.load();
            auto wi=frame(1);
            check(stats->sharedGeometryBudgetBytes > 1048576 && stats->sharedUploads > cappedUploads,
                  "budget growth did not resume incomplete uploads");
            check(!stats->sharedLimit && !stats->sharedFrameDropped, "stale limit after recovery");
            check(difference(qt,wi)<6,"raster mismatch after first switch");
            auto dxr=frame(2);
            check(difference(wi,dxr)>.01,"ray mode left previous pixels");
            camera(1);
            camera(3);
            check(v->navigatingRays(),"navigation without motion blur");
            check(difference(dxr,frame(2))>2,"stale camera after movement");
            camera(0);
            check(difference(qt,frame(0))<1,"Qt restore mismatch");
            check(difference(dxr,frame(2))<1,"DXR restart mismatch");
            check(editor.setEnvironment({{"night",true}}),"set night in traced viewport");
            auto night=frame(2);
            check(difference(night,dxr)>3,"lighting did not update after edit");
            editor.undo();
            settle();
            check(difference(dxr,frame(2))<1,"undo did not restore lighting");
            window.resize(811,503);
            v->setSize({811,503});
            v->setAntialiasing(true);
            const auto resized = frame(2);
            {
                // A second window gets a separate QRhi, renderer and lifetime.
                // Both must react to a live preference change, and destroying one
                // must leave the other's command queue and shared texture usable.
                Editor other;
                other.setTool(-1);
                const auto secondPath = temp.filePath("other.wbench");
                check(wb::saveProject(secondPath, world, why) && other.open(QUrl::fromLocalFile(secondPath)),
                      "second scene");
                QQuickWindow second;
                second.resize(480, 360);
                auto *view = new Viewport(second.contentItem());
                view->setSize({480,360});
                view->setEditor(&other);
                view->setRawInput(false);
                view->applyCamera({{"position",QJsonArray{-2,17,11}},{"yaw",0},{"pitch",-12}});
                second.show();
                check(QTest::qWaitForWindowExposed(&second), "second window exposed");
                const auto otherStats = view->renderMetrics();
                const auto waitForBoth = [&](int mode, int expected) {
                    const auto firstFrame = v->frameCounter()->load();
                    const auto secondFrame = view->frameCounter()->load();
                    check(QTest::qWaitFor([&] {
                        v->update();
                        view->update();
                        return v->rendererMode() == mode && view->rendererMode() == mode &&
                            v->frameCounter()->load() > firstFrame && view->frameCounter()->load() > secondFrame &&
                            stats->rendererStatus == expected && otherStats->rendererStatus == expected &&
                            !stats->rayPending && !otherStats->rayPending &&
                            (mode == 2 ? stats->rayBytes && otherStats->rayBytes :
                                         !stats->rayBytes && !otherStats->rayBytes);
                    }, 30000), "renderers did not converge in two windows");
                };
                waitForBoth(2, 3);
                check(!second.grabWindow().isNull(), "second DXR viewport capture");
                view->setRendererMode(0);
                waitForBoth(0, 0);
                v->setRendererMode(2);
                waitForBoth(2, 3);
                std::cout << "dual viewport DXR, Qt, DXR verified" << std::endl;
            }
            check(difference(resized,frame(2))<1,"first window changed after second closed");
            frame(1);
            frame(0);
            std::cout<<"renderer switch verified"<<std::endl;
            return 0;
        }
        if (app.arguments().contains("--renderer-benchmark")) {
            const auto at = app.arguments().indexOf("--renderer-benchmark");
            rendererBenchmark(editor, v, window, app.arguments().value(at + 1), app.arguments().value(at + 2), check);
            return 0;
        }
        if (app.arguments().contains("--ice-motion") || app.arguments().size()==1) {
            // Force the translucent pipeline to draw fully covered ice texels.
            // In an FP16 scene, blending with depth as opacity causes overflows.
            auto ice=wb::World::create({128,42,-60,12,0,true});
            const auto block=ice.intern({"minecraft:ice",{}});
            for(int z=-12;z<12;++z) for(int x=-16;x<16;++x)
                ice.setBlock(x,13,z,x<10 ? block : wb::Glass);
            ice.environment.enabled=true;
            ice.environment.night=true;
            ice.environment.atmosphere=false;
            ice.environment.clouds=false;
            QString why;
            const auto path=temp.filePath("ice.wbench");
            check(wb::saveProject(path,ice,why) && editor.open(QUrl::fromLocalFile(path)), "ice scene loads");
            settle();
            QImage tile(32,32,QImage::Format_RGBA8888);
            for(int y=0;y<32;++y)for(int x=0;x<32;++x)
                tile.setPixelColor(x,y,QColor(125,185,225,(x/8+y/8)%2?190:255));
            QByteArray png;
            QBuffer output(&png);
            output.open(QIODevice::WriteOnly);
            check(tile.save(&output,"PNG"),"encode ice fixture");
            const auto pack=temp.filePath("ice.zip");
            QZipWriter zip(pack);
            zip.addFile("assets/minecraft/textures/block/ice.png",png);
            zip.addFile("assets/minecraft/blockstates/ice.json",R"({"variants":{"":{"model":"minecraft:block/ice"}}})");
            zip.addFile("assets/minecraft/models/block/ice.json",
                R"({"textures":{"a":"minecraft:block/ice"},"elements":[{"from":[0,0,0],"to":[16,16,16],"faces":{"up":{"texture":"#a"},"down":{"texture":"#a"}}}]})");
            for (const auto *id : {"packed_ice","blue_ice","frosted_ice"}) {
                zip.addFile(QString("assets/minecraft/blockstates/%1.json").arg(id),
                            R"({"variants":{"":{"model":"minecraft:block/ice"}}})");
            }
            zip.close();
            editor.importResource(QUrl::fromLocalFile(pack),false);
            settle();
            {
                auto w=editor.world();
                for (const auto *name : {"minecraft:packed_ice","minecraft:blue_ice"})
                    check(!w.models[w.intern({name,{}})]->translucent,"solid ice writes depth");
                const auto frosted=w.intern({"minecraft:frosted_ice",{}});
                check(w.models[frosted]->translucent,"frosted ice remains transparent");
                // The wall and the ice touch exactly on a chunk boundary.
                // Give the transparent fixture six cullable faces.
                auto iceCube=std::make_shared<wb::BlockModel>(*w.models[wb::Glass]);
                w.models[block]=iceCube;
                w.setBlock(-1,16,1,block);
                auto g=std::make_shared<wb::GeneratedCreation>(w.width,w.depth);
                g->objects.push_back({"closed","closed",{}});
                const auto k=w.key(0,16,1);
                g->cells[k]=wb::Stone;
                g->objectCells[k]=0;
                w.generated=g;
                auto contact=[&] {
                    const auto m=wb::buildChunkMesh(w,-1,0,5,false,false,true);
                    return std::count_if(m->transparent.begin(),m->transparent.end(),[](const auto &v){
                        return v.x==0 && v.nx>.99f && v.y>=16 && v.z>=1 && v.z<=2;
                    });
                };
                check(contact()==0,"no extra ice layer touching solid generated wall");
                g->cells[k]=block;
                check(contact()==0,"no duplicate surface between identical ice from separate meshes");
                const auto object=wb::buildCreationMeshes(w,6);
                check(object.size()==1 && object[0].mesh->transparent.size()==30,
                      "structure also culls the shared ice face");
                w.generated.reset();
                check(contact()==6,"moving structure off ice restores boundary face");
            }
            check(editor.world().models[block]->translucent && editor.world().models[wb::Glass]->translucent,
                  "test uses the ice and glass alpha pass");
            auto camera=[&](float x,float z) {
                v->applyCamera({{"position",QJsonArray{x,31,z}},{"yaw",0},{"pitch",-89}});
            };
            camera(.5f,.5f);
            settle();
            auto lit=window.grabWindow();
            int clipped=0;
            for(int y=lit.height()/4;y<lit.height()*3/4;y+=2)
                for(int x=lit.width()/8;x<lit.width()*7/8;x+=2) {
                    auto c=lit.pixelColor(x,y);
                    if(std::max({c.red(),c.green(),c.blue()})>245) ++clipped;
                }
            std::cout<<"Ice clipped samples "<<clipped<<std::endl;
            check(lit.save("test-output/ice-night.png") && !clipped, "translucent ice never blends with camera distance");
            v->setMotionBlur(true);
            v->setMotionBlurStrength(100);
            camera(0,.5f);
            camera(.5f,.5f);
            check(v->shutterFraction()>0 && v->cameraDelta().x()>.4f,"horizontal motion recorded");
            auto motion=window.grabWindow();
            check(motion.save("test-output/ice-motion.png"),"capture camera motion");
            camera(.5f,0);
            camera(.5f,.5f);
            auto vertical=window.grabWindow();
            check(vertical.save("test-output/ice-vertical.png"),"capture vertical camera motion");
            // With the same end pose, only edges perpendicular to travel
            // should lose their contrast. Detect isotropic blur and stale frames.
            auto energy=[](const QImage &im, int dx, int dy) {
                double total=0;
                for (int y=im.height()/3; y<2*im.height()/3; ++y)
                    for (int x=im.width()/3; x<2*im.width()/3; ++x) {
                        int d=qBlue(im.pixel(x+dx,y+dy))-qBlue(im.pixel(x,y));
                        total+=d*d;
                    }
                return total;
            };
            const double ex=energy(lit,1,0), ey=energy(lit,0,1);
            const double hx=energy(motion,1,0), hy=energy(motion,0,1);
            const double vx=energy(vertical,1,0), vy=energy(vertical,0,1);
            std::cout<<"Motion edge energy X/Y, horizontal "<<hx/ex<<" "<<hy/ey
                     <<" vertical "<<vx/ex<<" "<<vy/ey<<std::endl;
            check(ex>0 && ey>0 && hx<.7*vx && vy<.7*hy && hy>.4*ey && vx>.4*ex,
                  "camera blur follows the projected motion axis");
            QTest::qWait(90);
            check(v->shutterFraction()==0,"still camera drops exposure");
            camera(.5f,.5f);
            camera(.5f,42);
            check(v->shutterFraction()==0,"camera cut has no motion trail");
            v->setMotionBlur(false);
            editor.removeResource(0);
            settle();
            if (app.arguments().contains("--ice-motion")) return 0;
        }
        // Match a night-time room with lamps flush with a masonry wall. Check
        // rendered pixels beside the lamp, not the bright emitter itself.
        if (app.arguments().contains("--lantern-room") || app.arguments().size()==1) {
            auto room=wb::World::create({128,42,-60,12,0,true});
            room.intern({"minecraft:sea_lantern",{}});
            room.environment.enabled=true;
            room.environment.night=true;
            room.environment.atmosphere=false;
            room.environment.clouds=false;
            for(int x=-10;x<=10;++x)
                for(int z=-5;z<=11;++z) {
                    room.setBlock(x,12,z,wb::Stone);
                    room.setBlock(x,23,z,wb::Stone);
                    if (z==-5 || std::abs(x)==10)
                        for(int y=13;y<23;++y) room.setBlock(x,y,z,wb::Stone);
                }
            QString why;
            const auto path=temp.filePath("lantern.wbench");
            check(wb::saveProject(path,room,why) && editor.open(QUrl::fromLocalFile(path)), "night room loads");
            const auto grid=v->blockGrid();
            v->setBlockGrid(false);
            v->applyCamera({{"position",QJsonArray{.5,17.5,9.}},{"yaw",0},{"pitch",-12}});
            settle();
            const auto dark=window.grabWindow();
            QJsonArray lamps;
            for(int x : {-5,-4,4,5}) for(int y : {17,18})
                lamps.append(QJsonObject{{"position",QJsonArray{x,y,-5}},{"block","minecraft:sea_lantern"}});
            editor.executeTool("set_blocks",{{"blocks",lamps},{"expected_revision",double(editor.revision())}});
            settle();
            const auto lit=window.grabWindow();
            const auto pixel=[&](const QImage &image,QVector3D p) {
                const auto q=v->viewProjection()*QVector4D(p,1);
                return image.pixelColor(qRound(image.width()*.5*(1+q.x()/q.w())),
                                        qRound(image.height()*.5*(1-q.y()/q.w())));
            };
            const QVector3D wall{2.5f,17.5f,-4.f}, floor{.5f,13.f,1.5f};
            const int wallGain=pixel(lit,wall).blue()-pixel(dark,wall).blue();
            const int floorGain=pixel(lit,floor).blue()-pixel(dark,floor).blue();
            std::cout<<"Night room blue gain wall/floor "<<wallGain<<"/"<<floorGain<<std::endl;
            check(dark.save("test-output/lantern-off.png") && lit.save("test-output/lantern-on.png"),
                  "save night room evidence");
            check(wallGain>10 && floorGain>15, "flush lanterns light the wall and floor");
            check(v->renderMetrics()->giFrames.load()>0,"the indirect pass ran");
            v->setScreenGI(false);
            settle();
            const auto plain=window.grabWindow();
            int brighter=0;
            for(int y=0;y<lit.height();y+=4)
                for(int x=0;x<lit.width();x+=4)
                    if(lit.pixelColor(x,y).blue()>plain.pixelColor(x,y).blue()+3) ++brighter;
            std::cout<<"Screen-space bounce samples "<<brighter<<std::endl;
            check(brighter>100,"indirect pass changes visible surfaces");
            v->setScreenGI(true);
            editor.undo();
            settle();
            check(std::abs(pixel(window.grabWindow(),wall).blue()-pixel(dark,wall).blue())<3,
                  "undo removes the wall lighting");
            v->setBlockGrid(grid);
            if (app.arguments().contains("--lantern-room")) return 0;
        }
        if (app.arguments().contains("--pcg-preview")) {
            check(editor.createWorld(128, 42, 10, 0, -60, true), "PCG preview world");
            wb::StructureAsset asset;
            asset.id = "preview-building"; asset.name = "preview-building"; asset.category = "closed";
            asset.width = asset.depth = 3; asset.height = 6;
            for (int x = 0; x < 3; ++x) for (int y = 0; y < 6; ++y) for (int z = 0; z < 3; ++z)
                asset.blocks.push_back({x,y,z,"minecraft:stone"});
            check(editor.creationEdit("add", {{"kind","assets"},{"changes",asset.toJson().toVariantMap()}}), "scatter geometry fixture");
            check(editor.createPcgGraph("preview", false), "scatter graph fixture");
            auto graph = editor.world().creation.graphs.front().toJson();
            auto nodes = graph["nodes"].toArray(); auto output = nodes.last().toObject();
            auto parameters = output["parameters"].toObject();
            parameters["assetId"] = asset.id; parameters["density"] = 1.;
            output["parameters"] = parameters; nodes[nodes.size()-1] = output; graph["nodes"] = nodes;
            check(editor.creationEdit("graph",graph.toVariantMap()) && editor.addPcgVolume(), "generated scatter fixture");
            const auto id = editor.world().creation.volumes.front().id;
            editor.setEnvironment({{"enabled",false},{"atmosphere",false},{"water",false}});
            v->applyCamera({{"position",QJsonArray{85,80,110}},{"yaw",-36},{"pitch",-28}});
            settle();
            check(!editor.scene()->objects.empty() && v->renderMetrics()->objectTriangles.load() > 0, "actual scatter meshes rendered");
            QSignalSpy failures(&editor, &Editor::failure);
            const auto baseline = editor.world().creation;
            auto previewPatch = [&](const QVariantMap &changes) {
                check(editor.previewCreationParameter("patch",{{"kind","volumes"},{"id",id},{"changes",changes}}),
                      "stage bounds without generating");
                settle();
            };
            auto pixelsChanged = [&](const QImage &a, const QImage &b) {
                check(a.size() == b.size(), "pixel comparison dimensions");
                // Compare all projected scatter footprints, excluding unrelated
                // terrain detail streaming at the distant boundary of the world.
                QRegion objects;
                for(const auto &object : editor.scene()->objects) {
                    const auto mesh=object.mesh;
                    if(!mesh) continue;
                    QPolygonF footprint;
                    for(float x : {mesh->lower.x(),mesh->upper.x()})
                        for(float y : {mesh->lower.y(),mesh->upper.y()})
                            for(float z : {mesh->lower.z(),mesh->upper.z()}) {
                                const auto p=v->viewProjection()*QVector4D(QVector3D(x,y,z)+object.meshOffset,1);
                                if(p.w()>.15f) footprint << QPointF((p.x()/p.w()+1)*a.width()*.5,(1-p.y()/p.w())*a.height()*.5);
                            }
                    objects+=footprint.boundingRect().toAlignedRect().adjusted(-3,-3,3,3);
                }
                objects &= a.rect();
                check(!objects.isEmpty(), "scatter pixel region is nonempty");
                int changed=0;
                for(const auto &rect : objects)
                    for(int y=rect.top();y<=rect.bottom();++y) for(int x=rect.left();x<=rect.right();++x)
                        if(a.pixel(x,y)!=b.pixel(x,y)) ++changed;
                return changed;
            };
            for (const QVariantMap &delta : {QVariantMap{{"x",16}}, QVariantMap{{"rotationY",45}}, QVariantMap{{"scaleX",1.5},{"scaleZ",1.5}}}) {
                const auto generated=editor.world().generated; const auto revision=editor.revision();
                // Hide bounds only in the pending preview, retaining real published
                // scatter. Committing visible=false would disable generation too.
                check(editor.beginCreationParameterEdit(), "begin isolated numeric preview");
                previewPatch({{"visible",false}});
                QTest::qWait(250); settle();
                // The first frames use the Qt fallback while D3D12 pipelines
                // compile. Compare the same renderer and antialiasing on both
                // sides of the edit so only the preview can change the pixels.
                const auto metrics = v->renderMetrics();
                const bool shared = v->rendererMode() != 0 || qEnvironmentVariableIntValue("WB_DX12_PRESENT") == 1;
                if (shared) {
                    check(QTest::qWaitFor([&] {
                        v->update();
                        return metrics->sharedActive && !metrics->sharedPending && !metrics->rayPending &&
                               metrics->sharedToken.load() == metrics->sharedOutputToken.load();
                    },30000), "PCG shared baseline unavailable");
                }
                // Mesh completion can precede the last detail and lighting uploads.
                // Require consecutive stable idle frames before changing the volume.
                // Compare the very first settled drag frame below, without retries.
                auto base=window.grabWindow();
                int stableFrames=0, idleChanges=0;
                for(int attempt=0;attempt<24 && stableFrames<4;++attempt) {
                    settle();
                    auto next=window.grabWindow();
                    const int changed=pixelsChanged(base,next);
                    if(changed)++idleChanges;
                    const bool ready=!metrics->uploadPending && !v->navigatingEffects() &&
                        (!shared || (metrics->sharedActive && !metrics->sharedPending && !metrics->rayPending &&
                                     metrics->sharedToken.load()==metrics->sharedOutputToken.load()));
                    stableFrames=ready && !changed ? stableFrames+1 : 0;
                    base=std::move(next);
                }
                std::cout<<"Scatter idle changes before baseline="<<idleChanges<<std::endl;
                check(stableFrames==4,"PCG idle frames failed to converge before drag");
                check(base.pixelColor(4,4) == QColor(32,44,59), "PCG editor background changed");
                auto volume=baseline.volumes.front();
                const auto center=(volume.min+volume.max)*.5f;
                for(int axis=0;axis<3;++axis) {
                    const auto scale=delta.value(QStringLiteral("scale")+QStringLiteral("XYZ")[axis],1).toFloat();
                    const auto offset=delta.value(QStringLiteral("xyz")[axis],0).toFloat();
                    volume.min[axis]=center[axis]+(volume.min[axis]-center[axis])*scale+offset;
                    volume.max[axis]=center[axis]+(volume.max[axis]-center[axis])*scale+offset;
                }
                volume.rotation.setY(delta.value("rotationY",0).toFloat());
                auto fields=volume.toJson().toVariantMap(); fields["visible"]=false;
                previewPatch(fields);
                const auto preview=window.grabWindow();
                check(metrics->sharedActive == shared, "PCG renderer changed during drag");
                base.save("test-output/pcg-pixel-base.png");
                preview.save("test-output/pcg-pixel-preview.png");
                const int previewDifference=pixelsChanged(base,preview);
                std::cout << "Scatter preview changed pixels=" << previewDifference << std::endl;
                check(editor.world().generated==generated && editor.revision()==revision && editor.renderCreation()!=baseline,
                      "bounds change with published scatter retained");
                check(previewDifference>100, "PCG move rotate scale update visible scatter during drag");
                previewPatch({{"visible",true}});
                editor.endCreationParameterEdit(); settle();
                check(editor.beginCreationParameterEdit(), "isolate regenerated pixels");
                previewPatch({{"visible",false}});
                const auto result=window.grabWindow();
                check(editor.revision()==revision+1 && pixelsChanged(base,result)>100, "release publishes regenerated scatter pixels once");
                editor.endCreationParameterEdit(true);
                editor.undo(); settle();
                check(editor.world().creation==baseline, "one undo restores PCG bounds");
            }
            check(failures.isEmpty(), "PCG preview and release do not emit errors");
            // Capture visible bounds before/after a preview for manual visual QA.
            settle(); window.grabWindow().save("test-output/pcg-preview-before.png");
            editor.beginCreationTransform(); editor.previewCreationTransform({{"x",16}}); settle();
            window.grabWindow().save("test-output/pcg-preview-drag.png");
            editor.endCreationTransform(true); settle();
            std::cout << "PASS " << checks << " PCG preview pixel checks\n";
            return 0;
        }
        if (app.arguments().contains("--display-options")) {
            check(editor.createWorld(128, 42, 24, 0, -60, true, 128), "create filter fixture");
            settle();
            check(editor.setEnvironment({{"enabled",true},{"cloudSpeed",0},{"clouds",true},{"sky",true}}),
                  "stationary clouds for translation regression");
            auto skyAt=[&](double x,double y,double z,double yaw) {
                v->applyCamera({{"position",QJsonArray{x,y,z}},{"yaw",yaw},{"pitch",48}});
                settle();
                return window.grabWindow().copy(160,100,920,520);
            };
            const auto reference=skyAt(.5,120,.5,31.73);
            const auto directions=v->skyRays();
            const auto shifted=skyAt(7240.625,1890,-6131.375,31.73);
            check(!reference.isNull() && v->camera().x()>7000 && v->skyRays()==directions && reference==shifted,
                  "same sky pixels during translation and clipping distance changes");
            check(reference!=skyAt(7240.625,1890,-6131.375,83.4),"sky responds to yaw");
            QImage tile(32,32,QImage::Format_RGBA8888);
            for(int y=0;y<32;++y)for(int x=0;x<32;++x)
                tile.setPixelColor(x,y,((x+y)%2)?QColor(220,220,220):QColor(30,30,30));
            QByteArray png;QBuffer buffer(&png);buffer.open(QIODevice::WriteOnly);
            check(tile.save(&buffer,"PNG"), "encode frequency fixture");
            const auto pack=temp.filePath("filter.zip");
            QZipWriter zip(pack);
            zip.addFile("assets/minecraft/textures/block/grass_block_top.png",png);zip.close();
            editor.importResource(QUrl::fromLocalFile(pack),false);settle();
            editor.setEnvironment({{"enabled",false},{"atmosphere",false},{"water",false}});
            v->applyCamera({{"position",QJsonArray{.5,27.5,30.5}},{"yaw",0},{"pitch",-12}});
            v->setBlockGrid(false);v->setTextureAnisotropy(1);settle();
            const auto isotropic=window.grabWindow();
            v->setTextureAnisotropy(4);settle();
            const auto balanced=window.grabWindow();
            check(balanced.save("test-output/filter-4x.png"), "capture balanced grazing view");
            v->setTextureAnisotropy(8);settle();
            const auto anisotropic=window.grabWindow();
            double delta=0;int count=0;
            for(int y=350;y<700;++y)for(int x=200;x<1000;++x){
                delta+=std::abs(qGray(isotropic.pixel(x,y))-qGray(anisotropic.pixel(x,y)));++count;
            }
            check(delta/count>.1, "filtering changes actual grazing-angle GPU pixels");
            check(isotropic.save("test-output/filter-1x.png")&&anisotropic.save("test-output/filter-8x.png"), "capture filter comparison");
            for(bool lit:{false,true}){
                editor.setEnvironment({{"enabled",lit}});
                v->applyCamera({{"position",QJsonArray{.5,38,12.5}},{"yaw",0},{"pitch",-55}});
                v->setBlockGrid(false);settle();const auto off=window.grabWindow();
                v->setBlockGrid(true);settle();const auto on=window.grabWindow();
                int darkened=0,brightened=0;
                for(int y=300;y<700;++y)for(int x=250;x<1000;++x){
                    int change=qGray(off.pixel(x,y))-qGray(on.pixel(x,y));
                    darkened+=change>1;brightened+=change< -1;
                }
                std::cout<<"grid lit="<<lit<<" darkened="<<darkened<<" brightened="<<brightened<<std::endl;
                check(darkened>1000 && brightened<100, "grid only darkens edges in lit and unlit modes");
                check(on.save(QString("test-output/grid-%1-on.png").arg(lit))&&off.save(QString("test-output/grid-%1-off.png").arg(lit)), "capture grid comparison");
                v->setBlockGrid(false);settle();
                const auto restored=window.grabWindow();
                double restoredDelta=0;
                for(int y=300;y<700;++y)for(int x=250;x<1000;++x)
                    restoredDelta+=std::abs(qGray(restored.pixel(x,y))-qGray(off.pixel(x,y)));
                std::cout<<"restored delta="<<restoredDelta/300000<<std::endl;
                check(restoredDelta/300000<.1,"grid disable restores original ground pixels");
            }
            std::cout<<checks<<" display checks passed"<<std::endl;return 0;
        }
        auto groundVisible = [&](const QString &label) {
            settle();
            const auto img = window.grabWindow();
            check(!img.isNull() && img.save("test-output/" + label + ".png"), "capture rendered frame");
            // Sample the interior of the exact area, never its skirts/far walls.
            // Fixtures have green grass tops and brown dirt risers. Both must
            // be accepted: a sample may legitimately land on a vertical face.
            // Neither matches the blue/gray sky or clear color in these scenes.
            int green = 0, samples = 0;
            for (int y = 48; y <= 58; y += 2)
                for (int x = 44; x <= 56; x += 2) {
                    const auto c = img.pixelColor(img.width() * x / 100, img.height() * y / 100);
                    green += (c.green() > c.red() * 1.2 && c.green() > c.blue() * 1.2) ||
                             (c.red() > c.blue() * 1.2 && c.green() > c.blue() * 1.1);
                    ++samples;
                }
            std::cout << label.toStdString() << " ground samples " << green << "/" << samples << std::endl;
            check(green >= samples * .9, "GPU image must contain near ground, not an empty exact area");
        };
        auto nearCamera = [&] {
            // The 16K fixture has a taller hill here than the user's 8K scene.
            // Stay above the authoritative surface rather than testing from underground.
            const double y = std::max(150, editor.world().height(348, 3392) + 126);
            v->applyCamera({{"position", QJsonArray{348.5, y, 3392.3}}, {"yaw", 0}, {"pitch", -65}});
        };
        if (app.arguments().contains("--resource-regression")) {
            const auto args = app.arguments();
            const int at = args.indexOf("--resource-regression");
            check(args.size() > at + 2, "resource regression requires project and jar");
            editor.importResource(QUrl::fromLocalFile(args[at + 2]), false);
            settle();
            auto camera = [&] {
                const auto &w = editor.world();
                int x = w.originX + w.width / 2, z = w.originZ + w.depth / 2;
                for (int sz = w.originZ + 128; sz < w.originZ + w.depth - 128; sz += 64)
                    for (int sx = w.originX + 128; sx < w.originX + w.width - 128; sx += 64)
                        if (w.height(sx, sz) > w.height(x, z)) { x = sx; z = sz; }
                std::cout << "Regression dry-ground camera " << x << "," << w.height(x,z) + 45 << "," << z << std::endl;
                v->applyCamera({{"position", QJsonArray{x + .5, w.height(x, z) + 45., z + .5}},
                                {"yaw", 0}, {"pitch", -85}});
            };
            check(editor.open(QUrl::fromLocalFile(args[at + 1])), "open old resource project");
            settle(); // Open resets to overview: bounds may render before any exact terrain.
            camera();
            settle();
            const auto before = window.grabWindow();
            before.save("test-output/resource-before-reload.png");
            editor.importResource(QUrl::fromLocalFile(args[at + 2]), false);
            settle();
            const auto after = window.grabWindow();
            after.save("test-output/resource-after-reload.png");
            int different = 0, redBefore = 0, redAfter = 0, samples = 0;
            for (int y = before.height() / 2; y < before.height() * 4 / 5; y += 2)
                for (int x = before.width() * 2 / 5; x < before.width() * 3 / 5; x += 2) {
                    const auto a = before.pixelColor(x, y), b = after.pixelColor(x, y);
                    redBefore += a.red() > 3 * a.green() && a.red() > 3 * a.blue();
                    redAfter += b.red() > 3 * b.green() && b.red() > 3 * b.blue();
                    different += std::abs(a.red() - b.red()) + std::abs(a.green() - b.green()) +
                                     std::abs(a.blue() - b.blue()) > 40;
                    ++samples;
                }
            std::cout << "Resource regression: changed " << different << "/" << samples
                      << ", red before " << redBefore << ", red after " << redAfter << std::endl;
            check(redBefore <= redAfter + samples / 100, "open must not introduce red terrain before manual reload");
            check(different < samples / 20, "open and manual resource reload must render equivalent terrain");
            check(editor.save(QUrl::fromLocalFile(QDir::current().absoluteFilePath("test-output/resource-roundtrip.wbench"))),
                  "save fixed resource project copy for fresh-process reopen");
            return 0;
        }
        check(editor.createWorld(8192, 42, 24, 0, -60, true), "create flat 8K");
        nearCamera();
        groundVisible("render-plain");
        // Coverage transitions must keep unrelated accurate tiles resident.
        v->applyCamera({{"position", QJsonArray{348.5, 800, 3392.3}}, {"yaw", 0}, {"pitch", -65}});
        settle();
        const auto overviewTiles = editor.scene()->farTiles;
        v->applyCamera({{"position", QJsonArray{348.5, editor.world().height(348, 3392) + 35, 3392.3}},
                        {"yaw", 0},
                        {"pitch", -65}});
        settle();
        size_t retained = 0;
        for (size_t i = 0; i < overviewTiles.size(); ++i)
            retained += overviewTiles[i].mesh == editor.scene()->farTiles[i].mesh;
        check(!editor.scene()->exactArea.isEmpty() && retained + 16 >= overviewTiles.size(),
              "approaching ground restores detail without invalidating the entire map");
        editor.setExactRadiusChunks(3);
        settle();
        check(editor.scene()->updatedFarTiles <= 16, "exact range preference only changes local coverage");
        editor.setExactRadiusChunks(4);
        settle();
        check(editor.setEnvironment({{"enabled", true}}), "enable sky before changing atlas");
        groundVisible("render-lit");
        // Self-contained texture fixture: this catches the D3D11 sky/voxel SRB
        // regression without requiring Minecraft downloads in CTest.
        const auto resource = temp.filePath("grass.zip");
        {
            QImage tile(16, 16, QImage::Format_RGBA8888);
            tile.fill(QColor("#72ac53"));
            QByteArray png;
            QBuffer buffer(&png);
            check(buffer.open(QIODevice::WriteOnly) && tile.save(&buffer, "PNG"), "create test texture");
            QZipWriter zip(resource);
            zip.addFile("assets/minecraft/textures/block/grass_block_top.png", png);
            zip.close();
        }
        editor.importResource(QUrl::fromLocalFile(resource), false);
        groundVisible("render-atlas-switch-lit");
        check(bool(editor.world().assets), "texture resource loaded");
        check(editor.createPcgGraph("Resource binding regression") && editor.addPcgVolume(),
              "create PCG bounds for overview-first resource regression");
        editor.setSelectedNode("");
        v->frameWorld();
        settle();
        editor.removeResource(0);
        settle();
        editor.importResource(QUrl::fromLocalFile(resource), false);
        settle();
        check(editor.scene()->chunks.empty(), "atlas first used in far overview without exact chunks");
        nearCamera();
        groundVisible("render-bounds-before-exact");
        auto cached = editor.world().assets;
        check(editor.save(QUrl::fromLocalFile(temp.filePath("flat.wbench"))) &&
                  editor.open(QUrl::fromLocalFile(temp.filePath("flat.wbench"))),
              "reopen lit project");
        settle(); // Let the PCG wireframe render in the reset overview before approaching.
        nearCamera();
        groundVisible("render-cached-reopen");
        check(editor.world().assets == cached, "exercise default-resource reuse");
        const auto args = app.arguments();
        // Optional real-world coverage: <project> [<base.jar> [<overlay.zip>]].
        if (args.size() > 2) {
            editor.importResource(QUrl::fromLocalFile(args[2]), false);
            settle();
        }
        if (args.size() > 1) {
            check(editor.open(QUrl::fromLocalFile(args[1])), "open real render fixture");
            settle();
            if (args.size() > 3) {
                editor.importResource(QUrl::fromLocalFile(args[3]), true);
                settle();
            }
            nearCamera();
            groundVisible("render-real-near");
        }
        for (int i = 0; i < 32; ++i) {
            const double y = std::max(150, editor.world().height(348 + i * 19, 3392 - i * 25) + 126);
            v->applyCamera(
                {{"position", QJsonArray{348.5 + i * 19, y, 3392.3 - i * 25}}, {"yaw", 0}, {"pitch", -65}});
            QTest::qWait(15);
        }
        groundVisible("render-streamed");
        v->frameWorld();
        settle();
        check(window.grabWindow().save("test-output/render-overview.png"), "capture whole map");
        nearCamera();
        groundVisible("render-return-near");
        check(editor.setEnvironment({{"enabled", false}}), "disable environment");
        groundVisible("render-unlit");
        check(editor.setEnvironment({{"enabled", true}}), "restore environment");
        groundVisible("render-relit");
        editor.removeResource(0);
        groundVisible("render-remove-atlas");
        editor.importResource(QUrl::fromLocalFile(resource), false);
        groundVisible("render-reload-atlas");

        check(editor.createWorld(16384, 42, 24, 0, -60, true, 12289), "selection rectangular 16K fixture");
        editor.setTool(6);
        v->frameWorld();
        settle();
        auto screen = [&](float x, float y, float z) {
            const auto p = v->viewProjection() * QVector4D(x, y, z, 1);
            return QPointF((p.x() / p.w() * .5 + .5) * v->width(), (.5 - p.y() / p.w() * .5) * v->height());
        };
        const auto revision = editor.revision();
        // Both endpoints are outside the 9x9 exact patch, with the camera well
        // beyond the former 2500-block pick distance.
        const QPoint first = screen(-3200.5f, 25, -2200.5f).toPoint();
        const QPoint last = screen(5000.5f, 25, 3500.5f).toPoint();
        window.requestActivate();
        check(QTest::qWaitForWindowActive(&window), "activate 16K selection window");
        SelectionInputTrace inputTrace;
        window.installEventFilter(&inputTrace);
        v->installEventFilter(&inputTrace);
        v->forceActiveFocus();
        QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier, first);
        const auto firstHit = v->hit();
        // Route the held button through the window and its real mouse grab,
        // independent of native pointer traffic from other windows.
        QMouseEvent dragMove(QEvent::MouseMove, last, window.mapToGlobal(last),
                             Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(&window, &dragMove);
        const bool selectionDelivered = QTest::qWaitFor([&] {
                  return editor.selectionRect().width() > 8000 && editor.selectionRect().height() > 5500;
              }, 3000);
        window.removeEventFilter(&inputTrace);
        v->removeEventFilter(&inputTrace);
        if (!selectionDelivered) {
            QString message;
            QDebug(&message) << "Selection drag diagnostic" << first << last << firstHit.valid
                       << firstHit.x << firstHit.z << v->hit().valid << v->hit().x << v->hit().z
                       << editor.selectionRect() << window.isActive() << v->hasActiveFocus()
                       << inputTrace.events;
            std::cerr << message.toStdString() << std::endl;
            window.grabWindow().save("test-output/selection-drag-failed.png");
        }
        check(selectionDelivered, "selection drag movement delivered");
        const auto lastHit = v->hit();
        QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier, last);
        check(firstHit.valid && lastHit.valid && !editor.previewContains(firstHit.x, firstHit.z) &&
                  !editor.previewContains(lastHit.x, lastHit.z),
              "full-map drag hits precise terrain outside resident chunks");
        const auto selected = editor.selectionRect();
        std::cout << "Selection result " << selected.x() << "," << selected.y() << "," << selected.width()
                  << "," << selected.height() << " endpoints " << firstHit.x << "," << firstHit.z << " -> "
                  << lastHit.x << "," << lastHit.z << " revision " << revision << "/" << editor.revision()
                  << " tool " << editor.tool() << std::endl;
        check(selected == QRect(QPoint(firstHit.x, firstHit.z), QPoint(lastHit.x, lastHit.z)).normalized() &&
                  selected.width() > 8000 && selected.height() > 5500 && editor.revision() == revision,
              "whole-domain selection matches authoritative endpoints without editing world");
        settle();
        const auto selectedImage = window.grabWindow();
        check(selectedImage.save("test-output/selection-full-16k.png"), "capture full-map selection");
        int visibleEdges = 0;
        for (int i = 1; i < 20; ++i) {
            const float f = float(i) / 20;
            for (const QPointF p :
                 {screen(float(selected.left()), 25, selected.top() + selected.height() * f),
                  screen(float(selected.right() + 1), 25, selected.top() + selected.height() * f),
                  screen(selected.left() + selected.width() * f, 25, float(selected.top())),
                  screen(selected.left() + selected.width() * f, 25, float(selected.bottom() + 1))}) {
                bool orange = false;
                const auto pixel = p * selectedImage.devicePixelRatio();
                for (int dy = -3; dy <= 3; ++dy)
                    for (int dx = -3; dx <= 3; ++dx) {
                        const int x = qRound(pixel.x()) + dx, y = qRound(pixel.y()) + dy;
                        if (!selectedImage.rect().contains(x, y))
                            continue;
                        const auto color = selectedImage.pixelColor(x, y);
                        orange |= color.red() > 170 && color.red() > color.green() * 1.15 &&
                                  color.blue() < color.red() * .65;
                    }
                visibleEdges += orange;
            }
        }
        std::cout << "Full-map orange boundary samples " << visibleEdges << "/76" << std::endl;
        check(visibleEdges >= 68, "far LOD selection boundary is actually visible on all four edges");
        // Release at a different location with no intermediate mouse move.
        editor.clearSelection();
        QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier, first);
        QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier, last);
        check(editor.selectionRect() == selected && editor.revision() == revision,
              "coalesced selection uses the final release point");
        const auto areaBeforeMove = editor.selectionRect();
        v->jumpTo(selected.center().x(), selected.center().y());
        settle();
        check(editor.selectionRect() == areaBeforeMove, "streaming into selection preserves exact bounds");
        check(window.grabWindow().save("test-output/selection-near.png"), "capture selected near terrain");
        editor.clearSelection();
        check(!editor.selectionRect().isValid(), "clear full-map selection");

        v->frameWorld();
        editor.setTool(0);
        editor.setRadius(16);
        editor.setStrength(4);
        settle();
        QTest::mouseMove(&window, screen(5000.5f, 25, 3500.5f).toPoint(), 20);
        const auto brushHit = v->hit();
        check(brushHit.valid && !editor.previewContains(brushHit.x, brushHit.z),
              "brush preview hits unloaded precise surface from full 16K view");
        settle();
        const auto brushImage = window.grabWindow();
        check(brushImage.save("test-output/brush-full-16k.png"), "capture distant brush footprint");
        const auto brushPixel =
            screen(brushHit.x + .5f, 25, brushHit.z + .5f) * brushImage.devicePixelRatio();
        int cyan = 0;
        for (int y = -5; y <= 5; ++y)
            for (int x = -5; x <= 5; ++x) {
                const auto p = brushPixel.toPoint() + QPoint(x, y);
                if (!brushImage.rect().contains(p))
                    continue;
                const auto c = brushImage.pixelColor(p);
                cyan += c.green() > 170 && c.blue() > 170 && c.red() < c.green() * .8;
            }
        check(cyan > 0, "screen-space brush outline remains visible on far LOD");
        for (int tool : {0, 1, 5}) {
            editor.setTool(tool);
            QTest::mouseMove(&window, screen(5000.5f, 25, 3500.5f).toPoint(), 20);
            check(v->hit().valid, "all surface tools can acquire remote authoritative hits");
        }
        editor.setTool(-1);

        // At a practical editing distance the new curve must have a strong,
        // monotonic effect, while 0% is visually the same as disabling atmosphere.
        v->applyCamera({{"position", QJsonArray{0, 175, 200}}, {"yaw", 0}, {"pitch", -35}});
        editor.setEnvironment({{"enabled", true}, {"atmosphere", false}, {"haze", 0}});
        settle();
        const auto noAtmosphere = window.grabWindow();
        editor.setEnvironment({{"atmosphere", true}});
        settle();
        const auto zeroHaze = window.grabWindow();
        const auto sceneBeforeHaze = editor.scene();
        auto difference = [](const QImage &a, const QImage &b) {
            double sum = 0;
            int count = 0;
            for (int y = a.height() * 4 / 10; y < a.height() * 7 / 10; y += 8)
                for (int x = a.width() * 4 / 10; x < a.width() * 6 / 10; x += 8) {
                    const auto ca = a.pixelColor(x, y), cb = b.pixelColor(x, y);
                    sum += std::abs(ca.red() - cb.red()) + std::abs(ca.green() - cb.green()) +
                           std::abs(ca.blue() - cb.blue());
                    count += 3;
                }
            return sum / count;
        };
        check(difference(noAtmosphere, zeroHaze) < .1, "zero haze has no residual ground fog");
        editor.setEnvironment({{"haze", 50}});
        settle();
        const auto middleHaze = window.grabWindow();
        editor.setEnvironment({{"haze", 100}});
        settle();
        const auto highHaze = window.grabWindow();
        const double middleDifference = difference(middleHaze, zeroHaze),
                     highDifference = difference(highHaze, zeroHaze);
        std::cout << "Atmosphere pixel difference 50/100% " << middleDifference << "/" << highDifference
                  << std::endl;
        check(middleDifference > 1 && highDifference > 20 && highDifference > middleDifference * 3,
              "concentration produces visible monotonic near-distance response");
        check(editor.scene() == sceneBeforeHaze, "atmosphere edits do not rebuild geometry");
        check(zeroHaze.save("test-output/atmosphere-0.png") &&
                  middleHaze.save("test-output/atmosphere-50.png") &&
                  highHaze.save("test-output/atmosphere-100.png"),
              "capture atmosphere comparison");

        // A stable instance anchor at the map center, with rotated local scale axes.
        editor.setTool(-1);
        auto w = wb::World::create({16384, 42, -60, 24, 0, true});
        wb::TerrainInstance instance;
        instance.id = "gizmo-test";
        instance.name = "Gizmo test";
        instance.sourceName = "test.png";
        instance.width = instance.depth = 64;
        instance.x = instance.z = -32;
        instance.high = 40;
        instance.rotationY = 23;
        auto map = std::make_shared<wb::HeightmapData>();
        map->width = map->depth = 2;
        map->values = {0, 65535, 0, 65535};
        map->buildBounds();
        instance.image = map;
        w.heights.instances.push_back(instance);
        QString error;
        check(wb::saveProject(temp.filePath("gizmo.wbench"), w, error), "save gizmo fixture");
        check(editor.open(QUrl::fromLocalFile(temp.filePath("gizmo.wbench"))), "open gizmo fixture");
        settle();
        editor.setSelectedNode(instance.id);
        auto point = [](QVariant v) {
            const auto p = v.toMap();
            return QPointF(p["x"].toDouble(), p["y"].toDouble());
        };
        for (int height : {800, 500}) {
            window.resize(1280, height);
            v->setHeight(height);
            for (double distance : {50., 1000., 10000., 35000.}) {
                // Look directly at the stable anchor; logical pixel size must
                // remain constant at any viewing distance and viewport height.
                v->applyCamera(
                    {{"position", QJsonArray{0, 47 + distance * .573576436, distance * .819152044}},
                     {"yaw", 0},
                     {"pitch", -35}});
                for (int mode = 0; mode < 3; ++mode) {
                    v->setGizmoMode(mode);
                    const auto overlay = v->gizmoOverlay();
                    check(overlay["active"].toBool(), "gizmo visible from near to full 16K view");
                    const QPointF center(overlay["cx"].toDouble(), overlay["cy"].toDouble());
                    const auto axes = overlay["axes"].toList();
                    double radius = 0;
                    for (const auto &axis : axes)
                        for (const auto &p : axis.toMap()["points"].toList())
                            radius = std::max(radius, QLineF(center, point(p)).length());
                    check(radius > 70 && radius < 120,
                          "gizmo retains usable screen radius without world cap");
                    if (mode == 0) {
                        const auto xPoints = axes[0].toMap()["points"].toList();
                        check(std::abs(QLineF(point(xPoints[0]), point(xPoints[1])).length() - 90) < .1,
                              "screen-parallel axis is 90 logical pixels");
                    }
                    if (distance == 35000) {
                        const auto points = axes[0].toMap()["points"].toList();
                        const auto start =
                            mode == 1 ? point(points[12]) : center + (point(points.last()) - center) * .8;
                        v->forceActiveFocus();
                        QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier, start.toPoint());
                        check(v->gizmoDragging(), "distant translation/rotation/scale handle is pickable");
                        QTest::mouseMove(&window, (start + QPointF(10, -7)).toPoint(), 20);
                        check(!v->gizmoOverlay()["readout"].toString().isEmpty(),
                              "distant drag has feedback");
                        QTest::keyClick(&window, Qt::Key_Escape);
                        QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier,
                                            (start + QPointF(10, -7)).toPoint());
                        check(!v->gizmoDragging() && editor.world().heights.instances.front() == instance,
                              "cancel restores exact transform at long distance");
                    }
                }
            }
        }
        settle();
        // Real D3D11 verification of per-patch surface color SRBs, both with
        // and without the sky pass and after changing the source resource pack.
        editor.setTool(-1);
        editor.clearSelection();
        check(editor.createWorld(512, 42, 24, 0, -60, true, 384), "create rectangular color fixture");
        settle(); // New-world resource restore must finish before checking colors.
        v->applyCamera({{"position", QJsonArray{0, 500, 1}}, {"yaw", 0}, {"pitch", -89}});
        auto colorPack = [&](const QString &name, QColor color) {
            const auto path = temp.filePath(name + ".zip");
            QImage tile(32, 32, QImage::Format_RGBA8888);
            tile.fill(color);
            QByteArray png;
            QBuffer buffer(&png);
            check(buffer.open(QIODevice::WriteOnly) && tile.save(&buffer, "PNG"),
                  "create surface color fixture");
            QZipWriter zip(path);
            zip.addFile("assets/minecraft/textures/block/grass_block_top.png", png);
            zip.close();
            editor.importResource(QUrl::fromLocalFile(path), false);
            settle();
            const auto image = window.grabWindow();
            check(image.save("test-output/" + name + ".png"), "capture GPU surface color evidence");
            return image;
        };
        editor.setEnvironment({{"enabled", false}, {"atmosphere", false}});
        const auto redSurface = colorPack("surface-pack-red", QColor("#e03020"));
        editor.setEnvironment({{"enabled", true}, {"atmosphere", false}});
        const auto blueSurface = colorPack("surface-pack-blue-lit", QColor("#2040e0"));
        const auto colorPoint = screen(160.5f, 25, 40.5f) * redSurface.devicePixelRatio();
        check(!editor.previewContains(160, 40),
              "color pixel checks actual adaptive surface outside exact chunks");
        const auto red = redSurface.pixelColor(colorPoint.toPoint());
        const auto blue = blueSurface.pixelColor(colorPoint.toPoint());
        check(red.red() > red.blue() * 2 && blue.blue() > blue.red() * 2,
              "GPU surface color follows resource-pack top texture across sky and SRB changes");
        const auto redLitSurface = colorPack("surface-pack-red-lit", QColor("#e03020"));
        const auto redLit = redLitSurface.pixelColor(colorPoint.toPoint());
        check(redLit.red() > redLit.blue() * 2 && difference(redLitSurface, blueSurface) > 20,
              "same lit scene changes color with resources; a blue sky cannot satisfy the color test");
        check(editor.scene()->colorBytes > 0 && !editor.scene()->farTiles.empty(),
              "surface color pages have accounted residency");
        // A cutout must expose edited voxel geometry, not leave the continuous
        // grass plane covering it. Check actual D3D11 pixels over a shallow pit.
        v->applyCamera({{"position", QJsonArray{0, 70, 1}}, {"yaw", 0}, {"pitch", -89}});
        settle();
        const auto flatImage = window.grabWindow();
        QJsonArray holes;
        for (int z = -5; z <= 5; ++z)
            for (int x = -5; x <= 5; ++x)
                for (int y = 23; y <= 24; ++y)
                    holes.append(QJsonObject{{"position", QJsonArray{x, y, z}}, {"block", "minecraft:air"}});
        editor.executeTool("set_blocks",
                           {{"blocks", holes}, {"expected_revision", double(editor.revision())}});
        settle();
        const auto pitImage = window.grabWindow();
        const auto pitPixel = screen(.5f, 23, .5f) * pitImage.devicePixelRatio();
        const auto beforePit = flatImage.pixelColor(pitPixel.toPoint()),
                   afterPit = pitImage.pixelColor(pitPixel.toPoint());
        check(editor.world().block(0, 24, 0) == wb::Air && editor.previewContains(0, 0),
              "pit is in ready exact region");
        check(afterPit.green() > beforePit.green() + 12 && difference(flatImage, pitImage) > 1,
              "actual pit floor is visible; continuous terrain does not cover the opening");
        check(pitImage.save("test-output/default-terrain-pit.png"), "capture default terrain pit evidence");
        editor.undo();
        settle();
        check(difference(flatImage, window.grabWindow()) < 1, "undo restores rendered surface above pit");
        std::cout << "Renderer checks " << checks << std::endl;
    } catch (const std::exception &e) {
        std::cerr << "FAIL " << e.what() << std::endl;
        return 1;
    }
}
