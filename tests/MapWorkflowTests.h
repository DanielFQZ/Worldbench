#pragma once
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
        QTest::qWait(120);
        const auto overlay=view->gizmoOverlay();
        check(overlay["active"].toBool() && overlay["vertical"].toBool() &&
            overlay["axes"].toList().size()==1,"only Y handle is available");
        screenshot(id);
        const auto pos=view->mapToScene({overlay["cx"].toDouble(),overlay["cy"].toDouble()}).toPoint();
        QTest::mouseMove(window,pos);
        QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,pos);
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
    auto *popup=window->findChild<QObject*>("mapWindow");
    check(popup,"map host exists");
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
          !popup->property("visible").toBool() && ed.tool()==7,"partitions use the main scene");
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
    auto *loader=popup->property("contentItem").value<QObject*>();
    check(loader && loader->property("item").value<QObject*>(),"marker tool created");
    screenshot("markers");
    check(QMetaObject::invokeMethod(loader->property("item").value<QObject*>(),"closeRequested"),"return signal");
    check(QTest::qWaitFor([&]{return !popup->property("visible").toBool();},1500),"return to scene");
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
        check(!ed.canUndo(),"scene undo history isolated");
        std::cout<<"scene switch "<<i<<std::endl;
    }
    check(ed.editProjectScene(other,"default"),"set startup scene");
    check(ed.open(QUrl::fromLocalFile(entry)),"reopen default scene");settle();
    check(ed.activeSceneId()==other && ed.world().seaLevel==6,"remember startup scene");
}