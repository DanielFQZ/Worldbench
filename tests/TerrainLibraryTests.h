#pragma once

static void runTerrainLibraryChecks(Editor &editor, QQuickWindow *window) {
    QTemporaryDir files;
    auto settle = [&] {
        check(QTest::qWaitFor([&] { return !editor.assetBusy() && !editor.meshBusy(); }, 30000),
              "terrain library scene settles");
    };
    settle();
    check(editor.createWorld(128, 42, 10, 0, -60, true), "terrain library fixture");
    settle();
    const auto original = editor.world();
    const auto originalNodes = editor.sceneNodes();
    auto unchangedSurface = [&] {
        for (int z = -64; z < 64; ++z)
            for (int x = -64; x < 64; ++x)
                if (editor.world().height(x, z) != original.height(x, z)) return false;
        return true;
    };
    auto *shelf = window->findChild<QQuickItem *>("assetShelf");
    auto *viewport = window->findChild<Viewport *>("voxelViewport");
    check(shelf && viewport, "terrain library native shelf and viewport");
    viewport->setRawInput(false);
    shelf->setProperty("expanded", true);
    check(QTest::qWaitFor([&] { return shelf->height() > 150; }), "terrain library shelf opens");
    QTest::qWait(200);
    const auto folder = files.filePath("地形资料/山地");
    check(QDir().mkpath(folder), "nested terrain library folder");
    QImage white(16, 16, QImage::Format_Grayscale16); white.fill(Qt::white);
    QImage gray(8, 8, QImage::Format_Grayscale8); gray.fill(127);
    check(white.save(folder + "/A.png") && gray.save(folder + "/B.png"), "mixed precision heightmap fixtures");
    const auto revision = editor.revision();
    QMimeData mime; mime.setUrls({QUrl::fromLocalFile(files.filePath("地形资料"))});
    const auto point = shelf->mapToScene({shelf->width() * .5, shelf->height() * .5}).toPoint();
    QDragEnterEvent enter(point, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(window, &enter);
    check(enter.isAccepted() && editor.revision() == revision, "native folder enter does not commit");
    QDropEvent drop(point, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(window, &drop); settle();
    check(drop.isAccepted() && editor.revision() == revision + 1, "native folder drop commits once");
    editor.setMcpEnabled(true); StabilityBridge bridge(editor);
    auto info = bridge.call("world_info");
    std::cout << "Folder import: library=" << editor.libraryAssets().size()
              << " scene_terrains=" << info["terrain_instances"].toArray().size()
              << " unchanged_surface=" << unchangedSurface() << std::endl;
    check(editor.libraryAssets().size() == 2 && info["terrain_instances"].toArray().isEmpty() &&
              editor.sceneNodes() == originalNodes && unchangedSurface(),
          "native folder import adds library assets without scene instances or terrain changes");
    check(editor.world().generated == original.generated, "library import does not regenerate the scene");
    for (const auto &row : editor.libraryAssets()) {
        check(row.toMap()["folder"] == "地形资料/山地", "library import retains nested folders");
        for (const auto &marker : viewport->gizmoOverlay()["markers"].toList())
            check(marker.toMap()["id"] != row.toMap()["id"], "library source has no scene gizmo");
    }
    check(QDir().mkpath("test-output/folder-20261204"), "folder evidence directory");
    QTest::qWait(150);
    check(window->grabWindow().save("test-output/folder-20261204/library-only.png"), "capture library without scene placement");
    bridge.call("undo", {{"expected_revision", double(editor.revision())}}); settle();
    check(editor.libraryAssets().isEmpty() && editor.sceneNodes() == originalNodes && unchangedSurface(),
          "one MCP undo removes the whole folder import");
    bridge.call("redo", {{"expected_revision", double(editor.revision())}}); settle();
    check(editor.libraryAssets().size() == 2 && editor.world().generated == original.generated && unchangedSurface(),
          "MCP redo restores library without scene regeneration");
    const auto sourceId = editor.libraryAssets().front().toMap()["id"].toString();
    check(QMetaObject::invokeMethod(window, "openAsset", Q_ARG(QVariant, sourceId)), "open imported terrain editor");
    check(QTest::qWaitFor([&] { return editor.terrainDetails()["valid"].toBool() &&
        editor.selectedNode() == sourceId && !editor.assetInspector()->meshBusy() &&
        editor.assetInspector()->scene()->vertices > 0; }, 30000), "library source editor has controls and relief preview");
    const auto previewRevision = editor.assetInspector()->revision();
    check(editor.showAssetPreview(sourceId) && editor.assetInspector()->revision() == previewRevision,
          "unchanged library preview reuses its snapshot");
    const auto sourceBefore = editor.world().heights.instances;
    editor.beginTerrainEdit(); editor.setTerrainOption("high", 90); editor.endTerrainEdit(); settle();
    check(editor.terrainDetails()["high"] == 90 && unchangedSurface() && editor.sceneNodes() == originalNodes &&
              editor.world().generated == original.generated, "editing library source does not alter scene");
    bridge.call("undo", {{"expected_revision", double(editor.revision())}}); settle();
    check(editor.world().heights.instances == sourceBefore, "library edit is one MCP undo");
    editor.beginTerrainEdit(); editor.setTerrainOption("high", 100); editor.endTerrainEdit(true); settle();
    check(editor.world().heights.instances == sourceBefore && unchangedSurface(), "cancelled library edit restores only source");
    check(QMetaObject::invokeMethod(window, "closeTab", Q_ARG(QVariant, sourceId)), "close terrain asset tab");
    const auto project = QUrl::fromLocalFile(files.filePath("library.wbench"));
    check(editor.save(project), "save library-only project");
    check(QFile::remove(folder + "/A.png") && QFile::remove(folder + "/B.png"), "remove disposable source PNGs");
    check(editor.open(project), "reopen embedded library-only project"); settle();
    check(editor.libraryAssets().size() == 2 && bridge.call("world_info")["terrain_instances"].toArray().isEmpty() &&
              unchangedSurface(), "reopen embeds sources without placing them");
    bridge.call("creation", {{"action", "place_asset"}, {"asset_id", sourceId}, {"x", 0}, {"y", 0}, {"z", 0},
                             {"expected_revision", double(editor.revision())}}); settle();
    info = bridge.call("world_info");
    check(info["terrain_instances"].toArray().size() == 1 && editor.libraryAssets().size() == 2 && !unchangedSurface(),
          "explicit MCP placement creates one effective scene instance and no library duplicate");
    const auto placedId = info["terrain_instances"].toArray().first().toObject()["id"].toString();
    bridge.call("undo", {{"expected_revision", double(editor.revision())}}); settle();
    check(editor.libraryAssets().size() == 2 && unchangedSurface(), "undo placement retains source library");
    bridge.call("redo", {{"expected_revision", double(editor.revision())}}); settle();
    editor.setSelectedNode(placedId); editor.removeTerrain(); settle();
    check(editor.libraryAssets().size() == 2 && bridge.call("world_info")["terrain_instances"].toArray().isEmpty() &&
              unchangedSurface(), "removing last placed instance retains both original library assets");
    // The explicit menu import keeps its existing scene-placement behavior.
    const auto direct = files.filePath("direct.png"); check(white.save(direct), "direct-import fixture");
    editor.importHeightmap(QUrl::fromLocalFile(direct)); settle();
    check(bridge.call("world_info")["terrain_instances"].toArray().size() == 1 && !unchangedSurface(),
          "explicit import-heightmap command still creates a scene instance");
    editor.setMcpEnabled(false);
}
