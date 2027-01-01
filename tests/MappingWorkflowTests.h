#pragma once
#include "core/BlockPalette.h"

// An independent pack keeps the desktop suite usable on hosts without Minecraft.
// The optional client pass exercises exactly the same QML with real top faces.
static QString mappingFixturePack(const QTemporaryDir &tmp) {
    const auto path=tmp.filePath("swatches.zip");
    QZipWriter zip(path);
    const QString base="assets/minecraft/";
    for(const auto &pair:QList<QPair<QString,QRgb>>{{"stone",0x777777},{"bricks",0xc34733},{"diamond_block",0x44dddf}}) {
        const auto &name=pair.first;
        QImage tile(16,16,QImage::Format_RGB32);
        tile.fill(pair.second);
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        tile.save(&buffer,"PNG");
        zip.addFile(base+"textures/block/"+name+".png",png);
        QJsonObject faces;
        for(auto side:{"up","down","north","south","east","west"})
            faces[side]=QJsonObject{{"texture","#all"},{"cullface",side}};
        QJsonObject cube{{"from",QJsonArray{0,0,0}},{"to",QJsonArray{16,16,16}},{"faces",faces}};
        QJsonObject model{{"textures",QJsonObject{{"all","minecraft:block/"+name}}},{"elements",QJsonArray{cube}}};
        QJsonObject state{{"variants",QJsonObject{{"",QJsonObject{{"model","minecraft:block/"+name}}}}}};
        zip.addFile(base+"models/block/"+name+".json",QJsonDocument(model).toJson());
        zip.addFile(base+"blockstates/"+name+".json",QJsonDocument(state).toJson());
    }
    zip.close();
    return path;
}

static void mappingWorkflow(Editor &ed,QQuickWindow *win) {
    QTemporaryDir tmp;
    check(tmp.isValid(),"mapping project root");
    const auto evidence=qEnvironmentVariable("WB_MAPPING_SHOTS");
    const auto client=qEnvironmentVariable("WB_REAL_PACK");
    const auto project=tmp.filePath("coast.wbench");
    const auto url=QUrl::fromLocalFile(project);
    auto idle=[&] {
        check(QTest::qWaitFor([&]{return !ed.mappingBusy() && !ed.commandBusy() && !ed.meshBusy();},45000),
              "settle mapping workflow");
        QTest::qWait(130);
    };
    auto shot=[&](QString tag) {
        if(evidence.isEmpty())return;
        QTest::qWait(150);
        check(win->grabWindow().save(evidence+"/"+tag+".png"),"save mapping evidence");
    };
    auto find=[](auto &&self,QQuickItem *item,const QString &name)->QQuickItem * {
        if(!item || !item->isVisible())return nullptr;
        if(item->objectName()==name)return item;
        for(auto *child:item->childItems())if(auto *hit=self(self,child,name))return hit;
        return nullptr;
    };
    auto visible=[&](const QString &key){return find(find,win->contentItem(),key);};
    auto control=[&](const QString &key) {
        if(!QTest::qWaitFor([&]{return visible(key)!=nullptr;},2500))shot("missing-"+key.section(':',0,0));
        auto *item=visible(key);
        check(item,qPrintable(key));
        return item;
    };
    auto click=[&](const QString &name,Qt::MouseButton button=Qt::LeftButton) {
        auto *item=control(name);
        const auto point=item->mapToScene(item->boundingRect().center()).toPoint();
        check(item->isEnabled() && win->contentItem()->contains(point),qPrintable("click "+name));
        QTest::mouseClick(win,button,Qt::NoModifier,point);
        QTest::qWait(120);
    };
    std::cout<<"DPR "<<win->devicePixelRatio()<<std::endl;
    win->resize(1396,850);
    idle();
    auto w=wb::World::create({128,22,-60,10,0,true,128});
    wb::TerrainInstance island;
    island.id="coast";island.name="潮间带";
    island.width=96;island.depth=96;island.x=-48;island.z=-48;island.feather=0;
    for(int c=-1;c<3;++c) {
        auto p=std::make_shared<wb::HeightmapData>();
        p->width=p->depth=32;
        for(int z=0;z<32;++z)for(int x=0;x<32;++x) {
            const auto color=QColor::fromHsv((x/4*38+20)%360,60+(z/8)*36,115+(z/4)*17);
            p->values.push_back(c<0?1000+z*30:color.rgb()>>(16-c*8)&255);
            if(c>=0)p->values.back()*=257;
        }
        if(c<0)island.image=p;
        else island.material[6+c]=p;
    }
    w.heights.instances={island};
    wb::PcgGraph graph;
    graph.id="rose";graph.name="红岩覆盖";graph.surfaceMaterial=true;
    graph.nodes={{"red","rgb_join",{{"a",1}}},{"mapping","color_blocks",{}},
                 {"out","output_surface",{{"block","minecraft:stone"}}}};
    graph.connections={{"red","value","mapping","value"},{"mapping","value","out","t"}};
    w.creation.graphs={graph};
    QString error;
    check(wb::saveProject(project,w,error),qPrintable("save terrain and graph "+error));
    check(ed.open(url),"open terrain and graph");
    idle();
    check(ed.creationEdit("createMapping",{{"name","海岸与红岩"}}),"new empty mapping");
    idle();
    const auto id=ed.world().creation.mappings.back().id;
    auto params=[&] {return wb::colorMapping(ed.world().creation,id)->parameters;};
    auto rows=[&] {return params()["candidates"].toArray();};
    check(rows().empty() && params()["metric"]==0,"new empty OKLab mapping");
    check(ed.creationEdit("bindMapping",{{"id",id},{"graphId","rose"},{"nodeId","mapping"}}),"bind pending table");
    idle();
    check(QMetaObject::invokeMethod(win,"openAsset",Q_ARG(QVariant,QVariant(id))),"open color mapping tab");
    idle();
    auto *page=control("colorMappingEditor");
    if(auto *shelf=visible("assetShelf"))shelf->setProperty("expanded",false);
    idle();
    shot("empty");
    click("mappingRows",Qt::RightButton);
    check(!visible("mappingContextDelete") || !visible("mappingContextDelete")->height(),"blank grid has no delete");
    click("mappingContextAdd");
    auto *dialog=page->findChild<QObject *>("mappingAddColorDialog");
    check(dialog && dialog->property("visible").toBool(),"open add-color dialog");
    dialog->setProperty("selectedColor",QColor("#286345"));
    check(QMetaObject::invokeMethod(dialog,"accept"),"confirm pending swatch");
    idle();
    check(rows().size()==1 && rows().first().toObject()["color"]==0x286345,"add one target color");
    click("mappingRow_0",Qt::RightButton);
    click("mappingContextDelete");
    idle();
    check(rows().empty(),"delete last swatch");
    auto collect=[&](QString kind) {
        click("mappingCollect");
        if(kind=="scene")click("mappingCollectScene");
        else {
            check(QTest::qWaitFor([&]{return !ed.mappingSourcesLoading();},10000),"source lookup");
            QTest::qWait(200);
            const auto list=ed.mappingSources();
            int index=-1;
            for(int i=0;i<list.size();++i)if(list[i].toMap()["kind"]==kind)index=i;
            if(index<0)qWarning()<<list<<ed.referenceAssets();
            shot("sources");
            check(index>=0,qPrintable("available source "+kind));
            click("mappingSource_"+QString::number(index));
        }
        idle();
        std::cout<<kind.toStdString()<<" "<<ed.mappingMessage().toStdString()<<" total "<<rows().size()<<std::endl;
    };
    collect("graph");
    check(rows().size()==1 && rows()[0].toObject()["color"]==0xff0000,"read upstream of an empty linked table");
    auto match=[&](const QString &action) {
        click("mappingAuto");
        const auto item="mappingAuto_"+action;
        auto *entry=control(item);
        check(!entry->property("description").toString().isEmpty(),"scope has a hover explanation");
        if(action=="building")shot("modes");
        click(item);
        idle();
        std::cout<<action.toStdString()<<" "<<ed.mappingMessage().toStdString()<<std::endl;
    };
    match("natural");
    check(ed.mappingMessage().contains("资源") && rows()[0].toObject()["block"]=="","no resource substitution");
    collect("terrain");
    const auto pending=rows();
    check(pending.size()>16 && pending.size()<=65,"merge terrain colors");
    ed.undo();idle();
    check(rows().size()==1,"one undo for asset scan");
    ed.redo();idle();
    check(rows()==pending,"one redo for asset scan");
    collect("terrain");
    check(rows()==pending,"repeat scan does not duplicate");
    collect("scene");
    check(rows().size()>=pending.size() && rows().size()<=256 && ed.mappingMessage().contains("采样"),"composite scan");
    for(const auto &row:rows())check(row.toObject()["block"]=="","pending targets stay empty");
    const auto all=rows();
    shot("pending");
    check(ed.startMappingJob(id,"collect",""),"start cancellable scene scan");
    ed.cancelMappingJob();idle();
    check(rows()==all && ed.mappingMessage().contains("取消"),"cancel without writing");
    // The queued completion must observe the revision at the start of the job.
    check(ed.startMappingJob(id,"natural",""),"queue a match before undo");
    ed.undo();idle();
    check(rows()==pending && ed.mappingMessage().contains("变化"),"reject stale job after revision change");
    ed.redo();idle();
    check(rows()==all,"restore after stale match");
    check(ed.startMappingJob(id,"natural",""),"start match before closing tab");
    check(QMetaObject::invokeMethod(win,"closeTab",Q_ARG(QVariant,QVariant(id))),"close working tab");
    idle();
    check(rows()==all && ed.mappingMessage().contains("取消"),"closed tab cancels the job");
    check(QMetaObject::invokeMethod(win,"openAsset",Q_ARG(QVariant,QVariant(id))),"reopen editing tab");
    idle();
    page=control("colorMappingEditor");
    ed.importResource(QUrl::fromLocalFile(client.isEmpty()?mappingFixturePack(tmp):client),false);
    idle();
    QTest::qWait(600);
    check(!ed.mappingThumbnail("minecraft:stone").isEmpty(),"sample active resource top face");
    auto pick=[&](const QString &button,const QString &block) {
        click(button);
        control("mappingAddPickerSearch")->setProperty("text",block);
        QTest::qWait(300);
        shot("picker");
        click("mappingAddPickerChoice_"+block);
        idle();
    };
    auto *sort=control("mappingSort");
    sort->setProperty("currentIndex",1);
    QTest::qWait(260);
    // Inspect the rendered button, including the area formerly covered by the check badge.
    auto checkSelection=[&](int row,const QString &name) {
        auto *item=control("mappingRow_"+QString::number(row));
        check(control("assetPalette")->property("current").toInt()==row,"inspector follows the outline");
        const auto frame=win->grabWindow();
        const double scale=double(frame.width())/win->width();
        const auto topLeft=item->mapToScene({0,0})*scale;
        const auto target=QColor::fromRgb(rows()[row].toObject()["color"].toInt());
        bool clear=true, outlined=false;
        for(int y=5;y<21;++y)for(int x=5;x<21;++x) {
            const auto p=(topLeft+QPointF(x,y)*scale).toPoint();
            if(!frame.valid(p) || frame.pixelColor(p).rgb()!=target.rgb())clear=false;
        }
        const auto edge=(topLeft+QPointF(0,item->height()/2)*scale).toPoint();
        for(int i=1;i<=qCeil(4*scale);++i) {
            const auto p=edge-QPoint(i,0);
            if(frame.valid(p) && frame.pixelColor(p).blue()>frame.pixelColor(p).red()+40)outlined=true;
        }
        check(clear && outlined,"selected swatch has a blue outline and an uninterrupted target color");
        if(!evidence.isEmpty()) {
            const auto area=QRectF(topLeft,item->size()*scale).adjusted(-4*scale,-4*scale,4*scale,4*scale).toAlignedRect();
            check(frame.copy(area).save(evidence+"/"+name+".png"),"save actual selected swatch");
        }
    };
    click("mappingRow_0");
    checkSelection(0,"selection-pending");
    if(!client.isEmpty()) {
        pick("mappingAssign_0","minecraft:oak_log");
        checkSelection(0,"selection-oak");
        shot("oak");
        check(rows()[0].toObject()["block"]=="minecraft:oak_log","assign via plus button");
        click("mappingBlockState");
        auto *axis=control("mappingAddPickerState_axis");
        const int x=axis->property("model").toStringList().indexOf("x");
        check(x>=0 && axis->setProperty("currentIndex",x) &&
              QMetaObject::invokeMethod(axis,"activated",Q_ARG(int,x)),"change axis to x");
        shot("state");
        click("mappingAddPickerApplyState");
        idle();
        check(rows()[0].toObject()["block"]=="minecraft:oak_log[axis=x]","state edits reach the exact row");
        auto *filter=control("mappingFilter");
        filter->setProperty("currentIndex",1);
        idle();
        check(control("mappingRows")->property("count").toInt()==all.size()-1,"filter after assigning a block");
        shot("filtered");
        click("mappingRow_1",Qt::RightButton);
        click("mappingContextDelete");
        idle();
        check(rows()[0].toObject()["block"]=="minecraft:oak_log[axis=x]" && rows()[1]==all[2],
              "delete pending after filtering leaves assigned row untouched");
        filter->setProperty("currentIndex",0);
        for(int i=0;i<3;++i){ed.undo();idle();}
        check(rows()==all,"picker, state and filtered deletion undo");
    }
    match("natural");
    const auto natural=rows();
    shot("natural");
    check(natural.size()==all.size(),"automatic match keeps row count");
    for(const auto &r:natural) {
        const auto block=r.toObject()["block"].toString();
        check(!block.isEmpty() && wb::naturalSurface(block,false) && r.toObject()["autoMapped"].toBool(),"natural scope");
    }
    ed.undo();idle();
    check(rows()==all,"one undo for whole automatic match");
    ed.redo();idle();
    check(rows()==natural,"redo natural");
    QTest::qWait(220);
    click("mappingRow_0");
    auto *palette=control("assetPalette");
    check(palette->property("current").toInt()==0 && rows()==natural,"view sort uses original row identity");
    checkSelection(0,"selection-natural");
    click("mappingRow_1");
    checkSelection(1,"selection-next");
    click("mappingRow_0");
    check(rows()==natural,"outline changes leave mapping rules unchanged");
    const QString extra=natural[0].toObject()["block"]=="minecraft:stone"?"minecraft:bricks":"minecraft:stone";
    pick("mappingMix",extra);
    check(rows()[0].toObject()["mixture"].toArray().size()==2,"add a mixture member via picker");
    check(QMetaObject::invokeMethod(palette,"setMember",Q_ARG(QVariant,QVariant(1)),
          Q_ARG(QVariant,QVariant(extra)),Q_ARG(QVariant,QVariant(3))),"change weight");
    idle();
    check(QMetaObject::invokeMethod(control("mappingMixtureSize"),"valueEdited",Q_ARG(int,14),Q_ARG(bool,false)),
          "apply patch scale");
    idle();
    auto manual=rows()[0].toObject();
    check(!manual.contains("autoMapped") && manual["mixtureSize"]==14 &&
          manual["mixture"].toArray()[1].toObject()["weight"]==3,"manual flag, scale and weight");
    match("building");
    check(rows()[0]==manual && rows()!=natural,"building scope keeps the manual mixture");
    const auto building=rows();
    shot("building");
    match("closest");
    check(rows()[0]==manual && ed.mappingMessage().contains("保留手调 1"),"unrestricted keeps manual setup");
    if(client.isEmpty())check(rows()!=building,"unrestricted includes additional full cubes");
    sort->setProperty("currentIndex",0);
    idle();
    shot("grid");
    const auto beforeFilter=rows();
    click("mappingPreserveManual");
    idle();
    check(params()["preserveManual"]==false,"allow automatic replacement");
    match("natural");
    check(rows()==natural,"unprotected manual rows can be rematched");
    ed.undo();idle();ed.undo();idle();
    check(rows()==beforeFilter && params()["preserveManual"].toBool(true),"restore mixture and protection");
    auto *filter=control("mappingFilter");
    filter->setProperty("currentIndex",1);
    idle();
    check(control("mappingRows")->property("count").toInt()==0 && rows()==beforeFilter,"waiting filter affects view only");
    filter->setProperty("currentIndex",0);
    sort->setProperty("currentIndex",1);
    idle();
    click("mappingRow_1",Qt::RightButton);
    shot("context");
    click("mappingContextDelete");
    idle();
    auto removed=beforeFilter;
    removed.removeAt(1);
    check(rows()==removed,"context deletes the correct rule");
    ed.undo();idle();
    check(rows()==beforeFilter,"undo row deletion");
    win->resize(640,620);idle();
    check(page->property("narrow").toBool() && control("mappingRows")->height()>60,"stacked narrow layout");
    shot("narrow");
    win->resize(1396,850);idle();
    check(ed.save(url),"save mapped scene");
    idle();
    check(ed.open(url),"reopen mapped scene");
    idle();
    check(wb::colorMapping(ed.world().creation,id) && rows()==beforeFilter,"mapping round trip");
    const auto *linked=wb::libraryGraph(ed.world().creation,"rose");
    check(linked && linked->nodes.at(1).parameters["mappingId"]==id &&
          linked->nodes.at(1).parameters["candidates"]==rows(),"linked graph observes latest rules after reload");
}
