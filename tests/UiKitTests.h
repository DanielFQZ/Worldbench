#pragma once

// Called by the dedicated --ui-kit entry point. The consumer has no editor
// context or qrc:/ relative imports, so the module must work on its own.
static void checkUiKit(QQuickWindow *win, Editor &editor) {
    {
        QStringList warnings;
        QQmlEngine consumer;
        consumer.addImportPath(QString::fromUtf8(WORLDBENCH_QML_DIR));
        QObject::connect(&consumer, &QQmlEngine::warnings, [&warnings](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings.append(error.toString());
        });
        QQmlComponent component(&consumer);
        component.setData(R"(
            import QtQuick
            import Worldbench.UI 1.0 as WB

            WB.WorkbenchWindow {
                width: 256; height: 400
                property int forgotten: 0
                property int trashed: 0
                WB.NodeGlyph {
                    objectName: "standaloneMappingGlyph"
                    kind: "color_blocks"
                    ink: WB.Theme.accent
                }
                WB.PaletteSourceBar {
                    width: 168
                    objectName: "paletteSourceBar"
                    sources: [{name:"Ridge",id:"ridge",uses:2}]
                    onBindRequested: id=>mappingId=id
                }
                WB.MappingToolbar {
                    id: mappingBar
                    objectName: "standaloneMappingToolbar"
                    width: 342
                    count: samplePalette.entries.length
                    mapped: sampleGrid.mappedCount
                    sources: [{id:"hill",name:"Hill",kind:"terrain"}]
                }
                WB.MappingSamples {
                    id: sampleGrid
                    objectName: "standaloneSamples"
                    property string indices: order.join(",")
                    arrangement: mappingBar.arrangement
                    filterMode: mappingBar.filterMode
                    width: 250
                    height: 162
                    rows: samplePalette.entries
                    current: samplePalette.current
                    toneFor: block=>"#909080"
                    onPicked: index=>samplePalette.selected=index
                }
                WB.MappingOptions {
                    objectName: "mappingOptions"
                    width: 185
                    property string eventKey
                    onEdited: (key,value)=>eventKey=key+"="+value
                }
                WB.BlockPaletteEditor {
                    id: samplePalette
                    objectName: "standaloneBlockPalette"
                    property int memberCount: members.length
                    property bool manual: !entry.autoMapped
                    property string selectedBlock: entry.block || ""
                    property int selectedColor: entry.color ?? -1
                    groups: ({
                        5: [{block:"minecraft:stone"},{block:"minecraft:grass_block"}],
                        9: [{block:"minecraft:mossy_cobblestone"},{block:"minecraft:grass_block"}]
                    })
                    width: 195
                    outputBlocks: [{block:"minecraft:stone"},{block:"minecraft:grass_block"}]
                    landformAware: true
                    onEdited: function(groupId,candidates,ruleId,inherited,legacy) {
                        samplePalette.inheritedRule=inherited
                        samplePalette.legacyNatural=legacy
                        samplePalette.rule=ruleId
                        samplePalette.custom=candidates
                        samplePalette.group=groupId
                    }
                }
                WB.MappingPresetBar {
                    objectName: "standaloneMapping"
                    width: 218
                    currentId: "m"
                    entries: [{id:"m",name:"Cliff"}]
                    property string result
                    onSaveRequested: name => result=name
                    onApplyRequested: graphId => result=graphId
                }
                WB.SurfaceLayerBar {
                    objectName:"standaloneSurface"
                    width:218
                    layerData: ({scope:"terrain",strength:.65,priority:7})
                    property string lastAction
                    onApply: function(preset,scope) {lastAction=preset+"/"+scope}
                }
                WB.AssetLinkBar {
                    objectName:"linkControls";width:240
                    status:"conflict";sourceName:"Mountains"
                    property string operation
                    onRequested: function(action) { operation=action }
                }
                WB.TerrainTileBar {
                    objectName: "standaloneTiles"
                    width: 196
                    property string choice
                    onLayoutRequested: function(columns, rows) {choice = columns + "/" + rows}
                }
                WB.TerrainScaleBar {
                    id: scaleBar
                    objectName: "standaloneScale"
                    width: parent.width
                    property string lastEdit: ""
                    property int buildCount: 0
                    terrain: ({width: 512, depth: 256, low: -24, high: 123, sampleX: -125, sampleZ: 0,
                               previewEdge: 145, buildEdge: 1025, buildWidth: 1025, buildDepth: 513,
                               spacingX: .5, spacingZ: .5, rise: 147})
                    onEditRequested: function(key, nextValue) { lastEdit = key + "=" + nextValue }
                    onBuildRequested: buildCount++
                }
                WB.OctaveBands {
                    objectName: "standaloneOctaves"
                    width: 184
                    styles: ["A", "B"]
                    bands: []
                    onEditRequested: updated => bands = updated
                }
                WB.TerrainRamp {
                    width: 204
                    objectName: "standaloneRamp"
                    stops: [[0,0],[1,0xffffff]]
                    property int count: stops.length
                    onEditRequested: updated => stops = updated
                }
                WB.TerrainLayerActions {
                    width: 204
                    objectName: "standaloneLayers"
                    removable: true; canLower: true
                    property int offset: 0
                    onMoveRequested: step => offset = step
                }
                WB.TerrainPalette {
                    objectName: "standalonePalette"
                    width: 204
                    targetId: "first"
                    colors: ({colorA: 0x001122, colorB: 0, colorC: 0xabcdef})
                    property string lastEdit: ""
                    onEditRequested: function(key, rgb) { lastEdit = key + "=" + rgb }
                }
                WB.RecentFileActions {
                    id: actions
                    objectName: "recentActions"
                    anchors.bottom: parent.bottom
                    available: false
                    onForgetRequested: forgotten++
                    onTrashRequested: trashed++
                }
                property bool graphCapacity: WB.GraphLimits.terrainFits(128,384) && !WB.GraphLimits.terrainFits(129,384) && !WB.GraphLimits.terrainFits(128,385)
                property real graphZoom: .20
                property bool showOutline: true
                property bool labelsShown: node.showLabel && group.showLabel
                property bool overview: !node.showLabel && !group.showLabel
                property bool valid: heading.height === WB.Theme.headingHeight + 1 &&
                    Qt.colorEqual(badge.contentItem.color, WB.Theme.warning) &&
                    !hint.enabled && hint.x > hint.anchorPoint.x && hint.x + hint.width <= 256 &&
                    spin.implicitHeight === WB.Theme.controlHeight &&
                    outline.implicitHeight === WB.Theme.controlHeight && outline.checked &&
                    card.implicitHeight === WB.Theme.placementHeight &&
                    row.implicitHeight === WB.Theme.outlinerHeight && node.buildLight.buildState === "built" && group.description === notes.text &&
                    node.label.x > node.buildLight.x + node.buildLight.width &&
                    node.label.width < node.label.implicitWidth &&
                    node.label.parent.width * node.label.parent.scale <= node.footprintWidth + .01 &&
                    light.buildState === "pending" && spin.value === 24 && WB.Arithmetic.calculate("(32+4)/3") === 12
                WB.GraphPortHint {
                    id: hint
                    portKey: "test"
                    text: "An unusually long port label near the left edge"
                    anchorPoint: Qt.point(4, 100)
                }
                WB.ToolHeading {
                    id: heading
                    width: parent.width
                    glyph: "markers"; title: "Test"; hint: "Help"
                    actions: [WB.WorkbenchIconButton { glyph: "trash"; hint: "Delete" }]
                }
                Column {
                    anchors.top: heading.bottom
                    WB.PlacementCard {
                        id: card
                        title: "Place"; hint: "Drag"; glyph: "marker_spawn"
                        dropTarget: parent
                    }
                    WB.WorkbenchSpinBox {
                        id: spin; objectName: "spin"; value: WB.Arithmetic.calculate("3*8")
                        property int lastEdit: 0
                        onValueEdited: function(nextValue, preview) { lastEdit = preview ? -nextValue : nextValue }
                    }
                    WB.OutlinerRow { id: row; text: "Terrain"; glyph: "terrain"; width: 240 }
                    WB.WorkbenchTextField {}
                    WB.WorkbenchTextArea { id: notes; text: "Line one\nLine two" }
                    WB.GraphGroupFrame {
                        id: group; title: "Sources"; description: notes.text
                        zoom: graphZoom
                        WB.GraphNodeBlock {
                            id: node; title: "Long procedural terrain erosion pass"; buildState: "built"
                            objectName: "multiPort"; nodeKind: "snow_world_v1"; inputCount: 2; outputCount: WB.GraphPorts.visible(["value","dx","dz","mask"],false,["dx","mask"]).length; zoom: graphZoom
                        }
                        WB.NodeBuildLight { id: light }
                    }
                    WB.WorkbenchComboBox { model: ["a","b"] }
                    WB.WorkbenchButton { id: badge; text: "Status"; warning: true }
                    WB.WorkbenchCheckBox {}
                    WB.MenuCheckBox {
                        id: outline; objectName: "standaloneOutline"
                        width: 240; text: "Wireframes"; hint: "Show bounds"
                        separatorBefore: true
                        checked: showOutline
                        onClicked: showOutline = checked
                    }
                    WB.WorkbenchSlider {}
                    WB.BlueProgressBar {}
                    WB.WorkbenchMenu {
                        WB.ContextAction { objectName: "conditional"; text: "Action"; included: false }
                    }
                    WB.WorkbenchScrollView {}
                    WB.WorkbenchTabButton { text: "Tab" }
                    WB.WindowButton {}
                    WB.ViewportIconButton { glyph: "tip_box" }
                    WB.NodeGlyph { kind: "noise"; ink: WB.Theme.accent }
                }
            }
        )", QUrl::fromLocalFile(QDir::temp().filePath("UiKitConsumer.qml")));
        if (!component.isReady())
            std::cerr << component.errorString().toStdString();
        check(component.isReady(), "an external QML engine can import Worldbench.UI 1.0");
        std::unique_ptr<QObject> standalone(component.create());
        check(standalone && standalone->property("valid").toBool(), "standalone controls share metrics and arithmetic");
        auto *link=standalone->findChild<QQuickItem *>("linkControls");
        auto *publish=standalone->findChild<QQuickItem *>("publishTerrain");
        auto *copyTerrain=standalone->findChild<QQuickItem *>("saveTerrainAs");
        check(link && publish && copyTerrain && !publish->isEnabled() && copyTerrain->isEnabled() &&
              QMetaObject::invokeMethod(copyTerrain,"clicked") && link->property("operation")=="save_as",
              "standalone link controls protect a conflict and expose save as");
        link->setProperty("status","local");
        check(publish->isEnabled(),"standalone asset controls allow publishing local changes");
        auto *outline=standalone->findChild<QQuickItem *>("standaloneOutline");
        check(outline && outline->isEnabled(), "independent menu check box imports without an editor");
        standalone->setProperty("showOutline",false);
        check(!outline->property("checked").toBool(), "standalone menu follows the host visibility setting");
        standalone->setProperty("showOutline",true);
        check(outline->property("checked").toBool(), "standalone menu follows default restoration");
        check(standalone->property("graphCapacity").toBool(), "independent terrain graph capacity");
        check(standalone->property("labelsShown").toBool(), "group and node names remain at 20 percent");
        standalone->setProperty("graphZoom",.19);
        check(standalone->property("overview").toBool(), "overview hides both group and node labels");
        auto *conditional = standalone->findChild<QQuickItem *>("conditional");
        check(conditional && conditional->implicitHeight()==0 &&
              conditional->setProperty("included",true) && conditional->implicitHeight()==30,
              "conditional menu actions collapse and regain normal height on inclusion");
        auto *actions = standalone->findChild<QQuickItem *>("recentActions");
        auto *forget = standalone->findChild<QQuickItem *>("recentForget");
        auto *trash = standalone->findChild<QQuickItem *>("recentTrash");
        check(actions && forget && trash && forget->isEnabled() && !trash->isEnabled() &&
              QMetaObject::invokeMethod(forget, "click") &&
              standalone->property("forgotten").toInt()==1 && !standalone->property("trashed").toInt(),
              "missing files can be forgotten without deletion");
        actions->setProperty("available",true);
        check(trash->isEnabled() && QMetaObject::invokeMethod(trash, "click") &&
              standalone->property("forgotten").toInt()==1 && standalone->property("trashed").toInt()==1,
              "available files have a separate delete request");
        auto *palettePanel=standalone->findChild<QQuickItem *>("standaloneBlockPalette");
        auto *candidate=standalone->findChild<QQuickItem *>("candidateColor");
        auto *removeCandidate=standalone->findChild<QQuickItem *>("removeCandidate");
        check(palettePanel && candidate && removeCandidate && candidate->width()>10,"palette fits narrow standalone panel");
        candidate->setProperty("text","#765432");
        const bool submitted=QMetaObject::invokeMethod(candidate,"editingFinished");
        if (!submitted || palettePanel->property("group").toInt()!=6)
            std::cerr << "Colour edit " << submitted << " " << candidate->property("text").toString().toStdString()
                      << " " << warnings.join(" / ").toStdString() << std::endl;
        check(submitted && palettePanel->property("group").toInt()==6,
              "custom colour makes an independent palette");
        auto *legacyList=standalone->findChild<QQuickItem *>("paletteLegacyList");
        check(legacyList && legacyList->property("checked").toBool() &&
              palettePanel->property("rule").toInt()==-1 && palettePanel->property("implicitRule").toBool(),
              "editing output colours keeps both legacy filters");
        check(QMetaObject::invokeMethod(legacyList,"click") && !palettePanel->property("limitedList").toBool(),
              "explicitly extend the natural list");
        check(QMetaObject::invokeMethod(removeCandidate,"click") && !removeCandidate->isEnabled(),"retain one candidate");
        auto *habitat=standalone->findChild<QQuickItem *>("habitatRuleBox");
        auto *resetRule=standalone->findChild<QQuickItem *>("resetHabitatRule");
        check(habitat && resetRule && habitat->width()>20 && QMetaObject::invokeMethod(habitat,"activated",Q_ARG(int,2)) &&
              palettePanel->property("effectiveRule").toInt()==4,"independent desert rule in narrow palette");
        check(QMetaObject::invokeMethod(resetRule,"click") && palettePanel->property("rule").toInt()==-1 &&
              palettePanel->property("effectiveRule").toInt()==0,"restore group defaults without clearing swatches");
        auto *sources=standalone->findChild<QQuickItem *>("paletteSources");
        auto *reuseBar=standalone->findChild<QQuickItem *>("paletteSourceBar");
        check(sources && reuseBar && QMetaObject::invokeMethod(sources,"activated",Q_ARG(int,1)) &&
              reuseBar->property("mappingId").toString()=="ridge" &&
              sources->property("currentIndex").toInt()==1,"select a mapping by asset ID");
        auto *detach=standalone->findChild<QQuickItem *>("mappingDetach");
        check(detach && QMetaObject::invokeMethod(detach,"click") &&
              reuseBar->property("mappingId").toString().isEmpty(),"detach asset from the standalone selector");
        auto *metric=standalone->findChild<QQuickItem *>("mappingMetric");
        auto *options=standalone->findChild<QQuickItem *>("mappingOptions");
        check(metric && options && QMetaObject::invokeMethod(metric,"activated",Q_ARG(int,1)) &&
              options->property("eventKey").toString()=="metric=1","change native colour metric");
        check(metric->property("count").toInt()==3 &&
              QMetaObject::invokeMethod(metric,"activated",Q_ARG(int,2)) &&
              options->property("eventKey").toString()=="metric=2","resource colours in standalone UI");
        options->setProperty("parameters",QVariantMap{{"metric",2}});
        auto *hint=options->findChild<QQuickItem *>("mappingResourceHint");
        check(hint && hint->isVisible(),"resource mode explains retention of manual swatches");
        auto *groupBox=standalone->findChild<QQuickItem *>("paletteGroupBox");
        auto *weight=standalone->findChild<QQuickItem *>("candidateWeight");
        auto *resetWeight=standalone->findChild<QQuickItem *>("resetCandidateWeight");
        check(groupBox && groupBox->property("count").toInt()==14 && weight && resetWeight &&
              QMetaObject::invokeMethod(groupBox,"activated",Q_ARG(int,9)) &&
              palettePanel->property("effectiveRule").toInt()==9 && !palettePanel->property("excluded").toInt(),
              "grass and rock accepts mossy cobblestone");
        palettePanel->setWidth(168);
        palettePanel->setScale(1.25);
        // This standalone component is not necessarily attached to a
        // rendered window. Settle both layout levels before testing geometry.
        for (int pass=0;pass<3;++pass) {
            QCoreApplication::processEvents();
            palettePanel->ensurePolished();
            weight->parentItem()->ensurePolished();
            weight->ensurePolished();
        }
        check(weight->width()>=80,"narrow panel retains a usable weight field");
        check(resetWeight->mapToItem(palettePanel,{resetWeight->width(),0}).x()<=169,
              "weight reset button fits the narrow panel");
        check(QMetaObject::invokeMethod(weight,"valueEdited",Q_ARG(int,350),Q_ARG(bool,true)) &&
              palettePanel->property("group").toInt()==9,"scrubbing does not publish intermediate values");
        check(QMetaObject::invokeMethod(weight,"valueEdited",Q_ARG(int,350),Q_ARG(bool,false)) &&
              palettePanel->property("group").toInt()==6 && palettePanel->property("rule").toInt()==9 &&
              palettePanel->property("implicitRule").toBool() && weight->property("value").toInt()==350,
              "a candidate weight edit preserves the inherited transition rule");
        check(QMetaObject::invokeMethod(resetWeight,"click") && weight->property("value").toInt()==1000,
              "restore default candidate weight");
        check(QMetaObject::invokeMethod(resetRule,"click") && palettePanel->property("excluded").toInt()==1,
              "general rule excludes transition-only blocks");
        palettePanel->setProperty("assetMode",true);
        auto *mappingRows=standalone->findChild<QQuickItem *>("mappingRows");
        auto *down=palettePanel->findChild<QQuickItem *>("mappingMoveDown");
        check(mappingRows && mappingRows->property("count").toInt()==2 && down &&
              QMetaObject::invokeMethod(down,"click") && palettePanel->property("current").toInt()==1,
              "reorder the selected colour and follow its new index");
        check(QMetaObject::invokeMethod(palettePanel,"setMember",
              Q_ARG(QVariant,QVariant(0)),Q_ARG(QVariant,QVariant("minecraft:gravel")),Q_ARG(QVariant,QVariant(1))) &&
              palettePanel->property("memberCount").toInt()==2,
              "add a weighted material to the current sample");
        auto *sizeEditor=palettePanel->findChild<QQuickItem *>("mappingMixtureSize");
        auto *memberHelp=palettePanel->findChild<QQuickItem *>("mappingMemberHelp");
        auto *choiceHelp=options->findChild<QQuickItem *>("mappingChoiceHelp");
        auto *blendScale=options->findChild<QQuickItem *>("mapping_patchSize");
        check(memberHelp && choiceHelp && memberHelp->isVisible() && choiceHelp->isVisible() &&
              memberHelp->property("hint")!=choiceHelp->property("hint") && blendScale && !blendScale->isEnabled(),
              "show distinct help for mixed blocks and swatches, disable unused scale at zero");
        options->setProperty("parameters",QVariantMap{{"blend",.25},{"patchSize",32}});
        QCoreApplication::processEvents();
        check(blendScale->isEnabled() && blendScale->property("value").toInt()==32000,
              "blending swatches enables the independent transition scale");
        check(sizeEditor && sizeEditor->isVisible() && !sizeEditor->property("value").toInt() &&
              QMetaObject::invokeMethod(sizeEditor,"valueEdited",Q_ARG(int,14),Q_ARG(bool,true)) &&
              !sizeEditor->property("value").toInt() &&
              QMetaObject::invokeMethod(sizeEditor,"valueEdited",Q_ARG(int,14),Q_ARG(bool,false)) &&
              sizeEditor->property("value").toInt()==14,"commit a swatch scale on release only");
        check(QMetaObject::invokeMethod(palettePanel,"setMember",
              Q_ARG(QVariant,QVariant(1)),Q_ARG(QVariant,QVariant("")),Q_ARG(QVariant,QVariant(0))) &&
              palettePanel->property("memberCount").toInt()==0,
              "a single material needs no mixture");
        check(!sizeEditor->isVisible() && sizeEditor->property("value").toInt()==0,
              "single block clears the swatch scale");
        auto *sampleGrid=standalone->findChild<QQuickItem *>("standaloneSamples");
        auto *mappingBar=standalone->findChild<QQuickItem *>("standaloneMappingToolbar");
        check(sampleGrid && mappingBar && mappingBar->property("stacked").toBool(),
              "narrow standalone mapping toolbar");
        mappingBar->setWidth(960);
        palettePanel->setProperty("gridMode",true);
        palettePanel->setProperty("selected",0);
        palettePanel->setProperty("custom",QVariantList{
            QVariantMap{{"block","minecraft:stone"},{"color",0xc02020},{"autoMapped",true}},
            QVariantMap{{"block",""},{"color",0x403030}},
            QVariantMap{{"block","minecraft:stone"},{"color",0x404020}}});
        check(!mappingBar->property("stacked").toBool() && mappingBar->property("mapped").toInt()==2 &&
              sampleGrid->property("indices").toString()=="1,2,0","similar RGB sorting leaves original rows untouched");
        check(sampleGrid->property("displayIndex").toInt()==2 &&
              QMetaObject::invokeMethod(sampleGrid,"selectAt",Q_ARG(QVariant,QVariant(1))) &&
              sampleGrid->property("displayIndex").toInt()==1 && palettePanel->property("current").toInt()==2 &&
              sampleGrid->property("indices").toString()=="1,2,0",
              "moving the selection outline follows the original row without reordering");
        mappingBar->setProperty("filterMode",1);
        check(sampleGrid->property("indices").toString()=="1" &&
              QMetaObject::invokeMethod(sampleGrid,"selectAt",Q_ARG(QVariant,QVariant(0))) &&
              palettePanel->property("current").toInt()==1 &&
              QMetaObject::invokeMethod(palettePanel,"replaceBlock",Q_ARG(QVariant,QVariant("minecraft:stone"))) &&
              palettePanel->property("selectedColor").toInt()==0x403030 &&
              mappingBar->property("mapped").toInt()==3 && mappingRows->property("count").toInt()==0,
              "assign a repeated block to the correct filtered row");
        mappingBar->setProperty("filterMode",2);
        mappingBar->setProperty("arrangement",1);
        check(sampleGrid->property("indices").toString()=="0,1,2" &&
              QMetaObject::invokeMethod(sampleGrid,"selectAt",Q_ARG(QVariant,QVariant(0))) &&
              !palettePanel->property("manual").toBool() &&
              QMetaObject::invokeMethod(palettePanel,"commitColor",Q_ARG(QVariant,QVariant("#101010"))) &&
              palettePanel->property("manual").toBool() && palettePanel->property("selectedColor").toInt()==0x101010,
              "editing a target marks its automatic assignment as manual");
        mappingBar->setProperty("filterMode",0);
        for(int i=0;i<3;++i)
            check(QMetaObject::invokeMethod(palettePanel,"change",Q_ARG(QVariant,QVariant(-1)),Q_ARG(QVariant,QVariant(true))),
                  "remove mapping color");
        check(!mappingRows->property("count").toInt() &&
              QMetaObject::invokeMethod(palettePanel,"addColour",Q_ARG(QVariant,QVariant(0xff5040))) &&
              mappingRows->property("count").toInt()==1 && palettePanel->property("selectedBlock").toString().isEmpty() &&
              palettePanel->property("selectedColor").toInt()==0xff5040,
              "a new color can remain unmapped in a previously empty asset");
        auto *mappingIcon=standalone->findChild<QQuickItem *>("standaloneMappingGlyph");
        check(mappingIcon && !mappingIcon->property("outline").toString().isEmpty(),"standalone material glyph");
        mappingIcon->setProperty("kind","output_water_depth");
        check(!mappingIcon->property("outline").toString().isEmpty(),"river output glyph");
        mappingIcon->setProperty("kind","bridge_mask");
        check(!mappingIcon->property("outline").toString().isEmpty(),"standalone area glyph");
        auto *mappingPanel=standalone->findChild<QQuickItem *>("standaloneMapping");
        auto *mappingTitle=standalone->findChild<QQuickItem *>("mappingTitle");
        auto *mappingSave=standalone->findChild<QQuickItem *>("mappingSave");
        auto *mappingApply=standalone->findChild<QQuickItem *>("mappingApply");
        check(mappingPanel && mappingTitle && mappingApply && mappingSave && !mappingSave->isEnabled(),"mapping needs a name");
        mappingTitle->setProperty("text","  Ridge  ");
        check(mappingSave->isEnabled() && QMetaObject::invokeMethod(mappingSave,"clicked") &&
              mappingPanel->property("result").toString()=="Ridge","standalone mapping save");
        check(QMetaObject::invokeMethod(mappingApply,"clicked") && mappingPanel->property("result").toString()=="m",
              "standalone mapping resolves id");
        auto *surfaceBar=standalone->findChild<QQuickItem *>("standaloneSurface");
        auto *applyLayer=standalone->findChild<QQuickItem *>("surfaceApply");
        auto *layerScope=standalone->findChild<QQuickItem *>("layerScope");
        check(surfaceBar && applyLayer && layerScope && layerScope->property("currentIndex").toInt()==2 &&
            QMetaObject::invokeMethod(applyLayer,"click") && surfaceBar->property("lastAction")=="direct/terrain",
            "surface preset emits a typed action without an editor");
        surfaceBar->setScale(1.25);
        QCoreApplication::processEvents();
        check(applyLayer->mapToItem(surfaceBar,{applyLayer->width(),0}).x()<=surfaceBar->width()+1 &&
              layerScope->width()>64,"compact scaled layer controls fit");
        auto *octaves=standalone->findChild<QQuickItem *>("standaloneOctaves");
        auto *addBand=standalone->findChild<QQuickItem *>("octaveAdd");
        auto *removeBand=standalone->findChild<QQuickItem *>("octaveRemove");
        check(octaves && addBand && removeBand && !removeBand->isEnabled() &&
              QMetaObject::invokeMethod(addBand,"click") && octaves->property("count").toInt()==1 &&
              removeBand->isEnabled() && QMetaObject::invokeMethod(removeBand,"click") &&
              octaves->property("count").toInt()==0,"standalone octave overrides can return to inherited values");
        auto *ramp=standalone->findChild<QQuickItem *>("standaloneRamp");
        auto *insert=standalone->findChild<QQuickItem *>("rampAdd");
        auto *erase=standalone->findChild<QQuickItem *>("rampRemove");
        auto *rampHex=standalone->findChild<QQuickItem *>("rampHex");
        check(ramp && insert && erase && rampHex && !erase->isEnabled() &&
              QMetaObject::invokeMethod(insert,"click") && ramp->property("count").toInt()==3 &&
              rampHex->property("text")=="#808080" && erase->isEnabled(),
              "standalone ramp inserts and selects a new RGB midpoint");
        check(QMetaObject::invokeMethod(erase,"click") && ramp->property("count").toInt()==2 &&
              !erase->isEnabled(),"at least two color stops are retained");
        auto *layers=standalone->findChild<QQuickItem *>("standaloneLayers");
        auto *raise=standalone->findChild<QQuickItem *>("layerRaise");
        auto *lower=standalone->findChild<QQuickItem *>("layerLower");
        check(layers && raise && lower && !raise->isEnabled() && lower->isEnabled() &&
              QMetaObject::invokeMethod(lower,"click") && layers->property("offset").toInt()==-1,
              "standalone layer order respects chain endpoints and has no dependency on editor state");
        auto *palette=standalone->findChild<QQuickItem *>("standalonePalette");
        auto *grass=standalone->findChild<QQuickItem *>("terrainHex_colorA");
        auto *rock=standalone->findChild<QQuickItem *>("terrainHex_colorC");
        auto *scree=standalone->findChild<QQuickItem *>("terrainSwatch_colorB");
        check(palette && grass && rock && scree && grass->property("text")=="#001122" &&
              rock->property("text")=="#ABCDEF" && palette->property("lastEdit").toString().isEmpty(),
              "standalone RGB palette preserves leading zeros and does not edit on bind");
        auto editColor=[&](const char *value) {
            rock->setProperty("text",QString::fromLatin1(value));
            check(QMetaObject::invokeMethod(rock,"textEdited"),"simulate a typed color");
        };
        editColor("xx");
        check(QMetaObject::invokeMethod(rock,"editingFinished") && rock->property("text")=="#ABCDEF" &&
              palette->property("lastEdit").toString().isEmpty(),"reject partial RGB input and restore the host value");
        editColor("112233");
        palette->setProperty("targetId","second");
        check(QMetaObject::invokeMethod(rock,"editingFinished") && palette->property("lastEdit").toString().isEmpty(),
              "palette edits cannot cross targets");
        editColor("008877");
        check(QMetaObject::invokeMethod(rock,"editingFinished") && palette->property("lastEdit")=="colorC=34935",
              "six digit input submits an opaque RGB24 value for the requested swatch");
        auto *tiles=standalone->findChild<QQuickItem *>("standaloneTiles");
        auto *gridChoice=standalone->findChild<QQuickItem *>("terrainTileGrid");
        auto *splitTile=standalone->findChild<QQuickItem *>("terrainSplit");
        auto *mergeTile=standalone->findChild<QQuickItem *>("terrainMerge");
        check(tiles && gridChoice && splitTile && mergeTile && splitTile->isEnabled(),"independent tiling controls");
        gridChoice->setProperty("currentIndex",2);
        check(QMetaObject::invokeMethod(splitTile,"clicked") && tiles->property("choice")=="2/2","choose four tiles");
        tiles->setProperty("terrain",QVariantMap{{"pending",true}});
        check(!splitTile->isEnabled(),"pending bake blocks splitting");
        tiles->setProperty("terrain",QVariantMap{{"tileGroup","source"},{"tileColumn",0},{"tileRow",1},
            {"tileColumns",2},{"tileRows",2},{"domainWidth",513},{"domainDepth",513}});
        check(tiles->property("linked").toBool() && QMetaObject::invokeMethod(mergeTile,"clicked") &&
              tiles->property("choice")=="1/1","merge returns to the shared domain");
        auto *bar=standalone->findChild<QQuickItem *>("standaloneScale");
        auto *strip=standalone->findChild<QQuickItem *>("terrainScaleStrip");
        auto *sample=standalone->findChild<QQuickItem *>("terrainScale_sampleX");
        auto *spacing=standalone->findChild<QQuickItem *>("terrainSampleSpacing");
        auto *build=standalone->findChild<QQuickItem *>("buildTerrain");
        check(bar && strip && sample && spacing && build && sample->property("value").toInt()==-125 &&
              spacing->property("text").toString().contains("0.5") &&
              bar->property("lastEdit").toString().isEmpty(), "standalone terrain bar reads sample offsets and spacing without edits");
        check(QTest::qWaitFor([&]{
            const auto rect=build->mapRectToItem(bar, build->boundingRect());
            return strip->width()>0 && strip->width()<strip->property("contentWidth").toReal() &&
                   rect.width()>0 && bar->boundingRect().contains(rect) && rect.left()>=strip->x()+strip->width();
        }), "narrow terrain bar scrolls the parameters and retains its build action");
        sample->setProperty("value",-335);
        check(QMetaObject::invokeMethod(sample,"valueModified") &&
              bar->property("lastEdit").toString()=="sampleX=-335", "sample offset has a distinct edit signal");
        check(QMetaObject::invokeMethod(build,"click") && bar->property("buildCount").toInt()==1,
              "standalone terrain bar submits a build request");
        bar->setProperty("building",true);
        check(!sample->isEnabled() && !build->isEnabled(), "a running build blocks edits and duplicate requests");
        auto *spin=standalone->findChild<QObject *>("spin");
        check(spin && spin->property("lastEdit").toInt()==0, "binding a number does not emit an edit");
        for (bool preview : {true,false}) {
            spin->setProperty("scrubbing",preview);
            check(QMetaObject::invokeMethod(spin,"valueModified") &&
                  spin->property("lastEdit").toInt()==(preview?-24:24), "numeric previews and final input are distinct");
        }
        auto *multi=standalone->findChild<QObject *>("multiPort");
        check(multi && multi->property("socketRows").toInt()==3 && multi->property("implicitHeight").toInt()==88,"third output has its own socket row");
        multi->setProperty("inputCount",5);
        check(multi->property("implicitHeight").toInt()==140,"expanded inputs fit above the caption");
        multi->setProperty("inputCount",3);
        check(multi->property("implicitHeight").toInt()==88,"collapse to the original three rows");
        standalone.reset();
        check(warnings.isEmpty(), "standalone UI module has no context or binding warnings");
    }

    auto named = [win](const QString &name) {
        auto find = [&](auto &&self, QQuickItem *item) -> QQuickItem * {
            if (!item->isVisible()) return nullptr;
            if (item->objectName() == name) return item;
            for (auto *child : item->childItems())
                if (auto *result = self(self, child)) return result;
            return nullptr;
        };
        return find(find, win->contentItem());
    };
    check(QTest::qWaitFor([&] { return !editor.commandBusy() && !editor.assetBusy(); }, 15000),
          "editor ready for tool layout checks");
    const int oldTool = editor.tool();
    const auto oldPlacement = editor.placementAsset();
    QRectF reference;
    QPointF helpCenter;
    qreal cardHeight = 0;
    auto panel = [&](const QString &glyph, const QString &header, const QString &help,
                     const QString &action, const QString &card) {
        check(QTest::qWaitFor([&] {
            auto *h = named(header);
            auto *tip = named(help);
            return h && h->width() > 150 && h->property("glyph").toString() == glyph &&
                   tip && tip->mapToScene(tip->boundingRect().center()).x() > h->width() - 40 &&
                   (action.isEmpty() || named(action)) && (card.isEmpty() || named(card));
        }), "correct visible tool title, glyph, help and controls");
        auto *h = named(header);
        auto *tip = named(help);
        const auto bounds = h->mapRectToScene(h->boundingRect());
        const auto center = tip->mapToScene(tip->boundingRect().center());
        if (reference.isEmpty()) {
            reference = bounds;
            helpCenter = center;
        }
        check(bounds == reference && center == helpCenter && !tip->property("hint").toString().isEmpty(),
              "all scene tools align their title and contextual help");
        if (!action.isEmpty()) {
            auto *button = named(action);
            const auto rect = button->mapRectToScene(button->boundingRect());
            check(bounds.contains(rect) && rect.right() <= center.x() - tip->width() / 2 &&
                      !button->property("hint").toString().isEmpty(), "tool actions fit before help");
        }
        if (!card.isEmpty()) {
            auto *item = named(card);
            if (!cardHeight) cardHeight = item->height();
            check(cardHeight > 0 && item->height() == cardHeight && item->property("dropTarget").value<QQuickItem *>(),
                  "all drag tools have the same card height and a viewport target");
        }
        const auto evidence = qEnvironmentVariable("WB_MAP_EVIDENCE");
        if (!evidence.isEmpty()) {
            QTest::qWait(120);
            check(win->grabWindow().save(evidence + "/tool-" + glyph + ".png"), "save tool panel evidence");
        }
    };
    editor.setTool(0);
    panel("tool0", "brushHeading", "sceneToolHelp", {}, {});
    editor.setTool(6);
    panel("tool6", "brushHeading", "sceneToolHelp", {}, {});
    editor.beginPlacement("@water");
    panel("water", "brushHeading", "sceneToolHelp", {}, "waterPlacement_water");
    editor.beginPlacement("@road");
    panel("road", "brushHeading", "sceneToolHelp", {}, "roadPlacement_road");
    editor.setTool(7);
    panel("partitions", "partitionHeading", "partitionHelp", "returnFromPartitions", {});
    editor.setTool(8);
    panel("markers", "markerHeading", "markerHelp", "returnFromMarkers", "markerPlacement_spawn");
    editor.beginPlacement(oldPlacement);
    editor.setTool(oldTool);
}
