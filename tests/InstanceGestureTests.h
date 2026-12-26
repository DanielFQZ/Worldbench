#pragma once
#include <QSignalSpy>

static void runInstanceGestureChecks(Editor &editor, QQmlApplicationEngine &engine, QQuickWindow *window) {
    auto settle = [&] {
        check(QTest::qWaitFor([&] { return !editor.assetBusy() && !editor.meshBusy(); }, 30000), "instance scene settles");
        QTest::qWait(80);
    };
    settle();
    check(editor.createWorld(128, 1, 10, 0, -60, true), "instance gesture world");
    check(editor.createPcgGraph("拖动回归", false) && editor.addPcgVolume(), "PCG instance fixture");
    const auto volumeId = editor.world().creation.volumes.front().id;
    QStringList instanceIds;
    for (const auto &category : {QString("open"), QString("closed")}) {
        wb::StructureAsset a;
        a.id = "gesture-" + category; a.name = a.id; a.category = category;
        a.width = a.height = a.depth = 4;
        if(category=="closed"){
            for(int y=0;y<4;++y)for(int z=0;z<4;++z)for(int x=0;x<4;++x)if(x==0||x==3||y==0||y==3||z==0||z==3)a.blocks.push_back({x,y,z,"minecraft:stone"});
        }else for (int y = 0; y < 4; ++y) a.blocks.push_back({0, y, 0, "minecraft:stone"});
        check(editor.creationEdit("add", {{"kind", "assets"}, {"changes", a.toJson().toVariantMap()}}), "gesture structure fixture");
        check(editor.placeAssetInstance(a.id, 0, 12, 0), "gesture placed structure");
        instanceIds << editor.world().creation.presets.back().id;
    }
    auto parameterGraph=editor.world().creation.graphs.front().toJson();
    auto parameterNodes=parameterGraph["nodes"].toArray(); auto parameterNode=parameterNodes[0].toObject();
    parameterNode["type"]="parameter"; parameterNode["parameters"]=QJsonObject{{"name","amount"},{"default",1}};
    parameterNodes[0]=parameterNode; parameterGraph["nodes"]=parameterNodes;
    check(editor.creationEdit("graph",parameterGraph.toVariantMap()), "exposed parameter fixture");
    settle();
    QQmlComponent component(&engine, QUrl("qrc:/CreationDetails.qml"));
    auto *object = component.create(engine.rootContext());
    check(object, "actual creation details component loads");
    object->setParent(window);
    auto *panel = qobject_cast<QQuickItem *>(object);
    panel->setParentItem(window->contentItem()); panel->setZ(10000);
    panel->setWidth(400); panel->setHeight(720); panel->setX(20); panel->setY(60);
    std::function<QQuickItem *(QQuickItem *, const QString &)> find = [&](QQuickItem *p, const QString &name) -> QQuickItem * {
        if (p->objectName() == name) return p;
        for (auto *c : p->childItems()) if (auto *r = find(c, name)) return r;
        return nullptr;
    };
    editor.setMcpEnabled(true);
    StabilityBridge bridge(editor);
    QSignalSpy failures(&editor, &Editor::failure);
    auto drag = [&](const QString &id, const QString &field, bool cancel, int direction=1) {
        editor.setSelectedNode(id); settle();
        window->requestActivate(); check(QTest::qWaitForWindowActive(window), "instance gesture window active");
        QPointer<QQuickItem> control(find(panel, "creation_" + field));
        check(control && control->isVisible(), "instance numeric control visible");
        const auto before = editor.world().creation;
        const auto generated = editor.world().generated;
        const auto revision = editor.revision();
        const bool redo = editor.canRedo();
        const int originalValue=control->property("value").toInt();
        panel->setY(40);
        const auto screen=control->mapToScene({control->width()/2,control->height()/2});
        if(screen.y()>window->height()-80) panel->setY(panel->y()-(screen.y()-window->height()/2));
        const auto point = control->mapToScene({control->width() / 2, control->height() / 2}).toPoint();
        std::cout << "Numeric " << id.toStdString() << " " << field.toStdString() << " cancel=" << cancel << std::endl;
        QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, point);
        for (int dx : {6, 9}) QTest::mouseMove(window, point + QPoint(dx*direction, 0), 25);
        for (auto row : failures) std::cerr << row[0].toString().toStdString() << std::endl;
        check(failures.isEmpty(), "drag must not produce busy/validation popup");
        check(control && control->property("scrubbing").toBool(), "drag control survives value refresh");
        check(editor.revision() == revision && editor.world().generated == generated && editor.world().creation == before,
              "numeric drag defers authoritative edit and regeneration");
        check(editor.renderCreation() != before, "numeric drag previews transform or parameter");
        bridge.call("undo", {{"expected_revision", double(revision)}}, true);
        if (cancel) {
            // Background preview/UI refresh may move keyboard focus while the
            // MouseArea still owns the drag. Escape must cancel that transaction.
            if (field == "position_0") window->findChild<Viewport *>("voxelViewport")->forceActiveFocus();
            QTest::keyClick(window, Qt::Key_Escape);
            check(QTest::qWaitFor([&] { return control && !control->property("scrubbing").toBool(); }, 1000),
                  "Escape finishes scrub before mouse release even after focus changes");
        }
        QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, point + QPoint(9*direction, 0));
        settle();
        check(failures.isEmpty(), "release/cancel must not show popup");
        if (cancel) {
            check(editor.world().creation == before && editor.revision() == revision && editor.canRedo() == redo,
                  "Escape preserves authority revision and redo branch");
        } else {
            check(editor.world().creation != before && editor.revision() == revision + 1, "release commits once");
            const auto after = editor.world().creation;
            bridge.call("undo", {{"expected_revision", double(editor.revision())}});
            check(editor.world().creation == before, "one MCP undo restores entire GUI drag");
            bridge.call("redo", {{"expected_revision", double(editor.revision())}});
            check(editor.world().creation == after, "MCP redo restores entire GUI drag");
            bridge.call("undo", {{"expected_revision", double(editor.revision())}});
        }
        check(!editor.commandBusy(), "gesture releases transaction");
        check(control && control->property("value").toInt()==originalValue, "cancel/undo restores displayed numeric value");
    };
    for (const auto &field : {QString("min_0"), QString("min_1"), QString("min_2"), QString("max_0"), QString("max_1"), QString("max_2"), QString("rotation_0"), QString("rotation_1"), QString("rotation_2"), QString("transition"), QString("seed"), QString("override_amount")}) {
        drag(volumeId, field, false); drag(volumeId, field, true);
    }
    for (const auto &id : instanceIds)
        for (const auto &field : {QString("position_0"), QString("position_1"), QString("position_2"), QString("rotation_1"), QString("scale_0"), QString("scale_1"), QString("scale_2")}) {
            drag(id, field, false); drag(id, field, true);
        }
    check(editor.creationEdit("patch",{{"kind","presets"},{"id",instanceIds[0]},{"changes",QVariantMap{{"scale",QVariantList{2,2,2}}}}}), "mirror crossing fixture");
    drag(instanceIds[0],"scale_0",false,-1); drag(instanceIds[0],"scale_0",true,-1);
    editor.setSelectedNode(instanceIds[0]); settle(); panel->setY(40);
    auto *switchControl=find(panel,"creation_position_0");
    check(switchControl,"selection switch numeric control");
    const auto beforeSwitch=editor.world().creation;
    const auto switchRevision=editor.revision(); const bool switchRedo=editor.canRedo();
    const auto switchPoint=switchControl->mapToScene({switchControl->width()/2,switchControl->height()/2}).toPoint();
    QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,switchPoint);
    QTest::mouseMove(window,switchPoint+QPoint(9,0),25); QTest::qWait(30);
    check(editor.renderCreation()!=beforeSwitch,"selection switch starts with real preview");
    editor.setSelectedNode(instanceIds[1]);
    QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,switchPoint+QPoint(9,0)); settle();
    check(editor.world().creation==beforeSwitch && editor.renderCreation()==beforeSwitch &&
          editor.revision()==switchRevision && editor.canRedo()==switchRedo && !editor.commandBusy() && failures.isEmpty(),
          "changing selected instance cancels preview without history or errors");
    panel->setVisible(false); object->deleteLater(); QTest::qWait(100);
    auto *viewport=window->findChild<Viewport *>("voxelViewport");
    check(viewport,"actual gizmo viewport"); viewport->setRawInput(false); editor.setTool(-1);
    viewport->applyCamera({{"position",QJsonArray{95,85,125}},{"yaw",-37},{"pitch",-28}});
    for(const auto &id : QStringList{volumeId,instanceIds[0],instanceIds[1]}) for(int mode : {0,1,2}) {
        std::cout << "Gizmo " << id.toStdString() << " mode=" << mode << std::endl;
        editor.setSelectedNode(id); settle(); viewport->setGizmoMode(mode); viewport->forceActiveFocus();
        const auto before=editor.world().creation; const auto generated=editor.world().generated;
        const auto revision=editor.revision(); auto overlay=viewport->gizmoOverlay();
        check(overlay["active"].toBool(),"instance gizmo visible");
        QPoint point;
        if(mode==1) {
            QVariantList arc;
            for(auto axis : overlay["axes"].toList()) if(axis.toMap()["axis"].toInt()==1) arc=axis.toMap()["points"].toList();
            check(arc.size()>22,"Y rotation arc available");
            auto location=[&](int n){auto p=arc[n].toMap();return viewport->mapToScene({p["x"].toDouble(),p["y"].toDouble()}).toPoint();};
            point=location(2); QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,point);
            for(int n=4;n<=22;n+=2){point=location(n);QTest::mouseMove(window,point,12);}
        } else {
            QPointF from(overlay["cx"].toDouble(),overlay["cy"].toDouble()), delta(100,0);
            if(mode==0) for(auto axis : overlay["axes"].toList()) if(axis.toMap()["axis"].toInt()==0) {
                const auto points=axis.toMap()["points"].toList();
                const auto a=points.front().toMap(), b=points.back().toMap();
                const QPointF direction(b["x"].toDouble()-a["x"].toDouble(),b["y"].toDouble()-a["y"].toDouble());
                from+=direction*.8; delta=direction*.45;
            }
            point=viewport->mapToScene(from).toPoint();
            QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,point);
            check(viewport->gizmoDragging(),"native gizmo captures pointer");
            point+=delta.toPoint(); QTest::mouseMove(window,point,40);
        }
        QTest::qWait(50); // Native Windows mouse moves arrive asynchronously.
        check(viewport->gizmoDragging() && editor.renderCreation()!=before,"gizmo drag previews requested change");
        check(failures.isEmpty() && !editor.assetBusy() && editor.world().generated==generated && editor.revision()==revision,
              "gizmo drag has no popup or regeneration");
        QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,point); settle();
        check(failures.isEmpty() && editor.revision()==revision+1,"gizmo release commits once without popup");
        bridge.call("undo",{{"expected_revision",double(editor.revision())}});
        check(editor.world().creation==before,"one MCP undo restores gizmo gesture");
    }
    settle();
    editor.setSelectedNode(instanceIds[0]);
    editor.selectSceneNode(instanceIds[1], true);
    editor.selectSceneNode(volumeId, true);
    viewport->forceActiveFocus();
    const auto beforeClipboard = editor.world().creation;
    auto shortcut = [&](Qt::Key key) { QTest::keyClick(window, key, Qt::ControlModifier); };
    shortcut(Qt::Key_C);
    check(editor.world().creation == beforeClipboard, "copy does not change instances");
    viewport->setGizmoMode(0);
    const auto handle = viewport->gizmoOverlay();
    const auto start = viewport->mapToScene({handle["cx"].toDouble(), handle["cy"].toDouble()}).toPoint();
    const auto dest = start + QPoint(55, 0);
    QTest::mouseClick(window, Qt::LeftButton, Qt::AltModifier, start);
    check(editor.world().creation == beforeClipboard && !editor.commandBusy(), "Alt click leaves no duplicates");
    auto dragCopy = [&] {
        QTest::mousePress(window, Qt::LeftButton, Qt::AltModifier, start);
        QTest::mouseMove(window, dest, 40);
        check(QTest::qWaitFor([&]{ return !viewport->duplicateOffset().isNull(); }, 1500) &&
              editor.world().creation == beforeClipboard, "Alt drag previews without mutating originals");
    };
    dragCopy();
    check(QTest::qWaitFor([&]{ return viewport->renderMetrics()->previewCopies > 0; }, 2000),
          "Alt preview submits the model before release");
    QTest::keyClick(window, Qt::Key_Escape);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, dest);
    check(editor.world().creation == beforeClipboard && !editor.commandBusy(), "Escape cancels duplicate");
    dragCopy();
    const auto offset = viewport->duplicateOffset();
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, dest);
    check(editor.selectedNodes().size() == 3 && editor.world().creation.presets.size() == 4 &&
          editor.world().creation.presets.back().position == beforeClipboard.presets.back().position + offset &&
          editor.world().creation.volumes.back().min == beforeClipboard.volumes.back().min + offset,
          "mixed Alt drag copies the selection once with common displacement");
    editor.undo();
    check(editor.world().creation == beforeClipboard, "one undo removes entire Alt drag");
    viewport->forceActiveFocus();
    shortcut(Qt::Key_V);
    const auto pasted = editor.world().creation;
    check(pasted.presets.size() == beforeClipboard.presets.size() + 2 &&
          pasted.volumes.size() == beforeClipboard.volumes.size() + 1 &&
          editor.selectedNodes().size() == 3 && pasted.presets.back().assetId == beforeClipboard.presets.back().assetId &&
          pasted.presets.back().position == beforeClipboard.presets.back().position + QVector3D(1,0,1),
          "paste selected structures and PCG with fresh identities and common offset");
    shortcut(Qt::Key_X);
    check(editor.world().creation == beforeClipboard, "cut removes only the pasted group");
    shortcut(Qt::Key_V);
    check(editor.world().creation.presets.back().position == pasted.presets.back().position,
          "first paste after cut restores position");
    editor.undo();
    check(editor.world().creation == beforeClipboard, "paste undoes atomically");
    editor.undo();
    check(editor.world().creation == pasted, "cut undoes atomically");
    settle();
    editor.setSelectedNode(instanceIds[0]);
    editor.selectSceneNode(volumeId,true);
    viewport->setGizmoMode(0);
    viewport->forceActiveFocus();
    auto multi=viewport->gizmoOverlay();
    check(multi["active"].toBool(),"mixed selection has a move handle");
    const auto centerPoint=viewport->mapToScene({multi["cx"].toDouble(),multi["cy"].toDouble()}).toPoint();
    const auto dropPoint=centerPoint+QPoint(43,12);
    const auto snapshot=editor.world().creation;
    const auto version=editor.revision();
    for(bool cancel : {true,false}) {
        QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,centerPoint);
        QTest::mouseMove(window,dropPoint,25);
        check(QTest::qWaitFor([&]{return !viewport->groupMoveOffset().isNull();},2000) &&
              editor.world().creation==snapshot && editor.revision()==version,
              "group drag only previews the shared offset");
        const auto delta=viewport->groupMoveOffset();
        if(cancel)QTest::keyClick(window,Qt::Key_Escape);
        QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,dropPoint);
        settle();
        if(cancel) {
            check(editor.world().creation==snapshot && !editor.commandBusy(),"escape cancels group move");
            continue;
        }
        const auto moved=editor.world().creation;
        check(moved.presets.front().position==snapshot.presets.front().position+delta &&
              moved.volumes.front().min==snapshot.volumes.front().min+delta &&
              moved.presets[1].position==snapshot.presets[1].position && editor.revision()==version+1,
              "one mixed move preserves relative position and unselected objects");
        editor.undo();settle();
        check(editor.world().creation==snapshot,"single undo restores group");
        editor.redo();settle();
        check(editor.world().creation==moved,"single redo restores group move");
    }
    // Keep the pick target clear of the terrain, the two structures at the
    // origin and the pasted volume one block away. Select a different object
    // first so that the badge must pass normal occlusion checks.
    check(editor.creationEdit("patch",{{"kind","volumes"},{"id",volumeId},
          {"changes",QVariantMap{{"min",QVariantList{-57,-6,-31}},{"max",QVariantList{7,58,33}}}}}),
          "isolate the test badge above the surface");
    settle();
    editor.setSelectedNode(instanceIds[1]);
    settle();
    const auto badgePoint=[&](const QString &target){
        for(const auto &row:viewport->markerSnapshot()) {
            const auto marker=row.toMap();
            if(marker["id"]==target)
                return viewport->mapToScene({marker["x"].toDouble(),marker["y"].toDouble()}).toPoint();
        }
        return QPoint(-1,-1);
    };
    const auto badge=badgePoint(volumeId);
    check(badge.x()>=0,"unselected volume badge visible");
    QTest::mouseClick(window,Qt::LeftButton,Qt::ShiftModifier,badge);
    if(editor.selectedNodes()!=QStringList{instanceIds[1],volumeId})
        qWarning()<<"Shift click"<<badge<<volumeId<<"selected"<<editor.selectedNodes()<<viewport->markerSnapshot();
    check(editor.selectedNodes()==QStringList{instanceIds[1],volumeId},"Shift badge adds instance in viewport");
    QTest::mouseClick(window,Qt::LeftButton,Qt::ShiftModifier,badge);
    check(editor.selectedNodes()==QStringList{instanceIds[1]},"Shift badge toggles only one instance");
    QTest::mouseClick(window,Qt::LeftButton,Qt::ShiftModifier,badge);
    const auto menuSelection=editor.selectedNodes();
    QSignalSpy requests(viewport,&Viewport::instanceMenuRequested);
    QTest::mouseClick(window,Qt::RightButton,Qt::NoModifier,badge);
    auto *menu=window->findChild<QObject*>("outlineMenu");
    check(requests.size()==1 && menu && QTest::qWaitFor([&]{return menu->property("opened").toBool();},2000) &&
          menu->property("fromViewport").toBool() && menu->property("target")==volumeId &&
          editor.selectedNodes()==menuSelection,"viewport menu retains selection and hit identity");
    auto *locate=find(window->contentItem(),"viewportLocateOutline");
    check(locate && locate->isVisible() && locate->isEnabled(),"viewport locate action present");
    if(qEnvironmentVariableIsSet("WB_CHROME_EVIDENCE"))
        window->grabWindow().save(qEnvironmentVariable("WB_CHROME_EVIDENCE")+"/viewport-menu.png");
    QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,locate->mapToScene(locate->boundingRect().center()).toPoint());
    auto *list=window->findChild<QQuickItem*>("sceneNodeList");
    check(list && QTest::qWaitFor([&]{return list->property("locatedId")==volumeId;},1800) &&
          editor.selectedNodes()==menuSelection,"locate in outliner highlights the clicked row");
    QTest::mousePress(window,Qt::RightButton,Qt::NoModifier,badge);
    QTest::mouseMove(window,badge+QPoint(49,5),35);
    QTest::mouseRelease(window,Qt::RightButton,Qt::NoModifier,badge+QPoint(49,5));
    check(requests.size()==1,"look gesture never opens an instance menu");
    QTemporaryDir terrainDir;
    QImage hill(32,32,QImage::Format_Grayscale16);
    hill.fill(Qt::white);
    const auto file=terrainDir.filePath("group-hill.png");
    check(terrainDir.isValid() && hill.save(file),"write group terrain fixture");
    editor.importHeightmap(QUrl::fromLocalFile(file));
    settle();
    check(editor.world().heights.instances.size()==1,"import group terrain");
    const auto hillBefore=editor.world().heights.instances.front();
    const auto groupBefore=editor.world().creation;
    viewport->setGizmoMode(1);
    check(editor.selectSceneNodes({instanceIds[0], volumeId, hillBefore.id}) &&
          viewport->gizmoMode()==0 && editor.beginInstanceGroupMove(),"terrain group enters translation mode");
    const auto terrainRevision=editor.revision();
    const QVector3D shift(8,2,-5);
    editor.previewInstanceGroupMove(shift);
    editor.endInstanceGroupMove(false);
    settle();
    const auto hillAfter=editor.world().heights.instances.front();
    const auto groupAfter=editor.world().creation;
    check(editor.revision()==terrainRevision+1 && hillAfter.x==hillBefore.x+8 &&
          hillAfter.y==hillBefore.y+2 && hillAfter.z==hillBefore.z-5 &&
          groupAfter.presets[0].position==groupBefore.presets[0].position+shift &&
          groupAfter.volumes.front().min==groupBefore.volumes.front().min+shift &&
          groupAfter.volumes.front().max==groupBefore.volumes.front().max+shift &&
          groupAfter.presets[1].position==groupBefore.presets[1].position,"terrain, structure and PCG translate together");
    editor.undo();settle();
    check(editor.world().heights.instances.front()==hillBefore && editor.world().creation==groupBefore,
          "terrain group undo is atomic");
    editor.redo();settle();
    check(editor.world().heights.instances.front()==hillAfter && editor.world().creation==groupAfter,
          "terrain group redo is atomic");
    editor.setMcpEnabled(false);
}
