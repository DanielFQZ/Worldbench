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

class Editor : public QObject {
    Q_OBJECT
    friend class StructureEditor;
    Q_PROPERTY(StructureEditor *structureEditor READ structureEditor CONSTANT)
    Q_PROPERTY(bool shortcutRecording READ shortcutRecording WRITE setShortcutRecording NOTIFY shortcutRecordingChanged)
    Q_PROPERTY(int tool READ tool WRITE setTool NOTIFY changed)
    Q_PROPERTY(int radius READ radius WRITE setRadius NOTIFY changed)
    Q_PROPERTY(int strength READ strength WRITE setStrength NOTIFY changed)
    Q_PROPERTY(QVariantList libraryAssets READ libraryAssets NOTIFY changed)
    Q_PROPERTY(int material READ material WRITE setMaterial NOTIFY changed)
    Q_PROPERTY(bool modified READ modified NOTIFY placementChanged)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY placementChanged)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY placementChanged)
    Q_PROPERTY(bool meshBusy READ meshBusy NOTIFY placementChanged)
    Q_PROPERTY(QString terrainUpdateStatus READ terrainUpdateStatus NOTIFY placementChanged)
    Q_PROPERTY(bool exportBusy READ exportBusy NOTIFY changed)
    Q_PROPERTY(QVariantMap fullRender READ fullRender NOTIFY fullRenderChanged)
    Q_PROPERTY(int exportProgress READ exportProgress NOTIFY changed)
    Q_PROPERTY(QString projectName READ projectName NOTIFY changed)
    Q_PROPERTY(QString projectPath READ projectPath NOTIFY changed)
    Q_PROPERTY(bool projectReadOnly READ projectReadOnly NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY placementChanged)
    Q_PROPERTY(QString sceneStats READ sceneStats NOTIFY placementChanged)
    Q_PROPERTY(Editor *assetInspector READ assetInspector CONSTANT)
    Q_PROPERTY(bool creationBusy READ creationBusy NOTIFY changed)
    Q_PROPERTY(int creationProgress READ creationProgress NOTIFY changed)
    Q_PROPERTY(bool creationCancellable READ creationCancellable NOTIFY changed)
    Q_PROPERTY(bool assetBusy READ assetBusy NOTIFY changed)
    Q_PROPERTY(bool commandBusy READ commandBusy NOTIFY placementChanged)
    Q_PROPERTY(bool regionBusy READ regionBusy NOTIFY changed)
    Q_PROPERTY(int regionProgress READ regionProgress NOTIFY regionProgressChanged)
    Q_PROPERTY(QString regionStatus READ regionStatus NOTIFY regionProgressChanged)
    Q_PROPERTY(int regionColumnLimit READ regionColumnLimit CONSTANT)
    Q_PROPERTY(int assetProgress READ assetProgress NOTIFY assetProgressChanged)
    Q_PROPERTY(QString assetStage READ assetStage NOTIFY assetProgressChanged)
    Q_PROPERTY(QString assetLog READ assetLog NOTIFY assetProgressChanged)
    Q_PROPERTY(QStringList defaultResourceSources READ defaultResourceSources NOTIFY changed)
    Q_PROPERTY(QVariantMap brushOptions READ brushOptions NOTIFY changed)
    Q_PROPERTY(QString meshUpdateSummary READ meshUpdateSummary NOTIFY placementChanged)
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
    Q_PROPERTY(QString mcpActivity READ mcpActivity NOTIFY changed)
    Q_PROPERTY(QString selectedNode READ selectedNode WRITE setSelectedNode NOTIFY changed)
    Q_PROPERTY(bool terrainSolo READ terrainSolo WRITE setTerrainSolo NOTIFY changed)
    Q_PROPERTY(QObject *cameraController READ cameraController NOTIFY changed)
    Q_PROPERTY(int exactRadiusChunks READ exactRadiusChunks WRITE setExactRadiusChunks NOTIFY changed)
    Q_PROPERTY(bool exactPreviewEnabled READ exactPreviewEnabled NOTIFY changed)
    Q_PROPERTY(QVariantMap creationState READ creationState NOTIFY placementChanged)
    Q_PROPERTY(QVariantMap creationDetails READ creationDetails NOTIFY placementChanged)
    Q_PROPERTY(QVariantList pcgNodeTypes READ pcgNodeTypes CONSTANT)
    Q_PROPERTY(QString placementAsset READ placementAsset NOTIFY changed)
    Q_PROPERTY(bool roadPlacement READ roadPlacement NOTIFY changed)
    Q_PROPERTY(QVariantList pcgGraphs READ pcgGraphs NOTIFY changed)
    Q_PROPERTY(QVariantList pcgVolumes READ pcgVolumes NOTIFY changed)
    Q_PROPERTY(QVariantList structureAssets READ structureAssets NOTIFY changed)
    Q_PROPERTY(QVariantList assetPresets READ assetPresets NOTIFY placementChanged)
    Q_PROPERTY(QVariantList roadNodes READ roadNodes NOTIFY changed)
    Q_PROPERTY(QVariantList roadEdges READ roadEdges NOTIFY changed)
    Q_PROPERTY(QVariantList caveMarkers READ caveMarkers NOTIFY changed)
  public:
    StructureEditor *structureEditor();
    QVariantList libraryAssets() const;
    Q_INVOKABLE QString assetThumbnail(const QString &id, const QString &key) const;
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
    bool assetBusy() const {
        return m_creationBusy || m_assetsLoading || m_heightmapLoading || m_regionLoading;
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
    bool terrainEditing() const { return bool(m_terrainStart); }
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
    Q_INVOKABLE bool showAssetPreview(const QString &id);
    bool inspectionOnly() const { return m_inspectionOnly; }
    bool creationBusy() const { return m_creationBusy; }
    bool creationCancellable() const { return m_creationCancellable; }
    int creationProgress() const { return m_creationControl ? m_creationControl->progress.load() : 0; }
    Q_INVOKABLE void cancelCreation() {
        if (m_creationCancellable && m_creationControl)
            m_creationControl->cancelled = true;
    }
    Q_INVOKABLE QString pcgPreview(const QString &graphId, const QString &nodeId,
                                   const QString &volumeId = QString()) const;
    Q_INVOKABLE QVariantMap assetSlice(const QString &id, int y, bool classified = false);
    QVariantMap creationState() const;
    QVariantMap creationDetails() const;
    QVariantList pcgNodeTypes() const { return wb::pcgNodeCatalog().toVariantList(); }
    Q_INVOKABLE bool creationEdit(const QString &action, const QVariantMap &data);
    Q_INVOKABLE bool beginCreationParameterEdit();
    Q_INVOKABLE bool previewCreationParameter(const QString &action, const QVariantMap &data);
    Q_INVOKABLE void endCreationParameterEdit(bool cancel = false);
    Q_INVOKABLE QVariantMap graphData(const QString &id) const;
    Q_INVOKABLE QVariantMap assetData(const QString &id) const;
    Q_INVOKABLE QVariantMap caveAnalysis(const QString &id);
    Q_INVOKABLE bool creationFile(const QString &action, const QString &id, const QUrl &url);
    QString placementAsset() const { return m_placementAsset; }
    bool roadPlacement() const { return m_roadPlacement; }
    Q_INVOKABLE void beginPlacement(const QString &id) {
        m_placementAsset = id;
        m_roadPlacement = id == "@road";
        setTool(-1);
        emit changed();
    }
    Q_INVOKABLE bool placeAt(int x, int y, int z);
    Q_INVOKABLE void beginCreationTransform();
    void previewCreationTransform(const QVariantMap &changes);
    Q_INVOKABLE void endCreationTransform(bool cancel = false);
    Q_INVOKABLE QVariantList rangeDependencies(const QString &id) const;
    QVariantList pcgGraphs() const;
    QVariantList pcgVolumes() const;
    QVariantList structureAssets() const;
    QVariantList assetPresets() const;
    QVariantList roadNodes() const;
    QVariantList roadEdges() const;
    QVariantList caveMarkers() const;
    Q_INVOKABLE bool splitMixedGraph(const QString &id);
    Q_INVOKABLE bool createPcgGraph(const QString &name = QString(), bool surfaceMaterial = false);
    Q_INVOKABLE bool addPcgVolume(const QString &graphId = QString());
    Q_INVOKABLE bool connectPcgNodes(const QString &graphId, const QString &fromNode, const QString &fromPort,
                                     const QString &toNode, const QString &toPort);
    Q_INVOKABLE bool importStructureAsset(const QUrl &url);
    Q_INVOKABLE bool saveAssetPreset(const QString &assetId, const QUrl &url);
    Q_INVOKABLE bool placeAssetInstance(const QString &assetId, int x = 0, int y = 0, int z = 0);
    Q_INVOKABLE bool addRoadNode(int x, int y, int z);
    Q_INVOKABLE bool connectRoadNodes(const QString &from, const QString &to, int width = 5);
    Q_INVOKABLE bool addCaveMarker(const QString &assetId, const QString &kind, int x, int y, int z);
    Q_INVOKABLE QVariantMap evaluatePcg(const QString &graphId, double x, double z) const;
    Q_INVOKABLE QString shortcut(const QString &action) const;
    Q_INVOKABLE void setShortcut(const QString &action, const QString &sequence);
    Q_INVOKABLE void resetShortcuts();
    bool shortcutRecording() const { return m_shortcutRecording; }
    void setShortcutRecording(bool recording);
    bool eventFilter(QObject *object, QEvent *event) override;
    void setCameraController(QObject *controller) {
        m_cameraController = controller;
        emit changed();
    }
    double lastPlacementGenerationMs() const { return m_placementGenerationMs; }
    uint64_t revision() const { return m_revision; }
    bool commandBusy() const {
        return bool(m_stroke) || bool(m_terrainStart) || bool(m_creationStart) || bool(m_environmentStart) || bool(m_seaStart) ||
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
        return m_strokeChanged || bool(m_terrainStart) || bool(m_creationStart) || bool(m_environmentStart) || bool(m_seaStart) ||
               m_state != m_savedState || m_resourceRevision != m_savedResourceRevision;
    }
    bool canUndo() const { return m_cursor > 0; }
    bool canRedo() const { return m_cursor < int(m_history.size()); }
    bool meshBusy() const {
        return m_meshActive || !m_dirty.empty() || m_farDirty || m_interactiveMesh ||
               (m_scene && m_scene->provisional);
    }
    QString terrainUpdateStatus() const;
    bool exportBusy() const { return m_exportActive; }
    int exportProgress() const { return m_exportProgress; }
    QString projectName() const;
    QString projectPath() const { return m_path; }
    QString status() const { return m_status; }
    QString sceneStats() const;
    const wb::World &world() const { return m_world; }
    const wb::World &pickWorld() const { return m_soloWorld ? *m_soloWorld : m_world; }
    bool terrainSolo() const { return m_terrainSolo; }
    void setTerrainSolo(bool enabled);
    void refreshTerrainSolo();
    std::shared_ptr<const wb::MeshScene> scene() const { return m_scene; }
    void beginStroke();
    void stamp(const wb::Hit &hit, bool reverse);
    void endStroke();
    Q_INVOKABLE void undo();
    Q_INVOKABLE void redo();
    Q_INVOKABLE void newWorld();
    Q_INVOKABLE bool createWorld(int width, int seed, int baseHeight, int variation, int seaLevel, bool flat,
                                 int depth = 0);
    Q_INVOKABLE bool save(const QUrl &url = QUrl());
    Q_INVOKABLE bool open(const QUrl &url);
    Q_INVOKABLE void exportWorld(const QUrl &parent, const QString &name, bool selectedArea = false);
    Q_INVOKABLE void cancelExport();
    QVariantMap fullRender() const;
    Q_INVOKABLE bool renderFullMap(const QUrl &path, int width = 1280, int height = 720, int samples = 4);
    Q_INVOKABLE void cancelFullRender();
  signals:
    void changed();
    void placementChanged();
    void shortcutsChanged();
    void shortcutRecordingChanged();
    void shortcutCaptured(const QString &sequence);
    void sceneChanged();
    void worldReset();
    void failure(const QString &message);
    void exported(const QString &path);
    void catalogChanged();
    void assetProgressChanged();
    void resourceLoadStarted();
    void resourceLoadFinished(bool success);
    void resourceSetupRequested();
    void regionProgressChanged();
    void fullRenderChanged();
    void strokeFinishing();
    void seaLevelEditCancelled();

  private:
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
    bool m_shortcutRecording = false;
    bool m_finishingStroke = false;
    bool startHeightRegion(const QRect &area, int offset, QString &error);
    QJsonObject regionJobInfo() const;
    void dirtyAll();
    void dirtyCreation(const std::shared_ptr<const wb::GeneratedCreation> &before);
    void invalidateTerrainBounds(QRectF bounds);
    bool dirtyCommand(const wb::Command &command, bool forward = true, bool publishLibrary = false);
    void startMesh();
    void resetHistory();
    void pushCommand(wb::Command command, bool notify = true);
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
    void commitTerrain(std::vector<wb::TerrainInstance> next, const QString &label);
    void commitLayers(std::vector<wb::SculptLayer> next, const QString &label);
    std::unique_ptr<StructureEditor> m_structureEditor;
    std::unique_ptr<Editor> m_assetInspector;
    bool m_inspectionOnly = false;
    QString m_sharedLibraryPath, m_globalLibraryPath, m_projectContentPath, m_lastLibraryImportId;
    bool adoptProjectLibrary(const QString &projectPath);
    void rememberProject(const QString &path);
    bool writeDirectoryProject(const QUrl &parent, const QString &name, const wb::World &world,
                               bool copyContent);
    QJsonObject m_sharedCatalog;
    QHash<QString, QString> m_loadedLibraryVersions;
    QSet<QString> m_ownedLibraryIds;
    void initializeSharedLibrary();
    bool publishLibraryChanges(const wb::World &before, const wb::World &after, QString &error, bool migrate = false);
    bool writeLibraryMetadata(const QString &id, const QString &key, const QString &value);
    static wb::World libraryPayload(const wb::World &world, const QString &id);
    static QString renderLibraryThumbnail(const wb::World &world, const QString &id);
    static QJsonObject libraryRow(const wb::World &world, const QString &id);
    QString m_inspectionId;
    mutable QCache<QString, QString> m_thumbnailCache{256};
    std::shared_ptr<const wb::CaveAnalysis> cachedCaveAnalysis(const QString &id, bool retryCancelled = false);
    std::shared_ptr<const wb::CaveAnalysis> m_caveCache;
    wb::StructureAsset m_caveAsset;
    std::vector<wb::CaveMarker> m_caveMarkers;
    double m_placementGenerationMs = 0;
    mutable uint64_t m_creationSummaryRevision = 0;
    mutable QVariantMap m_creationSummary;
    bool m_libraryNeedsSetup = false;
    mutable uint64_t m_libraryRevision = 0;
    mutable QVariantList m_libraryRows;
    struct CreationControl {
        std::atomic_bool cancelled{false};
        std::atomic_int progress{0};
    };
    std::shared_ptr<CreationControl> m_creationControl;
    bool m_creationBusy = false, m_creationCancellable = false;
    bool prepareCreation(wb::World &candidate, QString &error, bool cancellable = true,
                         bool reuseMaterials = false, bool reuseScatter = false, QRect terrainDirty = {});
    static wb::TerrainInstance importedTerrain(const wb::World &world, const QString &fileName,
                                               std::shared_ptr<const wb::HeightmapData> image);
    bool commitCreation(wb::CreationState next, const QString &label,
                        const std::vector<wb::TerrainInstance> *terrains = nullptr);
    std::shared_ptr<const wb::CreationState> m_creationStart;
    std::shared_ptr<const wb::CreationState> m_parameterStart, m_parameterPending;
    bool m_previewingParameter = false;
    std::shared_ptr<const wb::CreationState> m_creationPending;
    QString m_placementAsset;
    bool m_roadPlacement = false;
    std::shared_ptr<const std::vector<wb::TerrainInstance>> m_terrainStart;
    std::shared_ptr<const wb::Environment> m_environmentStart;
    std::optional<int> m_seaStart;
    int m_seaPending = 12;
    std::set<int> desiredChunks() const;
    wb::BrushOptions m_brushOptions;
    wb::World m_world;
    std::shared_ptr<const wb::MeshScene> m_scene;
    std::unique_ptr<wb::TerrainStroke> m_stroke;
    bool m_terrainSolo = false;
    std::shared_ptr<const wb::World> m_soloWorld;
    struct Entry {
        wb::Command command;
        uint64_t before, after;
    };
    std::vector<Entry> m_history;
    int m_cursor = 0, m_tool = 0, m_radius = 4, m_strength = 1, m_material = wb::Stone, m_exportProgress = 0;
    uint64_t m_state = 0, m_savedState = 0, m_nextState = 1, m_meshSerial = 0, m_epoch = 0, m_jobEpoch = 0;
    bool m_strokeChanged = false;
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
    bool m_jobAllFar = false;
    std::shared_ptr<std::atomic_bool> m_meshCancel;
    std::shared_ptr<std::atomic_int> m_surfaceCompleted;
    int m_surfaceTotal = 0;
    QString m_surfaceFailure;
    QTimer m_surfaceProgressTimer;
    std::vector<QRect> m_farRegions;
    QRect m_selection;
    bool m_selectionOnly = false;
    QTimer m_meshTimer;
    QFutureWatcher<std::shared_ptr<wb::MeshScene>> m_meshWatcher;
    QThreadPool m_surfaceWorkers;
    QFutureWatcher<wb::ExportResult> m_exportWatcher;
    struct AssetResult {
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
    QPointer<QObject> m_cameraController;
    bool m_restoringAssets = false;
    bool m_rememberDefault = false;
    int m_assetProgress = 0;
    QString m_assetStage;
    QStringList m_assetLog;
    std::shared_ptr<const wb::AssetLibrary> m_defaultAssets;
    QString m_defaultFingerprint, m_loadingFingerprint;
    bool m_assetsLoading = false, m_meshActive = false, m_exportActive = false;
    bool m_interactiveMesh = false;
    const uint64_t m_physicalMemoryBytes = wb::physicalMemoryBytes();
    int m_terrainMemoryPercent = 50;
    uint64_t m_jobMemoryBudget = 0;
    int m_exactRadiusChunks = 4;
    bool m_exactPreviewEnabled = true;
    std::atomic_bool m_cancelExport = false;
};
