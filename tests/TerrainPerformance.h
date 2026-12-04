#pragma once
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QTimer>
static void terrainPerformance(Editor &editor, QQuickWindow *window, const QString &source,
                               const QString &out) {
    check(!QFile::exists(out) && QDir().mkpath(out), "performance output is a new evidence directory");
    auto digest = [](const QString &path) {
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly))
            throw std::runtime_error("read fixture");
        QCryptographicHash h(QCryptographicHash::Sha256);
        h.addData(&f);
        return h.result().toHex();
    };
    const auto originalHash = digest(source);
    check(QFile::copy(source, out + "/source-copy.wbench"), "copy original performance fixture");
    auto *view = window->findChild<Viewport *>("voxelViewport");
    check(view, "performance viewport");
    QString failure;
    auto errorConnection = QObject::connect(&editor, &Editor::failure, [&](QString s) { failure = s; });
    auto settle = [&] {
        check(QTest::qWaitFor(
                  [&] {
                      return !editor.commandBusy() && !editor.meshBusy() &&
                             view->renderMetrics()->renderedMeshRevision.load() == editor.scene()->revision;
                  },
                  180000),
              "performance CPU and GPU settle");
        check(failure.isEmpty(), "performance operation succeeds");
    };
    settle();
    check(editor.open(QUrl::fromLocalFile(out + "/source-copy.wbench")), "open isolated project");
    settle();
    const int radius = editor.exactRadiusChunks();
    const bool native = QCoreApplication::arguments().contains("--native-instance");
    int centerX = 80, centerZ = 0;
    QString target = "terrain-foundation";
    if (native) {
        for (const auto &instance : editor.world().heights.instances) {
            if (!instance.enabled || instance.libraryOnly) continue;
            const auto center = instance.localToWorld().map(
                {float(instance.width - 1) / 2, float(instance.high), float(instance.depth - 1) / 2});
            if (!editor.world().contains(int(center.x()), 0, int(center.z()))) continue;
            centerX = int(center.x()); centerZ = int(center.z()); target = instance.id;
            break;
        }
        check(target != "terrain-foundation", "performance fixture has scene terrain instance");
    }
    const int centerHeight = editor.world().height(centerX, centerZ);
    view->applyCamera({{"position", QJsonArray{centerX - (native ? 100 : 80),
                                                centerHeight + (native ? 100 : 40), centerZ}},
                       {"yaw", 90}, {"pitch", native ? -45 : -20}});
    settle();
    editor.setSelectedNode(target);
    settle();
    editor.setMcpEnabled(true);
    StabilityBridge bridge(editor);
    window->requestActivate();
    check(QTest::qWaitForWindowActive(window), "performance window is active");
    view->forceActiveFocus();
    auto screen = [&](int x, int z) {
        const auto p = view->viewProjection() * QVector4D(x + .5f, editor.world().height(x, z) + 1.f, z + .5f, 1);
        return view->mapToScene({(p.x()/p.w()+1)*view->width()/2,
                                (1-p.y()/p.w())*view->height()/2}).toPoint();
    };
    QJsonArray rows;
    auto stats = [](std::vector<double> v) {
        std::sort(v.begin(), v.end());
        return QJsonObject{
            {"p50_ms", v[v.size() / 2]}, {"p95_ms", v[size_t((v.size() - 1) * .95)]}, {"max_ms", v.back()}};
    };
    for (int tool = 0; tool < 6; ++tool) {
        editor.setTool(tool);
        editor.setRadius(16);
        editor.setStrength(1);
        settle();
        const auto heights = editor.world().heights;
        const auto cells = editor.world().layerCells;
        const auto initial = editor.revision();
        double first = -1;
        int resident = 0, effects = 0, frames = 0;
        std::vector<double> gaps, inputs;
        int lastFrame = view->frameCounter()->load();
        double lastAt = 0;
        QElapsedTimer clock;
        clock.start();
        auto ms = [&] { return clock.nsecsElapsed() / 1e6; };
        QTimer poll;
        poll.setInterval(2);
        QObject::connect(&poll, &QTimer::timeout, [&] {
            const auto metrics = view->renderMetrics();
            resident = std::max(resident, metrics->residentKiB.load());
            effects = std::max(effects, metrics->effectKiB.load());
            const int frame = view->frameCounter()->load();
            if (frame != lastFrame) {
                const double now = ms();
                if (frames++)
                    gaps.push_back(now - lastAt);
                lastAt = now;
                lastFrame = frame;
            }
            if (first < 0 && metrics->renderedSourceRevision.load() > initial)
                first = ms();
        });
        poll.start();
        if (native)
            QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, screen(centerX - 20, centerZ));
        else editor.beginStroke();
        QPoint lastPoint;
        for (int k = 0; k < 30; ++k) {
            const int x = centerX - 20 + (k % 20) * 2, y = editor.world().height(x, centerZ);
            QElapsedTimer input;
            input.start();
            if (native) {
                lastPoint = screen(x, centerZ);
                QTest::mouseMove(window, lastPoint);
            } else editor.stamp({true, x, y, centerZ, {float(x), float(y), float(centerZ)}, {0, 1, 0}, wb::Grass}, false);
            inputs.push_back(input.nsecsElapsed() / 1e6);
            QTest::qWait(16);
        }
        const double released = ms();
        if (native) QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, lastPoint);
        else editor.endStroke();
        const double endTime = ms() - released;
        settle();
        const double total = ms();
        poll.stop();
        check(editor.exactRadiusChunks() == radius, "performance keeps realtime radius");
        check(window->grabWindow().save(out + QString("/brush-%1.png").arg(tool)),
              "save completed brush frame");
        rows.append(QJsonObject{{"tool", tool},
                                {"method", native ? "native Qt mouse path" : "Editor stamp API"},
                                {"target", target},
                                {"stamp", stats(inputs)},
                                {"first_rendered_revision_ms", first},
                                {"release_to_gpu_settled_ms", total - released},
                                {"end_stroke_ms", endTime},
                                {"last_cpu_build_ms", editor.scene()->buildMilliseconds},
                                {"last_far_build_ms", editor.scene()->farMilliseconds},
                                {"updated_tiles", editor.scene()->updatedFarTiles},
                                {"updated_exact_chunks", editor.scene()->updatedChunks},
                                {"geometry_gpu_peak_mib", resident / 1024.},
                                {"effects_gpu_peak_mib", effects / 1024.},
                                {"observed_frame_gaps", gaps.empty() ? QJsonObject{} : stats(gaps)},
                                {"changed", editor.revision() != initial}});
        QFile partial(out + "/brush-measurements.json");
        check(partial.open(QIODevice::WriteOnly), "save incremental performance measurements");
        partial.write(QJsonDocument(rows).toJson());
        partial.close();
        if (editor.revision() != initial) {
            bridge.call("undo", {{"expected_revision", double(editor.revision())}});
            settle();
            check(editor.world().heights == heights && editor.world().layerCells == cells,
                  "real MCP undo restores complete performance stroke");
        }
    }
    if (QCoreApplication::arguments().contains("--brush-performance-only")) {
        check(digest(source) == originalHash, "original project hash is unchanged");
        editor.setMcpEnabled(false);
        QObject::disconnect(errorConnection);
        return;
    }
    view->frameWorld();
    settle();
    const auto renderPath = out + "/full-map-overview.png";
    auto job = bridge.call("render_full_map", {{"action", "start"},
                                               {"path", renderPath},
                                               {"width", 640},
                                               {"height", 360},
                                               {"samples", 1},
                                               {"expected_revision", double(editor.revision())}});
    check(QTest::qWaitFor([&] { return !editor.fullRender()["busy"].toBool(); }, 300000),
          "large project full-map render completes");
    job = bridge.call("render_full_map", {{"action", "status"}, {"job_id", job["job_id"]}});
    check(job["state"] == "completed" && QImage(renderPath).size() == QSize(640, 360),
          "large project full-map PNG is complete");
    check(digest(source) == originalHash, "original project hash is unchanged");
    QJsonObject report{
        {"method",
         "Editor stroke API with actual D3D11 rendered revision observation; undo and full-map rendering "
         "through real stdio MCP. Frame gaps include event-loop scheduling. VRAM figures are renderer "
         "estimates and omit driver allocations; system RAM peak is not measured."},
        {"source_sha256", QString::fromLatin1(originalHash)},
        {"width", editor.world().width},
        {"depth", editor.world().depth},
        {"terrain_entries", int(editor.world().heights.instances.size())},
        {"exact_radius", radius},
        {"tools", rows},
        {"full_render", job}};
    QFile file(out + "/performance.json");
    check(file.open(QIODevice::WriteOnly), "open performance report");
    file.write(QJsonDocument(report).toJson());
    std::cout << QJsonDocument(report).toJson().constData();
    editor.setMcpEnabled(false);
    QObject::disconnect(errorConnection);
}
