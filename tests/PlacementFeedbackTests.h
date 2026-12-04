#pragma once

static void runPlacementFeedbackChecks(Editor &editor, QQuickWindow *window) {
    QTemporaryDir files;
    auto settle=[&] {check(QTest::qWaitFor([&]{return !editor.meshBusy()&&!editor.assetBusy();},60000),"feedback scene settles");QTest::qWait(100);};
    settle(); check(editor.createWorld(128,42,10,0,-60,true),"terrain drop world"); settle();
    QImage height(16,16,QImage::Format_Grayscale16); height.fill(Qt::white);
    const auto png=files.filePath("terrain.png"); check(height.save(png),"terrain source fixture");
    check(editor.createAssetFolder("Terrain"),"terrain library folder");
    check(editor.importLibraryDrop({QUrl::fromLocalFile(png)},"Terrain"),"import terrain library source"); settle();
    const auto sourceId=editor.libraryAssets().front().toMap()["id"].toString();
    check(editor.worldInfo()["terrain_instances"].toArray().isEmpty() && editor.world().height(0, 0) == 10,
          "single PNG imported to library does not create a scene instance");
    const auto library=editor.libraryAssets();
    auto *viewport=window->findChild<Viewport *>("voxelViewport"); check(viewport,"feedback viewport");
    viewport->setRawInput(false);editor.setTool(-1);
    viewport->applyCamera({{"position",QJsonArray{0,100,95}},{"yaw",0},{"pitch",-43}});
    std::function<QQuickItem *(QQuickItem *,const QString &)> find=[&](QQuickItem *p,const QString &name)->QQuickItem *{
        if(p->objectName()==name)return p;for(auto *c:p->childItems())if(auto *r=find(c,name))return r;return nullptr;};
    auto *toggle=find(window->contentItem(),"assetShelfToggle");check(toggle,"library toggle");
    QTest::mouseClick(window,Qt::LeftButton,Qt::NoModifier,toggle->mapToScene({toggle->width()/2,toggle->height()/2}).toPoint());settle();
    auto *folderCard=find(window->contentItem(),"libraryCard-folder:Terrain");
    check(folderCard&&folderCard->isVisible(),"terrain folder visible at library root");
    QTest::mouseDClick(window,Qt::LeftButton,Qt::NoModifier,folderCard->mapToScene({folderCard->width()/2,folderCard->height()/2}).toPoint());settle();
    editor.setMcpEnabled(true); StabilityBridge bridge(editor);
    bool stableLibrary=true;
    for(int repeat=0;repeat<2;++repeat){
        auto *card=find(window->contentItem(),"libraryCard-"+sourceId);check(card&&card->isVisible(),"terrain card visible");
        const auto from=card->mapToScene({card->width()/2,card->height()/2}).toPoint();
        const auto to=viewport->mapToScene({viewport->width()*.55,viewport->height()*.55}).toPoint();
        const auto count=editor.world().heights.instances.size(), revision=editor.revision();
        QTest::mousePress(window,Qt::LeftButton,Qt::NoModifier,from);
        QTest::mouseMove(window,from+QPoint(15,-15),30);QTest::mouseMove(window,to,80);QTest::qWait(80);
        check(editor.world().heights.instances.size()==count,"held terrain drag does not commit");
        QTest::mouseRelease(window,Qt::LeftButton,Qt::NoModifier,to);settle();
        check(editor.world().heights.instances.size()==count+1&&editor.revision()==revision+1,"terrain drag places one scene instance");
        stableLibrary &= editor.libraryAssets()==library;
        bridge.call("undo",{{"expected_revision",double(editor.revision())}});settle();
        check(editor.world().heights.instances.size()==count,"MCP undo removes one placement");
        bridge.call("redo",{{"expected_revision",double(editor.revision())}});settle();
        stableLibrary &= editor.libraryAssets()==library;
    }
    std::cout<<"Terrain library before="<<library.size()<<" after="<<editor.libraryAssets().size()<<std::endl;
    const auto project=QUrl::fromLocalFile(files.filePath("roundtrip.wbench"));
    check(editor.save(project)&&editor.open(project),"terrain copies save and reopen");settle();
    stableLibrary &= editor.libraryAssets().size()==library.size();
    check(editor.world().heights.instances.size()==2 && editor.worldInfo()["terrain_instances"].toArray().size()==2,
          "roundtrip embeds only the two placed scene instances");
    editor.setSelectedNode(editor.world().heights.instances.front().id);editor.removeTerrain();settle();
    check(editor.libraryAssets().size()==1 && editor.world().heights.instances.size()==1,
          "deleting scene copy retains shared library source");
    const auto fallback=editor.libraryAssets().front().toMap()["id"].toString();
    check(editor.libraryAssets().front().toMap()["folder"]=="Terrain","surviving library card retains folder");
    bridge.call("creation",{{"action","place_asset"},{"asset_id",fallback},{"x",20},{"y",0},{"z",20},{"expected_revision",double(editor.revision())}});settle();
    check(editor.libraryAssets().size()==1 && editor.world().heights.instances.size()==2,
          "placing from surviving representative creates no library duplicate");

    wb::WorldOptions options;options.width=options.depth=512;options.flat=true;options.baseHeight=10;options.seaLevel=-60;auto world=wb::World::create(options);
    wb::StructureAsset asset;asset.id="open-probe";asset.name="open-probe";asset.category="open";
    asset.width=asset.depth=4;asset.height=16;
    for(int y=0;y<16;++y)for(int x=0;x<4;++x)for(int z=0;z<4;++z)asset.blocks.push_back({x,y,z,"minecraft:stone"});
    world.creation.assets.push_back(asset);
    wb::PcgGraph graph;graph.id="forest";graph.name="forest";
    graph.nodes={{"out","output_scatter",{{"assetId",asset.id},{"spacing",8},{"density",1}}}};
    world.creation.graphs.push_back(graph);
    wb::PcgVolume volume;volume.id="forest-range";volume.name="forest-range";volume.graphId=graph.id;
    volume.min={-240,0,-240};volume.max={240,100,240};world.creation.volumes.push_back(volume);
    wb::AssetPreset preset;preset.id="manual";preset.name="manual";preset.assetId=asset.id;preset.position={0,120,0};
    world.creation.presets.push_back(preset);
    QString error;check(world.rebuildCreation(error),"performance forest fixture");
    const auto benchmark=files.filePath("benchmark.wbench");check(wb::saveProject(benchmark,world,error)&&editor.open(QUrl::fromLocalFile(benchmark)),"open performance fixture");settle();
    bool reused=true;
    for(const auto scale: {QVariantList{2,2,2},QVariantList{1,1,1},QVariantList{-2,2,2},QVariantList{8,8,8}}){
        const auto prefix=editor.world().generated->procedural;const auto before=editor.world().creation;
        check(editor.beginCreationParameterEdit(),"begin scale gesture");
        check(editor.previewCreationParameter("patch",{{"kind","presets"},{"id",preset.id},{"changes",QVariantMap{{"scale",scale}}}}),"preview scale");
        QElapsedTimer timer;timer.start();editor.endCreationParameterEdit();
        const double commitMs=timer.nsecsElapsed()/1e6;settle();
        reused &= editor.world().generated->procedural==prefix;
        auto oracle=editor.world();timer.restart();check(oracle.rebuildCreation(error),"full-generation oracle");const double fullMs=timer.nsecsElapsed()/1e6;
        check(oracle.generated->cells==editor.world().generated->cells && oracle.generated->objectCells==editor.world().generated->objectCells &&
              oracle.generated->blockEntities==editor.world().generated->blockEntities && oracle.generated->scatterPoints==editor.world().generated->scatterPoints,
              "optimized scale equals independent full rebuild");
        std::cout<<"Scale "<<scale[0].toInt()<<" commit_ms="<<commitMs<<" generation_ms="<<editor.lastPlacementGenerationMs()<<" full_ms="<<fullMs<<" reused="<<(prefix==editor.world().generated->procedural)<<std::endl;
        bridge.call("undo",{{"expected_revision",double(editor.revision())}});settle();
        check(editor.world().creation==before,"scale is one MCP undo");
        bridge.call("redo",{{"expected_revision",double(editor.revision())}});settle();
        reused &= editor.world().generated->procedural==prefix;
    }
    const auto beforeRotation=editor.world().generated->procedural;
    bridge.call("creation",{{"action","edit"},{"operation","patch"},{"data",QJsonObject{{"kind","presets"},{"id",preset.id},{"changes",QJsonObject{{"rotation",QJsonArray{0,90,0}}}}}},{"expected_revision",double(editor.revision())}});settle();
    auto oracle=editor.world();check(oracle.rebuildCreation(error),"rotation oracle");
    check(editor.world().generated->procedural==beforeRotation && oracle.generated->cells==editor.world().generated->cells,
          "rotation rebuilds transformed stamp while retaining unaffected scatter");
    editor.setMcpEnabled(false);
    check(stableLibrary,"placing terrain must not add library cards, including redo and reopen");
    check(reused,"isolated open-instance scaling must reuse unaffected procedural result");
}
