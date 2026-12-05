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
    editor.setMcpEnabled(false);
}
