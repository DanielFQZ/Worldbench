#pragma once
static void assetShelfPerformance(Editor &editor, QQuickWindow *window, const QString &source,
                                  const QTemporaryDir &files) {
    auto *shelf = window->findChild<QQuickItem *>("assetShelf");
    auto *grid = window->findChild<QQuickItem *>("assetShelfGrid");
    auto *view = window->findChild<Viewport *>("voxelViewport");
    check(files.isValid() && view && shelf && grid, "asset browser measurement fixture");
    auto settle = [&] {
        check(QTest::qWaitFor([&] {
            return !editor.meshBusy() && !editor.commandBusy() && editor.scene() &&
                   view->renderMetrics()->renderedMeshRevision.load() == editor.scene()->revision;
        }, 180000), "asset browser measurement scene ready");
    };
    settle();
    if (!source.isEmpty()) {
        const QFileInfo project(source);
        const auto dir = project.dir();
        const auto copy = files.filePath(project.fileName());
        check(QFile::copy(source, copy), "copy project for asset browser measurements");
        if (dir.exists("Content")) {
            QFile marker(files.filePath(".worldbench-project.json"));
            const auto metadata = QJsonDocument(QJsonObject{{"schema", 1}, {"project", project.fileName()}}).toJson();
            check(marker.open(QIODevice::WriteOnly) && marker.write(metadata) == metadata.size() &&
                      QDir().mkpath(files.filePath("Content")), "mark fixture as isolated directory project");
            marker.close();
            QDirIterator it(dir.filePath("Content"), {"*.wbasset"}, QDir::Files | QDir::NoSymLinks,
                            QDirIterator::Subdirectories);
            while (it.hasNext()) {
                const auto path = it.next();
                const auto dest = files.filePath(dir.relativeFilePath(path));
                check(QDir().mkpath(QFileInfo(dest).absolutePath()) && QFile::copy(path, dest),
                      "copy native asset for browser measurements");
            }
        }
        check(editor.open(QUrl::fromLocalFile(copy)), "open isolated browser project");
        settle();
    }
    const int count = int(editor.libraryAssets().size());
    shelf->setProperty("folder", QVariant::fromValue(nullptr));
    for (int pass = 0; pass < 3; ++pass) {
        shelf->setProperty("expanded", false);
        QTest::qWait(250);
        const int height = view->renderMetrics()->pixelHeight.load();
        QElapsedTimer clock;
        clock.start();
        auto ms = [&] { return clock.nsecsElapsed() / 1e6; };
        shelf->setProperty("expanded", true);
        const double setter = ms();
        check(QTest::qWaitFor([&] {
            return grid->height() > 0 && view->renderMetrics()->pixelHeight.load() < height;
        }, 30000), "first resized frame rendered");
        const double resized = ms();
        int visible = 0;
        check(QTest::qWaitFor([&] {
            visible = 0;
            for (int i = 0; i < count; ++i) {
                QQuickItem *card = nullptr;
                QMetaObject::invokeMethod(grid, "itemAtIndex", Q_RETURN_ARG(QQuickItem *, card), Q_ARG(int, i));
                if (!card || card->mapToItem(grid, {0, 0}).y() >= grid->height()) break;
                ++visible;
                bool ready = false;
                for (auto *child : card->findChildren<QQuickItem *>())
                    if (child->property("status").toInt() == 1 && !child->property("source").toUrl().isEmpty())
                        ready = true;
                if (!ready) return false;
            }
            return !count || visible > 0;
        }, 60000), "first visible browser previews ready");
        std::cout << "Asset shelf pass=" << pass << " assets=" << count << " visible=" << visible
                  << " setter_ms=" << setter << " resized_frame_ms=" << resized
                  << " previews_ms=" << ms() << std::endl;
    }
}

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
    {
        // A legacy card missing its embedded PNG must not decode a terrain or
        // rasterize its mesh in the QML property binding on first expansion.
        QString error;
        QJsonObject header;
        wb::World terrain;
        const auto path = shared + "/mountain.wbasset";
        check(wb::SharedLibrary::readAsset(path, header, &terrain, error), "read native terrain card");
        header.remove("thumbnail");
        check(wb::SharedLibrary::saveAsset(path, header, terrain, error) && editor.refreshLibrary(),
              "uncached terrain card fixture");
        const auto key = editor.libraryAssets().front().toMap()["previewKey"].toString();
        QSignalSpy completed(&editor, &Editor::assetThumbnailReady);
        check(!key.isEmpty() && editor.requestAssetThumbnail(id, key).isEmpty() &&
                  editor.requestAssetThumbnail(id, key).isEmpty(),
              "two cold terrain requests are deferred without waiting on rendering");
        check(QTest::qWaitFor([&] { return !editor.requestAssetThumbnail(id, key).isEmpty(); }, 10000),
              "background terrain preview enters cache");
        const auto cached = editor.requestAssetThumbnail(id, key);
        check(completed.size() == 1 && completed.first().at(0) == id && completed.first().at(1) == key &&
                  completed.first().at(2) == cached && cached.startsWith("data:image/png;base64,"),
              "one versioned completion serves both cold requests and later cache hits");
    }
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
    // Let the 300 ms activation refresh from the error dialogs settle before
    // simulating an external rename. Flush any outstanding catalog scan while
    // disk and editor still agree, then sample the revision for MCP as usual.
    QTest::qWait(400);
    check(editor.refreshLibrary(), "catalog settled before external change");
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
    auto *shelf = window->findChild<QQuickItem *>("assetShelf");
    {
        auto *scene = shelf->findChild<QQuickItem *>("createSceneAction");
        check(scene && scene->height()==30 && scene->isEnabled(), "scene command in the project library");
        editor.setLibraryScope("shared");
        check(QTest::qWaitFor([&]{return scene->height()==0 && !scene->isEnabled();}),
              "switching to shared removes project-only commands and their space");
        editor.setLibraryScope("project");
        check(QTest::qWaitFor([&]{return scene->height()==30 && scene->isEnabled();}),
              "switching back restores project-only commands");
    }
    auto *dialog = window->findChild<QObject *>("assetNameDialog");
    auto *field = window->findChild<QQuickItem *>("assetNameField");
    auto *confirm = window->findChild<QQuickItem *>("assetNameConfirm");
    check(shelf && dialog && field && confirm &&
              QMetaObject::invokeMethod(shelf, "renameAsset", Q_ARG(QVariant, id)) &&
              QTest::qWaitFor([&] { return field->hasActiveFocus(); }),
          "open asset rename with input focused");
    auto *contentItem = dialog->property("contentItem").value<QQuickItem *>();
    field->setProperty("text", QString(128, QChar(0x6811)));
    QTest::qWait(80);
    check(contentItem && field->width() > 180 && field->clip() &&
              field->mapToItem(contentItem, QPointF()).x() >= 0 &&
              field->mapToItem(contentItem, QPointF(field->width(), 0)).x() <= contentItem->width() &&
              contentItem->width() < dialog->property("width").toReal() &&
              confirm->property("text") == "确定",
          "long asset name stays within the Chinese rename dialog");
    field->setProperty("text", "   ");
    QTest::keyClick(window, Qt::Key_Return);
    check(!confirm->isEnabled() && field->isVisible(), "blank rename cannot be submitted");
    field->setProperty("text", "外部改名");
    QTest::qWait(80);
    if (qEnvironmentVariableIsSet("WORLDBENCH_TEST_EVIDENCE"))
        check(
            window->grabWindow().save(qEnvironmentVariable("WORLDBENCH_TEST_EVIDENCE") + "/asset-rename.png"),
            "rename evidence");
    QTest::keyClick(window, Qt::Key_Escape);
    check(QTest::qWaitFor([&] { return !field->isVisible(); }) &&
              editor.libraryAssets().front().toMap()["name"] == "外部改名",
          "cancel rename keeps original asset");
    check(editor.save(), "save with scene visible");
    check(QTest::qWaitFor([&] {
        auto url = editor.recentProjects().front().toMap()["thumbnail"].toUrl();
        return !url.isEmpty() && !QImage(url.toLocalFile()).isNull();
    }, 5000), "recent project has a readable local screenshot");
    check(window->setProperty("projectHubOpen", true), "show project hub");
    QTest::qWait(100);
    auto *hub = window->findChild<QObject *>("projectHub");
    check(hub && hub->property("visible").toBool() && window->findChild<QObject *>("hubNewProject"),
          "project launcher has real controls");
    auto *tab = window->findChild<QQuickItem *>("sceneTab");
    auto *status = window->findChild<QQuickItem *>("backgroundBuildStatus");
    auto *menu = window->findChild<QQuickItem *>("mainMenuBar");
    auto *chrome = window->findChild<QQuickItem *>("windowChrome");
    auto *outline = window->findChild<QQuickItem *>("windowOutline");
    auto *launcher = qobject_cast<QQuickItem *>(hub);
    check(tab && status && menu && chrome && launcher && !tab->isVisible() && !status->isVisible() &&
          !menu->isVisible() && launcher->mapToScene({0, 0}).y() == chrome->height() &&
          launcher->height() + chrome->height() == window->height(),
          "hub fills the entire client below the title bar");
    check(outline && outline->isVisible() && outline->size() == window->size(),
          "window outline covers the title bar and client area");
    window->showMaximized();
    check(QTest::qWaitFor([&] { return !outline->isVisible(); }), "maximized window hides outline");
    window->showNormal();
    check(QTest::qWaitFor([&] { return outline->isVisible() && outline->size() == window->size(); }),
          "window outline restored");
    QTest::qWait(120);
    if (qEnvironmentVariableIsSet("WORLDBENCH_TEST_EVIDENCE"))
        check(
            window->grabWindow().save(qEnvironmentVariable("WORLDBENCH_TEST_EVIDENCE") + "/project-hub.png"),
            "launcher evidence");
    // Drive the real card controls against a disposable directory project.
    {
        const auto original = files.filePath("工程丙/工程丙.wbench");
        const auto renamed = files.filePath("改名 丙/改名 丙.wbench");
        auto button = [&](const QString &path, const QString &control) -> QQuickItem * {
            auto *list = find(launcher, "recentProjects");
            auto *body = list ? list->property("contentItem").value<QQuickItem *>() : nullptr;
            if (!body) return nullptr;
            for (auto *item : body->childItems())
                if (item->objectName()=="recentProjectCard" && item->property("filePath")==path && item->isVisible())
                    return find(item, control);
            return nullptr;
        };
        auto press = [&](QQuickItem *item) {
            check(item && item->isEnabled() && item->isVisible(), "recent action is available");
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, item->mapToScene(item->boundingRect().center()).toPoint());
        };
        auto *input = window->findChild<QQuickItem *>("recentNewName");
        auto *popup = window->findChild<QObject *>("recentOperation");
        auto *ok = window->findChild<QQuickItem *>("recentConfirm");
        check(popup && ok && input && button(copied, "recentTrash") &&
              !button(copied, "recentTrash")->isEnabled() && !button(copied, "recentRename")->isEnabled(),
              "open project cannot be renamed or recycled");
        press(button(original, "recentRename"));
        check(QTest::qWaitFor([&]{ return input->hasActiveFocus(); }), "rename focuses the filename");
        input->setProperty("text", "  ");
        check(!ok->isEnabled(), "blank project name disabled");
        input->setProperty("text", "改名 丙");
        QTest::keyClick(window, Qt::Key_Return);
        check(QTest::qWaitFor([&]{ return !popup->property("visible").toBool() && button(renamed, "recentTrash"); })
              && QFileInfo::exists(renamed) && !QFileInfo::exists(original) &&
              QFileInfo::exists(files.filePath("改名 丙/Content")), "directory rename preserves content and updates card");
        press(button(renamed,"recentTrash"));
        check(QTest::qWaitFor([&]{return popup->property("visible").toBool() && ok->isVisible();}) &&
              popup->property("targetPath")==files.filePath("改名 丙") && QFileInfo::exists(renamed),
              "recycling displays the whole directory before touching the disk");
        if (qEnvironmentVariableIsSet("WORLDBENCH_TEST_EVIDENCE"))
            check(window->grabWindow().save(qEnvironmentVariable("WORLDBENCH_TEST_EVIDENCE") +
                                            "/trash-confirm.png"), "delete confirmation evidence");
        QTest::keyClick(window, Qt::Key_Escape);
        check(QTest::qWaitFor([&]{return !popup->property("visible").toBool();}) &&
              QFileInfo::exists(renamed),"escape leaves the project intact");
        if (qEnvironmentVariableIsSet("WORLDBENCH_TEST_EVIDENCE")) {
            auto oldSize = window->size();
            window->resize(540, 600);
            QTest::qWait(150);
            auto *openButton = button(renamed, "recentOpen");
            auto *trashButton = button(renamed, "recentTrash");
            check(openButton && trashButton && openButton->mapToScene({0,0}).x() > 160 &&
                  trashButton->mapToScene({trashButton->width(),0}).x() <= window->width() &&
                  window->grabWindow().save(qEnvironmentVariable("WORLDBENCH_TEST_EVIDENCE") +
                                            "/project-narrow.png"), "narrow launcher keeps actions inside the card");
            window->resize(oldSize);
            QTest::qWait(100);
        }
        press(button(renamed, "recentForget"));
        check(QTest::qWaitFor([&]{ return !button(renamed, "recentForget"); }) && QFileInfo::exists(renamed),
              "forget only removes the card");
        press(button(copied, "recentOpen"));
        check(QTest::qWaitFor([&]{ return !window->property("projectHubOpen").toBool(); }, 15000),
              "open icon opens the project through the normal launcher handler");
    }
    settle();
    check(!window->property("projectHubOpen").toBool(), "successful project open dismisses launcher");
    QTest::qWait(100);
    check(tab->isVisible() && status->isVisible() && menu->isVisible(), "editor chrome restored after opening");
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
    // Exercise the real interactive loader and stable scene identifiers, including
    // an inactive scene that alone retains a reference, then export two worlds.
    check(editor.createPartitionProject(QUrl::fromLocalFile(files.path()), "Maps", 64, 64, 18, 22, 4,
              {{"outside","void"}}), "create scene project");
    settle();
    const QString entry=editor.projectEntry();
    check(editor.activeSceneId()=="main" && editor.projectScenes().size()==1 && editor.projectPath()==entry,
          "project entry opens primary scene");
    check(editor.createProjectScene("Caves","",96,64,43,16,-10,{{"outside","void"}}),
          "create another scene with independent dimensions");
    auto sceneId=[&](const QString &name) {
        for (auto r:editor.projectScenes()) if (r.toMap()["name"].toString()==name) return r.toMap()["id"].toString();
        return QString{};
    };
    const auto caves=sceneId("Caves");
    check(QTest::qWaitFor([&]{
        const auto cards=shelf->property("entries").value<QJSValue>().toVariant().toList();
        for (const auto &card:cards) {
            auto row=card.toMap();
            if (row["kind"]=="scene" && row["id"]==caves) return true;
        }
        return false;
    }), "scene cards join asset grid as individual rows");
    check(!caves.isEmpty() && editor.editProjectScene(caves,"copy","Lake") &&
          editor.editProjectScene(caves,"rename","Caverns") && sceneId("Caverns")==caves,
          "copy and rename use immutable scene IDs");
    const auto lake=sceneId("Lake");
    check(editor.createAssetFolder("Dungeons") && editor.editProjectScene(caves,"move","Dungeons") &&
          editor.editProjectScene(caves,"default") && editor.editProjectScene(lake,"delete"),
          "organize and retire extra scenes");
    check(QFileInfo::exists(files.filePath("Maps/Scenes/"+caves+".wbench")) &&
          !QFileInfo::exists(files.filePath("Maps/Scenes/"+lake+".wbench")), "scene retention and trash paths");
    check(editor.createPcgGraph("linked",true),"create shared graph");
    const auto sharedGraph=editor.world().creation.graphs.back().id;
    check(editor.addPcgVolume(sharedGraph),"bind scene graph");
    settle();
    auto coverUrlFor=[&](const QString &id) {
        for (const auto &item:editor.projectScenes()) {
            const auto row=item.toMap();
            if (row["id"]==id) return row["thumbnail"].toUrl();
        }
        return QUrl{};
    };
    auto readCover=[&](const QString &id) {
        const auto url=coverUrlFor(id);
        if (url.isEmpty()) return QByteArray{};
        QFile file(url.toLocalFile());
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
    };
    check(editor.save() && editor.save(),"save project graph links twice");
    check(QTest::qWaitFor([&]{return !QImage::fromData(readCover("main")).isNull();},12000),
          "consecutive saves publish a readable primary viewport image");
    const auto firstUrl=coverUrlFor("main");
    check(firstUrl.toLocalFile()==files.filePath("Maps/Saved/SceneThumbnails/main.jpg") &&
          coverUrlFor(caves).isEmpty(),"primary thumbnail belongs to the project, empty child has no image");
    check(editor.save() && QTest::qWaitFor([&]{return coverUrlFor("main")!=firstUrl;},12000),
          "repeat save refreshes the scene card URL");
    const auto mainJpeg=readCover("main");
    if (qEnvironmentVariableIsSet("WORLDBENCH_TEST_EVIDENCE"))
        check(QImage::fromData(mainJpeg).save(qEnvironmentVariable("WORLDBENCH_TEST_EVIDENCE")+"/scene-main.png"),
              "primary scene image evidence");
    check(editor.editProjectScene("main","copy","View clone") && readCover(sceneId("View clone"))==mainJpeg &&
          coverUrlFor(sceneId("View clone")).toLocalFile()!=coverUrlFor("main").toLocalFile(),
          "duplicate receives its own viewport image");
    check(editor.editProjectScene(sceneId("View clone"),"delete"),"retire viewport clone");
    check(editor.save(),"queue primary capture immediately before opening a child");
    check(editor.open(QUrl::fromLocalFile(entry)),"project entry reopens configured default");
    settle();
    check(editor.activeSceneId()==caves && editor.world().width==96 && editor.world().seaLevel==-10 &&
          !editor.canUndo() && editor.world().creation.volumes.empty(),"inactive scene state not retained");
    check(!editor.projectAssetReferences(sharedGraph).empty() && !editor.libraryDeleteReason(sharedGraph).isEmpty(),
          "inactive scene protects graph from deletion");
    check(editor.prepareLibraryAsset(sharedGraph),"load existing shared graph in another scene");
    check(editor.renameLibraryAsset(sharedGraph,"linked-renamed"),"rename project asset from second scene");
    auto *camera=qobject_cast<Viewport *>(editor.cameraController());
    check(camera!=nullptr,"scene camera exists");
    camera->applyCamera({{"position",QJsonArray{10,45,30}},{"target",QJsonArray{0,-20,0}}});
    check(editor.setSeaLevel(6) && editor.save(),"save cave-specific sea level");
    check(QTest::qWaitFor([&]{return !QImage::fromData(readCover(caves)).isNull();},12000),
          "saved child receives a viewport image after GPU upload");
    const auto childJpeg=readCover(caves);
    if (qEnvironmentVariableIsSet("WORLDBENCH_TEST_EVIDENCE"))
        check(QImage::fromData(childJpeg).save(qEnvironmentVariable("WORLDBENCH_TEST_EVIDENCE")+"/scene-child.png"),
              "child scene image evidence");
    check(readCover("main")==mainJpeg && childJpeg!=mainJpeg &&
          coverUrlFor(caves).toLocalFile()==files.filePath("Maps/Saved/SceneThumbnails/"+caves+".jpg"),
          "late primary work cannot overwrite a child or vice versa");
    check(QTest::qWaitFor([&]{
        for (const auto &card:shelf->property("entries").value<QJSValue>().toVariant().toList()) {
            const auto row=card.toMap();
            if (row["id"]==caves && row["thumbnail"].toUrl()==coverUrlFor(caves)) return true;
        }
        return false;
    }),"browser receives child thumbnail after saving");
    auto switchTo=[&](const QString &id) {
        QSignalSpy done(&editor,&Editor::projectReadFinished);
        check(editor.openProjectScene(id) && QTest::qWaitFor([&]{return !done.isEmpty();},30000)
                  && done.front().front().toBool(),"scene switch succeeds");
        settle();
        check(editor.activeSceneId()==id && !editor.canUndo(),"scene history reset");
    };
    switchTo("main");
    check(editor.world().width==64 && editor.world().seaLevel==4 && editor.world().creation.volumes.size()==1 &&
          editor.world().creation.graphs.front().name=="linked-renamed","shared asset follows rename across scene boundary");
    switchTo(caves);
    check(editor.world().seaLevel==6,"saved independent scene state");
    check(editor.copyProject(QUrl::fromLocalFile(files.path()),"CopyMaps") && editor.projectScenes().size()==2,
          "copy all scenes and their project references");
    settle();
    const auto primary=sceneId("主场景");
    check(readCover("main")==childJpeg && readCover(primary)==mainJpeg &&
          coverUrlFor(primary).toLocalFile().startsWith(files.filePath("CopyMaps/")),
          "directory copy remaps thumbnails with the scene IDs");
    check(!primary.isEmpty() && editor.exportProjectScenes(QUrl::fromLocalFile(files.path()),{"main",primary}),
          "start batch export");
    check(QTest::qWaitFor([&]{return !editor.exportBusy();},60000) &&
          QFileInfo::exists(files.filePath("CopyMaps-Worlds/Caverns/level.dat")) &&
          QFileInfo::exists(files.filePath("CopyMaps-Worlds/主场景/level.dat")),
          "two independent exported saves");
    // A schema-1 directory must remain intact until its first successful write.
    const QString legacy=files.filePath("Legacy");
    check(QDir().mkpath(legacy+"/Content") && QFile::copy(entry,legacy+"/Legacy.wbench"),"legacy snapshot");
    QFile manifest(legacy+"/.worldbench-project.json");
    check(manifest.open(QIODevice::WriteOnly) && manifest.write(R"({"schema":1,"project":"Legacy.wbench"})")>0,
          "legacy entry");
    manifest.close();
    {
        QString leaseError;
        wb::ProjectSession lease(legacy+"/Legacy.wbench");
        check(lease.acquire(leaseError),"simulate another writer holding old project");
        check(editor.open(QUrl::fromLocalFile(legacy+"/Legacy.wbench")) && editor.projectReadOnly(),
              "locked legacy scene opens in read-only mode");
        settle();
        check(QDir(legacy+"/Content").entryList(QDir::Files|QDir::Hidden).isEmpty() &&
              !QFileInfo::exists(legacy+"/Saved/Backups"),"read-only open cannot publish assets or upgrade");
    }
    check(editor.open(QUrl::fromLocalFile(legacy+"/Legacy.wbench")),"legacy directory opens");
    settle();
    check(editor.activeSceneId()=="main" && editor.save(),"save migrates single-scene project");
    QDirIterator backups(legacy+"/Saved/Backups",{"*.wbench"},QDir::Files,QDirIterator::Subdirectories);
    check(backups.hasNext(),"legacy snapshot backed up");
    // A standalone file never owns the whole folder, even when it is named after the folder.
    const auto single = files.filePath("Portable/Portable.wbench");
    const auto movedFile = files.filePath("Portable/单文件.wbench");
    const auto neighbour = files.filePath("Portable/Neighbour.wbench");
    check(QDir().mkpath(files.filePath("Portable")) && QFile::copy(entry, single) &&
          QFile::copy(entry, neighbour) && editor.open(QUrl::fromLocalFile(single)),
          "prepare standalone project beside a second project");
    settle();
    check(editor.open(QUrl::fromLocalFile(legacy+"/Legacy.wbench")), "release standalone project");
    settle();
    check(editor.renameRecentProject(single,"单文件") && QFileInfo::exists(movedFile) &&
          QFileInfo::exists(neighbour) && !QFileInfo::exists(single), "rename one portable file in place");
    auto reject = [&](bool result) {
        check(!result && QFileInfo::exists(neighbour) && QFileInfo::exists(movedFile),
              "recent project checks never overwrite or remove neighbouring files");
        if (auto *dialog = window->findChild<QObject *>("errorDialog")) QMetaObject::invokeMethod(dialog,"close");
    };
    reject(editor.renameRecentProject(movedFile, "Neighbour"));
    reject(editor.trashRecentProject(movedFile,files.filePath("Portable")));
    {
        wb::ProjectSession other(movedFile);
        QString leaseError;
        check(other.acquire(leaseError),"simulate a writer using the portable file");
        reject(editor.renameRecentProject(movedFile,"Locked"));
    }
    if (qEnvironmentVariableIsSet("WORLDBENCH_TEST_RECYCLE"))
        check(editor.trashRecentProject(movedFile,movedFile) && !QFileInfo::exists(movedFile) &&
              QFileInfo::exists(neighbour),"recycle just the portable project");
    // The renamed primary entry must still locate both scenes and their previews.
    check(editor.renameRecentProject(entry, "MovedMaps"), "rename inactive multi-scene project");
    const auto moved = files.filePath("MovedMaps/MovedMaps.wbench");
    check(editor.open(QUrl::fromLocalFile(moved)) && editor.projectScenes().size()==2 &&
          editor.projectEntry()==moved && !coverUrlFor(caves).isEmpty(),
          "renamed multi-scene project opens with both scenes and child cover");
    settle();
    check(editor.open(QUrl::fromLocalFile(legacy+"/Legacy.wbench")), "return to legacy project");
    settle();
    if (qEnvironmentVariableIsSet("WORLDBENCH_TEST_RECYCLE")) {
        // Only the disposable multi-scene fixture inside this QTemporaryDir is eligible.
        check(QFileInfo(moved).absoluteDir().absolutePath()==files.filePath("MovedMaps") &&
              editor.trashRecentProject(moved, files.filePath("MovedMaps")) &&
              !QFileInfo::exists(files.filePath("MovedMaps")) && QFileInfo::exists(legacy+"/Legacy.wbench"),
              "confirmed temporary project goes to recycle bin without affecting its neighbours");
    }
    check(editor.setSeaLevel(13) && editor.modified(),"local scene has pending edits");
    check(manifest.open(QIODevice::Append) && manifest.write("\n")==1,"simulate concurrent manifest change");
    manifest.close();
    check(!editor.save() && editor.modified() && editor.world().seaLevel==13,
          "concurrent write preserves pending local state");
    wb::World diskWorld;
    QString diskError;
    check(wb::loadProject(legacy+"/Legacy.wbench",diskWorld,diskError) && diskWorld.seaLevel==4,
          "stale editor cannot rewrite the scene before detecting changed manifest");
}
