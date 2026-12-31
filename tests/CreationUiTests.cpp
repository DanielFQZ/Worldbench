#include "Editor.h"
#include "UpdateService.h"
#include "Viewport.h"
#include "core/MinecraftExport.h"
#include "core/Project.h"
#include <QCryptographicHash>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QGuiApplication>
#include <QJSValue>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMimeData>
#include <QProcess>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQmlExpression>
#include <QQuickItemGrabResult>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>
#include <QSignalSpy>
#include <cmath>
#include <iostream>
#include <kddockwidgets/Config.h>
#include <kddockwidgets/qtquick/Platform.h>
#include <stdexcept>

namespace {
int checks = 0;
void check(bool ok, const char *message) {
    ++checks;
    if (!ok)
        throw std::runtime_error(message);
}
QByteArray digest(const QString &path) {
    QFile f(path);
    check(f.open(QIODevice::ReadOnly), "source file readable");
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(&f);
    return hash.result();
}
} // namespace
#include "AssetReferenceUi.h"

int main(int argc, char **argv) {
    QGuiApplication app(argc, argv);
    app.setOrganizationName("WorldbenchTest");
    app.setApplicationName("Worldbench creation integration tests");
    QTemporaryDir settings, temporaryOutput;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Direct3D11);
    QQuickStyle::setStyle("Basic");
    KDDockWidgets::initFrontend(KDDockWidgets::FrontendType::QtQuick);
    qmlRegisterType<Viewport>("Worldbench", 1, 0, "VoxelViewport");
    qmlRegisterUncreatableType<Editor>("Worldbench", 1, 0, "WorldEditor", "Application instance only");
    try {
        const auto args = app.arguments();
        const bool temporaryDesign=args.value(1)=="--terrain-design";
        const QString out = temporaryDesign?temporaryOutput.path():args.value(1, temporaryOutput.path()),
                      source = args.value(2).startsWith("--") ? QString{} : args.value(2);
        const QString skyFile = args.contains("--sky") ? args.value(args.indexOf("--sky") + 1) : QString{};
        if (args.size() > 1 && !temporaryDesign)
            check(!QFile::exists(out), "output directory must be new");
        check(QDir().mkpath(out), "create output directory");
        const auto sourceHash = source.isEmpty() ? QByteArray{} : digest(source);
        Editor editor;
        editor.setTool(-1);
        UpdateService updater;
        QQmlApplicationEngine engine;
        KDDockWidgets::QtQuick::Platform::instance()->setQmlEngine(&engine);
        engine.rootContext()->setContextProperty("editor", &editor);
        engine.rootContext()->setContextProperty("updater", &updater);
        engine.load(QUrl("qrc:/main.qml"));
        check(!engine.rootObjects().isEmpty(), "real editor UI loads");
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        check(window && QTest::qWaitForWindowExposed(window), "D3D11 window exposed");
        window->requestActivate();
        check(QTest::qWaitForWindowActive(window), "creation test window active for keyboard shortcuts");
        auto *viewport = window->findChild<Viewport *>("voxelViewport");
        check(viewport, "actual viewport available");
        viewport->setRawInput(false);
        QString lastFailure;
        QObject::connect(&editor, &Editor::failure, &app, [&](QString message) {
            lastFailure = message;
            std::cerr << message.toStdString() << "\n";
        });
        auto settle = [&] {
            check(QTest::qWaitFor([&] { return !editor.meshBusy() && !editor.assetBusy(); }, 300000),
                  "background scene settles");
            check(lastFailure.isEmpty(), "editor reports no failure");
            const int frames = viewport->frameCounter()->load();
            viewport->update();
            check(QTest::qWaitFor([&] { return viewport->frameCounter()->load() > frames; }, 15000),
                  "new scene rendered on GPU");
            QTest::qWait(100);
        };
        settle();
        check(editor.createWorld(128, 731, 24, 0, 8, true, 128), "create creation fixture");
        settle();
        const QString jar = "E:/AppProject/.worldbench-tools/minecraft-1.20.1-client.jar";
        if (QFile::exists(jar)) {
            editor.importResource(QUrl::fromLocalFile(jar), false);
            settle();
        }
        if(args.contains("--terrain-design")) {
            window->resize(1540,950);
            editor.generateTerrain("",{},7,512);
            check(QTest::qWaitFor([&]{return !editor.generatingTerrain();},15000),"shelf generation completes");
            const auto id=editor.selectedNode();
            auto graph=editor.terrainGraph(id);
            check(!graph.isEmpty(),"shelf graph opens");
            auto *build=window->findChild<QWindow *>("terrainBuildWindow");
            if(build)build->close();
            window->requestActivate();
            check(QTest::qWaitFor([&]{return window->findChild<QQuickItem *>("pcgGraphEditor")!=nullptr;},6000),"terrain editor ready");
            auto *board=window->findChild<QQuickItem *>("pcgGraphEditor");
            // Repeater delegates belong to the visual tree. Exercise a real
            // canvas selection before editing the shape in the inspector.
            const auto findItem=[](auto &&self,QQuickItem *item,const QString &name)->QQuickItem * {
                if(item->objectName()==name && item->isVisible())return item;
                for(auto *child:item->childItems())if(auto *found=self(self,child,name))return found;
                return nullptr;
            };
            check(QTest::qWaitForWindowActive(window),"terrain window active after closing build dialog");
            settle();
            auto *bar=findItem(findItem,window->contentItem(),"terrainScaleBar");
            check(bar && bar->isEnabled() && !bar->property("pending").toBool(),"completed terrain has a ready scale bar");
            const auto fieldPoint=[&](const QString &key) {
                auto *field=findItem(findItem,bar,"terrainScale_"+key);
                check(field && field->isEnabled() && field->width()>0,"scale control ready");
                return field->mapToScene(field->boundingRect().center()).toPoint();
            };
            const auto typeScale=[&](const QString &key,const QByteArray &digits) {
                QTest::mouseClick(window,Qt::LeftButton,{},fieldPoint(key));
                QTest::qWait(30);
                QTest::keyClick(window,Qt::Key_A,Qt::ControlModifier);
                for(auto digit:digits)QTest::keyClick(window,Qt::Key(digit));
                QTest::keyClick(window,Qt::Key_Return);
            };
            const auto previewSize=[&]() {
                const auto &layers=editor.assetInspector()->world().heights.instances;
                if(layers.empty() || !layers.front().image)return QSize{};
                return QSize(layers.front().image->width,layers.front().image->depth);
            };
            {
                // Exercise the same QML save path as a graph edit. Rejection
                // must leave the current draft intact, with one undo for it.
                QQmlExpression expression(qmlContext(board),board,QStringLiteral(R"JS(
                    (function() {
                        const draft=JSON.parse(JSON.stringify(graph))
                        draft.nodes=[{id:"source",type:"perlin",parameters:{firstStyle:2,firstStyleCount:2,octaveBands:[[2,.8]]}}]
                        draft.connections=[]
                        for(let i=1;i<128;++i) {
                            draft.nodes.push({id:"n"+i,type:i===127?"output_height":"invert",
                                              parameters:{uiX:250*(i%16),uiY:170*Math.floor(i/16)}})
                            draft.connections.push({fromNode:i===1?"source":"n"+(i-1),fromPort:"value",
                                                    toNode:"n"+i,toPort:"value"})
                        }
                        draft.nodes[1].type="moisture"
                        draft.nodes[1].parameters.convergence=1.5
                        if(!save(draft))return false
                        const overflow=JSON.parse(JSON.stringify(draft))
                        overflow.nodes.push({id:"extra",type:"constant",parameters:{value:0}})
                        return !save(overflow) && message.indexOf("128")>=0
                    })()
                )JS"));
                const auto result=expression.evaluate();
                check(!expression.hasError() && result.toBool() &&
                      editor.terrainGraph(id)["nodes"].toList().size()==128,
                      "editor accepts 128 terrain nodes and refuses the 129th");
                board->setProperty("selected","source");
                QQuickItem *addBand=nullptr;
                check(QTest::qWaitFor([&]{
                    addBand=findItem(findItem,board,"octaveAdd");
                    return addBand && addBand->isEnabled() && addBand->width()>0;
                },4000),"selected Perlin node exposes octave overrides");
                QTest::qWait(120);
                QTest::mouseClick(window,Qt::LeftButton,{},addBand->mapToScene(addBand->boundingRect().center()).toPoint());
                check(QTest::qWaitFor([&]{
                    return editor.terrainGraph(id)["nodes"].toList().first().toMap()["parameters"].toMap()["octaveBands"].toList().size()==2;
                },2000),"real graph uses the standard octave override editor");
                board->setProperty("selected","");
                editor.undo();
                check(editor.terrainGraph(id)["nodes"].toList().first().toMap()["parameters"].toMap()["octaveBands"].toList().size()==1,
                      "undo layer override independently");
                QQmlExpression wet(qmlContext(board),board,QStringLiteral(R"JS(
                    (function() {
                        if(parameterBounds("moisture","convergence",node("n1").parameters)[1]<1.5)return false
                        patchParam("n1","wetModel",2)
                        const values=node("n1").parameters
                        return values.wetModel===2 && values.convergence===1 &&
                               parameterBounds("moisture","convergence",values)[1]===1
                    })()
                )JS"));
                check(wet.evaluate().toBool() && !wet.hasError(),"switching moisture models applies the new numeric bounds");
                editor.undo();
                check(editor.terrainGraph(id)["nodes"].toList().at(1).toMap()["parameters"].toMap()["convergence"].toDouble()==1.5,
                      "undo model change restores the original drainage exponent");
                editor.undo();
                check(QTest::qWaitFor([&]{return editor.terrainGraph(id)==graph && !bar->property("pending").toBool();},5000),
                      "undo large draft restores the initial terrain");
            }
            const auto originalScale=editor.terrainDetails();
            typeScale("previewEdge","137");
            check(QTest::qWaitFor([&]{return previewSize()==QSize(137,137);},10000) &&
                  !bar->property("pending").toBool() && editor.terrainDetails()["pixelsX"]==512,
                  "typing a custom preview edge evaluates the graph without replacing its build");
            typeScale("width","1023");
            check(QTest::qWaitFor([&]{return bar->property("pending").toBool() && previewSize()==QSize(137,69);},10000) &&
                  editor.terrainPending(id) && editor.terrainDetails()["pixelsX"]==512,
                  "changing only the extent marks the build stale and redraws a rectangular preview");
            editor.undo();
            check(QTest::qWaitFor([&]{return !bar->property("pending").toBool() && previewSize()==QSize(137,137);},10000),
                  "undoing the extent restores the completed build and chosen preview");
            const auto scaleStart=fieldPoint("width");
            QTest::mousePress(window,Qt::LeftButton,{},scaleStart);
            QTest::mouseMove(window,scaleStart+QPoint(18,0),35);
            QTest::mouseMove(window,scaleStart+QPoint(30,0),35);
            QTest::mouseRelease(window,Qt::LeftButton,{},scaleStart+QPoint(30,0));
            check(editor.terrainDetails()["width"]!=originalScale["width"] && editor.terrainPending(id),
                  "dragging a scale control stages a single change");
            editor.undo();
            check(editor.terrainDetails()["width"]==originalScale["width"] && !editor.terrainPending(id),
                  "one undo reverses every sample of the drag");
            editor.undo();
            check(editor.terrainDetails()["previewEdge"]==originalScale["previewEdge"] && editor.terrainGraph(id)==graph,
                  "undo preview size without changing the recipe");
            settle();
            QQuickItem *shore=nullptr,*inspector=nullptr,*handles=nullptr;
            check(QTest::qWaitFor([&]{
                shore=findItem(findItem,board,"pcgNode_shore");
                inspector=findItem(findItem,board,"pcgInspector");
                auto *canvas=findItem(findItem,board,"pcgCanvas");
                return shore && inspector && canvas && canvas->isEnabled() && !canvas->property("awaitingLayout").toBool() &&
                       canvas->boundingRect().contains(shore->mapToItem(canvas,{60,15}));
            },4000),"shore node and inspector ready");
            auto *canvas=findItem(findItem,board,"pcgCanvas");
            // The transient build dialog closes before Qt finishes restoring mouse input.
            QTest::qWait(380);
            QTest::mouseMove(window,shore->mapToScene({60,15}).toPoint(),50);
            QTest::mouseClick(window,Qt::LeftButton,{},shore->mapToScene({60,15}).toPoint());
            check(QTest::qWaitFor([&]{
                handles=findItem(findItem,inspector,"terrainHandlePad");
                return board->property("selected").toString()=="shore" && handles && handles->width()>100;
            },4000),"shore handles are visible in the inspector");
            QTest::qWait(400);
            const auto shelf=window->grabWindow();
            check(shelf.save(out+"/shelf.png"),"shelf preview");
            if (qEnvironmentVariableIsSet("WB_CHROME_EVIDENCE"))
                check(shelf.save(qEnvironmentVariable("WB_CHROME_EVIDENCE")+"/terrain-shelf.png"),"capture shape inspector");
            const auto xy=[&](double x,double z){return handles->mapToScene({x*handles->width(),z*handles->height()}).toPoint();};
            QTest::mousePress(window,Qt::LeftButton,{},xy(.21,.27));
            QTest::mouseMove(window,xy(.17,.15),50);
            QTest::mouseRelease(window,Qt::LeftButton,{},xy(.17,.15));
            check(QTest::qWaitFor([&]{return editor.terrainPending(id);},4000),"drag submits one terrain draft");
            auto after=editor.terrainGraph(id);
            check(graph!=after,"shape drag changes geometry");
            editor.undo();
            check(editor.terrainGraph(id)==graph,"undo shape edit");
            editor.redo();
            check(editor.terrainGraph(id)==after,"redo shape edit");
            QQuickItem *rotate=nullptr;
            check(QTest::qWaitFor([&]{rotate=findItem(findItem,inspector,"shapeTransform1");return rotate && rotate->width()>0;},3000),
                  "shape rotation available");
            QTest::mouseClick(window,Qt::LeftButton,{},rotate->mapToScene(rotate->boundingRect().center()).toPoint());
            check(QTest::qWaitFor([&]{return editor.terrainGraph(id)!=after;},3000),"rotate shape as one edit");
            editor.undo();
            check(editor.terrainGraph(id)==after,"undo shape rotation");
            auto *overlay=window->findChild<QQuickItem *>("terrainOverlay");
            check(overlay,"3D overlay controls");
            editor.previewGraphTerrain(id,after,"shore",-1,256,2,80);
            check(QTest::qWaitFor([&]{
                auto &layers=editor.assetInspector()->world().heights.instances;
                return !layers.empty()&&layers.front().previewMode==2 && bool(layers.front().previewField);
            },10000),"preview field overlays final relief");
            // These are layout operations. They must not invalidate the terrain or change its recipe.
            const auto frames=[&]{return editor.graphFrames(id,true);};
            const auto area=[&](const QString &key){return findItem(findItem,board,key);};
            const auto center=[](QQuickItem *item){return item->mapToScene(item->boundingRect().center()).toPoint();};
            const auto dragFrame=[&](QPoint from,QPoint to){
                QTest::mousePress(window,Qt::LeftButton,{},from);
                QTest::mouseMove(window,(from+to)/2,25);
                QTest::mouseMove(window,to,25);
                QTest::mouseRelease(window,Qt::LeftButton,{},to);
            };
            auto *entry=area("pcgAddFrame");
            check(entry && frames().isEmpty(),"group tool available on new terrain");
            const auto empty=canvas->mapToScene({canvas->width()*.46,canvas->height()*.15}).toPoint();
            dragFrame(center(entry),empty);
            check(QTest::qWaitFor([&]{return frames().size()==1 && area("frameTitle");},2000),
                  "drop an empty group and open its inspector");
            auto group=[&]{return frames().value(0).toMap();};
            auto header=[&]{
                auto *f=area("groupFrame_"+group()["id"].toString());
                check(f,"visible group header");
                return f->mapToScene({60,17}).toPoint();
            };
            check(group()["members"].toStringList().isEmpty(),"empty drop keeps nodes outside");
            auto *title=area("frameTitle"), *notes=area("frameNotes");
            check(title && notes,"title and description available");
            title->setProperty("text","Coast");
            QMetaObject::invokeMethod(title,"editingFinished");
            notes->setProperty("text","Source\nProfile");
            QMetaObject::invokeMethod(notes,"editingFinished");
            check(group()["title"]=="Coast" && group()["text"]=="Source\nProfile","group label and multiline notes persist");
            auto *shape=area("pcgNode_shore");
            check(shape,"shape card");
            QTest::mouseClick(window,Qt::LeftButton,{},shape->mapToScene({65,15}).toPoint());
            QTest::mouseClick(window,Qt::LeftButton,Qt::ControlModifier,header());
            check(group()["members"].toStringList()==QStringList{"shore"},"assign selection to existing group");
            const auto inside=area("pcgNode_shore")->mapToScene({65,15}).toPoint();
            const auto outside=inside+QPoint(0,158);
            dragFrame(inside,outside);
            check(group()["members"].toList().isEmpty(),"drop outside removes group membership");
            dragFrame(area("pcgNode_shore")->mapToScene({65,15}).toPoint(),inside);
            check(group()["members"].toStringList()==QStringList{"shore"},"drag back into group rejoins it");
            editor.undo();
            editor.undo();
            check(group()["members"].toStringList()==QStringList{"shore"},"undo restores initial membership");
            QTest::mouseClick(window,Qt::LeftButton,{},header());
            const auto initialFrame=group();
            const auto beforeMove=editor.terrainGraph(id);
            const auto start=header();
            dragFrame(start,start+QPoint(24,23));
            check(group()["x"]!=initialFrame["x"] && editor.terrainGraph(id)!=beforeMove,"move frame with member");
            editor.undo();
            check(group()==initialFrame && editor.terrainGraph(id)==beforeMove,"one undo restores node and group");
            editor.redo();
            check(group()!=initialFrame && editor.terrainGraph(id)!=beforeMove,"redo moves frame and node");
            editor.undo();
            QTest::mouseClick(window,Qt::LeftButton,{},header());
            auto *backdrop=area("groupFrame_"+group()["id"].toString());
            check(backdrop,"group frame ready to resize");
            const auto corner=backdrop->mapToScene({backdrop->width()-6,backdrop->height()-6}).toPoint();
            dragFrame(corner,corner+QPoint(38,34));
            check(group()["width"].toDouble()>initialFrame["width"].toDouble() && editor.terrainGraph(id)==beforeMove,
                  "resizing a frame leaves the recipe intact");
            if(qEnvironmentVariableIsSet("WB_CHROME_EVIDENCE"))
                check(window->grabWindow().save(qEnvironmentVariable("WB_CHROME_EVIDENCE")+"/terrain-group.png"),"group capture");
            const auto frameZoom=canvas->property("zoom");
            const auto framePan=canvas->property("pan");
            const auto resizedFrame=group();
            backdrop=area("groupFrame_"+resizedFrame["id"].toString());
            check(backdrop,"resized group remains on the graph");
            canvas->setProperty("zoom",.20);
            canvas->setProperty("pan",QPointF(canvas->width()/2-.20*(backdrop->x()+backdrop->width()/2),
                                             canvas->height()/2-.20*(backdrop->y()+backdrop->height()/2)));
            check(backdrop->property("showLabel").toBool() && area("pcgBlockLabel_shore") &&
                  area("pcgBlockLight_shore"),"terrain frame and member labels at 20 percent");
            if(qEnvironmentVariableIsSet("WB_CHROME_EVIDENCE"))
                check(window->grabWindow().save(qEnvironmentVariable("WB_CHROME_EVIDENCE")+"/terrain-group-twenty.png"),
                      "terrain group and node labels at the compact threshold");
            canvas->setProperty("zoom",.19);
            check(!backdrop->property("showLabel").toBool() && area("pcgBlock_shore") &&
                  !area("pcgBlockLabel_shore") && !area("pcgBlockLight_shore") && group()==resizedFrame,
                  "terrain overview keeps frame geometry without captions");
            canvas->setProperty("zoom",frameZoom);
            canvas->setProperty("pan",framePan);
            QTest::keyClick(window,Qt::Key_Delete);
            check(frames().isEmpty() && editor.terrainGraph(id)==beforeMove,"dissolve group without deleting members");
            editor.undo();
            check(frames().size()==1 && group()["title"]=="Coast","restore frame and text");
            QTest::mouseClick(window,Qt::LeftButton,{},header());
            QTest::keyClick(window,Qt::Key_Delete);
            check(frames().isEmpty(),"remove restored group");
            {
                auto snowGraph=after;
                QVariantList nodes,links;
                auto add=[&](QString key,QString type,int x,int y) {
                    nodes.append(QVariantMap{{"id",key},{"type",type},{"parameters",QVariantMap{{"uiX",x},{"uiY",y}}}});
                };
                add("src","grayscale",0,0);add("snow","snow_world_v1",260,0);
                add("target","output_snow_depth",520,26);add("height","output_height",520,160);
                links.append(QVariantMap{{"fromNode","src"},{"fromPort","value"},{"toNode","snow"},{"toPort","value"}});
                snowGraph["nodes"]=nodes;snowGraph["connections"]=links;
                check(QMetaObject::invokeMethod(board,"submitTerrain",Q_ARG(QVariant,QVariant(snowGraph))) &&
                      QTest::qWaitFor([&]{return findItem(findItem,canvas,"pcgPin_snow:out:depth");},3000),
                      "editor exposes separate snow depth pin");
                QMetaObject::invokeMethod(canvas,"frame",Q_ARG(QVariant,QVariant(false)));
                QTest::qWait(350);
                auto centerOf=[&](QString name){
                    auto *pin=findItem(findItem,canvas,name);
                    check(pin!=nullptr,"visible snow outlet");
                    return pin->mapToScene(pin->boundingRect().center()).toPoint();
                };
                const auto a=centerOf("pcgPin_snow:out:depth"),b=centerOf("pcgPin_target:value");
                QTest::mousePress(window,Qt::LeftButton,{},a);
                QTest::mouseMove(window,(a+b)/2,40);
                QTest::mouseMove(window,b,40);
                QTest::mouseRelease(window,Qt::LeftButton,{},b);
                check(QTest::qWaitFor([&]{
                    auto wires=editor.terrainGraph(id)["connections"].toList();
                    return wires.size()==2 && wires.back().toMap()["fromPort"]=="depth";
                },2000),"drag snow depth into a typed output");
                editor.undo();
                check(editor.terrainGraph(id)["connections"].toList().size()==1,"undo only the snow connection");
                editor.undo();
            }
            {
                const auto original=editor.terrainGraph(id);
                auto textureGraph=original;
                QVariantList nodes,links;
                auto add=[&](QString key,QString type,int x,int y) {
                    nodes.append(QVariantMap{{"id",key},{"type",type},{"parameters",QVariantMap{{"uiX",x},{"uiY",y}}}});
                };
                add("src","perlin",0,0);add("paint","quick_texture",260,0);
                add("albedo","output_albedo",520,0);add("height","output_height",520,190);
                auto wire=[&](QString from,QString to) {
                    links.append(QVariantMap{{"fromNode",from},{"fromPort","value"},{"toNode",to},{"toPort","value"}});
                };
                wire("src","height");wire("src","paint");wire("paint","albedo");
                textureGraph["nodes"]=nodes;textureGraph["connections"]=links;
                check(QMetaObject::invokeMethod(board,"submitTerrain",Q_ARG(QVariant,QVariant(textureGraph))) &&
                      QTest::qWaitFor([&]{return area("pcgPin_paint:out:field4") && area("pcgPin_paint:wear") &&
                                                 area("pcgPin_paint:talus") && area("pcgNode_paint");},3000),
                      "quick texture exposes its process inputs and weight outlets before selection");
                const auto beforeColor=editor.terrainGraph(id);
                QMetaObject::invokeMethod(canvas,"frame",Q_ARG(QVariant,QVariant(false)));
                QTest::qWait(350);
                QTest::mouseClick(window,Qt::LeftButton,{},area("pcgNode_paint")->mapToScene({65,15}).toPoint());
                check(QTest::qWaitFor([&]{
                    auto *hex=area("terrainHex_colorC");
                    return hex && hex->width()>0 && window->geometry().size().height()>center(hex).y() &&
                           area("terrainSwatch_colorA") && area("terrainSwatch_colorB") &&
                           area("pcgParameter_talusMix") && !area("pcgParamLabel_colorC");
                },3000),"selecting quick texture opens the three-swatch inspector");
                QTest::mouseClick(window,Qt::LeftButton,{},center(area("terrainHex_colorC")));
                QTest::keyClick(window,Qt::Key_A,Qt::ControlModifier);
                for(auto digit:QByteArray("105987"))QTest::keyClick(window,Qt::Key(digit));
                QTest::keyClick(window,Qt::Key_Return);
                check(QTest::qWaitFor([&]{
                    for(const auto &node:editor.terrainGraph(id)["nodes"].toList())
                        if(node.toMap()["id"]=="paint")return node.toMap()["parameters"].toMap()["colorC"].toInt()==0x105987;
                    return false;
                },2000),"editing the rock swatch updates the selected terrain node");
                if(qEnvironmentVariableIsSet("WB_CHROME_EVIDENCE"))
                    check(window->grabWindow().save(qEnvironmentVariable("WB_CHROME_EVIDENCE")+"/terrain-texture.png"),
                          "capture terrain material palette");
                editor.undo();
                check(editor.terrainGraph(id)==beforeColor,"one undo restores the terrain palette");
                auto layerAction=[&](QString name) {
                    check(QTest::qWaitFor([&]{
                        auto *button=area(name);
                        return button && button->isEnabled() && button->width()>0;
                    },3000),"layer action is visible and enabled");
                    QTest::mouseClick(window,Qt::LeftButton,{},center(area(name)));
                };
                auto albedoSource=[&]()->QString {
                    for(auto wire:editor.terrainGraph(id)["connections"].toList())
                        if(wire.toMap()["toNode"]=="albedo")return wire.toMap()["fromNode"].toString();
                    return {};
                };
                layerAction("layerAdd");
                check(QTest::qWaitFor([&]{return albedoSource()!="paint" && area("layerRemove");},3000),
                      "adding a layer inserts it above Quick Texture");
                const auto firstLayer=albedoSource();
                const auto oneLayer=editor.terrainGraph(id);
                layerAction("layerAdd");
                check(QTest::qWaitFor([&]{return albedoSource()!=firstLayer;},3000),
                      "a second editable layer becomes the topmost layer");
                const auto topLayer=albedoSource();
                layerAction("layerLower");
                check(QTest::qWaitFor([&]{return albedoSource()==firstLayer;},3000),
                      "lowering a layer reconnects the former top to the material beneath it");
                layerAction("layerRaise");
                check(QTest::qWaitFor([&]{return albedoSource()==topLayer;},3000),
                      "raising a layer restores the original order");
                layerAction("layerRemove");
                check(QTest::qWaitFor([&]{return editor.terrainGraph(id)==oneLayer;},3000),
                      "removing one layer restores the lower graph unchanged");
                for(int k=0;k<5;++k)editor.undo();
                check(editor.terrainGraph(id)==beforeColor,"each layer edit uses one undo record");
                QTemporaryDir maps;
                check(maps.isValid(),"temporary albedo export directory");
                QSignalSpy exported(&editor,&Editor::terrainBuildFinished);
                const auto single=maps.filePath("color.png");
                editor.exportTerrainBitmap(id,"albedo",QUrl::fromLocalFile(single),0);
                check(exported.wait(15000) && exported.takeFirst().front().toBool(),"export selected RGB terminal");
                editor.exportTerrainBitmap(id,{},QUrl::fromLocalFile(maps.path()),3);
                check(exported.wait(15000) && exported.takeFirst().front().toBool(),"export full set of terrain terminals");
                QDir folder(maps.path());
                const auto groups=folder.entryList({"Worldbench-*"},QDir::Dirs);
                check(groups.size()==1 && folder.cd(groups.front()),"complete channel folder published");
                const QImage swatch(single),batch(folder.filePath("01-output_albedo.png"));
                check(!swatch.isNull() && !swatch.isGrayscale() && swatch==batch,
                      "batch albedo retains all three channels with the same colors");
                editor.undo();
                check(editor.terrainGraph(id)==original,"one more undo restores the previous terrain graph");
            }
            // Fill the workspace with parameter-heavy branches at their saved positions.
            auto dense=after;
            auto cards=dense.value("nodes").toList(), wires=dense.value("connections").toList();
            const QStringList chain={"fractal","levels","terrace","point_curve","crystallize","blur","invert"};
            for(int row=0;row<8;++row) {
                QString previous;
                for(int col=0;col<chain.size();++col) {
                    const auto key=chain[col]+QString::number(row);
                    QVariantMap params{{"uiX",24+col*256},{"uiY",160+row*128}};
                    if(!col)params["seed"]=row+101;
                    cards.append(QVariantMap{{"id",key},{"type",chain[col]},{"parameters",params}});
                    if(col)wires.append(QVariantMap{{"fromNode",previous},{"fromPort","value"},{"toNode",key},{"toPort","value"}});
                    previous=key;
                }
            }
            cards.append(QVariantMap{{"id","offset7"},{"type","displace"},
                                     {"parameters",QVariantMap{{"uiX",1870},{"uiY",480}}}});
            dense["nodes"]=cards;
            dense["connections"]=wires;
            check(QMetaObject::invokeMethod(board,"submitTerrain",Q_ARG(QVariant,QVariant(dense))) &&
                  editor.terrainGraph(id)["nodes"].toList().size()==cards.size(),"stage dense terrain draft");
            check(QTest::qWaitFor([&]{return findItem(findItem,canvas,"pcgNode_invert7");},3000) &&
                  QMetaObject::invokeMethod(canvas,"frame",Q_ARG(QVariant,QVariant(false))),"frame dense terrain");
            for(const auto &value:cards) {
                auto entry=value.toMap();
                auto *card=findItem(findItem,canvas,"pcgNode_"+entry["id"].toString());
                const auto params=entry["parameters"].toMap();
                check(card && card->width()<256 && card->height()<(entry["id"]=="offset7"?256:128) &&
                      card->x()==params["uiX"].toInt() && card->y()==params["uiY"].toInt() &&
                      canvas->boundingRect().contains(card->mapRectToItem(canvas,card->boundingRect())),
                      "compact terrain draft retains saved coordinates");
            }
            const auto denseZoom=canvas->property("zoom"), densePan=canvas->property("pan");
            canvas->setProperty("zoom",.20);
            canvas->setProperty("pan",QPointF(canvas->width()/2-.20*1870,canvas->height()/2-.20*480));
            auto *guide=area("pcgPin_offset7:guide"), *dx=area("pcgPin_offset7:dx");
            check(guide && dx && center(guide).y()<center(dx).y(),"adjacent inputs on a seven-port terrain node");
            QTest::mouseMove(window,center(guide),20);
            check(QTest::qWaitFor([&]{
                auto *hint=area("graphPortHint");
                return hint && hint->property("portKey").toString()=="offset7:guide";
            },1500),"terrain guide name visible at minimum port zoom");
            if(qEnvironmentVariableIsSet("WB_CHROME_EVIDENCE"))
                check(window->grabWindow().save(qEnvironmentVariable("WB_CHROME_EVIDENCE")+"/terrain-port-hint.png"),
                      "capture seven-port terrain node hint");
            QTest::mouseMove(window,center(dx),20);
            QTest::mousePress(window,Qt::LeftButton,{},center(dx));
            check(canvas->property("mode").toString()=="wire" &&
                  canvas->property("sourcePin").value<QJSValue>().property("key").toString()=="offset7:dx" &&
                  !area("graphPortHint"), "press the next terrain input without waiting for another tooltip");
            QTest::keyClick(window,Qt::Key_Escape);
            QTest::mouseRelease(window,Qt::LeftButton,{},center(dx));
            canvas->setProperty("zoom",denseZoom);
            canvas->setProperty("pan",densePan);
            auto *fractal=findItem(findItem,canvas,"pcgNode_fractal4");
            check(fractal,"dense terrain generator present");
            QTest::mouseClick(window,Qt::LeftButton,{},fractal->mapToScene({65,15}).toPoint());
            check(QTest::qWaitFor([&]{
                auto *seed=findItem(findItem,inspector,"pcgParameter_seed");
                auto *image=findItem(findItem,inspector,"pcgFieldPreview");
                return seed && seed->property("value").toInt()==105000 && image &&
                       image->property("activeNode").toString()=="fractal4" && image->property("status").toInt()==1;
            },5000),"dense terrain selection updates the inspector and preview");
            if(qEnvironmentVariableIsSet("WB_CHROME_EVIDENCE"))
                check(window->grabWindow().save(qEnvironmentVariable("WB_CHROME_EVIDENCE")+"/terrain-dense.png"),
                      "capture dense terrain inspector");
            editor.undo();
            check(editor.terrainGraph(id)==after,"dense terrain selection does not add a history entry");
            editor.generateTerrain(id,after,0,4096);
            editor.cancelTerrainGeneration();
            check(QTest::qWaitFor([&]{return !editor.generatingTerrain();},8000)&&editor.terrainPending(id),"cancel leaves draft");
            if(build)build->close();
            QMetaObject::invokeMethod(window,"closeTab",Q_ARG(QVariant,id));
            check(editor.placeWater(-18,24,0)&&editor.placeWater(18,24,0),"place river endpoints");
            auto nodes=editor.world().creation.waterNodes;
            check(editor.connectWater(nodes[0].id,nodes[1].id,"natural"),"connect natural reach");
            check(editor.creationEdit("fluid",{{"id",nodes[0].id},{"changes",QVariantMap{{"kind","lava"}}}}),"switch connected river to lava");
            check(editor.world().creation.waterNodes.back().lava,"fluid switch propagated");
            editor.undo();
            check(!editor.world().creation.waterNodes.back().lava,"undo fluid switch");
            editor.redo();
            check(editor.world().creation.waterNodes.front().lava,"redo fluid switch");
            settle();
            check(window->grabWindow().save(out+"/river.png"),"lava view");
            editor.undo();
            settle();
            const auto authored=editor.world().creation;
            check(editor.placeAssetInstance(id,0,0,0),"place terrain alongside authored water");
            settle();
            QString placed;
            for(const auto &inst:editor.world().heights.instances)
                if (!inst.libraryOnly) placed=inst.id;
            check(!placed.isEmpty(),"placed terrain is available to the editor");
            wb::PcgGraph testGraph;
            testGraph.id=placed;
            testGraph.name="Eroded bed";
            testGraph.nodes={{"source","perlin",{}},{"runoff","erode",{{"alluvial",1},{"strength",1}}},
                             {"height","output_height",{}},{"flow","output_wetness",{}},
                             {"sediment","output_deposit_mask",{}}};
            testGraph.connections={{"source","value","runoff","value"},{"runoff","value","height","value"},
                                   {"runoff","field1","flow","value"},{"runoff","field7","sediment","value"}};
            const auto edit=testGraph.toJson().toVariantMap();
            check(editor.stageTerrain(placed,edit),"stage runoff from the editor");
            check(editor.showAssetPreview(placed),"open relief preview without editing water");
            editor.previewGraphTerrain(placed,edit,"runoff",-1,97,0,75);
            check(QTest::qWaitFor([&]{
                const auto &preview=editor.assetInspector()->world();
                const auto &list=preview.heights.instances;
                return !list.empty() && list.front().image && list.front().image->width==97 &&
                       preview.seaLevel==wb::World::MinY && preview.creation.waterNodes.empty() &&
                       preview.creation.waterEdges.empty() && (!preview.generated || !preview.generated->channels);
            },12000),"real low-resolution preview contains only the terrain");
            editor.generateTerrain(placed,edit,0,129);
            check(QTest::qWaitFor([&]{return !editor.generatingTerrain();},15000),"finish wet-scene runoff");
            settle();
            auto intact=[&] {
                const auto &now=editor.world().creation;
                return now.waterNodes==authored.waterNodes && now.waterEdges==authored.waterEdges &&
                       now.bedEdits==authored.bedEdits && now.riverProfiles==authored.riverProfiles;
            };
            check(intact() && !editor.terrainPending(placed),"build preserves all authored river settings");
            editor.undo();
            settle();
            check(intact(),"undo erosion preserves river settings");
            editor.redo();
            settle();
            check(intact(),"redo erosion preserves river settings");
            std::cout<<"PASS terrain design UI"<<std::endl;
            return 0;
        }
        editor.setMcpEnabled(true);
        const auto config = QJsonDocument::fromJson(editor.mcpConfiguration().toUtf8())
                                .object()["mcpServers"]
                                .toObject()["worldbench"]
                                .toObject();
        QProcess bridge;
        QStringList bridgeArgs;
        for (auto a : config["args"].toArray())
            bridgeArgs << a.toString();
        bridge.start(config["command"].toString(), bridgeArgs);
        check(bridge.waitForStarted(5000), "real MCP stdio process starts");
        int id = 0;
        QByteArray incoming;
        QJsonArray transcript;
        auto request = [&](QString method, QJsonObject params) {
            const int requestId = ++id;
            bridge.write(QJsonDocument(QJsonObject{{"jsonrpc", "2.0"},
                                                   {"id", requestId},
                                                   {"method", method},
                                                   {"params", params}})
                             .toJson(QJsonDocument::Compact) +
                         '\n');
            check(QTest::qWaitFor(
                      [&] {
                          incoming += bridge.readAllStandardOutput();
                          return incoming.contains('\n');
                      },
                      120000),
                  "MCP response arrives");
            const int end = incoming.indexOf('\n');
            auto response = QJsonDocument::fromJson(incoming.left(end)).object();
            incoming.remove(0, end + 1);
            check(response["id"].toInt() == requestId && !response.contains("error"),
                  "MCP response id and protocol");
            return response["result"].toObject();
        };
        auto init = request(
            "initialize",
            {{"protocolVersion", "2025-06-18"},
             {"capabilities", QJsonObject{}},
             {"clientInfo", QJsonObject{{"name", "Worldbench terrain verification"}, {"version", "1"}}}});
        check(init["protocolVersion"] == "2025-06-18", "MCP negotiated");
        bridge.write("{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}\n");
        const auto tools = request("tools/list", {})["tools"].toArray();
        bool hasFullRender = false, hasTerrainTarget = false;
        for (const auto &tool : tools) {
            const auto name = tool.toObject()["name"].toString();
            hasFullRender |= name == "render_full_map";
            hasTerrainTarget |= name == "terrain_target";
        }
        check(hasFullRender && hasTerrainTarget, "MCP discovers terrain target and full render tools");
        const auto initialCamera = viewport->camera();
        auto rejected =
            request("tools/call", {{"name", "camera"},
                                   {"arguments", QJsonObject{{"surface_preview", true}, {"pitch", 1000}}}});
        check(rejected["isError"].toBool() && viewport->camera() == initialCamera,
              "invalid combined camera request leaves camera unchanged");
        rejected = request("tools/call",
                           {{"name", "camera"}, {"arguments", QJsonObject{{"surface_preview", false}}}});
        check(rejected["isError"].toBool() && viewport->camera() == initialCamera,
              "retired prototype parameter cannot select a legacy renderer");
        auto call = [&](QString name, QJsonObject arguments) {
            auto result = request("tools/call", {{"name", name}, {"arguments", arguments}});
            if (result["isError"].toBool())
                std::cerr << QJsonDocument(result).toJson().constData();
            check(!result["isError"].toBool(), "MCP tool succeeds");
            if (name != "screenshot")
                transcript.append(QJsonObject{{"tool", name}, {"arguments", arguments}, {"result", result}});
            return result;
        };
        auto info = [&] {
            return QJsonDocument::fromJson(
                       call("world_info", {})["content"].toArray()[0].toObject()["text"].toString().toUtf8())
                .object();
        };
        auto write = [&](QString name, QJsonObject arguments) {
            arguments["expected_revision"] = info()["revision"];
            return call(name, arguments);
        };

        auto jsonFile = [&](QString name, QJsonObject object) {
            QFile f(out + "/" + name);
            check(f.open(QIODevice::WriteOnly), "fixture writable");
            f.write(QJsonDocument(object).toJson());
            return f.fileName();
        };
        auto add = [&](QString kind, QJsonObject changes) {
            return write("creation", {{"action", "edit"},
                                      {"operation", "add"},
                                      {"data", QJsonObject{{"kind", kind}, {"changes", changes}}}});
        };
        auto patch = [&](QString kind, QString objectId, QJsonObject changes) {
            return write("creation",
                         {{"action", "edit"},
                          {"operation", "patch"},
                          {"data", QJsonObject{{"kind", kind}, {"id", objectId}, {"changes", changes}}}});
        };
        auto capture = [&](QString name) {
            settle();
            auto result = call("screenshot", {});
            auto blocks = result["content"].toArray();
            QImage image;
            check(image.loadFromData(
                      QByteArray::fromBase64(blocks[0].toObject()["data"].toString().toLatin1())),
                  "MCP screenshot decoded");
            check(image.save(out + "/" + name + ".png"), "screenshot saved");
        };
        if (args.contains("--resource-review")) {
            check(editor.open(QUrl::fromLocalFile(source)), "open old project for resource MCP review");
            settle(); // Overview/PCG bounds render before the first exact terrain draw.
            const auto &world = editor.world();
            int x = world.originX + world.width / 2, z = world.originZ + world.depth / 2;
            for (int sz = world.originZ + 128; sz < world.originZ + world.depth - 128; sz += 64)
                for (int sx = world.originX + 128; sx < world.originX + world.width - 128; sx += 64)
                    if (world.height(sx, sz) > world.height(x, z)) { x = sx; z = sz; }
            call("camera", {{"position", QJsonArray{x + .5, world.height(x, z) + 45., z + .5}},
                            {"yaw", 0}, {"pitch", -85}});
            capture("resources-mcp-near");
            const auto status = info();
            check(status.contains("resource_cache_hit") && world.assets &&
                      status["resource_cache_hit"].toBool() == world.assets->restoredFromDiskCache,
                  "stdio MCP reports actual resource cache state");
            check(status["preview"].toObject()["exact_chunks"].toInt() > 0,
                  "MCP review contains real exact terrain");
            check(digest(source) == sourceHash, "resource review preserves source project");
            jsonFile("resource-review.json", status);
            std::cout << "Resource MCP review passed; cache=" << status["resource_cache_hit"].toBool()
                      << "; output=" << out.toStdString() << std::endl;
            return 0;
        }
        if (args.contains("--terrain-latency")) {
            check(editor.open(QUrl::fromLocalFile(source)), "open terrain benchmark");
            settle();
            const auto instances = editor.world().heights.instances;
            check(!instances.empty(), "benchmark has a heightmap instance");
            const auto terrain = instances.front();
            editor.setSelectedNode(terrain.id);
            const auto generated = editor.world().generated;
            editor.beginTerrainEdit();
            double maximum = 0;
            bool observedPreview = false;
            for (int n = 0; n < 48; ++n) {
                QElapsedTimer timer;
                timer.start();
                editor.setTerrainOption("x", terrain.x + (n % 2 ? 8 : 0));
                maximum = std::max(maximum, double(timer.nsecsElapsed()) / 1000000.);
                QCoreApplication::processEvents(QEventLoop::AllEvents, 1);
                observedPreview = observedPreview || editor.scene()->provisional || editor.meshBusy();
            }
            check(maximum < 30, "terrain drag update does not synchronously rebuild the world");
            check(editor.world().generated == generated, "terrain drag retains the procedural snapshot");
            check(observedPreview, "terrain drag publishes or schedules a coarse preview");
            editor.endTerrainEdit(true);
            settle();
            check(editor.world().heights.instances.front() == terrain && !editor.scene()->provisional,
                  "cancelled terrain drag restores the original terrain instance");
            jsonFile("terrain-latency.json", {{"samples", 48}, {"max_set_option_ms", maximum}});
            return 0;
        }
        if (args.contains("--placement-latency")) {
            check(editor.open(QUrl::fromLocalFile(source)), "open placement benchmark");
            settle();
            const auto state = editor.world().creation;
            const auto cave = std::find_if(state.assets.begin(), state.assets.end(),
                                           [](const auto &a) { return a.placement == "cave"; });
            check(cave != state.assets.end(), "benchmark has a closed shell");
            const auto placed = std::find_if(state.presets.begin(), state.presets.end(),
                                             [&](const auto &p) { return p.assetId == cave->id; });
            check(placed != state.presets.end(), "benchmark has a placed cave");
            const auto start = placed->position;
            call("camera", {{"position", QJsonArray{start.x() + 58, start.y() + 40, start.z() + 90}},
                            {"yaw", -32},
                            {"pitch", -18}});
            editor.setExactRadiusChunks(1);
            settle();
            QJsonObject report;
            auto sample = [&](const wb::AssetPreset &p, QString name, QVector3D delta) {
                editor.setSelectedNode(p.id);
                const auto eye =
                    p.position + (name == "near_building" ? QVector3D(8, 6, 15) : QVector3D(58, 40, 90));
                call("camera",
                     {{"position", QJsonArray{eye.x(), eye.y(), eye.z()}}, {"yaw", -32}, {"pitch", -18}});
                settle();
                QJsonArray samples;
                for (int n = 0; n < 12; ++n) {
                    auto step = (n % 2 ? -1 : 1) * delta;
                    editor.beginCreationTransform();
                    editor.previewCreationTransform({{"x", step.x()}, {"y", step.y()}, {"z", step.z()}});
                    QTest::qWait(16);
                    auto base = editor.world().generated->procedural;
                    QElapsedTimer timer;
                    timer.start();
                    editor.endCreationTransform();
                    auto ms = [&]() { return timer.nsecsElapsed() / 1e6; };
                    double commit = ms();
                    while (editor.meshBusy() && ms() < 20000)
                        QCoreApplication::processEvents(QEventLoop::AllEvents, 1);
                    double convergence = ms();
                    check(!editor.meshBusy() && !editor.assetBusy(), "placement converged");
                    auto scene = editor.scene();
                    const auto metrics = viewport->renderMetrics();
                    auto swapped = std::make_shared<std::atomic_bool>(false);
                    auto connection = QObject::connect(
                        window, &QQuickWindow::frameSwapped, window,
                        [swapped, metrics, scene] {
                            if (metrics->renderedSourceRevision == scene->sourceRevision &&
                                metrics->renderedMeshRevision == scene->revision)
                                swapped->store(true);
                        },
                        Qt::DirectConnection);
                    viewport->update();
                    while (!swapped->load() && ms() < 20000)
                        QCoreApplication::processEvents(QEventLoop::AllEvents, 1);
                    double presented = ms();
                    QObject::disconnect(connection);
                    check(swapped->load(), "presented converged placement");
                    samples.append(QJsonObject{
                        {"generation_ms", editor.lastPlacementGenerationMs()},
                        {"commit_ms", commit},
                        {"scene_ms", convergence},
                        {"present_ms", presented},
                        {"reused_procedural", base && base == editor.world().generated->procedural},
                        {"updated_far", scene->updatedFarTiles},
                        {"updated_exact", scene->updatedChunks},
                        {"worker_ms", scene->buildMilliseconds}});
                    if (n == 0 || n == 11) {
                        auto baked = editor.world();
                        QString error;
                        check(baked.rebuildCreation(error) &&
                                  baked.generated->cells == editor.world().generated->cells &&
                                  baked.generated->objectCells == editor.world().generated->objectCells &&
                                  baked.generated->caveAir == editor.world().generated->caveAir &&
                                  baked.generated->geometryCells == editor.world().generated->geometryCells &&
                                  baked.generated->blockEntities == editor.world().generated->blockEntities &&
                                  baked.generated->entities == editor.world().generated->entities &&
                                  baked.generated->surfaceHoles == editor.world().generated->surfaceHoles,
                              "placement agrees with complete independent regeneration");
                    }
                }
                report.insert(name, samples);
                jsonFile("latency.json", report);
            };
            sample(*placed, "cave", {4, 5, 0});
            auto structure = *cave;
            structure.id = "latency-building";
            structure.name = "测试建筑实体壳";
            structure.placement = "place";
            structure.groundBlend = 0;
            add("assets", structure.toJson());
            auto building = *placed;
            building.id = "latency-building-instance";
            building.assetId = structure.id;
            int x = qRound(start.x()) + 96, z = qRound(start.z());
            building.position = {float(x), float(editor.world().height(x, z) - structure.pivot.y() + 1),
                                 float(z)};
            add("presets", building.toJson());
            settle();
            sample(building, "rigid_building", {4, 5, 0});
            sample(building, "near_building", {4, 5, 0});
            patch("presets", building.id, {{"scale", QJsonArray{2, 2, 2}}});
            settle();
            sample(building, "scaled_building", {4, 5, 0});
            editor.undo();
            settle();
            editor.redo();
            settle();
            const auto saved = out + "/moved.wbench";
            const auto expected = editor.world().generated;
            check(editor.save(QUrl::fromLocalFile(saved)) && editor.open(QUrl::fromLocalFile(saved)),
                  "reopen moved placements");
            settle();
            check(editor.world().generated->cells == expected->cells &&
                      editor.world().generated->entities == expected->entities,
                  "saving and reopening reproduces placement state");
            editor.setSelectedNode(building.id);
            const auto eye = building.position + QVector3D(23, 15, 32);
            call("camera", {{"position", QJsonArray{eye.x(), eye.y(), eye.z()}}, {"yaw", -36}, {"pitch", -18}});
            capture("placements");
            check(digest(source) == sourceHash, "preserved placement benchmark source");
            return 0;
        }
        if (args.contains("--move-review")) {
            check(!source.isEmpty() && editor.open(QUrl::fromLocalFile(source)),
                  "open the user project copy");
            settle();
            auto state = editor.world().creation;
            auto placed = std::find_if(state.presets.begin(), state.presets.end(), [&](const auto &p) {
                return std::any_of(state.assets.begin(), state.assets.end(), [&](const auto &a) {
                    return a.id == p.assetId && a.placement == "cave" && p.enabled;
                });
            });
            check(placed != state.presets.end(), "review includes an imported closed shell");
            auto oldScene = editor.scene();
            const auto row = std::find_if(oldScene->objects.begin(), oldScene->objects.end(),
                                          [&](const auto &o) { return o.id == placed->id; });
            check(row != oldScene->objects.end() && !row->lods.empty(), "user shell has derived meshes");
            QJsonArray triangles{int(row->mesh->opaque.size() / 3)};
            for (const auto &lod : row->lods)
                triangles.append(int(lod->opaqueIndices.size() / 3));
            check(triangles.last().toInt() < triangles.first().toInt(), "closed shell reduces triangles");
            auto pos = placed->position;
            editor.setSelectedNode(placed->id);
            call("camera", {{"position", QJsonArray{pos.x() + 58, pos.y() + 40, pos.z() + 90}},
                            {"yaw", -32},
                            {"pitch", -18}});
            editor.setExactRadiusChunks(1);
            capture("closed-shell");
            auto profile = [&](QString kind, QString id, QJsonObject changes) {
                settle();
                auto baseline = editor.scene();
                QElapsedTimer timer;
                timer.start();
                patch(kind, id, changes);
                auto commit = timer.elapsed();
                settle();
                int stable = 0;
                QSet<const wb::ChunkMesh *> meshes;
                for (const auto &o : baseline->objects)
                    meshes.insert(o.mesh.get());
                for (const auto &o : editor.scene()->objects)
                    stable += meshes.contains(o.mesh.get());
                auto data = QJsonObject{{"command_ms", commit},
                                        {"settled_ms", timer.elapsed()},
                                        {"reused_original_meshes", stable},
                                        {"objects", int(editor.scene()->objects.size())},
                                        {"updated_far_tiles", editor.scene()->updatedFarTiles},
                                        {"updated_exact_chunks", editor.scene()->updatedChunks}};
                write("undo", {});
                settle();
                return data;
            };
            auto moved =
                profile("presets", placed->id, {{"position", QJsonArray{pos.x() + 4, pos.y() + 5, pos.z()}}});
            QJsonObject volumeTime;
            if (!state.volumes.empty()) {
                auto vol = *std::max_element(
                    state.volumes.begin(), state.volumes.end(), [](const auto &a, const auto &b) {
                        return (a.max - a.min).lengthSquared() < (b.max - b.min).lengthSquared();
                    });
                volumeTime = profile("volumes", vol.id,
                                     {{"min", QJsonArray{vol.min.x() + 4, vol.min.y(), vol.min.z()}},
                                      {"max", QJsonArray{vol.max.x() + 4, vol.max.y(), vol.max.z()}}});
            }
            jsonFile("move-review.json",
                     {{"shell_triangles", triangles}, {"shell_move", moved}, {"range_move", volumeTime}});
            check(digest(source) == sourceHash, "preserve review project");
            return 0;
        }
        if (args.contains("--forest-review")) {
            check(!source.isEmpty() && editor.open(QUrl::fromLocalFile(source)), "open review project copy");
            settle();
            auto inspect = call("creation", {{"action", "inspect"}});
            auto state = QJsonDocument::fromJson(
                             inspect["content"].toArray()[0].toObject()["text"].toString().toUtf8())
                             .object()["creation"]
                             .toObject();
            QJsonArray results;
            QVector3D caveEye, caveDirection;
            for (const auto value : state["presets"].toArray()) {
                wb::AssetPreset placement;
                QString error;
                check(wb::AssetPreset::fromJson(value.toObject(), placement, error), "read MCP placement");
                for (const auto &asset : editor.world().creation.assets) {
                    if (asset.id != placement.assetId || asset.placement != "cave")
                        continue;
                    const auto analysis = wb::analyzeAssetCave(asset, editor.world().creation.caveMarkers);
                    // Audit the interior cells of a unit-scale, quarter-turn placement.
                    if (placement.scale != QVector3D(1, 1, 1))
                        continue;
                    const auto matrix = wb::placementMatrix(placement);
                    QVector3D lo(1e8, 1e8, 1e8), hi(-1e8, -1e8, -1e8);
                    std::vector<QVector3D> cells;
                    QVector3D chamber, portals;
                    int inside = 0, openings = 0;
                    for (int y = 0; y < asset.height; ++y)
                        for (int z = 0; z < asset.depth; ++z)
                            for (int x = 0; x < asset.width; ++x) {
                                auto label = analysis.labels[(y * asset.depth + z) * asset.width + x];
                                if (label != 1 && label != 2)
                                    continue;
                                auto pos = matrix.map(QVector3D(x + .5f, y + .5f, z + .5f) - asset.pivot);
                                for (int i = 0; i < 3; ++i) {
                                    pos[i] = std::floor(pos[i]);
                                    lo[i] = std::min(lo[i], pos[i]);
                                    hi[i] = std::max(hi[i], pos[i]);
                                }
                                cells.push_back(pos);
                                if (label == 2) {
                                    portals += pos;
                                    ++openings;
                                } else {
                                    chamber += pos;
                                    ++inside;
                                }
                            }
                    if (inside && openings) {
                        const auto portal = portals / openings + QVector3D(.5f, .5f, .5f);
                        caveDirection = (chamber / inside + QVector3D(.5f, .5f, .5f) - portal).normalized();
                        caveEye = portal + caveDirection * .25f;
                    }
                    if (cells.empty())
                        continue;
                    auto region = call("read_region", {{"min", QJsonArray{lo.x(), lo.y(), lo.z()}},
                                                       {"max", QJsonArray{hi.x(), hi.y(), hi.z()}}});
                    auto blocks = QJsonDocument::fromJson(
                                      region["content"].toArray()[0].toObject()["text"].toString().toUtf8())
                                      .object();
                    const auto values = blocks["blocks"].toArray(), palette = blocks["palette"].toArray();
                    int solids = 0;
                    for (auto pos : cells) {
                        auto v = pos - lo;
                        int idx =
                            (int(v.y()) * int(hi.z() - lo.z() + 1) + int(v.z())) * int(hi.x() - lo.x() + 1) +
                            int(v.x());
                        if (!palette[values[idx].toInt()].toString().endsWith("air"))
                            ++solids;
                    }
                    results.append(QJsonObject{{"asset", asset.name},
                                               {"interior_and_portal", int(cells.size())},
                                               {"solid", solids}});
                }
            }
            call("camera", {{"position", QJsonArray{100, 235, -225}}, {"yaw", -32}, {"pitch", -25}});
            capture("forest");
            std::vector<double> frameTimes, gpuTimes, cpuTimes;
            QElapsedTimer timer;
            timer.start();
            qint64 last = 0;
            auto connection = QObject::connect(
                window, &QQuickWindow::frameSwapped, &app,
                [&] {
                    auto now = timer.nsecsElapsed();
                    if (last)
                        frameTimes.push_back((now - last) / 1e6);
                    last = now;
                    gpuTimes.push_back(viewport->renderMetrics()->gpuMicros.load() / 1000.);
                    cpuTimes.push_back(viewport->renderMetrics()->submitMicros.load() / 1000.);
                },
                Qt::QueuedConnection);
            while (frameTimes.size() < 120 && timer.elapsed() < 45000) {
                viewport->update();
                QTest::qWait(4);
            }
            QObject::disconnect(connection);
            check(frameTimes.size() >= 100, "measure forest frames");
            std::sort(frameTimes.begin(), frameTimes.end());
            std::sort(gpuTimes.begin(), gpuTimes.end());
            std::sort(cpuTimes.begin(), cpuTimes.end());
            auto render = info()["rendering"].toObject();
            render["cpu_p50_ms"] = cpuTimes[cpuTimes.size() / 2];
            render["draws"] = viewport->renderMetrics()->draws.load();
            render["cluster_candidates"] = int(editor.scene()->clusters.size());
            render["frame_p50_ms"] = frameTimes[frameTimes.size() / 2];
            render["frame_p95_ms"] = frameTimes[frameTimes.size() * 95 / 100];
            render["gpu_p50_ms"] = gpuTimes[gpuTimes.size() / 2];
            jsonFile(
                "review.json",
                {{"caves", results}, {"render", render}, {"objects", int(editor.scene()->objects.size())}});
            if (!caveDirection.isNull()) {
                call("camera", {{"position", QJsonArray{caveEye.x(), caveEye.y(), caveEye.z()}},
                                {"yaw", qRadiansToDegrees(std::atan2(caveDirection.x(), -caveDirection.z()))},
                                {"pitch", qRadiansToDegrees(std::asin(caveDirection.y()))}});
                capture("cave");
            }
            // A known narrow summit exercises the case where the ground directly
            // below the camera is hundreds of blocks lower than the nearest cliff.
            wb::WorldOptions options;
            options.flat = true;
            options.width = options.depth = 512;
            options.baseHeight = 24;
            auto pillar = wb::World::create(options);
            for (int z = -12; z <= 12; ++z)
                for (int x = -12; x <= 12; ++x)
                    if (x * x + z * z <= 144)
                        pillar.heights.set(pillar.column(x, z), 238 - (x * x + z * z) / 28);
            QString error;
            const auto path = out + "/cliff-fixture.wbench";
            check(wb::saveProject(path, pillar, error) && editor.open(QUrl::fromLocalFile(path)),
                  "open isolated elevated terrain fixture");
            settle();
            call("camera", {{"position", QJsonArray{38, 242, 30}}, {"yaw", -52}, {"pitch", -13}});
            capture("cliff");
            check(editor.previewContains(0, 0) && editor.world().height(38, 30) == 24,
                  "lateral approach at summit altitude activates exact terrain");
            call("camera", {{"position", QJsonArray{210, 242, 30}}, {"yaw", -90}, {"pitch", -10}});
            settle();
            check(editor.scene()->exactArea.isEmpty(), "moving away at the same altitude releases exact terrain");
            check(digest(source) == sourceHash, "review leaves the supplied project intact");
            return 0;
        }
        wb::StructureAsset tree;
        tree.id = "fixture-tree";
        tree.name = "验收树 · 根部枢轴";
        tree.width = 7;
        tree.height = 10;
        tree.depth = 7;
        tree.pivot = {3, 0, 3};
        for (int y = 0; y < 7; ++y)
            tree.blocks.push_back({3, y, 3, "minecraft:oak_log[axis=y]"});
        for (int y = 5; y < 10; ++y)
            for (int z = 0; z < 7; ++z)
                for (int x = 0; x < 7; ++x)
                    if ((x - 3) * (x - 3) + (z - 3) * (z - 3) <= (y == 9 ? 4 : 10) &&
                        !(x == 3 && z == 3 && y < 7))
                        tree.blocks.push_back({x, y, z, "minecraft:oak_leaves[persistent=true]"});
        auto legacyTree = tree.toJson();
        legacyTree.remove("category");
        auto treePath = jsonFile("tree.wbasset", {{"version", 1}, {"asset", legacyTree}});
        write("creation", {{"action", "import_asset"}, {"path", treePath}});
        QString treeId = editor.world().creation.assets.back().id;
        if (editor.world().assets) {
            auto log = tree;
            log.id = "thumbnail-log";
            log.name = "原木贴图";
            log.width = log.height = log.depth = 1;
            log.pivot = {};
            log.blocks.clear();
            log.blocks.push_back({0, 0, 0, "minecraft:oak_log[axis=y]"});
            auto path = jsonFile("thumbnail-log.wbasset", {{"asset", log.toJson()}});
            check(editor.importStructureAsset(QUrl::fromLocalFile(path)), "import one textured block");
            QString previewKey;
            for (auto item : editor.libraryAssets())
                if (item.toMap()["id"].toString() == log.id)
                    previewKey = item.toMap()["previewKey"].toString();
            QString uri;
            check(!previewKey.isEmpty() && QTest::qWaitFor([&] {
                uri = editor.requestAssetThumbnail(log.id, previewKey);
                return !uri.isEmpty();
            }, 10000), "background structure thumbnail enters cache");
            const auto thumbnail = QImage::fromData(QByteArray::fromBase64(uri.section(',', 1).toLatin1()));
            check(thumbnail.size() == QSize(640,360), "detailed structure card");
            QSet<QRgb> colors;
            for (int y = 33 * thumbnail.height()/90; y < 43 * thumbnail.height()/90; ++y)
                for (int x = 67 * thumbnail.width()/160; x < 76 * thumbnail.width()/160; ++x)
                    colors.insert(thumbnail.pixel(x, y));
            check(colors.size() > 5, "actual JAR texels vary inside one face");
            check(thumbnail.save(out + "/BI-oak-log.png"), "capture textured oak block thumbnail");
            check(editor.removeLibraryAsset(log.id), "remove thumbnail fixture from shared library");
            check(editor.creationEdit("remove", {{"kind", "assets"}, {"id", log.id}}), "remove thumbnail project cache");
        }
        wb::PcgGraph graph;
        graph.id = "landscape";
        graph.name = "地表着色 + 植被";
        graph.nodes = {
            {"noise", "noise", {{"scale", 18}, {"octaves", 3}, {"uiX", 45}, {"uiY", 45}}},
            {"surface",
             "output_surface",
             {{"block", "minecraft:stone"},
              {"under", "minecraft:dirt"},
              {"depth", 2},
              {"threshold", .54},
              {"uiX", 360},
              {"uiY", 45}}},
            {"density", "parameter", {{"name", "density"}, {"default", .8}, {"uiX", 45}, {"uiY", 260}}},
            {"trees",
             "output_scatter",
             {{"assetId", treeId}, {"spacing", 12}, {"density", .85}, {"uiX", 360}, {"uiY", 260}}}};
        graph.connections = {{"noise", "value", "surface", "value"}, {"density", "value", "trees", "value"}};
        add("graphs", graph.toJson());
        wb::PcgVolume volume;
        volume.id = "forest-bounds";
        volume.name = "森林 · 范围与过渡";
        volume.graphId = graph.id;
        volume.min = {-48, 0, -48};
        volume.max = {48, 60, 48};
        volume.transition = 8;
        volume.seed = 21;
        {
            auto bounds = volume;
            bounds.id = "occlusion-fixture";
            bounds.enabled = false;
            bounds.min = {-8, 4, -8};
            bounds.max = {8, 16, 8};
            bounds.transition = 0;
            call("camera", {{"position", QJsonArray{0, 60, 46}}, {"yaw", 0}, {"pitch", -35}});
            editor.setSelectedNode("base");
            auto crop = [&] {
                settle();
                auto grab = viewport->grabToImage();
                check(grab && QTest::qWaitFor([&] { return !grab->image().isNull(); }), "read bounds depth test");
                auto image = grab->image().convertToFormat(QImage::Format_RGB32);
                return image.copy(image.width() / 3, image.height() / 3, image.width() / 3, image.height() / 3);
            };
            const bool lighting = editor.world().environment.enabled;
            editor.setEnvironment({{"enabled", false}});
            add("volumes", bounds.toJson());
            const auto buried = crop();
            patch("volumes", bounds.id, {{"visible", false}});
            const auto original = crop();
            auto changedPixels = [&](const QImage &other) {
                check(other.size() == original.size(), "compare identical viewport crops");
                int count = 0;
                for (int y = 0; y < original.height(); ++y)
                    for (int x = 0; x < original.width(); ++x) {
                        const QColor a = original.pixelColor(x, y), b = other.pixelColor(x, y);
                        if (std::max({std::abs(a.red() - b.red()), std::abs(a.green() - b.green()),
                                      std::abs(a.blue() - b.blue())}) > 4)
                            ++count;
                    }
                return count;
            };
            check(changedPixels(buried) == 0, "opaque ground completely occludes a buried PCG box");
            write("undo", {});
            patch("volumes", bounds.id, {{"min", QJsonArray{-8, 27, -8}}, {"max", QJsonArray{8, 38, 8}}});
            check(changedPixels(crop()) > 50, "the same bounds appear above ground");
            auto clickWorld = [&](QVector3D worldPoint) {
                // Clearing selection can relayout the details panel. Project
                // against the settled viewport, with this test window active.
                settle();
                window->requestActivate();
                check(QTest::qWaitForWindowActive(window), "bounds picking window active");
                const auto clip = (viewport->viewProjection() * QVector4D(worldPoint, 1)).toVector3DAffine();
                const auto pos = viewport
                                     ->mapToScene({(clip.x() + 1) * viewport->width() / 2,
                                                   (1 - clip.y()) * viewport->height() / 2})
                                     .toPoint();
                QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, pos);
            };
            editor.setSelectedNode({});
            clickWorld({0, 38, 8});
            check(QTest::qWaitFor([&] { return editor.selectedNode() == bounds.id; }, 1000),
                  "click a visible PCG edge away from its badge");
            QTest::keyClick(window, Qt::Key_Escape);
            check(editor.selectedNode().isEmpty(), "Escape clears scene selection");
            clickWorld({0, 38, 8});
            clickWorld({20, 25, 15});
            check(editor.selectedNodes()==QStringList{"terrain-foundation"} && !editor.creationDetails()["valid"].toBool(),
                  "click on the ground replaces the previous instance selection with the crust");
            write("undo", {});
            write("undo", {});
            editor.setEnvironment({{"enabled", lighting}});
        }
        add("volumes", volume.toJson());
        settle();
        check(editor.world().generated->scatterPoints.size() > 5, "MCP graph scatters real structures");
        {
            const auto forest = editor.world().generated;
            bool readWhileBusy = false;
            const auto listener = QObject::connect(&editor, &Editor::changed, &app, [&] {
                if (editor.creationBusy() && !readWhileBusy) {
                    readWhileBusy = true;
                    (void)editor.creationState();
                }
            });
            check(editor.setSeaLevel(100), "flood the forest");
            QObject::disconnect(listener);
            const auto summary = editor.worldInfo()["creation"].toObject();
            check(readWhileBusy && editor.world().generated->scatterPoints.empty() &&
                      summary["scatterCount"].toInt(-1) == 0 &&
                      summary["generatedCells"].toInt(-1) == int(editor.world().generated->cells.size()),
                  "MCP reports the completed generation after a mid-build UI read");
            write("undo", {});
            settle();
            check(editor.worldInfo()["creation"].toObject()["scatterCount"].toInt(-1) ==
                      int(forest->scatterPoints.size()), "undo restores the reported scatter count");
        }
        write("creation", {{"action", "store_pcg_asset"}, {"id", volume.id}});
        check(editor.world().creation.pcgAssets.size() == 1, "PCG range stored as library asset through MCP");
        const auto pcgAssetId = editor.world().creation.pcgAssets.back().id;
        const auto pcgPath = out + "/forest-range.wbasset";
        write("creation",
              {{"action", "file"}, {"operation", "save_asset"}, {"id", pcgAssetId}, {"path", pcgPath}});
        write("creation", {{"action", "import_asset"}, {"path", pcgPath}});
        check(editor.world().creation.pcgAssets.size() == 2, "portable PCG asset imported with dependencies");
        wb::World exportedRange;
        QJsonObject rangeMetadata;
        QString rangeError;
        check(wb::SharedLibrary::readAsset(pcgPath, rangeMetadata, &exportedRange, rangeError) &&
                  exportedRange.creation.pcgAssets.size() == 1 && exportedRange.creation.graphs.size() == 1 &&
                  exportedRange.creation.assets.size() == 1,
              "native PCG wbasset embeds its graph and structure dependencies");
        const auto libraryId = editor.world().creation.pcgAssets.back().id;
        write("creation",
              {{"action", "place_asset"}, {"asset_id", libraryId}, {"x", 0}, {"y", 25}, {"z", 0}});
        check(editor.world().creation.volumes.size() == 2 &&
                  editor.world().creation.volumes.back().graphId == graph.id &&
                  editor.world().creation.graphs.size() == 1 && editor.world().creation.assets.size() == 1,
              "import and placement reuse the original graph and tree");
        check(editor.world().creation.volumes.back().min.y() == volume.min.y(),
              "PCG preset keeps ground-relative vertical extent");
        write("undo", {});
        check(editor.world().creation.volumes.size() == 1, "PCG placement undo keeps original range");
        for (const auto &id : {libraryId, pcgAssetId}) {
            check(editor.removeLibraryAsset(id), "remove shared PCG fixture");
            check(editor.creationEdit("remove", {{"kind", "pcgAssets"}, {"id", id}}), "remove unused project PCG cache");
        }
        check(editor.world().creation.pcgAssets.empty() && editor.world().creation.volumes.size() == 1,
              "shared PCG removal preserves existing scene range");
        settle();
        {
            const auto originalName = editor.world().creation.assets.front().name;
            check(editor.createAssetFolder("创作") && editor.createAssetFolder("创作/植物") &&
                      editor.moveLibraryAsset(treeId, "创作/植物"),
                  "nested catalog folders and assignment");
            check(editor.renameLibraryAsset(treeId, "森林树"), "rename structure asset");
            check(editor.renameLibraryAsset(treeId, graph.name),
                  "different physical folders permit the same asset filename");
            check(!editor.moveLibraryAsset(treeId, ""), "same-folder filename collision rejects atomically");
            check(editor.renameLibraryAsset(treeId, "森林树"), "restore source name after collision check");
            lastFailure.clear();
            if (auto *dialog = window->findChild<QObject *>("errorDialog"))
                QMetaObject::invokeMethod(dialog, "close");
            write("creation", {{"action", "import_asset"}, {"path", treePath}});
            const auto imported = editor.world().creation.assets.back().id;
            check(editor.renameLibraryAsset(imported, originalName), "released asset name available");
            write("creation", {{"action", "import_asset"}, {"path", treePath}});
            const auto importedSecond = editor.world().creation.assets.back().id;
            check(editor.world().creation.assets.back().name == originalName + "1",
                  "import collision gets numeric suffix");
            const auto stored = out + "/folders.wbench";
            check(editor.save(QUrl::fromLocalFile(stored)), "save catalog state");
            wb::World storedWorld;
            QString error;
            wb::SharedLibrary shared(editor.libraryPath());
            check(wb::loadProject(stored, storedWorld, error) && shared.read(error) &&
                      shared.entries()[treeId].toObject()["folder"] == "创作/植物",
                  "folder hierarchy persists in shared catalog independently of project");
            for (const auto &id : {imported, importedSecond}) {
                check(editor.removeLibraryAsset(id), "remove duplicate shared test asset");
                check(editor.creationEdit("remove", {{"kind", "assets"}, {"id", id}}), "remove unused local test dependency");
            }
            check(editor.world().creation.assets.size() == 1 &&
                      editor.renameLibraryAsset(treeId, originalName),
                  "restore library fixture");
        }
        auto generated = editor.world().generated->cells;
        auto points = editor.world().generated->scatterPoints;
        auto stateBefore = editor.world().creation;
        auto revision = editor.revision();
        auto stale =
            request("tools/call", {{"name", "creation"},
                                   {"arguments", QJsonObject{{"action", "new_graph"},
                                                             {"expected_revision", double(revision - 1)}}}});
        check(stale["isError"].toBool() && editor.revision() == revision &&
                  editor.world().creation == stateBefore,
              "MCP stale revision rejects atomic mutation");
        auto cycle = graph;
        cycle.nodes = {{"a", "add", {}}, {"b", "multiply", {}}};
        cycle.connections = {{"a", "value", "b", "a"}, {"b", "value", "a", "a"}};
        auto cyclic =
            request("tools/call", {{"name", "creation"},
                                   {"arguments", QJsonObject{{"action", "edit"},
                                                             {"operation", "graph"},
                                                             {"data", cycle.toJson()},
                                                             {"expected_revision", double(revision)}}}});
        check(cyclic["isError"].toBool() && editor.revision() == revision &&
                  editor.world().creation == stateBefore,
              "cyclic graph rejected atomically through MCP");
        lastFailure.clear();
        if (auto *dialog = window->findChild<QObject *>("errorDialog"))
            QMetaObject::invokeMethod(dialog, "close");
        patch("volumes", volume.id, {{"overrides", QJsonObject{{"density", 0}}}});
        check(editor.world().generated->scatterPoints.empty(), "instance override removes scatter");
        write("undo", {});
        check(editor.world().generated->cells == generated, "undo restores same deterministic forest");
        patch("volumes", volume.id, {{"visible", false}});
        check(editor.world().generated->cells.empty(), "visibility restores base");
        write("undo", {});
        call("camera", {{"position", QJsonArray{105, 100, 140}}, {"yaw", -36}, {"pitch", -27}});
        editor.setSelectedNode(volume.id);
        capture("01-pcg-scene");
        call("camera", {{"position", QJsonArray{0, 50, 65}}, {"yaw", 0}, {"pitch", -20}});
        capture("01a-assets-near");
        viewport->setAlphaBlending(true);
        auto grab = viewport->grabToImage();
        check(grab && QTest::qWaitFor([&] { return !grab->image().isNull(); }),
              "grab viewport on transparent backing");
        const auto pixels = grab->image().convertToFormat(QImage::Format_ARGB32);
        for (int y = 1; y < pixels.height() - 1; ++y) {
            const auto *row = reinterpret_cast<const QRgb *>(pixels.constScanLine(y));
            check(std::all_of(row + 1, row + pixels.width() - 1,
                              [](QRgb pixel) { return qAlpha(pixel) == 255; }),
                  "leaf/terrain frame has opaque resolved alpha in every interior pixel");
        }
        viewport->setAlphaBlending(false);
        const int nearTriangles = viewport->renderMetrics()->objectTriangles.load();
        check(nearTriangles > 0 && viewport->renderMetrics()->objectLods.load() == 0,
              "near assets use original block geometry");
        editor.setExactPreviewEnabled(false);
        settle();
        check(editor.scene()->exactArea.isEmpty() &&
                  viewport->renderMetrics()->objectLods.load() == int(editor.scene()->objects.size()),
              "all placed assets follow disabled exact terrain at the same close camera");
        editor.setExactPreviewEnabled(true);
        settle();
        call("camera", {{"position", QJsonArray{0, 200, 500}}, {"yaw", 0}, {"pitch", -20}});
        capture("01b-assets-distant");
        const int farTriangles = viewport->renderMetrics()->objectTriangles.load();
        check(viewport->renderMetrics()->objectLods.load() > 0 && farTriangles < nearTriangles * .7,
              "distant assets actually select simplified GPU meshes");
        std::cout << "Asset triangles near/far " << nearTriangles << " / " << farTriangles << std::endl;
        call("camera", {{"position", QJsonArray{105, 100, 140}}, {"yaw", -36}, {"pitch", -27}});
        auto *panel = window->findChild<QQuickItem *>("creationPanel");
        auto *shelf = window->findChild<QQuickItem *>("assetShelf");
        auto *shelfGrid = window->findChild<QQuickItem *>("assetShelfGrid");
        check(panel && shelf && shelfGrid, "asset workspace and scene library exist");
        {
            const auto before = editor.world().creation;
            const auto root = out + "/DragLibrary";
            check(QDir().mkpath(root + "/地形"), "create folder drop fixture");
            QImage gray(8, 8, QImage::Format_Grayscale8);
            gray.fill(Qt::black);
            check(gray.save(root + "/地形/A.png") && gray.save(root + "/地形/B.png"), "write mixed PNG drop");
            const auto fileUrl = QUrl::fromLocalFile(treePath);
            QMimeData mime;
            mime.setUrls({QUrl::fromLocalFile(root), fileUrl});
            QPoint pos = shelf->mapToScene({shelf->width() * .5, shelf->height() * .5}).toPoint();
            QDragEnterEvent enter(pos, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
            QCoreApplication::sendEvent(window, &enter);
            check(enter.isAccepted(), "asset shelf accepts native folder/file drag");
            QDropEvent drop(pos, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
            QCoreApplication::sendEvent(window, &drop);
            const auto terrainCards = [&] {
                int count = 0;
                for (const auto &row : editor.libraryAssets())
                    if (row.toMap()["collection"] == "terrains")
                        ++count;
                return count;
            };
            check(drop.isAccepted() && editor.worldInfo()["terrain_instances"].toArray().isEmpty() && terrainCards() == 2 &&
                      editor.world().creation.assets.size() == before.assets.size() &&
                      editor.libraryFolders().contains("DragLibrary/地形"),
                  "recursive native import preserves hierarchy and keeps heightmaps out of the scene");
            settle();
            check(window->grabWindow().save(out + "/BI-library-drop.png"), "capture dropped library");
            check(editor.world().creation == before && editor.world().heights.instances.empty(),
                  "shared mixed drop leaves project and project undo independent");
        }
        auto scene = [&] { QMetaObject::invokeMethod(window, "activate", Q_ARG(QVariant, QString{})); };
        auto cardPoint = [&](const QString &id) {
            shelf->setProperty("folder", QVariant::fromValue(nullptr));
            shelf->setProperty("expanded", true);
            check(QTest::qWaitFor([&] {
                      return shelfGrid->isVisible() && shelf->height() > 150 && shelfGrid->height() > 100;
                  }),
                  "asset drawer laid out");
            QTest::qWait(100);
            const auto rows = editor.libraryAssets();
            auto entry =
                std::find_if(rows.begin(), rows.end(), [&](const auto &v) { return v.toMap()["id"] == id; });
            check(entry != rows.end(), "requested asset exists in shelf");
            const int index = int(entry - rows.begin());
            QMetaObject::invokeMethod(shelfGrid, "positionViewAtIndex", Q_ARG(int, index), Q_ARG(int, 0));
            QQuickItem *card = nullptr;
            window->requestActivate();
            check(QTest::qWaitForWindowActive(window), "asset drawer window active");
            QPointF previousPoint(-1, -1); int stableFrames = 0;
            QMetaObject::invokeMethod(shelfGrid, "forceLayout");
            check(QTest::qWaitFor(
                      [&] {
                          QMetaObject::invokeMethod(shelfGrid, "itemAtIndex",
                                                    Q_RETURN_ARG(QQuickItem *, card), Q_ARG(int, index));
                          if (!card || card->objectName() != "libraryCard-" + id) return false;
                          const auto local = card->mapToItem(shelfGrid, {30, 30});
                          const auto point = card->mapToScene({30, 30});
                          const bool visible = local.x() >= 0 && local.x() < shelfGrid->width() &&
                                               local.y() >= 0 && local.y() < shelfGrid->height();
                          stableFrames = visible && point == previousPoint ? stableFrames + 1 : 0;
                          previousPoint = point;
                          return stableFrames >= 3;
                      },
                      4000),
                  "asset card id and hit point remain visible and stable after scrolling");
            return card->mapToScene({30, 30}).toPoint();
        };
        auto openCard = [&](const QString &id) {
            const auto point = cardPoint(id);
            std::cout << "Open card " << id.toStdString() << " at " << point.x() << "," << point.y()
                      << std::endl;
            std::function<QQuickItem *(QQuickItem *)> findPointer = [&](QQuickItem *item) -> QQuickItem * {
                if (item->objectName() == "libraryPointer-" + id) return item;
                for (auto *child : item->childItems())
                    if (auto *found = findPointer(child)) return found;
                return nullptr;
            };
            QPointer<QQuickItem> pointer = findPointer(shelf);
            check(bool(pointer), "asset pointer target exists");
            const auto inventoryBeforeClick = shelf->property("inventorySignature").toString();
            QSignalSpy pressed(pointer, SIGNAL(pressed(QQuickMouseEvent*)));
            QSignalSpy released(pointer, SIGNAL(released(QQuickMouseEvent*)));
            QSignalSpy clicked(pointer, SIGNAL(clicked(QQuickMouseEvent*)));
            QSignalSpy doubled(pointer, SIGNAL(doubleClicked(QQuickMouseEvent*)));
            QSignalSpy requested(shelf, SIGNAL(editorRequested(QString)));
            check(requested.isValid(), "observe real shelf open request");
            // Deliver a realistic pair of clicks, allowing the input/hover/layout
            // event loop to run between them. QTest::mouseDClick injects all four
            // events at one timestamp without processing the intermediate state.
            const bool movingBeforeClick = shelfGrid->property("moving").toBool();
            const bool pointerEnabled = pointer->isEnabled(), pointerVisible = pointer->isVisible();
            auto pointerPos = pointer->mapToScene({0, 0});
            auto grabBeforeClick = window->mouseGrabberItem();
            // A preceding click clears the hint. Reusing the same native cursor
            // coordinates need not emit a move/enter event on Windows.
            QTest::mouseMove(window, QPoint(1, 1), 10);
            QTest::mouseMove(window, point, 10);
            check(QTest::qWaitFor([&] { return pointer && pointer->property("containsMouse").toBool(); }, 1500),
                  "asset pointer receives hover before testing delayed hint");
            auto tip = shelf->findChild<QQuickItem *>("assetShelfTooltip");
            check(tip && QTest::qWaitFor([&] { return tip->isVisible(); }, 1500),
                  "asset hover hint is visible before double clicking through it");
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, point, 20);
            QTest::qWait(40);
            QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, point, 20);
            const bool opened =
                QTest::qWaitFor([&] { return window->property("activeId").toString() == id; }, 3000);
            if (!opened) {
                window->grabWindow().save(out + "/failed-open-card.png");
                QDir().mkpath(QCoreApplication::applicationDirPath() + "/builder-evidence");
                window->grabWindow().save(QCoreApplication::applicationDirPath() + "/builder-evidence/failed-open-card.png");
                auto modal = QGuiApplication::modalWindow();
                std::cerr << "Modal=" << (modal ? modal->title().toStdString() : "none")
                          << " activeId=" << window->property("activeId").toString().toStdString()
                          << " busy=" << editor.commandBusy() << " openSignals=" << requested.count()
                          << " pointerAlive=" << bool(pointer) << " pressed=" << pressed.count()
                          << " released=" << released.count() << " clicked=" << clicked.count()
                          << " doubled=" << doubled.count()
                          << " catalogChanged=" << (inventoryBeforeClick != shelf->property("inventorySignature").toString())
                          << " moving=" << movingBeforeClick << " enabled=" << pointerEnabled
                          << " visible=" << pointerVisible << " pointerXY=" << pointerPos.x() << "," << pointerPos.y()
                          << " grab=" << (grabBeforeClick ? grabBeforeClick->objectName().toStdString() : "none")
                          << std::endl;
                auto item = window->contentItem();
                while (item) {
                    std::cerr << "Hit chain: " << item->metaObject()->className() << " " << item->objectName().toStdString() << std::endl;
                    auto p = item->mapFromScene(point);
                    item = item->childAt(p.x(), p.y());
                }
                for (auto *o : window->findChildren<QObject *>())
                    if (o->property("visible").toBool() && o->property("modal").isValid())
                        std::cerr << "Popup " << o->metaObject()->className() << " " << o->objectName().toStdString()
                                  << " modal=" << o->property("modal").toBool() << " opened=" << o->property("opened").toBool()
                                  << " title=" << o->property("title").toString().toStdString() << std::endl;
                for (auto *o : window->contentItem()->childItems())
                    if (QByteArray(o->metaObject()->className()).contains("Overlay"))
                        for (auto *c : o->childItems())
                            std::cerr << "Overlay child " << c->metaObject()->className() << " " << c->objectName().toStdString()
                                      << " visible=" << c->isVisible() << " enabled=" << c->isEnabled() << " opacity=" << c->opacity()
                                      << " xy=" << c->x() << "," << c->y() << " wh=" << c->width() << "," << c->height() << std::endl;
                for (auto w : QGuiApplication::topLevelWindows())
                    if (w->isVisible()) std::cerr << "Visible window " << w->metaObject()->className() << " " << w->title().toStdString() << " flags=" << int(w->flags()) << std::endl;
            }
            check(!requested.empty() && requested.last().front().toString() == id,
                  "native double-click emits the requested asset identity");
            check(opened, "double-click opens correct asset editor");
        };
    scene();
        openCard(graph.id);
    check(shelfGrid->isVisible() && !viewport->isVisible(), "graph tab keeps the asset browser open");
        openCard(graph.id);
        check(window->property("openAssetCount").toInt() == 1, "same graph reuses its tab");
        QTest::qWait(350);
        {
            auto *label = viewport->window()->contentItem()->findChild<QQuickItem *>("openTab-" + graph.id);
            // A ListView delegate is in the visual tree and may have a different QObject parent.
            std::function<QQuickItem *(QQuickItem *, const QString &)> findVisual =
                [&](QQuickItem *item, const QString &name) -> QQuickItem * {
                    if (item->objectName() == name)
                        return item;
                    for (auto *child : item->childItems())
                        if (auto *result = findVisual(child, name))
                            return result;
                    return nullptr;
                };
            if (!label)
                label = findVisual(window->contentItem(), "openTab-" + graph.id);
            auto *close = findVisual(window->contentItem(), "closeTab-" + graph.id);
            check(label && close, "workspace tab controls present");
            auto *tab = label->parentItem()->parentItem();
            const auto point = [](QQuickItem *item) {
                return item->mapToScene({item->width() / 2, item->height() / 2}).toPoint();
            };
            QTest::mouseMove(window, QPoint(2, 2));
            QTest::qWait(50);
            auto *assetHost = window->findChild<QQuickItem *>("assetHost");
            auto *browser = window->findChild<QQuickItem *>("shelfHost");
            auto *toggle = findVisual(window->contentItem(),"assetShelfToggle");
            check(assetHost && browser && toggle && !findVisual(window->contentItem(),"shelfDetach"),
                  "workspace drag sources without detach buttons");
            const auto dock = [&](QQuickItem *item, QPoint target) {
                auto *owner=item->window();
                const auto start=point(item);
                QTest::mousePress(owner,Qt::LeftButton,Qt::NoModifier,start);
                QTest::mouseMove(owner,start+QPoint(0,25),30);
                QTest::mouseMove(owner,target+QPoint(0,2),35);
                QTest::mouseMove(owner,target,35);
                QTest::mouseRelease(owner,Qt::LeftButton,Qt::NoModifier,target);
                QTest::qWait(200);
            };
            dock(label,assetHost->mapToScene({assetHost->width()-24,assetHost->height()/2}).toPoint());
            check(assetHost->property("mode")=="right" && panel->isVisible() && viewport->isVisible() &&
                  panel->width()<assetHost->width(),"drag tab to edge to split the graph and scene");
            check(window->grabWindow().save(out+"/02-docked.png"),"split view capture");
            auto *grip = findVisual(window->contentItem(),"assetHost-grip");
            check(grip && !findVisual(window->contentItem(),"assetHost-float"),"minimal drag strip");
            dock(grip,QPoint(int(window->width())+45,320));
            check(panel->window()!=window && panel->window()->isVisible() && viewport->isVisible(),
                  "asset floating window keeps scene visible");
            dock(grip,grip->window()->mapFromGlobal(window->mapToGlobal(point(assetHost))));
            window->requestActivate();
            check(QTest::qWaitForWindowActive(window) && panel->window()==window &&
                  !viewport->isVisible(),"return floating editor to original tab");
            dock(toggle,point(browser));
            check(shelf->window()!=window && shelf->window()->isVisible() && shelfGrid->isVisible(),
                  "independent browser presents the same live shelf");
            dock(toggle,toggle->window()->mapFromGlobal(window->mapToGlobal(
                browser->mapToScene({24,browser->height()/2}).toPoint())));
            check(shelf->window()==window && browser->property("mode")=="left","redock asset browser on left");
            dock(toggle,point(browser));
            window->requestActivate();
            check(QTest::qWaitForWindowActive(window) && shelfGrid->isVisible(),"restore shelf layout");
            QTest::mouseMove(window, QPoint(2, 2));
            QTest::qWait(100);
            const auto resting = tab->property("color");
            QTest::mouseMove(window, point(label));
            check(QTest::qWaitFor([&] { return tab->property("color") != resting; }), "tab title highlights entire tab");
            const auto hover = tab->property("color");
            QTest::mouseMove(window, point(close));
            check(QTest::qWaitFor([&] { return close->property("hovered").toBool(); }) && tab->property("color") == hover,
                  "close button shares the whole-tab hover background");
            check(QMetaObject::invokeMethod(window,"activate",Q_ARG(QVariant,QVariant(""))) &&
                  window->property("inScene").toBool(), "leave graph open in background");
            QTest::qWait(150);
            QTest::mouseClick(window,Qt::MiddleButton,Qt::NoModifier,point(label));
            check(window->property("inScene").toBool() && window->property("openAssetCount").toInt()==0,
                  "middle click closes a background tab without activating it");
            QMetaObject::invokeMethod(window,"openAsset",Q_ARG(QVariant,graph.id));
            QTest::qWait(150);
        }
        auto *graphUi = window->findChild<QObject *>("pcgGraphEditor");
        check(graphUi, "node editor exists");
        graphUi->setProperty("selected", "noise");
        const auto graphBaseline = editor.world().generated->cells;
        patch("volumes", volume.id, {{"overrides", QJsonObject{{"density", 0}}}});
        // Activate the node canvas before exercising the workspace shortcut.
        QTest::qWait(200);
        window->requestActivate();
        check(QTest::qWaitForWindowActive(window), "graph workspace active before shortcut input");
        qobject_cast<QQuickItem *>(graphUi)->forceActiveFocus();
        QTest::keyClick(window, Qt::Key_Z, Qt::ControlModifier);
        check(QTest::qWaitFor([&] { return editor.world().generated->cells == graphBaseline; }, 15000),
              "Ctrl+Z works once inside embedded graph workspace");

        QTest::qWait(250);
        check(window->grabWindow().save(out + "/02-node-graph.png"), "node editor reference capture");
        openCard(treeId);
        check(panel->property("kind") == "open", "tree opens root-pivot editor");
    check(shelfGrid->isVisible() && !viewport->isVisible(), "open structure directly from graph browser");
        check(window->property("openAssetCount").toInt() == 2, "tree opens alongside graph");
        auto *inspector = editor.assetInspector();
        check(QTest::qWaitFor([&] { return !inspector->meshBusy() && inspector->scene()->vertices > 0; },
                              30000),
              "asset inspector meshes real blocks");
        auto *assetViewport = window->findChild<Viewport *>("assetPreviewViewport");
        check(assetViewport, "asset GPU viewport present");
        {
            auto *host = window->findChild<QQuickItem *>("assetHost");
            check(host && QMetaObject::invokeMethod(host,"place",Q_ARG(QVariant,QVariant("float")),
                                                    Q_ARG(QVariant,QVariant(false))),"float structure inspector");
            check(QTest::qWaitFor([&] { return assetViewport->window() && assetViewport->window()!=window &&
                         assetViewport->window()->isExposed() && viewport->isVisible(); }), "independent structure window");
            QTest::qWait(450);
            auto *detached = assetViewport->window();
            check(detached->grabWindow().save(out+"/03-floating.png"),"floating GPU view capture");
            detached->close();
            window->requestActivate();
            check(QTest::qWaitForWindowActive(window) && assetViewport->window()==window &&
                  assetViewport->isVisible() && !viewport->isVisible(), "close floating titlebar restores live viewport");
        }
        check(assetViewport->camera().y() < 0, "asset camera frames below-zero inspection origin");
        for (const auto &chunk : inspector->scene()->chunks)
            for (const auto &vertex : chunk->opaque)
                check(vertex.y >= -63.f, "asset inspector excludes surrounding bedrock");

        auto *assetLight = window->findChild<QQuickItem *>("assetLighting");
        check(assetLight && assetLight->isVisible(), "asset light button visible");
        const auto sceneLighting = editor.world().environment.enabled;
        const auto lightPoint =
            assetLight->mapToScene({assetLight->width() / 2, assetLight->height() / 2}).toPoint();
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, lightPoint);
        check(inspector->world().environment.enabled && editor.world().environment.enabled == sceneLighting,
              "asset light changes inspector only");
        QTest::qWait(350);
        check(window->grabWindow().save(out + "/03-asset-editor.png"), "asset tab reference capture");
        QMetaObject::invokeMethod(window, "closeTab", Q_ARG(QVariant, treeId));
        check(window->property("inScene").toBool() && window->property("openAssetCount").toInt() == 1,
              "closing active tab restores scene and leaves the graph open");
        openCard(treeId);
        scene();
        shelf->setProperty("expanded", true);
        call("camera", {{"position", QJsonArray{0, 70, 80}}, {"yaw", 0}, {"pitch", -40}});
        settle();
        check(shelfGrid->property("count").toInt() > 0, "asset library shows imported assets");
        const auto dragStart = cardPoint(treeId);
        const auto dragEnd =
            viewport->mapToScene({viewport->width() * .5, viewport->height() * .5}).toPoint();
        const auto beforeDrag = editor.world().creation.presets.size();
        QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, dragStart);
        QTest::mouseMove(window, dragStart + QPoint(15, -15), 30);
        QTest::mouseMove(window, dragEnd, 80);
        check(QTest::qWaitFor([&] { return bool(viewport->ghostMesh()); }, 15000),
              "held library drag displays the real structure before placement");
        check(editor.world().creation.presets.size() == beforeDrag, "ghost does not commit while dragging");
        check(window->grabWindow().save(out + "/03a-live-asset-drop.png"), "capture held drag preview");
        const auto heldTree = viewport->ghostMesh();
        QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, dragEnd);
        check(
            QTest::qWaitFor([&] { return editor.world().creation.presets.size() == beforeDrag + 1; }, 15000),
            "pointer drag from bottom library places a real structure on the terrain");
        const auto treeRevision = editor.revision();
        check(viewport->renderMetrics()->renderedSourceRevision.load() >= treeRevision ||
                  (viewport->ghostMesh() == heldTree && viewport->ghostCommit() == treeRevision),
              "tree persists until placement is drawable");
        check(QTest::qWaitFor([&] {
                  return viewport->renderMetrics()->renderedSourceRevision.load() >= treeRevision &&
                         !viewport->ghostMesh();
              }, 15000), "final placement retires the ghost");
        check(editor.world().creation.presets.back().name ==
                  editor.world().creation.assets.front().name + "1",
              "dropped tree takes the asset name and numeric suffix");
        capture("03b-asset-library");
        shelf->setProperty("folder", "创作/植物");
        check(QTest::qWaitFor([&] { return shelfGrid->property("count").toInt() == 1; }),
              "folder filter selects only assigned card");
        check(window->grabWindow().save(out + "/BH-folder.png"), "folder screenshot");
        shelf->setProperty("folder", QVariant::fromValue(nullptr));
        write("undo", {});
        check(editor.world().creation.presets.size() == beforeDrag, "asset library drop is undoable");
        write("creation", {{"action", "store_pcg_asset"}, {"id", volume.id}});
        settle();
        const auto savedRange = editor.world().creation.pcgAssets.back().id;
        openCard(savedRange);
        auto embeddedGraph = editor.graphData(savedRange);
        embeddedGraph["name"] = QString("edited preset graph");
        check(editor.creationEdit("graph", embeddedGraph) &&
                  editor.world().creation.pcgAssets.back().volume.graphId == graph.id &&
                  editor.world().creation.graphs.front().name == "edited preset graph",
              "range tab edits the shared graph");
        write("undo", {});
        scene();
        const auto sharedStart = cardPoint(graph.id);
        QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, sharedStart);
        QTest::mouseMove(window, sharedStart + QPoint(16, -16), 30);
        QTest::mouseMove(window, dragEnd, 80);
        QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, dragEnd);
        check(QTest::qWaitFor([&] { return editor.world().creation.volumes.size() == 2; }, 10000) &&
                  editor.world().creation.volumes.back().graphId == graph.id &&
                  editor.world().creation.graphs.size() == 1,
              "dragging a graph creates a linked range");
        write("undo", {});
        settle();
        const auto rangeStart = cardPoint(editor.world().creation.pcgAssets.back().id);
        QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, rangeStart);
        QTest::mouseMove(window, rangeStart + QPoint(15, -15), 30);
        QTest::mouseMove(window, dragEnd, 80);
        check(editor.world().creation.volumes.size() == 1, "PCG drag remains a preview until release");
        check(window->grabWindow().save(out + "/03c-pcg-library-preview.png"), "PCG library drag evidence");
        QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, dragEnd);
        check(QTest::qWaitFor([&] { return editor.world().creation.volumes.size() == 2; }, 15000),
              "PCG volume is draggable directly from the asset library");
        write("undo", {});
        write("undo", {});
        check(editor.world().creation.volumes.size() == 1 && editor.world().creation.pcgAssets.empty(),
              "PCG library drop and store undo independently");
        shelf->setProperty("expanded", false);
        write("creation", {{"action", "place_asset"}, {"asset_id", treeId}, {"x", 52}, {"y", 25}, {"z", 0}});
        QString placedId = editor.world().creation.presets.back().id;
        settle();
        // Keep the enlarged canopy inside the world for the mesh budget regression.
        patch("presets", placedId, {{"position", QJsonArray{0, 25, 0}}, {"scale", QJsonArray{8, 8, 8}}});
        settle();
        checkAssetReferences(editor, window, shelf, placedId, treeId, graph.id, cardPoint, settle);
        const auto &largeTree = editor.scene()->objects.back().mesh;
        check(largeTree->upper.y() - largeTree->lower.y() == 80, "8x tree retains exact height");
        std::cout << "8x tree exact mesh bytes " << largeTree->opaque.size() * sizeof(wb::Vertex)
                  << std::endl;
        call("camera", {{"position", QJsonArray{65, 85, 105}}, {"yaw", -32}, {"pitch", -15}});
        editor.setSelectedNode(placedId);
        viewport->forceActiveFocus();
        QTest::keyClick(viewport->window(), Qt::Key_F);
        const QVector3D treeAnchor(0, 25, 0);
        check(viewport->orbitPivot() == treeAnchor, "F centers selected instance pivot");
        // F puts the move gizmo on the viewport center. Orbit starts outside its handles.
        const auto orbitPoint = viewport->mapToScene({viewport->width() / 2 - 145, viewport->height() / 2}).toPoint();
        const auto orbitCount = editor.world().creation.presets.size();
        for (int i = 0; i < 2; ++i) {
            auto beforeOrbit = viewport->camera();
            QTest::mousePress(viewport->window(), Qt::LeftButton, Qt::AltModifier, orbitPoint);
            check(!viewport->gizmoDragging(), "Alt outside handles starts navigation");
            QTest::mouseEvent(QTest::MouseMove, viewport->window(), Qt::NoButton, Qt::AltModifier,
                              orbitPoint + QPoint(40, 8), 40);
            QTest::mouseRelease(viewport->window(), Qt::LeftButton, Qt::AltModifier, orbitPoint);
            check(viewport->orbitPivot() == treeAnchor && viewport->camera() != beforeOrbit &&
                      std::abs((viewport->camera() - treeAnchor).length() -
                               (beforeOrbit - treeAnchor).length()) < .01f,
                  "repeated Alt orbits retain selected pivot and radius");
            check(editor.world().creation.presets.size() == orbitCount, "orbit does not duplicate the tree");
        }
        capture("tree-scale-eight");
        for (int frame = 0; frame < 4; ++frame) {
            call("camera",
                 {{"position", QJsonArray{65 + frame * 2, 85, 105}}, {"yaw", -32 + frame}, {"pitch", -15}});
            const int n = viewport->frameCounter()->load();
            viewport->update();
            check(QTest::qWaitFor([&] { return viewport->frameCounter()->load() > n; }) &&
                      viewport->sampleCount() == 4,
                  "moving scene renders with 4x MSAA");
        }

        write("undo", {});
        settle();
        const auto beforeCarveMesh = editor.scene()->objects.back().mesh;
        write("set_blocks", {{"blocks", QJsonArray{QJsonObject{{"position", QJsonArray{52, 26, 0}},
                                                               {"block", "minecraft:air"}}}}});
        settle();
        check(editor.scene()->objects.back().mesh != beforeCarveMesh,
              "manual block edit invalidates cached object display geometry");
        write("undo", {});
        patch("presets", placedId, {{"rotation", QJsonArray{0, 90, 0}}});
        check(editor.world().palette[editor.world().block(52, 25, 0)].name == "minecraft:oak_log",
              "rotated root remains fixed");
        auto presetPath = out + "/portable-tree.wbasset";
        write("creation",
              {{"action", "file"}, {"operation", "save_asset"}, {"id", placedId}, {"path", presetPath}});
        write("creation", {{"action", "import_asset"}, {"path", presetPath}});
        check(editor.world().creation.assets.back().defaultRotation.y() == 90,
              "portable preset restores transform default");
        wb::StructureAsset cave;
        cave.id = "fixture-cave";
        cave.name = "岩洞 · 入口标记";
        cave.width = 11;
        cave.height = 8;
        cave.depth = 13;
        cave.pivot = {5, 0, 0};
        for (int y = 0; y < cave.height; ++y)
            for (int z = 0; z < cave.depth; ++z)
                for (int x = 0; x < cave.width; ++x)
                    if ((x == 0 || x == 10 || y == 0 || y == 7 || z == 0 || z == 12) &&
                        !(z == 0 && x >= 4 && x <= 6 && y >= 1 && y <= 4))
                        cave.blocks.push_back({x, y, z, "minecraft:stone"});
        auto cavePath = jsonFile("cave.wbasset", {{"version", 1}, {"asset", cave.toJson()}});
        write("creation", {{"action", "import_asset"}, {"path", cavePath}});
        QString caveId = editor.world().creation.assets.back().id;
        add("caveMarkers", QJsonObject{{"id", "cave-entry"},
                                       {"assetId", caveId},
                                       {"kind", "portal"},
                                       {"position", QJsonArray{4, 1, 0}},
                                       {"end", QJsonArray{6, 4, 0}}});
        add("caveMarkers", QJsonObject{{"id", "cave-interior"},
                                       {"assetId", caveId},
                                       {"kind", "interior"},
                                       {"position", QJsonArray{5, 3, 5}}});
        check(editor.caveAnalysis(caveId)["valid"].toBool(), "cave six-face closure accepted");
        patch("assets", caveId, {{"placement", "cave"}});
        write("creation", {{"action", "file"},
                           {"operation", "save_asset"},
                           {"id", caveId},
                           {"path", out + "/cave-marked.wbasset"}});
        write("creation", {{"action", "place_asset"}, {"asset_id", caveId}, {"x", 0}, {"y", 12}, {"z", 45}});
        check(editor.world().block(0, 15, 50) == wb::Air && editor.world().block(0, 15, 44) == wb::Stone,
              "cave carves interior preserves exterior");
        openCard(caveId);
        check(panel->property("kind") == "closed", "cave opens marker editor");
        QTest::qWait(250);
        auto *assetEditor = window->findChild<QObject *>("assetEditor");
        auto builder=editor.structureEditor();
        builder->setTool("opening");
        std::function<QQuickItem *(QQuickItem *)> openingButton = [&](QQuickItem *item) -> QQuickItem * {
            if(item->objectName()=="builderAddOpening" && item->isVisible()) return item;
            for(auto child:item->childItems()) if(auto found=openingButton(child)) return found;
            return nullptr;
        };
        check(assetEditor && QTest::qWaitFor([&]{return openingButton(window->contentItem())!=nullptr;},3000), "viewport opening controls present");
        builder->checkClosure();
        check(QTest::qWaitFor([&]{return builder->state()["analysis"].toMap()["status"].toString()=="pass";},30000),"building closure inspection passes");
        check(QTest::qWaitFor([&] { return !inspector->meshBusy(); }, 30000), "cave asset preview settles");
        QTest::qWait(250);
        check(window->grabWindow().save(out + "/05-cave-markers.png"), "cave asset reference capture");
        scene();
        call("camera", {{"position", QJsonArray{0, 16, 47}}, {"yaw", 180}, {"pitch", 0}});
        capture("06-cave-interior");
        // Every creation object uses the exact same projected gizmo and native
        // gesture path as terrain instances, including cancellation/history.
        call("camera", {{"position", QJsonArray{105, 100, 140}}, {"yaw", -36}, {"pitch", -27}});
        editor.setTool(-1);
        window->requestActivate();
        check(QTest::qWaitForWindowActive(window), "gizmo window active");
        viewport->forceActiveFocus();
        auto direction = [](const QVariantMap &o, int axis) {
            for (auto a : o["axes"].toList()) {
                auto item = a.toMap();
                if (item["axis"].toInt() != axis)
                    continue;
                const auto pts = item["points"].toList();
                auto p = pts.front().toMap(), q = pts.back().toMap();
                return QPointF(q["x"].toDouble() - p["x"].toDouble(), q["y"].toDouble() - p["y"].toDouble());
            }
            return QPointF{};
        };
        auto gesture = [&](int mode, int axis, bool cancel, double amount = .65) {
            std::cout << "Gesture " << editor.selectedNode().toStdString() << " mode=" << mode
                      << " axis=" << axis << " cancel=" << cancel << std::endl;
            viewport->setGizmoMode(mode);
            const auto o = viewport->gizmoOverlay();
            check(o["active"].toBool(), "creation gizmo active");
            const QPointF center(o["cx"].toDouble(), o["cy"].toDouble());
            QPointF from, to;
            if (axis == 3) {
                from = center;
                to = center + QPointF(35, 0);
            } else if (axis == 5) {
                const auto plane = o["planes"].toList()[1].toMap()["points"].toList();
                for (auto p : plane)
                    from += QPointF(p.toMap()["x"].toDouble(), p.toMap()["y"].toDouble()) / 4;
                to = from + (direction(o, 0) + direction(o, 2)) * amount;
            } else {
                auto d = direction(o, axis);
                from = center + d * .8;
                to = from + d * amount;
            }
            const auto a = viewport->mapToScene(from).toPoint(), b = viewport->mapToScene(to).toPoint();
            QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, a);
            check(viewport->gizmoDragging() && viewport->gizmoOverlay()["axis"].toInt() == axis,
                  "creation handle hit test uses shared geometry");
            QTest::mouseMove(window, b, 40);
            check(!viewport->gizmoOverlay()["readout"].toString().isEmpty(),
                  "creation drag reports actual change");
            const auto beforeRelease = viewport->gizmoOverlay();
            const auto target = editor.renderCreation();
            bool steady = true;
            auto checkPosition = [&] {
                const auto current = viewport->gizmoOverlay();
                steady &= current["active"].toBool() && editor.renderCreation() == target;
                for (auto key : {"cx", "cy"})
                    steady &= std::abs(current[key].toDouble() - beforeRelease[key].toDouble()) < 1.;
            };
            const auto connection = QObject::connect(&editor, &Editor::placementChanged, &app, checkPosition);
            if (cancel)
                QTest::keyClick(window, Qt::Key_Escape);
            QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, b);
            QObject::disconnect(connection);
            if (!cancel && mode == 0) {
                checkPosition();
                check(steady && editor.world().creation == target,
                      "released translation stays at the preview position through publication");
            }
        };
        editor.setSelectedNode(volume.id);
        const auto baseline = editor.world().creation;
        const auto cachedGeneration = editor.world().generated;
        editor.beginCreationTransform();
        QElapsedTimer previewTimer;
        previewTimer.start();
        for (int step = 1; step <= 120; ++step)
            editor.previewCreationTransform({{"x", step * .1}});
        std::cout << "PCG 120 transform previews: " << previewTimer.elapsed() << " ms" << std::endl;
        check(previewTimer.elapsed() < 1500, "PCG gesture avoids synchronous generation on pointer updates");
        check(editor.world().generated == cachedGeneration, "drag retains cached generated geometry");
        editor.endCreationTransform(true);
        check(editor.world().creation == baseline, "preview cancel preserves original authority");
        gesture(0, 0, false);
        check(editor.world().creation.volumes.front().min.x() != baseline.volumes.front().min.x(),
              "PCG arrow translates bounds");
        write("undo", {});
        check(editor.world().creation == baseline, "PCG gesture is one undo");
        gesture(0, 3, true);
        check(editor.world().creation == baseline, "PCG center Esc restores bounds and generated data");
        gesture(2, 5, false, .25);
        auto size = editor.world().creation.volumes.front().max - editor.world().creation.volumes.front().min;
        check(size.x() > 96 && std::abs(size.x() - size.z()) < .01 && std::abs(size.y() - 60) < .01,
              "PCG plane scale is proportional and preserves other axis");
        capture("08-pcg-unified-gizmo");
        write("undo", {});
        viewport->setGizmoMode(1);
        check(viewport->gizmoOverlay()["active"].toBool() &&
                  viewport->gizmoOverlay()["axes"].toList().size() == 3,
              "PCG volume exposes rotation on three axes");
        editor.setSelectedNode(placedId);
        viewport->setGizmoMode(0);
        call("camera", {{"position", QJsonArray{52.5, 28.5, 19}}, {"yaw", 0}, {"pitch", 0}});
        settle();
        editor.setSelectedNode({});
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                          viewport->mapToScene({viewport->width() / 2, viewport->height() / 2}).toPoint());
        check(editor.selectedNode() == placedId, "clicking tree trunk selects the placed structure");
        editor.setSelectedNode(volume.id);
        const auto treePoint = viewport->mapToScene({viewport->width()/2, viewport->height()/2}).toPoint();
        QTest::mouseClick(window, Qt::LeftButton, Qt::ShiftModifier, treePoint);
        check(editor.selectedNodes() == QStringList{volume.id, placedId}, "Shift picks another instance");
        QTest::mouseClick(window, Qt::LeftButton, Qt::ShiftModifier, treePoint);
        check(editor.selectedNodes() == QStringList{volume.id}, "Shift removes only that instance");
        editor.setSelectedNode(placedId);
        call("camera", {{"position", QJsonArray{105, 100, 140}}, {"yaw", -36}, {"pitch", -27}});
        const auto worldX = direction(viewport->gizmoOverlay(), 0);
        viewport->setGizmoMode(2);
        const auto localZ = direction(viewport->gizmoOverlay(), 2);
        check(QPointF::dotProduct(worldX, localZ) < 0,
              "structure local scale follows clockwise quarter-turn yaw");
        gesture(2, 2, false);
        check(editor.world().creation.presets.front().scale.z() == 2 &&
                  editor.world().creation.presets.front().scale.x() == 1,
              "structure local Z handle changes integer Z scale only");
        write("undo", {});
        viewport->setGizmoMode(1);
        const auto rotation = viewport->gizmoOverlay()["axes"].toList();
        check(rotation.size() == 1 && rotation.front().toMap()["axis"].toInt() == 1 &&
                  rotation.front().toMap()["points"].toList().size() == 25,
              "structure exposes Y quarter arc only");
        const auto arc = rotation.front().toMap()["points"].toList();
        const auto arcStart = arc[2].toMap();
        auto arcPoint = viewport->mapToScene({arcStart["x"].toDouble(), arcStart["y"].toDouble()}).toPoint();
        QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, arcPoint);
        check(viewport->gizmoDragging(), "structure rotation arc captures pointer");
        for (int n = 4; n <= 22; n += 2) {
            auto point = arc[n].toMap();
            arcPoint = viewport->mapToScene({point["x"].toDouble(), point["y"].toDouble()}).toPoint();
            QTest::mouseMove(window, arcPoint, 12);
        }
        check(std::abs(editor.world().creation.presets.front().rotation.y() -
                       baseline.presets.front().rotation.y()) == 90,
              "shared rotation arc commits a supported structure quarter turn");
        const int actualYawDelta =
            int(editor.world().creation.presets.front().rotation.y() - baseline.presets.front().rotation.y());
        check(viewport->gizmoOverlay()["readout"].toString().contains(actualYawDelta < 0 ? "-90" : "+90"),
              "structure rotation readout agrees with actual clockwise yaw parameter");
        check(!viewport->gizmoOverlay()["sector"].toList().empty(),
              "structure shows shared rotation protractor");
        check(window->grabWindow().save(out + "/09-asset-unified-gizmo.png"),
              "capture structure rotation protractor");
        QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, arcPoint);
        write("undo", {});
        patch("presets", placedId, {{"scale", QJsonArray{-1, 1, 1}}});
        // The generation dialog returns focus after its close transition.
        QTest::qWait(200);
        window->requestActivate();
        check(QTest::qWaitForWindowActive(window), "mirror fixture ready for pointer input");
        viewport->forceActiveFocus();
        // The fixture root is x=52 in [-64,63]; move inward, not beyond the world.
        gesture(0, 0, false, -.35);
        check(editor.world().creation.presets.front().scale.x() == -1,
              "moving mirrored structure preserves mirror");
        write("undo", {});
        gesture(2, 0, false);
        check(editor.world().creation.presets.front().scale.x() == -2,
              "scaling mirrored local axis preserves sign");
        write("undo", {});
        write("undo", {});
        check(editor.world().creation == baseline, "creation gizmo regressions leave scene intact");
        viewport->setGizmoMode(0);
        write("creation", {{"action", "store_pcg_asset"}, {"id", volume.id}});
        auto project = out + "/creation-demo.wbench";
        check(editor.save(QUrl::fromLocalFile(project)), "save creation project");
        const auto mixedCells = editor.world().generated->cells;
        auto graphCount = editor.world().creation.graphs.size();
        write("creation", {{"action", "split_graph"}, {"id", graph.id}});
        check(editor.world().creation.graphs.size() == graphCount + 1 &&
                  editor.world().generated->cells == mixedCells,
              "split legacy graph preserves all generated voxels");
        write("undo", {});
        auto beforeOpen = editor.world().generated->cells;
        check(editor.open(QUrl::fromLocalFile(project)), "reopen creation project");
        settle();
        check(editor.world().generated->cells == beforeOpen, "save reopen identical authoritative voxels");
        check(editor.world().creation.pcgAssets.size() == 1,
              "PCG library survives project reopen without source file");
        call("camera", {{"position", QJsonArray{100, 400, 140}}, {"yaw", -35}, {"pitch", -60}});
        settle();
        check(editor.scene()->exactArea.isEmpty(), "high camera has no screen-centre precision island");
        capture("07-high-altitude");
        write("set_blocks", {{"blocks", QJsonArray{QJsonObject{{"position", QJsonArray{20, 250, 20}},
                                                               {"block", "minecraft:stone"}}}}});
        settle();
        call("camera", {{"position", QJsonArray{34, 253, 20}}, {"yaw", -90}, {"pitch", -10}});
        settle();
        check(editor.previewContains(20, 20), "approaching an elevated voxel horizontally enables exact detail");
        write("undo", {});
        settle();
        check(editor.scene()->exactArea.isEmpty(), "removing the elevated voxel releases precision at fixed altitude");
        call("camera", {{"position", QJsonArray{0, 30, 35}}, {"yaw", 0}, {"pitch", -20}});
        settle();
        check(!editor.scene()->exactArea.isEmpty(), "close camera restores exact detail");
        auto *list = qobject_cast<QQuickItem *>(window->findChild<QObject *>("sceneNodeList"));
        check(list, "outliner present");
        list->setProperty("contentY", 34.0);
        QMetaObject::invokeMethod(list, "flick", Q_ARG(qreal, 0), Q_ARG(qreal, -300));
        QTest::qWait(30);
        qreal contentY = list->property("contentY").toReal();
        int row = -1;
        check(QMetaObject::invokeMethod(list, "indexAt", Q_RETURN_ARG(int, row), Q_ARG(qreal, 60),
                                        Q_ARG(qreal, contentY + 17)) &&
                  row >= 0,
              "outliner click target comes from actual row geometry");
        QString expected = editor.sceneNodes().at(row).toMap()["id"].toString();
        auto point = list->mapToScene(QPointF(60, 17));
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, point.toPoint());
        check(editor.selectedNode() == expected, "click during inertia selects visible row immediately");
        if (editor.world().assets) {
            QString exportError;
            auto result = wb::exportMinecraft(editor.world(), out + "/Minecraft-creation");
            check(result.ok, "creation exports to Java 1.20.1");
        }
        const auto portableGraph = out + "/landscape.wbpcg";
        write("creation",
              {{"action", "file"}, {"operation", "save_graph"}, {"id", graph.id}, {"path", portableGraph}});
        // A second real stdio client cancels the synchronous command while its
        // worker runs. No direct call to cancelCreation substitutes for MCP.
        check(editor.createWorld(1024, 731, 24, 0, 8, true, 1024), "create cancellation workload");
        settle();
        check(editor.world().creation.assets.empty(), "new world starts with no scene assets");
        write("creation", {{"action", "file"}, {"operation", "load_graph"}, {"path", portableGraph}});
        check(editor.world().creation.assets.size() == 1 && editor.world().creation.graphs.size() == 1,
              "portable graph restores referenced assets in fresh project");
        write("creation", {{"action", "file"}, {"operation", "load_graph"}, {"path", portableGraph}});
        check(editor.world().creation.assets.size() == 1 && editor.world().creation.graphs.size() == 1,
              "repeat external graph import is idempotent");
        auto portableVolume = volume;
        portableVolume.id = "portable-volume";
        portableVolume.graphId = editor.world().creation.graphs.front().id;
        add("volumes", portableVolume.toJson());
        check(!editor.world().generated->scatterPoints.empty(),
              "portable graph remaps scatter asset IDs correctly");
        write("undo", {});
        wb::PcgGraph heavy;
        heavy.id = "cancel-graph";
        heavy.nodes = {
            {"noise", "noise", {{"octaves", 8}, {"scale", 20}}},
            {"surface", "output_surface", {{"block", "minecraft:stone"}, {"depth", 1}, {"threshold", 0}}}};
        heavy.connections = {{"noise", "value", "surface", "value"}};
        add("graphs", heavy.toJson());
        QProcess second;
        second.start(config["command"].toString(), bridgeArgs);
        check(second.waitForStarted(5000), "second MCP client starts");
        second.write(
            "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"2025-"
            "06-18\",\"capabilities\":{},\"clientInfo\":{\"name\":\"cancel-test\",\"version\":\"1\"}}}\n");
        QByteArray secondOutput;
        check(QTest::qWaitFor(
                  [&] {
                      secondOutput += second.readAllStandardOutput();
                      return secondOutput.contains('\n');
                  },
                  5000),
              "second MCP initialized");
        secondOutput.clear();
        second.write("{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}\n");
        bool cancelSent = false;
        auto cancelConnection = QObject::connect(&editor, &Editor::changed, &app, [&] {
            if (editor.creationBusy() && !cancelSent) {
                cancelSent = true;
                second.write(
                    "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/"
                    "call\",\"params\":{\"name\":\"creation\",\"arguments\":{\"action\":\"cancel\"}}}\n");
            }
        });
        wb::PcgVolume workload;
        workload.id = "cancel-volume";
        workload.graphId = heavy.id;
        workload.min = {-500, 0, -500};
        workload.max = {500, 80, 500};
        const auto beforeCancel = editor.world().creation;
        const auto cancelRevision = editor.revision();
        auto cancelled =
            request("tools/call",
                    {{"name", "creation"},
                     {"arguments",
                      QJsonObject{{"action", "edit"},
                                  {"operation", "add"},
                                  {"data", QJsonObject{{"kind", "volumes"}, {"changes", workload.toJson()}}},
                                  {"expected_revision", double(cancelRevision)}}}});
        QObject::disconnect(cancelConnection);
        check(cancelSent && cancelled["isError"].toBool() && editor.revision() == cancelRevision &&
                  editor.world().creation == beforeCancel,
              "MCP cancel keeps authoritative revision and scene unchanged");
        lastFailure.clear();
        if (auto *dialog = window->findChild<QObject *>("errorDialog")) {
            QMetaObject::invokeMethod(dialog, "close");
            check(QTest::qWaitFor([&] {
                      return !dialog->property("visible").toBool() && !QGuiApplication::modalWindow();
                  }, 5000),
                  "native cancellation dialog finishes closing before later pointer input");
        }
        check(QTest::qWaitFor(
                  [&] {
                      secondOutput += second.readAllStandardOutput();
                      return secondOutput.contains('\n');
                  },
                  5000),
              "MCP cancellation acknowledgment received");
        second.closeWriteChannel();
        check(second.waitForFinished(5000), "second bridge closes");
        if (!source.isEmpty()) {
            const QString copy = out + "/large-project-copy.wbench";
            check(QFile::copy(source, copy), "copy user project without overwriting original");
            check(editor.open(QUrl::fromLocalFile(copy)), "open user large project copy");
            settle();
            if (!editor.world().heights.instances.empty()) {
                const auto terrainId = editor.world().heights.instances.front().id;
                openCard(terrainId);
                auto *terrainView = window->findChild<Viewport *>("terrainAssetViewport");
                check(terrainView && QTest::qWaitFor(
                                         [&] {
                                             return !inspector->meshBusy() &&
                                                    inspector->scene()->vertices > 0 &&
                                                    inspector->world().heights.instances.size() == 1;
                                         },
                                         30000),
                      "legacy heightmap renders independent relief");
                check(inspector->scene()->vertices <= 129 * 129, "heightmap inspector sampling budget");
                QTest::qWait(250);
                check(window->grabWindow().save(out + "/BH-heightmap.png"), "capture terrain editor");
                scene();
            }
            write("creation", {{"action", "import_asset"}, {"path", treePath}});
            const auto largeTree = editor.world().creation.assets.back().id;
            auto largeGraph = graph;
            largeGraph.id = "large-graph";
            largeGraph.nodes.back().parameters["assetId"] = largeTree;
            add("graphs", largeGraph.toJson());
            auto localVolume = volume;
            localVolume.id = "large-volume";
            localVolume.graphId = largeGraph.id;
            int dryX = 0, dryZ = 0, dryHeight = editor.world().seaLevel;
            double best = -1e9;
            const auto &largeWorld = editor.world();
            for (int z = largeWorld.originZ + 128; z < largeWorld.originZ + largeWorld.depth - 128; z += 64)
                for (int x = largeWorld.originX + 128; x < largeWorld.originX + largeWorld.width - 128;
                     x += 64) {
                    const int h = largeWorld.height(x, z);
                    if (h <= largeWorld.seaLevel + 8 || h > 270)
                        continue;
                    double slope = std::abs(largeWorld.height(x + 32, z) - largeWorld.height(x - 32, z)) +
                                   std::abs(largeWorld.height(x, z + 32) - largeWorld.height(x, z - 32));
                    double score = h - slope * 2;
                    if (score > best) {
                        best = score;
                        dryX = x;
                        dryZ = z;
                        dryHeight = h;
                    }
                }
            localVolume.min = {float(dryX - 64), -63, float(dryZ - 64)};
            localVolume.max = {float(dryX + 64), 320, float(dryZ + 64)};
            add("volumes", localVolume.toJson());
            settle();
            check(!editor.world().generated->scatterPoints.empty(),
                  "large project dryland scatter generated");
            call("camera", {{"position", QJsonArray{dryX + 150, dryHeight + 140, dryZ + 220}},
                            {"yaw", -35},
                            {"pitch", -30}});
            capture("08-large-project-pcg");
            check(editor.save(QUrl::fromLocalFile(copy)), "save modified copy");
            auto resultBefore = editor.world().generated->cells;
            check(editor.open(QUrl::fromLocalFile(copy)), "reopen modified large project");
            settle();
            check(resultBefore == editor.world().generated->cells, "large project creation is reproducible");
            check(digest(source) == sourceHash, "user original SHA256 unchanged");
        }
        if (!skyFile.isEmpty()) {
            check(editor.open(QUrl::fromLocalFile(project)), "open example for real HDR sky verification");
            settle();
            editor.setSelectedNode("environment-sky");
            auto *skyDialog = window->findChild<QObject *>("skyFileDialog");
            check(skyDialog, "actual sky file dialog exists");
            skyDialog->setProperty("selectedFile", QUrl::fromLocalFile(skyFile));
            check(QMetaObject::invokeMethod(skyDialog, "accepted"),
                  "trigger real QML file selection handler");
            check(editor.world().environment.skyTexturePath == skyFile,
                  "file URL becomes a valid local HDR path");
            write(
                "environment",
                {{"changes",
                  QJsonObject{{"enabled", true}, {"sky", true}, {"clouds", false}, {"atmosphere", false}}}});
            call("camera", {{"position", QJsonArray{90, 70, 115}}, {"yaw", -35}, {"pitch", -15}});
            capture("09-hdr-sky");
        }
        window->resize(1100, 680);
        check(window->property("inScene").toBool() && window->property("openAssetCount").toInt() == 0,
              "project replacement clears prior asset tabs");
        write("creation", {{"action", "new_graph"}, {"name", "苔石地表"}, {"surface_material", true}});
        const QString material = editor.world().creation.graphs.back().id;
        openCard(material);
        check(panel->property("kind") == "material" && window->findChild<QQuickItem *>("pcgGraphEditor"),
              "new surface material is a directly editable library asset");
        write("undo", {});
        check(window->property("inScene").toBool() && window->property("openAssetCount").toInt() == 0,
              "undoing creation closes a deleted asset tab");
        write("redo", {});
        openCard(material);
        QMetaObject::invokeMethod(window, "closeTab", Q_ARG(QVariant, material));
        if (!editor.world().heights.instances.empty()) {
            const auto terrain = editor.world().heights.instances.front().id;
            openCard(terrain);
            check(panel->property("kind") == "terrain" && editor.selectedNode() == terrain &&
                      editor.terrainDetails()["id"] == terrain,
                  "terrain tab targets the chosen heightmap");
            QMetaObject::invokeMethod(window, "closeTab", Q_ARG(QVariant, terrain));
        }
        shelf->setProperty("expanded", false);
        editor.setTool(0);
        QTest::qWait(150);
        check(viewport->width() >= 400 && viewport->height() >= 250,
              "minimum window leaves a usable scene viewport with brush and inspector");
        check(window->grabWindow().save(out + "/10-compact-scene.png"), "compact scene capture");
        int page = 0;
        for (const auto &id : {editor.world().creation.graphs.front().id,
                               editor.world().creation.assets.front().id}) {
            ++page;
            QMetaObject::invokeMethod(window, "openAsset", Q_ARG(QVariant, id));
            QTest::qWait(100);
            auto *creationItem = qobject_cast<QQuickItem *>(panel);
            check(creationItem->width() >= 1000 && creationItem->height() >= 450,
                  "creation tabs use full available workspace at minimum window size");
            check(window->grabWindow().save(out + "/10-compact-" + QString::number(page) + ".png"),
                  "compact creation workspace capture");
        }
        scene();
        QFile transcriptFile(out + "/mcp-transcript.json");
        check(transcriptFile.open(QIODevice::WriteOnly), "transcript writable");
        transcriptFile.write(QJsonDocument(transcript).toJson());
        bridge.closeWriteChannel();
        check(bridge.waitForFinished(5000), "bridge clean shutdown");
        std::cout << "Creation UI tests passed: " << checks << "; output=" << out.toStdString() << std::endl;
        return 0;
    } catch (const std::exception &error) {
        std::cerr << "FAIL after " << checks << ": " << error.what() << std::endl;
        return 1;
    }
}
