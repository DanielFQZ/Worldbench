#pragma once
static void runSeaLevelChecks(Editor &editor, QQmlApplicationEngine &engine, QQuickWindow *window) {
    QTemporaryDir files;
    auto *view = window->findChild<Viewport *>("voxelViewport");
    check(view, "sea viewport exists");
    auto settle = [&] {
        check(QTest::qWaitFor([&] { return !editor.assetBusy() && !editor.meshBusy(); }, 90000),
              "sea mesh settles");
        check(QTest::qWaitFor(
                  [&] {
                      return view->renderMetrics()->renderedMeshRevision == editor.scene()->revision &&
                             !view->renderMetrics()->seaPreview;
                  },
                  30000),
              "sea GPU final scene displayed");
    };
    settle();
    check(editor.createWorld(128, 42, 10, 0, 8, true), "sea test world");
    settle();
    // Check actual screen placement against the projected outside corner,
    // then zoom inside a map where all four outer edges are off screen.
    const auto camera=view->cameraState();
    editor.setTool(-1);
    view->setGizmoMode(0);
    for (const bool sea : {false,true}) {
        editor.setSelectedNode(sea?"scene-sea":"terrain-foundation");
        for (const int side : {1,-1}) {
            view->applyCamera({{"position",QJsonArray{side*42,180,220}},{"yaw",0},{"pitch",-38}});
            const auto overlay=view->gizmoOverlay();
            const auto corner=(view->viewProjection()*QVector4D(side*64,sea?8.875f:11.f,64,1)).toVector3DAffine();
            const QPointF expected((1+corner.x())*view->width()/2,(1-corner.y())*view->height()/2);
            const QPointF actual(overlay["cx"].toDouble(),overlay["cy"].toDouble());
            check(overlay["active"].toBool() && QLineF(actual,expected).length()<1.,
                  "height handle follows nearest exterior corner");
            check(overlay["outline"].value<QList<QList<QPointF>>>().size()==4,
                  "plane selection outlines every exterior edge");
        }
        view->applyCamera({{"position",QJsonArray{0,24,0}},{"yaw",0},{"pitch",-89}});
        const auto overlay=view->gizmoOverlay();
        const auto axis=overlay["axes"].toList().value(0).toMap();
        const auto tip=axis["points"].toList().value(1).toMap();
        check(overlay["active"].toBool() && axis["axis"].toInt()==1 &&
              tip["y"].toDouble()>0 && tip["y"].toDouble()<overlay["cy"].toDouble()-20.,
              "zoomed overhead view keeps an accessible height arrow");
    }
    view->applyCamera(camera);
    editor.setSelectedNode("environment-water");
    QQmlComponent component(&engine, QUrl("qrc:/EnvironmentPanel.qml"));
    auto *object = component.create(engine.rootContext());
    check(object, "real environment panel loads");
    object->setParent(window);
    auto *panel = qobject_cast<QQuickItem *>(object);
    panel->setParentItem(window->contentItem());
    panel->setZ(10000);
    panel->setWidth(410);
    panel->setX(20);
    panel->setY(40);
    auto *control = object->findChild<QQuickItem *>("seaLevelControl");
    check(control, "sea control exists");
    editor.setMcpEnabled(true);
    StabilityBridge bridge(editor);
    QSignalSpy failures(&editor, &Editor::failure);
    auto evidence = qEnvironmentVariable("WORLDBENCH_SEA_EVIDENCE");
    if (!evidence.isEmpty())
        QDir().mkpath(evidence);
    for (int mode : {0, 1, 2}) {
        const bool cancel = mode != 0;
        window->requestActivate();
        check(QTest::qWaitForWindowActive(window), "sea test window active");
        QTest::qWait(150);
        const auto point = control->mapToScene({control->width() / 2, control->height() / 2}).toPoint();
        const int before = editor.world().seaLevel;
        const auto revision = editor.revision(), mesh = editor.scene()->revision;
        QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, point);
        for (int dx : {6, 15, 30})
            QTest::mouseMove(window, point + QPoint(dx, 0), 25);
        check(control->property("scrubbing").toBool() && editor.seaLevelEditing(),
              "native mouse starts sea transaction");
        check(editor.world().seaLevel == before && editor.revision() == revision &&
                  editor.seaLevel() == before + 10,
              "drag changes preview only, no authority edits per tick");
        check(QTest::qWaitFor(
                  [&] {
                      return view->renderMetrics()->seaPreview &&
                             view->renderMetrics()->seaSurface == before + 10.875f;
                  },
                  1500),
              "GPU displays sea preview before release");
        check(editor.scene()->revision == mesh && !editor.meshBusy(), "drag does not rebuild terrain");
        bridge.call("undo", {{"expected_revision", double(revision)}}, true);

        if (mode == 2)
            view->forceActiveFocus();
        if (cancel)
            QTest::keyClick(window, Qt::Key_Escape);
        QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, point + QPoint(30, 0));
        settle();
        check(failures.isEmpty(), "no wait or validation popup during gesture");
        if (cancel)
            check(editor.world().seaLevel == before && editor.revision() == revision,
                  "Escape cancels without history");
        else {
            check(editor.world().seaLevel == 18 && editor.world().block(0, 18, 0) == wb::Water &&
                      editor.world().block(0, 19, 0) == wb::Air,
                  "release commits exact water bounds");
            check(editor.world().block(0, 10, 0) == wb::Sand, "shore materials follow sea");
            if (!evidence.isEmpty()) {
                panel->setVisible(false);
                QTest::qWait(80);
                window->grabWindow().save(evidence + "/sea-final-ui.png");
                panel->setVisible(true);
            }
            bridge.call("undo", {{"expected_revision", double(editor.revision())}});
            settle();
            check(editor.world().seaLevel == 8 && !editor.canUndo(), "one MCP undo restores whole drag");
            bridge.call("redo", {{"expected_revision", double(editor.revision())}});
            settle();
            check(editor.world().seaLevel == 18, "MCP redo restores sea");
            QString saveError;
            check(wb::saveProject(files.filePath("sea.wbench"), editor.world(), saveError),
                  "save sea fixture");
            QString error;
            wb::World loaded;
            check(wb::loadProject(files.filePath("sea.wbench"), loaded, error) && loaded.seaLevel == 18 &&
                      loaded.block(0, 18, 0) == wb::Water,
                  "sea persists after reopen");
        }
    }
    panel->setVisible(false);
    const auto noopRevision = editor.revision();
    check(editor.setSeaLevel(editor.world().seaLevel) && editor.revision() == noopRevision,
          "no-op sea edit preserves revision");
    check(editor.setSeaLevel(-64) && editor.setSeaLevel(319) && editor.setSeaLevel(12),
          "overlapping updates accept boundaries");
    settle();
    check(editor.scene()->seaSurface == 12.875f && editor.world().seaLevel == 12,
          "latest sea wins in-flight builds");
    check(editor.createWorld(3072, 2026, 24, 12, 22, false), "3K Perlin terrain");
    settle();
    const auto original = editor.world().heights;
    const auto sourceMesh = editor.scene()->revision;
    QElapsedTimer drag;
    drag.start();
    editor.beginSeaLevelEdit();
    for (int i = 0; i < 100; ++i)
        check(editor.setSeaLevel(20 + i % 30), "3K sea drag sample");
    const auto elapsed = drag.elapsed();
    check(editor.scene()->revision == sourceMesh && !editor.meshBusy() && editor.world().seaLevel == 22,
          "3K repeated updates have no mesh or authority work");
    check(QTest::qWaitFor(
              [&] { return view->renderMetrics()->seaPreview && view->renderMetrics()->seaSurface == 29.875f; },
              2000),
          "3K latest preview rendered");
    if (!evidence.isEmpty())
        window->grabWindow().save(evidence + "/sea-3k-preview.png");
    drag.restart();
    check(editor.endSeaLevelEdit(), "3K release commits");
    settle();
    std::cout << "Sea 3K 100 preview calls ms=" << elapsed << " final mesh/GPU ms=" << drag.elapsed()
              << std::endl;
    check(editor.world().seaLevel == 29 && editor.world().heights == original,
          "sea leaves terrain heights unchanged");
    if (!evidence.isEmpty())
        window->grabWindow().save(evidence + "/sea-3k-final.png");
    editor.undo();
    settle();
    check(editor.world().seaLevel == 22, "3K single undo");
    check(editor.createWorld(128, 1, 10, 0, 8, true), "PCG sea fixture");
    check(editor.createPcgGraph("sea-dependent", false) && editor.addPcgVolume(), "PCG sea dependency");
    settle();
    const auto beforeGenerated = editor.world().generated;
    editor.beginSeaLevelEdit();
    editor.setSeaLevel(32);
    check(editor.world().generated == beforeGenerated, "PCG stays unchanged during sea drag");
    check(editor.endSeaLevelEdit(), "PCG sea commit");
    settle();
    check(editor.world().generated != beforeGenerated, "PCG recomputed once on commit");
    editor.undo();
    settle();
    check(editor.world().seaLevel == 8, "PCG sea undo");
    editor.setMcpEnabled(false);
    delete object;
}
