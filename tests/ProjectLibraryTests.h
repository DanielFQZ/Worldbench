#pragma once
static void runProjectLibraryChecks(Editor &editor, QQuickWindow *window) {
    QTemporaryDir files;
    check(files.isValid(), "project test directory");
    auto settle = [&] {
        check(QTest::qWaitFor([&] { return !editor.meshBusy() && !editor.assetBusy(); }, 60000),
              "project display settles");
    };
    settle();
    QObject feedback;
    QObject::connect(&editor, &Editor::failure, &feedback, [](const QString &s) {
        std::cerr << "Project library: " << s.toStdString() << std::endl;
    });
    const auto shared = editor.libraryPath();
    QImage map(16, 16, QImage::Format_Grayscale16);
    map.fill(Qt::white);
    auto png = files.filePath("mountain.png");
    check(map.save(png), "source heightmap");
    check(editor.importLibraryDrop({QUrl::fromLocalFile(png)}, ""), "shared import");
    const auto id = editor.libraryAssets().front().toMap()["id"].toString();
    check(QFileInfo::exists(shared + "/mountain.wbasset") &&
              wb::SharedLibrary::isNativeAsset(shared + "/mountain.wbasset"),
          "shared named native file");
    check(editor.createAssetFolder("山地") && editor.moveLibraryAsset(id, "山地"),
          "actual folder and file move");
    check(QFileInfo::exists(shared + "/山地/mountain.wbasset") &&
              !QFileInfo::exists(shared + "/mountain.wbasset"),
          "moved file in Explorer location");
    check(editor.renameLibraryAsset(id, "高山") && editor.renameAssetFolder("山地", "地形"),
          "rename file and nonempty folder");
    check(QFileInfo::exists(shared + "/地形/高山.wbasset"), "renamed path exists");
    check(!editor.renameAssetFolder("地形", "../escape") && !editor.renameLibraryAsset(id, "CON"),
          "invalid paths cannot escape library");
    check(editor.createProject(QUrl::fromLocalFile(files.path()), "工程甲", 128, 128, 42, 12, 0, -60, true),
          "create directory project");
    settle();
    const auto project = editor.projectPath(), content = editor.projectContentPath();
    check(editor.libraryScope() == "project" && editor.libraryAssets().empty() &&
              QFileInfo::exists(project) && QFileInfo::exists(files.filePath("工程甲/Saved")),
          "new project has independent empty Content and Saved");
    check(
        !editor.createProject(QUrl::fromLocalFile(files.path()), "工程甲", 128, 128, 42, 12, 0, -60, true) &&
            editor.projectPath() == project,
        "existing directory rejected without replacing active project");
    editor.setMcpEnabled(true);
    StabilityBridge bridge(editor);
    auto mutate = [&](QJsonObject args) {
        args["expected_revision"] = double(editor.revision());
        return bridge.call("creation", args);
    };
    mutate({{"action", "library_scope"}, {"kind", "shared"}});
    check(editor.libraryAssets().size() == 1, "shared library available across project boundary");
    mutate({{"action", "place_asset"}, {"asset_id", id}, {"x", 0}, {"y", 0}, {"z", 0}});
    settle();
    check(QFileInfo::exists(content + "/地形/高山.wbasset") && editor.world().heights.instances.size() == 1,
          "shared placement copies file before adding instance");
    mutate({{"action", "library_scope"}, {"kind", "project"}});
    check(!editor.removeLibraryAsset(id), "referenced project asset protected from delete");
    const auto h = editor.world().height(0, 0);
    mutate({{"action", "library_rename"}, {"id", id}, {"name", "项目高山"}});
    check(QFileInfo::exists(content + "/地形/项目高山.wbasset") &&
              QFileInfo::exists(shared + "/地形/高山.wbasset") && editor.world().height(0, 0) == h,
          "project rename preserves placement and shared original");
    check(editor.save(), "save project with native asset");
    check(QFile::rename(content + "/地形/项目高山.wbasset", content + "/地形/外部改名.wbasset"),
          "rename in filesystem");
    mutate({{"action", "library_refresh"}});
    check(editor.libraryAssets().front().toMap()["id"] == id &&
              editor.libraryAssets().front().toMap()["name"] == "外部改名",
          "external rename preserves identity and updates browser");
    check(editor.open(QUrl::fromLocalFile(project)), "reopen directory project");
    settle();
    check(editor.world().height(0, 0) == h && editor.libraryScope() == "project",
          "reopened scene independent of asset pathname");
    mutate({{"action", "library_folder"}, {"path", "备用"}});
    mutate({{"action", "library_move_folder"}, {"path", "地形"}, {"name", "备用/地形"}});
    check(QFileInfo::exists(content + "/备用/地形/外部改名.wbasset"), "MCP nested folder move");
    check(editor.copyProject(QUrl::fromLocalFile(files.path()), "工程乙"), "copy complete directory project");
    settle();
    check(editor.projectContentPath() != content &&
              QFileInfo::exists(editor.projectContentPath() + "/备用/地形/外部改名.wbasset") &&
              editor.world().height(0, 0) == h,
          "project copy includes unused and used Content without external dependency");
    const auto copied = editor.projectPath();
    check(editor.createProject(QUrl::fromLocalFile(files.path()), "工程丙", 128, 128, 42, 12, 0, -60, true),
          "third project");
    settle();
    check(editor.libraryAssets().empty(), "project assets do not leak into another project");
    editor.setLibraryScope("shared");
    check(editor.libraryAssets().size() == 1, "shared source remains");
    check(editor.removeAssetFolder("地形") && !QFileInfo::exists(shared + "/地形"),
          "delete nonempty shared folder without affecting copied projects");
    QDirIterator trash(shared + "/.trash", QStringList{"*.wbasset"}, QDir::Files,
                       QDirIterator::Subdirectories);
    check(trash.hasNext(), "deleted asset recoverable in library trash");
    check(editor.open(QUrl::fromLocalFile(copied)), "open independent project after shared source deletion");
    settle();
    check(editor.world().height(0, 0) == h, "scene survives source deletion");
    check(editor.recentProjects().size() >= 3, "recent projects persisted");
    editor.forgetRecentProject(project);
    check(QFileInfo::exists(project), "removing recent entry keeps project on disk");
    check(editor.createAssetFolder("空目录"), "empty physical directory");
    check(QFileInfo::exists(editor.projectContentPath() + "/空目录"), "empty folder exists on disk");
    // A bad Content scan cannot replace the current project or hide its assets.
    const auto activePath = editor.projectPath();
    const auto activeRoot = editor.libraryPath();
    QFile corrupt(content + "/broken.wbasset");
    check(corrupt.open(QIODevice::WriteOnly) && corrupt.write("invalid") == 7,
          "broken foreign Content fixture");
    corrupt.close();
    check(!editor.open(QUrl::fromLocalFile(project)) && editor.projectPath() == activePath &&
              editor.libraryPath() == activeRoot,
          "failed project Content scan retains active project and library");
    check(QFile::remove(corrupt.fileName()), "remove corrupt test fixture");
    if (auto *dialog = window->findChild<QObject *>("errorDialog"))
        QMetaObject::invokeMethod(dialog, "close");
    // Exercise the actual browser model and project hub on the same QML window.
    auto *toggle = window->findChild<QObject *>("assetShelfToggle");
    check(toggle && QMetaObject::invokeMethod(toggle, "clicked"), "open asset browser");
    QTest::qWait(150);
    std::function<QQuickItem *(QQuickItem *, QString)> find = [&](QQuickItem *p,
                                                                  QString name) -> QQuickItem * {
        if (p->objectName() == name)
            return p;
        for (auto *child : p->childItems())
            if (auto *r = find(child, name))
                return r;
        return nullptr;
    };
    check(
        QTest::qWaitFor([&] { return find(window->contentItem(), "libraryCard-folder:空目录") != nullptr; }),
        "folder is a card in asset grid");
    check(window->setProperty("projectHubOpen", true), "show project hub");
    QTest::qWait(100);
    auto *hub = window->findChild<QObject *>("projectHub");
    check(hub && hub->property("visible").toBool() && window->findChild<QObject *>("hubNewProject"),
          "project launcher has real controls");
    if (qEnvironmentVariableIsSet("WORLDBENCH_TEST_EVIDENCE"))
        check(
            window->grabWindow().save(qEnvironmentVariable("WORLDBENCH_TEST_EVIDENCE") + "/project-hub.png"),
            "launcher evidence");
    QVariant opened;
    check(QMetaObject::invokeMethod(window, "openProject", Q_RETURN_ARG(QVariant, opened),
                                    Q_ARG(QVariant, QUrl::fromLocalFile(copied))) &&
              opened.toBool(),
          "launcher open handler opens project");
    settle();
    check(!window->property("projectHubOpen").toBool(), "successful project open dismisses launcher");
    QTest::qWait(100);
    if (qEnvironmentVariableIsSet("WORLDBENCH_TEST_EVIDENCE"))
        check(window->grabWindow().save(qEnvironmentVariable("WORLDBENCH_TEST_EVIDENCE") +
                                        "/project-browser.png"),
              "browser evidence");
    settle();
    check(editor.createPcgGraph("事务审计", true), "transaction graph fixture");
    const auto graphId = editor.world().creation.graphs.back().id;
    auto graph = editor.world().creation.graphs.back();
    graph.nodes.back().parameters["block"] = "audit:block[state=valid]";
    auto patchGraph = [&] {
        return editor.creationEdit("patch", {{"kind", "graphs"}, {"id", graphId},
                                              {"changes", graph.toJson().toVariantMap()}});
    };
    check(patchGraph() && editor.addPcgVolume(graphId), "transaction graph placed");
    graph.nodes.front().parameters["value"] = .5;
    check(patchGraph(), "transaction graph edit");
    settle();
    const auto assetFile = editor.libraryPath() + "/事务审计.wbasset";
    auto fileBytes = [&] {
        QFile file(assetFile);
        check(file.open(QIODevice::ReadOnly), "transaction asset readable");
        return file.readAll();
    };
    const auto beforeFailure = fileBytes();
    const auto beforeState = editor.world().creation;
    const auto beforeRevision = editor.revision();
    // Simulate a resource reload making an old state invalid. Generation must
    // reject the undo without publishing its older graph to the native file.
    auto &faultWorld = const_cast<wb::World &>(editor.world());
    const auto originalResources = faultWorld.assets;
    auto incompatible = std::make_shared<wb::AssetLibrary>();
    incompatible->catalog["audit:block"].options["state"] = {"other"};
    faultWorld.assets = incompatible;
    editor.undo();
    check(editor.world().creation == beforeState && editor.revision() == beforeRevision &&
              fileBytes() == beforeFailure,
          "failed generation leaves undo state and native asset unchanged");
    faultWorld.assets = originalResources;
    settle();
    if (auto *dialog = window->findChild<QObject *>("errorDialog"))
        QMetaObject::invokeMethod(dialog, "close");
    for (bool redo : {false, true}) {
        const auto bytesBefore = fileBytes();
        bool observed = false, unchangedDuringGeneration = true;
        auto observation = QObject::connect(&editor, &Editor::changed, &feedback, [&] {
            if (editor.creationBusy()) {
                observed = true;
                unchangedDuringGeneration &= fileBytes() == bytesBefore;
            }
        });
        if (redo) editor.redo(); else editor.undo();
        QObject::disconnect(observation);
        check(observed && unchangedDuringGeneration && fileBytes() != bytesBefore,
              "undo redo publish native asset only after generation succeeds");
        settle();
    }
    editor.setMcpEnabled(false);
}
