#pragma once
#include <QSignalSpy>

// Verify pixels rendered by the viewport itself. Overlay icons and the handle
// can follow the pointer even if the scene geometry is completely stationary.
static void checkLargeInstancePreview(Editor &editor, Viewport *view, QQuickWindow *window, QQuickItem *list) {
    QTemporaryDir files;
    wb::WorldOptions options;
    options.width = options.depth = 256;
    options.flat = true;
    options.baseHeight = 10;
    options.seaLevel = -60;
    auto world = wb::World::create(options);
    world.environment.enabled = false;
    wb::StructureAsset pillar;
    pillar.id = pillar.name = "probe-pillar";
    pillar.category = "open";
    pillar.width = pillar.depth = 4;
    pillar.height = 10;
    for (int y = 0; y < pillar.height; ++y)
        for (int z = 0; z < pillar.depth; ++z)
            for (int x = 0; x < pillar.width; ++x)
                pillar.blocks.push_back({x,y,z,"minecraft:stone"});
    world.creation.assets.push_back(pillar);
    wb::PcgGraph graph;
    graph.id = graph.name = "probe-graph";
    graph.nodes = {{"out","output_scatter",{{"assetId",pillar.id},{"spacing",8},{"density",1}}}};
    world.creation.graphs.push_back(graph);
    wb::PcgVolume volume;
    volume.id = volume.name = "probe-volume";
    volume.graphId = graph.id;
    volume.min = {-20,0,-48};
    volume.max = {20,44,-20};
    world.creation.volumes.push_back(volume);
    auto image = std::make_shared<wb::HeightmapData>();
    image->width = image->depth = 16;
    image->values.assign(256,65535);
    image->buildBounds();
    wb::TerrainInstance terrain;
    terrain.id = terrain.name = "probe-hill";
    terrain.image = image;
    terrain.x = 23;
    terrain.z = -24;
    terrain.width = terrain.depth = 16;
    terrain.low = 10;
    terrain.high = 22;
    terrain.feather = 0;
    world.heights.instances.push_back(terrain);
    QStringList ids{volume.id,terrain.id};
    auto place = [&](int x, int z, bool selected = true) {
        wb::AssetPreset p;
        p.id = p.name = QString("probe-%1-%2").arg(x).arg(z);
        p.position = QVector3D(x,11,z);
        p.assetId = pillar.id;
        world.creation.presets.push_back(p);
        if (selected) ids << p.id;
    };
    place(-6,23,false);
    for (int n = 0; n < 256; ++n) place(-100 + n%32*6,-114 + n/32*6);
    place(-18,8);
    place(3,8);
    const auto path = files.filePath("mixed.wbench");
    QString error;
    check(files.isValid() && world.rebuildCreation(error) && wb::saveProject(path,world,error),
          "write a project with a large mixed selection");
    QSignalSpy failures(&editor,&Editor::failure);
    const auto metrics = view->renderMetrics();
    auto settle = [&] {
        check(QTest::qWaitFor([&] {
            return !editor.assetBusy() && !editor.meshBusy() && !metrics->uploadPending.load() &&
                   metrics->renderedMeshRevision.load() == editor.scene()->revision;
        },30000), "mixed preview mesh reaches the viewport");
        check(failures.isEmpty() && !view->uploadFailed(), "mixed preview has no error banner or upload failure");
    };
    check(editor.open(QUrl::fromLocalFile(path)), "open mixed selection project");
    settle();
    check(!editor.world().generated->scatterPoints.empty(), "mixed preview fixture includes generated geometry");
    editor.setTool(-1);
    view->setGizmoMode(0);
    view->setShowInstanceIcons(false);
    view->setMotionBlur(false);
    view->setScreenGI(false);
    view->setBlockGrid(false);
    view->setNavigationScale(false);
    view->setSnapEnabled(false);
    view->applyCamera({{"position",QJsonArray{0,45,62}},{"yaw",0},{"pitch",-27}});
    auto capture = [&](const QString &name) {
        auto grab = view->grabToImage();
        check(grab && QTest::qWaitFor([&] { return !grab->image().isNull(); }), "capture mixed preview pixels");
        auto frame = grab->image().convertToFormat(QImage::Format_RGB32);
        if (qEnvironmentVariableIsSet("WB_CHROME_EVIDENCE"))
            frame.save(qEnvironmentVariable("WB_CHROME_EVIDENCE") + "/mixed-" + name + ".png");
        return frame;
    };
    auto sample = [&](const QImage &frame, QVector3D position) {
        const auto clip = (view->viewProjection()*QVector4D(position,1)).toVector3DAffine();
        const int px = qRound((1+clip.x())*frame.width()/2);
        const int py = qRound((1-clip.y())*frame.height()/2);
        check(frame.rect().contains(QRect(px-2,py-2,5,5)), "pillar probe lies inside viewport");
        QVector3D rgb;
        for (int y = py-2; y <= py+2; ++y)
            for (int x = px-2; x <= px+2; ++x) {
                const auto color = frame.pixel(x,y);
                rgb += QVector3D(qRed(color),qGreen(color),qBlue(color));
            }
        return rgb/25;
    };
    const auto initial = editor.world().creation;
    const auto hill = editor.world().heights.instances.front();
    auto moved = [&](int dx) {
        auto expected = initial;
        const QVector3D offset(dx,0,0);
        for (auto &p : expected.presets)
            if (p.id != initial.presets.front().id) p.position += offset;
        expected.volumes.front().min += offset;
        expected.volumes.front().max += offset;
        auto movedHill = hill;
        movedHill.x += dx;
        return editor.world().creation == expected && editor.world().heights.instances.front() == movedHill;
    };
    check(editor.selectSceneNodes(ids), "select ungrouped mixed instances");
    QImage ungrouped;
    for (bool grouped : {false,true}) {
        if (grouped) {
            const QString folder = "outline-group-mixed";
            editor.setSelectedNode({});
            check(editor.setOutlineGroups({QVariantMap{{"id",folder},{"name","Mixed"},{"members",ids}}}) &&
                  QMetaObject::invokeMethod(list,"refreshNodes") &&
                  QMetaObject::invokeMethod(list,"selectRow",Q_ARG(QVariant,folder),Q_ARG(QVariant,0)),
                  "select the mixed group in the actual outliner");
        }
        settle();
        check(editor.selectedNodes() == ids, "select every mixed instance in order");
        view->forceActiveFocus();
        const auto before = capture(grouped ? "group-before" : "selection-before");
        const auto gizmo = view->gizmoOverlay();
        check(gizmo["active"].toBool() && gizmo["length"].toDouble() > 0, "large selection has a gizmo");
        const auto from = view->mapToScene({gizmo["cx"].toDouble(),gizmo["cy"].toDouble()}).toPoint();
        const auto to = from + QPoint(qRound(900/gizmo["length"].toDouble()),0);
        const auto revision = editor.revision();
        const auto generated = editor.world().generated;
        const QVector3D shift(10,0,0);
        QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,from);
        QTest::mouseMove(window,to,25);
        check(QTest::qWaitFor([&] { return view->groupMoveOffset() == shift; },2000),
              "move the whole mixed selection ten blocks");
        const auto held = capture(grouped ? "group-held" : "selection-held");
        check(view->gizmoDragging() && !editor.assetBusy() && editor.revision() == revision &&
              editor.world().creation == initial && editor.world().generated == generated &&
              editor.world().heights.instances.front() == hill && !view->uploadFailed(),
              "dragging leaves authoritative geometry and history untouched");
        if (!grouped) QTest::keyClick(window,Qt::Key_Escape);
        QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,to);
        if (grouped) {
            // Press again before the first deferred rebuild starts. The second
            // gesture must pick up the newly committed pose, never the old mesh.
            check(editor.revision() == revision+1 && moved(10) && editor.canResumeNetworkDrag(),
                  "first release moves every member and allows immediate continuation");
            const auto next = view->gizmoOverlay();
            check(next["active"].toBool() && next["length"].toDouble() > 0, "second handle available immediately");
            const auto start = view->mapToScene({next["cx"].toDouble(),next["cy"].toDouble()}).toPoint();
            const auto finish = start + QPoint(qRound(360/next["length"].toDouble()),0);
            QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,start);
            QTest::mouseMove(window,finish,15);
            check(QTest::qWaitFor([&] { return view->groupMoveOffset() == QVector3D(4,0,0); },2000) &&
                  moved(10) && editor.revision() == revision+1, "second drag previews relative to the first");
            QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,finish);
            check(editor.revision() == revision+2 && moved(14) && editor.property("canUndoPendingTransform").toBool(),
                  "second release accumulates exactly once before generation");
            editor.undo();
            check(editor.revision() == revision+3 && moved(10) && editor.world().generated == generated,
                  "immediate undo removes only the second pending transform");
        }
        settle();
        const auto result = capture(grouped ? "group-committed" : "selection-cancelled");
        const QVector3D fixed(-4,16,27);
        check((sample(before,fixed)-sample(held,fixed)).length() < 15 &&
              (sample(before,fixed)-sample(result,fixed)).length() < 15, "unselected pillar stays in place");
        for (const QVector3D face : {QVector3D(-16,16,12),QVector3D(5,16,12)}) {
            for (const auto point : {face,face+shift}) {
                const auto a = sample(before,point), b = sample(held,point), c = sample(result,point);
                const float change = (a-b).length();
                if (change < 15 || ((grouped ? b : a)-c).length() > change*.5f)
                    qWarning() << "Pillar" << point << "grouped" << grouped << "before, held, result" << a << b << c;
                check(change >= 15, "drag visibly vacates the source and fills the destination before release");
                check(((grouped ? b : a)-c).length() <= change*.5f, "cancel restores or release preserves pillar pixels");
                if (grouped)
                    check((sample(ungrouped,point)-b).length() <= change*.5f, "multi-select and group render the same preview");
            }
        }
        if (!grouped) {
            ungrouped = held;
            check(editor.revision() == revision && editor.world().creation == initial &&
                  editor.world().heights.instances.front() == hill && !editor.commandBusy(),
                  "escape rolls back the entire ungrouped drag");
            continue;
        }
        check(moved(10) && editor.canRedo(), "publishing the first group move retains the second redo");
        editor.undo();
        settle();
        check(editor.world().creation == initial && editor.world().heights.instances.front() == hill,
              "one undo restores every mixed member");
        editor.redo();
        settle();
        check(moved(10) && editor.canRedo(), "redo restores the first move and keeps the second");
        editor.redo();
        settle();
        check(moved(14) && !editor.canRedo(), "redo restores the cancelled pending move exactly once");
        const auto scatter = editor.world().generated->scatterPoints;
        const auto saved = QUrl::fromLocalFile(files.filePath("moved.wbench"));
        check(editor.save(saved) && editor.open(saved), "save and reopen the moved group");
        settle();
        check(moved(14) && editor.world().generated->scatterPoints == scatter,
              "reopened scene retains both moves and regenerated scatter");
    }
}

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
    // opened can precede the layout pass that inserts the viewport-only row.
    // Click the position that was actually presented to the user.
    const auto menuFrame=window->grabWindow();
    check(!menuFrame.isNull() && locate->width()>0 && locate->height()>0,
          "viewport locate action presented before click");
    if(qEnvironmentVariableIsSet("WB_CHROME_EVIDENCE"))
        menuFrame.save(qEnvironmentVariable("WB_CHROME_EVIDENCE")+"/viewport-menu.png");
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
    checkLargeInstancePreview(editor,viewport,window,list);
}
