#pragma once
#include <QImage>
#include "GraphLayoutTests.h"
static void runTerrainEditingChecks(Editor &editor, QQuickWindow *window) {
    auto *view = window->findChild<Viewport *>("voxelViewport");
    QSignalSpy failures(&editor, &Editor::failure);
    auto settle = [&] {
        check(QTest::qWaitFor([&] { return !editor.meshBusy() && !editor.commandBusy(); }, 60000),
              "terrain update settles");
        check(failures.empty(), "terrain update has no error");
        const int frame = view->frameCounter()->load();
        view->update();
        check(QTest::qWaitFor(
                  [&] {
                      return view->frameCounter()->load() > frame &&
                             view->renderMetrics()->renderedMeshRevision.load() == editor.scene()->revision;
                  },
                  10000),
              "complete new snapshot renders");
    };
    settle();
    check(editor.createWorld(512, 42, 24, 0, -60, true), "terrain editing fixture");
    check(editor.createPcgGraph("局部依赖", true) && editor.addPcgVolume(), "distant PCG fixture");
    view->applyCamera({{"position", QJsonArray{0, 50, 0}}, {"yaw", 90}, {"pitch", -20}});
    editor.setPreviewCenter(0, 0);
    settle();
    checkGraphLayout(editor);
    const auto baseline = editor.world().heights;
    const auto generated = editor.world().generated;
    const auto radius = editor.exactRadiusChunks();
    editor.setTool(0);
    editor.setRadius(4);
    editor.setStrength(1);
    editor.beginStroke();
    for (int x = 120; x < 130; ++x) {
        const int h = editor.world().height(x, 0);
        editor.stamp({true, x, h, 0, {float(x), float(h), 0}, {0, 1, 0}, wb::Grass}, false);
        QTest::qWait(10);
    }
    editor.endStroke();
    settle();
    check(editor.world().generated == generated, "local brush retains unrelated generated objects");
    check(editor.scene()->updatedFarTiles <= 4, "local brush does not rebuild entire world");
    check(editor.exactRadiusChunks() == radius, "precision radius stays unchanged");
    editor.setMcpEnabled(true);
    StabilityBridge bridge(editor);
    bridge.call("undo", {{"expected_revision", double(editor.revision())}});
    settle();
    check(editor.world().heights == baseline, "one MCP undo restores whole stroke");
    editor.beginStroke();
    editor.stamp({true, 0, editor.world().height(0, 0), 0, {}, {0, 1, 0}, wb::Grass}, false);
    const int editedHeight = editor.world().heights[editor.world().column(0, 0)];
    bool sawDependencyWork = false, keptTerrain = true;
    const auto duringCommit = QObject::connect(&editor, &Editor::changed, [&] {
        if (editor.creationBusy()) {
            sawDependencyWork = true;
            keptTerrain &= editor.world().heights[editor.world().column(0, 0)] == editedHeight;
        }
    });
    editor.endStroke();
    QObject::disconnect(duringCommit);
    settle();
    check(sawDependencyWork && keptTerrain, "PCG dependency work never restores the pre-stroke terrain for display");
    bridge.call("undo", {{"expected_revision", double(editor.revision())}});
    settle();
    check(editor.world().heights == baseline, "PCG-dependent stroke remains one undo");
    for (int tool : {2, 3}) {
        // Preserve rendering compatibility for old caves and floating blocks,
        // using the general MCP block API rather than retired volume brushes.
        bridge.call("set_blocks", {{"blocks", QJsonArray{QJsonObject{
            {"position", QJsonArray{128, tool == 2 ? 24 : 28, 0}},
            {"block", tool == 2 ? "minecraft:air" : "minecraft:stone"}}}},
            {"expected_revision", double(editor.revision())}});
        settle();
        const int id = (0 - editor.world().originZ) / 16 * editor.world().chunksX() +
                       (128 - editor.world().originX) / 16;
        check(std::find(editor.scene()->chunkIds.begin(), editor.scene()->chunkIds.end(), -id - 1) !=
                  editor.scene()->chunkIds.end(),
              "distant voxel edit publishes its geometry");
        bool clipped = false;
        for (const auto &tile : editor.scene()->farTiles)
            for (const auto &cut : tile.mesh->editCutouts)
                clipped |= cut.contains(128, 0);
        if (tool == 2) {
            check(clipped && editor.scene()->editedChunkIds.contains(id),
                  "excavation cuts the far surface and shows its interior");
        } else {
            const auto &scene = *editor.scene();
            const auto slot = std::find(scene.chunkIds.begin(),scene.chunkIds.end(),-id-1);
            const auto &mesh = scene.chunks.at(size_t(slot-scene.chunkIds.begin()));
            check(!clipped && scene.overlayChunkIds.contains(id) && !mesh->opaque.empty() &&
                  std::all_of(mesh->opaque.begin(),mesh->opaque.end(),[](const auto &vertex) {
                      return vertex.y >= 28 && vertex.y <= 29;
                  }), "floating stone keeps continuous ground and draws only the added voxel");
        }
        const auto capture =
            bridge.request("tools/call", {{"name", "screenshot"}, {"arguments", QJsonObject{}}});
        const auto content = capture["result"].toObject()["content"].toArray();
        check(!capture.contains("error") && !capture["result"].toObject()["isError"].toBool() &&
                  !content.isEmpty(),
              "real MCP screenshot succeeds");
        const auto image = content.first().toObject();
        const auto png = QImage::fromData(QByteArray::fromBase64(image["data"].toString().toLatin1()), "PNG");
        check(image["type"] == "image" && image["mimeType"] == "image/png" && !png.isNull(),
              "real MCP screenshot contains decodable PNG");
        bridge.call("undo", {{"expected_revision", double(editor.revision())}});
        settle();
    }
    view->setRawInput(false);
    view->applyCamera({{"position", QJsonArray{100, 150, 130}}, {"yaw", 0}, {"pitch", -44}});
    editor.setPreviewCenter(0, 0);
    settle();
    window->requestActivate();
    check(QTest::qWaitForWindowActive(window), "terrain mouse fixture active");
    auto screen = [&](const QVector3D &world) {
        const auto p = view->viewProjection() * QVector4D(world, 1);
        const QPointF point((p.x() / p.w() + 1) * .5 * view->width(),
                            (1 - p.y() / p.w()) * .5 * view->height());
        return view->mapToScene(point).toPoint();
    };
    editor.setTool(0);
    editor.setRadius(2);
    editor.setStrength(1);
    const auto beforeMouse = editor.world().heights;
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, screen({64.5, 25, .5}));
    QTest::mouseMove(window, screen({132.5, 25, .5}), 20);
    QTest::qWait(30);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, screen({132.5, 25, .5}));
    settle();
    for (int x = 67; x < 129; ++x) {
        bool edited = false;
        for (int z = -2; z <= 2; ++z)
            edited |= editor.world().heights[editor.world().column(x, z)] !=
                      beforeMouse[editor.world().column(x, z)];
        check(edited, "fast native mouse stroke has no unpainted gaps across precision/tile boundary");
    }
    bridge.call("undo", {{"expected_revision", double(editor.revision())}});
    settle();
    check(editor.world().heights == beforeMouse, "native resampled stroke remains one undo transaction");
    // Switch targets before the long mouse path can drain on subsequent ticks.
    // Its tail must stay attached to the target captured on mouse press.
    const auto queuedBefore = editor.world().heights;
    const auto nextTarget = editor.world().heights.layers.front().id;
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, screen({64.5, 25, .5}));
    QTest::mouseMove(window, screen({132.5, 25, .5}));
    editor.setSelectedNode(nextTarget);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, screen({132.5, 25, .5}));
    settle();
    check(editor.world().heights.activeTarget == nextTarget &&
              editor.world().heights.layers.front().deltas == queuedBefore.layers.front().deltas &&
              editor.world().heights.foundation != queuedBefore.foundation,
          "queued mouse path stays on captured foundation when target switches");
    bridge.call("undo", {{"expected_revision", double(editor.revision())}});
    settle();
    check(editor.world().heights.foundation == queuedBefore.foundation,
          "one undo restores queued path after target switch");
    editor.setSelectedNode("terrain-foundation");
    editor.setTool(4);
    editor.setMaterial(wb::Stone);
    editor.setRadius(3);
    editor.setStrength(4);
    const auto beforeVoxel = editor.world().layerCells;
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, screen({160.5, 25, .5}));
    settle();
    check(editor.world().layerCells != beforeVoxel,
          "native distant material brush is not blocked by exact residency");
    bridge.call("undo", {{"expected_revision", double(editor.revision())}});
    settle();
    check(editor.world().layerCells == beforeVoxel, "native distant material stroke undoes through MCP");
    QTemporaryDir layerFiles;
    QImage source(33, 33, QImage::Format_Grayscale8);
    source.fill(128);
    const auto sourcePath = layerFiles.filePath("instance.png");
    check(source.save(sourcePath), "write UI instance source");
    editor.importHeightmap(QUrl::fromLocalFile(sourcePath), false);
    settle();
    const auto target = editor.selectedNode();
    check(target != "terrain-foundation" && editor.world().heights.activeTarget == target,
          "selecting imported terrain selects its paint target");
    const auto sourceImage = editor.world().heights.instances.back().image;
    bridge.call("sculpt", {{"position", QJsonArray{0, editor.world().height(0, 0), 0}},
                           {"tool", 0},
                           {"radius", 3},
                           {"strength", 4},
                           {"expected_revision", double(editor.revision())}});
    settle();
    const auto owned = editor.world().terrainEdits(target);
    check(owned && !owned->heights.empty() && editor.world().heights.instances.back().image == sourceImage,
          "real MCP stroke edits selected instance without changing PNG");
    bridge.call("terrain_target",
                {{"id", "terrain-foundation"}, {"expected_revision", double(editor.revision())}});
    bridge.call("sculpt", {{"position", QJsonArray{180, 24, 0}},
                           {"tool", 0},
                           {"radius", 2},
                           {"strength", 2},
                           {"expected_revision", double(editor.revision())}});
    settle();
    check(editor.world().terrainEdits(target) == owned && editor.world().heights.foundation,
          "MCP target switch isolates foundation edits");
    bridge.call("terrain_target",
                {{"id", target}, {"solo", true}, {"expected_revision", double(editor.revision())}});
    settle();
    check(editor.terrainSolo() && editor.pickWorld().height(0, 0) != editor.world().height(0, 0),
          "solo displays selected source independently of additive composition");
    const int globalHeight = editor.world().height(0, 0);
    const auto saved = layerFiles.filePath("isolated-view.wbench");
    check(editor.save(QUrl::fromLocalFile(saved)), "save during solo view");
    wb::World reloaded;
    QString loadError;
    check(wb::loadProject(saved, reloaded, loadError) && reloaded.height(0, 0) == globalHeight &&
              reloaded.heights.soloTarget.isEmpty(),
          "solo is never baked into saved project");
    const auto soloPayload = editor.world().terrainEdits(target);
    editor.setTool(0);
    editor.setRadius(2);
    editor.setStrength(1);
    editor.beginStroke();
    editor.stamp({true, 0, editor.pickWorld().height(0, 0), 0, {}, {0, 1, 0}, wb::Grass}, false);
    editor.setSelectedNode("terrain-foundation");
    settle();
    check(!editor.commandBusy() && editor.world().terrainEdits(target) != soloPayload,
          "switching target finishes captured stroke before selection changes");
    bridge.call("undo", {{"expected_revision", double(editor.revision())}});
    settle();
    check(editor.world().terrainEdits(target) == soloPayload,
          "one MCP undo restores captured instance stroke");
    bridge.call("terrain_target",
                {{"id", target}, {"solo", false}, {"expected_revision", double(editor.revision())}});
    settle();
    check(editor.placeAssetInstance(target, 80, 0, 0), "place library source after scene editing");
    settle();
    check(!editor.world().heights.instances.back().edits &&
              editor.world().terrainEdits(target) == soloPayload,
          "library placement does not inherit existing scene brush edits");
    const auto moveTo = editor.world().heights.instances.front().x + 10;
    bridge.call("terrain_instance", {{"id", target},
                                     {"changes", QJsonObject{{"x", moveTo}}},
                                     {"expected_revision", double(editor.revision())}});
    settle();
    check(editor.world().terrainEdits(target) == soloPayload, "MCP transform retains local payload");
    const auto revision = editor.revision();
    const auto output = layerFiles.filePath("full-map.png");
    auto job = bridge.call("render_full_map", {{"action", "start"},
                                               {"path", output},
                                               {"width", 128},
                                               {"height", 96},
                                               {"samples", 1},
                                               {"expected_revision", double(revision)}});
    check(job["busy"].toBool() && !job["job_id"].toString().isEmpty(),
          "real MCP starts full-map asynchronous job");
    check(QTest::qWaitFor([&] { return !editor.fullRender()["busy"].toBool(); }, 60000),
          "full-map job finishes");
    const auto completed = bridge.call("render_full_map", {{"action", "status"}, {"job_id", job["job_id"]}});
    check(completed["state"] == "completed" && QImage(output).size() == QSize(128, 96),
          "real MCP publishes complete high precision PNG");
    check(editor.revision() == revision && editor.exactRadiusChunks() == radius,
          "full-map render preserves project revision and realtime range");
    const auto cancelledPath = layerFiles.filePath("cancelled.png");
    job = bridge.call("render_full_map", {{"action", "start"},
                                          {"path", cancelledPath},
                                          {"width", 4096},
                                          {"height", 4096},
                                          {"samples", 4},
                                          {"expected_revision", double(revision)}});
    bridge.call("render_full_map", {{"action", "cancel"}, {"job_id", job["job_id"]}});
    check(QTest::qWaitFor([&] { return !editor.fullRender()["busy"].toBool(); }, 15000) &&
              editor.fullRender()["state"] == "cancelled" && !QFile::exists(cancelledPath),
          "MCP cancellation leaves no partial destination");
    check(editor.createWorld(512, 42, 24, 20, -60, false), "varied terrain residency regression fixture");
    editor.setSelectedNode("terrain-foundation");
    editor.setPreviewCenter(-160, -160); settle();
    const auto exactCount = editor.scene()->chunks.size();
    const auto precisionRadius = editor.exactRadiusChunks();
    for (int tool : {1, 5}) {
        const auto before = editor.world().heights;
        editor.setTool(tool); editor.setRadius(16); editor.setStrength(4);
        editor.beginStroke();
        for (int z = -128; z <= 128; z += 32) for (int x = -128; x <= 128; x += 32)
            editor.stamp({true, x, editor.world().height(x, z), z, {}, {0, 1, 0}, wb::Grass}, false);
        editor.endStroke(); settle();
        check(editor.world().heights != before, "large smooth/flatten stroke has actual edits");
        editor.setPreviewCenter(160, 160); settle();
        check(editor.scene()->editedChunkIds.empty() && editor.scene()->chunks.size() <= exactCount &&
                  editor.exactRadiusChunks() == precisionRadius,
              "leaving smooth/flatten area releases exact meshes without expanding precision range");
        check(editor.scene()->bufferBytes + editor.scene()->colorBytes < 512ull * 1024 * 1024,
              "repeated surface editing stays within working mesh budget");
        bridge.call("undo", {{"expected_revision", double(editor.revision())}}); settle();
        check(editor.world().heights == before, "large surface stroke is one real MCP undo");
    }
    editor.setTool(0); editor.setTool(2); editor.setTool(3);
    check(editor.tool() == 0, "retired volume brushes cannot be selected programmatically");
    editor.setMcpEnabled(false);
}
