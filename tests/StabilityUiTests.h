#pragma once
#include <QQmlComponent>
#include <QColor>
#include <QTimer>
#include <QPointer>
#include <memory>

// Included after UiTests' check helper. Every MCP call uses the shipped stdio
// bridge; direct Editor calls are only fixture setup and GUI lifecycle actions.
class StabilityBridge {
    QProcess process;
    QByteArray pending;
    int serial = 0;
  public:
    explicit StabilityBridge(Editor &editor) {
        auto args = QJsonDocument::fromJson(editor.mcpConfiguration().toUtf8()).object()["mcpServers"]
                        .toObject()["worldbench"].toObject()["args"].toArray();
        QStringList arguments;
        for (auto value : args) arguments << value.toString();
        process.start(QCoreApplication::applicationDirPath() + "/WorldbenchMcp.exe", arguments);
        check(process.waitForStarted(5000), "stability stdio bridge starts");
        check(!request("initialize", {}).contains("error"), "stability MCP initializes");
        send({{"jsonrpc", "2.0"}, {"method", "notifications/initialized"}});
    }
    ~StabilityBridge() { process.kill(); process.waitForFinished(3000); }
    void kill() { process.kill(); process.waitForFinished(3000); }
    void send(const QJsonObject &object) {
        process.write(QJsonDocument(object).toJson(QJsonDocument::Compact) + '\n');
        check(process.waitForBytesWritten(5000), "stdio request written");
    }
    int start(const QString &method, const QJsonObject &params) {
        const int id = ++serial;
        send({{"jsonrpc", "2.0"}, {"id", id}, {"method", method}, {"params", params}});
        return id;
    }
    QJsonObject response(int id) {
        QJsonObject response;
        check(QTest::qWaitFor([&] {
            pending += process.readAllStandardOutput();
            while (pending.contains('\n')) {
                const auto at = pending.indexOf('\n');
                auto message = QJsonDocument::fromJson(pending.left(at)).object();
                pending.remove(0, at + 1);
                if (message["id"].toInt() == id) { response = message; return true; }
            }
            return false;
        }, 30000), "stdio response arrives");
        return response;
    }
    QJsonObject request(const QString &method, const QJsonObject &params) { return response(start(method, params)); }
    QJsonObject call(const QString &name, QJsonObject args = {}, bool expectError = false) {
        auto envelope = request("tools/call", {{"name", name}, {"arguments", args}});
        check(!envelope.contains("error"), "MCP valid JSON-RPC envelope");
        const auto result = envelope["result"].toObject();
        if (result["isError"].toBool() != expectError)
            std::cerr << QJsonDocument(result).toJson().toStdString();
        check(result["isError"].toBool() == expectError, "MCP expected success/error contract");
        return QJsonDocument::fromJson(result["content"].toArray().first().toObject()["text"].toString().toUtf8()).object();
    }
};

static void runStabilityChecks(Editor &editor, QQmlApplicationEngine &engine, QQuickWindow *window) {
    QTemporaryDir files;
    auto settle = [&] { check(QTest::qWaitFor([&] { return !editor.assetBusy() && !editor.meshBusy(); }, 30000), "stability scene settles"); };
    settle();
    check(editor.createWorld(32, 1, 10, 0, -60, true), "small stability world");
    {
        QString error;
        std::atomic_bool stop{false};
        wb::TerrainInstance land;
        land.id="region-test";land.name="Test"; land.width=land.depth=512;
        auto recipe=wb::terrainRecipe(land,3);
        QElapsedTimer timer;
        timer.start();
        check(wb::bakeTerrain(land,recipe,error,stop) && land.region && land.image,"bake mixed biome");
        std::cout<<"terrain 512 generation ms "<<timer.restart()<<std::endl;
        check(wb::regionAt({land},100,240,{})<.1 && wb::regionAt({land},410,240,{})>.9,"position dependent biome fields");
        auto world=editor.world();
        world.heights.instances.push_back(land);
        auto bytes=wb::encodeProject(world,error);
        check(!bytes.isEmpty(),"encode generated landscape");
        std::cout<<"terrain project encode ms "<<timer.restart()<<std::endl;
        wb::World parsed;
        check(wb::decodeProject(bytes,parsed,error) && parsed.heights.instances.front()==land,"graph and region roundtrip");
        std::cout<<"terrain project decode ms "<<timer.restart()<<std::endl;
        auto mesh=wb::buildTerrainAssetPreview(land);
        float dark=1,light=0;
        for(auto &v:mesh->opaque){dark=std::min(dark,v.r);light=std::max(light,v.r);}
        check(light-dark>.3,"terrain preview has elevation colours");
        for(QString op:{"erode","weather","displace","combine","levels","slope","altitude","terrace","blur"}) {
            wb::PcgGraph test;
            test.id=land.id;
            test.nodes={{"in","grayscale",{}},{"op",op,{}},{"out","output_height",{}}};
            test.connections={{"in","value","op",op=="combine"?"a":"value"},{"op","value","out","value"}};
            if(op=="combine" || op=="displace")test.connections.push_back({"in","value","op",op=="combine"?"b":"guide"});
            auto left=wb::previewHeight(land,test.toJson(),"op",-1,stop);
            auto right=wb::previewHeight(land,test.toJson(),"in",-1,stop);
            check(left && right && *left!=*right,"terrain modifier changes elevations");
        }
        {
            auto t=land;
            wb::PcgGraph network; network.id=t.id;
            network.nodes={{"in","grayscale",{}},{"ridge","ridge",{}},{"lake","radial",{}},
                {"stream","combine",{{"mode",3}}},{"rain","flow",{}},{"mud","mix",{}},{"out","output_height",{}},
                {"wet","output_wetness",{}},{"bank","output_riverbank",{}},{"path","spline",{}}};
            auto wire=[&](QString a,QString b,QString port="value"){network.connections.push_back({a,"value",b,port});};
            wire("ridge","stream","a");wire("lake","stream","b");wire("path","stream","mask");wire("stream","rain");
            wire("rain","wet");wire("path","bank");wire("stream","mud","a");wire("in","mud","b");wire("mud","out");
            t.draft=network.toJson();
            auto saved=world;
            saved.heights.instances={t};
            auto binary=wb::encodeProject(saved,error);
            check(wb::decodeProject(binary,saved,error)&&saved.heights.instances.front()==t,"draft survives reopen");
            int progress=0;
            check(wb::bakeTerrain(t,t.draft,error,stop,256,[&](int n,QString){progress=n;}) &&
                t.image->width==256 && t.channels[0] && t.channels[4] && progress>90 &&
                t.draft.isEmpty(),"manual build produces separate channels");
            // Use the interior control point, outside the instance edge feather.
            auto values=wb::terrainChannelsAt({t},332,194,t.id);
            check(values[4]>.9 && values[1]==0,"bank follows spline, disconnected channel stays clear");
            saved.heights.instances={t};
            binary=wb::encodeProject(saved,error);
            check(wb::decodeProject(binary,saved,error)&&saved.heights.instances.front()==t,"channel roundtrip");
        }
        {
            const auto rows=wb::terrainCatalog();
            QSet<QString> types;
            for(auto entry:rows) {
                auto row=entry.toObject();
                auto type=row["type"].toString();
                check(!type.isEmpty() && !types.contains(type) && !row["description"].toString().isEmpty() &&
                      !row["category"].toString().isEmpty(),"terrain catalog is documented");
                types.insert(type);
            }
            auto study=land;
            study.recipe={{"nodes",QJsonArray{QJsonObject{{"type","escarpment"}}}}};
            const auto baked=study.image;
            wb::upgradeTerrainGraph(study);
            check(wb::validateDraft(study.recipe,error) && study.image==baked &&
                !types.contains("escarpment"),"replace obsolete example graph without touching pixels");
            wb::TerrainInstance patch;
            patch.id="patch";patch.name="patch";patch.width=patch.depth=257;
            patch.blend=1;patch.low=0;patch.high=40;patch.feather=0;
            const auto graph=wb::terrainRecipe(patch,4);
            check(wb::bakeTerrain(patch,graph,error,stop,257) && patch.coverage &&
                  patch.apply(44,0,128)==44 && patch.apply(44,128,128)>44,
                  "procedural coverage preserves lower layer at edges");
            const auto middle=patch.apply(44,128,128);
            check(middle>patch.apply(44,8,128),"instance edge transitions fade the upper layer");
            const auto full=patch.image;
            int reused=0;
            check(wb::bakeTerrain(patch,graph,error,stop,257,[&](int,QString msg){reused+=msg.contains("复用");}) &&
                  *patch.image==*full && reused>0,"unchanged inputs are reused");
            auto copy=world;
            copy.heights.instances={land,patch};
            auto bytes=wb::encodeProject(copy,error);
            wb::World reopened;
            check(wb::decodeProject(bytes,reopened,error) && reopened.heights.instances==copy.heights.instances,
                "instance mask and channels survive file round trip");
            auto changed=graph;
            auto nodes=changed["nodes"].toArray();
            auto node=nodes.first().toObject(),params=node["parameters"].toObject();
            params["seed"]=903;node["parameters"]=params;nodes[0]=node;changed["nodes"]=nodes;
            check(wb::bakeTerrain(patch,changed,error,stop,257) && *patch.image!=*full,
                  "changed upstream seed invalidates cached height");
            std::atomic_bool cancel{true};
            const auto last=patch.image;
            check(!wb::bakeTerrain(patch,graph,error,cancel,257) && patch.image==last,"cancel leaves last bake intact");
        }
        auto old=land;
        old.recipe={};old.region.reset();old.rotationY=42;old.inverted=true;
        auto source=old.image;
        check(wb::bakeTerrain(old,wb::terrainRecipe(old),error,stop) && old.image==source && old.inverted &&
              old.rotationY==42,"legacy input is exact passthrough");
        auto again=land;
        check(wb::bakeTerrain(again,recipe,error,stop) && *again.image==*land.image,"repeatable terrain");
        stop.store(true);
        check(!wb::bakeTerrain(land,recipe,error,stop) && land.image==source,"cancel keeps prior result");
        Editor generator;
        check(generator.createWorld(128,1,10,0,-60,true),"generator fixture");
        generator.generateTerrain("",{},3);
        check(QTest::qWaitFor([&]{return !generator.generatingTerrain();},15000) &&
              !generator.world().heights.instances.empty(),"new terrain asset");
        auto id=generator.world().heights.instances.back().id;
        auto png=files.filePath("height.png");
        check(generator.exportTerrainImage(id,QUrl::fromLocalFile(png)) && wb::loadHeightmap(png,error) &&
              *wb::loadHeightmap(png,error)==*source,"lossless PNG");
        check(generator.createLandscapeMaterial(3),"mixed landscape material");
        wb::WorldOptions options;
        options.width=options.depth=256;
        options.flat=true;
        auto mixed=wb::World::create(options);
        land.x=mixed.originX; land.z=mixed.originZ;
        land.width=land.depth=256; land.low=48;land.high=202;
        mixed.heights.instances.push_back(land);
        mixed.creation.graphs=generator.world().creation.graphs;
        wb::PcgVolume range;
        range.id="landscape";
        range.graphId=mixed.creation.graphs.back().id;
        range.min={float(land.x),0,float(land.z)};
        range.max=range.min+QVector3D(256,256,256);
        mixed.creation.volumes.push_back(range);
        check(mixed.rebuildCreation(error),"apply generated material across regions");
        int hot=0,snow=0,grass=0;
        QImage colors(256,256,QImage::Format_RGB32);
        for (int z=0;z<256;++z) for (int x=0;x<256;++x) {
            int wx=land.x+x,wz=land.z+z;
            int h=mixed.height(wx,wz);
            QString name=mixed.palette[mixed.block(wx,h,wz)].name;
            hot+=x<80 && (name=="minecraft:terracotta" || name=="minecraft:blackstone");
            snow+=x>180 && name=="minecraft:snow_block";
            grass+=x>180 && name=="minecraft:grass_block";
            colors.setPixel(x,z,qRgb(std::clamp(h,0,255),name=="minecraft:terracotta"?1:name=="minecraft:blackstone"?2:
                name=="minecraft:snow_block"?3:name=="minecraft:grass_block"?4:0,int(wb::regionAt(mixed.heights.instances,wx,wz,{})*255)));
        }
        std::cout<<"terrain west rock, east snow, east grass "<<hot<<" "<<snow<<" "<<grass<<std::endl;
        check(hot>1000 && snow>100 && grass>100,"climate zones use actual world blocks");
        if (qEnvironmentVariableIsSet("WB_LANDSCAPE_EVIDENCE")) colors.save(qEnvironmentVariable("WB_LANDSCAPE_EVIDENCE"));
    }
    const auto project = QUrl::fromLocalFile(files.filePath("shared.wbench"));
    check(editor.save(project), "first editor saves fixture");
    {
        Editor second;
        check(second.open(project) && second.projectReadOnly(), "second editor opens read-only");
        check(!second.save(project), "read-only editor refuses overwrite");
        check(second.save(QUrl::fromLocalFile(files.filePath("copy.wbench"))) && !second.projectReadOnly(),
              "read-only editor can save independent copy");
        auto external = editor.world(); external.setBlock(0, 12, 0, wb::Glass);
        QString error;
        check(wb::saveProject(project.toLocalFile(), external, error), "external writer fixture");
        check(!editor.save(project) && editor.modified() == false, "stale disk overwrite refused");
        check(editor.open(project) && editor.world().block(0, 12, 0) == wb::Glass, "explicit reload accepts external edit");
    }
    check(editor.createPcgGraph("稳定性图", true) && editor.addPcgVolume(), "create evaluated graph");
    auto graph = editor.world().creation.graphs.front().toJson();
    const auto graphId = graph["id"].toString();
    auto nodes = graph["nodes"].toArray();
    auto node = nodes[0].toObject(), parameters = node["parameters"].toObject();
    // Leave room between the source and sink for an additional branch.
    parameters["uiX"] = -160; node["parameters"] = parameters; nodes[0] = node; graph["nodes"] = nodes;
    const auto generated = editor.world().generated;
    check(editor.creationEdit("graph", graph.toVariantMap()) && editor.world().generated == generated,
          "layout-only edit retains generated content");
    editor.undo(); check(editor.world().generated == generated, "layout undo does not generate");
    editor.redo(); check(editor.world().generated == generated, "layout redo does not generate");

    wb::StructureAsset asset;
    asset.id = "stability-asset"; asset.name = "稳定性结构";
    asset.width = asset.depth = 8; asset.height = 8;
    asset.blocks.push_back({0, 0, 0, "minecraft:stone"});
    check(editor.creationEdit("add", {{"kind", "assets"}, {"changes", asset.toJson().toVariantMap()}}), "asset gesture fixture");
    editor.setMcpEnabled(true);
    {
        StabilityBridge bridge(editor);
        auto tools = bridge.request("tools/list", {})["result"].toObject()["tools"].toArray();
        check(tools.size() >= 12, "actual MCP tool catalog available");
        auto info = bridge.call("world_info");
        check(info["revision"].toDouble() == double(editor.revision()), "MCP reads authoritative revision");
        const auto revision = editor.revision();
        auto bad = asset.toJson(); auto badBlocks = bad["blocks"].toArray();
        auto block = badBlocks[0].toObject(); block["x"] = "invalid"; badBlocks[0] = block; bad["blocks"] = badBlocks;
        bridge.call("creation", {{"action", "edit"}, {"operation", "patch"}, {"expected_revision", double(revision)},
                    {"data", QJsonObject{{"kind", "assets"}, {"id", asset.id}, {"changes", QJsonObject{{"blocks", badBlocks}}}}}}, true);
        check(editor.revision() == revision && editor.world().creation.assets.front().blocks[0].x == 0,
              "invalid MCP coordinates leave state and revision untouched");
        check(editor.beginCreationParameterEdit(), "start numeric gesture transaction");
        bridge.call("undo", {{"expected_revision", double(revision)}}, true);
        for (int x : {1, 2, 3})
            check(editor.previewCreationParameter("patch", {{"kind", "assets"}, {"id", asset.id},
                          {"changes", QVariantMap{{"pivot", QVariantList{x, 0, 0}}}}}), "stage numeric preview");
        check(editor.revision() == revision && editor.world().creation.assets.front().pivot.x() == 0,
              "numeric previews do not write authoritative state");
        editor.endCreationParameterEdit();
        check(editor.revision() == revision + 1 && editor.world().creation.assets.front().pivot.x() == 3,
              "numeric release commits once");
        bridge.call("undo", {{"expected_revision", double(editor.revision())}});
        check(editor.world().creation.assets.front().pivot.x() == 0, "one MCP undo removes complete GUI gesture");
        bridge.call("redo", {{"expected_revision", double(editor.revision())}});
        check(editor.world().creation.assets.front().pivot.x() == 3, "MCP redo restores complete GUI gesture");
        bridge.call("undo", {{"expected_revision", double(revision)}}, true);
        bridge.call("creation", {{"action", "cave_analysis"}, {"asset_id", asset.id}, {"expected_revision", double(editor.revision())}});
    }

    // Real QML controls and native Qt mouse/key events: one release, one undo;
    // Escape does not insert a restoring command or consume the redo branch.
    auto mouseGesture = [&](const QString &url, const QString &idProperty, const QString &id,
                            const QString &controlName, const QString &selected) {
        QQmlComponent component(&engine, QUrl(url));
        auto *object = component.create(engine.rootContext());
        check(object, "stability editor component loads");
        object->setParent(window);
        auto *item = qobject_cast<QQuickItem *>(object);
        check(item, "stability component is visual");
        item->setParentItem(window->contentItem()); item->setZ(10000);
        item->setWidth(window->width()); item->setHeight(window->height());
        item->setProperty(idProperty.toUtf8().constData(), id);
        if (!selected.isEmpty()) item->setProperty("selected", selected);
        window->requestActivate();
        check(QTest::qWaitForWindowActive(window), "gesture window active");
        QTest::qWait(100);
        std::function<QQuickItem *(QQuickItem *)> find = [&](QQuickItem *parent) -> QQuickItem * {
            if (parent->objectName() == controlName) return parent;
            for (auto *child : parent->childItems()) if (auto *result = find(child)) return result;
            return nullptr;
        };
        auto *control = find(item);
        check(control && control->isVisible(), "numeric gesture control visible");
        const auto original = editor.world().creation;
        auto drag = [&](bool cancel) {
            const auto point = control->mapToScene({control->width() / 2, control->height() / 2}).toPoint();
            QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, point);
            QTest::mouseMove(window, point + QPoint(12, 0), 20);
            QTest::mouseMove(window, point + QPoint(24, 0), 20);
            check(editor.commandBusy() && editor.world().creation == original, "QML drag stages without generation");
            if (cancel) QTest::keyClick(window, Qt::Key_Escape);
            QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, point + QPoint(24, 0));
            QTest::qWait(40);
        };
        drag(false);
        check(editor.world().creation != original && !editor.commandBusy(), "QML release commits gesture");
        editor.undo(); check(editor.world().creation == original, "one undo restores pre-drag state");
        check(editor.canRedo(), "redo branch exists before cancelled gesture");
        drag(true);
        check(editor.world().creation == original && editor.canRedo() && !editor.commandBusy(),
              "Escape cancels without new history");
        if (idProperty == "graphId") {
            auto named = [&](QString name) {
                std::function<QQuickItem *(QQuickItem *)> lookup = [&](QQuickItem *p) -> QQuickItem * {
                    if (p->objectName() == name) return p;
                    for (auto *child : p->childItems()) if (auto *found = lookup(child)) return found;
                    return nullptr;
                };
                return lookup(item);
            };
            auto center = [](QQuickItem *p) { return p->mapToScene({p->width()/2,p->height()/2}).toPoint(); };
            auto *card = named("pcgNode_constant"), *wire = named("pcgWire_surface_value");
            check(card && wire && (!named("pcgPin_surface:out") || !named("pcgPin_surface:out")->isVisible()), "graph with terminal sink");
            auto *canvas = named("pcgCanvas"), *inspector = named("pcgInspector"), *field = named("pcgFieldPreview");
            check(canvas && inspector && field && inspector->isAncestorOf(control) && inspector->isAncestorOf(field) &&
                  canvas->mapToItem(item,{canvas->width(),0}).x()<=inspector->mapToItem(item,{0,0}).x() &&
                  card->height()<=80, "compact canvas and separate right-hand inspector");
            auto previewReady = [&](const QString &nodeId) {
                return field->isVisible() && field->property("activeNode").toString()==nodeId &&
                       field->property("status").toInt()==1;
            };
            check(QTest::qWaitFor([&]{return previewReady("constant");},3000), "selected node preview loads");
            auto evidence = [&](const QString &name) {
                const auto folder=qEnvironmentVariable("WB_CHROME_EVIDENCE",qEnvironmentVariable("WORLDBENCH_TEST_EVIDENCE"));
                if (!folder.isEmpty())
                    check(window->grabWindow().save(folder+"/"+name+".png"),"capture graph inspector");
            };
            evidence("pcg-cards");
            auto a = wire->property("a").toPointF();
            auto grab = card->mapToScene({60,14}).toPoint();
            auto move = grab + QPoint(-64,80);
            QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,grab);
            QTest::mouseMove(window,move,40);
            check(QTest::qWaitFor([&] { return wire->property("a").toPointF() != a; },1500) &&
                  editor.world().creation == original, "wire moves with card before commit");
            auto *out = named("pcgPin_constant:out");
            check(out && (center(out)-wire->mapToScene(wire->property("a").toPointF()).toPoint()).manhattanLength() < 2,
                  "dragged curve anchored on socket");
            auto endpoint=wire->property("a").toPointF();
            QElapsedTimer latency;
            latency.start();
            QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,move,1);
            check(wire->property("a").toPointF()==endpoint && editor.world().creation==original,
                  "release retains position without rewriting asset");
            auto *other = named("pcgNode_surface");
            QPoint start2 = other->mapToScene({56,14}).toPoint();
            auto oldB=wire->property("b").toPointF();
            QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,start2,1);
            QTest::mouseMove(window,start2+QPoint(0,48),1);
            check(QTest::qWaitFor([&]{return wire->property("b").toPointF()!=oldB;},1000),
                  "second node tracks immediately after moving first");
            std::cout<<"release to next PCG drag ms "<<latency.elapsed()<<std::endl;
            QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,start2+QPoint(0,48));
            editor.undo();
            editor.undo();
            check(wire->property("a").toPointF()==a && wire->property("b").toPointF()==oldB, "two undo steps restore layout");
            auto pin = [&](const QString &name) {
                auto *p = named("pcgPin_"+name);
                check(p && p->isVisible(), "visible port found");
                return center(p);
            };
            const auto input = pin("surface:value"), output = pin("constant:out");
            check(input==other->mapToScene({0,53}).toPoint() && output==card->mapToScene({card->width(),53}).toPoint(),
                  "resting input and output straddle the card edges");
            auto dragPort = [&](QPoint from, QPoint to, Qt::KeyboardModifiers mods = Qt::NoModifier) {
                QTest::mousePress(window,Qt::LeftButton,mods,from);
                QTest::mouseMove(window,to,20);
                QTest::mouseRelease(window,Qt::LeftButton,mods,to);
            };
            const auto outsideInput = input-QPoint(4,0), outsideOutput = output+QPoint(4,0);
            QTest::mouseClick(window,Qt::LeftButton,Qt::AltModifier,outsideInput);
            check(editor.world().creation.graphs.front().connections.empty(), "Alt click on outer half disconnects input");
            auto *preview = named("pcgWirePreview"), *outputLabel = named("pcgPinLabel_constant:out");
            check(preview && outputLabel, "output label and preview found");
            const auto labelOrigin = center(outputLabel), nearOutput = output+QPoint(24,-8);
            auto *surfaceLabel = named("pcgPinLabel_surface:value");
            check(surfaceLabel && surfaceLabel->mapToItem(other,{0,0}).x()==12 &&
                  qAbs(card->width()-outputLabel->mapToItem(card,{outputLabel->width(),0}).x()-12)<.1 &&
                  other->height()==card->height(), "parameter count has no effect on the port rows or padding");
            QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,outsideInput);
            QTest::mouseMove(window,nearOutput,20);
            check(QTest::qWaitFor([&]{return canvas->property("snapped").toBool();},1000) &&
                  (center(out)-output-(nearOutput-output)*.3).manhattanLength() <= 1 &&
                  center(outputLabel)==labelOrigin &&
                  (center(out)-preview->mapToScene(preview->property("a").toPointF()).toPoint()).manhattanLength() <= 1,
                  "reverse snap pulls only the output dot and wire by thirty percent");
            QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,nearOutput);
            check(editor.world().creation == original && pin("constant:out")==output,
                  "reverse drag snaps before entering the card and releases at a distance");
            const auto empty = output + QPoint(60,125);
            dragPort(input,empty);
            check(editor.world().creation.graphs.front().connections.empty(), "drag input to empty canvas disconnects");
            dragPort(input,named("pcgNode_constant")->mapToScene({60,14}).toPoint());
            check(editor.world().creation == original, "reverse drag onto card header snaps to output");
            dragPort(output,empty,Qt::ShiftModifier);
            QTest::qWait(100);
            for (auto k : QByteArray("MULTIPLY")) QTest::keyClick(window,Qt::Key(k));
            QTest::keyClick(window,Qt::Key_Return);
            check(QTest::qWaitFor([&] { return editor.world().creation.graphs.front().nodes.size()==3; },1500) &&
                  editor.world().creation.graphs.front().connections.size()==2 &&
                  editor.world().creation.graphs.front().nodes.back().type=="multiply", "Shift drag adds a node from a connected output");
            QTest::qWait(180);
            window->grabWindow().save(QCoreApplication::applicationDirPath()+"/pcg28.png");
            const auto branched = editor.world().creation;
            const auto multiply = branched.graphs.front().nodes.back().id;
            auto *target = named("pcgNode_"+multiply), *inputLabel = named("pcgPinLabel_"+multiply+":a");
            auto *inputA = named("pcgPin_"+multiply+":a"), *inputB = named("pcgPin_"+multiply+":b");
            check(target && inputLabel && inputA && inputB, "two input snap fixture");
            const auto header = target->mapToScene({100,15}).toPoint();
            const auto rowA = target->mapToScene({136,53}).toPoint();
            const auto centerA = center(inputA), labelA = center(inputLabel);
            check((centerA-empty).manhattanLength() <= 1, "new node puts its edge socket at the drop point");
            QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,outsideOutput);
            QTest::mouseMove(window,header,20);
            check(QTest::qWaitFor([&]{return inputB->property("hot").toBool();},1000),
                  "card header prefers free B over occupied A");
            const auto nearA = centerA-QPoint(24,8);
            QTest::mouseMove(window,nearA,20);
            check(QTest::qWaitFor([&]{return inputA->property("hot").toBool();},1000) &&
                  (center(inputA)-centerA-(nearA-centerA)*.3).manhattanLength() <= 1 && center(inputLabel)==labelA,
                  "input dot moves thirty percent in both axes without shifting the label");
            QTest::mouseMove(window,rowA,20);
            check(QTest::qWaitFor([&]{return center(inputA)!=centerA && center(inputA).y()==centerA.y();},1000) &&
                  !inputB->property("hot").toBool() && canvas->property("snapped").toBool(),
                  "full input row selects occupied A precisely");
            const auto pulled = center(inputA);
            check(pulled==target->mapToScene({3,53}).toPoint() && center(inputLabel)==labelA &&
                  pulled.x()+7 < inputLabel->mapToScene({0,0}).x() &&
                  (pulled-preview->mapToScene(preview->property("b").toPointF()).toPoint()).manhattanLength() <= 1 &&
                  editor.world().creation == branched, "socket and preview stop before the fixed label without editing graph");
            if (qEnvironmentVariableIsSet("WORLDBENCH_TEST_EVIDENCE"))
                window->grabWindow().save(qEnvironmentVariable("WORLDBENCH_TEST_EVIDENCE")+"/pcg-snap.png");
            const auto nearHeader = header-QPoint(0,39);
            QTest::mouseMove(window,nearHeader-QPoint(0,24),20);
            check(QTest::qWaitFor([&]{return !canvas->property("snapped").toBool();},1000),
                  "leaving the card's attraction radius clears the target");
            QTest::mouseMove(window,nearHeader,20);
            check(QTest::qWaitFor([&]{return inputB->property("hot").toBool();},1000),
                  "approaching a header from above prefers the free input");
            if (qEnvironmentVariableIsSet("WORLDBENCH_TEST_EVIDENCE"))
                window->grabWindow().save(qEnvironmentVariable("WORLDBENCH_TEST_EVIDENCE")+"/pcg-approach.png");
            QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,nearHeader);
            const auto &connections = editor.world().creation.graphs.front().connections;
            check(connections.size()==3 && connections.back().toNode==multiply && connections.back().toPort=="b" &&
                  pin(multiply+":a")==centerA, "release uses final snap target and resets attraction");
            {
                const auto savedZoom=canvas->property("zoom");
                canvas->setProperty("zoom",.49);
                auto *single=named("pcgBlock_surface"), *multi=named("pcgBlock_"+multiply);
                auto *pathA=named("pcgWire_"+multiply+"_a"), *pathB=named("pcgWire_"+multiply+"_b");
                auto *socketA=named("pcgPin_"+multiply+":a"), *socketB=named("pcgPin_"+multiply+":b");
                check(single && multi && single->isVisible() && multi->isVisible() &&
                      multi->width()>single->width() && multi->height()>single->height() &&
                      multi->x()>=0 && multi->x()+multi->width()<=multi->parentItem()->width(),
                      "compact two-input block grows across and down inside the original card");
                const auto smallA=pin(multiply+":a"),smallB=pin(multiply+":b");
                const auto wireEnd=[](QQuickItem *line){
                    return line->mapToScene(line->property("b").toPointF()).toPoint();
                };
                check(pathA && pathB && socketA && socketB && smallA.x()==smallB.x() &&
                      smallA.y()<smallB.y() && wireEnd(pathA)==smallA && wireEnd(pathB)==smallB &&
                      smallA.x()==multi->mapToScene({0,0}).toPoint().x() &&
                      pin(multiply+":out").x()==multi->mapToScene({multi->width(),0}).toPoint().x(),
                      "both compact input rows have separate wires and pins on the widened edges");
                auto *hint=named("graphPortHint");
                QTest::mouseMove(window,smallA,20);
                check(hint && QTest::qWaitFor([&]{
                    return hint->isVisible() && hint->property("portKey")==multiply+":a";
                },1500),"compact pin shows the canvas label after hovering");
                const auto pinColumn=hint->mapFromScene(smallB).x();
                check(!hint->isEnabled() && (pinColumn<=-10 || pinColumn>=hint->width()+10),
                      "compact hint is passive and clears the entire input column");
                evidence("pcg-port-hint");
                QTest::mouseMove(window,smallB,20);
                check(QTest::qWaitFor([&]{
                    return hint->isVisible() && hint->property("portKey")==multiply+":b";
                },1500),"adjacent input remains hoverable after first hint");
                evidence("pcg-compact-multi-input");
                const auto revision=editor.revision();
                QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,smallB);
                check(!hint->isVisible() && !pathB->isVisible() && pathA->isVisible() && socketB->property("hot").toBool(),
                      "compact input B lifts only its own connection");
                QTest::mouseMove(window,smallA,20);
                check(QTest::qWaitFor([&]{
                    return socketA->property("hot").toBool() && !socketB->property("hot").toBool() &&
                           canvas->property("snapped").toBool() && wireEnd(preview)==center(socketA);
                },1000),"compact input A attracts the preview independently of B");
                QTest::keyClick(window,Qt::Key_Escape);
                QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,smallA);
                check(pathA->isVisible() && pathB->isVisible() && wireEnd(pathA)==smallA &&
                      wireEnd(pathB)==smallB && editor.revision()==revision,
                      "cancelling compact reroute restores both input rows without editing");
                canvas->setProperty("zoom",savedZoom);
            }
            editor.undo();
            check(editor.world().creation == branched, "one undo restores both original branches");
            const auto rowB = named("pcgNode_"+multiply)->mapToScene({172,79}).toPoint();
            const auto freeEnd = output + QPoint(240,-110);
            const auto beforeLift = editor.revision();
            auto *lifted = named("pcgWire_"+multiply+"_a");
            QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,centerA);
            QTest::mouseMove(window,freeEnd,20);
            check(QTest::qWaitFor([&] {
                return preview->isVisible() && lifted && !lifted->isVisible() &&
                       (preview->mapToScene(preview->property("a").toPointF()).toPoint()-output).manhattanLength() <= 1 &&
                       (preview->mapToScene(preview->property("b").toPointF()).toPoint()-freeEnd).manhattanLength() <= 1;
            },1000), "dragging a connected input lifts its wire from the original output without a ghost");
            check(!named("pcgPin_"+multiply+":a")->property("live").toBool() &&
                  named("pcgWire_surface_value")->isVisible() && editor.revision()==beforeLift,
                  "lifting a wire frees the input visually and leaves sibling branches untouched");
            if (qEnvironmentVariableIsSet("WORLDBENCH_TEST_EVIDENCE"))
                window->grabWindow().save(qEnvironmentVariable("WORLDBENCH_TEST_EVIDENCE")+"/pcg-lift.png");
            QTest::keyClick(window,Qt::Key_Escape);
            QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,freeEnd);
            check(lifted->isVisible() && !preview->isVisible() && named("pcgPin_"+multiply+":a")->property("live").toBool() &&
                  editor.revision()==beforeLift, "Escape puts the wire back without editing history");
            dragPort(centerA,rowA);
            check(editor.revision()==beforeLift, "dropping a tail back onto the same row is a no-op");
            dragPort(centerA,rowB);
            check(editor.world().creation.graphs.front().connections.size()==2 &&
                  named("pcgWire_"+multiply+"_b") && !named("pcgWire_"+multiply+"_a") && named("pcgWire_surface_value"),
                  "plain drag moves only the grabbed tail to a different row");
            editor.undo();
            check(editor.world().creation == branched, "one undo restores the lifted tail");
            dragPort(input,rowB,Qt::ControlModifier);
            check(editor.world().creation.graphs.front().connections.size()==2 &&
                  named("pcgWire_"+multiply+"_b") && !named("pcgWire_surface_value"), "Ctrl reroutes only the dragged branch to row B");
            editor.undo();
            dragPort(pin(multiply+":out"),canvas->mapToScene({45,canvas->height()*.7}).toPoint());
            QTest::qWait(100);
            for (auto k : QByteArray("INVERT")) QTest::keyClick(window,Qt::Key(k));
            QTest::keyClick(window,Qt::Key_Return);
            check(QTest::qWaitFor([&]{return editor.world().creation.graphs.front().nodes.size()==4;},1500) &&
                  editor.world().creation.graphs.front().nodes.back().type=="invert", "free port still opens the connected node picker");
            const auto tail = editor.world().creation.graphs.front().nodes.back().id;
            const auto beforeInvalid = editor.revision();
            dragPort(pin(tail+":out"),rowB);
            dragPort(pin(multiply+":b"),named("pcgNode_"+tail)->mapToScene({90,18}).toPoint());
            dragPort(pin(multiply+":out"),rowA);
            dragPort(input,canvas->mapToScene({canvas->width()+20,75}).toPoint());
            check(editor.revision()==beforeInvalid, "cycles in either direction, self-links and drops outside canvas are ignored");
            dragPort(pin(tail+":out"),named("pcgNode_surface")->mapToScene({148,53}).toPoint());
            check(editor.world().creation.graphs.front().connections.size()==3 &&
                  editor.world().creation.graphs.front().connections.back().fromNode==tail &&
                  editor.world().creation.graphs.front().connections.back().toNode=="surface",
                  "explicit row replaces an occupied input");
            editor.undo();
            editor.undo();
            check(editor.world().creation == branched, "replacement and node creation each undo once");
            const auto originalZoom = canvas->property("zoom").toDouble();
            canvas->setProperty("zoom",originalZoom*.65);
            const auto scaledSource = pin("constant:out"), scaledInput = pin(multiply+":a");
            QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,scaledSource);
            QTest::mouseMove(window,scaledInput-QPoint(27,0),20);
            check(QTest::qWaitFor([&]{return canvas->property("snapped").toBool();},1000),
                  "zoomed out canvas snaps at the same screen distance");
            QTest::mouseMove(window,scaledInput-QPoint(36,0),20);
            check(QTest::qWaitFor([&]{return !canvas->property("snapped").toBool();},1000),
                  "zoomed out canvas releases the target outside the screen radius");
            QTest::keyClick(window,Qt::Key_Escape);
            QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,scaledInput-QPoint(36,0));
            auto *branch = named("pcgWire_"+multiply+"_a");
            check(branch, "branch available after undo");
            const auto mid = (pin("constant:out")+pin(multiply+":a"))/2;
            const auto ink = branch->property("ink").value<QColor>();
            QTest::mouseMove(window,mid,20);
            check(QTest::qWaitFor([&]{return branch->property("ink").value<QColor>().lightness() > ink.lightness();},1000),
                  "hover brightens curved wire");
            QTest::mouseMove(window,mid+QPoint(-35,0),20);
            check(QTest::qWaitFor([&]{return branch->property("ink").value<QColor>() == ink;},1000),
                  "moving off curve restores normal color");
            const auto pan = canvas->property("pan").toPointF();
            QTest::mousePress(window,Qt::RightButton,Qt::NoModifier,mid);
            QTest::mouseMove(window,mid+QPoint(34,12),20);
            check(QTest::qWaitFor([&]{return canvas->property("pan").toPointF()!=pan;},1000),
                  "right drag on wire pans the canvas");
            QTest::mouseRelease(window,Qt::RightButton,Qt::NoModifier,mid);
            check(editor.world().creation==branched, "returning from pan to the wire does not disconnect");
            QTest::mouseClick(window,Qt::RightButton,Qt::NoModifier,mid);
            check(editor.world().creation.graphs.front().connections==original.graphs.front().connections,
                  "right click removes only the hit wire from a branched output");
            editor.undo();
            canvas->setProperty("zoom",originalZoom);
            auto *picker = canvas->findChild<QObject *>("pcgAddMenu");
            const auto beforeOutputDrag = editor.revision();
            dragPort(output,output-QPoint(0,100));
            check(picker && QTest::qWaitFor([&]{return picker->property("visible").toBool();},1000) &&
                  editor.world().creation == branched, "dragging a branched output to blank canvas offers a new node without disconnecting");
            QTest::keyClick(window,Qt::Key_Escape);
            check(QTest::qWaitFor([&]{return !picker->property("visible").toBool();},1000) &&
                  editor.revision()==beforeOutputDrag, "closing the picker preserves every output branch and history");
            dragPort(centerA,(output+centerA)/2-QPoint(10,0));
            check(editor.world().creation.graphs.front().connections==original.graphs.front().connections,
                  "dropping a tail where its hidden curve used to be disconnects just that branch");
            editor.undo();
            check(editor.world().creation == branched, "one undo restores the disconnected branch");
            editor.undo();
            check(editor.world().creation == original, "single undo removes new node and wire");
            canvas->forceActiveFocus();
            QTest::keyClick(window,Qt::Key_A,Qt::ControlModifier);
            QTest::keyClick(window,Qt::Key_D,Qt::ControlModifier);
            check(editor.world().creation.graphs.front().nodes.size() == 4 &&
                  editor.world().creation.graphs.front().connections.size() == 2,
                  "node duplication copies internal wires");
            editor.undo();
            check(editor.world().creation == original, "group duplication undoes in one step");
            QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,output);
            QTest::mouseMove(window,empty,40);
            QTest::keyClick(window,Qt::Key_Escape);
            QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,empty);
            check(editor.world().creation == original && canvas->property("mode").toString().isEmpty(),
                  "Escape cancels loose wire");

            QTest::mouseDClick(window,Qt::LeftButton,Qt::NoModifier,named("pcgNode_constant")->mapToScene({60,16}).toPoint());
            QTest::mouseDClick(window,Qt::LeftButton,Qt::NoModifier,(input+output)/2);
            check(!picker->property("visible").toBool() && editor.world().creation==original,
                  "double clicking a card or wire does not add a node");
            QTest::mouseClick(window,Qt::RightButton,Qt::NoModifier,empty);
            check(QTest::qWaitFor([&]{return picker->property("visible").toBool();},1000),
                  "right click on blank canvas opens node search");
            const auto rightWhere=picker->property("where");
            QTest::keyClick(window,Qt::Key_Escape);
            check(QTest::qWaitFor([&]{return !picker->property("visible").toBool();},1000),"close right-click search");
            QTest::mouseDClick(window,Qt::LeftButton,Qt::NoModifier,empty);
            check(QTest::qWaitFor([&]{return picker->property("visible").toBool();},1000) &&
                  picker->property("where")==rightWhere && canvas->property("mode").toString().isEmpty(),
                  "double click opens the same picker at the same position and ends box selection");
            QTest::qWait(100);
            for (auto k : QByteArray("PERLIN")) QTest::keyClick(window,Qt::Key(k));
            QTest::keyClick(window,Qt::Key_Return);
            check(QTest::qWaitFor([&]{return editor.world().creation.graphs.front().nodes.size()==3;},1500),
                  "add a noise node to the canvas");
            const auto noiseId=editor.world().creation.graphs.front().nodes.back().id;
            auto *noise=named("pcgNode_"+noiseId);
            check(noise && noise->height()==named("pcgNode_constant")->height() &&
                  pin(noiseId+":out")==noise->mapToScene({noise->width(),53}).toPoint(),
                  "noise card retains its compact footprint and right-edge socket");
            auto selectCard=[&](const QString &nodeId) {
                auto *cardItem=named("pcgNode_"+nodeId);
                check(cardItem && cardItem->isVisible(),"node available for selection");
                QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,cardItem->mapToScene({50,15}).toPoint());
            };
            selectCard("constant");
            check(QTest::qWaitFor([&]{return previewReady("constant") && !named("pcgParameter_seed");},3000),
                  "selecting another card removes the noise controls");
            selectCard(noiseId);
            check(QTest::qWaitFor([&]{return previewReady(noiseId) && named("pcgParameter_seed");},3000),
                  "clicking a noise card exposes its controls and preview");
            auto *seed=named("pcgParameter_seed");
            check(inspector->isAncestorOf(seed) && seed->isVisible() && seed->width()>30,
                  "seed is edited in the right-hand inspector");
            const auto beforeSeed=field->property("source").toUrl();
            const auto beforeEdit=editor.world().creation;
            QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,seed->mapToScene({seed->width()-10,seed->height()/2}).toPoint());
            check(QTest::qWaitFor([&]{return previewReady(noiseId) && field->property("source").toUrl()!=beforeSeed;},3000) &&
                  editor.world().creation.graphs.front().nodes.back().parameters["seed"].toInt()==43 &&
                  editor.world().creation.graphs.front().nodes.front()==beforeEdit.graphs.front().nodes.front(),
                  "editing the selection changes only its own seed and preview");
            const auto editedPreview=field->property("source").toUrl();
            evidence("pcg-noise");
            dragPort(pin(noiseId+":out"),named("pcgNode_surface")->mapToScene({90,15}).toPoint());
            selectCard("surface");
            check(editor.world().creation.graphs.front().connections.front().fromNode==noiseId &&
                  QTest::qWaitFor([&]{return previewReady("surface") && field->property("source").toUrl()==editedPreview &&
                      named("pcgRef_block") && inspector->isAncestorOf(named("pcgRef_block"));},3000),
                  "selecting the rewired output shows the downstream preview and material picker");
            editor.undo();
            editor.undo();
            check(editor.world().creation==beforeEdit,"rewiring and editing the selection each undo once");
            editor.undo();
            check(editor.world().creation==original,"undo noise node creation");

            // Reopen a layout saved when cards occupied only the port rows.
            const auto savedLayout=editor.graphData(graphId);
            const auto *firstCard=named("pcgNode_constant");
            check(firstCard && editor.moveGraphNodes(graphId,false,
                  {QVariantMap{{"id","surface"},{"x",firstCard->x()},{"y",firstCard->y()+160}}}),
                  "prepare a stacked legacy layout");
            const auto stackedLayout=editor.graphData(graphId);
            item->setProperty("graphId",QString());
            item->setProperty("graphId",graphId);
            check(QTest::qWaitFor([&]{return !canvas->property("awaitingLayout").toBool();},2000),
                  "reopening a graph fits the compact cards");
            card=named("pcgNode_constant");
            other=named("pcgNode_surface");
            check(card && other && card->x()==other->x() && other->y()-card->y()==160 && card->y()+card->height()<other->y() &&
                  card->mapToItem(canvas,{0,0}).y()>=0 &&
                  other->mapToItem(canvas,{0,other->height()}).y()<=canvas->height(),
                  "stacked cards fit without displacing their saved positions");
            const auto corner=other->mapToScene({0,other->height()}).toPoint();
            dragPort(corner+QPoint(-20,-6),corner+QPoint(28,-24));
            check(other->property("chosen").toBool() && !card->property("chosen").toBool(),
                  "box selection reaches the bottom of the compact card");
            const auto constantCenter=center(card);
            QTest::mouseClick(window,Qt::LeftButton,Qt::ShiftModifier,constantCenter);
            check(card->property("chosen").toBool() && other->property("chosen").toBool(),
                  "Shift click adds a card to the selection");
            const auto surfaceCenter=center(other);
            const auto fromY=card->y(), toY=other->y();
            if (qEnvironmentVariableIsSet("WORLDBENCH_TEST_EVIDENCE"))
                window->grabWindow().save(qEnvironmentVariable("WORLDBENCH_TEST_EVIDENCE")+"/pcg-stacked.png");
            QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,surfaceCenter);
            QTest::mouseMove(window,surfaceCenter+QPoint(0,24),20);
            check(QTest::qWaitFor([&]{return card->y()>fromY && card->y()-fromY==other->y()-toY;},1000),
                  "dragging a selected card moves the entire group");
            QTest::keyClick(window,Qt::Key_Escape);
            QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,surfaceCenter);
            QTest::mouseClick(window,Qt::LeftButton,Qt::ControlModifier,surfaceCenter);
            check(card->property("chosen").toBool() && !other->property("chosen").toBool(),
                  "Ctrl click removes only that card");
            check(editor.graphData(graphId)==stackedLayout && editor.world().creation==original,
                  "opening and selecting cards leave saved positions and graph untouched");
            editor.undo();
            check(editor.graphData(graphId)==savedLayout && editor.world().creation==original,
                  "reopening the saved layout takes no undo step");
            selectCard("surface");
            check(QTest::qWaitFor([&]{return previewReady("surface");},3000),"surface selected before language switch");
            editor.setLanguage("en");
            check(QTest::qWaitFor([&] {
                auto *label=named("pcgParamLabel_probability");
                return label && inspector->isAncestorOf(label) && label->property("text").toString()=="Weight by probability" &&
                       label->width()>0 && !label->property("truncated").toBool() &&
                       label->height()>=label->property("contentHeight").toDouble()-1;
            },1500),"translated material label fits in the inspector");
            evidence("pcg-en");
            editor.setLanguage("zh-CN");

            // Ten compact chains stress the same canvas with a scatter graph.
            // Even parameter-heavy nodes must fit their original 96-unit rows.
            wb::PcgGraph dense;
            dense.id="dense-inspector";
            dense.version=2;
            const QStringList chain={"perlin","remap","curve","range","invert","output_scatter"};
            for (int row=0;row<10;++row) {
                QString previous;
                for (int col=0;col<chain.size();++col) {
                    const auto nodeId=chain[col]+QString::number(row);
                    QJsonObject params{{"uiX",col*256},{"uiY",row*96}};
                    if (!col) params["seed"]=100+row;
                    dense.nodes.push_back({nodeId,chain[col],params});
                    if (col) dense.connections.push_back({previous,"value",nodeId,"value"});
                    previous=nodeId;
                }
            }
            check(editor.creationEdit("add",{{"kind","graphs"},{"changes",dense.toJson().toVariantMap()}}),
                  "create a dense PCG graph");
            item->setProperty("graphId",dense.id);
            check(QTest::qWaitFor([&]{
                return named("pcgNode_output_scatter9") && !canvas->property("awaitingLayout").toBool();
            },3000),"dense graph fitted");
            for (const auto &entry:dense.nodes) {
                auto *n=named("pcgNode_"+entry.id);
                check(n && n->height()<=80 && n->width()<256 &&
                      n->x()==entry.parameters["uiX"].toInt() && n->y()==entry.parameters["uiY"].toInt() &&
                      canvas->boundingRect().contains(n->mapRectToItem(canvas,n->boundingRect())),
                      "compact cards retain coordinates and fit without overlap");
            }
            for (const auto &link:dense.connections)
                check(named("pcgWire_"+link.toNode+"_value"),"dense graph retains its wires");
            const auto denseBefore=editor.world().creation;
            QSignalSpy fields(&editor,&Editor::fieldsReady);
            selectCard("perlin0");
            selectCard("perlin9");
            selectCard("perlin5");
            check(QTest::qWaitFor([&]{
                auto *seedControl=named("pcgParameter_seed");
                return seedControl && seedControl->property("value").toInt()==105000 && previewReady("perlin5");
            },5000) && !fields.isEmpty() && fields.last().at(1).toMap().keys()==QStringList{"perlin5"} &&
                  field->property("source").toUrl()==QUrl(editor.pcgPreview(dense.id,"perlin5")),
                  "rapid selection shows only the final node's parameters and preview");
            evidence("pcg-dense");
            {
                const auto fitZoom=canvas->property("zoom");
                const auto fitPan=canvas->property("pan");
                const auto states=item->property("computedStates");
                const auto setZoom=[&](double factor) {
                    canvas->setProperty("zoom",factor);
                    canvas->setProperty("pan",QPointF(28,(canvas->height()-factor*936)/2));
                };
                // Isolate the status display from asynchronous evaluation. The
                // graph tests cover invalidation and successful field builds.
                item->setProperty("computedStates",QVariantMap{{"perlin5","built"},{"remap5","error"}});
                auto *block=named("pcgBlock_perlin5"), *caption=named("pcgBlockLabel_perlin5");
                auto *fullLight=named("pcgBuildLight_perlin5"), *compactLight=named("pcgBlockLight_perlin5");
                auto *failed=named("pcgBlockLight_remap5"), *pending=named("pcgBlockLight_curve5");
                auto *path=named("pcgWire_remap5_value"), *blockInput=named("pcgPin_remap5:value");
                auto *blockOutput=named("pcgPin_perlin5:out"), *socketLabel=named("pcgPinLabel_perlin5:out");
                check(block && caption && fullLight && compactLight && failed && pending &&
                      path && blockInput && blockOutput && socketLabel,"shared graph block and status lights available");
                setZoom(.50);
                check(!block->isVisible() && fullLight->isVisible() && fullLight->property("buildState").toString()=="built" &&
                      socketLabel->isVisible(),"full cards show status and labels at 50 percent");
                setZoom(.45);
                check(block->isVisible() && caption->isVisible() && compactLight->isVisible() &&
                      !fullLight->isVisible() && !socketLabel->isVisible() &&
                      caption->mapToItem(block,{0,caption->height()/2}).y()>block->height() &&
                      !caption->property("text").toString().isEmpty(),"compact names below category blocks");
                auto lightColor=[](QQuickItem *p){return p->property("color").value<QColor>();};
                const auto green=lightColor(compactLight),red=lightColor(failed),yellow=lightColor(pending);
                check(green==lightColor(fullLight) && green.green()>green.red() && red.red()>red.green() &&
                      yellow.red()>yellow.blue() && yellow.green()>yellow.blue() &&
                      pending->property("buildState").toString()=="pending" && failed->property("buildState").toString()=="error",
                      "green built, yellow unbuilt and red failed status lights");
                auto endpointsMatch=[&]{
                    return (center(blockOutput)-path->mapToScene(path->property("a").toPointF()).toPoint()).manhattanLength()<=1 &&
                           (center(blockInput)-path->mapToScene(path->property("b").toPointF()).toPoint()).manhattanLength()<=1;
                };
                check(blockInput->isVisible() && blockOutput->isVisible() && endpointsMatch(),
                      "compact wire terminates on both visible sockets");
                item->setProperty("computedStates",states);
                check(failed->property("buildState").toString()=="built" && compactLight->property("buildState").toString()=="built",
                      "real PCG compiler marks the active branch green");
                dragPort(pin("curve5:out"),center(blockInput));
                check(failed->property("buildState").toString()=="error" && editor.world().creation==denseBefore,
                      "a cycle flashes red at the drop target and preserves the valid graph");
                evidence("pcg-dense-blocks");
                check(QTest::qWaitFor([&]{return failed->property("buildState").toString()=="built";},3000),
                      "rejected wire restores the actual compiled state");
                setZoom(.20);
                const auto lightBox=compactLight->mapRectToItem(block,{0,0,compactLight->width(),compactLight->height()});
                const auto titleBox=caption->mapRectToItem(block,{0,0,caption->width(),caption->height()});
                auto *nextRow=named("pcgBlock_perlin6");
                check(compactLight->isVisible() && caption->isVisible() && nextRow &&
                      lightBox.right()<titleBox.left() && qAbs(lightBox.center().y()-titleBox.center().y())<.1 &&
                      qAbs(lightBox.left()+titleBox.right()-block->width())<.1 &&
                      lightBox.top()>=block->height() && lightBox.bottom()<nextRow->mapToItem(block,{0,0}).y(),
                      "20 percent centers light and name together between dense rows");
                evidence("pcg-dense-twenty");
                auto *compactHint=named("graphPortHint");
                QTest::mouseMove(window,center(blockOutput),20);
                check(compactHint && QTest::qWaitFor([&]{
                    return compactHint->isVisible() && compactHint->property("output").toBool();
                },1500), "20 percent output shows a passive label");
                QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,center(blockOutput));
                check(!compactHint->isVisible() && canvas->property("mode").toString()=="wire" && caption->isVisible() && endpointsMatch(),
                      "compact socket starts wiring at 20 percent");
                QTest::keyClick(window,Qt::Key_Escape);
                QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,center(blockOutput));
                setZoom(.19);
                check(block->isVisible() && path->isVisible() && !caption->isVisible() && !compactLight->isVisible() &&
                      !blockInput->isVisible() && !blockOutput->isVisible() && endpointsMatch(),
                      "overview draws blocks and wires without names, lights or ports");
                evidence("pcg-dense-overview");
                setZoom(.15);
                selectCard("remap5");
                check(item->property("selected").toString()=="remap5","overview can select a block at minimum zoom");
                const auto grabPoint=center(block);
                QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,grabPoint);
                QTest::mouseMove(window,grabPoint+QPoint(12,9),20);
                check(canvas->property("mode").toString()=="move" && endpointsMatch(),
                      "overview drag keeps the wire attached without hitting invisible pins");
                QTest::keyClick(window,Qt::Key_Escape);
                QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,grabPoint+QPoint(12,9));
                canvas->setProperty("zoom",fitZoom);
                canvas->setProperty("pan",fitPan);
                check(editor.world().creation==denseBefore,"zoom and cancelled grabs preserve the saved graph");
            }
            selectCard("output_scatter5");
            check(QTest::qWaitFor([&]{
                auto *spacing=named("pcgParameter_spacing");
                return spacing && inspector->isAncestorOf(spacing) && spacing->width()>30 &&
                       previewReady("output_scatter5");
            },5000),"scatter settings replace the noise parameters in the inspector");
            auto *spacing=named("pcgParameter_spacing");
            QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,
                              spacing->mapToScene({spacing->width()-10,spacing->height()/2}).toPoint());
            auto denseAfter=denseBefore;
            for (auto &n:denseAfter.graphs.back().nodes)
                if (n.id=="output_scatter5") n.parameters["spacing"]=13;
            check(editor.world().creation==denseAfter,"scatter edit targets only the selected output");
            editor.undo();
            check(editor.world().creation==denseBefore,"one undo restores the entire dense graph");
            item->setProperty("graphId",graphId);
            editor.undo();
            check(editor.world().creation==original,"dense graph navigation takes no undo steps");

        }
        item->setVisible(false);
        object->deleteLater();
        QTest::qWait(100);
    };
    // Pivot coordinates were replaced by viewport handles; the native gesture,
    // cancellation and single-undo regression lives in worldbench_builder_ui.
    const auto graphNow = editor.world().creation.graphs.front();
    const auto numeric = std::find_if(graphNow.nodes.begin(), graphNow.nodes.end(), [](const auto &n) { return n.parameters["value"].isDouble(); });
    check(numeric != graphNow.nodes.end(), "graph has numeric input");
    mouseGesture("qrc:/PcgGraphEditor.qml", "graphId", graphId, "pcgParameter_value", numeric->id);

    int analysisStarts = 0; bool wasBusy = false;
    auto observation = QObject::connect(&editor, &Editor::changed, &editor, [&] {
        const bool busy = editor.creationBusy(); if (busy && !wasBusy) ++analysisStarts; wasBusy = busy;
    });
    editor.assetSlice(asset.id, 0, true);
    const int cachedStarts = analysisStarts;
    editor.assetSlice(asset.id, 1, true); editor.assetSlice(asset.id, 2, true);
    check(analysisStarts == cachedStarts, "changing slice reuses cached analysis");
    check(editor.addCaveMarker(asset.id, "interior", 1, 1, 1), "modify cave marker");
    const int beforeAnalysis = analysisStarts;
    editor.assetSlice(asset.id, 0, true);
    check(analysisStarts == beforeAnalysis + 1, "marker edit invalidates analysis cache");
    QObject::disconnect(observation);

    // Cancellation is sent by another real stdio client while analysis runs.
    auto large = asset;
    large.id = "large-analysis"; large.name = "大体积分析";
    large.width = large.depth = 512; large.height = 61;
    check(editor.creationEdit("add", {{"kind", "assets"}, {"changes", large.toJson().toVariantMap()}}), "large analysis fixture");
    {
        StabilityBridge reader(editor), canceller(editor);
        bool sent = false;
        auto cancellation = QObject::connect(&editor, &Editor::changed, &editor, [&] {
            if (editor.creationBusy() && !sent) {
                sent = true;
                QTimer::singleShot(0, &editor, [&] { canceller.call("creation", {{"action", "cancel"}}); });
            }
        });
        const auto before = editor.revision();
        auto result = reader.call("creation", {{"action", "cave_analysis"}, {"asset_id", large.id},
                                                {"expected_revision", double(before)}});
        QObject::disconnect(cancellation);
        check(sent && result["cancelled"].toBool() && editor.revision() == before,
              "real MCP cancels cave analysis without changing the world");
        editor.assetSlice(large.id, 1, true);
        result = reader.call("creation", {{"action", "cave_analysis"}, {"asset_id", large.id},
                                           {"expected_revision", double(before)}});
        check(!result["cancelled"].toBool() && editor.revision() == before, "explicit analysis retries after cancellation");
    }

    // Reproduce both transport shutdown paths during an actual generation.
    for (bool disable : {false, true}) {
        settle();
        check(editor.createWorld(512, 1, 10, 0, -60, true) && editor.createPcgGraph("断连测试", true) && editor.addPcgVolume(),
              "generation disconnect fixture");
        editor.setMcpEnabled(true);
        StabilityBridge bridge(editor);
        bool acted = false;
        auto connection = QObject::connect(&editor, &Editor::changed, &editor, [&] {
            if (editor.creationBusy() && !acted) {
                acted = true;
                QTimer::singleShot(0, &editor, [&] { if (disable) editor.setMcpEnabled(false); else bridge.kill(); });
            }
        });
        auto volume = editor.world().creation.volumes.front();
        const auto before = editor.revision();
        const QJsonObject changes{{"min", QJsonArray{-250, -64, -250}}, {"max", QJsonArray{250, 320, 250}}};
        const QJsonObject data{{"kind", "volumes"}, {"id", volume.id}, {"changes", changes}};
        const QJsonObject args{{"action", "edit"}, {"operation", "patch"},
                               {"expected_revision", double(before)}, {"data", data}};
        bridge.start("tools/call", {{"name", "creation"}, {"arguments", args}});
        check(QTest::qWaitFor([&] { return acted && !editor.creationBusy(); }, 30000), "editor survives MCP disconnect during generation");
        QObject::disconnect(connection);
        check(editor.revision() == before + 1, "disconnected successful generation commits exactly once");
        editor.setMcpEnabled(true);
        StabilityBridge reconnected(editor);
        check(reconnected.call("world_info")["revision"].toDouble() == double(editor.revision()), "fresh MCP client reads recovered session");
    }
    editor.setMcpEnabled(false);
    std::cout << "Stability: project conflicts, input rejection, numeric gestures, cached analysis and real stdio reconnect passed\n";
}
