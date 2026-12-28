#pragma once

static void runTerrainLibraryChecks(Editor &editor, QQuickWindow *window) {
    QTemporaryDir files;
    QObject feedback; QObject::connect(&editor, &Editor::failure, &feedback, [](const QString &error) { std::cerr << "Library error: " << error.toStdString() << std::endl; });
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
    {
        // Change the actual directory from outside the editor, then return to
        // the main window. The first click must work before the scan publishes.
        QWindow outside;
        outside.resize(180, 90);
        outside.show();
        outside.requestActivate();
        check(QTest::qWaitForWindowActive(&outside) && QTest::qWaitFor([&] { return !window->isActive(); }),
              "activate second window before modifying the library");
        const auto path = QDir(editor.libraryPath()).filePath("external-focus");
        check(QDir().mkpath(path), "external library change while inactive");
        const auto before = editor.revision();
        auto *toggle = window->findChild<QQuickItem *>("assetShelfToggle");
        check(toggle && toggle->isVisible(), "shelf button available after activation");
        window->requestActivate();
        check(QTest::qWaitForWindowActive(window) && QTest::qWaitFor([&] { return !outside.isActive(); }),
              "activate editor again");
        outside.hide();
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                          toggle->mapToScene(toggle->boundingRect().center()).toPoint());
        check(!shelf->property("expanded").toBool() && editor.revision() == before,
              "first click works before catalog refresh");
        check(QTest::qWaitFor([&] { return editor.libraryFolders().contains("external-focus"); }),
              "external changes become visible after returning");
        check(editor.revision() == before + 1, "activation publishes a single catalog update");
        editor.requestLibraryRefresh();
        editor.requestLibraryRefresh();
        check(QDir().rmdir(path) && editor.refreshLibrary(), "manual refresh supersedes activation");
        QTest::qWait(600);
        check(editor.revision() == before + 2 && !editor.libraryFolders().contains("external-focus"),
              "stale scan cannot restore removed folders");
        shelf->setProperty("expanded", true);
        QTest::qWait(180);
    }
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
    {
        auto *grid = shelf->findChild<QQuickItem *>("assetShelfGrid");
        auto *search = shelf->findChild<QQuickItem *>("assetShelfSearch");
        check(grid && search && editor.libraryScope() == "shared", "shared browser menu fixture");
        auto checkPopup = [&](const QString &name, int cards, int expectedActions) {
            auto *menu = shelf->findChild<QObject *>(name);
            check(menu && QTest::qWaitFor([&] { return grid->property("count").toInt() == cards; }),
                  "shared folder, empty space or asset is ready");
            QMetaObject::invokeMethod(grid, "forceLayout");
            QTest::mouseClick(window, Qt::RightButton, Qt::NoModifier, grid->mapToScene({40, 35}).toPoint());
            check(QTest::qWaitFor([&] { return menu->property("opened").toBool(); }),
                  "right click opens the expected asset browser menu");
            // Check the actual space occupied by the visible rows, including
            // separators and disabled commands. Invisible commands used to
            // leave two empty slots at the top or in the middle of the menu.
            int actions = 0;
            qreal used = 0;
            for (int i = 0; i < menu->property("count").toInt(); ++i) {
                QQuickItem *row = nullptr;
                check(QMetaObject::invokeMethod(menu, "itemAt", Q_RETURN_ARG(QQuickItem *, row), Q_ARG(int, i)) &&
                          row, "inspect popup rows");
                if (!row->isVisible()) continue;
                if (!row->property("text").toString().isEmpty()) ++actions;
                used += row->height();
            }
            check(actions == expectedActions && qAbs(menu->property("contentHeight").toReal() - used) <= 1,
                  "shared menu contains all applicable actions without empty rows");
            if (qEnvironmentVariableIsSet("WORLDBENCH_TEST_EVIDENCE")) {
                QTest::qWait(100);
                auto *menuContent = menu->property("contentItem").value<QQuickItem *>();
                check(menuContent && menuContent->window() &&
                      menuContent->window()->grabWindow().save(qEnvironmentVariable("WORLDBENCH_TEST_EVIDENCE") +
                                                                "/" + name + ".png"), "asset menu evidence");
            }
            check(QMetaObject::invokeMethod(menu, "dismiss") &&
                  QTest::qWaitFor([&] { return !menu->property("visible").toBool(); }), "dismiss popup");
        };
        shelf->setProperty("folder", QStringLiteral(""));
        checkPopup("folderContext", 1, 5);
        search->setProperty("text", "no-browser-matches");
        checkPopup("assetCreateMenu", 0, 8);
        search->setProperty("text", "");
        shelf->setProperty("folder", "地形资料/山地");
        checkPopup("assetContext", 2, 7);
        shelf->setProperty("folder", QStringLiteral(""));
        editor.setSelectedLibraryAsset({});
    }
    check(!editor.canUndo(), "shared folder import is outside project undo history");
    check(editor.world().heights.instances.empty(), "library catalog does not load every source into project memory");
    {
        Editor other;
        other.worldInfo(); // Cache a summary before another editor changes the catalog.
        check(other.libraryAssets().size() == 2 && other.world().heights.instances.empty(),
              "second editor sees shared catalog without loading pixel data");
        const auto sharedId = editor.libraryAssets().front().toMap()["id"].toString();
        check(editor.renameLibraryAsset(sharedId, "共享重命名"), "edit shared source in first editor");
        check(other.refreshLibrary(), "second editor refreshes shared catalog");
        bool fresh = false;
        for (const auto value : other.worldInfo()["creation"].toObject()["library"].toArray())
            fresh |= value.toObject()["id"] == sharedId && value.toObject()["name"] == "共享重命名";
        check(fresh && other.world().heights.instances.empty(), "MCP world summary refreshes without loading shared pixels");
    }
    const auto sourceId = editor.libraryAssets().front().toMap()["id"].toString();
    check(QMetaObject::invokeMethod(window, "openAsset", Q_ARG(QVariant, sourceId)), "open imported terrain editor");
    check(QTest::qWaitFor([&] { return editor.terrainDetails()["valid"].toBool() &&
        editor.selectedNode() == sourceId && !editor.assetInspector()->meshBusy() &&
        editor.assetInspector()->scene()->vertices > 0; }, 30000), "library source editor has controls and relief preview");
    auto *canvas=window->findChild<QQuickItem *>("pcgCanvas");
    auto *view=window->findChild<Viewport *>("terrainAssetViewport");
    check(canvas && view && canvas->isVisible() && view->isVisible(),"graph and relief share workspace");
    // A scene build can finish before the presentation switches from the library
    // drawer to the asset preview. Wait for stable preview geometry before sending input.
    check(QTest::qWaitFor([&] {
        const auto rect = view->mapRectToScene(view->boundingRect());
        if (rect.width() <= 60 || rect.height() <= 60) return false;
        QTest::qWait(60);
        return rect == view->mapRectToScene(view->boundingRect());
    }), "asset preview has finished resizing");
    checkNavigation(viewport,view);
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
    auto *inspector = editor.assetInspector();
    check(editor.open(project), "reopen embedded library-only project"); settle();
    check(editor.assetInspector() == inspector && inspector->world().heights.instances.empty() &&
          inspector->world().creation.assets.empty() && !inspector->world().assets &&
          QTest::qWaitFor([&]{return !inspector->meshBusy();}, 15000),
          "project switch releases inspector payload without invalidating viewport binding");
    check(editor.libraryAssets().size() == 2 && bridge.call("world_info")["terrain_instances"].toArray().isEmpty() &&
              unchangedSurface(), "reopen embeds sources without placing them");
    bridge.call("creation", {{"action", "place_asset"}, {"asset_id", sourceId}, {"x", 0}, {"y", 0}, {"z", 0},
                             {"expected_revision", double(editor.revision())}}); settle();
    info = bridge.call("world_info");
    check(info["terrain_instances"].toArray().size() == 1 && editor.libraryAssets().size() == 2 && !unchangedSurface(),
          "explicit MCP placement creates one effective scene instance and no library duplicate");
    const auto placedId = info["terrain_instances"].toArray().first().toObject()["id"].toString();
    {
        auto *bar=window->findChild<QQuickItem *>("terrainAssetLink");
        check(bar && bar->property("status")=="synced","new terrain reports its source state");
        auto *copy=bar->findChild<QQuickItem *>("saveTerrainAs");
        auto *dialog=window->findChild<QObject *>("terrainAssetDialog");
        check(copy && dialog && QMetaObject::invokeMethod(copy,"clicked") &&
              QTest::qWaitFor([&]{return dialog->property("visible").toBool();}),
              "instance save dialog opens");
        check(QMetaObject::invokeMethod(dialog,"accept"),"confirm independent terrain asset");settle();
        check(editor.libraryAssets().size()==3 && editor.terrainDetails()["link"].toMap()["id"]!=sourceId,
              "save as creates the new source from the scene");
        editor.undo();settle();
        check(editor.libraryAssets().size()==2 && editor.terrainDetails()["link"].toMap()["id"]==sourceId,
              "undo removes only the new terrain card and restores its link");
        bar=window->findChild<QQuickItem *>("terrainAssetLink");
        check(bar,"inspector present after undo");
        auto *open=bar->findChild<QQuickItem *>("editPlacedTerrain");
        check(open && QMetaObject::invokeMethod(open,"clicked") && QTest::qWaitFor([&]{
            return window->property("activeId")==placedId && editor.selectedNode()==placedId &&
                   window->findChild<QQuickItem *>("terrainInstanceSidebar");
        }),"instance button opens the placed terrain editor");
        check(QMetaObject::invokeMethod(window,"closeTab",Q_ARG(QVariant,placedId)),"close instance tab");
        editor.setSelectedNode(placedId);
        QTest::qWait(150);
    }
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
    // The user's >32 collection case: each file is converted independently.
    const auto batch = files.filePath("大型合集"); check(QDir().mkpath(batch), "large collection folder");
    for (int n = 0; n < 70; ++n) {
        QImage input(1024, 1024, QImage::Format_Grayscale8); input.fill(n + 1);
        check(input.save(batch + "/height-" + QString::number(n) + ".png"), "large collection PNG");
    }
    const auto loadedBefore = editor.world().heights.instances.size();
    check(editor.importLibraryDrop({QUrl::fromLocalFile(batch)}, ""), "import seventy images beyond old limit"); settle();
    check(editor.libraryAssets().size() >= 72 && editor.world().heights.instances.size() == loadedBefore,
          "large library import adds no live terrain records");
    QString lateId;
    for (const auto &value : editor.libraryAssets()) if (value.toMap()["name"] == "height-69") lateId = value.toMap()["id"].toString();
    check(!lateId.isEmpty(), "last image imported rather than stopping at 32");
    const auto native = QUrl::fromLocalFile(files.filePath("native-height.wbasset"));
    check(editor.creationFile("save_asset", lateId, native), "export self-contained native terrain asset");
    wb::World nativeWorld;
    QString nativeError;
    QJsonObject nativeMetadata;
    check(wb::SharedLibrary::readAsset(native.toLocalFile(), nativeMetadata, &nativeWorld, nativeError) &&
              nativeWorld.heights.instances.size() == 1,
          "native terrain export contains its height samples");
    const auto oldLibrary = editor.libraryPath();
    const auto moved = files.filePath("another-drive-library");
    check(editor.setLibraryPath(QUrl::fromLocalFile(moved)), "copy and verify library at custom location");
    check(QFileInfo::exists(oldLibrary + "/.worldbench-library.json") && editor.libraryPath() == moved,
          "migration preserves original and switches configured directory");
    check(editor.createWorld(3072, 2026, 24, 0, 28, true), "3K shallow-water terrain with populated disk library");
    editor.setTerrainMemoryPercent(45); editor.setTerrainMemoryPercent(50);
    check(QTest::qWaitFor([&] {return !editor.meshBusy() && !editor.commandBusy();}, 120000), "3K terrain finishes at updated budget");
    check(editor.scene()->worldArea.width() == 3072 && editor.scene()->sourceRevision == editor.revision() &&
              editor.scene()->error.isEmpty() && editor.world().heights.instances.empty() &&
              editor.scene()->objects.empty() && editor.libraryAssets().size() >= 72,
          "3K scene builds without loading unused library terrain or objects");
    check(QTest::qWaitFor([&] {return viewport->renderMetrics()->renderedMeshRevision.load() == editor.scene()->revision;}, 60000),
          "3K result reaches actual GPU display, not only CPU build");
    check(editor.scene()->waterVertices > 0 && editor.scene()->waterVertices < 1000000 &&
              editor.scene()->bufferBytes + editor.scene()->colorBytes < 512ull * 1024 * 1024,
          "constant-depth shallow water no longer consumes the old 512 MiB allowance");
    std::cout << "3K flat ocean water vertices=" << editor.scene()->waterVertices
              << " mesh=" << editor.scene()->bufferBytes << std::endl;
    // Preserve the original large replacement stress case independently of
    // the constant-depth compression. Every two columns change the depth by
    // one block, so merging these interpolation spans would lose detail.
    {
        auto rippled = wb::World::create({3072, 2026, 28, 24, 0, true});
        auto heights = std::make_shared<std::vector<int16_t>>(rippled.heights.size());
        for (size_t i=0; i<heights->size(); ++i)
            (*heights)[i] = int16_t(24 + ((i / 2) % 2));
        rippled.heights.dense = heights;
        const auto path = files.filePath("depth-gradients.wbench");
        QString error;
        check(wb::saveProject(path,rippled,error) && editor.open(QUrl::fromLocalFile(path)),
              "open varying-depth 3K pressure scene");
    }
    check(QTest::qWaitFor([&] {
        return !editor.assetBusy() && !editor.meshBusy() && !editor.commandBusy() &&
               !editor.scene()->provisional && editor.scene()->sourceRevision == editor.revision() &&
               viewport->renderMetrics()->renderedMeshRevision.load() == editor.scene()->revision;
    }, 120000), "3K varying-depth scene reaches the GPU");
    check(editor.scene()->bufferBytes + editor.scene()->colorBytes > 512ull * 1024 * 1024,
          "3K regression exceeds retired 512 MiB ceiling without reducing detail");
    const auto firstMesh = editor.scene()->revision;
    editor.setTerrainMemoryPercent(55);
    check(QTest::qWaitFor([&] {return !editor.meshBusy() && editor.scene()->revision > firstMesh;}, 120000), "changing budget retries an already visible 3K scene");
    check(QTest::qWaitFor([&] {return viewport->renderMetrics()->renderedMeshRevision.load() == editor.scene()->revision;}, 60000),
          "large scene replacement uploads both snapshots beyond old fixed 1 GiB cap");
    check(!viewport->uploadFailed() && viewport->renderMetrics()->uploadPeakBytes.load() > 1024ull * 1024 * 1024,
          "actual GPU upload verifies hardware budget above retired fixed cap");
    editor.setTerrainMemoryPercent(50);
    check(QTest::qWaitFor([&] {return !editor.meshBusy() && viewport->renderMetrics()->renderedMeshRevision.load() == editor.scene()->revision;}, 120000), "reset memory default renders full replacement");
    std::cout << "GPU budget=" << viewport->renderMetrics()->gpuBudgetBytes.load() << " peak=" << viewport->renderMetrics()->uploadPeakBytes.load() << std::endl;
    const auto memoryInfo = bridge.call("world_info")["preview"].toObject();
    check(memoryInfo["terrain_memory_budget_bytes"].toDouble() == double(editor.terrainMemoryBytes()) &&
              memoryInfo["terrain_memory_percent"].toInt() == 50 && memoryInfo["surface_failure"].toString().isEmpty(),
          "real MCP reports current memory allowance and successful 3K build");
    std::cout << "3K budget bytes=" << editor.terrainMemoryBytes() << " mesh=" << editor.scene()->bufferBytes
              << " colors=" << editor.scene()->colorBytes << " physicalGiB=" << editor.physicalMemoryGiB() << std::endl;
    if (qEnvironmentVariableIsSet("WORLDBENCH_TEST_EVIDENCE")) {
        const auto folder = qEnvironmentVariable("WORLDBENCH_TEST_EVIDENCE");
        QFile report(folder + "/3k-memory.json");
        check(report.open(QIODevice::WriteOnly), "3K evidence output");
        report.write(QJsonDocument(bridge.call("world_info")).toJson());
        check(window->grabWindow().save(folder + "/3k-memory.png"), "3K library and scene screenshot");
    }
    check(editor.createWorld(128, 42, 10, 0, -60, true), "new project keeps global library"); settle();
    check(editor.libraryAssets().size() >= 72 && editor.world().heights.instances.empty(), "new world shares catalog only");
    bridge.call("creation", {{"action", "place_asset"}, {"asset_id", lateId}, {"x", 0}, {"y", 0}, {"z", 0},
                             {"expected_revision", double(editor.revision())}}); settle();
    check(editor.world().heights.instances.size() == 1 && !editor.world().heights.instances.front().libraryOnly,
          "real MCP places one selected heightmap after large import");
    const auto portable = QUrl::fromLocalFile(files.filePath("portable.wbench"));
    check(editor.save(portable), "save self-contained placed resource");
    const auto placedHeight = editor.world().height(0, 0);
    check(editor.removeLibraryAsset(lateId), "remove shared source while retaining placed copy");
    check(editor.world().height(0, 0) == placedHeight && editor.open(portable), "source deletion does not break portable project"); settle();
    check(editor.world().height(0, 0) == placedHeight, "reopened geometry survives removed shared source");
    for (const auto &value : editor.libraryAssets()) check(value.toMap()["id"] != lateId, "deleted source is not resurrected by old project");
    wb::SharedLibrary locked(editor.libraryPath()); QString lockError;
    check(locked.begin(lockError), "hold a competing library writer");
    check(!editor.importLibraryDrop({QUrl::fromLocalFile(batch)}, ""), "concurrent writer rejects import without partial catalog change");
    check(locked.commit(lockError), "release competing writer");
    const auto pathBeforeFailure = editor.libraryPath();
    const auto damagedTarget = files.filePath("damaged-target");
    check(QDir().mkpath(damagedTarget), "migration failure target fixture");
    const auto remaining = editor.libraryAssets().front().toMap();
    QFile corrupt(damagedTarget + "/broken.wbasset");
    check(corrupt.open(QIODevice::WriteOnly) && corrupt.write("broken") == 6, "conflicting target record fixture"); corrupt.close();
    check(!editor.setLibraryPath(QUrl::fromLocalFile(damagedTarget)) && editor.libraryPath() == pathBeforeFailure,
          "failed copy does not switch or damage original library");
    check(editor.importLibraryDrop({native}, ""), "reimport exported native asset after deletion");
    check(editor.placeAssetInstance(lateId, 10, 0, 10), "reimported native terrain can be placed"); settle();
    {
        const auto configured = QSettings().value("library/path");
        const auto blocked = files.filePath("not-a-directory");
        QFile file(blocked); check(file.open(QIODevice::WriteOnly) && file.write("keep") == 4, "blocked library fixture"); file.close();
        QSettings().setValue("library/path", blocked);
        Editor startup;
        QObject::connect(&startup, &Editor::failure, &feedback, [](const QString &error) { std::cerr << "Startup library: " << error.toStdString() << std::endl; });
        check(startup.libraryNeedsSetup(), "startup detects unusable library before first import");
        check(startup.setLibraryPath(QUrl::fromLocalFile(files.filePath("writable-startup-library"))) && !startup.libraryNeedsSetup(),
              "choosing writable directory completes startup setup without elevation");
        Editor restarted;
        check(!restarted.libraryNeedsSetup() && restarted.libraryPath() == startup.libraryPath(), "restart remembers valid library path");
        check(file.open(QIODevice::ReadOnly) && file.readAll() == "keep", "failed default location is not modified");
        QSettings().setValue("library/path", configured);
    }
#ifdef Q_OS_WIN
    {
        const auto protectedPath = editor.libraryPath();
        check(protectedPath.startsWith(files.path() + '/'), "ACL fixture is inside disposable test directory");
        QProcess identity; identity.start("whoami", {"/user", "/fo", "csv", "/nh"});
        check(identity.waitForFinished(5000) && identity.exitCode() == 0, "test user SID");
        const auto sid = QString::fromLocal8Bit(identity.readAllStandardOutput()).trimmed().split(',').last().remove('"');
        check(sid.startsWith("S-1-"), "valid disposable ACL identity");
        const QStringList paths{protectedPath};
        struct RestoreAcl {
            QStringList paths; QString sid;
            ~RestoreAcl() { for (const auto &path : paths) QProcess::execute("icacls", {QDir::toNativeSeparators(path), "/remove:d", "*" + sid}); }
        } restore{paths, sid};
        for (const auto &path : paths)
            check(QProcess::execute("icacls", {QDir::toNativeSeparators(path), "/deny", "*" + sid + ":(W)"}) == 0,
                  "deny writes only in test library fixture");
        check(!editor.checkLibraryLocation() && editor.libraryNeedsSetup(), "actual NTFS write denial triggers location setup");
        const auto originalCount = editor.libraryAssets().size();
        check(!editor.setLibraryPath(QUrl::fromLocalFile(files.filePath("unreadable-copy"))) &&
                  editor.libraryPath() == protectedPath && editor.libraryAssets().size() == originalCount,
              "unreadable directory refuses migration and retains all known entries");
        for (const auto &path : paths) {
            check(QProcess::execute("icacls", {QDir::toNativeSeparators(path), "/remove:d", "*" + sid}) == 0,
                  "remove broad denial including directory synchronization");
            check(QProcess::execute("icacls", {QDir::toNativeSeparators(path), "/deny",
                                               "*" + sid + ":(WD,AD,WEA,WA)"}) == 0,
                  "deny writing while retaining directory listing rights");
        }
        check(!editor.checkLibraryLocation(), "readable source remains nonwritable");
        const bool migratedReadonly =
            editor.setLibraryPath(QUrl::fromLocalFile(files.filePath("copied-readonly-library")));
        std::cout << "Readonly migration=" << migratedReadonly << " setup=" << editor.libraryNeedsSetup()
                  << " before=" << originalCount << " after=" << editor.libraryAssets().size() << std::endl;
        check(migratedReadonly && !editor.libraryNeedsSetup() &&
                  editor.libraryAssets().size() == originalCount,
              "read-only library migrates without UAC and retains all entries");
        check(QFileInfo::exists(protectedPath + "/.worldbench-library.json"), "read-only source preserved");
    }
#endif
    editor.setMcpEnabled(false);
}

// Optional end-to-end acceptance on a large, externally supplied fixture.
// Work in a fresh temporary directory, including the scene index and Content.
static void runTerrainReuseCopy(Editor &editor,QQuickWindow *window,const QString &input) {
    QFile file(input);
    check(file.open(QIODevice::ReadOnly),"read isolated fixture descriptor");
    const auto args=QJsonDocument::fromJson(file.readAll()).object();
    const auto key=args["asset_id"].toString(),scene=args["scene_id"].toString();
    const QFileInfo original(args["project"].toString());
    const auto output=QFileInfo(input).absoluteDir();
    QTemporaryDir work;
    check(work.isValid() && original.exists() && !scene.isEmpty() && !key.isEmpty(),"fixture supplied");
    QDirIterator it(original.absolutePath(),QDir::Files|QDir::Hidden|QDir::NoSymLinks,QDirIterator::Subdirectories);
    while(it.hasNext()) {
        const auto path=it.next(),rel=original.absoluteDir().relativeFilePath(path);
        if(rel.startsWith("Saved/") || rel.endsWith(".lock"))continue;
        const auto target=work.filePath(rel);
        check(QDir().mkpath(QFileInfo(target).absolutePath()) && QFile::copy(path,target),"copy fixture to disposable directory");
    }
    auto wait=[&] {
        check(QTest::qWaitFor([&]{return !editor.assetBusy() && !editor.commandBusy() &&
              !editor.meshBusy();},120000),"large test scene loads");
        QTest::qWait(250);
    };
    wait();
    check(editor.open(QUrl::fromLocalFile(work.filePath(original.fileName()))),"open disposable fixture");
    wait();
    const auto expected=editor.world();
    const auto before=editor.worldInfo()["creation"].toObject()["scatterCount"].toInt();
    check(!expected.heights.instances.empty() && before>0,"baseline terrain with vegetation");
    check(editor.openProjectScene(scene),"open empty receiver");wait();
    check(editor.activeSceneId()==scene && editor.world().heights.instances.empty(),"receiver initially blank");
    auto *view=window->findChild<Viewport *>("voxelViewport");
    auto *shelf=window->findChild<QQuickItem *>("assetShelf");
    check(view && shelf,"shelf and viewport");
    editor.setTool(-1);view->setRawInput(false);
    view->applyCamera({{"position",QJsonArray{-.5,editor.world().heights.baseHeight+80,1.}},{"yaw",0},{"pitch",-89}});
    shelf->setProperty("filters",QStringList{"terrain"});
    shelf->setProperty("expanded",true);
    window->requestActivate();wait();
    std::function<QQuickItem *(QQuickItem *)> find=[&](QQuickItem *item)->QQuickItem *{
        if(item->objectName()=="libraryCard-"+key)return item;
        for(auto *c:item->childItems())if(auto *child=find(c))return child;
        return nullptr;
    };
    check(QTest::qWaitFor([&]{return find(shelf) && find(shelf)->isVisible();}),"terrain card visible");
    QTest::qWait(400);
    window->grabWindow().save(output.filePath("drag-before.png"));
    auto *card=find(shelf);
    const auto from=card->mapToScene({card->width()/2,card->height()/2}).toPoint();
    QPoint to;
    for(int dz=-28;dz<=28 && to.isNull();++dz)for(int dx=-18;dx<=18;++dx) {
        const auto p=view->mapToScene({view->width()*.5+dx,view->height()*.5+dz}).toPoint();
        const auto q=view->mapFromScene(p);
        view->previewAsset(key,q.x(),q.y());
        const auto hit=view->hit();
        if(hit.valid && hit.x==args["place_x"].toInt() && hit.z==args["place_z"].toInt()){to=p;break;}
    }
    view->clearAssetPreview();
    check(!to.isNull(),"target column found in camera");
    QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,from);
    check(editor.selectedLibraryAsset()==key,"drag the requested completed asset");
    QTest::mouseMove(window,from+QPoint(12,-12),30);
    QTest::mouseMove(window,to,120);QTest::qWait(100);
    check(editor.world().heights.instances.empty(),"mouse move only previews");
    QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,to);wait();
    check(editor.world().heights.instances.size()==1,"one gesture places a complete terrain");
    shelf->setProperty("expanded",false);
    view->applyCamera({{"position",QJsonArray{0,610,900}},{"yaw",0},{"pitch",-34}});
    wait();
    window->grabWindow().save(output.filePath("drag-after.png"));
    check(editor.save(),"save after actual drop");
    check(editor.openProjectScene("main"),"return to original");wait();
    check(editor.openProjectScene(scene),"reopen receiver");wait();
    const auto &w=editor.world();
    check(w.heights.instances.size()==1,"one terrain on reopen");
    const auto &a=expected.heights.instances.front(),&b=w.heights.instances.front();
    check(a.width==b.width && a.depth==b.depth && a.low==b.low && a.high==b.high &&
          a.x==b.x && a.z==b.z && a.recipe["nodes"]==b.recipe["nodes"] &&
          a.recipe["connections"]==b.recipe["connections"],"same graph and scale");
    const auto ga=a.rasters(),gb=b.rasters();
    for(size_t k=0;k<ga.size();++k)
        check(ga[k]==gb[k] || (ga[k] && gb[k] && *ga[k]==*gb[k]),"every material and height plane matches");
    int different=0;
    for(int z=w.originZ;z<w.originZ+w.depth;++z)for(int x=w.originX;x<w.originX+w.width;++x) {
        const auto y=w.height(x,z);
        different+=y!=expected.height(x,z) || w.palette[w.block(x,y,z)]!=expected.palette[expected.block(x,y,z)];
    }
    const auto after=editor.worldInfo()["creation"].toObject()["scatterCount"].toInt();
    std::cout<<"Drop comparison "<<different<<" changed columns; vegetation "<<before<<" / "<<after<<std::endl;
    check(!different && before==after,"all terrain columns and vegetation counts match");
    QFile result(output.filePath("verified-scene.json"));
    check(result.open(QIODevice::WriteOnly) && result.write(QJsonDocument(QJsonObject{
        {"columns",w.width*w.depth},{"different",different},{"vegetation",after},{"realDrag",true},
        {"nodes",int(b.recipe["nodes"].toArray().size())},{"status",editor.worldInfo()["terrain_instances"].toArray().first().toObject()["asset"].toObject()["status"]}}).toJson())>0,"save verification evidence");
}
