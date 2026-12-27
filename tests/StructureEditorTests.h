#pragma once
#include <QAudioDecoder>
static void runStructureEditorChecks(Editor &editor, QQmlApplicationEngine &engine, QQuickWindow *window) {
    QStringList scriptErrors;
    QObject warningContext;
    QObject::connect(&engine, &QQmlEngine::warnings, &warningContext, [&](const QList<QQmlError> &warnings) {
        for (const auto &warning : warnings)
            if (warning.description().contains("ReferenceError") ||
                warning.description().contains("TypeError"))
                scriptErrors.append(warning.toString());
    });
    auto audioJar = qEnvironmentVariable("WORLDBENCH_AUDIO_JAR");
    if (!audioJar.isEmpty()) {
        BuildingAudio audio;
        for (bool remove : {false, true}) {
            auto source = audio.resolve({audioJar}, "minecraft:stone", remove);
            check(!source.isEmpty() && QFileInfo::exists(source.toLocalFile()),
                  "resolve vanilla sound from launcher assets outside JAR");
            QAudioDecoder decoder;
            decoder.setSource(source);
            decoder.start();
            check(QTest::qWaitFor(
                      [&] { return decoder.bufferAvailable() || decoder.error() != QAudioDecoder::NoError; },
                      10000) &&
                      decoder.bufferAvailable(),
                  "original OGG decodes with Qt multimedia backend");
            check(decoder.read().byteCount() > 0, "decoder produces actual PCM audio");
            decoder.stop();
        }
    }
    QTemporaryDir temp;
    check(editor.setLibraryPath(QUrl::fromLocalFile(temp.filePath("Library"))), "isolated building library");
    check(editor.createWorld(32, 1, 4, 0, -64, true), "builder test world");
    const auto materialResource = temp.filePath("builder-materials.zip");
    {
        QImage tile(16, 16, QImage::Format_RGBA8888);
        tile.fill(QColor("#a3a3a3"));
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        tile.save(&buffer, "PNG");
        QZipWriter zip(materialResource);
        zip.addFile("assets/minecraft/textures/block/stone.png", png);
        zip.close();
    }
    editor.importResource(QUrl::fromLocalFile(materialResource), false);
    check(QTest::qWaitFor([&] { return !editor.assetBusy() && !editor.meshBusy(); }, 15000),
          "builder material fixture ready");
    check(QTest::qWaitFor(
              [&] {
                  return !window->findChild<QObject *>("editorSettingsDialog")->property("visible").toBool();
              },
              5000),
          "material import dialog closes before viewport gestures");
    auto b = editor.structureEditor();
    auto id = b->create("Model test", "open");
    check(!id.isEmpty(), "empty asset created");
    editor.setMcpEnabled(true);
    StabilityBridge bridge(editor);
    auto write = [&](QString operation, QJsonObject data = QJsonObject{}) {
        data["draft_revision"] = double(b->revision());
        return bridge.call("creation", {{"action", "model"},
                                        {"operation", operation},
                                        {"data", data},
                                        {"expected_revision", double(editor.revision())}});
    };
    write("shape", {{"shape", "cuboid"}, {"size", QJsonArray{4, 3, 4}}, {"position", QJsonArray{0, 0, 0}}});
    check(b->asset()->blocks.size() == 48 && b->modified(), "MCP builds draft shape");
    auto libraryAsset =
        std::find_if(editor.world().creation.assets.begin(), editor.world().creation.assets.end(),
                     [&](auto &a) { return a.id == id; });
    check(libraryAsset->blocks.empty(), "draft does not publish to scene");
    auto part = b->asset()->parts.back().id;
    auto staleSelectionRevision = b->revision();
    b->select(b->asset()->parts.back().id);
    check(b->revision() != staleSelectionRevision, "GUI selection changes draft revision");
    auto originalDraft = b->asset()->toJson();
    check(!b->command("transform", {{"id", part}, {"position", QVariantList{"bad", 0, 0}}}) &&
              b->asset()->toJson() == originalDraft,
          "malformed coordinate rejected atomically");
    write("visible", {{"id", part}, {"visible", false}});
    check(b->asset()->blocks.empty(), "hide part composes empty preview");
    write("undo");
    check(b->asset()->blocks.size() == 48, "draft undo restores visibility");
    write("save");
    check(!b->modified(), "MCP saves native asset");
    check(editor.placeAssetInstance(id, 2, 12, 2), "saved open building places");
    auto sceneBefore = editor.world().creation.presets.back().position;
    QQmlComponent component(&engine, QUrl("qrc:/AssetEditor.qml"));
    auto object = std::unique_ptr<QObject>(component.create(engine.rootContext()));
    if (!object)
        std::cerr << component.errorString().toStdString();
    check(bool(object), "new building QML loads");
    auto item = qobject_cast<QQuickItem *>(object.get());
    item->setParentItem(window->contentItem());
    item->setWidth(window->width());
    item->setHeight(window->height());
    item->setZ(10000);
    item->setProperty("assetId", id);
    item->setProperty("kind", "open");
    auto viewport = item->findChild<Viewport *>("assetPreviewViewport");
    check(viewport, "native building viewport exists");
    window->requestActivate();
    check(QTest::qWaitForWindowActive(window), "building window active");
    checkNavigation(window->findChild<Viewport *>("voxelViewport"), viewport);
    b->select({});
    b->setTool("pivot");
    viewport->setGizmoMode(0);
    viewport->resetCamera();
    QTest::qWait(150);
    auto checkDepthBox=[&](Viewport *view,bool filled,const char *label){
        std::vector<wb::Vertex> lines,faces;
        view->builderOverlayGeometry(&lines,&faces);
        check(lines.size()>=24 && (!filled || faces.size()>=36),label);
    };
    checkDepthBox(viewport,true,"pivot submits a solid-depth tested box");
    auto before = b->asset()->pivot;
    auto overlay = viewport->gizmoOverlay();
    check(overlay["active"].toBool(), "pivot gizmo active");
    auto axis = overlay["axes"].toList().front().toMap()["points"].toList();
    auto end = axis.back().toMap();
    QPointF center(overlay["cx"].toDouble(), overlay["cy"].toDouble()),
        delta = QPointF(end["x"].toDouble(), end["y"].toDouble()) - center;
    auto start = viewport->mapToScene(center + delta * .8).toPoint(),
         finish = viewport->mapToScene(center + delta * 1.6).toPoint();
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, start);
    QTest::mouseMove(window, finish, 40);
    QTest::qWait(100);
    check(b->gestureActive() && editor.commandBusy() &&
              editor.world().creation.presets.back().position == sceneBefore,
          "native drag leaves scene unchanged");
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, finish);
    QTest::qWait(80);
    check(b->asset()->pivot != before, "native pivot drag changes draft");
    b->undo();
    check(b->asset()->pivot == before, "one undo restores entire pivot drag");
    b->redo();
    auto moved = b->asset()->pivot;
    check(b->save(), "save viewport pivot");
    check(editor.world().creation.presets.back().position == sceneBefore + (moved - before),
          "pivot save compensates placed instance");
    b->beginGesture();
    b->previewTransform({{"x", 3}});
    b->endGesture(true);
    check(b->asset()->pivot == moved && !b->modified(), "escape cancellation restores saved pivot");
    b->setTool("select");
    b->select(part);
    write("copy");
    check(b->asset()->parts.size() == 3, "copy creates independent part");
    write("undo");
    bridge.call("creation",
                {{"action", "model"},
                 {"operation", "remove"},
                 {"data", QJsonObject{{"id", part}, {"draft_revision", 0}}},
                 {"expected_revision", double(editor.revision())}},
                true);
    check(b->asset()->blocks.size() == 48, "stale draft revision rejected");
    b->setTool("shape");
    b->setOption("height", 3);
    viewport->applyCamera({{"position", QJsonArray{14, -49, 18}}, {"yaw", -30}, {"pitch", -35}});
    auto screen = [&](QVector3D p) {
        auto q = viewport->viewProjection() * QVector4D(p, 1);
        return viewport
            ->mapToScene(
                {(q.x() / q.w() + 1) * viewport->width() / 2, (1 - q.y() / q.w()) * viewport->height() / 2})
            .toPoint();
    };
    const auto first = screen({6.2f, -63, 0.2f});
    auto count = b->asset()->parts.size();
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, first);
    check(!b->drawing() && b->asset()->parts.size() == count, "shape click only selects");
    const auto where = viewport->mapFromScene(first);
    check(viewport->dropShape("cuboid", where), "begin shape preview");
    check(!viewport->dropShape("cuboid", {-4, -4}, true) && b->asset()->parts.size() == count,
          "release outside viewport cancels placement");
    auto inspectorBeforeShape = editor.assetInspector()->revision();
    check(viewport->dropShape("cuboid", where) && viewport->dropShape("cuboid", where, true),
          "place shape in viewport");
    check(b->asset()->parts.size() == count + 1 && b->asset()->blocks.size() > 48 &&
              b->asset()->parts.back().shapeSize == QVector3D(6, 6, 6) &&
              editor.assetInspector()->revision() == inspectorBeforeShape + 1,
          "drop commits exactly one basic shape");
    auto placedShape = b->asset()->toJson();
    b->undo();
    check(b->asset()->parts.size() == count && b->asset()->blocks.size() == 48, "undo placement");
    b->redo();
    check(b->asset()->toJson() == placedShape, "redo placement");
    b->undo();
    // Native single-block editing: wireframes precede mutation, holding either button never paints.
    b->clearSelectionBoxes();
    b->setTool("block");
    viewport->builderView("top");
    QTest::qWait(80);
    auto blockPoint = screen(QVector3D(.5f, 3.f, .5f) + b->asset()->modelOrigin + b->worldOffset());
    auto dragPoint = screen(QVector3D(2.5f, 3.f, 2.5f) + b->asset()->modelOrigin + b->worldOffset());
    auto hasOverlay = [&](QString id) {
        for (auto v : viewport->builderOverlay())
            if (v.toMap()["id"].toString() == id)
                return true;
        return false;
    };
    QTest::mouseMove(window, blockPoint, 40);
    QTest::qWait(80);
    check(hasOverlay("placement-hover") && hasOverlay("hit-face") && b->asset()->blocks.size() == 48,
          "both hover wireframes visible before first block edit");
    auto partCountBeforeBlock = b->asset()->parts.size();
    for (auto v : viewport->builderOverlay()) {
        auto overlay = v.toMap();
        if (overlay["id"] == "hit-face")
            check(overlay["points"].toList().size() == 4, "hover outlines one face only");
        if (overlay["id"] == "placement-hover")
            check(overlay["opacity"].toDouble() < .6 && overlay["lineWidth"].toDouble() == 1,
                  "placement wireframe is thin and translucent");
    }
    auto cameraBeforeBlock = viewport->viewProjection();
    QTest::mouseClick(window, Qt::RightButton, Qt::NoModifier, blockPoint);
    check(b->asset()->blocks.size() == 49 && !b->drawing() && viewport->viewProjection() == cameraBeforeBlock,
          "right short click places exactly one block without moving camera");
    check(b->asset()->parts.size() == partCountBeforeBlock, "placing blocks does not add outliner rows");
    b->undo();
    check(b->asset()->blocks.size() == 48, "one undo reverses right click");
    // Flight integration only runs when the window and viewport own focus.
    window->requestActivate();
    check(QTest::qWaitForWindowActive(window), "builder window active for flight");
    QTest::mousePress(window, Qt::RightButton, Qt::NoModifier, blockPoint);
    check(QTest::qWaitFor([&]{return window->isActive() && viewport->hasActiveFocus() &&
                                  viewport->cursor().shape()==Qt::BlankCursor;},1500),
          "right hold enters navigation before the flight key");
    QTest::keyPress(window, Qt::Key_W);
    const bool flightMoved=QTest::qWaitFor([&]{return viewport->viewProjection()!=cameraBeforeBlock;},1500);
    QTest::keyRelease(window, Qt::Key_W);
    check(flightMoved && viewport->viewProjection()!=cameraBeforeBlock, "right long hold enables camera flight");
    QTest::mouseRelease(window, Qt::RightButton, Qt::NoModifier, blockPoint);
    check(b->asset()->blocks.size() == 48, "right long hold navigates without placement");
    QTest::mousePress(window, Qt::RightButton, Qt::NoModifier, blockPoint);
    QTest::mouseMove(window, dragPoint, 50);
    QTest::qWait(80);
    QTest::mouseRelease(window, Qt::RightButton, Qt::NoModifier, dragPoint);
    check(b->asset()->blocks.size() == 48, "right drag does not place a block");
    viewport->builderView("top");
    QTest::qWait(80);
    QTest::mousePress(window, Qt::RightButton, Qt::NoModifier, blockPoint);
    QTest::keyClick(window, Qt::Key_Escape);
    QTest::mouseRelease(window, Qt::RightButton, Qt::NoModifier, blockPoint);
    check(b->asset()->blocks.size() == 48, "Escape cancels pending right click");
    QTest::mousePress(window, Qt::RightButton, Qt::NoModifier, blockPoint);
    b->setTool("shape");
    b->setTool("block");
    QTest::mouseRelease(window, Qt::RightButton, Qt::NoModifier, blockPoint);
    check(b->asset()->blocks.size() == 48 && !b->drawing(), "tool switch cancels pending click");
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, blockPoint);
    QTest::mouseMove(window, dragPoint, 50);
    QTest::qWait(80);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, dragPoint);
    check(b->asset()->blocks.size() == 47 && !b->drawing(), "left drag erases exactly one block");
    check(b->asset()->parts.size() == partCountBeforeBlock, "erasing blocks does not add outliner rows");
    b->undo();
    check(b->asset()->blocks.size() == 48, "one undo reverses left click");

    b->setOption("blockShape", "cuboid");
    auto blockBaseline = b->asset()->toJson();
    auto checkHandoff = [&](Viewport *view, const wb::MeshPtr &last, const char *what) {
        const auto target = editor.assetInspector()->revision();
        auto ready = [&] { return view->renderMetrics()->renderedSourceRevision.load() >= target; };
        bool gap = false;
        auto covered = [&] {
            if (ready())
                return true;
            if (!view->buildingMesh() || view->buildingMesh() != last || view->buildingCommit() != target)
                gap = true;
            return gap;
        };
        check(last && QTest::qWaitFor(covered, 15000) && !gap && ready() && !view->buildingMesh(), what);
    };
    auto previewTint = [&](QVector3D color) {
        auto mesh = viewport->buildingMesh();
        return mesh && std::any_of(mesh->transparent.begin(), mesh->transparent.end(), [&](const auto &v) {
                   return v.a > 0 && v.a < .5f && std::abs(v.r - color.x()) < .001 &&
                          std::abs(v.g - color.y()) < .001 && std::abs(v.b - color.z()) < .001 && v.u < 0;
               });
    };
    auto waitTint = [&](QVector3D color) {
        return QTest::qWaitFor([&] { return !viewport->buildingPreviewBusy() && previewTint(color); }, 10000);
    };
    QTest::mouseClick(window, Qt::RightButton, Qt::NoModifier, blockPoint);
    QTest::mouseMove(window, dragPoint, 40);
    check(b->drawing() && b->asset()->toJson() == blockBaseline,
          "first right click starts non-mutating block shape");
    check(waitTint({.12f, .45f, 1}), "new voxels preview blue");
    QTest::mouseClick(window, Qt::RightButton, Qt::NoModifier, dragPoint);
    QTest::mouseMove(window, dragPoint + QPoint(0, -40), 40);
    check(waitTint({.12f, .45f, 1}), "final block height preview ready");
    const auto blockPreview = viewport->buildingMesh();
    QTest::mouseClick(window, Qt::RightButton, Qt::NoModifier, dragPoint + QPoint(0, -40));
    checkHandoff(viewport, blockPreview, "block addition stays visible until final GPU frame");
    check(!b->drawing() && b->asset()->blocks.size() > 48 && b->asset()->parts.size() == partCountBeforeBlock,
          "three right clicks add shape without adding outliner parts");
    check(!b->asset()->parts.front().blocks.empty() && !viewport->buildingMesh(),
          "added shape belongs to initial part and preview tint clears");
    b->undo();
    check(b->asset()->toJson() == blockBaseline, "block shape addition undoes in one step");
    b->setOption("replace", true);
    b->setOption("state", "minecraft:gold_block");
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, blockPoint);
    QTest::mouseMove(window, dragPoint, 40);
    check(waitTint({1, .12f, .12f}), "left block shape previews removal red even when replace enabled");
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, dragPoint);
    const auto cutPreview = viewport->buildingMesh();
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, dragPoint);
    check(b->asset()->blocks.size() < 48 && b->asset()->parts.size() == partCountBeforeBlock,
          "three left clicks remove rather than cancel or replace");
    checkHandoff(viewport, cutPreview, "block cut stays visible until final GPU frame");
    b->undo();
    check(b->asset()->toJson() == blockBaseline, "block subtraction undoes in one step");
    QTest::mouseClick(window, Qt::RightButton, Qt::NoModifier, blockPoint);
    QTest::mouseMove(window, dragPoint, 40);
    check(waitTint({1, .75f, .08f}), "right replacement previews changed voxels yellow");
    auto replacementFrame = viewport->frameCounter()->load();
    viewport->update();
    check(QTest::qWaitFor([&] { return viewport->frameCounter()->load() > replacementFrame; }, 5000),
          "tinted preview rendered");
    QDir().mkpath(QCoreApplication::applicationDirPath() + "/builder-evidence");
    check(window->grabWindow().save(QCoreApplication::applicationDirPath() +
                                    "/builder-evidence/block-replace.png"),
          "capture affected voxel tint");
    QTest::mouseClick(window, Qt::RightButton, Qt::NoModifier, dragPoint);
    const auto replacePreview = viewport->buildingMesh();
    QTest::mouseClick(window, Qt::RightButton, Qt::NoModifier, dragPoint);
    checkHandoff(viewport, replacePreview, "replacement stays visible until final GPU frame");
    check(b->asset()->blocks.size() == 48 && b->asset()->parts.size() == partCountBeforeBlock &&
              std::any_of(b->asset()->blocks.begin(), b->asset()->blocks.end(),
                          [](auto &v) { return v.state == "minecraft:gold_block"; }),
          "right replacement changes intersecting cells without filling air");
    b->undo();
    check(b->asset()->toJson() == blockBaseline, "replacement has exactly one undo");
    QTest::mouseClick(window, Qt::RightButton, Qt::NoModifier, blockPoint);
    QTest::mouseMove(window, dragPoint, 40);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, dragPoint);
    check(b->drawing() && waitTint({1, .12f, .12f}),
          "changing mouse button changes intent without committing");
    QTest::keyClick(window, Qt::Key_Escape);
    check(!b->drawing() && !viewport->buildingMesh() && b->asset()->toJson() == blockBaseline,
          "Esc discards incomplete block shape and tint");
    // Left removal and right replacement extend down into the existing building.
    for (auto button : {Qt::LeftButton, Qt::RightButton}) {
        QTest::mouseClick(window, button, Qt::NoModifier, blockPoint);
        QTest::mouseMove(window, dragPoint, 40);
        QTest::mouseClick(window, button, Qt::NoModifier, dragPoint);
        auto anchorY = b->drawStart().y();
        QTest::mouseMove(window, dragPoint + QPoint(0, 32), 40);
        check(b->drawing() && b->drawHeight() < 0 && b->drawingPart().position.y() < anchorY,
              "native block remove and replace can extend downward");
        check(waitTint(button == Qt::LeftButton ? QVector3D(1, .12f, .12f) : QVector3D(1, .75f, .08f)),
              "downward remove and replace retain translucent affected-cell preview");
        QTest::mouseClick(window, button, Qt::NoModifier, dragPoint + QPoint(0, 32));
        check(
            !b->drawing() && b->asset()->toJson() != blockBaseline &&
                b->asset()->parts.size() == partCountBeforeBlock &&
                (button == Qt::LeftButton ? b->asset()->blocks.size() < 48 : b->asset()->blocks.size() == 48),
            "downward block edit commits without extra outliner entries or replacement air");
        b->undo();
        check(b->asset()->toJson() == blockBaseline, "downward block edit undoes atomically");
    }
    b->setOption("replace", false);
    QTest::mouseClick(window, Qt::RightButton, Qt::NoModifier, blockPoint);
    QTest::mouseMove(window, dragPoint, 40);
    QTest::mouseClick(window, Qt::RightButton, Qt::NoModifier, dragPoint);
    QTest::mouseMove(window, dragPoint + QPoint(0, 64), 40);
    check(b->drawing() && b->drawHeight() < 0 && waitTint({.12f, .45f, 1}),
          "native right addition previews downward voxels");
    QTest::keyClick(window, Qt::Key_Escape);
    check(!b->drawing() && b->asset()->toJson() == blockBaseline,
          "Escape cancels downward addition without a residual preview");
    b->setOption("replace", false);
    b->setOption("state", "minecraft:stone");
    b->setOption("blockShape", "block");

    // A regular marquee selects entire parts; a volume marquee remains voxel-precise.
    b->setTool("select");
    QTest::mouseMove(window, blockPoint, 40);
    QTest::qWait(30);
    check(hasOverlay("hit-face"), "part selection retains hovered face feedback");
    for (const auto &tool : {"shape", "settings", "pivot", "sculpt", "box", "select"}) {
        b->setTool(tool);
        const auto active = b->tool();
        check(active == tool && hasOverlay("hit-face") == (active == "select" || active == "box" || active == "sculpt"),
              "tool switch filters face overlay without moving the pointer");
    }
    b->clearSelectionBoxes();
    auto marqueeStart = screen(QVector3D(-1, 3, -1) + b->worldOffset());
    auto marqueeEnd = screen(QVector3D(5, 3, 5) + b->worldOffset());
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, marqueeStart);
    QTest::mouseMove(window, marqueeEnd, 50);
    QTest::qWait(80);
    auto marqueeOverlay = viewport->builderOverlay();
    check(std::any_of(marqueeOverlay.begin(), marqueeOverlay.end(),
                      [](auto v) { return v.toMap().contains("rectangle"); }),
          "part marquee is a screen rectangle");
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, marqueeEnd);
    check(b->selected().contains(part) && b->selectedCells().empty() && b->selectionBoxes().empty(),
          "ordinary drag selects part identities only");
    b->clearSelectionBoxes();
    b->setTool("box");
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, marqueeStart);
    check(b->selectionBoxes().empty(), "empty click in box tool does not create accidental selection");
    b->setOption("boxHeight", 3);
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, blockPoint);
    QTest::mouseMove(window, dragPoint, 50);
    QTest::qWait(80);
    check(hasOverlay("selection-preview") && b->selectionBoxes().empty(),
          "volume drag previews without storing");
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, dragPoint);
    check(b->selectionBoxes().size() == 1 && !b->selectedCells().empty() && b->selected().empty(),
          "volume release selects actual cells instead of whole part");
    checkDepthBox(viewport,false,"volume selection submits edges to the depth pass");
    auto firstBox = b->selectionBoxes().front();
    b->undo();
    check(b->selectionBoxes().empty() && b->asset()->blocks.size() == 48,
          "selection creation undoes independently of geometry");
    b->redo();
    check(b->selectionBoxes().size() == 1, "redo restores selection-only operation");
    auto boxId = b->selectionBoxes().front().id;
    check(b->selectionBox(
              "update",
              {{"id", boxId}, {"position", QVariantList{0, 0, 0}}, {"size", QVariantList{2, 3, 2}}}) &&
              b->selectedCells().size() == 12,
          "resizing selection controls exact voxel coverage");
    // Start away from the first box's newly available resize handles.
    auto secondBoxStart = screen(QVector3D(3.5f, 3, 3.5f) + b->worldOffset());
    auto secondBoxEnd = screen(QVector3D(2.5f, 3, 2.5f) + b->worldOffset());
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, secondBoxStart);
    QTest::mouseMove(window, secondBoxEnd, 50);
    QTest::qWait(50);
    QTest::keyClick(window, Qt::Key_Escape);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, secondBoxEnd);
    check(b->selectionBoxes().size() == 1 && b->selectedCells().size() == 12,
          "escape cancels pending frame without clearing previous boxes");
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, secondBoxStart);
    QTest::mouseMove(window, secondBoxEnd, 50);
    QTest::qWait(50);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, secondBoxEnd);
    check(b->selectionBoxes().size() == 2, "successive native drags retain multiple boxes");
    auto oldBoxEdge = screen(QVector3D(0, 3, 1) + b->worldOffset());
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, oldBoxEdge);
    check(b->selectionBoxes().size() == 2 && b->state()["activeBox"].toString() == boxId,
          "clicking an inactive box edge selects it without creating a box");
    b->undo();
    check(b->selectionBoxes().size() == 1,
          "selecting a box does not consume an undo step ahead of box creation");
    b->redo();
    check(b->selectionBoxes().size() == 2, "redo restores second independent box");
    viewport->forceActiveFocus();
    QTest::keyClick(window, Qt::Key_D, Qt::ControlModifier);
    check(b->selectionBoxes().empty() && b->selectedCells().empty() && b->asset()->blocks.size() == 48,
          "Ctrl+D clears all boxes without copying or altering geometry");

    // Union spans component boundaries, deduplicates overlap, and rejects bad input atomically.
    check(b->command("shape", {{"size", QVariantList{2, 3, 2}}, {"position", QVariantList{4, 0, 0}}}),
          "second selection fixture part");
    check(b->selectionBox("add", {{"position", QVariantList{3, 0, 0}}, {"size", QVariantList{2, 3, 2}}}) &&
              b->selectedCells().size() == 12,
          "selection crosses component boundaries");
    check(b->selectionBox("add", {{"position", QVariantList{4, 0, 0}}, {"size", QVariantList{2, 3, 2}}}) &&
              b->selectedCells().size() == 18,
          "overlapping selection boxes deduplicate cells");
    auto selectionRevision = b->revision();
    check(!b->selectionBox("update", {{"axis", "bad"}, {"field", "size"}, {"value", 0}}) &&
              b->revision() == selectionRevision && b->selectedCells().size() == 18,
          "invalid box edit preserves union");
    auto selectionBeforeFailure = b->selected();
    auto geometryBeforeFailure = b->asset()->toJson();
    check(!b->command("mirror", {{"axis", 1}}) && b->selected() == selectionBeforeFailure &&
              b->selectedCells().size() == 18 && b->asset()->toJson() == geometryBeforeFailure,
          "failed voxel edit preserves geometry and selection atomically");
    check(b->command("remove") && b->asset()->blocks.size() == 42 && b->selectionBoxes().empty(),
          "delete consumes voxel union and preserves unselected cells");
    b->undo();
    check(b->asset()->blocks.size() == 60, "one undo restores union deletion");
    check(b->selectionBoxes().size() == 2 && b->selectedCells().size() == 18,
          "undo geometry restores the selection it consumed");
    b->discard(id);
    b->open(id);
    check(b->asset()->blocks.size() == 48, "restore first fixture after selection tests");
    b->discard(id);
    check(b->open(id) && b->asset()->parts.size() == 2, "reload restores editable native parts");
    auto saved = b->asset()->toJson();
    check(b->command("shape", {{"size", QVariantList{512, 384, 512}}}) == false &&
              b->asset()->toJson() == saved,
          "oversize edit preserves draft");
    b->setTool("select");
    b->setOption("selectionMode", "block");
    b->selectCells({QVector3D(0, 2, 0)});
    b->setSelectionNormal({0, 1, 0});
    check(b->command("push", {{"distance", 2}}) && b->asset()->blocks.size() == 50,
          "selected face push adds requested layers");
    b->undo();
    b->discardAll();
    auto closed = b->create("Closed shell", "closed");
    check(!closed.isEmpty(), "empty closed asset");
    check(!editor.placeAssetInstance(closed, 0, 8, 0), "unvalidated empty closed asset blocked");
    check(b->command("shape", {{"size", QVariantList{5, 5, 5}}, {"hollow", true}}) && b->save(),
          "save sealed shell");
    check(editor.placeAssetInstance(closed, 0, 8, 0), "validated sealed closed shell allowed");
    item->setProperty("assetId", closed);
    item->setProperty("kind", "closed");
    check(b->command(
              "shape",
              {{"size", QVariantList{1, 2, 1}}, {"position", QVariantList{2, 1, 0}}, {"subtract", true}}),
          "cut native doorway");
    check(b->command("opening", {{"position", QVariantList{2, 1, 0}}}), "add visible opening");
    auto opening = b->selected().front();
    check(b->command("openingTransform", {{"id", opening}, {"size", QVariantList{1, 2, 1}}}),
          "match opening to doorway");
    auto markerSize = b->markers().back().end - b->markers().back().position;
    check(b->command("openingTransform", {{"id", opening}, {"position", QVariantList{3, 1, 0}}}) &&
              b->markers().back().end - b->markers().back().position == markerSize,
          "opening translation preserves size");
    b->undo();
    b->checkClosure();
    check(QTest::qWaitFor([&] { return b->state()["analysis"].toMap()["valid"].toBool(); }, 10000),
          "asynchronous closure passes matching opening");
    viewport->resetCamera();
    QTest::qWait(100);
    auto openingBefore = b->markers();
    b->beginGesture();
    b->previewTransform({{"rotationY", 30}, {"scaleX", 2}});
    check(b->state()["analysis"].toMap()["status"] == "pending", "drag invalidates prior closure success");
    b->endGesture(true);
    check(b->markers() == openingBefore, "cancel opening rotation/scale restores exact markers");
    item->setVisible(false);
    object.reset();
    check(QMetaObject::invokeMethod(window, "openAsset", Q_ARG(QVariant, closed)),
          "open actual building tab");
    QTest::qWait(100);
    auto actual = window->findChild<QObject *>("assetEditor");
    check(actual, "actual tab hosts structure editor");
    auto actualViewport = actual->findChild<Viewport *>("assetPreviewViewport");
    check(actualViewport, "actual tab viewport");
    std::function<QQuickItem *(QQuickItem *, const QString &)> findTool =
        [&](QQuickItem *parent, const QString &name) -> QQuickItem * {
        if (parent->objectName() == name)
            return parent;
        for (auto child : parent->childItems())
            if (auto result = findTool(child, name))
                return result;
        return nullptr;
    };
    auto clickTool = [&](const QString &name) {
        QTest::qWait(60); // Allow tool/scroll layout polish before locating the native click.
        auto target = findTool(window->contentItem(), name);
        check(target && target->isVisible(), "visible building toolbar control");
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                          target->mapToScene({target->width() / 2, target->height() / 2}).toPoint());
        QTest::qWait(50);
    };
    auto materialGeometry = b->asset()->toJson();
    clickTool("builderTool_block");
    auto picker = findTool(window->contentItem(), "builderMaterialPicker");
    auto search = findTool(picker, "materialSearch");
    auto materials = findTool(picker, "materialResults");
    check(picker && search && materials, "building hosts shared material search and preview");
    search->forceActiveFocus();
    for (auto key : QByteArray("shitou"))
        QTest::keyClick(window, key);
    check(QTest::qWaitFor(
              [&] { return materials->property("count").toInt() == editor.blockCatalog("shitou").size(); },
              2000),
          "native material search uses same pinyin catalog as scene");
    QTest::qWait(100);
    auto choice = findTool(picker, "materialChoice_minecraft:stone");
    auto thumbnail = findTool(picker, "materialPreview_minecraft:stone");
    check(choice && thumbnail && !thumbnail->property("source").toUrl().isEmpty(),
          "searched material has preview image");
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                      choice->mapToScene({choice->width() / 2, choice->height() / 2}).toPoint());
    check(b->options()["state"] == editor.structureMaterial() && b->asset()->toJson() == materialGeometry,
          "material choice changes paint state without changing existing blocks");
    QDir().mkpath(QCoreApplication::applicationDirPath() + "/builder-evidence");
    check(window->grabWindow().save(QCoreApplication::applicationDirPath() +
                                    "/builder-evidence/material-outliner.png"),
          "material and compact outliner screenshot");
    auto firstPartId = b->asset()->parts[1].id;
    b->clearSelectionBoxes();
    clickTool("partVisible_" + firstPartId);
    check(b->selected().empty() && !b->asset()->parts[1].visible,
          "eye toggles visibility without changing selection");
    clickTool("partVisible_" + firstPartId);
    clickTool("builderPart_" + firstPartId);
    check(b->selected().contains(firstPartId) && b->tool() == "select",
          "compact outliner row selects its component");
    auto secondRow = findTool(window->contentItem(), "builderPart_" + b->asset()->parts.front().id);
    check(secondRow && secondRow->isVisible(), "other part in structure outliner");
    auto otherRowPoint = secondRow->mapToScene({50, secondRow->height()/2}).toPoint();
    QTest::mouseClick(window, Qt::LeftButton, Qt::ControlModifier, otherRowPoint);
    check(b->selected().size() == 2 && b->selected().contains(firstPartId), "Ctrl appends outliner part");
    QTest::mouseClick(window, Qt::LeftButton, Qt::ControlModifier, otherRowPoint);
    check(b->selected() == QStringList{firstPartId}, "Ctrl toggles off only the clicked part");
    clickTool("builderTool_box");
    check(b->selectionBox("add", {{"position", QVariantList{0, 0, 0}}, {"size", QVariantList{2, 3, 2}}}) &&
              b->selectionBox("add", {{"position", QVariantList{3, 0, 3}}, {"size", QVariantList{2, 3, 2}}}),
          "multiple boxes for parameter and overlay inspection");
    QTest::qWait(80);
    auto boxWidth = findTool(window->contentItem(), "builderBoxSize0");
    check(boxWidth && boxWidth->isVisible(), "box width control visible");
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                      boxWidth->mapToScene({boxWidth->width() - 10, boxWidth->height() / 2}).toPoint());
    QTest::qWait(80);
    check(b->selectionBoxes().back().size.x() == 3, "native width control resizes active selection volume");
    actualViewport->resetCamera();
    QTest::qWait(80);
    check(window->grabWindow().save(QCoreApplication::applicationDirPath() +
                                    "/builder-evidence/volume-selection.png"),
          "multiple selection boxes and parameters screenshot");
    boxWidth->forceActiveFocus();
    QTest::keyClick(window, Qt::Key_D, Qt::ControlModifier);
    check(b->selectionBoxes().empty(), "Ctrl+D also clears boxes while parameter panel has focus");
    // Native face and corner handles commit one history entry per gesture.
    b->undo();
    check(b->selectionBoxes().size() == 2, "undo restores Ctrl+D-cleared boxes without geometry undo");
    actualViewport->builderView("front");
    QTest::qWait(80);
    auto findHandle = [&](bool shape, int axis, int corner) {
        for (auto item : actualViewport->builderOverlay()) {
            auto h = item.toMap();
            if (h["handle"].toBool() && h["shape"].toBool() == shape && h["axis"].toInt() == axis &&
                h["corner"].toInt() == corner)
                return h;
        }
        return QVariantMap{};
    };
    auto handlePoint = [&](const QVariantMap &h) {
        return actualViewport->mapToScene({h["x"].toDouble(), h["y"].toDouble()}).toPoint();
    };
    auto axisPoint = [&](const QVariantMap &control, int axis) {
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, handlePoint(control));
        check(!b->gestureActive(), "clicking a control selects it without starting an edit");
        for (auto item : actualViewport->builderControlGizmo()["axes"].toList()) {
            auto g = item.toMap();
            if (g["axis"].toInt() == axis)
                return handlePoint(g["points"].toList().back().toMap());
        }
        check(false, "selected control exposes requested XYZ axis");
        return QPoint();
    };
    auto leftFace = findHandle(false, 0, 0);
    auto leftEnd = axisPoint(leftFace, 0);
    auto leftArrow = leftEnd - handlePoint(leftFace);
    auto widthHandle = findHandle(false, 0, 1);
    check(!widthHandle.empty(), "selected volume exposes face center handles");
    auto rightArrow = axisPoint(widthHandle, 0) - handlePoint(widthHandle);
    check(QPoint::dotProduct(leftArrow, rightArrow) < 0 && QLineF({}, leftArrow).length() <= 84 &&
          QLineF({}, rightArrow).length() <= 84, "opposite faces have bounded, outward arrows");
    auto originalBox = b->selectionBoxes().back();
    auto originalGeometry = b->asset()->toJson();
    auto handleStart = axisPoint(widthHandle, 0), handleEnd = handleStart + QPoint(70, 0);
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, handleStart);
    QTest::mouseMove(window, handleEnd, 50);
    QTest::qWait(50);
    check(b->gestureActive() && b->selectionBoxes().back() == originalBox,
          "face handle previews before commit");
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, handleEnd);
    check(b->selectionBoxes().back().size.x() > originalBox.size.x() &&
              b->asset()->toJson() == originalGeometry,
          "face handle resizes only selected volume");
    b->undo();
    check(b->selectionBoxes().back() == originalBox, "one undo restores whole handle gesture");
    b->redo();
    check(b->selectionBoxes().back().size.x() > originalBox.size.x(), "redo restores handle gesture");
    b->undo();
    auto cornerHandle = findHandle(false, -1, 7);
    check(!cornerHandle.empty(), "selected volume exposes corner handles");
    handleStart = axisPoint(cornerHandle, 0);
    handleEnd = handleStart + QPoint(45, -30);
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, handleStart);
    QTest::mouseMove(window, handleEnd, 50);
    QTest::qWait(50);
    QTest::keyClick(window, Qt::Key_Escape);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, handleEnd);
    check(b->selectionBoxes().back() == originalBox, "Escape cancels corner resize without history commit");
    b->clearSelectionBoxes();
    b->setTool("shape");
    b->select(firstPartId);
    actualViewport->builderView("front");
    QTest::qWait(80);
    QVariantMap heightHandle;
    for (auto item : actualViewport->builderOverlay()) {
        auto h = item.toMap();
        if (h["handle"].toBool() && h["shape"].toBool() && h["axis"].toInt() == 1 &&
            (heightHandle.empty() ||
             h["point"].toList()[1].toDouble() > heightHandle["point"].toList()[1].toDouble()))
            heightHandle = h;
    }
    if (heightHandle.empty())
        heightHandle = findHandle(true, 1, 2);
    check(!heightHandle.empty(), "selected shape exposes height handle");
    auto beforeShapeResize = b->asset()->toJson();
    auto beforePartCount = b->asset()->parts.size();
    handleStart = axisPoint(heightHandle, 1);
    handleEnd = handleStart + QPoint(0, -60);
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, handleStart);
    QTest::mouseMove(window, handleEnd, 50);
    QTest::qWait(50);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, handleEnd);
    check(b->asset()->toJson() != beforeShapeResize && b->asset()->parts.size() == beforePartCount,
          "shape height handle edits original component");
    b->undo();
    check(b->asset()->toJson() == beforeShapeResize, "shape resize undoes in one step");
    auto toolsPanel = findTool(window->contentItem(), "builderToolPanel");
    auto rail = findTool(window->contentItem(), "builderToolRail");
    check(toolsPanel && rail && rail->width() == 46, "building uses terrain-sized icon rail");
    auto windowSize = window->size();
    window->resize(1100, 680);
    QTest::qWait(100);
    QDir().mkpath(QCoreApplication::applicationDirPath() + "/builder-evidence");
    b->setTool("select");
    for (auto tool : {"shape", "block", "sculpt", "box", "pivot", "opening", "settings", "select"}) {
        clickTool("builderTool_" + QString(tool));
        check(b->tool() == tool && toolsPanel->isVisible() == (QString(tool) != "select"),
              "selection tool stays compact while other tools open parameters");
        auto icon = findTool(window->contentItem(), "builderTool_" + QString(tool));
        check(!icon->property("glyph").toString().isEmpty(), "every building tool has an icon");
        auto *help = findTool(toolsPanel, "builderToolHelp");
        auto *title = findTool(toolsPanel, "builderToolTitle");
        auto *detailsHelp = findTool(window->contentItem(), "builderDetailsHelp");
        check(detailsHelp && detailsHelp->isVisible() &&
                  detailsHelp->property("hint").toString().contains("形状是独立部件"),
              "building help remains available across selections");
        if (toolsPanel->isVisible()) {
            check(help && help->isVisible() && !help->property("hint").toString().isEmpty() &&
                      title && title->parentItem()->property("viewportGlyph") == icon->property("glyph") &&
                      !title->property("truncated").toBool(),
                  "building heading matches tool rail with compact help");
            if (QString(tool) == "block") {
                QTest::mouseMove(window, help->mapToScene({14,14}).toPoint());
                check(QTest::qWaitFor([&] { return help->property("showing").toBool(); }, 2500),
                      "hover opens help");
                window->grabWindow().save(QCoreApplication::applicationDirPath() + "/builder-evidence/help.png");
                QTest::mouseMove(window, title->mapToScene({4,4}).toPoint());
                check(QTest::qWaitFor([&] { return !help->property("showing").toBool(); }, 1500),
                      "leaving closes help");
            }
        }
        check(toolsPanel->width() >= 236 && actualViewport->width() > 300,
              "minimum window preserves readable panel and viewport");
        if (QString(tool) == "shape" || QString(tool) == "select")
            check(window->grabWindow().save(QCoreApplication::applicationDirPath() +
                                            "/builder-evidence/toolbar-" + tool + ".png"),
                  "toolbar layout screenshot");
    }
    clickTool("builderTool_box");
    check(toolsPanel->isVisible() && b->tool() == "box", "box selection keeps selection parameters visible");
    clickTool("builderTool_select");
    check(!toolsPanel->isVisible(), "part selection exposes no parameter panel");
    clickTool("builderTool_select");
    check(!toolsPanel->isVisible(), "part selection remains compact after repeated click");
    check(window->grabWindow().save(QCoreApplication::applicationDirPath() +
                                    "/builder-evidence/toolbar-collapsed.png"),
          "collapsed toolbar screenshot");
    actualViewport->forceActiveFocus();
    QTest::keyClick(window, Qt::Key_P);
    QTest::qWait(50);
    check(toolsPanel->isVisible() && b->tool() == "pivot", "pivot shortcut expands correct menu");
    QTest::keyClick(window, Qt::Key_O);
    QTest::qWait(50);
    check(toolsPanel->isVisible() && b->tool() == "opening", "opening shortcut expands correct menu");
    window->resize(windowSize);
    QTest::qWait(100);
    b->setTool("opening");
    actualViewport->setBlockGrid(true);
    b->select({});
    actualViewport->builderView("front");
    QTest::qWait(50);
    auto openingPoint = QVector3D(2.5f, 2, .5f) + b->asset()->modelOrigin + b->worldOffset();
    auto projected = actualViewport->viewProjection() * QVector4D(openingPoint, 1);
    auto click = actualViewport
                     ->mapToScene({(projected.x() / projected.w() + 1) * actualViewport->width() / 2,
                                   (1 - projected.y() / projected.w()) * actualViewport->height() / 2})
                     .toPoint();
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, click);
    QTest::qWait(50);
    check(b->selected().contains(opening), "native click selects opening volume");
    checkDepthBox(actualViewport,true,"opening submits depth-tested fill and edges");
    actualViewport->builderView("problem");
    check((actualViewport->orbitPivot() - openingPoint).length() < .01,
          "problem focus frames selected opening fallback");

    check(
        b->command("openingTransform",
                   {{"id", opening}, {"position", QVariantList{-8, 1, 0}}, {"size", QVariantList{20, 2, 1}}}),
        "large editable opening setup");
    actualViewport->setGizmoMode(2);
    actualViewport->builderView("front");
    QTest::qWait(50);
    auto scaleOverlay = actualViewport->gizmoOverlay();
    auto scaleAxis = scaleOverlay["axes"].toList().front().toMap()["points"].toList().back().toMap();
    QPointF scaleCenter(scaleOverlay["cx"].toDouble(), scaleOverlay["cy"].toDouble());
    auto scaleDelta = QPointF(scaleAxis["x"].toDouble(), scaleAxis["y"].toDouble()) - scaleCenter;
    auto scaleStart = actualViewport->mapToScene(scaleCenter + scaleDelta * .9).toPoint();
    auto scaleEnd = actualViewport->mapToScene(scaleCenter + scaleDelta * 1.5).toPoint();
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, scaleStart);
    QTest::mouseMove(window, scaleEnd, 50);
    check(QTest::qWaitFor([&] { return b->gestureActive() &&
              b->markers().back().end.x() - b->markers().back().position.x() + 1 > 20; }, 1500),
          "native opening scale exceeds ordinary part scale limit");
    QTest::keyClick(window, Qt::Key_Escape);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, scaleEnd);
    b->undo();
    actualViewport->setGizmoMode(0);
    actualViewport->applyCamera({{"position", QJsonArray{10, -53, -13}}, {"yaw", -154}, {"pitch", -23}});
    check(QTest::qWaitFor([&] { return !editor.assetInspector()->meshBusy(); }, 10000),
          "building mesh settled for visual inspection");
    QTest::qWait(250);
    QDir().mkpath(QCoreApplication::applicationDirPath() + "/builder-evidence");
    check(window->grabWindow().save(QCoreApplication::applicationDirPath() + "/builder-evidence/editor.png"),
          "building editor screenshot captured");
    auto *sceneViewport = window->findChild<Viewport *>("voxelViewport");
    check(sceneViewport, "scene viewport found");
    editor.setSelectedNode(editor.world().creation.presets.back().id);
    editor.setTool(-1);
    sceneViewport->setShowInstanceIcons(false);
    check(sceneViewport->gizmoOverlay()["markers"].toList().empty(),
          "global icon switch removes badge hit targets");
    sceneViewport->setShowInstanceIcons(true);
    check(b->saveAs("Closed shell variant"), "building save as succeeds");
    check(window->property("activeId").toString() == b->assetId() && b->assetId() != closed,
          "save as activates independent matching tab");
    b->selectCells({QVector3D(0, 0, 0)});
    check(!b->selectedCells().empty(), "cell selection exists before asset switch");
    check(b->open(id) && b->selectedCells().empty(), "switching asset clears prior voxel selection");
    // pre.5: use the real asset tab for every new input path, and the stdio
    // bridge for commands that also need to be available to external clients.
    auto advanced = b->create("Shape controls", "open");
    check(!advanced.isEmpty() && QMetaObject::invokeMethod(window, "openAsset", Q_ARG(QVariant, advanced)),
          "open advanced shape fixture");
    QTest::qWait(100);
    auto advancedEditor = window->findChild<QObject *>("assetEditor");
    auto av = advancedEditor ? advancedEditor->findChild<Viewport *>("assetPreviewViewport") : nullptr;
    check(av, "advanced fixture has actual viewport");
    for (auto key : {"frame", "hollow", "subtract", "replace"})
        b->setOption(key, false);
    b->setOption("shape", "cuboid");
    b->setOption("state", "minecraft:stone");
    write("shape", {{"shape", "cuboid"}, {"size", QJsonArray{4, 4, 4}}, {"position", QJsonArray{0, 0, 0}}});
    auto basePart = b->asset()->parts.back().id;
    b->setTool("shape");
    write("modifier", {{"operation", "add"}, {"type", "hollow"}, {"id", basePart}});
    check(b->asset()->blocks.size() == 56, "4 cubed hollow with unit walls");
    b->undo();
    write("modifier", {{"operation", "add"}, {"type", "frame"}, {"id", basePart}});
    check(b->asset()->blocks.size() == 32, "frame leaves twelve edges");
    b->undo();
    auto beforeReplace = b->asset()->toJson();
    auto partCount = b->asset()->parts.size();
    write("shape", {{"shape", "cuboid"},
                    {"size", QJsonArray{4, 4, 4}},
                    {"position", QJsonArray{2, 0, 0}},
                    {"replace", true},
                    {"state", "minecraft:gold_block"}});
    check(b->asset()->blocks.size() == 64 && b->asset()->parts.size() == partCount,
          "replacement does not fill air or add outliner operations");
    check(std::count_if(b->asset()->blocks.begin(), b->asset()->blocks.end(),
                        [](auto &v) { return v.state == "minecraft:gold_block"; }) == 32,
          "replacement affects exactly intersecting existing cells");
    b->undo();
    check(b->asset()->toJson() == beforeReplace, "replacement is one atomic undo");
    auto advancedProject = [&](QVector3D p) {
        auto q = av->viewProjection() * QVector4D(p + b->worldOffset(), 1);
        return av->mapToScene({(q.x() / q.w() + 1) * av->width() / 2, (1 - q.y() / q.w()) * av->height() / 2})
            .toPoint();
    };
    av->builderView("top");
    QTest::qWait(80);
    {
        // Boundary at x=0, including negative coordinates and a remote tile.
        wb::StructureAsset fixture;
        fixture.modelOrigin = {-1, 0, 0};
        for (int x : {0, 1, 40})
            fixture.blocks.push_back({x, 0, 0, "minecraft:stone"});
        auto tiles = wb::makeSculptCache();
        auto world = av->editor()->world();
        auto before = wb::sculptMeshes(*tiles, world, fixture, {}, 384);
        auto after = wb::sculptMeshes(*tiles, world, fixture, {{{0, 0, 0}, QString()}}, 384);
        check(before.size() == 3 && after.size() == 2 && before.back() == after.back() &&
                  before.front()->opaque.size() == 30 && after.front()->opaque.size() == 36,
              "carving across zero exposes the adjacent tile and reuses distant geometry");
        auto restored = wb::sculptMeshes(*tiles, world, fixture, {}, 384);
        check(restored.size() == 3 && restored.front()->opaque.size() == 30,
              "moving a brush back restores shared faces");
    }
    if (qEnvironmentVariableIsSet("WB_SCULPT_BENCH")) {
        b->setTool("sculpt");
        write("shape",
              {{"shape", "cuboid"}, {"size", QJsonArray{96, 24, 96}}, {"position", QJsonArray{0, 4, 0}}});
        b->setTool("sculpt");
        av->builderView("top");
        QTest::qWait(1000);
        const auto count = b->asset()->blocks.size();
        QElapsedTimer clock;
        clock.start();
        const auto largePart = b->asset()->parts.back().id;
        b->selectParts({basePart, largePart}, false);
        check(QTest::qWaitFor([&] { return av->builderSelectionMesh() && !av->builderSelectionBusy(); },
                              15000), "large selection surface ready");
        auto surface = av->builderSelectionMesh();
        b->beginGesture();
        clock.restart();
        for (int step = 1; step <= 24; ++step) {
            b->previewTransform({{"x", step}});
            check(av->buildingMesh() == surface && av->buildingMatrix().map(QVector3D()) == QVector3D(step, 0, 0),
                  "whole drag reuses the original surface at each position");
        }
        const auto moveMs = clock.restart();
        const auto lastRevision = b->revision();
        b->previewTransform({{"x", 24}});
        check(b->revision() == lastRevision, "same snapped move skips redundant refresh");
        b->endGesture(true);
        check(!av->buildingMesh() && b->asset()->blocks.size() == count, "cancel clears the cached transform");
        b->select(largePart);
        b->beginGesture();
        clock.restart();
        b->previewTransform({{"x", 3}});
        check(QTest::qWaitFor([&] { return av->buildingMesh() && !av->buildingPreviewBusy(); }, 15000),
              "partial transform generates a composed mesh");
        const auto partialMs = clock.restart();
        auto partialPreview = av->buildingMesh();
        b->endGesture();
        const auto commitMs = clock.restart();
        checkHandoff(av, partialPreview, "large partial transform persists through upload");
        std::cerr << "TRANSFORM_BENCH " << count << " moves_24_ms " << moveMs << " partial_ready_ms "
                  << partialMs << " commit_ms " << commitMs << " gpu_wait_ms " << clock.elapsed() << std::endl;
        b->undo();
        check(b->asset()->blocks.size() == count, "undo benchmark move");
        clock.restart();
        b->beginGesture();
        for (int i = 0; i < 24; ++i)
            check(
                b->command("sculpt", {{"mode", "carve"},
                                      {"radius", 4},
                                      {"strength", 100},
                                      {"points", QVariantList{QVariant(QVariantList{12 + i * 3, 27, 48})}}}),
                "large stroke");
        auto drag = clock.restart();
        b->endGesture();
        auto release = clock.elapsed();
        std::cerr << "SCULPT_BENCH " << count << " drag_ms " << drag << " commit_ms " << release << " result "
                  << b->asset()->blocks.size() << std::endl;
        check(count == 221248 && b->asset()->blocks.size() == 219622, "same carve as full composition");
        b->undo();
        check(b->asset()->blocks.size() == count, "large stroke undo");
        b->setOption("brushRadius", 4);
        b->setOption("brushStrength", 100);
        b->setOption("sculptMode", "carve");
        av->builderView("top");
        check(QTest::qWaitFor([&] { return !av->editor()->meshBusy(); }, 15000), "large inspector ready");
        QTest::qWait(250);
        const auto first = advancedProject({38.5f, 28, 48.5f});
        const auto second = advancedProject({43.5f, 28, 48.5f});
        clock.restart();
        QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, first);
        check(QTest::qWaitFor([&] { return !av->buildingTiles().empty() && !av->buildingPreviewBusy(); },
                              10000),
              "large mouse stroke builds tiled preview");
        auto waitForFrame = [&] {
            const int frame = av->frameCounter()->load();
            av->update();
            check(QTest::qWaitFor([&] { return av->frameCounter()->load() > frame; }, 5000),
                  "preview submitted to the renderer");
        };
        waitForFrame();
        const auto initial = clock.restart();
        auto previousTiles = av->buildingTiles();
        int reused = 0;
        for (int step = 0; step < 6; ++step) {
            auto destination = advancedProject({43.5f + step * 4, 28, 48.5f});
            clock.restart();
            QTest::mouseMove(window, destination, 1);
            const auto dispatch = clock.elapsed();
            check(QTest::qWaitFor(
                      [&] { return previousTiles != av->buildingTiles() && !av->buildingPreviewBusy(); },
                      10000),
                  "next mouse event refreshes touched tiles");
            const auto ready = clock.elapsed();
            waitForFrame();
            const auto incremental = clock.elapsed();
            reused = 0;
            for (const auto &tile : av->buildingTiles())
                if (std::find(previousTiles.begin(), previousTiles.end(), tile) != previousTiles.end())
                    ++reused;
            std::cerr << "SCULPT_PREVIEW first_ms " << initial << " dispatch_ms " << dispatch << " ready_ms "
                      << ready << " next_ms " << incremental << " reused " << reused << "/"
                      << previousTiles.size() << std::endl;
            previousTiles = av->buildingTiles();
        }
        check(reused > int(previousTiles.size() / 2), "local sculpt reuses distant tiles");
        QTest::keyClick(window, Qt::Key_Escape);
        QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, second);
        check(b->asset()->blocks.size() == count && av->buildingTiles().empty(),
              "large preview cancellation");
        b->undo();
        b->setTool("shape");
        av->builderView("top");
        QTest::qWait(100);
    }
    {
        b->setTool("sculpt");
        write("modifier", {{"operation","add"},{"type","hollow"},{"id",basePart}});
        const auto original = b->asset()->toJson();
        b->beginGesture();
        const QVariantMap dab{{"mode","carve"},{"radius",1},{"strength",100},
                              {"points",QVariantList{QVariant(QVariantList{0,0,0})}}};
        check(b->command("sculpt",dab) && b->command("sculpt",dab) && b->sculptChanges().size()==1,
              "duplicate dabs see the pending removal");
        b->endGesture();
        check(b->asset()->blocks.size()==55, "modified part uses full sculpt commit");
        b->undo();
        check(b->asset()->toJson()==original, "undo restores live modifiers");
        b->undo();
        b->setTool("shape");
    }
    const auto strokeBefore = b->asset()->toJson();
    for (const auto &tool : {"block", "sculpt", "box", "settings"}) {
        b->select(basePart);
        clickTool(QString("builderTool_") + tool);
        av->forceActiveFocus();
        QTest::keyClick(window, Qt::Key_E);
        check(b->tool() == tool && av->gizmoMode() == 1, "rotate retains editing context");
        clickTool("builderTransform2");
        check(b->tool() == tool && av->gizmoMode() == 2, "scale toolbar retains editing context");
        QTest::keyClick(window, Qt::Key_W);
        auto overlay = av->gizmoOverlay();
        auto axes = overlay["axes"].toList();
        check(b->tool() == tool && av->gizmoMode() == 0 && !axes.empty(), "move in current tool");
        auto edge = axes.value(0).toMap()["points"].toList().constLast().toMap();
        QPointF center(overlay["cx"].toDouble(), overlay["cy"].toDouble());
        auto arm = QPointF(edge["x"].toDouble(), edge["y"].toDouble()) - center;
        auto start = av->mapToScene(center + arm * .85).toPoint();
        auto end = av->mapToScene(center + arm * 1.8).toPoint();
        QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, start);
        QTest::mouseMove(window, end, 40);
        check(QTest::qWaitFor([&] { return av->buildingMesh() && !av->buildingPreviewBusy(); }, 5000),
              "auxiliary move previews full geometry");
        const auto movePreview = av->buildingMesh();
        QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, end);
        checkHandoff(av, movePreview, "auxiliary gizmo holds geometry through release");
        check(b->tool() == tool && b->asset()->parts.back().position.x() != 0 &&
              b->asset()->blocks.size() == 64, "drag moves part without applying brush");
        b->undo();
        check(b->asset()->toJson() == strokeBefore, "one undo for move");
        QTest::keyClick(window, Qt::Key_Q);
        check(b->tool() == tool && av->gizmoOverlay()["axes"].toList().empty(), "Q hides auxiliary gizmo");
    }
    clickTool("builderTool_sculpt");
    for (const auto &tip : {"soft","box","round"}) {
        clickTool(QString("tip_")+tip);
        check(b->options()["brush"].toString()==tip,"sculpt tip icon changes footprint");
    }
    for (const auto &mode : {"standard","clay","inflate","pinch","twist","crease","polish","move",
                             "flatten","trim","fill","erode"}) {
        clickTool(QString("sculpt_") + mode);
        check(b->options()["sculptMode"].toString() == mode, "sculpt icon selects mode");
    }
    clickTool("symmetry_x");
    clickTool("symmetry_z");
    check(b->options()["symmetry"].toString()=="xz","combine mirror axes");
    clickTool("symmetry_x");
    clickTool("symmetry_z");
    check(b->options()["symmetry"].toString().isEmpty(),"disable both mirrors");
    clickTool("sculpt_carve");
    check(findTool(window->contentItem(), "sculpt_brushDecay") &&
              findTool(window->contentItem(), "sculptFalloff"),
          "sculpt falloff controls present");
    {
        auto held = [&](int strength, int decay, int curve, int ticks, const QString &mode) {
            b->beginGesture();
            const QVariant point = QVariantList{1, mode == "add" ? 4 : 3, 1};
            for (int pulse = 0; pulse < ticks; ++pulse) {
                QVariantMap dab{{"mode", mode},   {"radius", 2},
                                {"brush", "box"}, {"strength", strength},
                                {"decay", decay}, {"falloff", curve},
                                {"pulse", pulse}, {"points", QVariantList{point, point}}};
                check(b->command("sculpt", dab) && b->command("sculpt", dab),
                      "multiple interpolated samples per time slice");
            }
            auto changes = b->sculptChanges();
            b->endGesture(true);
            return changes;
        };
        auto slow = held(25, 0, 0, 4, "carve");
        auto fast = held(100, 0, 0, 4, "carve");
        check(slow.size() == 9 && fast.size() == 36 && held(25, 0, 0, 16, "carve") == fast,
              "quarter speed removes uniform layers and catches up over four times the duration");
        for (int x = 0; x < 3; ++x)
            for (int z = 0; z < 3; ++z)
                check(slow.contains({x, 3, z}), "weak brush leaves no random holes");
        check(held(25, 0, 0, 4, "add").size() == 9 && held(100, 0, 0, 4, "add").size() == 36,
              "addition uses the same rate");
        check(held(100, 100, 0, 1, "carve").size() == 1 && held(100, 100, 0, 2, "carve").size() == 10 &&
                  held(100, 100, 2, 5, "add").size() == 13 && held(100, 100, 1, 1, "carve").size() == 9,
              "linear, smooth and constant edge profiles");
        check(held(25, 0, 0, 4, "standard").size() == 9 && held(100, 0, 0, 4, "standard").size() > 9,
              "standard follows the moving surface at a rate determined by strength");
        check(held(25,0,0,1,"paint").empty(), "weak paint waits for coverage");
        check(held(25,0,0,4,"inflate")==held(100,0,0,1,"inflate"),
              "weak inflation catches up without a sparse shell");
        check(held(25,0,0,4,"erode")==held(100,0,0,1,"erode"),
              "strength does not change erosion support rules");
        check(b->asset()->toJson() == strokeBefore, "cancel drops fractional work and preview");
    }
    b->setOption("brushRadius", 1);
    b->setOption("brushStrength", 100);
    av->builderView("top");
    QTest::qWait(120);
    auto strokeStart = advancedProject({.5f, 4, .5f});
    auto strokeEnd = advancedProject({2.5f, 4, .5f});
    b->setOption("brushStrength", 25);
    b->setOption("brushDecay", 60);
    av->forceActiveFocus();
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, strokeStart);
    check(QTest::qWaitFor([&] { return b->sculptChanges().size() >= 2; }, 2200),
          "holding still continues carving at low strength");
    bool dualRing = false;
    for (auto item : av->builderOverlay())
        if (item.toMap()["brush"].toBool() && !item.toMap()["core"].toList().empty())
            dualRing = true;
    check(dualRing, "viewport projects both falloff outlines");
    QTest::keyClick(window, Qt::Key_Escape);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, strokeStart);
    check(b->asset()->toJson() == strokeBefore, "escape cancels held stroke");
    b->setOption("brushStrength", 100);
    b->setOption("brushDecay", 40);
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, strokeStart);
    QTest::mouseMove(window, strokeEnd, 40);
    check(QTest::qWaitFor([&] { return av->buildingMesh() && !av->buildingPreviewBusy(); }, 5000),
          "continuous sculpt shows actual voxel preview");
    window->grabWindow().save(QCoreApplication::applicationDirPath() + "/builder-evidence/sculpt.png");
    const auto lastStrokeMesh = av->buildingMesh();
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, strokeEnd);
    check(b->asset()->blocks.size() < 63, "continuous carve removes multiple cells");
    auto commit = av->editor()->revision();
    check(av->renderMetrics()->renderedSourceRevision.load() >= commit ||
              (av->buildingMesh() == lastStrokeMesh && av->buildingCommit() == commit),
          "release retains the visible stroke while the inspector rebuilds");
    check(QTest::qWaitFor([&] { return av->renderMetrics()->renderedSourceRevision.load() >= commit &&
                                      !av->buildingMesh(); }, 10000),
          "the committed frame takes over from the sculpt preview");
    b->undo();
    check(b->asset()->toJson() == strokeBefore, "one undo restores entire parametric shape");
    clickTool("sculpt_move");
    b->setOption("brushRadius", 2);
    av->builderView("top");
    QTest::qWait(100);
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, strokeStart);
    QTest::mouseMove(window, strokeStart-QPoint(80,0), 40);
    check(!b->sculptChanges().empty() && b->asset()->toJson() == strokeBefore,
          "move previews a nonempty deformation without mutating the stored part");
    QTest::keyClick(window,Qt::Key_Escape);
    QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,strokeStart-QPoint(80,0));
    check(b->asset()->toJson()==strokeBefore, "escape cancels local deformation");
    clickTool("builderTool_shape");
    av->builderView("top");
    QTest::qWait(100);
    auto dragIcon = [&](QString type, QPoint target) {
        QTest::qWait(70);
        auto icon = findTool(window->contentItem(), "builderShape_" + type);
        check(icon && icon->isVisible(), "shape icon exists");
        auto start = icon->mapToScene({icon->width() / 2, icon->height() / 2}).toPoint();
        QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, start);
        QTest::mouseMove(window, target, 50);
        QTest::qWait(50);
    };
    auto to = advancedProject({-2, 0, -2});
    b->setOption("state", "minecraft:gold_block");
    dragIcon("cylinder", to);
    QTest::keyClick(window, Qt::Key_Escape);
    QTest::mouseMove(window, to + QPoint(2, 1), 30);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, to);
    check(b->asset()->parts.size() == partCount, "Escape cancels toolbar drag through release");
    dragIcon("cylinder", to);
    check(!b->drawing() && b->asset()->parts.size() == partCount, "drag has no draft mutation");
    check(QTest::qWaitFor([&] { return av->buildingMesh() && !av->buildingPreviewBusy(); }, 10000),
          "live cylinder generates an actual voxel mesh before commit");
    check(av->buildingMesh()->opaque.size() > 24, "voxel preview includes block faces");
    auto previewFrame = av->frameCounter()->load();
    av->update();
    check(QTest::qWaitFor([&] { return av->frameCounter()->load() > previewFrame; }, 5000),
          "voxel preview rendered");
    check(window->grabWindow().save(QCoreApplication::applicationDirPath() +
                                    "/builder-evidence/live-shape.png"),
          "capture live shape surface");
    const auto dropPreview = av->buildingMesh();
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, to);
    checkHandoff(av, dropPreview, "toolbar cylinder stays visible through release");
    check(!b->drawing() && b->asset()->parts.size() == partCount + 1 &&
              b->selected().contains(b->asset()->parts.back().id),
          "toolbar drop selects new part");
    const auto originalCylinder = b->asset()->parts.back();
    check(originalCylinder.shape == "cylinder", "draw creates parametric cylinder");
    check(originalCylinder.blocks[0].state == "minecraft:gold_block", "initial gold cylinder");
    clickTool("builderPartMaterial");
    auto partPicker = findTool(window->contentItem(), "builderPartMaterialResults");
    check(partPicker && partPicker->isVisible() && partPicker->height() > 200, "material popup visible");
    auto partSearch = findTool(window->contentItem(), "builderPartMaterialSearch");
    check(partSearch, "material search in details");
    partSearch->forceActiveFocus();
    for (auto key : QByteArray("shitou"))
        QTest::keyClick(window, key);
    check(QTest::qWaitFor([&] { return findTool(partPicker, "builderPartMaterialChoice_minecraft:stone") != nullptr; }, 2000), "material search matches Chinese pinyin");
    window->grabWindow().save(QCoreApplication::applicationDirPath() + "/builder-evidence/part-material.png");
    auto stoneChoice = findTool(partPicker, "builderPartMaterialChoice_minecraft:stone");
    check(stoneChoice && stoneChoice->isVisible(), "choose stone from part details");
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                      stoneChoice->mapToScene({stoneChoice->width() / 2, stoneChoice->height() / 2}).toPoint());
    check(b->asset()->parts.back().blocks[0].state == "minecraft:stone" &&
              b->asset()->parts.back().shape == "cylinder", "part material preserves editable cylinder");
    auto detailTile = findTool(window->contentItem(), "partMaterialPreview");
    check(detailTile && detailTile->isVisible() && !detailTile->property("source").toUrl().isEmpty() &&
              detailTile->property("source").toUrl() == QUrl(editor.blockCatalog("stone")[0].toMap()["thumbnail"].toString()),
          "part details show the selected catalog texture");
    b->undo();
    check(b->asset()->parts.back() == originalCylinder, "one undo restores cylinder material");
    clickTool("builderTool_select");
    b->setOption("shape", "cuboid");
    av->builderView("front");
    QTest::qWait(80);
    auto cylinderHandle = [&](QString key) {
        for (const auto &item : av->builderOverlay()) {
            const auto h = item.toMap();
            if (h["key"] == originalCylinder.id + ":" + key)
                return h;
        }
        return QVariantMap{};
    };
    const auto cylinderTop = cylinderHandle("top");
    check(!cylinderTop.isEmpty(), "cylinder top in part mode");
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                      av->mapToScene({cylinderTop["x"].toDouble(), cylinderTop["y"].toDouble()}).toPoint());
    // Allow the details panel and its viewport to settle before projecting
    // the handle. Use an interior point of the axis, away from edge overlays.
    QSignalSpy controlFrame(window, &QQuickWindow::frameSwapped);
    window->update();
    check(QTest::qWaitFor([&]{return !controlFrame.empty();}), "cylinder controls rendered");
    QPoint topAxis;
    for (auto item : av->builderControlGizmo()["axes"].toList()) {
        auto axis = item.toMap();
        if (axis["axis"].toInt() == 1) {
            const auto points=axis["points"].toList();
            const auto a=points.first().toMap(), z=points.last().toMap();
            const QPointF start(a["x"].toDouble(), a["y"].toDouble());
            const QPointF end(z["x"].toDouble(), z["y"].toDouble());
            topAxis = av->mapToScene(start + (end-start)*.75).toPoint();
        }
    }
    check(!topAxis.isNull(), "cylinder Y axis available");
    QTest::mouseMove(window, topAxis);
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, topAxis);
    check(av->builderControlGizmo()["dragging"].toBool() && av->builderControlGizmo()["axis"].toInt()==1,
          "cylinder Y handle captures drag");
    QTest::mouseMove(window, topAxis - QPoint(0, 45), 50);
    check(QTest::qWaitFor([&] { return av->buildingMesh() && !av->buildingPreviewBusy(); }, 5000),
          "part mode previews before release");
    check(b->asset()->parts.back() == originalCylinder, "part preview preserves original until release");
    const auto cylinderPreview = av->buildingMesh();
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, topAxis - QPoint(0, 45));
    checkHandoff(av, cylinderPreview, "cylinder control stays visible through release");
    clickTool("builderTool_shape");
    auto adjusted = b->asset()->parts.back();
    window->grabWindow().save(QCoreApplication::applicationDirPath() + "/builder-evidence/cylinder-result.png");
    check(adjusted.shape == "cylinder" && adjusted.shapeSize.y() != originalCylinder.shapeSize.y() &&
              b->options()["shape"] == "cylinder" && !cylinderHandle("size0").isEmpty() &&
              !cylinderHandle("size2").isEmpty() && !cylinderHandle("top").isEmpty() &&
              cylinderHandle("f01").isEmpty(), "return to cylinder after dragging in part mode");
    b->undo();
    check(b->asset()->parts.back() == originalCylinder, "cylinder drag undoes in one step");
    b->redo();
    check(b->asset()->parts.back() == adjusted, "cylinder recipe redo");
    b->undo();
    av->builderView("top");
    QTest::qWait(80);
    auto radial = cylinderHandle("size0");
    check(!radial.empty(), "cylinder has local X diameter handle");
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                      av->mapToScene({radial["x"].toDouble(), radial["y"].toDouble()}).toPoint());
    QPoint radiusAxis;
    for (auto item : av->builderControlGizmo()["axes"].toList()) {
        auto axis = item.toMap();
        if (axis["axis"].toInt() == 0) {
            auto end = axis["points"].toList().last().toMap();
            radiusAxis = av->mapToScene({end["x"].toDouble(), end["y"].toDouble()}).toPoint();
        }
    }
    check(!radiusAxis.isNull(), "diameter drag axis");
    auto radiusEnd = radiusAxis + QPoint(70, 0);
    QTest::mousePress(window, Qt::LeftButton, Qt::ShiftModifier, radiusAxis);
    QTest::mouseEvent(QTest::MouseMove, window, Qt::NoButton, Qt::ShiftModifier, radiusEnd, 40);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::ShiftModifier, radiusEnd);
    auto circular = b->asset()->parts.back().shapeSize;
    check(circular.x() != originalCylinder.shapeSize.x() && circular.x() == circular.z() &&
              circular.y() == originalCylinder.shapeSize.y(), "Shift preserves round base without changing height");
    b->undo();
    check(b->asset()->parts.back() == originalCylinder, "undo round drag");
    b->undo();
    av->builderView("top");
    QTest::qWait(80);
    dragIcon("wall", to);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, to);
    check(b->asset()->parts.size() == partCount + 1 && b->asset()->parts.back().shape == "wall" &&
              b->asset()->parts.back().shapeSize == QVector3D(6, 6, 1), "wall starts one block thick");
    b->undo();
    b->setTool("block");
    av->builderView("top");
    QTest::qWait(80);
    auto blank = av->mapToScene({10, 10}).toPoint();
    QTest::mouseMove(window, blank, 30);
    QTest::qWait(30);
    bool ground = !av->builderGroundVertices().empty(), hover = false;
    for (auto v : av->builderOverlay()) {
        auto o = v.toMap();
        check(o["id"] != "editing-ground", "ground is not painted over model in a 2D layer");
        hover |= o["id"] == "placement-hover";
    }
    check(ground && !hover, "finite visible ground leaves outside screen area unpickable");
    auto blankBefore = b->asset()->toJson();
    QTest::mouseClick(window, Qt::RightButton, Qt::NoModifier, blank);
    b->setTool("shape");
    b->select(basePart);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, blank);
    check(!b->drawing() && b->asset()->toJson() == blankBefore,
          "blank space cannot place block or start shape");
    check(b->selected().empty(), "shape blank click clears selected part");
    b->setTool("block");
    QTest::qWait(50);
    clickTool("builderShape_cylinder");
    check(b->options()["blockShape"] == "cylinder", "block preset icons select independent block recipe");
    auto subtractTool = findTool(window->contentItem(), "builderMode_subtract");
    check(!subtractTool || !subtractTool->isVisible(), "block toolbar omits subtract switch");
    window->requestActivate();
    av->forceActiveFocus();
    check(QTest::qWaitFor([&] { return window->isActive() && av->hasActiveFocus(); }, 5000),
          "block preview viewport has keyboard focus");
    auto bp = advancedProject({.5f, 4, .5f}), ep = advancedProject({2.5f, 4, 2.5f});
    QTest::mouseClick(window, Qt::RightButton, Qt::NoModifier, bp);
    QTest::mouseMove(window, ep, 40);
    check(b->drawing(), "real tab begins block preset");
    QTest::mousePress(window, Qt::RightButton, Qt::NoModifier, ep);
    QTest::qWait(300);
    QTest::mouseRelease(window, Qt::RightButton, Qt::NoModifier, ep);
    check(b->drawing() && b->asset()->toJson() == blankBefore,
          "right navigation during block preview does not commit or cancel");
    check(QTest::qWaitFor([&] { return av->buildingMesh() && !av->buildingPreviewBusy(); }, 10000),
          "real block preview ready");
    auto coloredFrame = av->frameCounter()->load();
    av->update();
    check(QTest::qWaitFor([&] { return av->frameCounter()->load() > coloredFrame; }, 5000),
          "real block preview rendered");
    check(window->grabWindow().save(QCoreApplication::applicationDirPath() +
                                    "/builder-evidence/block-shape-tab.png"),
          "capture real block preset tab");
    QTest::keyClick(window, Qt::Key_Escape);
    b->setOption("blockShape", "block");
    b->setTool("shape");
    write("shape", {{"shape", "cuboid"}, {"position", QJsonArray{1, -4, 1}}, {"size", QJsonArray{1, 4, 1}}});
    check(b->asset()->modelOrigin.y() == -4, "roots can extend below the pivot ground");
    check(QTest::qWaitFor([&] { return !editor.assetInspector()->meshBusy(); }, 10000),
          "root preview settles");
    auto worldPoint = QVector3D(1, -4, 1) + b->worldOffset();
    check(editor.assetInspector()->world().generated->cells.contains(editor.assetInspector()->world().key(
              int(worldPoint.x()), int(worldPoint.y()), int(worldPoint.z()))),
          "below-ground root exists in rendered voxel index");
    b->undo();
    write("shape", {{"shape", "cone"}, {"position", QJsonArray{8, 0, 0}}, {"size", QJsonArray{8, 8, 8}}});
    auto coneId = b->asset()->parts.back().id;
    b->select(coneId);
    b->setTool("shape");
    av->builderView("front");
    QTest::qWait(80);
    QVariantMap apex;
    for (auto item : av->builderOverlay()) {
        auto h = item.toMap();
        if (h["handle"].toBool() && h["id"] == coneId && h["key"].toString().endsWith(":v32"))
            apex = h;
    }
    check(!apex.empty(), "cone exposes its actual apex control");
    auto ap = av->mapToScene({apex["x"].toDouble(), apex["y"].toDouble()}).toPoint();
    auto coneBefore = b->asset()->toJson();
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, ap);
    check(!b->gestureActive() && b->asset()->toJson() == coneBefore,
          "selecting apex alone does not mutate geometry");
    QPoint axisStart;
    for (auto item : av->builderControlGizmo()["axes"].toList()) {
        auto g = item.toMap();
        if (g["axis"].toInt() == 0) {
            auto pt = g["points"].toList().back().toMap();
            axisStart = av->mapToScene({pt["x"].toDouble(), pt["y"].toDouble()}).toPoint();
        }
    }
    check(!axisStart.isNull(), "apex selection exposes X axis");
    auto axisEnd = axisStart + QPoint(70, 0);
    window->requestActivate();
    check(QTest::qWaitForWindowActive(window), "deformation window active for native pointer movement");
    av->forceActiveFocus();
    QTest::mouseMove(window, axisStart, 20);
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, axisStart);
    QTest::mouseMove(window, axisEnd, 40);
    check(b->gestureActive() && b->asset()->toJson() == coneBefore,
          "apex drag previews without rebuilding committed geometry");
    const bool deformationReady = QTest::qWaitFor(
        [&] { return av->buildingMesh() && !av->buildingPreviewBusy(); }, 10000);
    if (!deformationReady)
        qWarning() << "DEFORMATION DIAGNOSTIC" << window->isActive() << av->hasActiveFocus()
                   << b->gestureActive() << av->buildingPreviewBusy() << bool(av->buildingMesh())
                   << axisStart << axisEnd;
    check(deformationReady, "deformation produces actual voxel preview before release");
    const auto conePreview = av->buildingMesh();
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, axisEnd);
    checkHandoff(av, conePreview, "cone control stays visible through release");
    check(!b->asset()->parts.back().shapeVertices.empty() && b->asset()->toJson() != coneBefore,
          "axis drag commits eccentric cone geometry");
    check(QTest::qWaitFor(
              [&] {
                  return !editor.assetInspector()->meshBusy() &&
                         av->renderMetrics()->renderedMeshRevision.load() ==
                             editor.assetInspector()->scene()->revision;
              },
              10000),
          "deformed cone mesh has reached the renderer");
    QTest::qWait(80);
    check(window->grabWindow().save(QCoreApplication::applicationDirPath() +
                                    "/builder-evidence/deformed-cone.png"),
          "capture deformed cone controls");
    b->undo();
    check(b->asset()->toJson() == coneBefore, "apex deformation undoes in one step");
    av->resetCamera();
    QTest::qWait(80);
    for (auto v : av->builderOverlay()) {
        auto h = v.toMap();
        if (h["handle"].toBool() && h["id"] == coneId && h["key"].toString().endsWith(":v32"))
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                              av->mapToScene({h["x"].toDouble(), h["y"].toDouble()}).toPoint());
    }
    auto controls = av->builderControlGizmo();
    check(controls["axes"].toList().size() == 3, "free apex offers three axes");
    bool shortened = false;
    for (auto v : controls["axes"].toList()) {
        auto points = v.toMap()["points"].toList();
        auto a = points.front().toMap(), z = points.back().toMap();
        auto length = QLineF(QPointF(a["x"].toDouble(), a["y"].toDouble()),
                             QPointF(z["x"].toDouble(), z["y"].toDouble())).length();
        check(length >= 15.99 && length <= 82.01, "semantic arrows stay usable and bounded");
        shortened |= length < 80;
    }
    check(shortened, "oblique view foreshortens the receding axis");
    check(!controls["planes"].toList().empty(), "free apex offers dual-axis plane pads");
    auto plane = controls["planes"].toList().front().toMap();
    QPointF pad;
    for (auto v : plane["points"].toList()) {
        auto p = v.toMap();
        pad += QPointF(p["x"].toDouble(), p["y"].toDouble());
    }
    pad /= 4;
    auto padStart = av->mapToScene(pad).toPoint(), padEnd = padStart + QPoint(50, -45);
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, padStart);
    QTest::mouseMove(window, padEnd, 40);
    check(b->gestureActive() && av->builderControlGizmo()["axis"].toInt() == plane["axis"].toInt(),
          "plane pad begins dual-axis drag");
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, padEnd);
    check(b->asset()->toJson() != coneBefore, "plane drag deforms cone");
    b->undo();
    check(b->asset()->toJson() == coneBefore, "plane drag is one undo");
    b->redo();
    auto deformed = b->asset()->toJson();
    check(b->save(), "save deformed mesh recipe");
    b->discard(advanced);
    check(b->open(advanced) && b->asset()->toJson() == deformed, "deformed shape survives save and reopen");
    b->setTool("select");
    b->select(basePart);
    check(b->command("pivot", {{"position", QVariantList{7, 2, 6}}}), "offset part pivot fixture");
    auto findPart = [&](QString partId) {
        for (auto p : b->asset()->parts)
            if (p.id == partId)
                return p;
        return wb::StructurePart{};
    };
    auto originalPart = findPart(basePart);
    auto localPivot = wb::partPivot(originalPart);
    auto pivot = wb::partMatrix(originalPart).map(localPivot);
    QVector3D pos, rot, scale;
    check(b->transform(pos, rot, scale) && pos == pivot + b->worldOffset(),
          "part gizmo is anchored at its own pivot");
    b->beginGesture();
    b->previewTransform({{"rotationY", 90}, {"scaleX", 2}});
    check((wb::partMatrix(findPart(basePart)).map(localPivot) - pivot).length() < .001f,
          "rotation and scale preserve the part pivot exactly");
    check(QTest::qWaitFor([&] { return av->buildingMesh() && !av->buildingPreviewBusy(); }, 5000),
          "rotation and scaling preview the complete asset");
    auto rotationPreview = av->buildingMesh();
    b->endGesture();
    checkHandoff(av, rotationPreview, "rotation and scale survive release");
    auto committed = findPart(basePart);
    check(committed.scale == QVector3D(1,1,1) &&
          committed.shapeSize.x() == originalPart.shapeSize.x()*2 &&
          (wb::partMatrix(committed).map(wb::partPivot(committed))-pivot).length()<.001f,
          "part scale becomes editable shape dimensions with the same pivot");
    b->undo();
    check(findPart(basePart) == originalPart, "pivot transform undoes exactly");
    b->setTool("shape");
    b->beginGesture();
    b->previewTransform({{"scaleX", .75}});
    check(QTest::qWaitFor([&] { return av->buildingMesh() && !av->buildingPreviewBusy(); }, 5000),
          "fractional shape scale has a voxel preview");
    auto scalePreview = av->buildingMesh();
    b->endGesture();
    checkHandoff(av, scalePreview, "fractional shape scale survives release");
    check(findPart(basePart).shapeSize.x() == std::round(originalPart.shapeSize.x() * .75) &&
              findPart(basePart).scale.x() == 1, "shape gizmo scales to individual voxel steps");
    b->undo();
    b->setTool("select");
    write("shape", {{"shape", "pyramid"},
                    {"position", QJsonArray{0, 0, 9}},
                    {"size", QJsonArray{8, 8, 8}},
                    {"sides", 5}});
    auto pyramidId = b->asset()->parts.back().id;
    b->setTool("shape");
    b->select(pyramidId);
    QTest::qWait(60);
    auto sideControl = findTool(window->contentItem(), "builderSelectedSides");
    check(sideControl && sideControl->isVisible(), "selected pyramid has a side-count control in details");
    auto beforeSides = findPart(pyramidId);
    QTest::mouseClick(
        window, Qt::LeftButton, Qt::NoModifier,
        sideControl->mapToScene({sideControl->width() - 10, sideControl->height() / 2}).toPoint());
    check(findPart(pyramidId).shapeSides == 6 && findPart(pyramidId).blocks != beforeSides.blocks,
          "details spinbox changes pyramid topology and voxels");
    b->undo();
    check(findPart(pyramidId) == beforeSides, "side-count change undoes exactly");
    write("shape", {{"shape", "polygon"},
                    {"position", QJsonArray{10, 0, 10}},
                    {"size", QJsonArray{8, 8, 8}},
                    {"sides", 5}});
    auto polygonId = b->asset()->parts.back().id;
    write("shapeParameters", {{"id", polygonId}, {"sides", 7}});
    check(findPart(polygonId).shapeSides == 7, "stdio MCP can edit polygon side count");
    {
        av->forceActiveFocus();
        b->select(pyramidId);
        b->select(polygonId, true);
        const auto before = *b->asset();
        QTest::keyClick(window, Qt::Key_C, Qt::ControlModifier);
        av->setGizmoMode(0);
        av->builderView("perspective");
        QTest::qWait(100);
        auto group = av->gizmoOverlay();
        const auto origin = av->mapToScene({group["cx"].toDouble(), group["cy"].toDouble()}).toPoint();
        const auto destination = origin + QPoint(62, 0);
        auto altMove = [&] {
            QTest::mousePress(window, Qt::LeftButton, Qt::AltModifier, origin);
            QTest::mouseMove(window, destination, 40);
            check(QTest::qWaitFor([&]{ return b->asset()->parts.size() == before.parts.size() + 2; }, 1500),
                  "Alt move previews both parts");
            check(QTest::qWaitFor([&]{ return av->additivePreview() && av->renderMetrics()->previewCopies > 0; }, 3000),
                  "Alt preview draws solid parts over the unchanged original");
        };
        altMove();
        QTest::keyClick(window, Qt::Key_Escape);
        QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, destination);
        check(*b->asset() == before && b->selected().contains(polygonId), "Alt cancel restores originals");
        altMove();
        QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, destination);
        check(b->asset()->parts.size() == before.parts.size() + 2 && b->selected().size() == 2 &&
              !b->selected().contains(polygonId) && b->asset()->parts.back().position != before.parts.back().position,
              "Alt move selects new parts only");
        b->undo();
        check(*b->asset() == before, "one undo removes duplicated parts");
        QTest::keyClick(window, Qt::Key_V, Qt::ControlModifier);
        check(b->asset()->parts.size() == before.parts.size() + 2 && b->selected().size() == 2 &&
              !b->selected().contains(polygonId) && b->asset()->parts.back().shapeSides == 7,
              "Ctrl+C/V creates independent editable shape parts");
        auto position = b->asset()->parts.back().position;
        QTest::keyClick(window, Qt::Key_X, Qt::ControlModifier);
        check(*b->asset() == before && b->selected().empty(), "cut removes both copies");
        QTest::keyClick(window, Qt::Key_V, Qt::ControlModifier);
        check(b->asset()->parts.back().position == position, "cut and paste preserve part position");
        b->undo();
        b->undo();
        b->undo();
        check(*b->asset() == before, "three edits undo cleanly");
    }
    b->select(polygonId);
    b->setTool("shape");
    av->builderView("perspective");
    QTest::qWait(100);
    const auto polygonBefore = findPart(polygonId);
    const auto originalMesh = wb::shapeSurface(polygonBefore);
    auto mesh = originalMesh;
    {
        auto handle = [&](int index) {
            for (const auto &item : av->builderOverlay()) {
                const auto h = item.toMap();
                if (h["key"] == polygonId + ":v" + QString::number(index))
                    return av->mapToScene({h["x"].toDouble(), h["y"].toDouble()}).toPoint();
            }
            return QPoint{};
        };
        const auto a = handle(7), c = handle(10);
        check(!a.isNull() && !c.isNull(), "two polygon controls visible");
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, a);
        QTest::mouseClick(window, Qt::LeftButton, Qt::ShiftModifier, c);
        auto countPicked = [&] {
            int count = 0;
            for (const auto &item : av->builderOverlay())
                count += item.toMap()["handle"].toBool() && item.toMap()["selected"].toBool();
            return count;
        };
        check(countPicked() == 2, "Shift adds a second polygon control");
        auto checkCenter = [&](std::initializer_list<int> indices) {
            QVector3D sum;
            for (int i : indices)
                sum += originalMesh.vertices[i];
            auto center = wb::partMatrix(polygonBefore).map(sum / float(indices.size())) + b->worldOffset();
            auto ndc = (av->viewProjection() * QVector4D(center, 1)).toVector3DAffine();
            QPointF expected((1 + ndc.x()) * av->width() / 2, (1 - ndc.y()) * av->height() / 2);
            auto gizmo = av->builderControlGizmo();
            QPointF origin(gizmo["cx"].toDouble(), gizmo["cy"].toDouble());
            check(gizmo["active"].toBool() && QLineF(origin, expected).length() < .5,
                  "shape gizmo follows the projected 3D centroid after changing selection");
        };
        checkCenter({7, 10});
        auto third = handle(12);
        QTest::mouseClick(window, Qt::LeftButton, Qt::ShiftModifier, third);
        checkCenter({7, 10, 12});
        QTest::mouseClick(window, Qt::LeftButton, Qt::ShiftModifier, third);
        checkCenter({7, 10});
        QTest::mouseClick(window, Qt::LeftButton, Qt::ShiftModifier, c);
        check(countPicked() == 1, "Shift toggles off a selected control");
        checkCenter({7});
        QTest::mouseClick(window, Qt::LeftButton, Qt::ShiftModifier, c);
        QPoint start;
        for (auto item : av->builderControlGizmo()["axes"].toList()) {
            auto axis = item.toMap();
            if (axis["axis"].toInt() != 1) continue;
            auto pt = axis["points"].toList().back().toMap();
            start = av->mapToScene({pt["x"].toDouble(), pt["y"].toDouble()}).toPoint();
        }
        check(!start.isNull(), "group control axis available");
        auto end = start - QPoint(0, 45);
        QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, start);
        QTest::mouseMove(window, end, 40);
        QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, end);
        auto moved = wb::shapeSurface(findPart(polygonId));
        auto delta = moved.vertices[7] - mesh.vertices[7];
        check(delta.y() > 0 && moved.vertices[10] - mesh.vertices[10] == delta &&
              moved.vertices[9] == mesh.vertices[9], "group drag affects just the chosen vertices");
        b->undo();
        check(findPart(polygonId) == polygonBefore, "one undo restores both polygon vertices");
    }
    mesh.vertices[1] += QVector3D(2, 0, -2);
    mesh.vertices[8] += QVector3D(-1, 2, 3);
    QJsonArray vertices;
    for (auto p : mesh.vertices)
        vertices.append(QJsonArray{p.x(), p.y(), p.z()});
    write("shapeVertices", {{"id", polygonId}, {"vertices", vertices}});
    check(findPart(polygonId).shapeVertices == mesh.vertices,
          "stdio MCP applies independent irregular polygon controls");
    auto beforeInvalid = b->asset()->toJson();
    vertices[0] = QJsonArray{"bad", 0, 0};
    bridge.call(
        "creation",
        {{"action", "model"},
         {"operation", "shapeVertices"},
         {"data",
          QJsonObject{{"id", polygonId}, {"vertices", vertices}, {"draft_revision", double(b->revision())}}},
         {"expected_revision", double(editor.revision())}},
        true);
    check(b->asset()->toJson() == beforeInvalid, "invalid vertex command rejects atomically over real stdio");

    auto modifiersAsset = b->create("Modifier workflow", "open");
    check(QMetaObject::invokeMethod(window, "openAsset", Q_ARG(QVariant, modifiersAsset)),
          "open modifier workflow tab");
    QTest::qWait(100);
    write("shape", {{"shape", "cuboid"}, {"size", QJsonArray{4, 4, 4}}, {"position", QJsonArray{0, 0, 0}}});
    auto modifierPart = b->asset()->parts.back().id;
    b->select(modifierPart);
    b->setTool("select");
    QTest::qWait(80);
    auto positionField = findTool(window->contentItem(), "builderPart_position_0");
    check(positionField, "part position field");
    auto beforeNumeric = b->asset()->toJson();
    auto numericStart =
        positionField->mapToScene({positionField->width() / 2, positionField->height() / 2}).toPoint();
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, numericStart);
    QTest::mouseMove(window, numericStart + QPoint(15, 0), 40);
    QTest::mouseMove(window, numericStart + QPoint(30, 0), 40);
    auto *numericView = qobject_cast<Viewport *>(findTool(window->contentItem(), "assetPreviewViewport"));
    check(numericView && QTest::qWaitFor([&] {
              return numericView->buildingMesh() && !numericView->buildingPreviewBusy();
          }, 5000), "numeric scrub shows composed geometry");
    auto numericMesh = numericView->buildingMesh();
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, numericStart + QPoint(30, 0));
    checkHandoff(numericView, numericMesh, "numeric scrub retains the last preview");
    check(!b->gestureActive() && b->asset()->toJson() != beforeNumeric, "numeric transform scrub completes");
    b->undo();
    check(b->asset()->toJson() == beforeNumeric, "numeric transform scrub undoes in one step");
    auto details = findTool(window->contentItem(), "builderDetailsScroll");
    check(details, "details has independent scrolling");
    auto *track = findTool(details, "verticalTrack");
    check(track && track->height() >= details->height() - 1 && track->width() > 0 &&
          std::abs(track->x() + track->width() - details->width()) <= 1 && track->isVisible(),
          "details scrollbar stays visible along the full right edge");
    auto scroll = details->property("contentItem").value<QObject *>();
    auto scrollDown = [&] {
        if (scroll)
            scroll->setProperty("contentY", std::max(0., scroll->property("contentHeight").toDouble() -
                                                             scroll->property("height").toDouble()));
        QTest::qWait(80);
    };
    scrollDown();
    clickTool("builderAddModifier");
    check(window->grabWindow().save(QCoreApplication::applicationDirPath() +
                                    "/builder-evidence/modifier-menu.png"),
          "capture modifier menu");
    QTest::keyClick(window, Qt::Key_Escape);
    check(b->asset()->parts.back().modifiers.empty(), "dismiss modifier menu without changing the part");
    clickTool("builderAddModifier");
    clickTool("builderAddArrayModifier");
    check(b->asset()->parts.back().modifiers.size() == 1 && b->asset()->blocks.size() == 128,
          "native add modifier produces array without new part");
    auto modifierId = b->asset()->parts.back().modifiers.front().id;
    clickTool("modifierFold_0");
    check(!findTool(window->contentItem(), "builderArrayCount")->isVisible() &&
              b->asset()->blocks.size() == 128, "folding keeps array enabled");
    clickTool("builderAddModifier");
    clickTool("builderAddMirrorModifier");
    check(b->asset()->parts.back().modifiers.size() == 2 && b->asset()->blocks.size() == 256,
          "native mirror stacked on array");
    b->undo();
    clickTool("modifierFold_0");
    write("modifier",
          {{"id", modifierPart}, {"modifierId", modifierId}, {"operation", "update"}, {"count", 3}});
    check(b->asset()->blocks.size() == 192 && b->asset()->parts.size() == 2,
          "MCP changes array count while retaining component");
    write("modifier",
          {{"id", modifierPart}, {"modifierId", modifierId}, {"operation", "update"}, {"enabled", false}});
    check(b->asset()->blocks.size() == 64, "disabled array restores source geometry");
    write("undo");
    check(b->asset()->blocks.size() == 192, "undo restores enabled modifier");
    auto validModifier = b->asset()->toJson();
    check(!b->command(
              "modifier",
              {{"id", modifierPart}, {"modifierId", modifierId}, {"operation", "update"}, {"count", 999}}) &&
              b->asset()->toJson() == validModifier,
          "invalid modifier update leaves geometry and stack unchanged");
    auto modifierSnapshot = b->asset()->toJson();
    check(b->save(), "save modifier stack");
    b->discard(modifiersAsset);
    check(b->open(modifiersAsset) && b->asset()->toJson() == modifierSnapshot,
          "modifier stack roundtrips native asset");
    b->select(modifierPart);
    b->setTool("select");
    auto modifierViewport = qobject_cast<Viewport *>(findTool(window->contentItem(), "assetPreviewViewport"));
    check(modifierViewport, "modifier viewport");
    modifierViewport->builderView("front");
    check(QTest::qWaitFor([&] { return !editor.assetInspector()->meshBusy(); }, 10000),
          "modifier mesh ready");
    QTest::qWait(100);
    scrollDown();
    check(window->grabWindow().save(QCoreApplication::applicationDirPath() +
                                    "/builder-evidence/modifier-stack.png"),
          "capture array details");
    clickTool("builderApplyArrayModifier");
    check(b->asset()->parts.back().modifiers.empty() && b->asset()->blocks.size() == 192 &&
              b->asset()->parts.back().blocks.size() == 192,
          "native apply bakes array into existing component");
    auto grid = modifierViewport->builderGroundVertices();
    check(grid.size() >= 4, "visible ground grid");
    for (size_t i = 2; i < grid.size() && grid[i].x == grid[i+1].x; i += 2)
        check(grid[i].x == grid[i-2].x + 1, "ground line at each block");
    b->undo();
    check(b->asset()->toJson() == modifierSnapshot, "baking undoes as one operation");
    auto partPivotBefore = wb::partPivot(b->asset()->parts.back());
    auto assetPivotBefore = b->asset()->pivot;
    auto pivotGeometry = b->asset()->blocks;
    auto pv = findTool(window->contentItem(), "assetPreviewViewport");
    auto partViewport = qobject_cast<Viewport *>(pv);
    check(partViewport, "pivot test viewport");
    partViewport->forceActiveFocus();
    QTest::keyClick(window, Qt::Key_P);
    QTest::qWait(50);
    check(b->tool() == "pivot", "P with selection enters part pivot mode");
    auto po = partViewport->gizmoOverlay();
    auto pts = po["axes"].toList().front().toMap()["points"].toList();
    auto firstPt = pts.front().toMap(), lastPt = pts.back().toMap();
    QPointF origin(firstPt["x"].toDouble(), firstPt["y"].toDouble()),
        direction(lastPt["x"].toDouble() - origin.x(), lastPt["y"].toDouble() - origin.y());
    auto pivotFrom = partViewport->mapToScene(origin + direction * .8).toPoint(),
         pivotTo = partViewport->mapToScene(origin + direction * 1.6).toPoint();
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, pivotFrom);
    QTest::mouseMove(window, pivotTo, 40);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, pivotTo);
    if (wb::partPivot(b->asset()->parts.back()) == partPivotBefore) {
        qWarning() << "PIVOT DIAGNOSTIC" << pivotFrom << pivotTo << po << b->state();
        window->grabWindow().save(QCoreApplication::applicationDirPath() +
                                  "/builder-evidence/failed-pivot.png");
    }
    check(wb::partPivot(b->asset()->parts.back()) != partPivotBefore &&
              b->asset()->pivot == assetPivotBefore && b->asset()->blocks == pivotGeometry,
          "native part pivot moves without moving geometry or asset pivot");
    b->undo();
    check(wb::partPivot(b->asset()->parts.back()) == partPivotBefore, "part pivot undo exact");
    b->select({});
    partViewport->forceActiveFocus();
    QTest::keyClick(window, Qt::Key_P);
    QTest::keyClick(window, Qt::Key_P);
    check(b->editingPivot() == b->asset()->pivot + b->asset()->modelOrigin,
          "no selected part targets asset pivot");
    b->setTool("shape");
    write("shape",
          {{"shape", "ellipsoid"}, {"size", QJsonArray{48, 48, 48}}, {"position", QJsonArray{0, 0, 0}}});
    partViewport->builderView("perspective");
    QTest::qWait(80);
    QElapsedTimer overlayClock;
    overlayClock.start();
    int controlCount = 0;
    for (int n = 0; n < 100; ++n) {
        auto list = partViewport->builderOverlay();
        if (n == 0)
            for (auto x : list)
                controlCount += x.toMap()["handle"].toBool();
    }
    auto overlayMs = overlayClock.elapsed();
    std::cout << "building_overlay_100_ms=" << overlayMs << " controls=" << controlCount << "\n";
    check(controlCount == 3 && overlayMs < 2000,
          "large ellipsoid overlays remain bounded to three semantic controls");
    auto downwardAsset = b->create("Downward height", "open");
    check(QMetaObject::invokeMethod(window, "openAsset", Q_ARG(QVariant, downwardAsset)),
          "open downward height actual tab");
    QTest::qWait(100);
    write("shape", {{"shape", "cuboid"}, {"size", QJsonArray{8, 1, 8}}, {"position", QJsonArray{0, 6, 0}}});
    b->select({});
    b->setTool("shape");
    b->setOption("shape", "cone");
    auto downViewport = qobject_cast<Viewport *>(findTool(window->contentItem(), "assetPreviewViewport"));
    check(downViewport, "downward height actual viewport exists");
    downViewport->applyCamera({{"position", QJsonArray{20, -44, 24}}, {"yaw", -38}, {"pitch", -32}});
    QTest::qWait(80);
    wb::StructurePart coneRecipe;
    coneRecipe.shape = "cone";
    coneRecipe.shapeSize = {5, 6, 5};
    QJsonArray conePoints;
    for (auto v : wb::shapeSurface(coneRecipe).vertices)
        conePoints.append(QJsonArray{v.x(), 6 - v.y(), v.z()});
    write("shape", {{"shape", "cone"}, {"size", QJsonArray{5, 6, 5}},
                    {"position", QJsonArray{1, 1, 1}}, {"vertices", conePoints}});
    check(b->asset()->parts.size() == 3, "downward legacy cone recipe supported");
    const auto downwardCone = b->asset()->parts.back();
    check(!downwardCone.shapeVertices.empty() && downwardCone.shapeVertices.back().y() == 0,
          "downward cone apex points down rather than translating an upright cone");
    downViewport->builderView("perspective");
    check(QTest::qWaitFor(
              [&] {
                  return !editor.assetInspector()->meshBusy() &&
                         downViewport->renderMetrics()->renderedMeshRevision.load() ==
                             editor.assetInspector()->scene()->revision;
              },
              10000),
          "downward cone reached renderer");
    QTest::qWait(80);
    check(window->grabWindow().save(QCoreApplication::applicationDirPath() +
                                    "/builder-evidence/downward-cone.png"),
          "capture downward cone actual tab");
    auto downwardSaved = b->asset()->toJson();
    check(b->save(), "save downward building");
    b->discard(downwardAsset);
    check(b->open(downwardAsset) && b->asset()->toJson() == downwardSaved,
          "downward building survives save and reopen");
    const auto outlineAsset = b->create("Outline occlusion", "open");
    check(QMetaObject::invokeMethod(window, "openAsset", Q_ARG(QVariant, outlineAsset)),
          "open outline fixture");
    QTest::qWait(80);
    write("shape", {{"shape", "stairs"}, {"size", QJsonArray{8, 8, 8}}, {"position", QJsonArray{0, 0, 0}}});
    const auto outlinePart = b->asset()->parts.back().id;
    auto outlineViewport = qobject_cast<Viewport *>(findTool(window->contentItem(), "assetPreviewViewport"));
    check(outlineViewport, "outline viewport");
    b->setTool("select");
    auto outlineCamera = [&] {
        auto pos = b->worldOffset() + QVector3D(17, 14, 26);
        outlineViewport->applyCamera(
            {{"position", QJsonArray{pos.x(), pos.y(), pos.z()}}, {"yaw", -28}, {"pitch", -22}});
    };
    auto outlineWait = [&] {
        check(QTest::qWaitFor(
                  [&] {
                      return !outlineViewport->builderSelectionBusy() &&
                             !editor.assetInspector()->meshBusy() &&
                             outlineViewport->renderMetrics()->renderedMeshRevision.load() ==
                                 editor.assetInspector()->scene()->revision;
                  },
                  15000),
              "outline and composed mesh settled");
        QTest::qWait(100);
    };
    auto outlinePixels = [&](const QString &name) {
        outlineViewport->update();
        QTest::qWait(60);
        auto image = window->grabWindow();
        check(image.save(QCoreApplication::applicationDirPath() + "/builder-evidence/" + name + ".png"),
              "outline evidence");
        auto capture = outlineViewport->grabToImage();
        check(bool(capture) && QTest::qWaitFor([&] { return !capture->image().isNull(); }, 5000),
              "capture viewport without sibling control overlays");
        image = capture->image();
        const QRect area = image.rect();
        int count = 0;
        for (int y = area.top(); y <= area.bottom() && y < image.height(); ++y)
            for (int x = area.left(); x <= area.right() && x < image.width(); ++x) {
                auto c = image.pixelColor(x, y);
                count += c.red() >= 60 && c.red() <= 160 && c.green() > 140 && c.blue() > 155 &&
                         c.green() - c.red() > 40 && c.blue() - c.green() < 45;
            }
        std::cout << name.toStdString() << " cyan_pixels=" << count << "\n";
        return count;
    };
    outlineCamera();
    outlineWait();
    for (const auto &item : outlineViewport->builderOverlay())
        check(item.toMap()["id"].toString() != outlinePart || item.toMap()["handle"].toBool() ||
                  item.toMap()["points"].toList().size() != 8,
              "selected component has no screen-space bounds box");
    check(bool(outlineViewport->builderSelectionMesh()), "selected stairs have actual mesh silhouette");
    auto stairsPixels = outlinePixels("outline-stairs");
    check(stairsPixels > 60 && stairsPixels < 2500,
          "visible stairs have a thin rendered silhouette without coplanar noise");
    auto outlineCached = outlineViewport->builderSelectionMesh();
    outlineViewport->builderView("front");
    QTest::qWait(80);
    check(outlineViewport->builderSelectionMesh() == outlineCached,
          "camera movement reuses selection geometry");
    write("shape",
          {{"shape", "cuboid"}, {"size", QJsonArray{32, 32, 2}}, {"position", QJsonArray{-12, -8, 14}}});
    const auto outlineWall = b->asset()->parts.back().id;
    b->select(outlinePart);
    auto frontPos = b->worldOffset() + QVector3D(4, 4, 48);
    outlineViewport->applyCamera(
        {{"position", QJsonArray{frontPos.x(), frontPos.y(), frontPos.z()}}, {"yaw", 0}, {"pitch", 0}});
    outlineWait();
    check(outlinePixels("outline-occluded") == 0, "opaque foreground completely hides selected outline");
    b->select(outlineWall);
    write("transform", {{"position", QJsonArray{4, -8, 14}}});
    b->select(outlinePart);
    outlineWait();
    check(outlinePixels("outline-partly-visible") > 20, "partly occluded selection keeps visible contour");
    b->select({});
    outlineWait();
    check(!outlineViewport->builderSelectionMesh() && outlinePixels("outline-cleared") == 0,
          "clearing selection removes silhouette");
    b->select(outlinePart);
    b->select(outlineWall);
    b->select({});
    outlineWait();
    check(!outlineViewport->builderSelectionMesh(), "stale worker cannot restore previous selection");
    {
        check(b->isModified(outlineAsset) && b->isModified(advanced), "two drafts pending");
        window->requestActivate();
        check(QTest::qWaitForWindowActive(window), "active window for global save");
        outlineViewport->forceActiveFocus();
        QTest::keyClick(window, Qt::Key_S, Qt::ControlModifier);
        auto panel = window->findChild<QObject *>("saveSelection");
        check(panel && QTest::qWaitFor([&] { return panel->property("visible").toBool(); }),
              "global shortcut presents draft list");
        const auto rows = panel->property("selectedCount").toInt();
        check(rows == b->unsavedAssets().size() + 1, "all drafts and scene checked initially");
        if (qEnvironmentVariableIsSet("WORLDBENCH_TEST_EVIDENCE"))
            window->grabWindow().save(qEnvironmentVariable("WORLDBENCH_TEST_EVIDENCE") + "/save-selection.png");
        clickTool("saveRow-scene");
        clickTool("saveRow-" + outlineAsset);
        check(panel->property("selectedCount").toInt() == rows - 2, "unchecked scene and active draft");
        clickTool("confirmSaveSelection");
        check(QTest::qWaitFor([&] { return !panel->property("visible").toBool(); }, 10000) &&
              !b->isModified(advanced) && b->isModified(outlineAsset) && editor.modified() &&
              window->property("activeId").toString() == outlineAsset,
              "save selected background draft only and keep active tab and unsaved scene");
    }
    b->discardAll();
    bridge.kill();
    check(scriptErrors.empty(), "building interactions produce no QML reference/type errors");
}
