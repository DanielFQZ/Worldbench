#pragma once

static void checkGraphLayout(Editor &editor) {
    const auto id = editor.world().creation.graphs.back().id;
    const auto original = editor.graphData(id);
    const auto revision = editor.revision();
    const auto generated = editor.world().generated;
    const auto modified = editor.modified();
    QSignalSpy restored(&editor, &Editor::layoutRestored);
    QVariantMap empty{{"id", "group-a"}, {"title", "山脊"}, {"text", "石层\n雪线"}, {"color", 4},
                      {"x", -64}, {"y", -40}, {"width", 800}, {"height", 350}, {"members", QVariantList{}}};
    const QVariantList before{empty};
    check(editor.setGraphFrames(id, false, before, {}) && editor.graphFrames(id, false) == before &&
              editor.graphFrames(id, true).isEmpty(), "empty frame isolated by graph kind");
    auto group = empty;
    group["x"] = 64;
    group["members"] = QVariantList{"constant", "surface", "temporarily-removed"};
    const QVariantList frames{group};
    const QVariantList positions{QVariantMap{{"id", "constant"}, {"x", 168}, {"y", 80}},
                                 QVariantMap{{"id", "surface"}, {"x", 478}, {"y", 80}}};
    check(editor.setGraphFrames(id, false, frames, positions) &&
              editor.setGraphFrames(id, false, frames, positions), "repeat layout update is a no-op");
    const auto after = editor.graphData(id);
    const auto nodes = after["nodes"].toList();
    check(nodes.size() == 2 && nodes.first().toMap()["parameters"].toMap()["uiX"].toInt() == 168 &&
              nodes.last().toMap()["parameters"].toMap()["uiX"].toInt() == 478 &&
              editor.graphFrames(id, false) == frames, "move frame with both live nodes, retain missing ID");
    editor.undo();
    check(restored.size() == 1 && editor.graphFrames(id, false) == before && editor.graphData(id) == original,
          "single undo restores frame and every node");
    auto duplicate = group;
    duplicate["id"] = "group-b";
    auto bad = group;
    bad["color"] = 6;
    check(!editor.setGraphFrames(id, false, {group, duplicate}, positions) &&
              !editor.setGraphFrames(id, false, {bad}, positions) &&
              !editor.setGraphFrames(id, false, frames, {positions.front(), QVariantMap{{"id", "surface"}}}) &&
              editor.canRedo() && editor.graphData(id) == original && editor.graphFrames(id, false) == before,
          "bad membership, color or coordinates leave complete layout and redo intact");
    editor.redo();
    check(restored.size() == 2 && editor.graphData(id) == after && editor.graphFrames(id, false) == frames,
          "single redo restores complete frame move");
    check(editor.moveGraphNodes(id, false, {QVariantMap{{"id", "constant"}, {"x", 176}, {"y", 80}}}) &&
              editor.graphFrames(id, false) == frames, "individual movement retains frame metadata");
    editor.undo();
    check(editor.setGraphFrames(id, false, {}, {}) && editor.graphData(id) == after &&
              editor.graphFrames(id, false).isEmpty(), "dissolve frame without removing its nodes");
    editor.undo();
    check(editor.graphFrames(id, false) == frames && editor.revision() == revision &&
              editor.modified() == modified && editor.world().generated == generated,
          "layout edits leave generation and project state intact");
    {
        Editor writer;
        check(writer.setGraphFrames(id, true, before, {}), "store terrain layout without opening a graph");
    }
    Editor reader;
    check(reader.graphFrames(id, true) == before, "closing editor flushes frame title, notes and empty membership");
}
