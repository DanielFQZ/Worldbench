#pragma once
#include "OverlayProjectionTests.h"
#include <QQmlComponent>
#include <QQmlContext>
#include "OverlayPolygon.h"
#include <QTemporaryDir>

static void polygonWorkflow(Editor &ed,QQuickWindow *window) {
    QTemporaryDir tmp;
    check(tmp.isValid(),"polygon temporary project");
    const auto evidence=qEnvironmentVariable("WB_MAP_EVIDENCE");
    auto *view=window->findChild<Viewport *>("voxelViewport");
    check(view,"scene for polygon gestures");
    window->requestActivate();
    check(QTest::qWaitForWindowActive(window),"focus polygon window");
    auto settle=[&] {
        const auto frame=view->frameCounter()->load();
        view->update();
        check(QTest::qWaitFor([&] {
            return !ed.commandBusy() && !ed.meshBusy() && !ed.assetBusy() &&
                   view->frameCounter()->load()>frame && view->renderMetrics()->renderedMeshRevision.load()==ed.scene()->revision;
        },30000),"polygon scene ready");
        QTest::qWait(100);
    };
    auto capture=[&](const QString &name) {
        const auto image=window->grabWindow().convertToFormat(QImage::Format_RGB32);
        check(!image.isNull(),"read polygon viewport");
        if(!evidence.isEmpty()) check(image.save(evidence+"/"+name+".png"),"save polygon evidence");
        return image;
    };
    auto project=[&](QVector3D p) {
        const auto ndc=(view->viewProjection()*QVector4D(p,1)).toVector3DAffine();
        return QPointF((ndc.x()+1)*.5*view->width(),(1-ndc.y())*.5*view->height());
    };
    // A concave L must leave its missing quadrant transparent.
    const std::vector<QPointF> ring{{0,0},{4,0},{4,1},{1,1},{1,4},{0,4}};
    double area=0;
    for(auto tri:wb::triangulateOverlay(ring)) {
        const auto a=ring[tri[1]]-ring[tri[0]],b=ring[tri[2]]-ring[tri[0]];
        area+=std::abs(a.x()*b.y()-a.y()*b.x())*.5;
    }
    check(area==7.,"concave polygon triangles have no outward fan");
    settle();
    const auto map=tmp.filePath("ridge.wbench");
    auto w=wb::World::create({192,22,-60,10,0,true,192});
    {
        wb::PcgVolume base;
        base.min={-105,-64,-28};base.max={38,320,58};
        base.polygon={{0,.36},{.32,.07},{.62,0},{1,.27},{.92,.89},{.7,1},{.21,.81}};
        const auto original=base.polygon;
        auto points=base.polygonPoints();
        points[4].rx()+=5;
        QString issue;
        check(base.setPolygon(points,issue),"drag one stable contour vertex");
        for(size_t k=0;k<original.size();++k)
            check((k==4 || base.polygon[k].x()==original[k].x()) && base.polygon[k].y()==original[k].y(),
                  "drag does not perturb distant feathered vertices");
    }
    // A small paint edit crosses page boundaries and excludes vegetation.
    // Its patch must have the same effect as a complete, uncached evaluation.
    {
        auto local=wb::World::create({256,44,-60,16,0,true,256});
        QString why;
        wb::PcgGraph global,patch,trees;
        global.id="global";global.surfaceMaterial=true;
        global.nodes={{"pigment","scene_quick",{}},{"mapped","color_blocks",{}},
                      {"out","output_surface",{{"block","minecraft:stone"}}}};
        global.connections={{"pigment","value","mapped","value"},{"mapped","value","out","t"}};
        patch.id="brick";patch.surfaceMaterial=true;
        patch.nodes={{"out","output_surface",{{"block","minecraft:stone_bricks"}}}};
        trees.id="trees";
        trees.nodes={{"scatter","output_scatter",{{"assetId","post"},{"spacing",8},{"density",1.}}}};
        wb::StructureAsset post;
        post.id="post";post.name="Post";post.category="open";
        post.width=post.depth=post.height=1;
        post.blocks.push_back({0,0,0,"minecraft:oak_log[axis=y]"});
        local.creation.assets={post};
        local.creation.graphs={global,patch,trees};
        wb::PcgVolume ground;
        ground.id="bed";ground.graphId="global";ground.scope="scene";
        ground.min={-128,-63,-128};ground.max={128,319,128};ground.transition=0;
        auto box=ground;
        box.id="square";box.graphId="brick";box.scope="polygon";box.excludeVegetation=true;
        box.min={-18,-63,-18};box.max={20,319,18};
        box.polygon={{0,0},{1,0},{1,1},{0,1}};
        auto grove=ground;
        grove.id="grove";grove.graphId="trees";
        local.creation.volumes={ground,box,grove};
        check(local.rebuildCreation(why) && local.generated->fields.quick && !local.generated->scatterPoints.empty(),
              "build quick colour and exclusion fixture");
        for(int step=0;step<10;++step) {
            auto saved=local.creation;
            const auto prior=local.generated;
            auto &v=local.creation.volumes[1];
            if(step==0)v.polygon[1].setX(.55);
            if(step==1){v.min.setX(12);v.max.setX(50);}
            if(step==2)v.enabled=false;
            if(step==3)v=box;
            if(step==4)v.polygon[2].setY(.7);
            if(step==5)v.max.setX(76); // Extend into a page that was never cached.
            if(step==6)v.priority=-1;
            if(step==7)v.foundation=true;
            if(step==8){v=box;local.creation.volumes[2].name="Renamed grove";}
            if(step==9)v.polygon[0].setX(.15);
            auto full=local;
            if(step==4) {
                check(!local.rebuildCreation(why,[](int percent,const QString &){return percent<70;},
                                             false,false,{},&saved) && local.generated==prior,
                      "cancelled paint never publishes partially restored pages");
                why.clear();
            }
            check(local.rebuildCreation(why,{},false,false,{},&saved) && full.rebuildCreation(why),
                  "evaluate local polygon and full scene");
            check(local.generated->fields.quick==prior->fields.quick,"volume edits keep the global catchment");
            if(step==8)
                check(local.generated->evaluatedSurfaceColumns==full.generated->evaluatedSurfaceColumns,
                      "changing another scene-wide volume falls back to all paint pages");
            else
                check(local.generated->paint.at(0)==prior->paint.at(0) &&
                      local.generated->evaluatedSurfaceColumns<full.generated->evaluatedSurfaceColumns/2,
                      "local polygon edits reuse untouched paint");
            if(step==1 || step==4)
                check(local.generated->paintPrefix==prior->paintPrefix &&
                      local.generated->reusedSurfaceLayers>0 && local.generated->evaluatedSurfaceColumns<4096,
                      "repeat edits reuse only the underlying material stack");
            if(step==5 || step==6 || step==7 || step==8)
                check(!local.generated->reusedSurfaceLayers,"expanded footprint, reorder or foundation invalidates stack");
            check(local.generated->scatterPoints==full.generated->scatterPoints &&
                  local.generated->cells==full.generated->cells && local.generated->paint.size()==full.generated->paint.size(),
                  "moved exclusion restores vegetation exactly");
            for(const auto &[key, tile]:local.generated->paint) {
                const auto &cold=full.generated->paint.at(key);
                check(tile->biomes==cold->biomes && tile->baseColors==cold->baseColors && tile->layers==cold->layers && tile->heads==cold->heads,
                      "restored page includes matching substrate, top and mapped colours");
            }
        }
        auto original=local.generated;
        local.heights.set(local.column(0,0),48);
        check(local.rebuildCreation(why,{},false,false,QRect(0,0,1,1)) &&
              !local.generated->paintPrefix && local.generated->fields.quick!=original->fields.quick &&
              local.generated->evaluatedSurfaceColumns>=65536,"ground edits still invalidate global drainage");
    }
    const int mode = qEnvironmentVariableIntValue("WB_POLYGON_RENDERER");
    // A flat default scene with no lighting or specular geometry does not
    // request ray effects. Keep reflectors away from the occlusion probes.
    if(mode) {
        w.environment.enabled=true;
        w.environment.clouds=false;
        w.environment.waterWaves=false;
        const auto lamp=w.intern({"minecraft:sea_lantern",{}});
        for(int x=-8;x<=8;++x) {
            w.setBlock(x,11,25,wb::Glass);
            w.setBlock(x,11,24,x==0?lamp:wb::Stone);
        }
        view->setScreenGI(true);
        view->setMotionBlur(false);
        view->setNavigationScale(false);
        view->setAntialiasing(false);
    }
    const auto plane=w;
    for(int z=-7;z<=7;++z)
        for(int x=-16;x<=16;++x)
            w.heights.set(w.column(x,z),45-std::abs(z)*4-std::max(0,std::abs(x)-9)*3);
    QString error;
    check(wb::saveProject(map,w,error) && ed.open(QUrl::fromLocalFile(map)),"open occlusion ridge");
    settle();
    ed.setTool(8);
    view->applyCamera({{"position",QJsonArray{0,42,73}},{"yaw",0},{"pitch",-18}});
    settle();
    auto layout=ed.mapLayout();
    auto waitRenderer=[&] {
        if (!mode) return;
        const auto stats=view->renderMetrics();
        const auto frames=view->frameCounter()->load();
        const bool present=QTest::qWaitFor([&]{
            view->update();
            return stats->sharedActive && !stats->sharedPending && !stats->rayPending &&
                   stats->rendererStatus.load()==mode+1 && view->frameCounter()->load()>frames+2 &&
                   stats->sharedToken.load()==stats->sharedOutputToken.load();
        },20000);
        std::cout<<"mode "<<mode<<" actual "<<stats->rendererStatus.load()<<" frame "<<stats->rayFrames.load()
                 <<" instances "<<stats->rayInstances.load()<<" triangles "<<stats->rayTriangles.load()<<std::endl;
        check(present,"requested polygon renderer is presenting the current mesh");
    };
    if (mode) { view->setRendererMode(mode); waitRenderer(); }
    const auto clean=capture("ridge-clear");
    const QVariantList points{QVariantList{-53,-53},QVariantList{53,-53},QVariantList{53,-14},QVariantList{-53,-14}};
    const QVariantMap region{{"name","Ridge"},{"id","ridge"},{"regionId","ridge"},{"kind","region"},{"points",points}};
    layout["markers"]=QVariantList{region};
    check(ed.updateMapLayout(layout),"place region behind ridge");
    settle();
    waitRenderer();
    auto marked=capture("ridge-marked");
    check(marked.size()==clean.size(),"stable occlusion camera");
    auto diff=[&](QVector3D p){
        const auto center=(view->mapToScene(project(p))*marked.devicePixelRatio()).toPoint();
        int different=0;
        for(int x=center.x()-6;x<=center.x()+6;++x)
            for(int y=center.y()-6;y<=center.y()+6;++y){
                check(marked.valid(x,y),"sample within image");
                auto a=marked.pixelColor(x,y),b=clean.pixelColor(x,y);
                different+=std::abs(a.red()-b.red())+std::abs(a.green()-b.green())+std::abs(a.blue()-b.blue())>15;
            }
        return different;
    };
    const auto back=QVector3D(0,11,-29), flank=QVector3D(37,11,-29);
    const int occluded=diff(back), visible=diff(flank);
    std::cout<<"ridge covered "<<occluded<<" exposed "<<visible<<" of 169 px"<<std::endl;
    check(visible>100 && occluded<10,"terrain depth hides only the occluded part of a marker");
    check(view->mapOverlayAt(project(back)).isEmpty() && view->mapOverlayAt(project(flank))=="ridge",
          "hidden area is not pickable through ridge");
    // The terrain here climbs 35 blocks in eight columns. Exercise the
    // draft table alongside the saved one. Every front-facing riser must
    // receive the same tint, even when its top is far above the corners.
    QVariantMap mountain{{"name","Mountain"},{"id","mountain"},{"kind","region"},
                         {"points",QVariantList{QVariantList{-22,-11},QVariantList{22,11}}}};
    view->setMapOverlayDraft(mountain,true);
    settle();
    waitRenderer();
    marked=capture("ridge-painted");
    int coverage=0;
    for(int z:{1,3,5,7}) coverage+=diff({.5f,float(44-z*4),float(z+1)});
    std::cout<<"tinted slope "<<coverage<<" of 676 px"<<std::endl;
    check(coverage>620 && diff(flank)>100 && diff({37,11,5})<10,
          "tint follows steep walls and respects both saved and active coverage");
    view->setMapOverlayDraft(mountain,false);
    settle();
    waitRenderer();
    marked=capture("ridge-unclosed");
    check(diff({.5f,32,4})<10 && diff(flank)>100,"opening the draft clears only its fill");
    view->setMapOverlayDraft({},false);
    ed.setTool(-1);
    for(bool material:{false,true}) {
        if(mode) {
            const auto path=tmp.filePath(material?"flat-a.wbench":"flat-b.wbench");
            check(wb::saveProject(path,plane,error) && ed.open(QUrl::fromLocalFile(path)),"polygon ray plane");
        } else check(ed.createWorld(192,11,10,0,-60,true),"polygon plane");
        settle();
        ed.setTool(-1);
        view->setGizmoMode(0);
        view->setRawInput(false);
        check(ed.createPcgGraph(material?"Paint":"Scatter",material),"polygon source");
        settle();
        const QString graph=ed.world().creation.graphs.back().id;
        view->applyCamera({{"position",QJsonArray{0,123,113}},{"yaw",0},{"pitch",-45}});
        settle();
        const QPointF middle(view->width()/2,view->height()/2);
        view->previewAsset(graph,middle.x(),middle.y());
        check(view->hasGhostBounds() && view->dropAsset(graph,middle.x(),middle.y()),"drag graph onto terrain");
        settle();
        check(ed.world().creation.volumes.size()==1,"one dropped volume");
        auto volume=[&]{return ed.world().creation.volumes.front();};
        const auto box=volume();
        check(ed.selectedNode()==box.id && box.polygon.empty(),"new placement is selected and rectangular");
        view->forceActiveFocus();
        auto handle=[&](const QString &kind,int index) {
            auto overlay=view->volumePolygonOverlay();
            for(auto row:overlay[kind].toList()) {
                auto item=row.toMap();
                if(item["index"].toInt()==index)
                    return view->mapToScene({item["x"].toDouble(),item["y"].toDouble()}).toPoint();
            }
            std::cerr<<kind.toStdString()<<" "<<index<<" missing: "
                     <<QJsonDocument(QJsonObject::fromVariantMap(overlay)).toJson().toStdString()<<std::endl;
            throw std::runtime_error("visible polygon handle");
        };
        auto drag=[&](QPoint at,QPoint delta) {
            const auto before=volume();
            const auto revision=ed.revision();
            const auto generated=ed.world().generated;
            QTest::mouseMove(window,at);
            QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,at);
            QTest::mouseMove(window,at+delta/2,25);
            QTest::mouseMove(window,at+delta,30);
            QTest::qWait(45);
            check(ed.revision()==revision && ed.world().generated==generated && !ed.commandBusy() && volume()==before,
                  "drag only changes preview");
            check(view->volumeForDisplay(ed.world().creation.volumes.front())!=before,"preview follows pointer");
            QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,at+delta);
            settle();
            check(ed.revision()==revision+1 && volume()!=before,"single committed volume change");
        };
        {
            const auto revision=ed.revision();
            const auto at=handle("handles",0);
            QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,at);
            QTest::mouseMove(window,at+QPoint(22,30),35);
            QTest::qWait(50);
            check(view->volumeForDisplay(ed.world().creation.volumes.front())!=box,"preview before Esc");
            QTest::keyClick(window,Qt::Key_Escape);
            QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,at+QPoint(22,30));
            settle();
            check(ed.revision()==revision && volume()==box &&
                  view->volumeForDisplay(ed.world().creation.volumes.front())==box,
                  "Esc cancels preview without committing");
        }
        checkOverlayProjection(view,true);
        drag(handle("inserts",0),{0,48});
        checkOverlayProjection(view,true);
        const auto concave=volume();
        check(concave.polygon.size()==5,"insert one point on edge");
        drag(handle("handles",1),{23,8});
        check(volume().polygon.size()==5 && volume().polygon!=concave.polygon,"move individual vertex");
        ed.undo();settle();
        check(volume()==concave,"undo one corner");
        ed.setSelectedNode(box.id);
        settle();
        const auto high=handle("heights",1);
        drag(high,{0,-38});
        const auto lifted=volume();
        check(lifted.max.y()>concave.max.y() && lifted.min==concave.min && lifted.polygon==concave.polygon,
              "drag cap vertically without changing outline");
        waitRenderer();
        capture(material?"polygon-paint":"polygon-scatter");
        drag(handle("heights",0),{0,30});
        check(volume().min.y()<lifted.min.y() && volume().max==lifted.max && volume().polygon==lifted.polygon,
              "drag lower plane independently");
        ed.undo();settle();
        check(volume()==lifted,"undo lower bound only");
        ed.setSelectedNode(box.id);
        settle();
        QTest::mouseClick(window,Qt::LeftButton,Qt::ShiftModifier,handle("handles",1));
        settle();
        check(volume().polygonPoints().size()==4,"remove a polygon vertex");
        ed.undo();settle();
        check(volume()==lifted,"restore removed vertex and cap");
        ed.setSelectedNode(box.id);
        settle();
        auto *reset=window->findChild<QQuickItem *>("resetVolumePolygon");
        check(reset && reset->isVisible(), "details offers rectangular reset");
        QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,reset->mapToScene(reset->boundingRect().center()).toPoint());
        settle();
        check(volume().polygon.empty() && volume().min==lifted.min && volume().max==lifted.max,"restore bounding rectangle");
        ed.undo();settle();
        check(volume()==lifted,"undo rectangle reset");
        ed.setSelectedNode(box.id);
        settle();
        drag(handle("heights",1),{0,260});
        check(volume().max.y()<ed.world().height(0,0) && view->volumePolygonOverlay()["handles"].toList().isEmpty(),
              "underground corners are not visible through terrain");
        drag(handle("heights",1),{0,-270});
        check(volume().max.y()>ed.world().height(0,0) && !view->volumePolygonOverlay()["handles"].toList().isEmpty(),
              "raise a buried cap from surface controls");
        ed.undo();settle();ed.undo();settle();
        check(volume()==lifted,"restore vertical interval");
        const auto path=tmp.filePath(material?"surface.wbench":"scatter.wbench");
        check(ed.save(QUrl::fromLocalFile(path)) && ed.open(QUrl::fromLocalFile(path)),"save and reopen edited shape");
        settle();
        check(ed.world().creation.volumes.size()==1 && volume()==lifted,"preserve polygon and height");
        if(material) {
            ed.setSelectedNode(lifted.id);
            settle();
            auto *bar=window->findChild<QQuickItem *>("sceneSurfaceLayer");
            check(bar && bar->isVisible(),"material layer controls in editor");
            auto *preset=bar->findChild<QQuickItem *>("surfacePreset");
            auto *apply=bar->findChild<QQuickItem *>("surfaceApply");
            check(preset && apply && preset->isVisible() && apply->isEnabled(),"active polygon preset controls");
            preset->setProperty("currentIndex",3);
            apply->forceActiveFocus();
            QTest::keyClick(window,Qt::Key_Space);
            settle();
            const auto brick=volume();
            check(brick.id==lifted.id && brick.polygon==lifted.polygon && brick.excludeVegetation &&
                  brick.graphId!=lifted.graphId,"keyboard applies brick preset without changing shape");
            check(ed.pcgPreview(brick.graphId,"@blocks",brick.id).startsWith("data:image/png") &&
                  ed.pcgPreview(brick.graphId,"@actual",brick.id).startsWith("data:image/png"),
                  "actual surface and block mapping previews");
            ed.undo();settle();
            check(volume()==lifted,"restore graph and outline with one undo");
            preset->setProperty("currentIndex",0);
            apply->forceActiveFocus();
            QTest::keyClick(window,Qt::Key_Space);
            settle();
            {
                const auto beforePalette=ed.world().creation;
                auto *engine=qmlEngine(window);
                check(engine,"graph editor engine");
                QQmlComponent page(engine,QUrl("qrc:/PcgGraphEditor.qml"));
                std::unique_ptr<QObject> owner(page.create(engine->rootContext()));
                auto *graph=qobject_cast<QQuickItem *>(owner.get());
                check(graph,"load real material graph");
                graph->setParentItem(window->contentItem());
                graph->setZ(10000);
                graph->setSize({std::min(930.,double(window->width())),double(window->height())});
                graph->setProperty("graphId",volume().graphId);
                graph->setProperty("selected","match");
                settle();
                auto *mappingButton=graph->findChild<QQuickItem *>("mappingCreate");
                check(mappingButton && mappingButton->isVisible() && mappingButton->isEnabled(),"save a node palette as an asset");
                check(!graph->findChild<QQuickItem *>("importWpPalette"),"script conversion belongs to the asset library");
                auto *palette=graph->findChild<QQuickItem *>("graphBlockPalette");
                auto *group=graph->findChild<QQuickItem *>("paletteGroupBox");
                auto *add=graph->findChild<QQuickItem *>("addCandidate");
                auto *picker=graph->findChild<QQuickItem *>("palettePicker");
                check(palette && group && add && picker && palette->isVisible() &&
                      palette->property("group").toInt()==5,"editable natural palette is visible");
                check(QMetaObject::invokeMethod(group,"activated",Q_ARG(int,9)),"choose grass and rock");
                settle();
                auto *weightEditor=graph->findChild<QQuickItem *>("candidateWeight");
                check(palette->property("effectiveRule").toInt()==9 && palette->property("landformAware").toBool() &&
                      !palette->property("excluded").toInt() && weightEditor,"grass and rock resolves a full natural group");
                palette->setProperty("selected",2);
                check(QMetaObject::invokeMethod(weightEditor,"valueEdited",Q_ARG(int,450),Q_ARG(bool,false)),
                      "edit the transition block weight");
                settle();
                check(palette->property("group").toInt()==6 && palette->property("rule").toInt()==9 &&
                      weightEditor->property("value").toInt()==450,"custom weight and rule reach the material graph");
                ed.undo();settle();ed.undo();settle();
                check(ed.world().creation==beforePalette,"undo both preset and weight change");
                check(QMetaObject::invokeMethod(group,"activated",Q_ARG(int,1)),"choose alpine palette");
                settle();
                check(ed.world().creation!=beforePalette && palette->property("group").toInt()==1,
                      "change block group in actual graph");
                add->forceActiveFocus();
                QTest::keyClick(window,Qt::Key_Space);
                auto *popup=picker->findChild<QObject *>("palettePickerPopup");
                check(popup && QTest::qWaitFor([&]{return popup->property("visible").toBool();},2000),
                      "keyboard opens the block catalog from palette");
                QTest::keyClick(window,Qt::Key_Escape);
                settle();
                check(QMetaObject::invokeMethod(group,"activated",Q_ARG(int,6)),"copy alpine group");
                settle();
                check(palette->property("group").toInt()==6 && palette->property("rule").toInt()==-1,
                      "selecting custom never grants artificial blocks");
                ed.undo();settle();
                check(QMetaObject::invokeMethod(group,"activated",Q_ARG(int,4)),"choose desert group");
                settle();
                auto *swatch=graph->findChild<QQuickItem *>("candidateColor");
                check(swatch && palette->property("effectiveRule").toInt()==4,"desert rule follows group");
                palette->setProperty("selected",11);
                swatch->setProperty("text","#111111");
                check(QMetaObject::invokeMethod(swatch,"editingFinished"),"commit gravel colour");
                settle();
                check(palette->property("group").toInt()==6 && palette->property("rule").toInt()==4,
                      "desert rule preserved after customising swatch");
                const auto desert=ed.world().creation;
                check(palette->property("inheritedRule").toBool() &&
                      QMetaObject::invokeMethod(palette,"add",Q_ARG(QVariant,QVariant("minecraft:oak_planks"))),
                      "add wood to inherited desert palette");
                settle();
                check(palette->property("implicitRule").toBool() && palette->property("excluded").toInt()==1,
                      "new wood excluded until explicit opt in");
                auto *ruleBox=graph->findChild<QQuickItem *>("habitatRuleBox");
                check(ruleBox && QMetaObject::invokeMethod(ruleBox,"activated",Q_ARG(int,2)),"choose same rule manually");
                settle();
                check(!palette->property("implicitRule").toBool(),"reselecting desert opts in");
                ed.undo();settle();ed.undo();settle();
                check(ed.world().creation==desert,"restore swatches and inherited rule");
                auto *reset=graph->findChild<QQuickItem *>("resetHabitatRule");
                check(reset && QMetaObject::invokeMethod(reset,"click"),"reset independent rule");
                settle();
                check(palette->property("effectiveRule").toInt()==0,"custom rule reset");
                ed.undo();settle();
                check(ed.world().creation==desert,"one undo restores the desert palette");
                ed.redo();settle();ed.undo();settle();
                graph->setVisible(false);
                ed.undo();settle();ed.undo();settle();
                ed.undo();settle();
                check(ed.world().creation==beforePalette,"undo palette without changing selected polygon");
                graph->setVisible(true);
                settle();
                const auto activeGraph=volume().graphId;
                const auto start=ed.world().creation.mappings.size();
                check(QMetaObject::invokeMethod(mappingButton,"click"),"open save mapping dialog");
                QTest::qWait(120);
                auto *dialog=graph->findChild<QObject *>("mappingCreateDialog");
                auto *mappingName=dialog ? dialog->findChild<QQuickItem *>("mappingName") : nullptr;
                auto *confirmMapping=dialog ? dialog->findChild<QQuickItem *>("mappingConfirm") : nullptr;
                check(mappingName && confirmMapping && confirmMapping->isVisible(),"name the shared palette");
                mappingName->setProperty("text","Cliff palette");
                check(QMetaObject::invokeMethod(confirmMapping,"click"),"save current palette to project assets");
                settle();
                check(ed.world().creation.mappings.size()==start+1,"created a native mapping");
                const auto mappingId=ed.world().creation.mappings.back().id;
                auto binding=[&]{
                    for(const auto &g:ed.world().creation.graphs)if(g.id==activeGraph)
                        for(const auto &n:g.nodes)if(n.id=="match")return n.parameters["mappingId"].toString();
                    return QString{};
                };
                check(binding()==mappingId && !palette->isVisible(),"node references the saved mapping");
                auto *unbind=graph->findChild<QQuickItem *>("mappingDetach");
                check(unbind && QMetaObject::invokeMethod(unbind,"click"),"detach to editable embedded table");
                settle();
                check(binding().isEmpty() && palette->isVisible(),"inline palette remains editable");
                check(!graph->findChild<QQuickItem *>("pcgParamLabel_preserveManual"),
                      "asset-only protection must not become a raw node parameter");
                // Exercise the actual shelf grab and canvas hit test. A direct
                // invocation of dropMapping does not test editor wiring or DPI.
                graph->setVisible(false);
                check(QMetaObject::invokeMethod(window,"openAsset",Q_ARG(QVariant,QVariant(activeGraph))),
                      "open material in the main tab");
                auto findVisible=[](auto &&self,QQuickItem *item,const QString &name)->QQuickItem * {
                    if(!item || !item->isVisible())return nullptr;
                    if(item->objectName()==name)return item;
                    for(auto *child:item->childItems())if(auto *hit=self(self,child,name))return hit;
                    return nullptr;
                };
                auto visible=[&](const QString &key){return findVisible(findVisible,window->contentItem(),key);};
                auto *shelf=visible("assetShelf");
                check(shelf,"asset shelf visible alongside graph");
                const bool expanded=shelf->property("expanded").toBool();
                shelf->setProperty("expanded",true);
                QTest::qWait(300);
                auto *search=visible("assetShelfSearch");
                check(search,"asset shelf search visible");
                search->setProperty("text","Cliff palette");
                const auto pointer="libraryPointer-"+mappingId;
                check(QTest::qWaitFor([&]{return visible(pointer) && visible("pcgNode_match");},3000),
                      "find palette card and colour-to-block node");
                auto *canvas=visible("pcgCanvas");
                check(canvas && QMetaObject::invokeMethod(canvas,"frame",Q_ARG(QVariant,QVariant(false))),
                      "frame active material");
                QTest::qWait(350);
                auto center=[](QQuickItem *item){return item->mapToScene(item->boundingRect().center()).toPoint();};
                const QPoint from=center(visible(pointer)),to=center(visible("pcgNode_match"));
                check(canvas->contains(canvas->mapFromScene(to)) && QLineF(from,to).length()>24,
                      "drag target inside the canvas");
                QTest::mouseMove(window,from);
                QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,from);
                for(int i=1;i<=12;++i)QTest::mouseMove(window,from+(to-from)*i/12,15);
                const bool grabbed=shelf->property("dragActive").toBool() && binding().isEmpty();
                if(!evidence.isEmpty())capture("mapping-mouse-drag");
                QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,to);
                check(grabbed && !shelf->property("dragActive").toBool(),"asset pointer grab and release");
                check(QTest::qWaitFor([&]{return binding()==mappingId && !ed.commandBusy();},4000),
                      "mouse release on a real canvas node binds the palette");
                if(!evidence.isEmpty())capture("mapping-mouse-bound");
                QTest::qWait(260);
                check(visible(pointer),"bound mapping remains in the library");
                QTest::mouseDClick(window,Qt::LeftButton,Qt::NoModifier,center(visible(pointer)));
                check(QTest::qWaitFor([&]{return visible("colorMappingEditor");},4000),
                      "double clicking the card opens its real workspace");
                search->setProperty("text","");
                shelf->setProperty("expanded",false);
                auto *mappingView=visible("colorMappingEditor");
                check(mappingView->property("assetId").toString()==mappingId,"opened the dragged mapping");
                auto mappingReady=[&] {
                    check(QTest::qWaitFor([&]{return !ed.commandBusy() && !ed.meshBusy() && !ed.assetBusy();},30000),
                          "settle mapping edit");
                    QTest::qWait(150);
                };
                mappingReady();
                auto *mappingColor=mappingView->findChild<QQuickItem *>("candidateColor");
                auto *mappingList=mappingView->findChild<QQuickItem *>("mappingRows");
                check(mappingColor && mappingColor->isVisible() && mappingList &&
                      mappingList->property("count").toInt()>1,"target colours and candidate block list");
                mappingColor->setProperty("text","#875421");
                check(QMetaObject::invokeMethod(mappingColor,"editingFinished"),"commit asset colour");
                mappingReady();
                check(ed.world().creation.mappings.back().parameters["candidates"].toArray()[0].toObject()["color"].toInt()==0x875421 &&
                      binding()==mappingId,"asset edit keeps the live link");
                auto *assetPalette=mappingView->findChild<QQuickItem *>("assetPalette");
                auto *patch=mappingView->findChild<QQuickItem *>("mappingMixtureSize");
                check(assetPalette && patch && QMetaObject::invokeMethod(assetPalette,"setMember",
                      Q_ARG(QVariant,QVariant(0)),Q_ARG(QVariant,QVariant("minecraft:tuff")),Q_ARG(QVariant,QVariant(1))),
                      "add a second block to a shared sample");
                mappingReady();
                check(patch->isVisible() && QMetaObject::invokeMethod(patch,"valueEdited",Q_ARG(int,14),Q_ARG(bool,false)),
                      "set shared mixture scale");
                mappingReady();
                check(ed.world().creation.mappings.back().parameters["candidates"].toArray()[0].toObject()["mixtureSize"].toInt()==14,
                      "commit a world-space material patch");
                auto *metric=visible("mappingMetric");
                check(metric && QMetaObject::invokeMethod(metric,"activated",Q_ARG(int,2)),
                      "select resource colours in the active editor");
                mappingReady();
                check(ed.world().creation.mappings.back().parameters["metric"].toInt()==2 &&
                      !mappingColor->isEnabled() && binding()==mappingId,"calibration preserves the shared binding");
                if(!evidence.isEmpty())capture("mapping-resource");
                ed.undo();mappingReady();
                check(mappingColor->isEnabled() && ed.world().creation.mappings.back().parameters["candidates"]
                      .toArray()[0].toObject()["color"].toInt()==0x875421,"undo restores hand-painted colour");
                auto *advanced=mappingView->findChild<QQuickItem *>("mappingAdvanced");
                check(advanced && QMetaObject::invokeMethod(advanced,"click"),"inspect blend options in the active asset");
                mappingReady();
                auto *blend=mappingView->findChild<QQuickItem *>("mapping_blend");
                auto *transition=mappingView->findChild<QQuickItem *>("mapping_patchSize");
                check(blend && transition && blend->isVisible() && QMetaObject::invokeMethod(blend,"valueEdited",
                      Q_ARG(int,375),Q_ARG(bool,false)),"change blend between swatches");
                mappingReady();
                check(transition->isEnabled() && QMetaObject::invokeMethod(transition,"valueEdited",
                      Q_ARG(int,32000),Q_ARG(bool,false)),"change transition size");
                mappingReady();
                const auto shared=ed.world().creation.mappings.back().parameters;
                check(shared["blend"].toDouble()==.375 && shared["patchSize"].toInt()==32 &&
                      shared["candidates"].toArray()[0].toObject()["mixtureSize"].toInt()==14,
                      "changing transitions preserves a swatch's internal patches");
                if(!evidence.isEmpty())capture("mapping-two-scales");
                for(int i=0;i<4;++i){ed.undo();mappingReady();}
                auto *down=mappingView->findChild<QQuickItem *>("mappingMoveDown");
                check(down && QMetaObject::invokeMethod(down,"click"),"change first match ordering");
                mappingReady();
                check(ed.world().creation.mappings.back().parameters["candidates"].toArray()[1].toObject()["color"].toInt()==0x875421,
                      "swatch moves with its block");
                mappingView->setSize({342,double(window->height())});
                mappingReady();
                check(mappingColor->width()>20 && mappingView->property("narrow").toBool(),"narrow mapping workspace");
                if(!evidence.isEmpty())capture("mapping-narrow");
                check(QMetaObject::invokeMethod(window,"closeTab",Q_ARG(QVariant,QVariant(mappingId))) &&
                      QMetaObject::invokeMethod(window,"closeTab",Q_ARG(QVariant,QVariant(activeGraph))),
                      "return to scene after editing the mapping");
                shelf->setProperty("expanded",expanded);
                QTest::qWait(270);
                settle();
                graph->setVisible(false);
                for(int i=0;i<5;++i){ed.undo();settle();}
                check(ed.world().creation==beforePalette,"undo creation, links, colour and order atomically");
            }
            auto *title=window->findChild<QQuickItem *>("mappingTitle");
            auto *save=window->findChild<QQuickItem *>("mappingSave");
            check(title && save && title->isVisible(),"mapping controls on active surface");
            const int graphs=ed.mappingGraphs().size();
            title->setProperty("text","Rock study");
            save->forceActiveFocus();
            QTest::keyClick(window,Qt::Key_Space);
            settle();
            check(ed.mappingGraphs().size()==graphs+1,"keyboard saves a project palette graph");
            auto *pick=window->findChild<QQuickItem *>("mappingView");
            check(pick && QMetaObject::invokeMethod(pick,"activated",Q_ARG(int,1)),"select albedo view");
            settle();
            check(ed.surfaceView()==1 && !ed.scene()->chunks.empty(),"albedo reaches 3D viewport");
            ed.setSurfaceView(2);settle();
            ed.setSurfaceView(0);settle();
            ed.undo();settle();
            ed.undo();settle();
            check(volume()==lifted,"mapping save and apply undo independently");
        }
    }
    if (!mode) {
        // A preset stores a small fallback box even when its scope is the
        // entire scene. A new graph must invalidate pages outside that box.
        check(ed.createWorld(512,11,10,0,-60,true,512),"whole-scene material fixture");
        settle();
        check(ed.creationEdit("surfacePreset",{{"preset","brick"},{"scope","scene"}}),
              "lay stone bricks across the scene");
        settle();
        const auto id=ed.world().creation.volumes.back().id;
        auto top=[&](int x,int z) {
            const auto &surface=ed.world();
            return surface.palette[surface.block(x,surface.height(x,z),z)].name;
        };
        const auto corner=top(-112,112);
        check(corner=="minecraft:stone_bricks" && !ed.world().generated->paint.empty(),"paint reaches outer pages");
        check(ed.creationEdit("surfacePreset",{{"preset","gravel"},{"id",id}}),"replace whole-scene output");
        settle();
        check(top(0,0)=="minecraft:gravel" && top(-112,112)=="minecraft:gravel" &&
              top(112,-112)=="minecraft:gravel","replace the centre and the outer pages immediately");
        ed.undo();settle();
        check(top(-112,112)==corner,"undo restores outer paint");
        ed.redo();settle();
        check(top(-112,112)=="minecraft:gravel","redo restores outer paint");
        // Exercise the scene inspector, using real mouse selection and the
        // same transaction as the stdio actions. No external project required.
        auto terrainWorld=wb::World::create({128,51,-60,12,0,true,128});
        wb::TerrainInstance ridge;
        ridge.id="hill";ridge.name="Hill";ridge.low=10;ridge.high=86;
        ridge.x=ridge.z=-64;ridge.width=127;ridge.depth=123;
        std::atomic_bool stop=false;
        check(wb::bakeTerrain(ridge,wb::terrainRecipe(ridge,5),error,stop,65,{},-60),"bake a ridge for tiling");
        terrainWorld.heights.instances.push_back(ridge);
        const auto path=tmp.filePath("tiles.wbench");
        check(wb::saveProject(path,terrainWorld,error) && ed.open(QUrl::fromLocalFile(path)),"open ridge for tiling");
        settle();
        ed.setSelectedNode("hill");
        settle();
        auto findTileItem=[&](auto &&self,QQuickItem *root,const QString &name)->QQuickItem* {
            if(!root->isVisible())return nullptr;
            if(root->objectName()==name)return root;
            for(auto child:root->childItems())if(auto item=self(self,child,name))return item;
            return nullptr;
        };
        auto clickTile=[&](const QString &name) {
            auto button=findTileItem(findTileItem,window->contentItem(),name);
            check(button && button->isEnabled(),"enabled terrain tile action");
            QTest::mouseClick(window,Qt::LeftButton,{},button->mapToScene(button->boundingRect().center()).toPoint());
            settle();
        };
        const auto left=ed.world().height(-2,0),right=ed.world().height(-1,0);
        capture("tile-before");
        clickTile("terrainSplit");
        auto tileCount=[&]{
            const auto &terrain=ed.world().heights.instances;
            return std::count_if(terrain.begin(),terrain.end(),[](const auto &t){return t.tile.group=="hill";});
        };
        check(tileCount()==2 && ed.world().height(-2,0)==left && ed.world().height(-1,0)==right,
              "split samples both sides of an odd extent without a seam");
        capture("tile-pair");
        ed.undo();settle();
        check(tileCount()==0,"undo whole split");
        ed.redo();settle();
        check(tileCount()==2,"redo whole split");
        const auto secondary=ed.world().heights.instances[1].id;
        ed.setSelectedNode(secondary);settle();
        clickTile("terrainTileEdit");
        check(window->property("activeId").toString()=="hill" && ed.terrainDetails()["id"]=="hill",
              "open the full terrain graph from a secondary tile");
        capture("tile-editor");
        check(QMetaObject::invokeMethod(window,"closeTab",Q_ARG(QVariant,QVariant("hill"))),"close common terrain graph");
        settle();
        ed.setSelectedNode(secondary);settle();
        clickTile("terrainMerge");
        check(tileCount()==0 && ed.terrainDetails()["width"].toInt()==127,"merge restores the full editable domain");
    }
}
