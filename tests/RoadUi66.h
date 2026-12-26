// Exercise the actual tool rail, scene drop targets and connection overlays.
// This fixture runs inside UiTests so it uses the production QML application.
auto named=[&](const QString &name){return visualItem(win->contentItem(),name);};
auto waitRoad=[&]{
    check(QTest::qWaitFor([&]{return !editor.assetBusy() && !editor.meshBusy();},30000),"road scene ready");
    QTest::qWait(170);
};
auto requireControl=[&](const QString &name){
    auto *item=named(name);
    if(!item || !item->isVisible()) std::cerr<<"missing "<<name.toStdString()<<std::endl;
    check(item && item->isVisible(),"road control visible");
    return item;
};
auto center=[](QQuickItem *item){return item->mapToScene(item->boundingRect().center()).toPoint();};
auto click=[&](const QString &name){
    QTest::mouseClick(win,Qt::LeftButton,Qt::NoModifier,center(requireControl(name)));
    waitRoad();
};
auto drag=[&](QPoint a,QPoint b) {
    QTest::mousePress(win,Qt::LeftButton,Qt::NoModifier,a);
    QTest::mouseMove(win,a+QPoint(13,0),35);
    QTest::mouseMove(win,b,55);
    QTest::mouseRelease(win,Qt::LeftButton,Qt::NoModifier,b);
    waitRoad();
};
check(editor.createWorld(128,42,12,0,-60,true),"flat road fixture");
check(v->instanceIconOptions() & Viewport::RoadIcons, "pre.65 icon filters gain road visibility");
win->resize(1660,950);
win->setProperty("projectHubOpen",false);
editor.setTool(-1);
v->setShowInstanceIcons(true);
v->applyCamera({{"position",QJsonArray{0,78,68}},{"yaw",0.},{"pitch",-47.}});
waitRoad();
for (const auto &id:QStringList{"granite", "stone"}) {
    wb::StructureAsset a;
    a.id=a.name=id;
    a.width=a.height=a.depth=1;
    a.category="open";
    a.blocks.push_back({0,0,0,"minecraft:"+id});
    check(editor.creationEdit("add",{{"kind","assets"},{"changes",a.toJson().toVariantMap()}}),
          "create structure for weighted road references");
    waitRoad();
}
click("tool_road");
check(editor.placementAsset()=="@road","open roads");
auto point=[&](double x,double y){return v->mapToScene({v->width()*x,v->height()*y}).toPoint();};
drag(center(requireControl("roadPlacement_road")),point(.32,.45));
check(editor.world().creation.roadNodes.size()==1,"drop road node");
const auto first=editor.selectedNode();
drag(center(requireControl("roadPlacement_road")),point(.65,.6));
check(editor.world().creation.roadNodes.size()==2,"drop another node");
const auto second=editor.selectedNode();
auto socket=[&](const QString &id){return center(requireControl("roadSocket_"+id));};
drag(socket(first),socket(second));
const auto &state=editor.world().creation;
check(state.roadEdges.size()==1 && !state.roadNodes[0].network.isEmpty() &&
      state.roadNodes[0].network==state.roadNodes[1].network,"link creates a road network");
const auto parent="road-network:"+state.roadNodes[0].network;
const auto edge=state.roadEdges[0].id;
check(v->networkSnapshot()["links"].toList().size()==1 &&
      editor.world().generated && editor.world().generated->roadLines.value(edge).size()>2,
      "viewport projects generated road guide");
click("selectRoadNetwork");
check(editor.selectedNode()==parent && editor.creationDetails()["count"].toInt()==2,"parent selectable");
click("addRoadAsset");
check(state.roadNodes[0].common.assets.size()==1 && named("roadAsset0"),"structure reference added");
editor.setSelectedLibraryAsset("stone");
waitRoad();
click("roadAsset0UseSelected");
check(state.roadNodes[0].common.assets[0].assetId=="stone" &&
      state.roadNodes[1].common.assets[0].assetId=="stone" &&
      !editor.world().generated->roadSamples.value(edge).empty(),"apply browser selection and sample structures");
click("addRoadAsset");
editor.setSelectedLibraryAsset("granite");
waitRoad();
click("roadAsset1UseSelected");
check(state.roadNodes[0].common.assets.size()==2 && state.roadNodes[0].common.assets[1].assetId=="granite" &&
      state.roadNodes[0].common.assets[0].assetId=="stone","second structure leaves the first unchanged");
auto settings=[&](QString id,QVariantMap changes){
    check(editor.creationEdit("roadSettings",{{"id",id},{"changes",changes}}),"apply road settings");
    waitRoad();
};
check(state.roadNodes[0].common.blend=="intersect" && state.roadNodes[0].common.widthOverflow==4,
      "new roads use intersection and shoulders");
settings(parent,{{"widthOverflow",7},{"density",.25},{"bend",14},{"seed",37},{"blend","difference"}});
check(state.roadNodes[0].common==state.roadNodes[1].common &&
      state.roadNodes[1].style().density==.25 && state.roadNodes[0].style().blend=="difference",
      "road controls apply to both endpoints");
editor.setSelectedNode(first);
waitRoad();
click("roadIndividual");
check(state.roadNodes[0].individual && state.roadNodes[0].style().seed==37,"individual inherits settings");
settings(first,{{"widthOverflow",1},{"density",.5},{"blend","normal"}});
settings(parent,{{"density",.125}});
check(state.roadNodes[0].style().density==.5 && state.roadNodes[1].style().density==.125 && state.roadNodes[0].style().widthOverflow==1 && state.roadNodes[1].style().widthOverflow==7,
      "individual and shared settings coexist");
editor.beginCreationTransform();
editor.previewCreationTransform({{"y",3}});
editor.endCreationTransform();
check(editor.canResumeNetworkDrag() && !editor.paintBlocked(), "continue immediately after release");
editor.beginCreationTransform();
editor.previewCreationTransform({{"x",2}});
editor.endCreationTransform(true);
waitRoad();
check(!state.roadNodes[0].followTerrain && wb::roadLevel(editor.world(),state.roadNodes[0])==15,
      "road move supports Y");
editor.undo();
waitRoad();
check(state.roadNodes[0].followTerrain,"undo road elevation");
{
    const auto original=state;
    const auto generated=editor.world().generated;
    const QVector3D delta(3,0,-2);
    check(editor.selectSceneNodes({first,parent}) && editor.canMoveInstanceGroup() &&
          editor.instanceMoveIds()==QSet<QString>{first,second},"network and child resolve to two unique road nodes");
    const auto revision=editor.revision();
    for(bool cancel : {true,false}) {
        check(editor.beginInstanceGroupMove(),"begin road parent and child drag");
        editor.previewInstanceGroupMove(delta);
        check(state==original && editor.world().generated==generated && editor.revision()==revision,
              "road group preview leaves the live network unchanged");
        editor.endInstanceGroupMove(cancel);
        waitRoad();
        if(cancel) {
            check(state==original && editor.world().generated==generated && editor.revision()==revision &&
                  !editor.commandBusy(),"cancel leaves no pending network edit");
            continue;
        }
        auto expected=original;
        for(auto &node : expected.roadNodes) node.position+=delta;
        check(state==expected && editor.revision()==revision+1 &&
              editor.world().generated->roadLines.value(edge).size()>2,
              "parent and child translate each endpoint once and preserve the road");
        editor.undo();
        waitRoad();
        check(state==original,"one undo restores parent and individually selected endpoint");
    }
    editor.setSelectedNode(first);
}
check(editor.creationEdit("splitRoad",{{"id",edge},{"ratio",.5}}),"insert bend");
waitRoad();
check(state.roadNodes.size()==3 && state.roadEdges.size()==2,"split preserves connectivity");
editor.undo();
waitRoad();
check(editor.creationEdit("remove",{{"kind","roadEdges"},{"id",edge}}),"disconnect");
waitRoad();
check(state.roadNodes[0].network.isEmpty() && state.roadNodes[1].network.isEmpty() &&
      state.roadNodes[0].style().density==.5,"isolated nodes preserve settings");
editor.undo();
waitRoad();
drag(socket(second),point(.44,.7));
check(state.roadNodes.size()==3 && state.roadEdges.size()==2 &&
      state.roadNodes[2].network==state.roadNodes[0].network,"socket extends to ground");
editor.setNodeVisible(parent,false);
waitRoad();
check(std::none_of(state.roadNodes.begin(),state.roadNodes.end(),[](const auto &n){return n.enabled;}),
      "toggle entire network");
editor.undo();
waitRoad();
editor.setSelectedNode(parent);
editor.deleteSceneNode();
waitRoad();
check(state.roadNodes.empty() && state.roadEdges.empty(),"delete road network");
editor.undo();
waitRoad();
check(state.roadNodes.size()==3 && state.roadEdges.size()==2,"undo entire network deletion");
{
    const auto original=editor.world().generated;
    const auto scene=editor.scene()->revision;
    auto *builder=editor.structureEditor();
    const auto unrelated=builder->create("unreferenced structure","open");
    check(!unrelated.isEmpty() && builder->command("shape", {{"size",QVariantList{2,1,2}}}) &&
          builder->save(), "save unrelated structure with live road");
    waitRoad();
    check(editor.world().generated==original && editor.scene()->revision==scene,
          "unrelated structure does not regenerate a live network");
    check(builder->open("stone") && builder->command("shape", {{"size",QVariantList{2,1,2}},
          {"position",QVariantList{1,0,0}}}) && builder->save(), "save live road source");
    waitRoad();
    check(editor.world().generated!=original && !editor.world().generated->roadSamples.isEmpty(),
          "save active template refreshes generation");
}
click("tool_water");
check(editor.placementAsset()=="@water" && v->networkSnapshot()["nodes"].toList().isEmpty(),
      "water tool does not expose road connectors");
std::cout<<"PASS structure road UI "<<checks<<std::endl;
return 0;
