#pragma once

static void checkSceneOutliner(Editor &editor, QQuickWindow *win,
                               const std::function<QQuickItem *(QQuickItem *, const QString &)> &visualItem) {
    // A long real outliner, scrolled to an actual eye button. Visibility,
    // undo/redo and asynchronous scene notifications must retain that row.
    check(editor.createWorld(32, 42, 24, 0, -60, true), "outliner fixture");
    for (int i = 0; i < 22; ++i)
        editor.addSculptLayer();
    check(QTest::qWaitFor([&] { return !editor.meshBusy() && !editor.commandBusy(); }, 10000),
          "sculpt layer fixture settles");
    auto *list = win->findChild<QQuickItem *>("sceneNodeList");
    check(list && QTest::qWaitFor([&] {
        return list->property("count").toInt() == 30 && list->property("contentHeight").toReal() > 0;
    }, 2500), "stable model contains all scene nodes");
    const auto rowHeight = list->property("contentHeight").toReal() / list->property("count").toInt();
    check(std::abs(rowHeight - 24) < .1, "compact rows have a consistent height");
    const auto scrollToRow = [&](int index) {
        list->setProperty("contentY", list->property("originY").toReal() + index * rowHeight);
    };
    scrollToRow(12);
    QTest::qWait(80);
    const auto nodeId = editor.sceneNodes()[12].toMap()["id"].toString();
    editor.setSelectedNode(nodeId);
    auto *scrolledEye = visualItem(list, "eye_" + nodeId);
    check(scrolledEye && scrolledEye->isVisible(), "scrolled eye delegate exists");
    const qreal scrollBefore = list->property("contentY").toReal();
    const auto eyePoint =
        scrolledEye->mapToScene({scrolledEye->width() / 2, scrolledEye->height() / 2}).toPoint();
    QTest::mouseClick(win, Qt::LeftButton, Qt::NoModifier, eyePoint);
    check(QTest::qWaitFor([&] { return !editor.meshBusy(); }, 10000), "visibility refresh settles");
    check(!editor.layerDetails()["enabled"].toBool() && editor.selectedNode() == nodeId &&
              std::abs(list->property("contentY").toReal() - scrollBefore) < 1,
          "eye toggles actual layer without resetting outliner scroll or selection");
    editor.undo();
    editor.redo();
    editor.setEnvironment({{"haze", 80}});
    QTest::qWait(100);
    check(std::abs(list->property("contentY").toReal() - scrollBefore) < 1,
          "history and unrelated notifications retain outliner scroll");
    check(win->grabWindow().save("test-output/outliner-stable-0.13.0.png"), "capture scrolled outliner");
    const auto listPoint = list->mapToScene({55, 45}).toPoint();
    for (int i = 0; i < 30; ++i) {
        QWheelEvent wheel(listPoint, win->mapToGlobal(listPoint), {}, {0,-120}, Qt::NoButton,
                          Qt::NoModifier, Qt::ScrollUpdate, false);
        QCoreApplication::sendEvent(win, &wheel);
    }
    QTest::qWait(100);
    const auto bottom = list->property("originY").toReal() +
                        list->property("contentHeight").toReal() - list->height();
    check(std::abs(list->property("contentY").toReal() - bottom) < 1, "wheel stops at last scene row");
    auto oldCount = editor.world().heights.layers.size();
    editor.addSculptLayer();
    const auto layerId = editor.selectedNode();
    QTest::qWait(80);
    QTest::keyClick(win, Qt::Key_Delete);
    check(editor.world().heights.layers.size() == oldCount &&
              editor.world().heights.layerIndex(layerId) < 0, "Delete removes selected sculpt layer");
    editor.undo();
    check(editor.world().heights.layerIndex(layerId) > 0, "undo restores deleted layer");

    // Use the scrolled delegates, including the non-active row under the
    // context click. A cached delegate outside the viewport cannot be clicked.
    check(QTest::qWaitFor([&] { return !editor.meshBusy() && !editor.commandBusy() && list->property("count").toInt() == 31; }, 10000),
          "restored sculpt layer reaches the list");
    scrollToRow(12);
    const auto rows = editor.sceneNodes();
    const QString first = rows.at(12).toMap()["id"].toString();
    const QString middle = rows.at(13).toMap()["id"].toString();
    const QString last = rows.at(14).toMap()["id"].toString();
    const auto clickRow = [&](const QString &id, Qt::KeyboardModifiers modifiers, Qt::MouseButton button = Qt::LeftButton) {
        QQuickItem *item = nullptr;
        check(QTest::qWaitFor([&] {
            item = visualItem(list, "outline_" + id);
            return item && item->isVisible() && item->isEnabled() &&
                   list->boundingRect().contains(item->mapToItem(list, item->boundingRect().center()));
        }, 2500), "scrolled sculpt row is inside the viewport");
        QTest::mouseClick(win, button, modifiers, item->mapToScene(item->boundingRect().center()).toPoint());
    };
    const auto matches = [](QStringList actual, QStringList expected) {
        actual.sort();
        expected.sort();
        return actual == expected;
    };
    clickRow(first, Qt::NoModifier);
    check(editor.selectedNodes() == QStringList{first}, "plain click selects one sculpt layer");
    clickRow(last, Qt::ControlModifier);
    check(matches(editor.selectedNodes(), {first, last}), "Ctrl-click adds a non-adjacent row");
    clickRow(first, Qt::ControlModifier);
    check(editor.selectedNodes() == QStringList{last}, "Ctrl-click removes only the clicked row");
    clickRow(first, Qt::NoModifier);
    clickRow(last, Qt::ShiftModifier);
    const QStringList range{first, middle, last};
    check(matches(editor.selectedNodes(), range), "Shift-click includes intervening visible rows");
    check(editor.outlineGroups().isEmpty(), "new scene starts without user groups");
    clickRow(middle, Qt::NoModifier, Qt::RightButton);
    auto *menu = win->findChild<QObject *>("outlineMenu");
    check(menu && QTest::qWaitFor([&] { return menu->property("opened").toBool(); }, 2500),
          "right-click opens the scene outline context menu");
    check(matches(editor.selectedNodes(), range), "right-click preserves the full selection");
    for (const auto *action : {"outlineCopy", "outlineCut", "outlinePaste", "outlineUngroup", "outlineLocate"})
        check(visualItem(win->contentItem(), action), action);
    auto *group = visualItem(win->contentItem(), "outlineGroup");
    check(group && group->isVisible() && group->isEnabled(), "group command is available for selected sculpt layers");
    const qreal leftEdge=list->mapToScene({0,0}).x();
    if(leftEdge>menu->property("width").toReal()+8)
        check(group->mapToScene({group->width(),0}).x()<=leftEdge,
              "outliner menu opens to the left of the list");
    const auto evidence = qEnvironmentVariable("WB_CHROME_EVIDENCE");
    if (!evidence.isEmpty())
        check(QDir().mkpath(evidence) && win->grabWindow().save(evidence + "/outline-menu.png"), "capture outline context menu");
    QTest::mouseClick(win, Qt::LeftButton, Qt::NoModifier, group->mapToScene(group->boundingRect().center()).toPoint());
    check(QTest::qWaitFor([&] {
        return !menu->property("visible").toBool() && editor.outlineGroups().size() == 1 &&
               list->property("count").toInt() == rows.size() + 1;
    }, 2500), "clicking the group action immediately creates one group");
    const auto created = editor.outlineGroups().first().toMap();
    check(!created["id"].toString().isEmpty() && !created["name"].toString().trimmed().isEmpty() &&
          matches(created["members"].toStringList(), range), "group contains precisely the selected layer IDs");
    check(QTest::qWaitFor([&] {
        auto *folder = visualItem(list, "outline_" + created["id"].toString());
        return folder && folder->isVisible();
    }, 2000), "new group appears in the scrolled outline");
    if (!evidence.isEmpty()) {
        QTest::qWait(80);
        check(win->grabWindow().save(evidence + "/outline-group.png"), "capture grouped sculpt layers");
    }
    QTest::keyClick(win, Qt::Key_Z, Qt::ControlModifier);
    check(QTest::qWaitFor([&] {
        return editor.outlineGroups().isEmpty() && list->property("count").toInt() == rows.size();
    }, 2500), "one undo removes the outline group and restores all rows");
    for (const auto &id : range)
        check(editor.world().heights.layerIndex(id) > 0, "undoing the group retains its sculpt layers");
}
