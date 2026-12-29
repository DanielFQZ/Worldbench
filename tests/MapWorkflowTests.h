#pragma once
#include "OverlayProjectionTests.h"
#include "MapOverlayMesh.h"
#include "OverlayPolygon.h"
// Uses an isolated project. Never write to a file passed to --map-workflow.
static void runMapWorkflow(Editor &ed,QQuickWindow *window,const QString &fixture) {
    QTemporaryDir root;
    check(root.isValid(),"isolated directory");
    auto settle=[&]{
        check(QTest::qWaitFor([&]{return !ed.commandBusy() && !ed.meshBusy();},150000),"map job completed");
    };
    auto screenshot=[&](QString tag) {
        const auto dir=qEnvironmentVariable("WB_MAP_EVIDENCE");
        if(!dir.isEmpty()) {
            QTest::qWait(130);
            check(window->grabWindow().save(dir+"/"+tag+".png"),"save map evidence");
        }
    };
    auto *view=window->findChild<Viewport *>("voxelViewport");
    check(view,"scene viewport created");
    settle();
    if(!fixture.isEmpty()) {
        const auto file=root.filePath("legacy.wbench");
        check(QFile::copy(fixture,file),"archive copy");
        check(ed.open(QUrl::fromLocalFile(file)),"open old scene");settle();
        check(ed.world().width==8192 && ed.world().depth==8192,"8K retained");
        const auto count=ed.world().creation.volumes.size();
        const auto water=ed.world().creation.waterNodes.size();
        check(ed.copyProject(QUrl::fromLocalFile(root.path()),"Continents"),"convert legacy map");settle();
        screenshot("legacy8k");
        auto map=ed.mapLayout();
        map["outside"]="ocean";
        check(ed.updateMapLayout(map),"upgrade map metadata");settle();
        check(ed.save(),"round-trip converted map");
        const auto entry=ed.projectEntry();
        check(ed.open(QUrl::fromLocalFile(entry)),"open 8K copy");settle();
        check(ed.world().creation.volumes.size()==count && ed.world().creation.waterNodes.size()==water && ed.world().width==8192,"preserve PCG and extent");
        std::cout<<"8k volumes "<<count<<" water "<<ed.world().creation.waterNodes.size()<<std::endl;
        return;
    }
    auto *dialog=window->findChild<QObject*>("newWorldDialog");
    check(dialog && QMetaObject::invokeMethod(dialog,"open"),"open creation dialog");
    QTest::qWait(220);
    screenshot("create");
    check(dialog->property("sx").toInt()==1024 && dialog->property("sz").toInt()==1024,"2 by 2 default");
    QMetaObject::invokeMethod(dialog,"close");
    QTest::qWait(160);
    QVariantMap options{{"nx",2},{"nz",2},{"outside","void"},{"seed64","-9223372036854775808"}};
    check(ed.createPartitionProject(QUrl::fromLocalFile(root.path()),"Maps",128,128,55,24,10,options),"create project");
    settle();
    ed.setTool(-1);
    ed.setSelectedNode("terrain-foundation");
    check(ed.world().heights.flat && ed.crustThickness()==88,"flat crust");
    auto dragPlane=[&](QString id) {
        ed.setSelectedNode(id);
        view->setGizmoMode(0);
        window->requestActivate();
        check(QTest::qWaitForWindowActive(window),"activate map before dragging height handle");
        view->forceActiveFocus();
        const int frame=view->frameCounter()->load();
        view->update();
        check(QTest::qWaitFor([&] {
            return view->hasActiveFocus() && !ed.commandBusy() && !ed.assetBusy() && !ed.meshBusy() &&
                   view->frameCounter()->load()>frame &&
                   view->renderMetrics()->renderedMeshRevision.load()==ed.scene()->revision;
        },15000),"height handle ready on current frame");
        screenshot(id);
        // Grabbing a window pumps events, so read the actual handle after the capture.
        const auto overlay=view->gizmoOverlay();
        check(overlay["active"].toBool() && overlay["vertical"].toBool() &&
            overlay["axes"].toList().size()==1,"only Y handle is available");
        const auto pos=view->mapToScene({overlay["cx"].toDouble(),overlay["cy"].toDouble()}).toPoint();
        QTest::mouseMove(window,pos);
        QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,pos);
        if(!view->gizmoDragging()) {
            const auto current=view->gizmoOverlay();
            std::cerr<<"missed "<<id.toStdString()<<" active="<<window->isActive()
                     <<" focus="<<view->hasActiveFocus()<<" busy="<<ed.commandBusy()
                     <<" before="<<overlay["cx"].toDouble()<<","<<overlay["cy"].toDouble()
                     <<" after="<<current["cx"].toDouble()<<","<<current["cy"].toDouble()<<std::endl;
        }
        check(view->gizmoDragging(),"vertical handle picked");
        QTest::mouseMove(window,pos-QPoint(0,30),40);
        QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,pos-QPoint(0,30));
        settle();
    };
    dragPlane("terrain-foundation");
    check(ed.crustThickness()>88 && ed.seaLevel()==10,"move crust using handle");
    ed.undo();settle();check(ed.crustThickness()==88,"undo drag in one step");
    dragPlane("scene-sea");
    check(ed.seaLevel()>10 && ed.crustThickness()==88,"move sea using handle");
    ed.undo();settle();check(ed.seaLevel()==10,"undo sea drag in one step");
    ed.setSelectedNode("terrain-foundation");
    check(ed.setCrustThickness(98),"raise crust");settle();
    check(ed.world().height(0,0)==34 && ed.world().seaLevel==10,"crust level independent from sea");
    ed.undo();settle();check(ed.world().height(0,0)==24,"undo crust");
    ed.redo();settle();check(ed.world().height(0,0)==34,"redo crust");
    auto map=ed.mapLayout();
    auto regions=map["regions"].toList();
    check(regions.size()==4,"partition count");
    auto add=regions.front().toMap();
    add["id"]="negative";add["x"]=-192;add["z"]=-192;
    regions.append(add);map["regions"]=regions;
    check(ed.updateMapLayout(map),"add diagonal island");settle();
    check(ed.world().hasPartition(-192,-192) && !ed.world().hasPartition(-96,-96) &&
          ed.world().height(0,0)==34,"sparse negative coordinates");
    ed.undo();settle();check(!ed.world().hasPartition(-192,-192),"undo expansion");
    ed.redo();settle();
    const auto rev=ed.revision();
    auto spawn=QJsonObject{{"id","s"},{"kind","spawn"},{"name","start"},{"points",QJsonArray{QJsonValue(QJsonArray{0,0})}}};
    auto marks=ed.mapLayout();
    marks["markers"]=QJsonArray{spawn}.toVariantList();
    check(ed.updateMapLayout(marks) && ed.revision()==rev && !ed.meshBusy(),"add spawn without remeshing");
    ed.undo();check(ed.mapLayout()["markers"].toList().isEmpty(),"undo spawn");
    ed.redo();check(ed.mapLayout()["markers"].toList().size()==1,"redo spawn");
    spawn["points"]=QJsonArray{QJsonValue(QJsonArray{-96,-96})};
    marks["markers"]=QJsonArray{spawn}.toVariantList();
    check(!ed.updateMapLayout(marks) && ed.mapLayout()!=marks,"reject spawn over empty area");
    check(ed.save(),"save isolated project");
    const auto entry=ed.projectEntry();
    check(ed.open(QUrl::fromLocalFile(entry)),"reopen layout");settle();
    check(ed.mapLayout()["seed64"].toString()=="-9223372036854775808" && ed.world().hasPartition(-192,-192),"layout and seed survive reload");
    check(!window->findChild<QObject*>("mapWindow"),"map tools have no separate popup");
    auto named=[&](const QString &name){
        auto find=[&](auto &&self,QQuickItem *item)->QQuickItem*{
            if(item->objectName()==name)return item;
            for(auto child:item->childItems())if(auto match=self(self,child))return match;
            return nullptr;
        };
        return find(find,window->contentItem());
    };
    auto click=[&](const QString &name){
        auto item=named(name);
        check(item && item->isVisible(),"partition action visible");
        QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,item->mapToScene(item->boundingRect().center()).toPoint());
        QTest::qWait(80);
    };
    click("tool_partitions");
    check(QTest::qWaitFor([&]{return named("partitionMouse") && named("partitionDraw");},3000) &&
          ed.tool()==7,"partitions use the main scene");
    QTest::qWait(240);
    auto screen=[&](float x,float z){
        const auto p=(view->viewProjection()*QVector4D(x,35,z,1)).toVector3DAffine();
        return view->mapToScene({(1+p.x())*view->width()/2,(1-p.y())*view->height()/2}).toPoint();
    };
    QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,screen(-160,-160));
    check(QTest::qWaitFor([&]{return named("partitionHandle_1_0") && named("partitionAdd_0_1");},2500),"island has edge controls");
    screenshot("partitions");
    const auto edge=named("partitionHandle_1_0");
    const auto start=edge->mapToScene(edge->boundingRect().center()).toPoint();
    const auto end=screen(-96,-160);
    QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,start);
    QTest::mouseMove(window,end,40);
    QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,end);
    settle();
    check(ed.world().hasPartition(-97,-160) && !ed.world().hasPartition(-96,-160),"drag to grow by two chunks");
    ed.undo();settle();check(!ed.world().hasPartition(-97,-160),"undo resize");
    QTest::qWait(170);
    click("partitionAdd_0_1");settle();
    check(ed.world().hasPartition(-160,-100),"add neighboring partition from the scene");
    ed.undo();settle();
    auto drag=[&](QPoint a,QPoint b){
        QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,a);
        QTest::mouseMove(window,b,45);
        QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,b);
        settle();
    };
    const auto center=view->boundingRect().center();
    view->movePartitionCamera(center,center,0.7);
    QTest::qWait(120);
    check(named("partitionMap")->property("gridStep").toInt()%16==0,"grid keeps chunk alignment");
    click("partitionDraw");
    drag(screen(-110,-111),screen(-79,-79));
    check(ed.world().hasPartition(-112,-112) && ed.world().hasPartition(-81,-81) &&
          !ed.world().hasPartition(-80,-80),"drag new partition snaps to 16 after zoom");
    ed.undo();settle();
    check(!ed.world().hasPartition(-112,-112),"undo drag creation");
    click("partitionSelect");
    QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,screen(-160,-160));
    QTest::mouseClick(window,Qt::LeftButton,Qt::ShiftModifier,screen(-32,-32));
    drag(screen(-160,-160),screen(-176,-160));
    check(ed.world().hasPartition(-208,-160) && ed.world().hasPartition(-80,-32) &&
          !ed.world().hasPartition(-1,-32),"move both selected partitions by one chunk");
    ed.undo();settle();
    check(!ed.world().hasPartition(-208,-160) && ed.world().hasPartition(-1,-32),"undo multi move");
    click("returnFromPartitions");
    check(ed.tool()==-1 && !named("partitionMouse"),"exit inline tool");
    click("tool_markers");
    QTest::qWait(220);
    check(ed.tool()==8 && named("markerMouse") && named("markerPlacement_spawn"),"inline marker tool");
    auto dropMarker=[&](QString kind,int x,int z,bool coalesced=false){
        auto *card=named("markerPlacement_"+kind);
        check(card && card->isVisible() && card->isEnabled(),"marker card enabled");
        const QPoint start=card->mapToScene(card->boundingRect().center()).toPoint();
        const QPoint end=screen(x+.5f,z+.5f);
        if (coalesced) {
            QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,start);
            QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,end);
            settle();
        } else drag(start,end);
        QTest::qWait(100);
    };
    auto mapMarks=[&](){return ed.mapLayout()["markers"].toList();};
    auto lastPoints=[&](){return mapMarks().last().toMap()["points"].toList();};
    const auto initial=mapMarks();
    auto markerRev=ed.revision();
    dropMarker("spawn",-160,-160);
    check(mapMarks().size()==1 && mapMarks().first().toMap()["id"]=="s" &&
          lastPoints().first().toList()[0].toInt()<-128,"spawn drop moves unique beacon");
    ed.undo();settle();
    check(mapMarks()==initial,"undo spawn relocation");
    ed.redo();settle();
    const auto spawnMoved=mapMarks();
    dropMarker("region",-52,-52);
    auto addVertex=[&](int x,int z){
        QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,screen(x+.5f,z+.5f));
        QTest::qWait(60);
    };
    addVertex(40,-52);
    check(!named("markerCloseIcon"),"two points keep rectangle mode");
    addVertex(40,36);addVertex(-52,36);
    check(QTest::qWaitFor([&]{return named("markerCloseIcon") && named("markerCloseIcon")->isVisible();},2000),
          "three or more points show a closure hint at the first vertex");
    screenshot("marker-closure");
    check(mapMarks()==spawnMoved,"polygon draft does not change saved state");
    click("markerCloseIcon");
    check(!named("markerCloseIcon"),"closing hides the hint");
    check(mapMarks().size()==2 && lastPoints().size()==4 &&
          mapMarks().last().toMap()["protect"].toBool(),"close WorldGuard polygon by clicking first point");
    screenshot("markers");
    checkOverlayProjection(view,false);
    auto dragHandle=[&](QString name,int x,int z){
        auto *h=named(name);
        check(h && h->isVisible(),"marker handle displayed");
        drag(h->mapToScene(h->boundingRect().center()).toPoint(),screen(x+.5f,z+.5f));
        QTest::qWait(100);
    };
    const auto four=mapMarks();
    dragHandle("markerInsert_0",0,-30);
    check(lastPoints().size()==5,"insert polygon vertex from edge");
    const auto five=mapMarks();
    dragHandle("markerVertex_1",4,-20);
    check(lastPoints().size()==5 && mapMarks()!=five,"move one vertex");
    ed.undo();settle();check(mapMarks()==five,"undo vertex drag as one action");
    ed.undo();settle();check(mapMarks()==four,"undo vertex insertion");
    ed.undo();settle();check(mapMarks()==spawnMoved,"undo polygon");
    dropMarker("note",16,-32);
    check(mapMarks().size()==2 && mapMarks().last().toMap()["kind"]=="note","drop note");
    auto *heightField=named("markerIconHeight");
    const auto notePoint=lastPoints();
    check(heightField && heightField->isVisible() && heightField->property("value").toInt()==0,
          "legacy note height starts on surface");
    check(heightField->setProperty("value",18) && QMetaObject::invokeMethod(heightField,"valueModified"),
          "edit note height through tool panel");
    QTest::qWait(100);
    const auto notePreview=view->mapOverlayMesh(true);
    check(notePreview && notePreview->anchors.size()==1 && !notePreview->lines.empty() &&
          std::abs(notePreview->anchors.front().point.y()-53.f)<.1f &&
          !mapMarks().last().toMap().contains("iconHeight"),"note lift is a live preview above the same cell");
    click("markerApply");
    check(mapMarks().last().toMap()["iconHeight"].toInt()==18 && lastPoints()==notePoint,
          "note lift does not move its ground address");
    const auto topView=view->cameraState();
    view->applyCamera({{"position",QJsonArray{16.5,57,8.5}},{"yaw",0},{"pitch",-17}});
    screenshot("note-height");
    view->applyCamera(topView);
    click("markerDelete");
    check(mapMarks()==spawnMoved,"remove marker");
    for(const QString &kind:QStringList{"place","biome","fill"}){
        auto *markers=named("mapMarkers");
        check(markers && QTest::qWaitFor([&] {
            return !markers->property("editing").toBool() && !markers->property("busy").toBool();
        },2000),"previous marker edit closed");
        check(QTest::qWaitForWindowActive(window),"marker window active before drop");
        dropMarker(kind,-106,-106,kind=="biome");
        check(markers->property("drawing").toBool() &&
              markers->property("draft").value<QJSValue>().property("kind").toString()==kind,
              "correct marker card reached the scene gap");
        drag(screen(-106,-106),screen(-84,-84));
        QTest::qWait(100);
        check(mapMarks().size()==2 && mapMarks().last().toMap()["kind"]==kind &&
              lastPoints().size()==2,"rectangle from dragged marker in scene gap");
        ed.undo();settle();
    }
    check(mapMarks()==spawnMoved && ed.revision()==markerRev && !ed.meshBusy(),"markers do not force remesh");
    {
        auto marked=ed.mapLayout();
        auto list=marked["markers"].toList();
        list.append(QVariantMap{{"id","tint-a"},{"kind","biome"},{"name","grove"},
            {"biome","minecraft:cherry_grove"},
            {"points",QVariantList{QVariantList{0,0},QVariantList{15,15}}}});
        marked["markers"]=list;
        auto generated=ed.world().generated;
        check(ed.updateMapLayout(marked),"apply biome to visible columns");settle();
        check(ed.world().biomeAt(4,4)==34 && ed.world().generated==generated &&
              ed.revision()>markerRev,"visible marker updates mesh without rebuilding the material graph");
        ed.undo();settle();
        check(ed.world().markedBiomeAt(4,4)==wb::World::Unmarked,"undo biome display");
        ed.redo();settle();
        check(ed.world().biomeAt(4,4)==34,"redo biome display");
        ed.undo();settle();
    }
    // A ridge midway between two endpoints must bend the displayed outline
    // without adding vertices to the saved marker.
    const QVariantList edgeSamples{QVariantList{-30,0},QVariantList{30,0}};
    const auto flatPath=view->mapMarkerPath(edgeSamples,false,128);
    check(flatPath.size()>=2,"project flat edge");
    ed.setTool(0);ed.setRadius(10);ed.setStrength(4);
    ed.beginStroke();
    for(int i=0;i<6;++i) {
        const int h=ed.world().height(0,0);
        ed.stamp({true,0,h,0,{.5f,float(h+1),.5f},{0,1,0}},false);
    }
    ed.endStroke();settle();
    const int raised=ed.world().height(0,0);
    check(raised>34,"sculpt ridge under marker");
    const auto ridgePath=view->mapMarkerPath(edgeSamples,false,128);
    const auto peak=(view->viewProjection()*QVector4D(.5f,float(raised+1),.5f,1)).toVector3DAffine();
    const QPointF expected((1+peak.x())*view->width()/2,(1-peak.y())*view->height()/2);
    // The brush can create a flat plateau. Its projected crest may lie
    // anywhere on a coalesced horizontal segment.
    auto distanceToTrace=[&](const QVariantList &path) {
        double distance=1.e10;
        for(int i=1;i<path.size();++i){
            const auto a=path[i-1].toPointF(), ab=path[i].toPointF()-a;
            const double t=std::clamp(QPointF::dotProduct(expected-a,ab)/
                                       std::max(1.e-10,QPointF::dotProduct(ab,ab)),0.,1.);
            distance=std::min(distance,QLineF(expected,a+t*ab).length());
        }
        return distance;
    };
    check(distanceToTrace(flatPath)>1 && distanceToTrace(ridgePath)<1,
          "outline follows raised terrain between endpoints");
    {
        std::vector<QPointF> outline{{0,0},{4,0},{8,0},{8,2},{2,2},{2,8},{0,8},{0,0}};
        for (int i=0;i<2;++i) {
            double twice=0;
            for (const auto &tri:wb::triangulateOverlay(outline)) {
                const auto a=outline[tri[1]]-outline[tri[0]],b=outline[tri[2]]-outline[tri[0]];
                twice+=std::abs(a.x()*b.y()-a.y()*b.x());
            }
            check(std::abs(twice-56)<1.e-6,"concave fill excludes notch in either winding");
            std::reverse(outline.begin(),outline.end());
        }
        const auto before=view->cameraState();
        ed.setTool(8);
        auto layout=QJsonObject::fromVariantMap(ed.mapLayout());
        auto marks=layout["markers"].toArray();
        marks.append(QJsonObject{{"id","behind"},{"kind","region"},{"name","Valley"},{"regionId","valley"},
                                 {"points",QJsonArray{QJsonArray{-2,-22},QJsonArray{2,-18}}}});
        layout["markers"]=marks;
        check(ed.updateMapLayout(layout.toVariantMap()),"create region behind ridge");
        settle();
        auto look=[&](double y,double pitch) {
            view->applyCamera({{"position",QJsonArray{.5,y,20.5}},{"yaw",0},{"pitch",pitch}});
            const auto ndc=(view->viewProjection()*QVector4D(.5f,35.f,-19.5f,1)).toVector3DAffine();
            return QPointF((1+ndc.x())*view->width()/2,(1-ndc.y())*view->height()/2);
        };
        const auto low=look(36,-1.4);
        const auto batch=view->mapOverlayMesh(false);
        check(batch && !batch->lines.empty() && !batch->tint.texels.empty() && batch->lines.size()%2==0 &&
              batch->fills.size()%3==0,"closed region has depth-tested lines and scanline coverage");
        check(view->mapOverlayVisible({.5f,35.f,15.5f}) && !view->mapOverlayVisible({.5f,35.f,-19.5f}),
              "ridge masks far handles without hiding near ones");
        check(view->mapOverlayAt(low).isEmpty(),"cannot select a region through terrain");
        screenshot("markers-ridge");
        // Same eye and XZ, but the pin can clear the occluding ridge.
        const int lift=std::max(52,(raised-34)*4);
        look(36,qRadiansToDegrees(std::atan2(double(lift-1),40.)));
        QJsonObject pin{{"id","pin"},{"kind","note"},{"name","Valley pin"},
                        {"points",QJsonArray{QJsonValue(QJsonArray{0,-20})}},{"iconHeight",lift}};
        view->setMapOverlayDraft(pin.toVariantMap(),false);
        const auto tip=view->mapOverlayMesh(true);
        const auto controls=view->mapOverlayControls()["handles"].toList();
        check(tip && tip->anchors.size()==1 && tip->lines.size()>=2,"note has a depth tested stem");
        check(!view->mapOverlayVisible({.5f,35.f,-19.5f}),"ridge still hides pin base");
        check(view->mapOverlayVisible(tip->anchors[0].point),"lifted pin clears ridge");
        check(controls.size()==1,"raised note gets one handle");
        const auto ctrl=controls.front().toMap();
        const QPointF raisedPixel(ctrl["x"].toDouble(),ctrl["y"].toDouble());
        const auto same=view->mapMarkerDrag(raisedPixel,raisedPixel,0,-20,lift);
        check(same.size()==2 && same["x"].toInt()==0 && same["z"].toInt()==-20,
              "clicking raised marker does not move it to the occluder");
        bool foundPin=false;
        for(const auto &label:view->mapOverlayLabels()){
            const auto row=label.toMap();
            if(row["id"]=="pin" && QLineF(raisedPixel,{row["x"].toDouble(),row["y"].toDouble()}).length()<1)
                foundPin=true;
        }
        check(foundPin,"pin label and edit control use one elevated projection");
        view->setMapOverlayDraft({},false);
        const auto high=look(180,-74.6);
        const auto savedBatch=view->mapOverlayMesh(false);
        check(savedBatch && savedBatch->anchors.size()==batch->anchors.size(),"clearing pin preview restores saved anchors");
        look(175,-74.6);
        check(view->mapOverlayMesh(false)==savedBatch,"camera motion reuses world-space region geometry");
        look(180,-74.6);
        check(view->mapOverlayVisible({.5f,35.f,-19.5f}) && view->mapOverlayAt(high)=="behind",
              "revealed region is selectable at actual surface");
        screenshot("markers-above");
        ed.undo();settle();
        check(mapMarks()==spawnMoved && view->mapOverlayMesh(false)!=savedBatch,"undo invalidates cached markers");
        ed.setTool(0);
        view->applyCamera(before);
    }
    ed.undo();settle();
    check(view->mapMarkerPath(edgeSamples,false,128)==flatPath,"undo clears sampled ridge");
    ed.setTool(8);QTest::qWait(160);
    click("returnFromMarkers");
    check(ed.tool()==-1 && !named("markerMouse"),"leave inline marker tool");
    auto persisted=ed.mapLayout();
    auto withNote=spawnMoved;
    withNote.push_back(QVariantMap{{"id","raised-note"},{"name","Pit"},{"kind","note"},
                                  {"iconHeight",48},{"points",notePoint}});
    persisted["markers"]=withNote;
    check(ed.updateMapLayout(persisted),"add raised note for storage round trip");
    ed.undo();settle();
    check(mapMarks()==spawnMoved,"undo raised note");
    ed.redo();settle();
    check(mapMarks()==withNote && ed.save(),"save raised note and scene beacon");
    check(ed.createProjectScene("Second","",64,64,77,28,6,options),"second scene");
    const auto main=ed.activeSceneId();
    QString other;
    for(auto item:ed.projectScenes())if(!item.toMap()["active"].toBool())other=item.toMap()["id"].toString();
    check(!other.isEmpty(),"multiple scene cards");
    const int rounds=std::clamp(qEnvironmentVariableIntValue("WB_SWITCH_PAIRS"),6,250)*2;
    for(int i=0;i<rounds;++i) {
        const auto id=(i%2)?main:other;
        check(ed.openProjectScene(id),"request scene switch");
        check(QTest::qWaitFor([&]{return ed.activeSceneId()==id;},15000),"switch scene");
        settle();
        check(ed.world().height(0,0)==(i%2?34:28),"scene switch isolated");
        check((i%2)?mapMarks()==withNote:mapMarks().isEmpty(),"note height and spawn scoped to scene asset");
        check(!ed.canUndo(),"scene undo history isolated");
        std::cout<<"scene switch "<<i<<std::endl;
    }
    check(ed.editProjectScene(other,"default"),"set startup scene");
    check(ed.open(QUrl::fromLocalFile(entry)),"reopen default scene");settle();
    check(ed.activeSceneId()==other && ed.world().seaLevel==6,"remember startup scene");
}
