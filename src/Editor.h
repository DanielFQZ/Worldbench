#pragma once
#include "core/Mesh.h"
#include "core/MemoryBudget.h"
#include "core/MinecraftExport.h"
#include "core/RegionEdit.h"
#include "core/World.h"
#include "core/ProjectSession.h"
#include "core/FullMapRender.h"
#include "core/SharedLibrary.h"
#include <QTemporaryDir>
#include <QCache>
#include <QFutureWatcher>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>
#include <QVariantList>
#include <set>
class McpServer;
#include "StructureEditor.h"
#include "Language.h"

class Editor : public QObject {
    Q_OBJECT
    friend class StructureEditor;
    Q_PROPERTY(QString language READ language WRITE setLanguage NOTIFY languageChanged)
    Q_PROPERTY(QVariantList languages READ languages CONSTANT)
    Q_PROPERTY(StructureEditor *structureEditor READ structureEditor CONSTANT)
    Q_PROPERTY(bool shortcutRecording READ shortcutRecording WRITE setShortcutRecording NOTIFY shortcutRecordingChanged)
    Q_PROPERTY(int tool READ tool WRITE setTool NOTIFY changed)
    Q_PROPERTY(int radius READ radius WRITE setRadius NOTIFY changed)
    Q_PROPERTY(int strength READ strength WRITE setStrength NOTIFY changed)
    Q_PROPERTY(QVariantList libraryAssets READ libraryAssets NOTIFY changed)
    Q_PROPERTY(int material READ material WRITE setMaterial NOTIFY changed)
    Q_PROPERTY(bool modified READ modified NOTIFY placementChanged)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY placementChanged)
    Q_PROPERTY(bool canUndoPendingTransform READ canUndoPendingTransform NOTIFY placementChanged)
    Q_PROPERTY(bool canResumeTerrainTransform READ canResumeTerrainTransform NOTIFY placementChanged)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY placementChanged)
    Q_PROPERTY(int surfaceView READ surfaceView WRITE setSurfaceView NOTIFY surfaceViewChanged)
    Q_PROPERTY(bool meshBusy READ meshBusy NOTIFY meshStatusChanged)
    Q_PROPERTY(QString terrainUpdateStatus READ terrainUpdateStatus NOTIFY meshStatusChanged)
    Q_PROPERTY(bool exportBusy READ exportBusy NOTIFY changed)
    Q_PROPERTY(QVariantMap fullRender READ fullRender NOTIFY fullRenderChanged)
    Q_PROPERTY(int exportProgress READ exportProgress NOTIFY changed)
    Q_PROPERTY(QString projectName READ projectName NOTIFY changed)
    Q_PROPERTY(bool generatingTerrain READ generatingTerrain NOTIFY generationChanged)
    Q_PROPERTY(QString projectPath READ projectPath NOTIFY changed)
    Q_PROPERTY(bool projectReadOnly READ projectReadOnly NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY meshStatusChanged)
    Q_PROPERTY(QString sceneStats READ sceneStats NOTIFY meshStatusChanged)
    Q_PROPERTY(Editor *assetInspector READ assetInspector CONSTANT)
    Q_PROPERTY(bool creationBusy READ creationBusy NOTIFY changed)
    Q_PROPERTY(int creationProgress READ creationProgress NOTIFY creationProgressChanged)
    Q_PROPERTY(bool creationCancellable READ creationCancellable NOTIFY changed)
    Q_PROPERTY(bool assetBusy READ assetBusy NOTIFY changed)
    Q_PROPERTY(bool commandBusy READ commandBusy NOTIFY meshStatusChanged)
    Q_PROPERTY(bool regionBusy READ regionBusy NOTIFY changed)
    Q_PROPERTY(int regionProgress READ regionProgress NOTIFY regionProgressChanged)
    Q_PROPERTY(QString regionStatus READ regionStatus NOTIFY regionProgressChanged)
    Q_PROPERTY(int regionColumnLimit READ regionColumnLimit CONSTANT)
    Q_PROPERTY(int assetProgress READ assetProgress NOTIFY assetProgressChanged)
    Q_PROPERTY(QString assetStage READ assetStage NOTIFY assetProgressChanged)
    Q_PROPERTY(QString assetLog READ assetLog NOTIFY assetProgressChanged)
    Q_PROPERTY(QStringList defaultResourceSources READ defaultResourceSources NOTIFY changed)
    Q_PROPERTY(QVariantMap brushOptions READ brushOptions NOTIFY changed)
    Q_PROPERTY(QString meshUpdateSummary READ meshUpdateSummary NOTIFY meshStatusChanged)
    Q_PROPERTY(QVariantMap selection READ selection NOTIFY changed)
    Q_PROPERTY(bool selectionOnly READ selectionOnly WRITE setSelectionOnly NOTIFY changed)
    Q_PROPERTY(QString resourceSummary READ resourceSummary NOTIFY changed)
    Q_PROPERTY(QString resourceDiagnostics READ resourceDiagnostics NOTIFY changed)
    Q_PROPERTY(int seaLevel READ seaLevel NOTIFY changed)
    Q_PROPERTY(QVariantMap environmentDetails READ environmentDetails NOTIFY changed)
    Q_PROPERTY(QVariantList sceneNodes READ sceneNodes NOTIFY changed)
    Q_PROPERTY(QVariantMap layerDetails READ layerDetails NOTIFY changed)
    Q_PROPERTY(QVariantMap terrainDetails READ terrainDetails NOTIFY placementChanged)
    Q_PROPERTY(QVariantMap surfaceTheme READ surfaceTheme NOTIFY changed)
    Q_PROPERTY(QString structureMaterial READ structureMaterial NOTIFY changed)
    Q_PROPERTY(QString materialLabel READ materialLabel NOTIFY changed)
    Q_PROPERTY(QVariantList materialProperties READ materialProperties NOTIFY changed)
    Q_PROPERTY(QStringList resourceSources READ resourceSources NOTIFY changed)
    Q_PROPERTY(bool mcpEnabled READ mcpEnabled WRITE setMcpEnabled NOTIFY changed)
    Q_PROPERTY(QString mcpConfiguration READ mcpConfiguration NOTIFY changed)
    Q_PROPERTY(QString mcpActivity READ mcpActivity NOTIFY mcpActivityChanged)
    Q_PROPERTY(QString selectedNode READ selectedNode WRITE setSelectedNode NOTIFY changed)
    Q_PROPERTY(QStringList selectedNodes READ selectedNodes NOTIFY changed)
    Q_PROPERTY(bool groupMovable READ canMoveInstanceGroup NOTIFY changed)
    Q_PROPERTY(bool terrainSolo READ terrainSolo WRITE setTerrainSolo NOTIFY changed)
    Q_PROPERTY(QObject *cameraController READ cameraController NOTIFY changed)
    Q_PROPERTY(int exactRadiusChunks READ exactRadiusChunks WRITE setExactRadiusChunks NOTIFY changed)
    Q_PROPERTY(bool exactPreviewEnabled READ exactPreviewEnabled NOTIFY changed)
    Q_PROPERTY(QVariantMap creationState READ creationState NOTIFY placementChanged)
    Q_PROPERTY(QStringList sceneWarnings READ sceneWarnings NOTIFY placementChanged)
    Q_PROPERTY(QVariantMap creationDetails READ creationDetails NOTIFY placementChanged)
    Q_PROPERTY(QVariantList pcgNodeTypes READ pcgNodeTypes CONSTANT)
    Q_PROPERTY(QString placementAsset READ placementAsset NOTIFY changed)
    Q_PROPERTY(QVariantList pcgGraphs READ pcgGraphs NOTIFY changed)
    Q_PROPERTY(QVariantList pcgVolumes READ pcgVolumes NOTIFY changed)
    Q_PROPERTY(QVariantList structureAssets READ structureAssets NOTIFY changed)
    Q_PROPERTY(QVariantList assetPresets READ assetPresets NOTIFY placementChanged)
    Q_PROPERTY(QVariantList waterNodes READ waterNodes NOTIFY changed)
    Q_PROPERTY(QVariantList waterEdges READ waterEdges NOTIFY changed)
    Q_PROPERTY(QVariantList caveMarkers READ caveMarkers NOTIFY changed)
  public:
#include "EditorScenes.inc"
    Q_PROPERTY(QVariantMap mapLayout READ mapLayout NOTIFY mapLayoutChanged)
    Q_PROPERTY(int crustThickness READ crustThickness NOTIFY changed)
    Q_PROPERTY(bool mappingBusy READ mappingBusy NOTIFY mappingJobChanged)
    Q_PROPERTY(QString mappingMessage READ mappingMessage NOTIFY mappingJobChanged)
    Q_PROPERTY(QString mappingTarget READ mappingTarget NOTIFY mappingJobChanged)
    Q_PROPERTY(bool mappingSourcesLoading READ mappingSourcesLoading NOTIFY mappingSourcesChanged)
    Q_PROPERTY(bool mapBusy READ mapBusy NOTIFY changed)
    Q_SIGNAL void mapLayoutChanged();
    Q_SIGNAL void mapChangeFinished(bool success);
    QVariantMap mapLayout() const;
    int crustThickness() const { return m_world.heights.baseHeight - wb::World::MinY; }
    bool mapBusy() const { return m_mapBusy; }
    static bool initializeSceneLayout(wb::World &,const QVariantMap &,QString &);
    Q_INVOKABLE bool createPartitionProject(const QUrl &parent,const QString &name,int width,int depth,
                                           int seed,int baseHeight,int seaLevel,const QVariantMap &options);
    Q_INVOKABLE bool updateMapLayout(const QVariantMap &next);
    Q_INVOKABLE bool setCrustThickness(int thickness,bool whole=true);
    StructureEditor *structureEditor();
    QVariantList libraryAssets() const;
    Q_PROPERTY(QVariantList referenceAssets READ referenceAssets NOTIFY changed)
    QVariantList referenceAssets() const;
    Q_PROPERTY(QString selectedLibraryAsset READ selectedLibraryAsset WRITE setSelectedLibraryAsset NOTIFY librarySelectionChanged)
    QString selectedLibraryAsset() const { return m_selectedLibraryAsset; }
    void setSelectedLibraryAsset(const QString &id);
    Q_INVOKABLE bool locateReferenceAsset(const QString &id, bool preferProject);
    Q_INVOKABLE bool prepareReferenceAsset(const QString &id, const QString &collection, const QString &kind);
    Q_INVOKABLE QVariantMap materialReference(const QString &state) const;
    Q_INVOKABLE QVariantMap fieldGraph(const QString &id) const;
    Q_INVOKABLE QString requestAssetThumbnail(const QString &id, const QString &key);
    Q_PROPERTY(QStringList libraryFolders READ libraryFolders NOTIFY changed)
    QStringList libraryFolders() const;
    Q_PROPERTY(QString libraryPath READ libraryPath NOTIFY changed)
    Q_PROPERTY(QString sharedLibraryPath READ sharedLibraryPath NOTIFY changed)
    QString sharedLibraryPath() const { return m_globalLibraryPath; }
    QString libraryPath() const { return m_sharedLibraryPath; }
    Q_PROPERTY(bool libraryNeedsSetup READ libraryNeedsSetup NOTIFY changed)
    bool libraryNeedsSetup() const { return m_libraryNeedsSetup; }
    Q_INVOKABLE bool checkLibraryLocation();
    Q_INVOKABLE bool setLibraryPath(const QUrl &directory);
    Q_INVOKABLE bool refreshLibrary();
    Q_INVOKABLE void requestLibraryRefresh();
    Q_INVOKABLE bool prepareLibraryAsset(const QString &id);
    Q_INVOKABLE bool removeLibraryAsset(const QString &id);
    Q_INVOKABLE QString importLibraryGraph(const QUrl &url);
    Q_INVOKABLE bool importLibraryDrop(const QList<QUrl> &urls, const QString &folder);
    Q_PROPERTY(QString libraryScope READ libraryScope WRITE setLibraryScope NOTIFY changed)
    Q_PROPERTY(QString projectContentPath READ projectContentPath NOTIFY changed)
    Q_PROPERTY(QVariantList recentProjects READ recentProjects NOTIFY changed)
    Q_PROPERTY(QString defaultProjectsPath READ defaultProjectsPath NOTIFY changed)
    QString libraryScope() const {
        return m_projectContentPath.isEmpty() || m_sharedLibraryPath == m_globalLibraryPath ? "shared"
                                                                                            : "project";
    }
    QString projectContentPath() const { return m_projectContentPath; }
    QVariantList recentProjects() const;
    QString defaultProjectsPath() const;
    Q_INVOKABLE void setLibraryScope(const QString &scope);
    Q_INVOKABLE void forgetRecentProject(const QString &path);
    Q_INVOKABLE bool revealRecentProject(const QString &path);
    Q_INVOKABLE bool renameRecentProject(const QString &path, const QString &name);
    Q_INVOKABLE bool trashRecentProject(const QString &path, const QString &confirmedTrashPath);
    Q_INVOKABLE bool createProject(const QUrl &parent, const QString &name, int width, int depth, int seed,
                                   int baseHeight, int variation, int seaLevel, bool flat);
    Q_INVOKABLE bool copyProject(const QUrl &parent, const QString &name);
    Q_INVOKABLE bool copyLibraryAsset(const QString &id, const QString &destinationScope);
    Q_INVOKABLE bool renameAssetFolder(const QString &from, const QString &to);
    Q_INVOKABLE bool revealLibraryPath(const QString &folder = QString(), const QString &id = QString());
    Q_INVOKABLE QString libraryDeleteReason(const QString &id, const QString &folder = QString()) const;
    Q_INVOKABLE bool createAssetFolder(const QString &path);
    Q_INVOKABLE bool removeAssetFolder(const QString &path);
    Q_INVOKABLE bool moveLibraryAsset(const QString &id, const QString &folder);
    Q_INVOKABLE bool renameLibraryAsset(const QString &id, const QString &name);
    Q_INVOKABLE bool storePcgAsset(const QString &volumeId);
    const wb::CreationState &renderCreation() const {
        return m_creationPending ? *m_creationPending : m_parameterPending ? *m_parameterPending : m_world.creation;
    }
    explicit Editor(QObject *parent = nullptr);
    ~Editor() override;
    int tool() const { return m_tool; }
    void setTool(int v);
    int radius() const { return m_radius; }
    void setRadius(int v);
    int strength() const { return m_strength; }
    void setStrength(int v);
    int material() const { return m_material; }
    void setMaterial(int v);
    // Brush previews may overlap their own background rebuild, but no other
    // command can consume a half-generated world.
    bool assetBusy() const { return !m_pendingStrokes.empty() || paintBlocked(); }
    bool paintBlocked() const {
        return m_mapBusy || m_readingProject || m_creationBusy || m_assetsLoading || m_heightmapLoading || m_regionLoading;
    }
    bool regionBusy() const { return m_regionLoading; }
    int regionProgress() const;
    QString regionStatus() const;
    int regionColumnLimit() const { return wb::MaxHeightRegionColumns; }
    Q_INVOKABLE void cancelRegion();
    int assetProgress() const { return m_assetProgress; }
    QString assetStage() const { return m_assetStage; }
    QString assetLog() const { return m_assetLog.join('\n'); }
    QStringList defaultResourceSources() const;
    QVariantMap brushOptions() const;
    int brushShape() const { return m_brushOptions.shape; }
    double brushDecay() const { return m_brushOptions.falloff == 1 ? 0 : m_brushOptions.decay; }
    QVariantMap selection() const;
    bool selectionOnly() const { return m_selectionOnly; }
    void setSelectionOnly(bool value) {
        endStroke();
        m_selectionOnly = value;
        emit changed();
    }
    Q_INVOKABLE void setSelection(int minX, int minZ, int maxX, int maxZ);
    Q_INVOKABLE void clearSelection();
    Q_INVOKABLE bool adjustSelectedHeight(int offset);
    Q_INVOKABLE bool acceptsProjectDrop(const QList<QUrl> &urls) const;
    QRect selectionRect() const { return m_selection; }
    void setPreviewCenter(int x, int z);
    bool previewContains(int x, int z) const;
    QString meshUpdateSummary() const;
    Q_INVOKABLE void setBrushOption(const QString &name, const QVariant &value);
    Q_INVOKABLE void initializeResources();
    Q_INVOKABLE QUrl dialogFolder(const QString &key) const;
    Q_INVOKABLE void rememberDialogFolder(const QString &key, const QUrl &url, bool directory = false);
    Q_INVOKABLE void clearDefaultResources();
    QString resourceSummary() const;
    QString resourceDiagnostics() const;
    QVariantList sceneNodes() const;
    // A sequence read through a QML property can re-run its getter for each index.
    Q_INVOKABLE QVariantList sceneNodesSnapshot() const { return sceneNodes(); }
    Q_INVOKABLE QVariantList outlineGroups() const;
    Q_INVOKABLE bool setOutlineGroups(const QVariantList &groups);
    QVariantMap environmentDetails() const;
    Q_INVOKABLE bool setEnvironment(const QVariantMap &changes);
    Q_INVOKABLE void beginEnvironmentEdit();
    Q_INVOKABLE void endEnvironmentEdit(bool cancel = false);
    int seaLevel() const { return m_seaStart ? m_seaPending : m_world.seaLevel; }
    bool seaLevelEditing() const { return m_seaStart.has_value(); }
    Q_INVOKABLE void beginSeaLevelEdit();
    Q_INVOKABLE bool endSeaLevelEdit(bool cancel = false);
    void cancelSeaLevelEdit();
    Q_INVOKABLE bool setSeaLevel(int value);
    QVariantMap layerDetails() const;
    QVariantMap terrainDetails() const;
    QVariantMap surfaceTheme() const;
    Q_INVOKABLE bool applySurfaceTheme(const QVariantMap &theme);
    Q_INVOKABLE int resolveThemeMaterial(const QString &name);
    Q_INVOKABLE QString themeMaterialLabel(int material) const;
    Q_INVOKABLE void importHeightmap(const QUrl &url, bool mask = false);
    Q_INVOKABLE void setTerrainOption(const QString &key, const QVariant &value);
    Q_INVOKABLE void removeTerrain();
    Q_INVOKABLE void moveTerrain(int direction);
    Q_INVOKABLE void clearTerrainMask();
    Q_INVOKABLE void focusTerrain();
    Q_INVOKABLE void setTerrainOptions(const QVariantMap &values);
    Q_INVOKABLE void beginTerrainEdit();
    Q_INVOKABLE void endTerrainEdit(bool cancel = false);
    Q_INVOKABLE void setNodeVisible(const QString &id, bool visible);
    Q_INVOKABLE void addSculptLayer();
    Q_INVOKABLE void removeSculptLayer();
    Q_INVOKABLE void renameSculptLayer(const QString &name);
    Q_INVOKABLE void setActiveSculptLayer(const QString &id);
    bool canDragTerrain() const {
        if (paintBlocked() || m_stroke || m_terrainStart || m_creationStart || m_instanceGroupMove) return false;
        const int i=selectedTerrainIndex();
        return i>=0 && !m_world.heights.instances[i].tiled() && (!assetBusy() || !m_world.heights.instances[i].libraryOnly);
    }
    bool terrainEditing() const { return bool(m_terrainStart); }
    bool canResumeTerrainTransform() const {
        return !paintBlocked() && (terrainEditing() || canResumeNetworkDrag());
    }
    Q_INVOKABLE void setTerrainAxis(const QString &key, int value);
    QString structureMaterial() const { return m_world.palette[m_material].label(); }
    QString materialLabel() const;
    QVariantList materialProperties() const;
    QStringList resourceSources() const { return m_world.resourcePaths; }
    bool mcpEnabled() const;
    bool projectReadOnly() const { return !m_path.isEmpty() && !m_projectSession; }
    void setMcpEnabled(bool enabled);
    QString mcpConfiguration() const;
    QString mcpActivity() const;
    QString selectedNode() const { return m_selectedNode; }
    void setSelectedNode(const QString &node);
    QStringList selectedNodes() const;
    Q_INVOKABLE bool copyInstances(bool cut);
    Q_PROPERTY(bool canPasteInstances READ canPasteInstances NOTIFY placementChanged)
    bool canPasteInstances() const { return !m_instances.empty(); }
    Q_INVOKABLE bool pasteInstances();
    bool beginInstanceDuplicate();
    void finishInstanceDuplicate(QVector3D delta);
    bool hasMultipleSelection() const { return !m_secondaryNodes.isEmpty() && !m_selectedNode.isEmpty(); }
    bool canMoveInstanceGroup() const;
    QSet<QString> instanceMoveIds() const;
    static bool translateInstancePreview(wb::World &snapshot, const QSet<QString> &ids,
                                         QVector3D delta, QString &error);
    bool beginInstanceGroupMove();
    void previewInstanceGroupMove(QVector3D delta);
    void endInstanceGroupMove(bool cancel);
    Q_INVOKABLE void selectSceneNode(const QString &id, bool toggle);
    Q_INVOKABLE bool selectSceneNodes(const QStringList &ids);
    Q_INVOKABLE void deleteSceneNode();
    QObject *cameraController() const { return m_cameraController; }
    Q_PROPERTY(int terrainMemoryPercent READ terrainMemoryPercent WRITE setTerrainMemoryPercent NOTIFY changed)
    Q_PROPERTY(double physicalMemoryGiB READ physicalMemoryGiB CONSTANT)
    Q_PROPERTY(double terrainMemoryGiB READ terrainMemoryGiB NOTIFY changed)
    int terrainMemoryPercent() const { return m_terrainMemoryPercent; }
    double physicalMemoryGiB() const { return m_physicalMemoryBytes / 1073741824.; }
    double terrainMemoryGiB() const { return terrainMemoryBytes() / 1073741824.; }
    uint64_t terrainMemoryBytes() const { return wb::terrainMemoryBudget(m_physicalMemoryBytes, m_terrainMemoryPercent); }
    void setTerrainMemoryPercent(int percent);
    int exactRadiusChunks() const { return m_exactRadiusChunks; }
    void setExactRadiusChunks(int value);
    bool exactPreviewEnabled() const { return m_exactPreviewEnabled; }
    void setExactPreviewEnabled(bool value);
    Editor *assetInspector();
    Q_INVOKABLE void previewGraphTerrain(const QString &id,const QVariantMap &graph,const QString &node,double split,int edge=320,int mode=0,int opacity=75);
    Q_INVOKABLE bool showAssetPreview(const QString &id);
    bool inspectionOnly() const { return m_inspectionOnly; }
    bool creationBusy() const { return m_creationBusy; }
    bool creationCancellable() const { return m_creationCancellable; }
    int creationProgress() const { return m_creationControl ? m_creationControl->progress.load() : 0; }
    Q_INVOKABLE void cancelCreation() {
        if (m_creationCancellable && m_creationControl)
            m_creationControl->cancelled = true;
    }
    Q_INVOKABLE bool moveGraphNodes(const QString &id, bool terrain, const QVariantList &positions);
    Q_INVOKABLE QVariantList graphFrames(const QString &id, bool terrain) const;
    Q_INVOKABLE bool setGraphFrames(const QString &id, bool terrain, const QVariantList &frames,
                                    const QVariantList &positions);
    Q_INVOKABLE int requestFields(const QString &graphId, const QStringList &nodeIds, bool terrain);
    Q_INVOKABLE QVariantMap terrainGraph(const QString &id) const;
    Q_INVOKABLE QVariantList terrainTypes() const;
    Q_INVOKABLE bool stageTerrain(const QString &id,const QVariantMap &graph);
    Q_INVOKABLE bool tileTerrain(const QString &id, int columns, int rows);
    Q_INVOKABLE bool terrainPending(const QString &id) const;
    Q_INVOKABLE QVariantMap graphBuildStates(const QString &id, bool terrain) const;
    Q_INVOKABLE void generateTerrain(const QString &id, const QVariantMap &graph, int style = 0,int edge=0);
    Q_INVOKABLE void cancelTerrainGeneration();
    Q_INVOKABLE void chooseTerrainBitmap(const QString &id,const QString &node,const QUrl &file,bool embed=false);
    Q_INVOKABLE void exportTerrainBitmap(const QString &id,const QString &node,const QUrl &file,int mode);
    Q_INVOKABLE bool exportTerrainImage(const QString &id, const QUrl &url);
    Q_INVOKABLE bool createLandscapeMaterial(int style);
    Q_INVOKABLE QString pcgPreview(const QString &graphId, const QString &nodeId,
                                   const QString &volumeId = QString()) const;
    Q_INVOKABLE QVariantMap assetSlice(const QString &id, int y, bool classified = false);
    QVariantMap creationState() const;
    QStringList sceneWarnings() const {
        return m_world.generated ? m_world.generated->diagnostics : QStringList{};
    }
    QVariantMap creationDetails() const;
    QVariantList pcgNodeTypes() const { return wb::pcgNodeCatalog().toVariantList(); }
    Q_INVOKABLE bool creationEdit(const QString &action, const QVariantMap &data);
    Q_INVOKABLE bool beginCreationParameterEdit(bool instancePose = false);
    Q_INVOKABLE bool previewCreationParameter(const QString &action, const QVariantMap &data);
    Q_INVOKABLE void endCreationParameterEdit(bool cancel = false);
    Q_INVOKABLE QVariantMap graphData(const QString &id) const;
    Q_INVOKABLE QVariantMap assetData(const QString &id) const;
    Q_INVOKABLE QVariantMap caveAnalysis(const QString &id);
    Q_INVOKABLE bool creationFile(const QString &action, const QString &id, const QUrl &url);
    QString placementAsset() const { return m_placementAsset; }
    Q_INVOKABLE void beginPlacement(const QString &id) {
        m_placementAsset = id;
        setTool(-1);
        emit changed();
    }
    Q_INVOKABLE bool placeAt(int x, int y, int z);
    bool canResumeNetworkDrag() const;
    Q_INVOKABLE void beginCreationTransform();
    void previewCreationTransform(const QVariantMap &changes);
    Q_INVOKABLE void endCreationTransform(bool cancel = false);
    Q_INVOKABLE QVariantList rangeDependencies(const QString &id) const;
    QVariantList pcgGraphs() const;
    Q_INVOKABLE QVariantList colorMappings(const QString &detailsFor = QString()) const;
    Q_INVOKABLE QString mappingTone(const QString &block) const;
    Q_INVOKABLE QString mappingThumbnail(const QString &block) const;
    Q_INVOKABLE QVariantList mappingSources();
    Q_INVOKABLE bool startMappingJob(const QString &assetId, const QString &action, const QString &sourceId);
    Q_INVOKABLE void cancelMappingJob();
    bool mappingBusy() const { return bool(m_mappingStop); }
    QString mappingMessage() const { return m_mappingMessage; }
    QString mappingTarget() const { return m_mappingTarget; }
    bool mappingSourcesLoading() const { return bool(m_mappingListStop); }
    Q_INVOKABLE QVariantMap mappingMaterial(const QVariantMap &row) const;
    Q_INVOKABLE QVariantList mappingCandidates(const QString &graphId,const QString &nodeId) const;
    Q_INVOKABLE QVariantList mappingGraphs() const;
    QVariantList pcgVolumes() const;
    QVariantList structureAssets() const;
    QVariantList assetPresets() const;
    Q_INVOKABLE bool placeRoad(int x, int z, const QString &from = {});
    Q_INVOKABLE bool connectRoadNodes(const QString &from, const QString &to);
    QVariantList waterNodes() const;
    QVariantList waterEdges() const;
    Q_INVOKABLE bool placeWater(int x,int y,int z,bool lake=false,const QString &profileId={},bool excludeSea=false);
    Q_INVOKABLE bool connectWater(const QString &from,const QString &to,const QString &mode="auto");
    Q_INVOKABLE QVariantMap createGraphMacro(const QVariantMap &request);
    Q_INVOKABLE QVariantList graphMacros(bool terrain) const;
    Q_INVOKABLE bool storeGraphMacro(const QVariantMap &definition,bool replace=false);
    Q_INVOKABLE bool removeGraphMacro(const QString &id);
    Q_INVOKABLE bool exportGraphMacro(const QVariantMap &definition,const QUrl &file);
    Q_INVOKABLE QVariantMap importGraphMacro(const QUrl &file,bool terrain);
    Q_SIGNAL void macroLibraryChanged();
    Q_INVOKABLE QString themeBlockName(int index) const;
    QVariantList caveMarkers() const;
    Q_INVOKABLE bool splitMixedGraph(const QString &id);
    Q_INVOKABLE bool createPcgGraph(const QString &name = QString(), bool surfaceMaterial = false);
    Q_INVOKABLE bool addPcgVolume(const QString &graphId = QString());
    Q_INVOKABLE bool connectPcgNodes(const QString &graphId, const QString &fromNode, const QString &fromPort,
                                     const QString &toNode, const QString &toPort);
    Q_INVOKABLE bool importStructureAsset(const QUrl &url);
    Q_INVOKABLE bool saveAssetPreset(const QString &assetId, const QUrl &url);
    Q_INVOKABLE bool placeAssetInstance(const QString &assetId, int x = 0, int y = 0, int z = 0);
    Q_INVOKABLE QString createRiverProfile(const QString &folder = {},const QVariantMap &settings = {});
    Q_INVOKABLE QVariantMap riverProfile(const QString &id) const;
    Q_INVOKABLE bool addCaveMarker(const QString &assetId, const QString &kind, int x, int y, int z);
    Q_INVOKABLE QVariantMap evaluatePcg(const QString &graphId, double x, double z) const;
    Q_INVOKABLE QString shortcutType(const QString &action) const;
    Q_INVOKABLE bool validShortcut(const QString &action, const QString &sequence) const;
    Q_INVOKABLE QString mouseShortcut(int buttons, int modifiers) const;
    Q_INVOKABLE QString shortcutLabel(const QString &sequence) const;
    Q_INVOKABLE bool canShareShortcut(const QString &a, const QString &b) const;
    Q_INVOKABLE QString shortcut(const QString &action) const;
    Q_INVOKABLE void setShortcut(const QString &action, const QString &sequence);
    Q_INVOKABLE void resetShortcuts();
    Q_INVOKABLE QVariantList shortcutPresets() const;
    Q_INVOKABLE bool hasCustomShortcuts() const;
    Q_INVOKABLE bool selectCustomShortcuts();
    Q_INVOKABLE bool importShortcuts(const QUrl &url);
    Q_INVOKABLE bool exportShortcuts(const QUrl &url);
    QString language() const {return m_language.current();}
    QVariantList languages() const {return m_language.menu();}
    void setLanguage(const QString &code) {if(m_language.select(code))emit languageChanged();}
    bool shortcutRecording() const { return m_shortcutRecording; }
    void setShortcutRecording(bool recording);
    bool eventFilter(QObject *object, QEvent *event) override;
    void setCameraController(QObject *controller) {
        m_cameraController = controller;
        emit changed();
    }
    double lastPlacementGenerationMs() const { return m_placementGenerationMs; }
    uint64_t revision() const { return m_revision; }
    // A target selection invalidates pending commands, but does not change
    // terrain geometry. Only bridge a contiguous run of those revisions.
    bool matchesIconTerrainRevision(uint64_t source) const {
        return source == m_revision || (m_lastTargetRevision == m_revision &&
               source >= m_firstTargetRevision && source < m_revision);
    }
    bool commandBusy() const {
        return m_instanceGroupMove.has_value() || !m_dragInstances.empty() || bool(m_stroke) || bool(m_terrainStart) || bool(m_creationStart) || bool(m_environmentStart) || bool(m_seaStart) ||
               bool(m_parameterStart) || (m_structureEditor && m_structureEditor->gestureActive()) || assetBusy();
    }
    QJsonObject worldInfo() const;
    QJsonObject executeTool(const QString &name, const QJsonObject &args);
    Q_INVOKABLE QVariantList blockCatalog(const QString &filter = QString()) const;
    Q_INVOKABLE void selectBlock(const QString &name);
    Q_INVOKABLE void setBlockProperty(const QString &key, const QString &value);
    Q_INVOKABLE void importResource(const QUrl &url, bool overlay);
    Q_INVOKABLE void removeResource(int index);
    Q_INVOKABLE void copyMcpConfiguration();
    bool modified() const {
        return !m_pendingStrokes.empty() || m_strokeChanged || bool(m_terrainStart) || bool(m_creationStart) || bool(m_environmentStart) || bool(m_seaStart) ||
               !m_savedTerrainDrafts.isEmpty() || m_state != m_savedState || m_resourceRevision != m_savedResourceRevision;
    }
    bool canUndo() const { return m_cursor > 0 || canUndoPendingTransform(); }
    bool canRedo() const { return m_pendingStrokes.empty() && m_cursor < int(m_history.size()); }
    int surfaceView() const {return m_surfaceView;}
    void setSurfaceView(int mode);
    bool meshBusy() const {
        return !m_pendingStrokes.empty() || m_meshActive || !m_dirty.empty() || m_farDirty || m_interactiveMesh ||
               (m_scene && m_scene->provisional);
    }
    QString terrainUpdateStatus() const;
    bool exportBusy() const { return m_exportActive; }
    int exportProgress() const { return m_exportProgress; }
    QString projectName() const;
    bool generatingTerrain() const { return bool(m_generationStop); }
    QString projectPath() const { return m_path; }
    QString status() const { return m_status; }
    QString sceneStats() const;
    const wb::World &world() const { return m_world; }
    const wb::World &pickWorld() const { return m_soloWorld ? *m_soloWorld : m_world; }
    bool terrainSolo() const { return m_terrainSolo; }
    void setTerrainSolo(bool enabled);
    void refreshTerrainSolo();
    std::shared_ptr<const wb::MeshScene> scene() const { return m_scene; }
    struct RecentStamp {
        uint64_t revision = 0;
        int x = 0, z = 0, radius = 0;
    };
    const auto &recentStamps() const { return m_recentStamps; }
    bool interactiveSurface() const {
        return m_strokeChanged || m_interactiveMesh || m_creationStart || m_instanceGroupMove || m_parameterStart;
    }
    void beginStroke();
    void stamp(const wb::Hit &hit, bool reverse);
    void endStroke(bool interactive = false);
    Q_INVOKABLE void undo();
    Q_INVOKABLE void redo();
    Q_INVOKABLE void newWorld();
    Q_INVOKABLE bool createWorld(int width, int seed, int baseHeight, int variation, int seaLevel, bool flat,
                                 int depth = 0);
    Q_INVOKABLE bool save(const QUrl &url = QUrl());
    Q_INVOKABLE bool open(const QUrl &url);
    Q_INVOKABLE bool openInteractive(const QUrl &url);
    Q_INVOKABLE bool importMinecraft(const QUrl &folder, const QUrl &parent, const QString &name,
                                     const QVariantMap &options);
    Q_INVOKABLE QVariantMap minecraftReport() const;
    Q_INVOKABLE void cancelMinecraftImport();
    std::shared_ptr<std::atomic_bool> m_mapCancel;
    Q_INVOKABLE bool projectFrameReady() const;
    Q_INVOKABLE int projectMeshProgress() const;
    Q_INVOKABLE void exportWorld(const QUrl &parent, const QString &name, bool selectedArea = false);
    Q_INVOKABLE void cancelExport();
    QVariantMap fullRender() const;
    Q_INVOKABLE bool renderFullMap(const QUrl &path, int width = 1280, int height = 720, int samples = 4);
    Q_INVOKABLE void cancelFullRender();
  signals:
    void layoutRestored();
    void fieldsReady(int ticket, QVariantMap urls);
    void terrainCreated(QString id);
    void generationChanged();
    void terrainBuildProgress(int percent,QString message);
    void terrainBuildFinished(bool success,QString message);
    void assetThumbnailReady(const QString &id, const QString &key, const QString &url);
    void changed();
    void mcpActivityChanged();
    void creationProgressChanged();
    void placementChanged();
    void surfaceViewChanged();
    void meshStatusChanged();
    void shortcutsChanged();
    void languageChanged();
    void shortcutRecordingChanged();
    void shortcutCaptured(const QString &sequence);
    void sceneChanged();
    void worldReset();
    void librarySelectionChanged();
    void assetLocationRequested(const QString &id);
    void failure(const QString &message);
    void exported(const QString &path);
    void exportStarted(const QString &path, bool selection);
    void exportAdvanced(int chunks, int total);
    void exportFinished(bool success, const QString &message);
    void catalogChanged();
    void mappingJobChanged();
    void mappingSourcesChanged();
    void assetProgressChanged();
    void projectOpening(QString name);
    void projectStage(int percent, QString message);
    void projectReadFinished(bool success);
    void resourceLoadStarted();
    void resourceLoadFinished(bool success);
    void resourceSetupRequested();
    void regionProgressChanged();
    void fullRenderChanged();
    void strokeFinishing();
    void brushPreviewChanged();
    void seaLevelEditCancelled();

  private:
    uint64_t m_firstTargetRevision = 0, m_lastTargetRevision = 0;
    void advanceTargetRevision() {
        if (m_lastTargetRevision != m_revision) m_firstTargetRevision = m_revision;
        m_lastTargetRevision = ++m_revision;
    }
    void initializeFullRender();
    bool startFullRender(const QUrl &path, int width, int height, int samples, QString &error);
    struct FullRenderControl {
        std::atomic_bool cancel{false};
        std::atomic_int progress{0};
        std::unique_ptr<QTemporaryDir> temporary;
    };
    std::shared_ptr<FullRenderControl> m_fullRenderControl;
    QFutureWatcher<wb::FullMapRenderResult> m_fullRenderWatcher;
    QTimer m_fullRenderTimer;
    QVariantMap m_fullRenderInfo{{"state", "idle"}, {"busy", false}, {"progress", 0}};
    Language m_language;
    bool m_shortcutRecording = false;
    QVariantMap currentBindings() const;
    bool applyBindings(const QVariantMap &bindings);
    bool m_finishingStroke = false;
    bool startHeightRegion(const QRect &area, int offset, QString &error);
    QJsonObject regionJobInfo() const;
    void dirtyAll();
    struct CreationDelta {
        std::set<int> equalPages;
        std::set<int> heightPages;
        std::vector<int> paintPages;
        bool ready = false;
    };
    static void compareGeneration(const std::shared_ptr<const wb::GeneratedCreation> &before,
                                  const wb::World &world, CreationDelta &delta, const std::atomic_bool &stop);
    void dirtyCreation(const std::shared_ptr<const wb::GeneratedCreation> &before,
                       const CreationDelta *delta = nullptr);
    void invalidateTerrainBounds(QRectF bounds);
    bool dirtyCommand(const wb::Command &command, bool forward = true, bool publishLibrary = false,
                      uint64_t previousState = 0);
    void rememberGeneration(uint64_t state, const std::shared_ptr<const wb::GeneratedCreation> &generated,
                            bool keepScene);
    void queueEditMesh();
    void startMesh();
    void resetHistory();
    void pushCommand(wb::Command command, bool notify = true);
    void appendCommand(wb::Command command);
    void loadResources(const QStringList &paths, bool restoring = false, bool rememberDefault = false);
    void reportAssetProgress(int progress, const QString &message);
    static QString resourceFingerprint(const QStringList &paths);
    void saveBrushProfile();
    void restoreBrushProfile();
    void initializeTerrainImporter();
    bool placeGraphVolume(const QString &graphId, QVector3D center);
    bool prepareLibraryNames(wb::CreationState &creation, std::vector<wb::TerrainInstance> &terrains,
                             bool migrate, QString &error) const;
    int selectedTerrainIndex() const;
    bool changeTerrain(int index,const QJsonObject &patch,QString &error);
    QJsonObject terrainScaleInfo(const wb::TerrainInstance &instance) const;
    void commitTerrain(std::vector<wb::TerrainInstance> next, const QString &label, const QString &createdId={});
    void commitLayers(std::vector<wb::SculptLayer> next, const QString &label);
    std::unique_ptr<StructureEditor> m_structureEditor;
    std::unique_ptr<Editor> m_assetInspector;
    bool m_inspectionOnly = false;
    QString m_sharedLibraryPath, m_globalLibraryPath, m_projectContentPath, m_lastLibraryImportId;
    bool adoptProjectLibrary(const QString &projectPath, const QString &projectRoot = {});
    void rememberProject(const QString &path);
    bool inspectRecentProject(const QString &path, SceneBook &book, QString &error) const;
    bool changeRecentProject(const QString &path, const QString &name, bool trash, const QString &confirmedTrashPath);
    void captureProjectThumbnail(const QString &path);
    void grabSavedScene(const QString &path, quint64 ticket, int attempts);
    quint64 m_captureTicket = 0;
    QHash<QString,quint64> m_sceneCoverVersions;
    QSet<QString> m_pendingCoverCopies;
    QSharedPointer<class QQuickItemGrabResult> m_projectGrab;
    bool writeDirectoryProject(const QUrl &parent, const QString &name, const wb::World &world,
                               bool copyContent);
    QJsonObject m_sharedCatalog;
    std::shared_ptr<std::atomic_bool> m_mappingStop, m_mappingListStop;
    QString m_mappingTarget, m_mappingMessage;
    bool m_applyingMapping = false;
    QHash<QString, bool> m_mappingSourceCache;
    mutable QCache<QString, QString> m_mappingTiles{384};
    mutable std::weak_ptr<const wb::AssetLibrary> m_mappingTilePack;
    QTimer m_libraryRetry;
    bool m_libraryScanning = false, m_libraryRescan = false;
    quint64 m_libraryRefreshEpoch = 0;
    void applyLibraryCatalog(const QJsonObject &catalog);
    QHash<QString, QString> m_loadedLibraryVersions;
    QSet<QString> m_ownedLibraryIds;
    void initializeSharedLibrary();
    bool publishLibraryChanges(const wb::World &before, const wb::World &after, QString &error, bool migrate = false, const QString &undoTerrainId={});
    bool writeLibraryMetadata(const QString &id, const QString &key, const QString &value);
    static wb::World libraryPayload(const wb::World &world, const QString &id);
    QString libraryThumbnailKey(const QJsonObject &row) const;
    static QString renderLibraryThumbnail(const wb::World &world, const QString &id);
    static QJsonObject libraryRow(const wb::World &world, const QString &id);
    void displayRelief(wb::TerrainInstance terrain);
    std::shared_ptr<std::atomic_bool> m_reliefStop;
    QString m_inspectionId;
    QCache<QString, QString> m_thumbnailCache{256};
    QSet<QString> m_pendingThumbnails;
    quint64 m_thumbnailGeneration = 0;
    std::shared_ptr<const wb::CaveAnalysis> cachedCaveAnalysis(const QString &id, bool retryCancelled = false);
    std::shared_ptr<const wb::CaveAnalysis> m_caveCache;
    wb::StructureAsset m_caveAsset;
    std::vector<wb::CaveMarker> m_caveMarkers;
    double m_placementGenerationMs = 0;
    mutable uint64_t m_creationSummaryRevision = 0;
    mutable std::weak_ptr<const wb::GeneratedCreation> m_creationSummaryGeneration;
    mutable QVariantMap m_creationSummary;
    bool m_libraryNeedsSetup = false;
    QString m_selectedLibraryAsset;
    mutable uint64_t m_libraryRevision = 0;
    mutable QVariantList m_libraryRows, m_referenceRows;
    struct CreationControl {
        std::atomic_bool cancelled{false};
        std::atomic_int progress{0};
    };
    std::shared_ptr<CreationControl> m_creationControl;
    bool m_creationBusy = false, m_creationCancellable = false;
    bool prepareCreation(wb::World &candidate, QString &error, bool cancellable = true,
                         bool reuseMaterials = false, bool reuseScatter = false, QRect terrainDirty = {},
                         CreationDelta *delta = nullptr, const wb::CreationState *previousLayers = nullptr);
    static wb::TerrainInstance importedTerrain(const wb::World &world, const QString &fileName,
                                               std::shared_ptr<const wb::HeightmapData> image);
    bool commitCreation(wb::CreationState next, const QString &label,
                        const std::vector<wb::TerrainInstance> *terrains = nullptr,const QString &createdId={});
    std::shared_ptr<const wb::CreationState> m_creationStart;
    std::shared_ptr<const wb::CreationState> m_parameterStart, m_parameterPending;
    bool m_instanceParameterEdit = false;
    bool m_previewingParameter = false;
    std::shared_ptr<const wb::CreationState> m_creationPending;
    QString m_placementAsset;
    std::shared_ptr<const std::vector<wb::TerrainInstance>> m_terrainStart;
    std::shared_ptr<const wb::Environment> m_environmentStart;
    std::optional<int> m_seaStart;
    int m_seaPending = 12;
    std::set<int> desiredChunks() const;
    wb::BrushOptions m_brushOptions;
    int m_fieldTicket = 0;
    QJsonObject m_terrainJob{{"state","idle"},{"busy",false},{"progress",0}};
    std::shared_ptr<std::atomic_bool> startTerrainJob(const QString &kind,const QString &id);
    std::shared_ptr<std::atomic_bool> m_fieldStop, m_generationStop;
    wb::World m_world;
    std::shared_ptr<const wb::MeshScene> m_scene;
    std::unique_ptr<wb::TerrainStroke> m_stroke;
    struct StrokeResult {
        std::shared_ptr<wb::World> world;
        QString error;
        uint64_t revision;
        size_t basePaletteSize;
        CreationDelta delta;
    };
    std::vector<wb::Command> m_pendingStrokes;
    std::shared_ptr<const wb::CreationState> instanceCreationStart() const;
    std::shared_ptr<const std::vector<wb::TerrainInstance>> instanceTerrainStart() const;
    void queueInstanceTransform(wb::Command move);
    static bool hasProjectedVoxels(const wb::World &world);
    size_t m_pendingTransforms = 0;
    bool canUndoPendingTransform() const;
    void publishTransformRedo();
    std::vector<wb::Command> m_pendingTransformRedo;
    QTimer m_strokeTimer;
    QFutureWatcher<StrokeResult> m_strokeWatcher;
    std::shared_ptr<std::atomic_bool> m_strokeCancel;
    void startStrokeGeneration();
    void finishStrokeGeneration();
    bool m_terrainSolo = false;
    std::shared_ptr<const wb::World> m_soloWorld;
    struct Entry {
        wb::Command command;
        uint64_t before, after;
        QString layoutKey;
        QJsonObject oldPositions, newPositions;
        QString draftId, draftLibrary;
        QJsonObject draftBefore, draftAfter;
        std::shared_ptr<wb::World> swapWorld;
        std::optional<QJsonObject> swapLayout;
        size_t retainedBytes = 0;
    };
    // Only uncommitted library drafts need an explicit flush. Placed instances
    // are already part of the project snapshot.
    QHash<QString,QJsonObject> m_savedTerrainDrafts;
    bool flushTerrainDrafts();
    bool applyTerrainDraft(const Entry &entry, bool forward);
    QString layoutKey(const QString &id,bool terrain) const;
    QString outlineLayoutKey() const;
    void trackOutlinePath();
    QMetaObject::Connection m_outlinePathConnection;
    bool applySceneSelection(QStringList ids);
    bool commitLocalLayout(const QString &key, const QJsonObject &previous, const QJsonObject &next);
    QJsonObject graphLayout(const QString &key) const;
    bool commitGraphLayout(const QString &id, bool terrain, const QVariantList &positions,
                           const QVariantList *frames);
    QVariantMap positionedGraph(QJsonObject graph,bool terrain) const;
    void storePositions(const QString &key,const QJsonObject &positions);
    mutable QHash<QString,QJsonObject> m_positions;
    QTimer m_layoutTimer;
    QSet<QString> m_pendingPositions;
    void flushPositions();
    bool m_mapBusy = false;
    bool runMapChange(const QString &title, std::function<bool(wb::World &,QString &)> edit,bool background);
    void swapMapState(Entry &entry, bool redo);
    void trimHistory();
    std::vector<Entry> m_history;
    struct RecentGeneration {
        uint64_t state, resources, cost;
        std::shared_ptr<const wb::GeneratedCreation> generated;
        std::shared_ptr<const wb::MeshScene> scene;
    };
    std::vector<RecentGeneration> m_recentGenerations;
    int m_cursor = 0, m_tool = 0, m_radius = 4, m_strength = 1, m_material = wb::Stone, m_exportProgress = 0;
    uint64_t m_state = 0, m_savedState = 0, m_nextState = 1, m_meshSerial = 0, m_epoch = 0, m_jobEpoch = 0;
    bool m_strokeChanged = false;
    unsigned m_strokeSamples = 0;
    std::array<RecentStamp,16> m_recentStamps{};
    unsigned m_stampCursor = 0;
    bool m_jobBrushPreview = false;
    QString m_path, m_status = "正在准备地形…";
    std::unique_ptr<wb::ProjectSession> m_projectSession;
    QString m_resourceWarning;
    std::set<int> m_dirty;
    int m_previewX = 0, m_previewZ = 0;
    bool m_farDirty = true, m_farAllDirty = true;
    // Complete preview snapshots can lag within the same gesture, but never
    // cross a gesture boundary or replace a final authoritative revision.
    bool m_rejectStaleMeshes = false;
    uint64_t m_gesture = 0, m_jobGesture = 0;
    std::set<int> m_jobDirty;
    std::vector<QRect> m_jobFarRegions;
    // Color pages and individual contacts cannot change the terrain silhouette.
    std::set<int> m_colorPages, m_jobColorPages, m_colorColumns, m_jobColorColumns;
    bool m_jobAllFar = false;
    std::shared_ptr<std::atomic_bool> m_meshCancel;
    std::shared_ptr<std::atomic_int> m_surfaceCompleted;
    int m_surfaceTotal = 0;
    QString m_surfaceFailure;
    QTimer m_surfaceProgressTimer;
    std::vector<QRect> m_farRegions;
    QRect m_selection;
    bool m_selectionOnly = false;
    int m_surfaceView=0;
    QTimer m_meshTimer;
    QFutureWatcher<std::shared_ptr<wb::MeshScene>> m_meshWatcher;
    QThreadPool m_surfaceWorkers;
    QFutureWatcher<wb::ExportResult> m_exportWatcher;
    struct AssetResult {
        std::shared_ptr<wb::World> mapped;
        uint64_t revision=0;
        std::shared_ptr<const wb::AssetLibrary> library;
        std::vector<std::shared_ptr<const wb::BlockModel>> models;
        QString error;
    };
    QFutureWatcher<AssetResult> m_assetWatcher;
    struct HeightmapResult {
        std::shared_ptr<const wb::HeightmapData> image;
        QString error, fileName, targetId;
        bool mask = false;
    };
    QFutureWatcher<HeightmapResult> m_heightmapWatcher;
    struct RegionControl {
        std::atomic_bool cancelled{false};
        std::atomic_int done{0}, total{1};
    };
    QFutureWatcher<wb::HeightRegionResult> m_regionWatcher;
    QTimer m_regionTimer;
    std::shared_ptr<RegionControl> m_regionControl;
    uint64_t m_regionRevision = 0;
    uint64_t m_regionResultRevision = 0;
    QString m_regionId, m_regionState = "idle", m_regionError;
    int m_regionChanged = 0, m_regionClipped = 0;
    bool m_regionLoading = false;
    bool m_heightmapLoading = false;
    std::unique_ptr<McpServer> m_mcp;
    uint64_t m_revision = 1, m_resourceRevision = 0, m_savedResourceRevision = 0;
    QString m_selectedNode = "terrain-foundation";
    struct InstanceClipboard {
        std::vector<wb::AssetPreset> presets;
        std::vector<wb::PcgVolume> volumes;
        std::vector<wb::TerrainInstance> terrains;
        int offset = 0;
        bool empty() const { return presets.empty() && volumes.empty() && terrains.empty(); }
    } m_instances, m_dragInstances;
    struct InstanceGroupMove {
        QSet<QString> ids;
        uint64_t revision;
        QVector3D delta;
        QSet<QString> terrainIds;
        QRectF terrainBounds;
    };
    std::optional<InstanceGroupMove> m_instanceGroupMove;
    mutable QStringList m_groupMoveSecondary;
    mutable QString m_groupMovePrimary;
    mutable uint64_t m_groupMoveRevision = 0;
    mutable QSet<QString> m_groupMoveIds;
    InstanceClipboard selectedInstances() const;
    bool insertInstances(const InstanceClipboard &clip, QVector3D delta, const QString &label);
    QStringList m_secondaryNodes;
    QPointer<QObject> m_cameraController;
    bool m_restoringAssets = false;
    bool m_rememberDefault = false;
    int m_assetProgress = 0;
    QString m_assetStage;
    QStringList m_assetLog;
    std::shared_ptr<const wb::AssetLibrary> m_defaultAssets;
    QString m_defaultFingerprint, m_loadingFingerprint;
    struct ProjectRead;
    bool beginOpen(const QUrl &url, bool interactive, const QString &requestedScene = {});
    bool finishOpen(ProjectRead &read);
    bool m_readingProject = false;
    bool m_streamingJob = false;
    bool m_assetsLoading = false, m_meshActive = false, m_exportActive = false;
    bool m_interactiveMesh = false;
    // A released transform still needs its last preview until the derived
    // snapshot arrives. Do not start an obsolete exact reconstruction.
    bool terrainPreviewPending() const {
        return m_interactiveMesh || std::any_of(m_pendingStrokes.begin(),m_pendingStrokes.end(),
            [](const auto &edit){return bool(edit.terrainAfter);});
    }
    const uint64_t m_physicalMemoryBytes = wb::physicalMemoryBytes();
    int m_terrainMemoryPercent = 50;
    uint64_t m_jobMemoryBudget = 0;
    int m_exactRadiusChunks = 4;
    bool m_exactPreviewEnabled = true;
    std::atomic_bool m_cancelExport = false;
};
